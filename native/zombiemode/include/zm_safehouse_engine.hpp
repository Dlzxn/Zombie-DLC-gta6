#pragma once

// ADR-001 pure core: no platform headers, no VISE headers, no game calls.
// All geometry, economy, streaming intent and persistence live here.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zm {

enum class SafehouseTier : uint8_t {
    Tier0 = 0, // Day 1: no fortifications
    Tier1 = 1, // First shelter
    Tier2 = 2, // Fortified yard
    Tier3 = 3, // Fortress Key Lento
};

inline constexpr uint32_t kSafehouseMaxSegments = 32; // hard CObject budget guard
inline constexpr uint32_t kSafehouseSpawnBudgetPerTick = 2;
inline constexpr int kSafehouseMaterialCap = 99;

struct SafehouseVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

enum class SafehousePropRole : uint8_t {
    // External perimeter
    BarrierConcrete = 0,
    Sandbag,
    FenceChainlink,
    TrafficBarricade,
    RoadCone,
    WarningSign,
    TrafficDrum,
    // Porch / windows
    WoodPlanks,
    WoodPlank,
    Pallet,
    CrateWood,
    // Shelter infrastructure
    StorageCrate,
    CratePlastic,
    WaterBarrel,
    FuelCan,
    Jerrycan,
    Generator,
    Worklight,
    MedTable,
    MedBox,
    AmmoCrate,
    WeaponTable,
    FireBarrel,
    LightTower,
    Toolbox,
    Count
};

inline constexpr uint32_t kSafehousePropRoleCount = static_cast<uint32_t>(SafehousePropRole::Count);

struct FortificationPropSpec {
    SafehousePropRole role = SafehousePropRole::BarrierConcrete;
    uint64_t model_hash = 0; // verified 1.0.2.1 MM3-64 (VISE 1.1.0 prop catalog)
    const char* model_name = "";
    const char* display_name_ru = "";
    float footprint_radius_m = 0.5f; // conservative bound; [NEEDS LIVE MEASURE] if exact silhouette matters
};

// Returns nullptr only for an out-of-range role value.
const FortificationPropSpec* fortification_prop_spec(SafehousePropRole role);
const FortificationPropSpec* all_fortification_prop_specs(size_t& out_count);

struct SafehouseCost {
    int wood_scrap = 0;
    int metal_scrap = 0;
    int fuel_cans = 0;
};

struct SafehouseResources {
    int wood_scrap = 2;
    int metal_scrap = 1;
    int fuel_cans = 0;
    int medkits = 1;
};

// The door and driveway are tunable local offsets from the verified POI yard reference.
// Defaults are deliberately conservative; see the [NEEDS LIVE VISUAL TUNING] table in the report.
struct SafehouseConfig {
    SafehouseVec3 anchor{-2351.60f, -5522.80f, 8.40f}; // VISE POI "Jason's House" (world_poi_catalog.hpp:2060)
    float door_local_s = 0.0f;       // [NEEDS LIVE VISUAL TUNING] forward offset to the entrance door
    float door_local_t = 0.0f;       // [NEEDS LIVE VISUAL TUNING] lateral offset to the entrance door
    float driveway_center_t = 0.0f;  // [NEEDS LIVE VISUAL TUNING] centerline of the car corridor
    float driveway_half_width_m = 2.50f; // 5.0 m total corridor (>= 4.8 m requirement)
    float driveway_s_min = -8.0f;
    float driveway_s_max = 26.0f;
    float door_clearance_m = 2.60f;  // hard minimum from the entrance door to any prop surface
    float spawn_radius_m = 140.0f;
    float despawn_radius_m = 185.0f;
    float interact_radius_m = 3.60f;
    float tier0_upgrade_radius_m = 8.00f;
    float guard_post_s = 5.40f;      // [NEEDS LIVE VISUAL TUNING] companion observation point
    float guard_post_t = 3.50f;      // [NEEDS LIVE VISUAL TUNING]
};

struct SafehouseSegmentState {
    uint16_t id = 0;
    SafehousePropRole role = SafehousePropRole::BarrierConcrete;
    SafehouseTier required_tier = SafehouseTier::Tier1;
    bool attackable = false;
    bool perimeter = false;
    bool fire_ptfx = false;
    float max_hp = 100.0f;
    float integrity_hp = 100.0f;
    bool destroyed = false;
    SafehouseVec3 pos{};
    float heading_rad = 0.0f;
    float footprint_radius_m = 0.5f;
};

struct SafehouseTickInput {
    SafehouseVec3 player_pos{};
    bool in_world = true;
    bool player_alive = true;
    bool is_night = false;
    bool alarm_active = false; // external alarm (optional; segment attacks also raise an internal alarm)
    bool road_valid = false;
    SafehouseVec3 road_dir{1.0f, 0.0f, 0.0f}; // direction from the yard toward the nearest street
    bool yard_ground_valid = false;
    float yard_ground_z = 0.0f;
};

enum class SafehouseCommandKind : uint8_t {
    SpawnProp = 0,
    DespawnProp,
    StartFirePtfx,
    StopFirePtfx,
    ShowSubtitle,
    HealAtMedTable,
    RefuelAtWorkbench,
    OrderPartnerGuard,
    SetDoorLock,
    SetFortressBlip,
};

struct SafehouseCommand {
    SafehouseCommandKind kind = SafehouseCommandKind::ShowSubtitle;
    uint16_t segment_id = 0;
    SafehousePropRole role = SafehousePropRole::BarrierConcrete;
    uint64_t model_hash = 0;
    SafehouseVec3 pos{};
    float heading_rad = 0.0f;
    float footprint_radius_m = 0.5f;
    int32_t int_param = 0;
    float float_param = 0.0f;
    bool flag = false;
    std::string text;
};

