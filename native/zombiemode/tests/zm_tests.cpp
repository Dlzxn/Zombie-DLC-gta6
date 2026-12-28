#include "zm_game_adapter.hpp"
#include "zm_inventory_engine.hpp"
#include "zm_menu_fsm.hpp"
#include "zm_save_engine.hpp"
#include "zm_zombie_engine.hpp"

#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

// REVIEW-01 P2-08 FIX: Always active even under /O2 Release/NDEBUG!
#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::cerr << "CHECK FAILED at " << __FILE__ << ":" << __LINE__ << ": " #expr "\n";      \
            std::abort();                                                                           \
        }                                                                                           \
    } while (0)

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

void test_16_zombie_infection_chain_and_medkit(const fs::path& dir) {
    zm::ZombieOutbreakEngine eng(1337ULL);
    std::vector<zm::ZombieCommand> cmds;

    // 1) Verify random NPC turn delay strictly lies in [5.0, 120.0] seconds and triggers fall + groan + bluing
    for (uint64_t i = 1; i <= 12; ++i) {
        cmds.clear();
        const bool ok = eng.infect_npc(1000ULL + i, {10.0f * static_cast<float>(i), 0.0f, 1.0f}, cmds);
        CHECK(ok);
        const auto* rec = eng.find_record(1000ULL + i);
        CHECK(rec != nullptr);
        CHECK(rec->stage == zm::PedInfectionStage::BittenTurning);
        CHECK(rec->turn_duration_sec >= 5.0 && rec->turn_duration_sec <= 120.0);
        bool saw_fall = false, saw_groan = false, saw_blue = false;
        for (const auto& c : cmds) {
            if (c.kind == zm::ZombieCommandKind::TriggerCollapseRagdoll) saw_fall = true;
            if (c.kind == zm::ZombieCommandKind::PlayPainGroan) saw_groan = true;
            if (c.kind == zm::ZombieCommandKind::UpdateBluingVisual) saw_blue = true;
        }
        CHECK(saw_fall && saw_groan && saw_blue);
    }

    // 2) Step simulation 125 seconds with one turning NPC present -> bluing ramps 0..1 and NPC converts to active zombie
    eng.reset(4242ULL);
    cmds.clear();
    CHECK(eng.infect_npc(5001ULL, {15.0f, 0.0f, 1.0f}, cmds));
    const double target_dur = eng.find_record(5001ULL)->turn_duration_sec;
    CHECK(target_dur >= 5.0 && target_dur <= 120.0);

    bool saw_convert = false;
    bool saw_groans_during_turn = false;
    bool saw_higher_bluing = false;
    std::vector<zm::PedSample> peds{
        {9001ULL, {0.0f, 0.0f, 1.0f}, true, true, zm::HeroId::Jason, false, false},
        {5001ULL, {15.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false},
    };
    for (int step = 0; step < 300; ++step) {
        cmds.clear();
        eng.tick(0.5, zm::HeroId::Jason, {0.0f, 0.0f, 1.0f}, 0.0f, peds, cmds);
        for (const auto& c : cmds) {
            if (c.kind == zm::ZombieCommandKind::PlayPainGroan) saw_groans_during_turn = true;
            if (c.kind == zm::ZombieCommandKind::UpdateBluingVisual && c.int_param >= 3) saw_higher_bluing = true;
            if (c.kind == zm::ZombieCommandKind::ConvertToZombie && c.entity_id == 5001ULL) saw_convert = true;
        }
        if (saw_convert) break;
    }
    CHECK(saw_groans_during_turn);
    CHECK(saw_higher_bluing);
    CHECK(saw_convert);
    CHECK(eng.is_zombie(5001ULL));

    // 3) 4 Zombie tiers (Shambler < Fast < Sprinter < Heavy) + 1 medkit COMPLETELY zeroes green bar
    eng.reset(777ULL);
    cmds.clear();
    CHECK(eng.promote_to_zombie_now(6001ULL, {1.0f, 0.0f, 1.0f}, zm::ZombieTier::Shambler, cmds));
    CHECK(eng.promote_to_zombie_now(6002ULL, {1.0f, 0.0f, 1.0f}, zm::ZombieTier::Heavy, cmds));
    cmds.clear();
    CHECK(eng.register_zombie_bite_on_hero(6001ULL, zm::HeroId::Jason, cmds));
    CHECK(eng.hero_infection_pct(zm::HeroId::Jason) == 16.0f);
    // Advance past bite grace window (1.4s) using normal 0.5s ticks (engine clamps single dt to 0.5s)
    for (int t = 0; t < 4; ++t) {
        eng.tick(0.5, zm::HeroId::Jason, {0.0f, 0.0f, 1.0f}, 0.0f,
                 {{6001ULL, {10.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false},
                  {6002ULL, {10.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false}}, cmds);
    }
    cmds.clear();
    CHECK(eng.register_zombie_bite_on_hero(6002ULL, zm::HeroId::Jason, cmds));
    CHECK(eng.hero_infection_pct(zm::HeroId::Jason) == 58.0f); // 16 + 42

    // Heavy zombie takes 2 headshots to kill
    cmds.clear();
    CHECK(!eng.register_headshot_on_zombie(6002ULL, cmds)); // 1st headshot survived
    CHECK(eng.register_headshot_on_zombie(6002ULL, cmds));  // 2nd headshot lethal!

    // Single medkit fully resets green bite bar to 0%
    CHECK(eng.medkit_count() == 2);
    CHECK(eng.use_medkit(zm::HeroId::Jason, false));
    CHECK(eng.hero_infection_pct(zm::HeroId::Jason) == 0.0f);
    CHECK(eng.medkit_count() == 1);

    // 4) Reaching 100% green bite meter triggers HeroSuccumbedToInfection
    bool succumbed_cmd = false;
    for (int i = 0; i < 4; ++i) {
        for (int t = 0; t < 4; ++t) {
            eng.tick(0.5, zm::HeroId::Jason, {0.0f, 0.0f, 1.0f}, 0.0f,
                     {{6002ULL, {20.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false}}, cmds);
        }
        cmds.clear();
        eng.register_zombie_bite_on_hero(6002ULL, zm::HeroId::Jason, cmds);
        for (const auto& c : cmds) {
            if (c.kind == zm::ZombieCommandKind::HeroSuccumbedToInfection) succumbed_cmd = true;
        }
    }
    CHECK(succumbed_cmd);
    CHECK(eng.hero_infection_pct(zm::HeroId::Jason) >= 100.0f);

    // 5) Multi-bite NPC collapse (3..6 bites required, NOT 1 bite!) + greedy meat-eating swarm!
    eng.reset(999ULL);
    cmds.clear();
    CHECK(eng.promote_to_zombie_now(8001ULL, {5.0f, 0.0f, 1.0f}, zm::ZombieTier::Shambler, cmds));
    CHECK(eng.promote_to_zombie_now(8002ULL, {8.0f, 0.0f, 1.0f}, zm::ZombieTier::Fast, cmds));
    cmds.clear();
    // 1st bite does NOT collapse survivor!
    CHECK(eng.register_zombie_bite_on_npc(8001ULL, 8100ULL, {6.0f, 0.0f, 1.0f}, false, cmds));
    CHECK(!eng.is_turning(8100ULL));
    // Keep biting until survivor hits their 3..6 bite collapse threshold
    int bites = 1;
    while (!eng.is_turning(8100ULL) && bites < 10) {
        cmds.clear();
        eng.register_zombie_bite_on_npc(8001ULL, 8100ULL, {6.0f, 0.0f, 1.0f}, false, cmds);
        ++bites;
    }
    CHECK(bites >= 3 && bites <= 6);
    CHECK(eng.is_turning(8100ULL));

    // Greedy meat-eating test: zombie 8002 is 2m from downed corpse 8100, while player is 18m away -> FEASTS!
    cmds.clear();
    eng.tick(0.25, zm::HeroId::Jason, {26.0f, 0.0f, 1.0f}, 0.0f,
             {{9999ULL, {26.0f, 0.0f, 1.0f}, true, true, zm::HeroId::Jason, false, false},
              {8002ULL, {8.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false},
              {8100ULL, {6.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false}}, cmds);
    CHECK(eng.find_record(8002ULL)->ai_state == zm::ZombieAiState::Feasting);
    // Now player walks closer (9.0f -> 1m from zombie 8002!) -> zombie abandons corpse and chases player!
    cmds.clear();
    eng.tick(0.25, zm::HeroId::Jason, {9.0f, 0.0f, 1.0f}, 0.0f,
             {{9999ULL, {9.0f, 0.0f, 1.0f}, true, true, zm::HeroId::Jason, false, false},
              {8002ULL, {8.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false},
              {8100ULL, {6.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false}}, cmds);
    CHECK(eng.find_record(8002ULL)->ai_state == zm::ZombieAiState::AttackBite ||
          eng.find_record(8002ULL)->ai_state == zm::ZombieAiState::Chase);

    // 6) 80/20 City Director ratio check (~80% zombies, ~20% armed survivors)
    eng.reset(12345ULL);
    int z_roles = 0, s_roles = 0;
    for (uint64_t i = 1; i <= 40; ++i) {
        cmds.clear();
        auto r = eng.classify_city_ped(20000ULL + i, {static_cast<float>(i), 0.0f, 1.0f}, false, cmds);
        if (r == zm::CityPedRole::Zombie) ++z_roles;
        else if (r == zm::CityPedRole::Survivor) ++s_roles;
    }
    CHECK(z_roles >= 24 && s_roles >= 4);

    // 7) Noise attraction: gunshot 60m away pulls distant Sprinter into InvestigateNoise
    eng.reset(888ULL);
    cmds.clear();
    CHECK(eng.promote_to_zombie_now(7001ULL, {60.0f, 0.0f, 1.0f}, zm::ZombieTier::Sprinter, cmds));
    eng.emit_noise({{0.0f, 0.0f, 1.0f}, 85.0f, 1.0f});
    cmds.clear();
    eng.tick(0.25, zm::HeroId::Jason, {0.0f, 0.0f, 1.0f}, 1.0f,
             {{7001ULL, {60.0f, 0.0f, 1.0f}, true, false, zm::HeroId::Jason, false, false}}, cmds);
    CHECK(eng.find_record(7001ULL)->ai_state == zm::ZombieAiState::InvestigateNoise);
    bool saw_move = false;
    for (const auto& c : cmds) {
        if (c.kind == zm::ZombieCommandKind::OrderMoveToCoord && c.entity_id == 7001ULL) saw_move = true;
    }
    CHECK(saw_move);

    // 6) SaveEngine persistence of hero infection_pct, medkits & weapons/ammo
    zm::SaveEngine saves(dir);
    zm::WorldSaveData wd{};
    wd.world_id = "zm-zombie-test";
    wd.jason.infection_pct = 46.5f;
    wd.jason.equipped_weapon = 0x298D4E30u;
    wd.jason.weapons = {{0x63701876u, 0x11223344u, 96}, {0x298D4E30u, 0x55667788u, 180}};
    wd.lucia.infection_pct = 18.0f;
    wd.lucia.equipped_weapon = 0x5875B5DCu;
    wd.lucia.weapons = {{0x5875B5DCu, 0x11223344u, 45}};
    wd.medkits = 3;
    CHECK(saves.save_slot("prof_z", 1, wd) == zm::SaveError::Ok);
    auto lr = saves.load_slot("prof_z", 1);
    CHECK(lr.status == zm::SaveError::Ok && lr.data.has_value());
    CHECK(std::fabs(lr.data->jason.infection_pct - 46.5f) < 0.01f);
    CHECK(std::fabs(lr.data->lucia.infection_pct - 18.0f) < 0.01f);
    CHECK(lr.data->medkits == 3);
    CHECK(lr.data->jason.equipped_weapon == 0x298D4E30u);
    CHECK(lr.data->jason.weapons.size() == 2u);
    CHECK(lr.data->jason.weapons[0].weapon_hash == 0x63701876u && lr.data->jason.weapons[0].ammo == 96);
    CHECK(lr.data->jason.weapons[1].weapon_hash == 0x298D4E30u && lr.data->jason.weapons[1].ammo == 180);
    CHECK(lr.data->lucia.equipped_weapon == 0x5875B5DCu && lr.data->lucia.weapons.size() == 1u);

    // 7) REVIEW-01 P0-05 regression test: 50 brand-new untracked NPCs bitten inside one tick() -> zero iterator UB!
    zm::ZombieOutbreakEngine stress;
    stress.reset(999);
    std::vector<zm::ZombieCommand> scmds;
    std::vector<zm::PedSample> ssamples;
    ssamples.push_back({1u, {0.0f, 0.0f, 0.0f}, true, true, zm::HeroId::Jason, false, false, 100, 100});
    for (uint64_t i = 0; i < 16; ++i) {
        const uint64_t zid = 1000u + i;
        stress.promote_to_zombie_now(zid, {10.0f + static_cast<float>(i) * 0.2f, 0.0f, 0.0f}, zm::ZombieTier::Runner, scmds);
        ssamples.push_back({zid, {10.0f + static_cast<float>(i) * 0.2f, 0.0f, 0.0f}, true, false, zm::HeroId::Jason, false, false, 100, 100});
    }
    for (uint64_t j = 0; j < 50; ++j) {
        const uint64_t nid = 5000u + j;
        ssamples.push_back({nid, {10.5f + static_cast<float>(j % 16) * 0.2f, 0.1f, 0.0f}, true, false, zm::HeroId::Jason, false, false, 80, 100});
    }
    stress.tick(0.25, zm::HeroId::Jason, {0.0f, 0.0f, 0.0f}, 0.2f, ssamples, scmds);
    CHECK(stress.records().size() >= 16u);

    std::cout << "[PASS] Test 16: ZombieOutbreakEngine 4 tiers, 80/20, feasting, P0-05 rehash safety, green bar, medkits, weapons & save\n";
}

// Test 17: Container Inventory, Physical Bags (Drop/Pickup/Transfer/Partner), R04 Interruptible Food & Save Roundtrip
void test_17_inventory_bags_and_interruptible_food(const fs::path& dir) {
    zm::InventoryEngine inv;
    const uint32_t jp = inv.pockets_id(zm::HeroId::Jason);
    const uint32_t jb = inv.equipped_bag_id(zm::HeroId::Jason);
    const uint32_t lb = inv.equipped_bag_id(zm::HeroId::Lucia);
    CHECK(jp != 0 && jb != 0 && lb != 0);

    // 1) R04: Refuse eating at 100% HP (no accidental waste!)
    std::string msg;
    const auto* pock = inv.find_container(jp);
    CHECK(pock && !pock->items.empty());
    size_t energy_idx = 999;
    for (size_t i = 0; i < pock->items.size(); ++i) {
        if (pock->items[i].type == zm::ItemType::EnergyDrink) { energy_idx = i; break; }
    }
    CHECK(energy_idx != 999);
    CHECK(!inv.begin_consume(zm::HeroId::Jason, jp, energy_idx, 100.0f, 100.0f, 0.0f, 10.0, 20.0, 5.0, &msg));
    CHECK(inv.count_item_for_hero(zm::HeroId::Jason, zm::ItemType::EnergyDrink) == 2);

    // 2) R04: Start eating when injured, interrupt by moving -> item NOT wasted!
    CHECK(inv.begin_consume(zm::HeroId::Jason, jp, energy_idx, 60.0f, 100.0f, 0.0f, 10.0, 20.0, 5.0, &msg));
    CHECK(inv.active_consumption().active);
    auto c1 = inv.tick_consume(0.8, 10.0, 20.0, 5.0, false, &msg);
    CHECK(!c1.has_value() && inv.active_consumption().active);
    auto c2 = inv.tick_consume(0.2, 12.5, 20.0, 5.0, false, &msg); // moved 2.5m -> interrupted!
    CHECK(!c2.has_value() && !inv.active_consumption().active);
    CHECK(inv.count_item_for_hero(zm::HeroId::Jason, zm::ItemType::EnergyDrink) == 2); // still 2!

    // 3) Complete uninterrupted consumption -> item spent, HP/stamina effect returned
    CHECK(inv.begin_consume(zm::HeroId::Jason, jp, energy_idx, 60.0f, 100.0f, 0.0f, 10.0, 20.0, 5.0, &msg));
    auto c3 = inv.tick_consume(2.1, 10.1, 20.0, 5.0, false, &msg);
    CHECK(c3.has_value() && c3->hp_restore > 10.0f && c3->stamina_restore > 0.4f);
    CHECK(inv.count_item_for_hero(zm::HeroId::Jason, zm::ItemType::EnergyDrink) == 1);

    // 4) Transfer Pockets -> Bag & Hero -> Partner
    CHECK(inv.transfer_one_item(jp, energy_idx, jb, &msg));
    CHECK(inv.transfer_one_to_partner(zm::HeroId::Jason, jb, 0, &msg));

    // 5) Drop physical backpack into world -> all items stay inside -> pick up new DuffleBag -> swap seamlessly!
    uint32_t dropped_id = 0;
    CHECK(inv.drop_equipped_bag(zm::HeroId::Jason, 100.0, 200.0, 7.0, &dropped_id, &msg));
    CHECK(dropped_id == jb && inv.equipped_bag_id(zm::HeroId::Jason) == 0);
    double d_out = 0.0;
    CHECK(inv.find_nearest_dropped_bag(101.0, 200.0, 7.0, 4.0, &d_out) == dropped_id);

    const uint32_t duffle = inv.spawn_bag_in_world(zm::BagTier::DuffleBag, 102.0, 200.0, 7.0, "Большая сумка");
    CHECK(inv.add_item_to_container(duffle, zm::ItemType::RationBread, 3));
    CHECK(inv.pickup_world_bag(zm::HeroId::Jason, duffle, 102.0, 200.0, 7.0, &msg));
    CHECK(inv.equipped_bag_id(zm::HeroId::Jason) == duffle);

    // 5b) RE-Q + v0.3.0 Vehicle Trunk container test (seeded loot, take-one-to-hero, eVehicleClass -> slots!)
    CHECK(zm::InventoryEngine::trunk_slots_for_vehicle_class(8) == 0);  // Motorcycle = 0
    CHECK(zm::InventoryEngine::trunk_slots_for_vehicle_class(2) == 8);  // SUV = 8
    const uint32_t trunk_id = inv.get_or_create_vehicle_trunk(0xABCDEF1234ULL, 8, "Багажник SUV", true);
    CHECK(trunk_id != 0);
    const int seeded_slots = inv.find_container(trunk_id)->used_slots();
    CHECK(seeded_slots >= 2); // deterministic apocalypse trunk loot seeded automatically!
    const auto acc_with_trunk = inv.accessible_containers_for_hero(zm::HeroId::Jason, false, trunk_id);
    CHECK(acc_with_trunk.size() == 3u); // Pockets + Duffle + VehicleTrunk
    CHECK(inv.take_one_item_from_trunk_to_hero(trunk_id, 0, zm::HeroId::Jason, &msg));
    CHECK(inv.transfer_one_item(duffle, 0, trunk_id, &msg));

    // 5c) v0.3.0 1-Weapon Storage inside Bag (max 1 gun enforced!) + Scattered Ammo & Wood/Metal spending!
    CHECK(!inv.find_container(duffle)->has_stored_weapon());
    CHECK(inv.store_weapon_in_bag(duffle, 0x63701876u, 0x11223344u, 24, "Пистолет 9мм", &msg));
    CHECK(inv.find_container(duffle)->has_stored_weapon());
    // Attempting to store a 2nd gun MUST fail (strict 1-weapon limit per bag!)
    CHECK(!inv.store_weapon_in_bag(duffle, 0x298D4E30u, 0x55667788u, 30, "Карабин", &msg));
    // Add scattered ammo & building materials
    CHECK(inv.add_item_to_hero(zm::HeroId::Jason, zm::ItemType::AmmoPistol, 2));
    CHECK(inv.add_item_to_hero(zm::HeroId::Jason, zm::ItemType::WoodScrap, 3));
    CHECK(inv.add_item_to_hero(zm::HeroId::Jason, zm::ItemType::MetalScrap, 2));
    CHECK(zm::InventoryEngine::item_spec(zm::ItemType::AmmoPistol).is_ammo);
    CHECK(zm::InventoryEngine::item_spec(zm::ItemType::AmmoPistol).ammo_rounds == 12);
    CHECK(inv.spend_hero_materials(zm::HeroId::Jason, 2, 1));

    // 6) Full SaveEngine roundtrip of v2| inventory_blob (including 1 stored gun in bag!), fuel_cans, survival_day & safehouse_kv
    zm::SaveEngine saves(dir);
    zm::WorldSaveData wd{};
    wd.world_id = "zm-inv-test";
    wd.fuel_cans = 4;
    wd.survival_day = 7;
    wd.safehouse_kv = "v=1;tier=2;wood=5;metal=4;fuel=1;med=1;gfuel=50.00";
    wd.inventory_blob = inv.serialize_blob();
    CHECK(wd.inventory_blob.rfind("v2|", 0) == 0);
    CHECK(saves.save_slot("prof_inv", 1, wd) == zm::SaveError::Ok);

    auto lr = saves.load_slot("prof_inv", 1);
    CHECK(lr.status == zm::SaveError::Ok && lr.data.has_value());
    CHECK(lr.data->fuel_cans == 4 && lr.data->survival_day == 7);
    CHECK(lr.data->safehouse_kv == wd.safehouse_kv);
    zm::InventoryEngine restored;
    CHECK(restored.deserialize_blob(lr.data->inventory_blob));
    CHECK(restored.equipped_bag_id(zm::HeroId::Jason) == duffle);
    CHECK(restored.find_container(duffle)->has_stored_weapon());
    uint32_t rw = 0, ra = 0; int32_t rammo = 0; std::string rname;
    CHECK(restored.take_weapon_from_bag(duffle, rw, ra, rammo, rname, &msg));
    CHECK(rw == 0x63701876u && ra == 0x11223344u && rammo == 24 && !restored.find_container(duffle)->has_stored_weapon());
    CHECK(restored.find_nearest_dropped_bag(100.5, 200.0, 7.0, 3.0) == dropped_id);
    CHECK(restored.count_item_for_hero(zm::HeroId::Jason, zm::ItemType::RationBread) >= 2);
    CHECK(restored.count_item_for_hero(zm::HeroId::Jason, zm::ItemType::AmmoPistol) >= 2);

    std::cout << "[PASS] Test 17: InventoryEngine v0.3.0 radial bags, 1-gun storage, ammo, seeded vehicle trunk, R04 food & v2 save\n";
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
    test_16_zombie_infection_chain_and_medkit(tmp / "t16");
    test_17_inventory_bags_and_interruptible_food(tmp / "t17");

    fs::remove_all(tmp, ec);
    std::cout << "ALL C++ ADR-001 / SAVEENGINE / FSM / ZOMBIE / INVENTORY TESTS PASSED\n";
    return 0;
}
