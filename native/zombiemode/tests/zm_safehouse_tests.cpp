#include "zm_safehouse_engine.hpp"

#include <cmath>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(expr)                                                                      \
    do {                                                                                 \
        if (!(expr)) {                                                                   \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << "  " #expr "\n";    \
            ++g_failures;                                                                \
        }                                                                                \
    } while (false)

zm::SafehouseConfig zero_cfg() {
    zm::SafehouseConfig c{};
    c.anchor = {0.0f, 0.0f, 0.0f};
    c.door_local_s = 0.0f;
    c.door_local_t = 0.0f;
    c.driveway_center_t = 0.0f;
    return c;
}

zm::SafehouseTickInput tick_in(float px, float py, bool night = false) {
    zm::SafehouseTickInput in{};
    in.player_pos = {px, py, 0.0f};
    in.in_world = true;
    in.player_alive = true;
    in.is_night = night;
    in.road_valid = true;
    in.road_dir = {1.0f, 0.0f, 0.0f};
    in.yard_ground_valid = true;
    in.yard_ground_z = 0.0f;
    return in;
}

int count_cmds(const std::vector<zm::SafehouseCommand>& cmds, zm::SafehouseCommandKind kind) {
    int n = 0;
    for (const auto& c : cmds) {
        if (c.kind == kind) ++n;
    }
    return n;
}

const zm::SafehouseSegmentState* find_role(const zm::SafehouseFortificationEngine& e, zm::SafehousePropRole role) {
    for (uint32_t i = 0; i < e.segment_count(); ++i) {
        if (e.segments()[i].role == role) return &e.segments()[i];
    }
    return nullptr;
}

void spawn_until_all(zm::SafehouseFortificationEngine& e, const zm::SafehouseTickInput& in, int max_ticks = 20) {
    std::vector<zm::SafehouseCommand> cmds;
    for (int t = 0; t < max_ticks; ++t) {
        cmds.clear();
        e.tick(0.1, in, cmds);
    }
}

void test_catalog_hashes() {
    size_t n = 0;
    const zm::FortificationPropSpec* all = zm::all_fortification_prop_specs(n);
    CHECK(all != nullptr);
    CHECK(n == 25u);
    for (size_t i = 0; i < n; ++i) {
        CHECK(all[i].model_hash != 0ULL);
        CHECK(all[i].model_name != nullptr && all[i].model_name[0] != '\0');
        CHECK(all[i].footprint_radius_m > 0.0f);
    }
    CHECK(zm::fortification_prop_spec(zm::SafehousePropRole::BarrierConcrete)->model_hash == 0x998B1D3CEC399C07ULL);
    CHECK(zm::fortification_prop_spec(zm::SafehousePropRole::Generator)->model_hash == 0xBD3C418C20AA936DULL);
    CHECK(zm::fortification_prop_spec(zm::SafehousePropRole::FireBarrel)->model_hash == 0x594066C8AE7FEC66ULL);
    CHECK(zm::fortification_prop_spec(zm::SafehousePropRole::Count) == nullptr);
    std::cout << "[PASS] test_catalog_hashes\n";
}

void test_clearance_and_road_basis() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    CHECK(e.segment_count() == 30u);
    CHECK(e.validate_layout_clearance());
    CHECK(e.config().driveway_half_width_m * 2.0f >= 4.8f);

    // Door exclusion: a prop centered 2.7 m from the door with 0.5 m radius intrudes into the 2.6 m dome.
    CHECK(!e.validate_prop_clearance({2.70f, 0.0f, 0.0f}, 0.5f));
    CHECK(!e.validate_prop_clearance({0.0f, 0.0f, 0.0f}, 0.2f));
    // Driveway exclusion: even a far-out barrier may not sit in the 5.0 m car corridor.
    CHECK(!e.validate_prop_clearance({6.0f, 2.7f, 0.0f}, 0.5f));
    // Safe spot outside both: 4 m lateral, 6 m toward the street.
    CHECK(e.validate_prop_clearance({6.0f, 4.2f, 0.0f}, 0.5f));

    // Rotate the yard basis by 90 degrees: geometry must rotate and remain clear of door/driveway.
    e.set_road_basis(0.0f, 1.0f);
    CHECK(e.validate_layout_clearance());
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage != nullptr) {
        // local (s=2.8, t=-3.6) with front=(0,1), right=(1,0) -> world (x=-3.6, y=2.8)
        CHECK(std::fabs(storage->pos.x - (-3.6f)) < 0.01f);
        CHECK(std::fabs(storage->pos.y - 2.8f) < 0.01f);
    }
    std::cout << "[PASS] test_clearance_and_road_basis\n";
}

