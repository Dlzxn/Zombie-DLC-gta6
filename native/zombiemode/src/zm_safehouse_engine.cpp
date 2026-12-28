#include "zm_safehouse_engine.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <sstream>

namespace zm {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

inline bool finite_pos(const SafehouseVec3& p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

inline bool normalize_2d(float x, float y, float& nx, float& ny) {
    const float len = std::sqrt(x * x + y * y);
    if (!(len > 0.0001f) || !std::isfinite(len)) return false;
    nx = x / len;
    ny = y / len;
    return true;
}

inline float dist2d_xy(float ax, float ay, float bx, float by) {
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}

bool parse_int_range(const std::string& s, int lo, int hi, int& out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (errno != 0 || end == s.c_str() || *end != '\0' || v < static_cast<long>(lo) || v > static_cast<long>(hi)) {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool parse_float_range(const std::string& s, float lo, float hi, float& out) {
    if (s.empty()) return false;
    errno = 0;
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (errno != 0 || end == s.c_str() || *end != '\0' || !std::isfinite(v) || v < lo || v > hi) {
        return false;
    }
    out = v;
    return true;
}

} // namespace

// Verified 1.0.2.1 MM3-64 prop catalog (VISE 1.1.0, extra_catalog_data.hpp).
// Each hash is the MM3-64 low64 of the exact model name (case-insensitive, seed 0).
const FortificationPropSpec* all_fortification_prop_specs(size_t& out_count) {
    static constexpr std::array<FortificationPropSpec, kSafehousePropRoleCount> kSpecs = {{
        {SafehousePropRole::BarrierConcrete,    0x998B1D3CEC399C07ULL, "prop_am_barrier_concrete_01a",      "Бетонный барьер",          1.10f},
        {SafehousePropRole::Sandbag,            0xA7DAEDC73E2FD1DDULL, "prop_am_sandbag_01b",               "Мешки с песком",            0.55f},
        {SafehousePropRole::FenceChainlink,     0x97365EBF63221AC3ULL, "prop_am_fencetech_chainlink_04_3m_nc", "Секция сетки 3 м",       1.55f},
        {SafehousePropRole::TrafficBarricade,   0xF10876D7D991343BULL, "prop_am_trafficbarricade_01a",      "Дорожная баррикада",       0.85f},
        {SafehousePropRole::RoadCone,           0x3505FBFE0F42198FULL, "prop_am_roadcone_01a",              "Дорожный конус",            0.20f},
        {SafehousePropRole::WarningSign,        0x33B2592A11DA419DULL, "prop_am_sign_warning_01a",          "Предупреждающий щит",       0.35f},
        {SafehousePropRole::TrafficDrum,        0x2B5360A05A6D12FBULL, "prop_am_trafficdrum_01a",           "Дорожный барабан",          0.35f},
        {SafehousePropRole::WoodPlanks,         0x49F859C9B216ABEFULL, "prop_am_wood_planks_01a",           "Деревянные щиты",           0.80f},
        {SafehousePropRole::WoodPlank,          0x23E0A1BFB0CF40C9ULL, "prop_am_wood_plank_01a",            "Деревянная доска",          0.55f},
        {SafehousePropRole::Pallet,             0xCBC9802859BF888AULL, "prop_am_pallet_01a",                "Паллета",                   0.60f},
        {SafehousePropRole::CrateWood,          0xE6C230A9527076A7ULL, "prop_am_crate_wood_01a",            "Деревянный ящик",           0.45f},
        {SafehousePropRole::StorageCrate,       0x0BFC532783B89628ULL, "prop_am_crate_wood_02a",            "Склад припасов",            0.55f},
        {SafehousePropRole::CratePlastic,       0x9FCD2050CDD6359EULL, "prop_am_crate_plastic_01a",         "Пластиковый ящик",          0.45f},
        {SafehousePropRole::WaterBarrel,        0xF3C2D20892EEA9C5ULL, "prop_am_barrel_plastic_01a",         "Бочка для воды",            0.32f},
        {SafehousePropRole::FuelCan,            0x166BFCE4A0CFB975ULL, "prop_am_fuel_can_01a",              "Канистра с бензином",       0.28f},
        {SafehousePropRole::Jerrycan,           0x551B82612392C67EULL, "prop_am_jerrycan_01a",              "Вторая канистра",           0.28f},
        {SafehousePropRole::Generator,          0xBD3C418C20AA936DULL, "prop_am_generator_01a",             "Электрогенератор",          0.65f},
        {SafehousePropRole::Worklight,          0x890E6F9BBC3E42ECULL, "prop_am_worklight_01a",             "Рабочая лампа на треноге",  0.45f},
        {SafehousePropRole::MedTable,           0x012FAE61DA31B643ULL, "prop_am_table_01a",                 "Медицинский столик",        0.70f},
        {SafehousePropRole::MedBox,             0x19C2760689784D5CULL, "prop_am_box_cardboard_medical_01a", "Ящик аптечек",              0.35f},
        {SafehousePropRole::AmmoCrate,          0xE3BD022442AA9D40ULL, "prop_am_ammo_crate_02a",            "Оружейный ящик",            0.55f},
        {SafehousePropRole::WeaponTable,        0x8405560F40EDD54BULL, "prop_am_weapon_gunmat_01a",         "Стол с оружейным матом",    0.60f},
        {SafehousePropRole::FireBarrel,         0x594066C8AE7FEC66ULL, "prop_am_barrel_metal_01a",          "Горящая бочка",             0.32f},
        {SafehousePropRole::LightTower,         0x84B7B4A8B7C5D434ULL, "prop_am_lighttower_01a",            "Сигнальная вышка-прожектор", 0.75f},
        {SafehousePropRole::Toolbox,            0x8DFAAB9CEE48F691ULL, "prop_am_toolbox_01a",               "Верстак-ремпост",           0.25f},
    }};
    out_count = kSpecs.size();
    return kSpecs.data();
}

const FortificationPropSpec* fortification_prop_spec(SafehousePropRole role) {
    const uint32_t idx = static_cast<uint32_t>(role);
    if (idx >= kSafehousePropRoleCount) return nullptr;
    size_t count = 0;
    const FortificationPropSpec* all = all_fortification_prop_specs(count);
    return &all[idx];
}

SafehouseFortificationEngine::SafehouseFortificationEngine() {
    reset_new_game();
}

void SafehouseFortificationEngine::reset_new_game() {
    state_ = SafehouseState{};
    state_.tier = SafehouseTier::Tier0;
    state_.resources = SafehouseResources{};
    state_.generator_fuel_pct = 0.0f;
    state_.door_locked = false;
    state_.fortress_blip_on = false;
    state_.active_props = 0;
    state_.active_fires = 0;
    active_prop_.fill(false);
    active_fire_.fill(false);
    alarm_timer_sec_ = 0.0;
    door_unlock_timer_sec_ = 0.0;
    guard_order_timer_sec_ = 0.0;
    workbench_cooldown_sec_ = 0.0;
    low_fuel_warned_ = false;
    blip_on_ = false;
    rebuild_layout(false);
}

void SafehouseFortificationEngine::configure(const SafehouseConfig& cfg) {
    cfg_ = cfg;
    front_ = SafehouseVec3{1.0f, 0.0f, 0.0f};
    right_ = SafehouseVec3{0.0f, -1.0f, 0.0f};
    basis_calibrated_ = false;
    reset_new_game();
}

void SafehouseFortificationEngine::set_road_basis(float dir_x, float dir_y) {
    float nx = 0.0f;
    float ny = 0.0f;
    if (!normalize_2d(dir_x, dir_y, nx, ny)) return;
    front_ = SafehouseVec3{nx, ny, 0.0f};
    right_ = SafehouseVec3{ny, -nx, 0.0f};
    basis_calibrated_ = true;
    update_segment_world_positions();
}

void SafehouseFortificationEngine::rebuild_layout(bool preserve_hp) {
    std::array<float, kSafehouseMaxSegments> old_hp{};
    if (preserve_hp) {
        for (uint32_t i = 0; i < segment_count_ && i < kSafehouseMaxSegments; ++i) {
            old_hp[i] = segments_[i].integrity_hp;
        }
    }

    // Coordinates: s = forward toward the nearest street, t = right from the yard reference.
    // Every row is validated against Door & Driveway Clearance in validate_layout_clearance().
    // [NEEDS LIVE VISUAL TUNING] adjust s/t in 0.5-1.0 m steps after a visual pass in game.
    static constexpr std::array<LayoutSeed, 30> kLayout = {{
        // Tier 1 - First shelter (8 props)
        {SafehousePropRole::StorageCrate,     SafehouseTier::Tier1,  2.8f, -3.6f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::WaterBarrel,      SafehouseTier::Tier1,  2.4f, -4.7f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::FuelCan,          SafehouseTier::Tier1,  2.3f, -5.3f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::Jerrycan,         SafehouseTier::Tier1,  1.7f, -5.5f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::WoodPlanks,       SafehouseTier::Tier1,  2.7f,  4.2f,  0.0f,  65.0f, false, true,  false},
        {SafehousePropRole::Pallet,           SafehouseTier::Tier1,  3.8f,  5.9f,  0.0f,  60.0f, false, true,  false},
        {SafehousePropRole::CrateWood,        SafehouseTier::Tier1,  1.4f,  5.4f,  0.0f,  55.0f, false, true,  false},
        {SafehousePropRole::WoodPlank,        SafehouseTier::Tier1,  1.3f, -4.2f,  0.0f,  55.0f, false, true,  false},
        // Tier 2 - Fortified yard (10 more, total 18)
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier2,  8.4f, -4.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier2,  8.4f, -6.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier2,  8.4f,  4.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier2,  8.4f,  6.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::TrafficBarricade, SafehouseTier::Tier2,  6.2f, -6.9f,  0.0f,  65.0f, true,  true,  false},
        {SafehousePropRole::TrafficBarricade, SafehouseTier::Tier2,  6.2f,  6.9f,  0.0f,  65.0f, true,  true,  false},
        {SafehousePropRole::Generator,        SafehouseTier::Tier2,  4.6f, -5.9f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::Worklight,        SafehouseTier::Tier2,  5.2f,  5.5f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::MedTable,         SafehouseTier::Tier2,  3.6f,  4.6f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::FireBarrel,       SafehouseTier::Tier2,  7.4f, -3.9f,  0.0f,  35.0f, true,  true,  true},
        // Tier 3 - Fortress Key Lento (12 more, total 30 <= 32)
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier3, 11.2f, -4.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::BarrierConcrete,  SafehouseTier::Tier3, 11.2f,  4.3f,  0.0f, 100.0f, true,  true,  false},
        {SafehousePropRole::Sandbag,          SafehouseTier::Tier3,  9.1f, -8.4f,  0.0f,  80.0f, true,  true,  false},
        {SafehousePropRole::Sandbag,          SafehouseTier::Tier3,  9.1f,  8.4f,  0.0f,  80.0f, true,  true,  false},
        {SafehousePropRole::FenceChainlink,   SafehouseTier::Tier3,  8.8f, -10.8f, 0.0f,  45.0f, true,  true,  false},
        {SafehousePropRole::FireBarrel,       SafehouseTier::Tier3, 13.2f, -3.9f,  0.0f,  35.0f, true,  true,  true},
        {SafehousePropRole::FireBarrel,       SafehouseTier::Tier3, 13.2f,  3.9f,  0.0f,  35.0f, true,  true,  true},
        {SafehousePropRole::MedBox,           SafehouseTier::Tier3,  3.0f,  5.5f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::AmmoCrate,        SafehouseTier::Tier3,  3.2f, -4.7f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::WeaponTable,      SafehouseTier::Tier3,  4.2f, -5.8f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::Toolbox,          SafehouseTier::Tier3,  4.3f, -3.7f,  0.0f, 100.0f, false, false, false},
        {SafehousePropRole::LightTower,       SafehouseTier::Tier3, 11.8f,  7.8f,  0.0f, 100.0f, false, false, false},
    }};

    static_assert(kLayout.size() <= kSafehouseMaxSegments, "Safehouse layout exceeds hard CObject budget");
    segment_count_ = static_cast<uint32_t>(kLayout.size());
    const float front_yaw = std::atan2(front_.y, front_.x);

    for (uint32_t i = 0; i < segment_count_; ++i) {
        const LayoutSeed& seed = kLayout[i];
        const FortificationPropSpec* spec = fortification_prop_spec(seed.role);
        SafehouseSegmentState& seg = segments_[i];
        seg = SafehouseSegmentState{};
        seg.id = static_cast<uint16_t>(i);
        seg.role = seed.role;
        seg.required_tier = seed.tier;
        seg.attackable = seed.attackable;
        seg.perimeter = seed.perimeter;
        seg.fire_ptfx = seed.fire_ptfx;
        seg.max_hp = seed.max_hp;
        seg.integrity_hp = (preserve_hp) ? old_hp[i] : seed.max_hp;
        if (seg.integrity_hp > seg.max_hp) seg.integrity_hp = seg.max_hp;
        if (seg.integrity_hp < 0.0f) seg.integrity_hp = 0.0f;
        seg.destroyed = seg.integrity_hp <= 0.0f;
        seg.pos = local_to_world(seed.s, seed.t);
        seg.heading_rad = front_yaw + seed.yaw_deg * kDegToRad;
        seg.footprint_radius_m = (spec != nullptr) ? spec->footprint_radius_m : 0.5f;
    }
}

void SafehouseFortificationEngine::update_segment_world_positions() {
    // kLayout must not be duplicated here: rebuild with preserve_hp=true keeps HP and active flags.
    rebuild_layout(true);
}

SafehouseVec3 SafehouseFortificationEngine::local_to_world(float s, float t) const {
    return SafehouseVec3{
        cfg_.anchor.x + front_.x * s + right_.x * t,
        cfg_.anchor.y + front_.y * s + right_.y * t,
        cfg_.anchor.z};
}

void SafehouseFortificationEngine::world_to_local(const SafehouseVec3& pos, float& s, float& t) const {
    const float dx = pos.x - cfg_.anchor.x;
    const float dy = pos.y - cfg_.anchor.y;
    s = dx * front_.x + dy * front_.y;
    t = dx * right_.x + dy * right_.y;
}

SafehouseVec3 SafehouseFortificationEngine::door_world() const {
    return local_to_world(cfg_.door_local_s, cfg_.door_local_t);
}

SafehouseVec3 SafehouseFortificationEngine::guard_world() const {
    return local_to_world(cfg_.guard_post_s, cfg_.guard_post_t);
}

const SafehouseSegmentState* SafehouseFortificationEngine::segment(uint16_t id) const {
    if (static_cast<uint32_t>(id) >= segment_count_) return nullptr;
    return &segments_[id];
}

uint32_t SafehouseFortificationEngine::count_unlocked() const {
    uint32_t n = 0;
    const uint32_t tier = static_cast<uint32_t>(state_.tier);
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (static_cast<uint32_t>(segments_[i].required_tier) <= tier) ++n;
    }
    return n;
}