struct SafehouseState {
    SafehouseTier tier = SafehouseTier::Tier0;
    SafehouseResources resources{};
    float generator_fuel_pct = 0.0f; // 0..100
    bool door_locked = false;
    bool fortress_blip_on = false;
    uint32_t active_props = 0;
    uint32_t active_fires = 0;
};

class SafehouseFortificationEngine {
public:
    SafehouseFortificationEngine();

    void reset_new_game();
    void configure(const SafehouseConfig& cfg);
    void set_road_basis(float dir_x, float dir_y);
    bool road_basis_calibrated() const { return basis_calibrated_; }

    const SafehouseConfig& config() const { return cfg_; }
    const SafehouseState& state() const { return state_; }
    const SafehouseSegmentState* segments() const { return segments_.data(); }
    uint32_t segment_count() const { return segment_count_; }
    const SafehouseSegmentState* segment(uint16_t id) const;
    uint32_t unlocked_segment_count() const;
    bool is_segment_active(uint16_t id) const;
    bool is_fire_active(uint16_t id) const;

    static SafehouseCost upgrade_cost(SafehouseTier target);
    static int medkit_capacity(SafehouseTier tier);
    static int fuel_can_capacity(SafehouseTier tier);
    static SafehouseCost repair_cost(SafehousePropRole role);
    static float distance_2d(const SafehouseVec3& a, const SafehouseVec3& b);

    bool validate_prop_clearance(const SafehouseVec3& pos, float footprint_radius_m) const;
    bool validate_layout_clearance() const;

    // Differential streaming + night fuel burn + alarm door lock + guard order + blip.
    void tick(double dt_seconds, const SafehouseTickInput& in, std::vector<SafehouseCommand>& out_cmds);

    bool try_upgrade_tier(SafehouseTier target, const SafehouseVec3& player_pos,
                          std::vector<SafehouseCommand>& out_cmds);
    bool try_repair_damaged(const SafehouseVec3& player_pos, std::vector<SafehouseCommand>& out_cmds,
                            uint16_t forced_segment_id = 0);
    bool try_heal_at_med_table(const SafehouseVec3& player_pos, float current_hp, float max_hp,
                               std::vector<SafehouseCommand>& out_cmds);
    bool try_refuel_at_workbench(const SafehouseVec3& player_pos, bool vehicle_near,
                                 std::vector<SafehouseCommand>& out_cmds);
    bool try_refuel_generator(const SafehouseVec3& player_pos, std::vector<SafehouseCommand>& out_cmds);

    bool apply_zombie_attack_on_segment(uint16_t segment_id, float damage,
                                        std::vector<SafehouseCommand>& out_cmds);
    bool add_scavenged_materials(int wood, int metal, int fuel_cans, int medkits);

    // Emits DespawnProp / StopFirePtfx / unlock / blip-off exactly once for whatever is active.
    void force_despawn_all(std::vector<SafehouseCommand>& out_cmds);

    // Single-line, SaveEngine-compatible value (no newlines, no '=' inside the value except none).
    std::string serialize_kv() const;
    bool serialize_kv(std::string& out) const;
    bool deserialize_kv(const std::string& kv);

    // Context hint for the bridge HUD/input (empty if the player is not near a safehouse station).
    std::string suggestion_at(const SafehouseVec3& player_pos) const;

private:
    struct LayoutSeed {
        SafehousePropRole role;
        SafehouseTier tier;
        float s;
        float t;
        float yaw_deg;
        float max_hp;
        bool perimeter;
        bool attackable;
        bool fire_ptfx;
    };

    SafehouseConfig cfg_{};
    SafehouseState state_{};
    SafehouseVec3 front_{1.0f, 0.0f, 0.0f};
    SafehouseVec3 right_{0.0f, -1.0f, 0.0f};
    bool basis_calibrated_ = false;

    std::array<SafehouseSegmentState, kSafehouseMaxSegments> segments_{};
    uint32_t segment_count_ = 0;
    std::array<bool, kSafehouseMaxSegments> active_prop_{};
    std::array<bool, kSafehouseMaxSegments> active_fire_{};

    double alarm_timer_sec_ = 0.0;
    double door_unlock_timer_sec_ = 0.0;
    double guard_order_timer_sec_ = 0.0;
    double workbench_cooldown_sec_ = 0.0;
    bool low_fuel_warned_ = false;
    bool blip_on_ = false;

    void rebuild_layout(bool preserve_hp);
    void update_segment_world_positions();
    SafehouseVec3 local_to_world(float s, float t) const;
    void world_to_local(const SafehouseVec3& pos, float& s, float& t) const;
    SafehouseVec3 door_world() const;
    SafehouseVec3 guard_world() const;
    uint16_t find_role_segment(SafehousePropRole role, bool only_active) const;
    bool player_near_storage_or_workbench(const SafehouseVec3& p, bool only_active) const;
    bool player_near_role(const SafehouseVec3& p, SafehousePropRole role, float radius) const;
    uint32_t count_unlocked() const;
    static SafehouseCommand make_subtitle(const std::string& text, int32_t duration_ms = 3200);
    void push_despawn(uint16_t id, std::vector<SafehouseCommand>& out_cmds);
    void push_stop_fire(uint16_t id, std::vector<SafehouseCommand>& out_cmds);
};

} // namespace zm