void test_upgrade_0_to_3() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    CHECK(e.state().tier == zm::SafehouseTier::Tier0);
    CHECK(e.unlocked_segment_count() == 0u);
    std::vector<zm::SafehouseCommand> cmds;
    CHECK(!e.try_upgrade_tier(zm::SafehouseTier::Tier2, {0.0f, 0.0f, 0.0f}, cmds)); // cannot skip a tier

    e.add_scavenged_materials(20, 20, 4, 0);
    CHECK(e.state().resources.wood_scrap == 22);
    CHECK(e.state().resources.metal_scrap == 21);
    CHECK(e.state().resources.fuel_cans == 2); // Tier 0 capacity is 2; Tier 1 unlocks +50% (3)

    cmds.clear();
    // Tier 0 -> 1 at the house reference.
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));
    CHECK(e.state().tier == zm::SafehouseTier::Tier1);
    CHECK(e.unlocked_segment_count() == 8u);
    CHECK(e.state().resources.wood_scrap == 18);
    CHECK(e.state().resources.metal_scrap == 19);
    CHECK(e.state().resources.fuel_cans == 2);
    CHECK(zm::SafehouseFortificationEngine::medkit_capacity(zm::SafehouseTier::Tier1) == 3); // +50% vs Tier 0
    CHECK(zm::SafehouseFortificationEngine::fuel_can_capacity(zm::SafehouseTier::Tier1) == 3);
    CHECK(e.add_scavenged_materials(0, 0, 2, 0)); // Tier 1 storage now holds 3 cans
    CHECK(e.state().resources.fuel_cans == 3);

    cmds.clear();
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::SpawnProp) <= 2);
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage == nullptr) return;
    CHECK(e.is_segment_active(storage->id));

    const zm::SafehouseVec3 near_storage = storage->pos;
    cmds.clear();
    CHECK(!e.try_upgrade_tier(zm::SafehouseTier::Tier2, {30.0f, 30.0f, 0.0f}, cmds)); // must be at storage/workbench
    CHECK(e.state().tier == zm::SafehouseTier::Tier1);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier2, near_storage, cmds));
    CHECK(e.state().tier == zm::SafehouseTier::Tier2);
    CHECK(e.unlocked_segment_count() == 18u);
    CHECK(e.state().resources.wood_scrap == 12);
    CHECK(e.state().resources.metal_scrap == 13);
    CHECK(e.state().resources.fuel_cans == 2);
    CHECK(e.state().generator_fuel_pct >= 50.0f);

    cmds.clear();
    e.tick(0.1, tick_in(near_storage.x, near_storage.y), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier3, near_storage, cmds));
    CHECK(e.state().tier == zm::SafehouseTier::Tier3);
    CHECK(e.unlocked_segment_count() == 30u);
    CHECK(e.state().resources.wood_scrap == 4);
    CHECK(e.state().resources.metal_scrap == 3);
    CHECK(e.state().resources.fuel_cans == 0);
    CHECK(e.state().resources.medkits == 1);
    std::cout << "[PASS] test_upgrade_0_to_3\n";
}