uint32_t SafehouseFortificationEngine::unlocked_segment_count() const {
    return count_unlocked();
}

bool SafehouseFortificationEngine::is_segment_active(uint16_t id) const {
    return static_cast<uint32_t>(id) < segment_count_ && active_prop_[id];
}

bool SafehouseFortificationEngine::is_fire_active(uint16_t id) const {
    return static_cast<uint32_t>(id) < segment_count_ && active_fire_[id];
}

SafehouseCost SafehouseFortificationEngine::upgrade_cost(SafehouseTier target) {
    switch (target) {
        case SafehouseTier::Tier1: return SafehouseCost{4, 2, 0};
        case SafehouseTier::Tier2: return SafehouseCost{6, 6, 1};
        case SafehouseTier::Tier3: return SafehouseCost{8, 10, 2};
        default: return SafehouseCost{0, 0, 0};
    }
}

int SafehouseFortificationEngine::medkit_capacity(SafehouseTier tier) {
    switch (tier) {
        case SafehouseTier::Tier0: return 2;
        case SafehouseTier::Tier1: return 3; // +50% vs Tier 0
        case SafehouseTier::Tier2: return 4;
        case SafehouseTier::Tier3: return 6;
    }
    return 2;
}

int SafehouseFortificationEngine::fuel_can_capacity(SafehouseTier tier) {
    switch (tier) {
        case SafehouseTier::Tier0: return 2;
        case SafehouseTier::Tier1: return 3; // +50% vs Tier 0
        case SafehouseTier::Tier2: return 4;
        case SafehouseTier::Tier3: return 6;
    }
    return 2;
}

