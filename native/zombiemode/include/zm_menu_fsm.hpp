#pragma once

#include "zm_game_adapter.hpp"
#include "zm_save_engine.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace zm {

enum class MenuState {
    MainMenu = 0,
    ProfileRequired,
    ZombieSubmenu,
    NewGameSlotSelect,
    OverwriteConfirm,
    LoadSlotSelect,
    BackupRecoveryConfirm,
    Loading,
    InWorld,
    PauseMenu,
    DeathPrompt,
    BlockedSafety,
};

struct PendingLoadAttempt {
    uint64_t request_id = 0;
    std::string profile_id;
    int slot = 0;
    std::string world_id;
    bool is_new_game = false;
    bool replace_existing = false;
    std::optional<WorldSaveData> target_snapshot;
    LoadStage stage = LoadStage::Idle;
};

struct ActionOutcome {
    bool accepted = false;
    MenuState state = MenuState::MainMenu;
    std::string message;
};

class ZombieMenuFsm {
public:
    ZombieMenuFsm(SaveEngine& saves, IGameAdapter& adapter);

    // Must be called on profile changes, tick updates, and before every sensitive action.
    void sync_runtime_state();

    MenuState state() const { return state_; }
    bool is_input_locked() const { return state_ == MenuState::Loading; }
    const RuntimeSafetyStatus& runtime_status() const { return last_status_; }
    const std::string& active_profile_id() const { return current_profile_id_; }
    bool can_continue() const;
    std::optional<int> active_slot() const { return active_slot_; }
    const std::string& active_world_id() const { return active_world_id_; }
    std::optional<int> pending_overwrite_slot() const { return pending_overwrite_slot_; }
    std::optional<int> pending_recovery_slot() const { return pending_recovery_slot_; }
    const std::optional<PendingLoadAttempt>& pending_load() const { return pending_load_; }
    const std::vector<SlotInspection>& cached_slots() const { return cached_slots_; }
    const std::string& last_notice() const { return last_notice_; }

    // Default highlighted command in ZombieSubmenu ("Продолжить" if available, else "Новая игра")
    int default_submenu_index() const { return can_continue() ? 0 : 1; }

    ActionOutcome select_zombie_mode_from_main();
    ActionOutcome press_back();
    ActionOutcome press_continue(bool allow_backup_recovery = false);
    ActionOutcome open_new_game();
    ActionOutcome pick_new_game_slot(int slot);
    ActionOutcome confirm_overwrite(bool confirmed);
    ActionOutcome open_load_menu();
    ActionOutcome pick_load_slot(int slot);
    ActionOutcome confirm_backup_recovery(bool confirmed);
    ActionOutcome poll_loading();
    ActionOutcome cancel_loading();
    ActionOutcome open_pause();
    ActionOutcome pause_save();
    ActionOutcome pause_save_to_slot(int target_slot);
    ActionOutcome pause_save_and_exit();
    ActionOutcome on_player_death();
    ActionOutcome death_reload_active_world(bool allow_backup_recovery = false);

private:
    SaveEngine& saves_;
    IGameAdapter& adapter_;
    RuntimeSafetyStatus last_status_{};
    std::string current_profile_id_;
    MenuState state_ = MenuState::MainMenu;
    std::vector<SlotInspection> cached_slots_;

    std::optional<int> active_slot_;
    std::string active_world_id_;
    std::optional<int> pending_overwrite_slot_;
    std::optional<int> pending_recovery_slot_;
    bool pending_recovery_from_death_ = false;
    std::optional<PendingLoadAttempt> pending_load_;
    uint64_t next_request_id_ = 1;
    std::string last_notice_;

    void refresh_slot_cards();
    void reset_profile_bound_ui_state();
    ActionOutcome fail_closed_block(const std::string& extra = "");
    ActionOutcome begin_bound_load(
        int slot,
        const std::string& world_id,
        bool is_new_game,
        bool replace_existing,
        std::optional<WorldSaveData> snapshot);
};

} // namespace zm
