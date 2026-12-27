#include "zm_menu_fsm.hpp"
#include "zm_save_engine.hpp"

#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;

namespace {

zm::WorldSaveData make_sample(const std::string& world_id, const std::string& district, double x, double y, double z, zm::HeroId hero) {
    zm::WorldSaveData d{};
    d.world_id = world_id;
    d.format_version = zm::kSaveFormatVersion;
    d.saved_at_utc = "2026-12-27T17:00:00Z";
    d.game_time_minutes = 540;
    d.active_hero = hero;
    d.district = district;
    d.jason = {100.0f, x, y, z, 1.25f, true};
    d.lucia = {100.0f, x + 1.5, y, z, 2.75f, true};
    d.saved_from_vehicle = false;
    return d;
}

void test_profile_and_slot_isolation(const fs::path& root) {
    zm::SaveEngine eng(root);

    // Undefined / shared / traversal profile IDs MUST be rejected
    assert(eng.save_slot("", 1, make_sample("w", "d", 0, 0, 0, zm::HeroId::Jason)) == zm::SaveError::InvalidProfileId);
    assert(eng.save_slot("default", 1, make_sample("w", "d", 0, 0, 0, zm::HeroId::Jason)) == zm::SaveError::InvalidProfileId);
    assert(eng.save_slot("../escape", 1, make_sample("w", "d", 0, 0, 0, zm::HeroId::Jason)) == zm::SaveError::InvalidProfileId);
    assert(!eng.get_last_good_slot("default").has_value());

    // Two worlds in Profile A (slot 1 at landmark, slot 2 at house)
    const auto w_a1 = make_sample("world-a1", "Vice Beach", 120.5, 440.25, 12.0, zm::HeroId::Jason);
    const auto w_a2 = make_sample("world-a2", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Lucia);
    assert(eng.save_slot("Profile_A", 1, w_a1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_A", 2, w_a2) == zm::SaveError::Ok);

    // Profile B is completely independent (no cross-profile "latest" discovery!)
    assert(!eng.get_last_good_slot("Profile_B").has_value());
    assert(eng.load_continue("Profile_B").status == zm::SaveError::EmptySlot);

    const auto w_b1 = make_sample("world-b1", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason);
    assert(eng.save_slot("Profile_B", 1, w_b1) == zm::SaveError::Ok);

    // Verify Profile A slot 1 and slot 2 remained untouched
    const auto loaded_a1 = eng.load_slot("Profile_A", 1);
    const auto loaded_a2 = eng.load_slot("Profile_A", 2);
    const auto loaded_b1 = eng.load_slot("Profile_B", 1);
    assert(loaded_a1.status == zm::SaveError::Ok && loaded_a1.data->district == "Vice Beach");
    assert(loaded_a2.status == zm::SaveError::Ok && loaded_a2.data->district == "Key Lento" && loaded_a2.data->active_hero == zm::HeroId::Lucia);
    assert(loaded_b1.status == zm::SaveError::Ok && loaded_b1.data->world_id == "world-b1");
    std::cout << "[PASS] test_profile_and_slot_isolation\n";
}

void test_crash_corruption_backup_and_newer_version(const fs::path& root) {
    zm::SaveEngine eng(root);

    // First valid write -> second valid write creates .bak of first
    const auto v1 = make_sample("world-rec", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason);
    const auto v2 = make_sample("world-rec", "Ocean View", 500.0, 900.0, 8.0, zm::HeroId::Lucia);
    assert(eng.save_slot("Profile_Rec", 1, v1) == zm::SaveError::Ok);
    assert(eng.save_slot("Profile_Rec", 1, v2) == zm::SaveError::Ok);

    // Simulate interrupted temp write (truncated .tmp left behind) -> primary stays valid
    const auto sdir = eng.slot_dir("Profile_Rec", 1);
    {
        std::ofstream bad_tmp(sdir / "world.zmsave.tmp", std::ios::binary);
        bad_tmp << "magic=ZMSV\ntruncated";
    }
    const auto ok_after_tmp = eng.load_slot("Profile_Rec", 1);
    assert(ok_after_tmp.status == zm::SaveError::Ok && ok_after_tmp.data->district == "Ocean View");

    // Corrupt primary file -> must detect corruption & offer backup (v1)
    {
        std::ofstream corrupt(sdir / "world.zmsave", std::ios::binary | std::ios::trunc);
        corrupt << "CORRUPTED_PRIMARY_BYTES";
    }
    const auto without_rec = eng.load_slot("Profile_Rec", 1, false);
    assert(without_rec.status == zm::SaveError::CorruptedPrimaryBackupAvailable);

    const auto with_rec = eng.load_slot("Profile_Rec", 1, true);
    assert(with_rec.status == zm::SaveError::Ok && with_rec.recovered_from_backup);
    assert(with_rec.data->district == "Key Lento");

    // Corrupt backup too -> BOTH files remain preserved untouched on disk and status is BothCorrupted
    {
        std::ofstream corrupt_bak(sdir / "world.zmsave.bak", std::ios::binary | std::ios::trunc);
        corrupt_bak << "CORRUPTED_BACKUP_BYTES";
    }
    const auto both_bad = eng.load_slot("Profile_Rec", 1, true);
    assert(both_bad.status == zm::SaveError::BothCorrupted);
    assert(fs::exists(sdir / "world.zmsave"));
    assert(fs::exists(sdir / "world.zmsave.bak"));

    // Newer format version protection: refuse to overwrite slot 2 written by format_version=99
    auto future_data = make_sample("world-future", "Future", 1, 2, 3, zm::HeroId::Jason);
    future_data.format_version = 99;
    const auto s2 = eng.slot_dir("Profile_Rec", 2);
    fs::create_directories(s2);
    {
        std::ofstream f(s2 / "world.zmsave", std::ios::binary);
        f << zm::SaveEngine::serialize_record(future_data);
    }
    assert(eng.inspect_slot("Profile_Rec", 2).status == zm::SaveError::NewerFormatVersion);
    assert(eng.save_slot("Profile_Rec", 2, v1) == zm::SaveError::NewerFormatVersion);
    std::cout << "[PASS] test_crash_corruption_backup_and_newer_version\n";
}

void test_menu_fsm_fail_closed_and_verified_flow(const fs::path& root) {
    zm::SaveEngine eng(root);

    // 1. Fail-closed mode (Conditions A/B/C unverified) MUST block launching world
    zm::RuntimeSafetyCapabilities unverified{};
    zm::ZombieMenuFsm blocked_fsm(eng, "Profile_FSM", unverified);
    assert(blocked_fsm.select_zombie_mode_from_main().accepted);
    assert(blocked_fsm.open_new_game().accepted);
    const auto blocked = blocked_fsm.pick_new_game_slot(1);
    assert(!blocked.accepted && blocked.state == zm::MenuState::BlockedSafety);
    assert(blocked_fsm.press_back().state == zm::MenuState::MainMenu);

    // 2. Verified capabilities flow: New Game -> Loading input lock -> Save -> Overwrite Cancel -> Death -> Reload
    zm::RuntimeSafetyCapabilities verified{true, true, true, true};
    zm::ZombieMenuFsm fsm(eng, "Profile_FSM", verified);
    assert(!fsm.can_continue());
    assert(fsm.select_zombie_mode_from_main().accepted);
    assert(fsm.open_new_game().accepted);
    assert(fsm.pick_new_game_slot(1).state == zm::MenuState::Loading);
    assert(fsm.is_input_locked());
    // Duplicate press during Loading is ignored
    assert(!fsm.pick_new_game_slot(1).accepted);

    const auto start_snap = make_sample("world-fsm-1", "Key Lento", 875.0, 1649.0, 6.5, zm::HeroId::Jason);
    assert(fsm.complete_world_load(start_snap).state == zm::MenuState::InWorld);
    assert(fsm.can_continue());

    // Pause -> Save & Exit
    assert(fsm.open_pause().state == zm::MenuState::PauseMenu);
    const auto moved_snap = make_sample("world-fsm-1", "Starfish Point", 1020.0, 1800.0, 7.0, zm::HeroId::Jason);
    assert(fsm.pause_save_and_exit(moved_snap, true).state == zm::MenuState::MainMenu);

    // Overwrite confirmation cancel must preserve existing slot 1
    assert(fsm.select_zombie_mode_from_main().accepted);
    assert(fsm.open_new_game().accepted);
    assert(fsm.pick_new_game_slot(1).state == zm::MenuState::OverwriteConfirm);
    assert(fsm.confirm_overwrite(false).state == zm::MenuState::NewGameSlotSelect);
    assert(eng.load_slot("Profile_FSM", 1).data->district == "Starfish Point");

    // Continue -> Death -> Reload last good (never campaign)
    assert(fsm.press_back().state == zm::MenuState::ZombieSubmenu);
    assert(fsm.press_continue().state == zm::MenuState::Loading);
    assert(fsm.complete_world_load(moved_snap).state == zm::MenuState::InWorld);
    assert(fsm.on_player_death().state == zm::MenuState::DeathPrompt);
    assert(fsm.death_reload_last_good().state == zm::MenuState::Loading);
    std::cout << "[PASS] test_menu_fsm_fail_closed_and_verified_flow\n";
}

} // namespace

int main() {
    const fs::path tmp = fs::temp_directory_path() / "zm_cpp_tests_v002";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    test_profile_and_slot_isolation(tmp / "t1");
    test_crash_corruption_backup_and_newer_version(tmp / "t2");
    test_menu_fsm_fail_closed_and_verified_flow(tmp / "t3");

    fs::remove_all(tmp, ec);
    std::cout << "ALL C++ ZM-02/FSM TESTS PASSED\n";
    return 0;
}