SafehouseCost SafehouseFortificationEngine::repair_cost(SafehousePropRole role) {
    switch (role) {
        case SafehousePropRole::WoodPlanks:
        case SafehousePropRole::WoodPlank:
        case SafehousePropRole::Pallet:
        case SafehousePropRole::CrateWood:
            return SafehouseCost{2, 0, 0};
        case SafehousePropRole::TrafficBarricade:
            return SafehouseCost{2, 1, 0};
        case SafehousePropRole::BarrierConcrete:
        case SafehousePropRole::Sandbag:
        case SafehousePropRole::FenceChainlink:
        case SafehousePropRole::FireBarrel:
            return SafehouseCost{1, 2, 0};
        default:
            return SafehouseCost{1, 1, 0};
    }
}

float SafehouseFortificationEngine::distance_2d(const SafehouseVec3& a, const SafehouseVec3& b) {
    return dist2d_xy(a.x, a.y, b.x, b.y);
}

bool SafehouseFortificationEngine::validate_prop_clearance(const SafehouseVec3& pos, float footprint_radius_m) const {
    if (!finite_pos(pos) || !std::isfinite(footprint_radius_m) || footprint_radius_m < 0.0f) return false;
    const float r = footprint_radius_m;
    const SafehouseVec3 door = door_world();
    if (dist2d_xy(pos.x, pos.y, door.x, door.y) < cfg_.door_clearance_m + r) return false;

    float s = 0.0f;
    float t = 0.0f;
    world_to_local(pos, s, t);
    if (s >= cfg_.driveway_s_min && s <= cfg_.driveway_s_max) {
        if (std::fabs(t - cfg_.driveway_center_t) < cfg_.driveway_half_width_m + r) return false;
    }
    return true;
}

