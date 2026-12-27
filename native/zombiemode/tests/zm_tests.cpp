#include "zm_game_adapter.hpp"
#include "zm_menu_fsm.hpp"
#include "zm_save_engine.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>

namespace fs = std::filesystem;

namespace {

zm::WorldSaveData make_sample(
    const std::string& world_id,
    const std::string& district,
    double x,
    double y,
    double z,
    zm::HeroId hero,
    const std::string& ts = "2026-12-27T17:00:00Z") {
    zm::WorldSaveData d{};
    d.world_id = world_id;
    d.format_version = zm::kSaveFormatVersion;
    d.saved_at_utc = ts;
    d.game_time_minutes = 540;
    d.active_hero = hero;
    d.district = district;
    d.jason = {100.0f, x, y, z, 1.25f, true};
    d.lucia = {100.0f, x + 1.5, y, z, 2.75f, true};
    d.saved_from_vehicle = false;
    return d;
}

class FakeGameAdapter final : public zm::IGameAdapter {
public:
    zm::RuntimeSafetyStatus status{};
    bool save_guard_armed = false;
    bool fail_arm_guard = false;
    bool fail_next_load = false;
    bool timeout_next_load = false;
    bool safe_exit_supported = true;
    int begin_load_calls = 0;
    int cancel_load_calls = 0;
    uint64_t override_poll_req_id = 0;
    std::optional<zm::LoadRequest> last_request;
    std::optional<zm::WorldSaveData> live_state_to_capture;

    FakeGameAdapter() {
        status.vise_connected = true;
        status.compatible_build = true;
        status.condition_a_save_guard_verified = true;
        status.condition_b_main_menu_verified = true;
        status.condition_c_autonomous_world_verified = true;
        status.campaign_autosave_blocked = true;
        status.active_profile_id = "Profile_A";
        status.game_build = "1.0.2.1";
        status.vise_version = "1.1.0";
    }

    zm::RuntimeSafetyStatus query_runtime_status() override { return status; }

    bool set_campaign_save_guard(bool enable) override {
        if (enable && fail_arm_guard) return false;
        save_guard_armed = enable;
        return true;
    }

    bool begin_world_load(const zm::LoadRequest& req, std::string* /*err_out*/) override {
        ++begin_load_calls;
        last_request = req;
        return true;
    }

