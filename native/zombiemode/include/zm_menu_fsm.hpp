#pragma once

#include "zm_save_engine.hpp"

#include <optional>
#include <string>

namespace zm {

enum class MenuState {
    MainMenu = 0,
    ZombieSubmenu,
    NewGameSlotSelect,
    OverwriteConfirm,
    LoadSlotSelect,
    Loading,
    InWorld,
    PauseMenu,
    DeathPrompt,
    BlockedSafety,
};

struct RuntimeSafetyCapabilities {
    bool condition_a_save_guard_verified = false;
    bool condition_b_main_menu_verified = false;
    bool condition_c_autonomous_world_verified = false;
    bool campaign_autosave_blocked = false;

    bool all_verified() const {
        return condition_a_save_guard_verified &&
               condition_b_main_menu_verified &&
               condition_c_autonomous_world_verified &&
               campaign_autosave_blocked;
    }
};

struct ActionOutcome {
    bool accepted = false;
    MenuState state = MenuState::MainMenu;
    std::string message;
};

class ZombieMenuFsm {
public:
    ZombieMenuFsm(SaveEngine& saves, std::string profile_id, RuntimeSafetyCapabilities caps);

    MenuState state() const { return state_; }
    bool is_input_locked() const { return state_ == MenuState::Loading; }
    bool can_continue() const;
    std::optional<int> active_slot() const { return active_slot_; }
    std::optional<int> pending_overwrite_slot() const { return pending_overwrite_slot_; }
    const std::string& last_notice() const { return last_notice_; }

    ActionOutcome select_zombie_mode_from_main();
    ActionOutcome press_back();
    ActionOutcome press_continue(bool allow_backup_recovery = false);
    ActionOutcome open_new_game();
    ActionOutcome pick_new_game_slot(int slot);
    ActionOutcome confirm_overwrite(bool confirmed);
    ActionOutcome complete_world_load(const WorldSaveData& initial_snapshot);
    ActionOutcome open_pause();
    ActionOutcome pause_save(const WorldSaveData& snapshot);
    ActionOutcome pause_save_and_exit(const WorldSaveData& snapshot, bool safe_main_menu_return_available);
    ActionOutcome on_player_death();
    ActionOutcome death_reload_last_good();

private:
    SaveEngine& saves_;
    std::string profile_id_;
    RuntimeSafetyCapabilities caps_;
    MenuState state_ = MenuState::MainMenu;
    std::optional<int> active_slot_;
    std::optional<int> pending_slot_;
    std::optional<int> pending_overwrite_slot_;
    bool pending_is_new_game_ = false;
    std::string last_notice_;

    ActionOutcome fail_closed_block();
};

} // namespace zm