bool SafehouseFortificationEngine::validate_layout_clearance() const {
    if (!finite_pos(cfg_.anchor) || cfg_.driveway_half_width_m < 2.40f || cfg_.door_clearance_m < 2.60f) {
        return false;
    }
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (!validate_prop_clearance(segments_[i].pos, segments_[i].footprint_radius_m)) return false;
    }
    return true;
}

uint16_t SafehouseFortificationEngine::find_role_segment(SafehousePropRole role, bool only_active) const {
    const uint32_t tier = static_cast<uint32_t>(state_.tier);
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (segments_[i].role != role) continue;
        if (static_cast<uint32_t>(segments_[i].required_tier) > tier) continue;
        if (only_active && !active_prop_[i]) continue;
        return segments_[i].id;
    }
    return std::numeric_limits<uint16_t>::max();
}

bool SafehouseFortificationEngine::player_near_role(const SafehouseVec3& p, SafehousePropRole role, float radius) const {
    for (uint32_t i = 0; i < segment_count_; ++i) {
        const SafehouseSegmentState& seg = segments_[i];
        if (seg.role != role || !active_prop_[i]) continue;
        if (distance_2d(p, seg.pos) <= radius) return true;
    }
    return false;
}

bool SafehouseFortificationEngine::player_near_storage_or_workbench(const SafehouseVec3& p, bool only_active) const {
    bool any = false;
    for (uint32_t i = 0; i < segment_count_; ++i) {
        const SafehouseSegmentState& seg = segments_[i];
        if (seg.role != SafehousePropRole::StorageCrate && seg.role != SafehousePropRole::Toolbox) continue;
        if (static_cast<uint32_t>(seg.required_tier) > static_cast<uint32_t>(state_.tier)) continue;
        if (only_active && !active_prop_[i]) continue;
        any = true;
        if (distance_2d(p, seg.pos) <= cfg_.interact_radius_m) return true;
    }
    (void)any;
    return false;
}

SafehouseCommand SafehouseFortificationEngine::make_subtitle(const std::string& text, int32_t duration_ms) {
    SafehouseCommand c{};
    c.kind = SafehouseCommandKind::ShowSubtitle;
    c.text = text;
    c.int_param = duration_ms;
    return c;
}

void SafehouseFortificationEngine::push_despawn(uint16_t id, std::vector<SafehouseCommand>& out_cmds) {
    if (static_cast<uint32_t>(id) >= segment_count_) return;
    if (active_prop_[id]) {
        SafehouseCommand c{};
        c.kind = SafehouseCommandKind::DespawnProp;
        c.segment_id = id;
        c.role = segments_[id].role;
        c.heading_rad = segments_[id].heading_rad;
        c.footprint_radius_m = segments_[id].footprint_radius_m;
        out_cmds.push_back(c);
        active_prop_[id] = false;
    }
    push_stop_fire(id, out_cmds);
}

void SafehouseFortificationEngine::push_stop_fire(uint16_t id, std::vector<SafehouseCommand>& out_cmds) {
    if (static_cast<uint32_t>(id) >= segment_count_) return;
    if (!active_fire_[id]) return;
    SafehouseCommand c{};
    c.kind = SafehouseCommandKind::StopFirePtfx;
    c.segment_id = id;
    c.role = segments_[id].role;
    c.pos = segments_[id].pos;
    out_cmds.push_back(c);
    active_fire_[id] = false;
}

void SafehouseFortificationEngine::force_despawn_all(std::vector<SafehouseCommand>& out_cmds) {
    bool any = (state_.door_locked || blip_on_ || state_.active_props != 0 || state_.active_fires != 0);
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (active_prop_[i] || active_fire_[i]) any = true;
    }
    if (!any) {
        // Idempotent teardown: nothing to delete, no duplicate stop/remove calls.
        active_prop_.fill(false);
        active_fire_.fill(false);
        state_.active_props = 0;
        state_.active_fires = 0;
        alarm_timer_sec_ = 0.0;
        guard_order_timer_sec_ = 0.0;
        return;
    }

    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (active_prop_[i] || active_fire_[i]) push_despawn(static_cast<uint16_t>(i), out_cmds);
    }
    if (state_.door_locked) {
        SafehouseCommand c{};
        c.kind = SafehouseCommandKind::SetDoorLock;
        c.flag = false;
        out_cmds.push_back(c);
        state_.door_locked = false;
    }
    if (blip_on_) {
        SafehouseCommand c{};
        c.kind = SafehouseCommandKind::SetFortressBlip;
        c.flag = false;
        c.pos = cfg_.anchor;
        out_cmds.push_back(c);
        blip_on_ = false;
        state_.fortress_blip_on = false;
    }
    state_.active_props = 0;
    state_.active_fires = 0;
    alarm_timer_sec_ = 0.0;
    door_unlock_timer_sec_ = 0.0;
    guard_order_timer_sec_ = 0.0;
}