void test_streaming_140_spawn_and_185_despawn() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    std::vector<zm::SafehouseCommand> cmds;
    e.add_scavenged_materials(4, 2, 0, 0);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));

    // 139.9 m: stream in, at most 2 creates per tick, exactly 8 props after 4 ticks.
    cmds.clear();
    e.tick(0.1, tick_in(139.9f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::SpawnProp) == 2);
    CHECK(e.state().active_props == 2u);
    for (int i = 0; i < 3; ++i) {
        cmds.clear();
        e.tick(0.1, tick_in(139.9f, 0.0f), cmds);
        CHECK(count_cmds(cmds, zm::SafehouseCommandKind::SpawnProp) <= 2);
    }
    CHECK(e.state().active_props == 8u);
    cmds.clear();
    e.tick(0.1, tick_in(139.9f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::SpawnProp) == 0);

    // 180 m: hysteresis window - keep everything, spawn nothing.
    cmds.clear();
    e.tick(0.1, tick_in(180.0f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 0);
    CHECK(e.state().active_props == 8u);

    // 186 m: guaranteed teardown of all 8 props; repeated tick emits nothing (no leaks/duplicates).
    cmds.clear();
    e.tick(0.1, tick_in(186.0f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 8);
    CHECK(e.state().active_props == 0u);
    cmds.clear();
    e.tick(0.1, tick_in(186.0f, 0.0f), cmds);
    CHECK(cmds.empty());

    // Death at the yard: same guaranteed teardown of all 8 spawned props.
    cmds.clear();
    for (int i = 0; i < 4; ++i) e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.state().active_props == 8u);
    zm::SafehouseTickInput dead = tick_in(0.0f, 0.0f);
    dead.player_alive = false;
    cmds.clear();
    e.tick(0.1, dead, cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 8);
    CHECK(e.state().active_props == 0u);
    std::cout << "[PASS] test_streaming_140_spawn_and_185_despawn\n";
}

void test_attack_breach_and_repair() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    std::vector<zm::SafehouseCommand> cmds;
    e.add_scavenged_materials(30, 30, 5, 0);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage == nullptr) return;
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier2, storage->pos, cmds));
    spawn_until_all(e, tick_in(0.0f, 0.0f));
    CHECK(e.state().active_props == 18u);

    uint16_t barrier_id = 0xFFFFu;
    for (uint32_t i = 0; i < e.segment_count(); ++i) {
        const auto& s = e.segments()[i];
        if (s.role == zm::SafehousePropRole::BarrierConcrete && s.required_tier == zm::SafehouseTier::Tier2 && e.is_segment_active(s.id)) {
            barrier_id = s.id;
            break;
        }
    }
    CHECK(barrier_id != 0xFFFFu);
    if (barrier_id == 0xFFFFu) return;

    // Tier 3 segment is still locked and cannot be attacked yet.
    uint16_t locked_id = 0xFFFFu;
    for (uint32_t i = 0; i < e.segment_count(); ++i) {
        if (e.segments()[i].required_tier == zm::SafehouseTier::Tier3 && e.segments()[i].attackable) {
            locked_id = e.segments()[i].id;
            break;
        }
    }
    CHECK(locked_id != 0xFFFFu);
    CHECK(!e.apply_zombie_attack_on_segment(locked_id, 25.0f, cmds));

    cmds.clear();
    CHECK(e.apply_zombie_attack_on_segment(barrier_id, 60.0f, cmds));
    CHECK(std::fabs(e.segment(barrier_id)->integrity_hp - 40.0f) < 0.01f);
    CHECK(!e.segment(barrier_id)->destroyed);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 0);

    cmds.clear();
    CHECK(e.apply_zombie_attack_on_segment(barrier_id, 50.0f, cmds));
    CHECK(e.segment(barrier_id)->destroyed);
    CHECK(!e.is_segment_active(barrier_id));
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 1);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::ShowSubtitle) == 1);

    // Attack raises the internal alarm -> next tick auto-locks the door for Tier 1+.
    cmds.clear();
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::SetDoorLock) == 1);
    CHECK(e.state().door_locked);

    // Repair the breached concrete barrier at the storage crate: cost 1 wood + 2 metal, +50 HP.
    const int wood_before = e.state().resources.wood_scrap;
    const int metal_before = e.state().resources.metal_scrap;
    cmds.clear();
    CHECK(e.try_repair_damaged(storage->pos, cmds, barrier_id));
    CHECK(std::fabs(e.segment(barrier_id)->integrity_hp - 50.0f) < 0.01f);
    CHECK(!e.segment(barrier_id)->destroyed);
    CHECK(e.state().resources.wood_scrap == wood_before - 1);
    CHECK(e.state().resources.metal_scrap == metal_before - 2);

    cmds.clear();
    int spawn_cmds = 0;
    for (int t = 0; t < 6 && !e.is_segment_active(barrier_id); ++t) {
        e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
        spawn_cmds += count_cmds(cmds, zm::SafehouseCommandKind::SpawnProp);
        cmds.clear();
    }
    CHECK(e.is_segment_active(barrier_id));
    CHECK(spawn_cmds >= 1);
    std::cout << "[PASS] test_attack_breach_and_repair\n";
}

