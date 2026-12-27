#include "zm_menu_fsm.hpp"

namespace zm {

ZombieMenuFsm::ZombieMenuFsm(SaveEngine& saves, std::string profile_id, RuntimeSafetyCapabilities caps)
    : saves_(saves), profile_id_(std::move(profile_id)), caps_(caps) {}

bool ZombieMenuFsm::can_continue() const {
    return saves_.get_last_good_slot(profile_id_).has_value();
}

ActionOutcome ZombieMenuFsm::fail_closed_block() {
    state_ = MenuState::BlockedSafety;
    last_notice_ = "Launch blocked: Conditions A/B/C and campaign autosave guard are not yet live-verified. "
                   "Campaign fallback is strictly disabled.";
    return {false, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::select_zombie_mode_from_main() {
    if (is_input_locked()) {
        return {false, state_, "Ignored while loading"};
    }
    if (!SaveEngine::is_valid_profile_id(profile_id_)) {
        state_ = MenuState::BlockedSafety;
        last_notice_ = "Undefined profile ID: ZombieMode refuses to open a shared default save folder.";
        return {false, state_, last_notice_};
    }
    state_ = MenuState::ZombieSubmenu;
    last_notice_ = "Entered ZombieMode submenu";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::press_back() {
    if (is_input_locked()) {
        return {false, state_, "Ignored while loading"};
    }
    switch (state_) {
        case MenuState::ZombieSubmenu:
        case MenuState::BlockedSafety:
            state_ = MenuState::MainMenu;
            pending_slot_.reset();
            pending_overwrite_slot_.reset();
            last_notice_ = "Returned to Main Menu (no world created, campaign not started)";
            return {true, state_, last_notice_};
        case MenuState::NewGameSlotSelect:
        case MenuState::LoadSlotSelect:
            state_ = MenuState::ZombieSubmenu;
            return {true, state_, "Returned to ZombieMode submenu"};
        case MenuState::OverwriteConfirm:
            pending_overwrite_slot_.reset();
            state_ = MenuState::NewGameSlotSelect;
            last_notice_ = "Overwrite cancelled; existing slot untouched";
            return {true, state_, last_notice_};
        case MenuState::PauseMenu:
            state_ = MenuState::InWorld;
            return {true, state_, "Resumed world"};
        default:
            return {false, state_, "Back not applicable"};
    }
}

ActionOutcome ZombieMenuFsm::press_continue(bool allow_backup_recovery) {
    if (is_input_locked()) {
        return {false, state_, "Duplicate launch ignored during loading"};
    }
    if (!caps_.all_verified()) {
        return fail_closed_block();
    }
    const auto slot = saves_.get_last_good_slot(profile_id_);
    if (!slot.has_value()) {
        return {false, state_, "Continue unavailable: no valid ZombieMode save"};
    }
    const auto loaded = saves_.load_slot(profile_id_, *slot, allow_backup_recovery);
    if (loaded.status != SaveError::Ok) {
        last_notice_ = loaded.detail;
        return {false, state_, last_notice_};
    }
    pending_slot_ = *slot;
    pending_is_new_game_ = false;
    state_ = MenuState::Loading;
    last_notice_ = "Loading ZombieMode slot " + std::to_string(*slot);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::open_new_game() {
    if (is_input_locked()) {
        return {false, state_, "Ignored while loading"};
    }
    state_ = MenuState::NewGameSlotSelect;
    return {true, state_, "Select slot 1 or 2 for New Game"};
}

ActionOutcome ZombieMenuFsm::pick_new_game_slot(int slot) {
    if (is_input_locked()) {
        return {false, state_, "Duplicate launch ignored during loading"};
    }
    if (!SaveEngine::is_valid_slot(slot)) {
        return {false, state_, "Invalid slot"};
    }
    const auto insp = saves_.inspect_slot(profile_id_, slot);
    if (insp.status == SaveError::NewerFormatVersion) {
        last_notice_ = "Cannot overwrite slot created by a newer format version";
        return {false, state_, last_notice_};
    }
    if (insp.status == SaveError::Ok || insp.status == SaveError::CorruptedPrimaryBackupAvailable) {
        pending_overwrite_slot_ = slot;
        state_ = MenuState::OverwriteConfirm;
        if (insp.summary.has_value()) {
            last_notice_ = "Confirm overwrite of slot " + std::to_string(slot) + " (" +
                           insp.summary->saved_at_utc + ", " + insp.summary->district + ")";
        } else {
            last_notice_ = "Confirm overwrite of occupied slot " + std::to_string(slot);
        }
        return {true, state_, last_notice_};
    }
    if (!caps_.all_verified()) {
        return fail_closed_block();
    }
    pending_slot_ = slot;
    pending_is_new_game_ = true;
    state_ = MenuState::Loading;
    last_notice_ = "Loading new ZombieMode world into slot " + std::to_string(slot);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::confirm_overwrite(bool confirmed) {
    if (state_ != MenuState::OverwriteConfirm || !pending_overwrite_slot_.has_value()) {
        return {false, state_, "No overwrite confirmation pending"};
    }
    if (!confirmed) {
        pending_overwrite_slot_.reset();
        state_ = MenuState::NewGameSlotSelect;
        last_notice_ = "Overwrite cancelled; existing save preserved";
        return {true, state_, last_notice_};
    }
    if (!caps_.all_verified()) {
        pending_overwrite_slot_.reset();
        return fail_closed_block();
    }
    // IMPORTANT: Do NOT erase old slot yet! Erasure/replacement happens only after new world loads & snapshots cleanly.
    pending_slot_ = *pending_overwrite_slot_;
    pending_overwrite_slot_.reset();
    pending_is_new_game_ = true;
    state_ = MenuState::Loading;
    last_notice_ = "Loading new world; old slot preserved until initial snapshot succeeds";
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::complete_world_load(const WorldSaveData& initial_snapshot) {
    if (state_ != MenuState::Loading || !pending_slot_.has_value()) {
        return {false, state_, "Not currently loading"};
    }
    if (pending_is_new_game_) {
        std::string err;
        const SaveError s = saves_.save_slot(profile_id_, *pending_slot_, initial_snapshot, &err);
        if (s != SaveError::Ok) {
            state_ = MenuState::ZombieSubmenu;
            pending_slot_.reset();
            last_notice_ = "Initial snapshot failed (" + err + "); previous save untouched";
            return {false, state_, last_notice_};
        }
    }
    active_slot_ = *pending_slot_;
    pending_slot_.reset();
    state_ = MenuState::InWorld;
    last_notice_ = "World ready in slot " + std::to_string(*active_slot_);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::open_pause() {
    if (state_ != MenuState::InWorld) {
        return {false, state_, "Not in world"};
    }
    state_ = MenuState::PauseMenu;
    return {true, state_, "Pause menu opened"};
}

ActionOutcome ZombieMenuFsm::pause_save(const WorldSaveData& snapshot) {
    if (state_ != MenuState::PauseMenu || !active_slot_.has_value()) {
        return {false, state_, "Cannot save outside pause menu"};
    }
    std::string detail;
    const SaveError s = saves_.save_slot(profile_id_, *active_slot_, snapshot, &detail);
    if (s != SaveError::Ok) {
        last_notice_ = "Save failed (" + detail + "); you may keep playing and retry";
        return {false, state_, last_notice_};
    }
    last_notice_ = "Saved slot " + std::to_string(*active_slot_);
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::pause_save_and_exit(const WorldSaveData& snapshot, bool safe_main_menu_return_available) {
    if (state_ != MenuState::PauseMenu || !active_slot_.has_value()) {
        return {false, state_, "Cannot save and exit outside pause menu"};
    }
    std::string detail;
    const SaveError s = saves_.save_slot(profile_id_, *active_slot_, snapshot, &detail);
    if (s != SaveError::Ok) {
        last_notice_ = "Save failed (" + detail + "); staying in game to protect progress";
        return {false, state_, last_notice_};
    }
    active_slot_.reset();
    if (safe_main_menu_return_available) {
        state_ = MenuState::MainMenu;
        last_notice_ = "Saved and returned to Main Menu";
    } else {
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Saved safely; safe return to Main Menu unavailable — exit game directly";
    }
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::on_player_death() {
    if (state_ != MenuState::InWorld) {
        return {false, state_, "Not in world"};
    }
    if (can_continue()) {
        state_ = MenuState::DeathPrompt;
        last_notice_ = "Player died; offer reloading last valid ZombieMode save (never campaign)";
    } else {
        active_slot_.reset();
        state_ = MenuState::ZombieSubmenu;
        last_notice_ = "Player died with no valid save; returned to ZombieMode menu";
    }
    return {true, state_, last_notice_};
}

ActionOutcome ZombieMenuFsm::death_reload_last_good() {
    if (state_ != MenuState::DeathPrompt) {
        return {false, state_, "Not at death prompt"};
    }
    return press_continue(false);
}

} // namespace zm