void SafehouseFortificationEngine::tick(double dt_seconds, const SafehouseTickInput& in, std::vector<SafehouseCommand>& out_cmds) {
    if (!std::isfinite(dt_seconds) || dt_seconds < 0.0) dt_seconds = 0.0;
    const double dt = std::min(dt_seconds, 0.5);

    if (in.road_valid) {
        set_road_basis(in.road_dir.x, in.road_dir.y);
    }
    if (in.yard_ground_valid && std::isfinite(in.yard_ground_z) && std::fabs(cfg_.anchor.z - in.yard_ground_z) > 0.001f) {
        cfg_.anchor.z = in.yard_ground_z;
        update_segment_world_positions();
    }

    if (workbench_cooldown_sec_ > 0.0) workbench_cooldown_sec_ = std::max(0.0, workbench_cooldown_sec_ - dt);
    if (alarm_timer_sec_ > 0.0) alarm_timer_sec_ = std::max(0.0, alarm_timer_sec_ - dt);

    const float dist_to_yard = distance_2d(in.player_pos, cfg_.anchor);
    const bool world_usable = in.in_world && in.player_alive;
    if (!world_usable || dist_to_yard > cfg_.despawn_radius_m) {
        force_despawn_all(out_cmds);
        return;
    }

    const bool has_generator = state_.tier >= SafehouseTier::Tier2;
    const bool has_power = has_generator && state_.generator_fuel_pct > 0.0f;

    // Night generator drain. Power is generic: it feeds fire barrels, worklight and the repair post.
    if (has_generator && in.is_night && state_.generator_fuel_pct > 0.0f) {
        state_.generator_fuel_pct = std::max(0.0f, state_.generator_fuel_pct - static_cast<float>(dt) * 0.10f);
        const float pct = state_.generator_fuel_pct;
        if (pct <= 15.0f && pct > 0.0f && !low_fuel_warned_) {
            low_fuel_warned_ = true;
            out_cmds.push_back(make_subtitle("Генератор убежища: топливо на исходе. Заправьте у склада [E].", 3200));
        }
        if (pct <= 0.0f && !low_fuel_warned_) {
            low_fuel_warned_ = true;
            out_cmds.push_back(make_subtitle("Генератор заглох — двор без света. Нужна канистра у склада [E].", 3600));
        }
    }

    // Spawn budget: at most kSafehouseSpawnBudgetPerTick tracked objects per tick.
    uint32_t spawns_this_tick = 0;
    if (basis_calibrated_ && dist_to_yard <= cfg_.spawn_radius_m) {
        const uint32_t tier_num = static_cast<uint32_t>(state_.tier);
        for (uint32_t i = 0; i < segment_count_ && spawns_this_tick < kSafehouseSpawnBudgetPerTick; ++i) {
            SafehouseSegmentState& seg = segments_[i];
            if (static_cast<uint32_t>(seg.required_tier) > tier_num) continue;
            if (active_prop_[i] || seg.destroyed || seg.integrity_hp <= 0.0f) continue;
            if (!validate_prop_clearance(seg.pos, seg.footprint_radius_m)) continue; // never spawn into a doorway/corridor
            const FortificationPropSpec* spec = fortification_prop_spec(seg.role);
            if (spec == nullptr || spec->model_hash == 0) continue;

            active_prop_[i] = true;
            SafehouseCommand c{};
            c.kind = SafehouseCommandKind::SpawnProp;
            c.segment_id = seg.id;
            c.role = seg.role;
            c.model_hash = spec->model_hash;
            c.pos = seg.pos;
            c.heading_rad = seg.heading_rad;
            c.footprint_radius_m = seg.footprint_radius_m;
            out_cmds.push_back(c);
            ++spawns_this_tick;
        }
    }

    // Fire PTFX intent follows active props and generator power.
    for (uint32_t i = 0; i < segment_count_; ++i) {
        SafehouseSegmentState& seg = segments_[i];
        if (!seg.fire_ptfx) continue;
        const bool want_fire = active_prop_[i] && has_power;
        if (want_fire && !active_fire_[i]) {
            active_fire_[i] = true;
            SafehouseCommand c{};
            c.kind = SafehouseCommandKind::StartFirePtfx;
            c.segment_id = seg.id;
            c.role = seg.role;
            c.pos = seg.pos;
            out_cmds.push_back(c);
        } else if (!want_fire && active_fire_[i]) {
            push_stop_fire(seg.id, out_cmds);
        }
    }

    // Alarm: auto-lock the nearest safehouse door for Tier 1+, auto-unlock 8 s after the alarm ends.
    if (state_.tier >= SafehouseTier::Tier1 && basis_calibrated_) {
        const bool alarm_now = in.alarm_active || alarm_timer_sec_ > 0.0;
        if (alarm_now && !state_.door_locked) {
            SafehouseCommand c{};
            c.kind = SafehouseCommandKind::SetDoorLock;
            c.flag = true;
            out_cmds.push_back(c);
            state_.door_locked = true;
            door_unlock_timer_sec_ = 0.0;
        } else if (!alarm_now && state_.door_locked) {
            door_unlock_timer_sec_ += dt;
            if (door_unlock_timer_sec_ >= 8.0) {
                SafehouseCommand c{};
                c.kind = SafehouseCommandKind::SetDoorLock;
                c.flag = false;
                out_cmds.push_back(c);
                state_.door_locked = false;
                door_unlock_timer_sec_ = 0.0;
            }
        } else if (!alarm_now) {
            door_unlock_timer_sec_ = 0.0;
        }
    }

    // Companion guard order: re-issued every 4 s while the fortress is streamed.
    if (state_.tier >= SafehouseTier::Tier2 && basis_calibrated_) {
        guard_order_timer_sec_ += dt;
        if (guard_order_timer_sec_ >= 4.0) {
            guard_order_timer_sec_ = 0.0;
            SafehouseCommand c{};
            c.kind = SafehouseCommandKind::OrderPartnerGuard;
            c.pos = guard_world();
            out_cmds.push_back(c);
        }
    }

    // Fortress blip for Tier 3.
    const bool want_blip = state_.tier >= SafehouseTier::Tier3;
    if (want_blip != blip_on_) {
        SafehouseCommand c{};
        c.kind = SafehouseCommandKind::SetFortressBlip;
        c.flag = want_blip;
        c.pos = cfg_.anchor;
        out_cmds.push_back(c);
        blip_on_ = want_blip;
        state_.fortress_blip_on = want_blip;
    }

    uint32_t active_props = 0;
    uint32_t active_fires = 0;
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (active_prop_[i]) ++active_props;
        if (active_fire_[i]) ++active_fires;
    }
    state_.active_props = active_props;
    state_.active_fires = active_fires;
}