void test_fire_ptfx_and_fuel_drain() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    std::vector<zm::SafehouseCommand> cmds;
    e.add_scavenged_materials(30, 30, 5, 0);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage == nullptr) return;
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier2, storage->pos, cmds));

    int starts = 0;
    int stops = 0;
    for (int t = 0; t < 15; ++t) {
        cmds.clear();
        e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
        starts += count_cmds(cmds, zm::SafehouseCommandKind::StartFirePtfx);
        stops += count_cmds(cmds, zm::SafehouseCommandKind::StopFirePtfx);
    }
    CHECK(e.state().active_props == 18u);
    CHECK(starts == 1);
    CHECK(stops == 0);
    CHECK(e.state().active_fires == 1u);

    // Night fuel drain: 0.10 %/s, after 600 simulated seconds = 60% -> 50 - 60 clamped to 0, fire stops.
    const float before = e.state().generator_fuel_pct;
    CHECK(before > 0.0f);
    for (int t = 0; t < 1200; ++t) {
        cmds.clear();
        e.tick(0.5, tick_in(0.0f, 0.0f, true), cmds);
        stops += count_cmds(cmds, zm::SafehouseCommandKind::StopFirePtfx);
    }
    CHECK(e.state().generator_fuel_pct <= 0.001f);
    CHECK(e.state().active_fires == 0u);
    CHECK(stops == 1);

    // Despawn must also stop any still-active fire.
    e.add_scavenged_materials(0, 0, 1, 0);
    cmds.clear();
    CHECK(e.try_refuel_generator(storage->pos, cmds));
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.state().active_fires == 1u);
    cmds.clear();
    e.tick(0.1, tick_in(186.0f, 0.0f), cmds);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::DespawnProp) == 18);
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::StopFirePtfx) == 1);
    CHECK(e.state().active_fires == 0u);
    std::cout << "[PASS] test_fire_ptfx_and_fuel_drain\n";
}

void test_heal_and_workbench() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    std::vector<zm::SafehouseCommand> cmds;
    e.add_scavenged_materials(30, 30, 5, 2);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage == nullptr) return;
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier2, storage->pos, cmds));
    CHECK(e.add_scavenged_materials(0, 0, 2, 0)); // Tier 2 fuel capacity is 4; top up for the Tier 3 fuel cost
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier3, storage->pos, cmds));
    spawn_until_all(e, tick_in(0.0f, 0.0f));
    CHECK(e.state().active_props == 30u);

    const zm::SafehouseSegmentState* med = find_role(e, zm::SafehousePropRole::MedTable);
    const zm::SafehouseSegmentState* toolbox = find_role(e, zm::SafehousePropRole::Toolbox);
    CHECK(med != nullptr && toolbox != nullptr);
    if (med == nullptr || toolbox == nullptr) return;

    const int med_before = e.state().resources.medkits;
    cmds.clear();
    CHECK(e.try_heal_at_med_table(med->pos, 35.0f, 100.0f, cmds));
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::HealAtMedTable) == 1);
    CHECK(e.state().resources.medkits == med_before - 1);

    const float gen_before = e.state().generator_fuel_pct;
    cmds.clear();
    CHECK(e.try_refuel_at_workbench(toolbox->pos, true, cmds));
    CHECK(count_cmds(cmds, zm::SafehouseCommandKind::RefuelAtWorkbench) == 1);
    CHECK(std::fabs(e.state().generator_fuel_pct - (gen_before - 5.0f)) < 0.01f);
    // 20 s cooldown: a second immediate call is refused.
    cmds.clear();
    CHECK(!e.try_refuel_at_workbench(toolbox->pos, true, cmds));
    std::cout << "[PASS] test_heal_and_workbench\n";
}