    zm::LoadPollResult poll_world_load(uint64_t request_id) override {
        zm::LoadPollResult r{};
        r.request_id = override_poll_req_id ? override_poll_req_id : request_id;
        if (fail_next_load) {
            fail_next_load = false;
            r.stage = zm::LoadStage::Failed;
            r.detail = "Simulated interior stream failure";
            return r;
        }
        if (timeout_next_load) {
            timeout_next_load = false;
            r.stage = zm::LoadStage::TimedOut;
            r.detail = "Simulated load timeout";
            return r;
        }
        r.stage = zm::LoadStage::Ready;
        if (last_request.has_value() && last_request->restore_snapshot.has_value()) {
            r.confirmed_snapshot = last_request->restore_snapshot;
        } else if (last_request.has_value()) {
            r.confirmed_snapshot = make_sample(last_request->world_id, "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason);
        }
        return r;
    }

    void cancel_world_load(uint64_t /*request_id*/) override { ++cancel_load_calls; }

    std::optional<zm::WorldSaveData> capture_live_world_state(const std::string& world_id) override {
        if (live_state_to_capture.has_value()) {
            auto copy = *live_state_to_capture;
            copy.world_id = world_id;
            return copy;
        }
        return make_sample(world_id, "Vice Beach", 220.0, 510.0, 9.0, zm::HeroId::Jason);
    }

    zm::ExitResult exit_zombie_world() override {
        return {safe_exit_supported, safe_exit_supported, safe_exit_supported ? "ok" : "exit game"};
    }
};

// Tests 04 & 05: Two worlds, two profiles, no cross-profile discovery
void test_04_05_profiles_and_two_worlds(const fs::path& root) {
    zm::SaveEngine eng(root);
    assert(eng.save_slot("", 1, make_sample("w", "d", 0, 0, 0, zm::HeroId::Jason)) == zm::SaveError::InvalidProfileId);
    assert(eng.save_slot("default", 1, make_sample("w", "d", 0, 0, 0, zm::HeroId::Jason)) == zm::SaveError::InvalidProfileId);

    const auto a1 = make_sample("world-a1", "Vice Beach", 120.5, 440.25, 12.0, zm::HeroId::Jason);
    const auto a2 = make_sample("world-a2", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Lucia);
    assert(eng.save_slot("Profile_A", 1, a1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_A", 2, a2) == zm::SaveError::Ok);

    assert(!eng.get_last_good_slot("Profile_B").has_value());
    assert(eng.load_continue("Profile_B").status == zm::SaveError::EmptySlot);
    assert(eng.save_slot("Profile_B", 1, make_sample("world-b1", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason)) == zm::SaveError::Ok);

    assert(eng.load_slot("Profile_A", 1).data->world_id == "world-a1");
    assert(eng.load_slot("Profile_A", 2).data->world_id == "world-a2");
    assert(eng.load_slot("Profile_B", 1).data->world_id == "world-b1");
    std::cout << "[PASS] test_04_05_profiles_and_two_worlds\n";
}

// Test 07 & 14: Interrupted write, backup recovery, both corrupted, newer format version, never treated as empty!
void test_07_14_corruption_recovery_and_corrupt_not_empty(const fs::path& root) {
    zm::SaveEngine eng(root);
    FakeGameAdapter adapter;
    adapter.status.active_profile_id = "Profile_Rec";

    const auto v1 = make_sample("world-rec", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason);
    const auto v2 = make_sample("world-rec", "Ocean View", 500.0, 900.0, 8.0, zm::HeroId::Lucia);
    assert(eng.save_slot("Profile_Rec", 1, v1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_Rec", 1, v2) == zm::SaveError::Ok);

    // Truncated .tmp does not hurt valid primary
    const auto s1 = eng.slot_dir("Profile_Rec", 1);
    { std::ofstream f(s1 / "world.zmsave.tmp", std::ios::binary); f << "truncated"; }
    assert(eng.load_slot("Profile_Rec", 1).data->district == "Ocean View");

    // Corrupt primary -> backup available -> explicit recovery loads v1
    { std::ofstream f(s1 / "world.zmsave", std::ios::binary | std::ios::trunc); f << "CORRUPT_PRIMARY"; }
    assert(eng.load_slot("Profile_Rec", 1, false).status == zm::SaveError::CorruptedPrimaryBackupAvailable);
    const auto rec = eng.load_slot("Profile_Rec", 1, true);
    assert(rec.status == zm::SaveError::Ok && rec.recovered_from_backup && rec.data->district == "Key Lento");

    // Corrupt backup too -> BOTH files remain on disk AND pick_new_game_slot MUST NOT treat it as empty!
    { std::ofstream f(s1 / "world.zmsave.bak", std::ios::binary | std::ios::trunc); f << "CORRUPT_BACKUP"; }
    assert(eng.inspect_slot("Profile_Rec", 1).status == zm::SaveError::BothCorrupted);
    assert(fs::exists(s1 / "world.zmsave") && fs::exists(s1 / "world.zmsave.bak"));

    zm::ZombieMenuFsm fsm(eng, adapter);
    fsm.select_zombie_mode_from_main();
    fsm.open_new_game();
    const auto r_bad = fsm.pick_new_game_slot(1);
    assert(!r_bad.accepted && r_bad.state == zm::MenuState::NewGameSlotSelect);
    assert(fs::exists(s1 / "world.zmsave") && fs::exists(s1 / "world.zmsave.bak"));

    // Newer format version in slot 2 -> MUST NOT be treated as empty or overwritten!
    auto future = make_sample("world-future", "Future", 1, 2, 3, zm::HeroId::Jason);
    future.format_version = 99;
    const auto s2 = eng.slot_dir("Profile_Rec", 2);
    fs::create_directories(s2);
    { std::ofstream f(s2 / "world.zmsave", std::ios::binary); f << zm::SaveEngine::serialize_record(future); }
    assert(eng.inspect_slot("Profile_Rec", 2).status == zm::SaveError::NewerFormatVersion);
    assert(!fsm.pick_new_game_slot(2).accepted);
    assert(eng.save_slot("Profile_Rec", 2, v1) == zm::SaveError::NewerFormatVersion);
    std::cout << "[PASS] test_07_14_corruption_recovery_and_corrupt_not_empty\n";
}

// Test 09: Save slot 1, then save slot 2 (newer!), manually load slot 1, die -> MUST reload slot 1 with SAME world_id!
void test_09_manual_load_and_death_in_older_world(const fs::path& root) {
    zm::SaveEngine eng(root);
    FakeGameAdapter adapter;
    adapter.status.active_profile_id = "Profile_T09";

    const auto w1 = make_sample("world-old-1", "Landmark A", 100.0, 200.0, 10.0, zm::HeroId::Jason, "2026-12-27T16:00:00Z");
    const auto w2 = make_sample("world-new-2", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Lucia, "2026-12-27T17:00:00Z");
    assert(eng.save_slot("Profile_T09", 1, w1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_T09", 2, w2) == zm::SaveError::Ok);
    // Profile's last_good_slot is now 2!
    assert(eng.get_last_good_slot("Profile_T09").value() == 2);

    zm::ZombieMenuFsm fsm(eng, adapter);
    assert(fsm.select_zombie_mode_from_main().accepted);
    assert(fsm.open_load_menu().state == zm::MenuState::LoadSlotSelect);
    assert(fsm.pick_load_slot(1).state == zm::MenuState::Loading);
    assert(adapter.last_request.has_value());
    assert(adapter.last_request->slot == 1 && adapter.last_request->world_id == "world-old-1");
    assert(adapter.last_request->restore_snapshot.has_value());
    assert(fsm.poll_loading().state == zm::MenuState::InWorld);
    assert(fsm.active_slot().value() == 1 && fsm.active_world_id() == "world-old-1");

    // Die before any new save -> MUST reload slot 1 ("world-old-1"), NOT slot 2!
    assert(fsm.on_player_death().state == zm::MenuState::DeathPrompt);
    assert(fsm.death_reload_active_world(false).state == zm::MenuState::Loading);
    assert(adapter.last_request->slot == 1 && adapter.last_request->world_id == "world-old-1");
    assert(fsm.poll_loading().state == zm::MenuState::InWorld);
    assert(fsm.active_slot().value() == 1 && fsm.active_world_id() == "world-old-1");
    // Slot 2 untouched
    assert(eng.load_slot("Profile_T09", 2).data->world_id == "world-new-2");
    std::cout << "[PASS] test_09_manual_load_and_death_in_older_world\n";
}

// Test 10 & 11: Double press ignored during load; failed/cancelled overwrite preserves old slot; confirmed replace clears old .bak!
void test_10_11_double_input_and_failed_overwrite_preserves_old(const fs::path& root) {
    zm::SaveEngine eng(root);
    FakeGameAdapter adapter;
    adapter.status.active_profile_id = "Profile_T10";

    // Seed slot 1 with v1 + v2 so a .bak exists for old world
    const auto old_v1 = make_sample("world-old", "Old V1", 10, 20, 3, zm::HeroId::Jason);
    const auto old_v2 = make_sample("world-old", "Old V2", 15, 25, 3, zm::HeroId::Jason);
    assert(eng.save_slot("Profile_T10", 1, old_v1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_T10", 1, old_v2) == zm::SaveError::Ok);
    assert(fs::exists(eng.slot_dir("Profile_T10", 1) / "world.zmsave.bak"));

    zm::ZombieMenuFsm fsm(eng, adapter);
    fsm.select_zombie_mode_from_main();
    fsm.open_new_game();
    assert(fsm.pick_new_game_slot(1).state == zm::MenuState::OverwriteConfirm);

    // Confirm replace, but load FAILS -> old world MUST still be intact!
    adapter.fail_next_load = true;
    assert(fsm.confirm_overwrite(true).state == zm::MenuState::Loading);
    const int calls_before = adapter.begin_load_calls;
    // Duplicate press during Loading MUST be ignored (Test 10)
    assert(!fsm.pick_new_game_slot(1).accepted);
    assert(!fsm.press_continue().accepted);
    assert(adapter.begin_load_calls == calls_before);

    assert(!fsm.poll_loading().accepted && fsm.state() == zm::MenuState::ZombieSubmenu);
    assert(eng.load_slot("Profile_T10", 1).data->world_id == "world-old");
    assert(eng.load_slot("Profile_T10", 1).data->district == "Old V2");

    // Now confirm replace and SUCCEED -> new world committed AND old world's .bak removed!
    fsm.open_new_game();
    assert(fsm.pick_new_game_slot(1).state == zm::MenuState::OverwriteConfirm);
    assert(fsm.confirm_overwrite(true).state == zm::MenuState::Loading);
    assert(fsm.poll_loading().state == zm::MenuState::InWorld);
    const auto now_s1 = eng.load_slot("Profile_T10", 1);
    assert(now_s1.status == zm::SaveError::Ok && now_s1.data->world_id != "world-old");
    assert(!fs::exists(eng.slot_dir("Profile_T10", 1) / "world.zmsave.bak"));
    std::cout << "[PASS] test_10_11_double_input_and_failed_overwrite_preserves_old\n";
}

// Test 12 & 15: Profile change mid-selection, loss of save guard, stale late load response, repeated enter/exit -> clean campaign
void test_12_15_profile_switch_guard_loss_late_response_and_reentry(const fs::path& root) {
    zm::SaveEngine eng(root);
    FakeGameAdapter adapter;
    adapter.status.active_profile_id = "Profile_A";
    assert(eng.save_slot("Profile_A", 1, make_sample("w-a", "A-Town", 1, 2, 3, zm::HeroId::Jason)) == zm::SaveError::Ok);

    zm::ZombieMenuFsm fsm(eng, adapter);
    fsm.select_zombie_mode_from_main();
    fsm.open_new_game();
    assert(fsm.pick_new_game_slot(1).state == zm::MenuState::OverwriteConfirm);

    // Switch profile mid-flow -> clears pending overwrite and refreshes slots!
    adapter.status.active_profile_id = "Profile_B";
    fsm.sync_runtime_state();
    assert(!fsm.pending_overwrite_slot().has_value());
    assert(!fsm.can_continue());

    // Undefined profile -> shows ProfileRequired ("Выберите профиль, чтобы открыть сохранения")
    adapter.status.active_profile_id = "";
    fsm.sync_runtime_state();
    assert(fsm.state() == zm::MenuState::ProfileRequired);

    // Restore Profile_A, start loading, inject stale/mismatched request_id response -> MUST be ignored!
    adapter.status.active_profile_id = "Profile_A";
    fsm.sync_runtime_state();
    assert(fsm.press_continue().state == zm::MenuState::Loading);
    adapter.override_poll_req_id = 999999; // stale request ID
    assert(!fsm.poll_loading().accepted && fsm.state() == zm::MenuState::Loading);
    adapter.override_poll_req_id = 0;

    // Lose save guard mid-load -> aborts load cleanly, never enters world or campaign!
    adapter.status.save_guard_compromised = true;
    assert(!fsm.poll_loading().accepted && fsm.state() == zm::MenuState::BlockedSafety);
    assert(!adapter.save_guard_armed);

    // Test 15: Repeated enter & exit twice cleanly, save guard disarmed after exit
    adapter.status.save_guard_compromised = false;
    fsm.press_back(); // back to MainMenu
    for (int i = 0; i < 2; ++i) {
        assert(fsm.select_zombie_mode_from_main().state == zm::MenuState::ZombieSubmenu);
        assert(fsm.press_continue().state == zm::MenuState::Loading);
        assert(fsm.poll_loading().state == zm::MenuState::InWorld);
        assert(adapter.save_guard_armed);
        assert(fsm.open_pause().state == zm::MenuState::PauseMenu);
        assert(fsm.pause_save_and_exit().state == zm::MenuState::MainMenu);
        assert(!adapter.save_guard_armed);
    }
    std::cout << "[PASS] test_12_15_profile_switch_guard_loss_late_response_and_reentry\n";
}

} // namespace

int main() {
    const fs::path tmp = fs::temp_directory_path() / "zm_cpp_tests_v002_adr001";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    test_04_05_profiles_and_two_worlds(tmp / "t04_05");
    test_07_14_corruption_recovery_and_corrupt_not_empty(tmp / "t07_14");
    test_09_manual_load_and_death_in_older_world(tmp / "t09");
    test_10_11_double_input_and_failed_overwrite_preserves_old(tmp / "t10_11");
    test_12_15_profile_switch_guard_loss_late_response_and_reentry(tmp / "t12_15");

    fs::remove_all(tmp, ec);
    std::cout << "ALL C++ ADR-001 / SAVEENGINE / FSM TESTS PASSED\n";
    return 0;
}