bool SafehouseFortificationEngine::try_upgrade_tier(SafehouseTier target, const SafehouseVec3& player_pos,
                                                     std::vector<SafehouseCommand>& out_cmds) {
    const int cur = static_cast<int>(state_.tier);
    const int want = static_cast<int>(target);
    if (want != cur + 1 || want > 3) return false;

    const SafehouseCost cost = upgrade_cost(target);
    if (state_.resources.wood_scrap < cost.wood_scrap ||
        state_.resources.metal_scrap < cost.metal_scrap ||
        state_.resources.fuel_cans < cost.fuel_cans) {
        out_cmds.push_back(make_subtitle("Не хватает материалов для улучшения убежища.", 2600));
        return false;
    }

    bool near = false;
    if (state_.tier == SafehouseTier::Tier0) {
        near = distance_2d(player_pos, cfg_.anchor) <= cfg_.tier0_upgrade_radius_m;
    } else {
        near = player_near_storage_or_workbench(player_pos, true);
    }
    if (!near) {
        out_cmds.push_back(make_subtitle("Подойдите к складу/верстаку во дворе, чтобы улучшить убежище.", 2800));
        return false;
    }

    state_.resources.wood_scrap -= cost.wood_scrap;
    state_.resources.metal_scrap -= cost.metal_scrap;
    state_.resources.fuel_cans -= cost.fuel_cans;
    state_.tier = target;

    const uint32_t new_tier_num = static_cast<uint32_t>(state_.tier);
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (static_cast<uint32_t>(segments_[i].required_tier) == new_tier_num) {
            segments_[i].integrity_hp = segments_[i].max_hp;
            segments_[i].destroyed = false;
        }
    }
    if (target == SafehouseTier::Tier2) {
        state_.generator_fuel_pct = std::max(state_.generator_fuel_pct, 50.0f);
        low_fuel_warned_ = false;
    }

    guard_order_timer_sec_ = 0.0;
    alarm_timer_sec_ = 0.0;

    const char* tier_name = "Первое укрытие";
    if (target == SafehouseTier::Tier2) tier_name = "Укреплённый двор";
    if (target == SafehouseTier::Tier3) tier_name = "Крепость Key Lento";
    out_cmds.push_back(make_subtitle(std::string("Убежище улучшено: ") + tier_name, 3600));
    return true;
}

bool SafehouseFortificationEngine::try_repair_damaged(const SafehouseVec3& player_pos,
                                                       std::vector<SafehouseCommand>& out_cmds,
                                                       uint16_t forced_segment_id) {
    if (state_.tier < SafehouseTier::Tier1) return false;
    if (!player_near_storage_or_workbench(player_pos, true)) {
        out_cmds.push_back(make_subtitle("Ремонт доступен у склада или верстака во дворе.", 2600));
        return false;
    }

    const uint32_t tier_num = static_cast<uint32_t>(state_.tier);
    int best = -1;
    if (forced_segment_id < segment_count_) {
        const SafehouseSegmentState& seg = segments_[forced_segment_id];
        if (static_cast<uint32_t>(seg.required_tier) <= tier_num && seg.attackable &&
            seg.integrity_hp < seg.max_hp) {
            best = static_cast<int>(forced_segment_id);
        }
    } else {
        float best_ratio = 2.0f;
        for (uint32_t i = 0; i < segment_count_; ++i) {
            const SafehouseSegmentState& seg = segments_[i];
            if (static_cast<uint32_t>(seg.required_tier) > tier_num || !seg.attackable) continue;
            if (seg.integrity_hp >= seg.max_hp) continue;
            const float ratio = (seg.max_hp > 0.0f) ? (seg.integrity_hp / seg.max_hp) : 0.0f;
            if (ratio < best_ratio) {
                best_ratio = ratio;
                best = static_cast<int>(i);
            }
        }
    }
    if (best < 0) {
        out_cmds.push_back(make_subtitle("Все баррикады целы — ремонт не требуется.", 2200));
        return false;
    }

    SafehouseSegmentState& seg = segments_[best];
    const SafehouseCost cost = repair_cost(seg.role);
    if (state_.resources.wood_scrap < cost.wood_scrap ||
        state_.resources.metal_scrap < cost.metal_scrap) {
        out_cmds.push_back(make_subtitle("Не хватает материалов для ремонта.", 2400));
        return false;
    }
    state_.resources.wood_scrap -= cost.wood_scrap;
    state_.resources.metal_scrap -= cost.metal_scrap;

    const float was_hp = seg.integrity_hp;
    seg.integrity_hp = std::min(seg.max_hp, seg.integrity_hp + 50.0f);
    if (seg.integrity_hp < 1.0f) seg.integrity_hp = std::min(seg.max_hp, 50.0f); // a hit at exactly 0 restores to 50
    seg.destroyed = false;

    const FortificationPropSpec* spec = fortification_prop_spec(seg.role);
    const char* name_ru = (spec != nullptr) ? spec->display_name_ru : "баррикада";
    char buf[192]{};
    (void)std::snprintf(buf, sizeof(buf), "%s восстановлена: %.0f -> %.0f HP.",
                        name_ru, static_cast<double>(was_hp), static_cast<double>(seg.integrity_hp));
    out_cmds.push_back(make_subtitle(buf, 2800));
    (void)best;
    return true;
}

bool SafehouseFortificationEngine::try_heal_at_med_table(const SafehouseVec3& player_pos, float current_hp, float max_hp,
                                                          std::vector<SafehouseCommand>& out_cmds) {
    if (state_.tier < SafehouseTier::Tier2) return false;
    if (state_.resources.medkits <= 0) {
        out_cmds.push_back(make_subtitle("В медстолике нет аптечек.", 2200));
        return false;
    }
    if (!(max_hp > 0.0f) || current_hp >= max_hp - 0.5f) {
        out_cmds.push_back(make_subtitle("Лечение не требуется.", 1800));
        return false;
    }
    if (!player_near_role(player_pos, SafehousePropRole::MedTable, cfg_.interact_radius_m)) {
        out_cmds.push_back(make_subtitle("Подойдите к медицинскому столику во дворе.", 2400));
        return false;
    }
    --state_.resources.medkits;
    SafehouseCommand c{};
    c.kind = SafehouseCommandKind::HealAtMedTable;
    c.float_param = max_hp;
    out_cmds.push_back(c);
    out_cmds.push_back(make_subtitle("Медстолик: здоровье восстановлено, аптечка израсходована.", 2600));
    return true;
}

