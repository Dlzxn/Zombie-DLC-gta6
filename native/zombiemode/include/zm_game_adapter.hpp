#pragma once

#include "zm_save_engine.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace zm {

// Decoupled game/framework adapter interface (ADR-001).
// Core (SaveEngine, ZombieMenuFsm) NEVER includes VISE headers or game-specific types.
// Production builds bind ViseGameAdapter; offline tests bind FakeGameAdapter.

struct RuntimeSafetyStatus {
    bool vise_connected = false;
    bool compatible_build = false;
    bool condition_a_save_guard_verified = false;
    bool condition_b_main_menu_verified = false;
    bool condition_c_autonomous_world_verified = false;
    bool campaign_autosave_blocked = false;
    bool save_guard_compromised = false; // tripped if unexpected campaign write occurred while active
    uint64_t observed_campaign_writes = 0;

    std::string active_profile_id;
    std::string game_build;
    std::string vise_version;
    std::string block_reason;

    bool can_launch_world() const {
        return vise_connected &&
               compatible_build &&
               condition_a_save_guard_verified &&
               condition_b_main_menu_verified &&
               condition_c_autonomous_world_verified &&
               campaign_autosave_blocked &&
               !save_guard_compromised &&
               SaveEngine::is_valid_profile_id(active_profile_id);
    }

    bool can_save_safely() const {
        return vise_connected &&
               compatible_build &&
               condition_a_save_guard_verified &&
               campaign_autosave_blocked &&
               !save_guard_compromised &&
               SaveEngine::is_valid_profile_id(active_profile_id);
    }
};

enum class LoadStage {
    Idle = 0,
    ValidatingProfileAndGuard,
    SuppressingCampaign,
    StreamingWorldAndInterior,
    PlacingCharacters,
    VerifyingReadiness,
    Ready,
    Failed,
    TimedOut,
    Cancelled,
};

struct LoadPollResult {
    uint64_t request_id = 0;
    LoadStage stage = LoadStage::Idle;
    std::optional<WorldSaveData> confirmed_snapshot;
    std::string detail;
};

struct ExitResult {
    bool safe_main_menu_supported = false;
    bool exited_to_main_menu = false;
    std::string detail;
};

struct LoadRequest {
    uint64_t request_id = 0;
    std::string profile_id;
    int slot = 0;
    std::string world_id;
    bool is_new_game = false;
    std::optional<WorldSaveData> restore_snapshot;
};

class IGameAdapter {
public:
    virtual ~IGameAdapter() = default;

    // Live query — NEVER cached blindly across profile changes or guard loss.
    virtual RuntimeSafetyStatus query_runtime_status() = 0;

    // Engage/disengage campaign save & autosave suppression (Condition A).
    virtual bool set_campaign_save_guard(bool enable) = 0;

    // Begin non-blocking world load (new game or restore from verified snapshot).
    virtual bool begin_world_load(const LoadRequest& req, std::string* err_out = nullptr) = 0;

    // Poll progress of a specific request_id; stale/cancelled request_ids must be ignored by caller.
    virtual LoadPollResult poll_world_load(uint64_t request_id) = 0;

    // Cancel an in-flight load and roll back any temporary session changes.
    virtual void cancel_world_load(uint64_t request_id) = 0;

    // Read actual verified live world state from game (never fabricated).
    virtual std::optional<WorldSaveData> capture_live_world_state(const std::string& world_id) = 0;

    // Attempt safe exit to main menu; if unsupported, returns safe_main_menu_supported = false.
    virtual ExitResult exit_zombie_world() = 0;
};

} // namespace zm