void test_serialization_roundtrip() {
    zm::SafehouseFortificationEngine e;
    e.configure(zero_cfg());
    e.set_road_basis(1.0f, 0.0f);
    std::vector<zm::SafehouseCommand> cmds;
    e.add_scavenged_materials(30, 30, 5, 0);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier1, {0.0f, 0.0f, 0.0f}, cmds));
    const zm::SafehouseSegmentState* storage = find_role(e, zm::SafehousePropRole::StorageCrate);
    CHECK(storage != nullptr);
    if (storage == nullptr) return;
    e.tick(0.1, tick_in(0.0f, 0.0f), cmds);
    CHECK(e.try_upgrade_tier(zm::SafehouseTier::Tier2, storage->pos, cmds));

    uint16_t barrier = 0xFFFFu;
    for (uint32_t i = 0; i < e.segment_count(); ++i) {
        if (e.segments()[i].role == zm::SafehousePropRole::BarrierConcrete) {
            barrier = e.segments()[i].id;
            break;
        }
    }
    CHECK(barrier != 0xFFFFu);
    if (barrier == 0xFFFFu) return;
    CHECK(e.apply_zombie_attack_on_segment(barrier, 63.5f, cmds)); // 36.5 hp left
    e.add_scavenged_materials(2, 1, 1, 1);

    const std::string kv = e.serialize_kv();
    CHECK(!kv.empty());
    CHECK(kv.find('\n') == std::string::npos);
    CHECK(kv.find("v=1;") == 0);
    CHECK(kv.find("tier=2;") != std::string::npos);

    zm::SafehouseFortificationEngine restored;
    restored.configure(zero_cfg());
    restored.set_road_basis(1.0f, 0.0f);
    CHECK(restored.deserialize_kv(kv));
    CHECK(restored.state().tier == e.state().tier);
    CHECK(restored.state().resources.wood_scrap == e.state().resources.wood_scrap);
    CHECK(restored.state().resources.metal_scrap == e.state().resources.metal_scrap);
    CHECK(restored.state().resources.fuel_cans == e.state().resources.fuel_cans);
    CHECK(restored.state().resources.medkits == e.state().resources.medkits);
    CHECK(std::fabs(restored.state().generator_fuel_pct - e.state().generator_fuel_pct) < 0.02f);
    CHECK(restored.segment_count() == e.segment_count());
    for (uint32_t i = 0; i < e.segment_count(); ++i) {
        CHECK(std::fabs(restored.segments()[i].integrity_hp - e.segments()[i].integrity_hp) < 0.02f);
        CHECK(restored.segments()[i].destroyed == e.segments()[i].destroyed);
    }
    // Loaded save starts with no native entities active; the bridge respawns them on the next ticks.
    CHECK(restored.state().active_props == 0u);

    // Corrupted / unknown payloads are rejected without mutating state.
    const zm::SafehouseTier old_tier = restored.state().tier;
    CHECK(!restored.deserialize_kv(""));
    CHECK(!restored.deserialize_kv("v=1;tier=9;hps=100"));
    CHECK(!restored.deserialize_kv("v=1;tier=2;wood=1;metal=1;fuel=1;med=1;gfuel=50.00;hps=100,100"));
    CHECK(!restored.deserialize_kv(kv + ";unknown=1"));
    CHECK(restored.state().tier == old_tier);
    std::cout << "[PASS] test_serialization_roundtrip\n";
}

} // namespace

int main() {
    test_catalog_hashes();
    test_clearance_and_road_basis();
    test_upgrade_0_to_3();
    test_streaming_140_spawn_and_185_despawn();
    test_attack_breach_and_repair();
    test_fire_ptfx_and_fuel_drain();
    test_heal_and_workbench();
    test_serialization_roundtrip();

    if (g_failures != 0) {
        std::cerr << "SAFEHOUSE TESTS FAILED: " << g_failures << " check(s)\n";
        return 1;
    }
    std::cout << "ALL SAFEHOUSE ENGINE TESTS PASSED\n";
    return 0;
}