bool SafehouseFortificationEngine::try_refuel_at_workbench(const SafehouseVec3& player_pos, bool vehicle_near,
                                                            std::vector<SafehouseCommand>& out_cmds) {
    if (state_.tier < SafehouseTier::Tier3) return false;
    if (!player_near_role(player_pos, SafehousePropRole::Toolbox, cfg_.interact_radius_m)) return false;
    if (!vehicle_near) {
        out_cmds.push_back(make_subtitle("Подъедьте к ремонтному посту на машине.", 2600));
        return false;
    }
    if (workbench_cooldown_sec_ > 0.0) return false;
    if (state_.generator_fuel_pct < 5.0f) {
        out_cmds.push_back(make_subtitle("В генераторе нет топлива для ремонта машины.", 2800));
        return false;
    }
    state_.generator_fuel_pct = std::max(0.0f, state_.generator_fuel_pct - 5.0f);
    workbench_cooldown_sec_ = 20.0;
    SafehouseCommand c{};
    c.kind = SafehouseCommandKind::RefuelAtWorkbench;
    c.float_param = 5.0f;
    out_cmds.push_back(c);
    out_cmds.push_back(make_subtitle("Полевой ремонт: двигатель и шины частично восстановлены.", 3000));
    return true;
}

bool SafehouseFortificationEngine::try_refuel_generator(const SafehouseVec3& player_pos,
                                                         std::vector<SafehouseCommand>& out_cmds) {
    if (state_.tier < SafehouseTier::Tier2) return false;
    if (!player_near_storage_or_workbench(player_pos, true)) return false;
    if (state_.resources.fuel_cans <= 0) {
        out_cmds.push_back(make_subtitle("Нет канистр для генератора.", 2200));
        return false;
    }
    if (state_.generator_fuel_pct >= 99.5f) {
        out_cmds.push_back(make_subtitle("Бак генератора уже полон.", 2000));
        return false;
    }
    --state_.resources.fuel_cans;
    state_.generator_fuel_pct = std::min(100.0f, state_.generator_fuel_pct + 50.0f);
    low_fuel_warned_ = (state_.generator_fuel_pct <= 15.0f && low_fuel_warned_);
    char buf[128]{};
    (void)std::snprintf(buf, sizeof(buf), "Генератор заправлен: %.0f%% (канистр осталось: %d).",
                        static_cast<double>(state_.generator_fuel_pct), state_.resources.fuel_cans);
    out_cmds.push_back(make_subtitle(buf, 2800));
    return true;
}

bool SafehouseFortificationEngine::apply_zombie_attack_on_segment(uint16_t segment_id, float damage,
                                                                  std::vector<SafehouseCommand>& out_cmds) {
    if (static_cast<uint32_t>(segment_id) >= segment_count_) return false;
    if (!(damage > 0.0f) || !std::isfinite(damage)) return false;
    SafehouseSegmentState& seg = segments_[segment_id];
    if (static_cast<uint32_t>(seg.required_tier) > static_cast<uint32_t>(state_.tier)) return false;
    if (!seg.attackable || seg.destroyed) return false;

    seg.integrity_hp = std::max(0.0f, seg.integrity_hp - damage);
    alarm_timer_sec_ = 12.0;
    if (seg.integrity_hp <= 0.0f) {
        seg.destroyed = true;
        push_despawn(seg.id, out_cmds);
        const FortificationPropSpec* spec = fortification_prop_spec(seg.role);
        const char* name_ru = (spec != nullptr) ? spec->display_name_ru : "баррикада";
        out_cmds.push_back(make_subtitle(std::string("Периметр пробит: ") + name_ru + "! Нужен ремонт у склада [E].", 3600));
    }
    return true;
}

bool SafehouseFortificationEngine::add_scavenged_materials(int wood, int metal, int fuel_cans, int medkits) {
    bool changed = false;
    if (wood > 0) {
        const int next = std::min(kSafehouseMaterialCap, state_.resources.wood_scrap + wood);
        changed = changed || next != state_.resources.wood_scrap;
        state_.resources.wood_scrap = next;
    }
    if (metal > 0) {
        const int next = std::min(kSafehouseMaterialCap, state_.resources.metal_scrap + metal);
        changed = changed || next != state_.resources.metal_scrap;
        state_.resources.metal_scrap = next;
    }
    if (fuel_cans > 0) {
        const int cap = fuel_can_capacity(state_.tier);
        const int next = std::min(cap, state_.resources.fuel_cans + fuel_cans);
        changed = changed || next != state_.resources.fuel_cans;
        state_.resources.fuel_cans = next;
    }
    if (medkits > 0) {
        const int cap = medkit_capacity(state_.tier);
        const int next = std::min(cap, state_.resources.medkits + medkits);
        changed = changed || next != state_.resources.medkits;
        state_.resources.medkits = next;
    }
    return changed;
}

std::string SafehouseFortificationEngine::serialize_kv() const {
    std::string out;
    (void)serialize_kv(out);
    return out;
}

bool SafehouseFortificationEngine::serialize_kv(std::string& out) const {
    char buf[128]{};
    (void)std::snprintf(buf, sizeof(buf), "v=1;tier=%u;wood=%d;metal=%d;fuel=%d;med=%d;gfuel=%.2f;hps=",
                        static_cast<unsigned>(static_cast<uint8_t>(state_.tier)),
                        state_.resources.wood_scrap, state_.resources.metal_scrap,
                        state_.resources.fuel_cans, state_.resources.medkits,
                        static_cast<double>(state_.generator_fuel_pct));
    out = buf;
    for (uint32_t i = 0; i < segment_count_; ++i) {
        if (i > 0) out.push_back(',');
        (void)std::snprintf(buf, sizeof(buf), "%.2f", static_cast<double>(segments_[i].integrity_hp));
        out += buf;
    }
    return true;
}

bool SafehouseFortificationEngine::deserialize_kv(const std::string& kv) {
    if (kv.empty() || kv.size() > 4096u) return false;
    if (kv.find('\n') != std::string::npos || kv.find('\r') != std::string::npos) return false;

    bool saw_v = false;
    bool saw_tier = false;
    bool saw_hps = false;
    int tier_i = 0;
    int wood = 0;
    int metal = 0;
    int fuel = 0;
    int med = 0;
    float gfuel = 0.0f;
    std::vector<float> hps;

    std::istringstream stream(kv);
    std::string token;
    while (std::getline(stream, token, ';')) {
        if (token.empty()) continue;
        const size_t eq = token.find('=');
        if (eq == std::string::npos || eq == 0 || eq + 1 >= token.size()) return false;
        const std::string key = token.substr(0, eq);
        const std::string val = token.substr(eq + 1);
        if (key == "v") {
            int v = 0;
            if (!parse_int_range(val, 1, 1, v)) return false;
            saw_v = true;
        } else if (key == "tier") {
            if (!parse_int_range(val, 0, 3, tier_i)) return false;
            saw_tier = true;
        } else if (key == "wood") {
            if (!parse_int_range(val, 0, kSafehouseMaterialCap, wood)) return false;
        } else if (key == "metal") {
            if (!parse_int_range(val, 0, kSafehouseMaterialCap, metal)) return false;
        } else if (key == "fuel") {
            if (!parse_int_range(val, 0, 6, fuel)) return false;
        } else if (key == "med") {
            if (!parse_int_range(val, 0, 6, med)) return false;
        } else if (key == "gfuel") {
            if (!parse_float_range(val, 0.0f, 100.0f, gfuel)) return false;
        } else if (key == "hps") {
            if (hps.size() > kSafehouseMaxSegments) return false;
            std::istringstream hs(val);
            std::string one;
            while (std::getline(hs, one, ',')) {
                float hp = 0.0f;
                if (!parse_float_range(one, 0.0f, 1000.0f, hp)) return false;
                hps.push_back(hp);
                if (hps.size() > kSafehouseMaxSegments) return false;
            }
            saw_hps = true;
        } else {
            return false;
        }
    }

    if (!saw_v || !saw_tier || !saw_hps || hps.size() != segment_count_) return false;

    const SafehouseTier new_tier = static_cast<SafehouseTier>(tier_i);
    const int fuel_cap = fuel_can_capacity(new_tier);
    const int med_cap = medkit_capacity(new_tier);
    fuel = std::max(0, std::min(fuel, fuel_cap));
    med = std::max(0, std::min(med, med_cap));
    wood = std::max(0, std::min(wood, kSafehouseMaterialCap));
    metal = std::max(0, std::min(metal, kSafehouseMaterialCap));

    const uint32_t tier_num = static_cast<uint32_t>(new_tier);
    for (uint32_t i = 0; i < segment_count_; ++i) {
        const uint32_t req = static_cast<uint32_t>(segments_[i].required_tier);
        if (req <= tier_num) {
            float hp = hps[i];
            if (!segments_[i].attackable) hp = segments_[i].max_hp;
            hp = std::max(0.0f, std::min(hp, segments_[i].max_hp));
            hps[i] = hp;
        } else {
            hps[i] = segments_[i].max_hp;
        }
    }

    state_ = SafehouseState{};
    state_.tier = new_tier;
    state_.resources.wood_scrap = wood;
    state_.resources.metal_scrap = metal;
    state_.resources.fuel_cans = fuel;
    state_.resources.medkits = med;
    state_.generator_fuel_pct = gfuel;
    state_.door_locked = false;
    state_.fortress_blip_on = false;
    state_.active_props = 0;
    state_.active_fires = 0;

    for (uint32_t i = 0; i < segment_count_; ++i) {
        segments_[i].integrity_hp = hps[i];
        segments_[i].destroyed = (hps[i] <= 0.0f);
    }
    active_prop_.fill(false);
    active_fire_.fill(false);
    alarm_timer_sec_ = 0.0;
    door_unlock_timer_sec_ = 0.0;
    guard_order_timer_sec_ = 0.0;
    workbench_cooldown_sec_ = 0.0;
    low_fuel_warned_ = false;
    blip_on_ = false;
    return true;
}

std::string SafehouseFortificationEngine::suggestion_at(const SafehouseVec3& player_pos) const {
    if (state_.tier >= SafehouseTier::Tier3 &&
        player_near_role(player_pos, SafehousePropRole::Toolbox, cfg_.interact_radius_m)) {
        return "E: полевой ремонт машины у верстака";
    }
    if (state_.tier >= SafehouseTier::Tier2 &&
        player_near_role(player_pos, SafehousePropRole::MedTable, cfg_.interact_radius_m)) {
        return "E: лечение у медицинского столика";
    }

    const bool at_storage = player_near_storage_or_workbench(player_pos, true);
    const bool at_t0_house = (state_.tier == SafehouseTier::Tier0) &&
                             distance_2d(player_pos, cfg_.anchor) <= cfg_.tier0_upgrade_radius_m;
    bool can_upgrade = false;
    if (static_cast<int>(state_.tier) < 3) {
        const SafehouseTier next = static_cast<SafehouseTier>(static_cast<int>(state_.tier) + 1);
        const SafehouseCost c = upgrade_cost(next);
        can_upgrade = state_.resources.wood_scrap >= c.wood_scrap &&
                      state_.resources.metal_scrap >= c.metal_scrap &&
                      state_.resources.fuel_cans >= c.fuel_cans;
    }
    if ((at_storage || at_t0_house) && can_upgrade && static_cast<int>(state_.tier) < 3) {
        return "E: улучшить убежище";
    }

    if (at_storage) {
        const uint32_t tier_num = static_cast<uint32_t>(state_.tier);
        for (uint32_t i = 0; i < segment_count_; ++i) {
            const SafehouseSegmentState& seg = segments_[i];
            if (static_cast<uint32_t>(seg.required_tier) <= tier_num && seg.attackable && seg.integrity_hp < seg.max_hp) {
                return "E: починить повреждённый периметр";
            }
        }
    }
    if (state_.tier >= SafehouseTier::Tier2 && at_storage &&
        state_.resources.fuel_cans > 0 && state_.generator_fuel_pct < 99.5f) {
        return "E: заправить генератор канистрой";
    }
    if (state_.tier == SafehouseTier::Tier0 && at_t0_house) {
        return "E: осмотреть дом и начать укрепление";
    }
    return std::string();
}

} // namespace zm
