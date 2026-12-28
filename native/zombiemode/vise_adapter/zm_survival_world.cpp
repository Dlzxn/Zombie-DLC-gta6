#include "zm_vise_adapter.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace zm {

namespace {

inline uint64_t f32_to_cell_sw(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return static_cast<uint64_t>(bits);
}

inline uint64_t pack_xy_sw(float x, float y) {
    uint32_t bx = 0, by = 0;
    std::memcpy(&bx, &x, sizeof(bx));
    std::memcpy(&by, &y, sizeof(by));
    return static_cast<uint64_t>(bx) | (static_cast<uint64_t>(by) << 32u);
}

// Verified 1.0.2.1 Day-1 Key Lento wreck car MM3-64 hashes (RE Report #D [PROVEN])
// Put ambulance & police lowline in first 4 so Day-1 jams feature real flashing emergency lights (RE #K)!
constexpr std::array<uint64_t, 6> kDay1WreckVehicles = {{
    0x3B0670BEA7102573ULL, // 0: ambulance (emergency lights!)
    0x72373068D9E0599EULL, // 1: stanier
    0xE72C86983FEF4C16ULL, // 2: lowline police (emergency lights!)
    0x81BDC927EE9C8D03ULL, // 3: bison
    0x5003005B5D442414ULL, // 4: bobcatxl
    0xFBE64412FD712CE6ULL, // 5: speedo
}};

// Verified 1.0.2.1 buildable survival structures (RE #D / #Q / TASK-01 — all MM3-64 verified!)
struct BuildRecipeSpec {
    const char* title_ru;
    const char* desc_ru;
    uint64_t model64;
    int wood_cost;
    int metal_cost;
    bool emits_fire;
    bool emits_light;
};

constexpr std::array<BuildRecipeSpec, 7> kBuildRecipes = {{
    {"Баррикада",      "Дорожная баррикада с блокировкой навмеша (1 дер.)",          0xF10876D7D991343BULL, 1, 0, false, false},
    {"Бетонный блок",  "Тяжёлый бетонный барьер против орды (2 мет.)",                0x998B1D3CEC399C07ULL, 0, 2, false, false},
    {"Мешки с песком", "Окопное укрытие из мешков с песком (1 дер., 1 мет.)",         0xA7DAEDC73E2FD1DDULL, 1, 1, false, false},
    {"Забор-сетка",    "Металлическая секция забора 3 м (2 мет.)",                    0x97365EBF63221AC3ULL, 0, 2, false, false},
    {"Костёр-бочка",   "Бочка с живым огнём и тёплым светом ночью (1 дер., 1 мет.)",  0x594066C8AE7FEC66ULL, 1, 1, true,  false},
    {"Ящик-укрытие",   "Крепкий деревянный ящик (1 дер.)",                            0xE6C230A9527076A7ULL, 1, 0, false, false},
    {"Прожектор",      "Рабочая лампа с ярким белым светом ночью (2 мет.)",           0x890E6F9BBC3E42ECULL, 0, 2, false, true },
}};

constexpr std::array<uint64_t, 3> kBarricadePropModels = {{
    0xF10876D7D991343BULL, // prop_am_trafficbarricade_01a
    0xE6C230A9527076A7ULL, // prop_am_crate_wood_01a
    0x594066C8AE7FEC66ULL, // prop_am_barrel_metal_01a
}};

// Verified 30+ Leonida POIs from VISE world_poi_catalog.hpp (RE Report #L [PROVEN: VISE])
enum class PoiCategory : int {
    Safehouse = 1,
    Medical   = 2,
    FoodGas   = 3,
    PoliceGun = 4,
};

struct LeonidaPoiEntry {
    PoiCategory cat;
    const char* name_ru;
    float x;
    float y;
    float z;
    uint32_t label_hash;
};

constexpr std::array<LeonidaPoiEntry, 32> kLeonidaPois = {{
    // Key Lento Starter POIs (RE #D)
    {PoiCategory::Safehouse, "Дом Джейсона (Убежище, Key Lento)", -2351.60f, -5522.80f,  8.40f, 0x4FDF20E8u},
    {PoiCategory::FoodGas,   "24/7 Key Lento",                     -2005.40f, -5353.80f,  8.00f, 0x0BAB32CEu},
    // 7 Leonida Safehouses (RE #L)
    {PoiCategory::Safehouse, "Убежище Watson Bay",                 -4581.00f, -2933.00f,  0.00f, 0xD3280A79u},
    {PoiCategory::Safehouse, "Мотель Port Gellhorn",               -5362.80f,  3483.10f, 67.30f, 0x25DAB739u},
    {PoiCategory::Safehouse, "Pegassi Residences (Vice City)",       -28.60f,  -939.30f,  9.70f, 0xE8E19F36u},
    {PoiCategory::Safehouse, "Апартаменты Bayside",                 -466.60f,  1231.90f,  3.80f, 0x33D5374Fu},
    {PoiCategory::Safehouse, "Мотель Manatee",                     -3016.70f, -4114.40f,  3.00f, 0xC81867A4u},
    {PoiCategory::Safehouse, "Мотель Big Day",                     -2806.30f,  4514.10f, 24.30f, 0xE407B875u},
    {PoiCategory::Safehouse, "Хижина Creaking Pine",               -1983.40f,  6990.90f, 57.60f, 0x7F855103u},
    // 8 Food / 24-7 / Gas Stations (RE #L)
    {PoiCategory::FoodGas,   "24/7 Bayside",                        -419.90f,  1620.90f,  4.70f, 0x59124834u},
    {PoiCategory::FoodGas,   "24/7 Belville",                      -1798.20f,  2701.90f, 19.40f, 0xE60A0B3Du},
    {PoiCategory::FoodGas,   "24/7 Downtown",                       -896.90f,   105.80f, 12.80f, 0x0BAB32CEu},
    {PoiCategory::FoodGas,   "24/7 Millport",                      -1426.30f,  6359.40f, 98.90f, 0x02AC6134u},
    {PoiCategory::FoodGas,   "24/7 Ocean Beach",                    1801.10f,   310.70f,  4.60f, 0x6B1D9C99u},
    {PoiCategory::FoodGas,   "Заправка 24/7 Gas Belville",         -1825.80f,  2707.30f, 20.50f, 0x0B81511Fu},
    {PoiCategory::FoodGas,   "Заправка Xero Gas Grassrivers",      -6229.50f,  -761.20f,  8.50f, 0x17910A77u},
    {PoiCategory::FoodGas,   "Заправка LTD Gas Ocean Beach",        1625.20f,   132.90f,  3.30f, 0x30CE78E8u},
    // 5 Medical / Hospitals / Pharmacy (RE #L)
    {PoiCategory::Medical,   "Больница Vice City Hospital",        -1100.20f,   947.00f,  6.60f, 0xBCDA90ECu},
    {PoiCategory::Medical,   "Клиника St. Vitus Medical (С)",        986.10f,  2153.10f,  3.90f, 0xC83E451Cu},
    {PoiCategory::Medical,   "Клиника St. Vitus Medical (Ю)",       1026.80f,  2078.60f,  3.20f, 0xC83E451Cu},
    {PoiCategory::Medical,   "Аптека Hamlet Pharmacy",             -2566.70f, -3395.40f,  9.70f, 0x89D3DEF9u},
    {PoiCategory::Medical,   "Клиника Health Self Happiness",      -1320.60f,  2896.20f, 11.40f, 0xEBF54AAFu},
    // 10 Police / Military / Gun Stores / Pawn (RE #L)
    {PoiCategory::PoliceGun, "Полиция Vice City PD",               -1276.30f, -1414.80f,  4.00f, 0xAEDA53CFu},
    {PoiCategory::PoliceGun, "Полиция Hamlet PD",                  -2644.80f, -3518.20f, 11.00f, 0x045D4402u},
    {PoiCategory::PoliceGun, "Полиция Vice-Dale PD",                -793.50f,   804.20f,  5.60f, 0xFEFDA97Bu},
    {PoiCategory::PoliceGun, "РЛС M. Station Radar Base",          -4931.60f, -2544.30f,  3.00f, 0x6231C2D4u},
    {PoiCategory::PoliceGun, "Авиабаза Maroon Key AFS",            -4473.00f, -6927.60f,  3.90f, 0x09C0FF12u},
    {PoiCategory::PoliceGun, "Авиабаза Mile Zero Air Station",     -7357.40f, -6384.10f,  3.60f, 0xEF13DB66u},
    {PoiCategory::PoliceGun, "Оружейный Vice City Firearms",       -1358.90f,  -598.50f,  3.70f, 0x89686DEBu},
    {PoiCategory::PoliceGun, "Оружейный Phil's Ammu-Nation",       -1792.80f, -2462.60f,  5.80f, 0x048935D2u},
    {PoiCategory::PoliceGun, "Ломбард Pawn & Gun Port Gellhorn",   -6346.80f,  3364.90f,  6.70f, 0x685C3489u},
    {PoiCategory::PoliceGun, "Ломбард Martez Empeños",             -1211.80f,   130.70f,  4.40f, 0x9C4D66A2u},
}};

// RE Report #S §3 [PROVEN]: Lock-free SEH entity ECS pre-check predicates
// Prevents AV inside RAGE wrapper spinlock 0x004B40 (which would leak lock -> 30s watchdog crash!)
struct ZmEntityGuidPod { uint64_t lo; uint64_t hi; };
using ZmResolveEntityPodFn = void* (__fastcall*)(const ZmEntityGuidPod*);
using ZmEcsGetterPodFn     = void* (__fastcall*)(uint32_t);

__declspec(noinline)
bool seh_is_ped_fully_initialized_sw(uint64_t image_base, uint64_t lo, uint64_t hi,
                                     bool require_c14, bool require_audio) noexcept {
    if (image_base < 0x140000000ULL || (image_base & 0xFFFULL) != 0 || lo == 0) return false;
    alignas(16) ZmEntityGuidPod g{lo, hi};
    __try {
        auto resolve = reinterpret_cast<ZmResolveEntityPodFn>(
            static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_RESOLVE_PED_FROM_GUID));
        auto* ped = reinterpret_cast<uint8_t*>(resolve(&g));
        if (!ped) return false;

        const uint32_t ecs = *reinterpret_cast<const uint32_t*>(ped + 0x9C);
        if (ecs == 0) return false;

        if (require_c14) {
            auto get_c14 = reinterpret_cast<ZmEcsGetterPodFn>(
                static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_PED_ECS_C14_GETTER));
            if (!get_c14(ecs)) return false;
        }
        if (require_audio) {
            auto get_audio = reinterpret_cast<ZmEcsGetterPodFn>(
                static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_PED_ECS_AUDIO_GETTER));
            auto* comp = reinterpret_cast<uint8_t*>(get_audio(ecs));
            if (!comp) return false;
            volatile uint64_t flags = *reinterpret_cast<volatile uint64_t*>(comp + 0xE48);
            (void)flags;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline)
bool seh_is_vehicle_fully_initialized_sw(uint64_t image_base, uint64_t lo, uint64_t hi,
                                         bool require_c12) noexcept {
    if (image_base < 0x140000000ULL || (image_base & 0xFFFULL) != 0 || lo == 0) return false;
    alignas(16) ZmEntityGuidPod g{lo, hi};
    __try {
        auto resolve = reinterpret_cast<ZmResolveEntityPodFn>(
            static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_RESOLVE_VEH_FROM_GUID));
        auto* veh = reinterpret_cast<uint8_t*>(resolve(&g));
        if (!veh) return false;

        if (*reinterpret_cast<const uint8_t*>(veh + 0x30) != 2) return false;
        const uint32_t ecs = *reinterpret_cast<const uint32_t*>(veh + 0x9C);
        if (ecs == 0 || (ecs & 0x003E0000u) != 0x00040000u) return false;

        if (require_c12) {
            const uint32_t comps = *reinterpret_cast<const volatile uint32_t*>(
                static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_VEH_ECS_COMPS_PER_ENT));
            if (comps <= 0x12u || comps > 0x40u) return false;
            const uintptr_t index_table = *reinterpret_cast<const volatile uintptr_t*>(
                static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_VEH_ECS_INDEX_TABLE));
            const uintptr_t pools = *reinterpret_cast<const volatile uintptr_t*>(
                static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_VEH_ECS_POOLS));
            if (index_table < 0x10000ULL || pools < 0x10000ULL) return false;

            const uint32_t slot = ecs & 0x0001FFFFu;
            const uint64_t flat = static_cast<uint64_t>(slot) * comps + 0x12u;
            const uint16_t dense = *reinterpret_cast<const volatile uint16_t*>(index_table + flat * 2u);
            if (dense == 0xFFFFu) return false; // bikes/boats/trains without C12 fuel tank

            const uintptr_t span = pools + 0x12u * 0x10u;
            const uintptr_t base = *reinterpret_cast<const volatile uintptr_t*>(span);
            const uint64_t stride = *reinterpret_cast<const volatile uint64_t*>(span + 8u);
            if (base < 0x10000ULL || stride == 0 || stride > 0x4000ULL) return false;
            auto* c12 = reinterpret_cast<uint8_t*>(base + static_cast<uint64_t>(dense) * stride);
            volatile uint8_t touch = *reinterpret_cast<volatile uint8_t*>(c12);
            (void)touch;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Safe SEH reader for GTA VI 1.0.2.1 PED::GET_PED_NEARBY_VEHICLES scrArray (used for [R] outside car & RE #Q Trunk!)
__declspec(noinline)
int seh_copy_nearby_vehicles_sw(uint64_t arr_ptr, uint64_t* out_pairs, int max_count) noexcept {
    if (arr_ptr < 0x10000ULL || !out_pairs || max_count <= 0) return 0;
    __try {
        const auto* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(arr_ptr));
        const uint32_t count = *reinterpret_cast<const uint32_t*>(base + 0);
        const uint32_t cap = *reinterpret_cast<const uint32_t*>(base + 4);
        const uint32_t elem_sz = *reinterpret_cast<const uint32_t*>(base + 8);
        if (count == 0 || count > 256u || cap < count || elem_sz < 16u || elem_sz > 64u) return 0;
        const int n = std::min<int>(static_cast<int>(count), max_count);
        for (int i = 0; i < n; ++i) {
            const auto* elem = base + 16u + static_cast<size_t>(i) * elem_sz;
            out_pairs[i * 2 + 0] = *reinterpret_cast<const uint64_t*>(elem + 0);
            out_pairs[i * 2 + 1] = *reinterpret_cast<const uint64_t*>(elem + 8);
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Pure-POD SEH dumper for fwClipSetManager (0x0AB73AE8) & fwAnimDictionaryStore (0x0AB3CE78) (RE Report #G [PROVEN])
struct ClipAnimDumpResult {
    uint32_t clipset_count = 0;
    uint32_t clipset_sample[12]{};
    uint32_t animdict_count = 0;
    uint32_t animdict_sample[12]{};
};

void seh_dump_clipsets_and_animdicts(uint64_t image_base, ClipAnimDumpResult* out) {
    if (!out || image_base < 0x10000ULL) return;
    __try {
        // 1. fwClipSetManager @ RVA 0x0AB73AE8 -> +0x20 u32 groupCount, +0x28 ptr groups (0x110B each)
        const uint64_t mgr = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_CLIP_SET_MANAGER_PTR));
        if (mgr >= 0x10000ULL) {
            const uint32_t group_count = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(mgr + 0x20ULL));
            const uint64_t groups = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(mgr + 0x28ULL));
            if (groups >= 0x10000ULL && group_count > 0u && group_count <= 4096u) {
                for (uint32_t g = 0; g < group_count; ++g) {
                    const auto* grp = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(groups + static_cast<uint64_t>(g) * 0x110ULL));
                    for (int s = 0; s < 16; ++s) {
                        if (grp[s] < 0x80u) {
                            const uint32_t h = *reinterpret_cast<const uint32_t*>(grp + 0x10u + static_cast<size_t>(s) * 0x10u);
                            if (h != 0u) {
                                if (out->clipset_count < 12u) out->clipset_sample[out->clipset_count] = h;
                                ++out->clipset_count;
                            }
                        }
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }

    __try {
        // 2. fwAnimDictionaryStore @ 0x0AB3CE78 (entries 12B), 0x0AB3CE88 (buckets i32*), 0x0AB3CE90 (u32 bucketCount)
        const uint64_t entries = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_ANIM_DICT_ENTRIES_PTR));
        const uint64_t buckets = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_ANIM_DICT_BUCKETS_PTR));
        const uint32_t bcount = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_ANIM_DICT_BUCKET_COUNT));
        if (entries >= 0x10000ULL && buckets >= 0x10000ULL && bcount > 0u && bcount <= 65536u) {
            const auto* bptr = reinterpret_cast<const int32_t*>(static_cast<uintptr_t>(buckets));
            const auto* ebase = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(entries));
            for (uint32_t b = 0; b < bcount; ++b) {
                int32_t idx = bptr[b];
                int guard = 0;
                while (idx >= 0 && idx < 262144 && guard++ < 64) {
                    const auto* e = ebase + static_cast<size_t>(idx) * 12u;
                    const uint32_t h = *reinterpret_cast<const uint32_t*>(e + 0u);
                    const uint32_t v = *reinterpret_cast<const uint32_t*>(e + 4u);
                    const int32_t next = *reinterpret_cast<const int32_t*>(e + 8u);
                    if (h != 0u && (v & 0x3FFFFFu) != 0x3FFFFFu) {
                        if (out->animdict_count < 12u) out->animdict_sample[out->animdict_count] = h;
                        ++out->animdict_count;
                    }
                    idx = next;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

} // namespace

void ViseGameAdapter::reset_survival_world_systems() {
    clear_active_gps_poi();
    cleanup_day1_wrecks_and_barricades();
    cleanup_bag_props();
    cancel_build_ghost_preview(true);
    cleanup_native_interaction_prompts();
    close_native_menu_group();
    close_active_vehicle_trunk();
    reset_safehouse_systems();
    cached_prompt_trunk_veh_ = {};
    cached_prompt_trunk_has_pos_ = false;
    cached_prompt_trunk_open_ = false;
    cached_prompt_wreck_veh_ = {};
    cached_prompt_bag_ok_ = false;
    if (notif_soundbank_idx_ >= 0 && natives_capable_) {
        vise_native_ctx_v1 cl{};
        cl.arg_count = 1;
        cl.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(notif_soundbank_idx_));
        invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_CLEANUP, cl);
        notif_soundbank_idx_ = -1;
    }
    inventory_open_ = false;
    wheel_mode_ = HudRenderSnapshot::WheelMode::Pockets;
    wheel_selected_ = 0;
    wheel_trunk_put_mode_ = false;
    inv_status_msg_.clear();
    inv_partner_nearby_ = false;
    inv_near_safehouse_ = false;
    world_prompts_.clear();
    prompts_refresh_accum_sec_ = 0.2;
    inv_bag_sync_accum_sec_ = 1.0;
    prev_consume_hp_ = -1;
    wreck_loot_counter_ = 0;
    save_guard_warned_once_ = false;
    companion_group_ = {};
    last_bound_partner_ = {};
    partner_guard_mode_ = false;
    partner_sync_accum_sec_ = 2.0;
    last_partner_veh_order_ms_ = 0;
    day1_wrecks_seeded_ = false;
    day1_tick_accum_sec_ = 0.0;
    ptfx_core_requested_ = false;
    fuel_cans_ = 1;
    player_in_vehicle_hud_ = false;
    player_veh_fuel_pct_ = -1.0f;
    player_veh_engine_pct_ = 100.0f;
    player_armour_total_ = 0.0f;
    is_night_time_ = false;
    prev_clock_hour_ = -1;
    survival_day_ = 1;
    can_sleep_now_ = false;
    fuel_drain_accum_sec_ = 0.0;
    gps_category_cursor_ = 0;
    gps_target_label_.clear();
    interact_prompt_text_.clear();
    partner_status_text_.clear();
    if (infection_fx_active_ && natives_capable_) {
        vise_native_ctx_v1 clr{};
        invoke_native_checked(vise_natives_1021::CLEAR_TIMECYCLE_MODIFIER, clr);
        infection_fx_active_ = false;
    }
}

void ViseGameAdapter::stop_ptfx_safe(int32_t& handle) const {
    if (!natives_capable_ || handle <= 0) {
        handle = 0;
        return;
    }
    // RE Report #K [PROVEN]: STOP_PARTICLE_FX_LOOPED & REMOVE_PARTICLE_FX take STRICTLY 1 cell (i32 handle)!
    vise_native_ctx_v1 ex{};
    ex.arg_count = 1;
    ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
    if (invoke_native_checked(vise_natives_1021::GRAPHICS_DOES_PTFX_LOOPED_EXIST, ex) &&
        ex.return_count >= 1 && (ex.returns[0] & 0xFFULL) != 0) {
        vise_native_ctx_v1 st{};
        st.arg_count = 1;
        st.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
        invoke_native_checked(vise_natives_1021::GRAPHICS_STOP_PTFX_LOOPED, st);
        invoke_native_checked(vise_natives_1021::GRAPHICS_REMOVE_PTFX, st);
    }
    handle = 0;
}

ViseGameAdapter::EntityGuid ViseGameAdapter::native_vehicle_ped_is_using(EntityGuid ped) const {
    if (!natives_capable_ || !ped.valid()) return {};
    // RE Report #J [PROVEN]: PED::GET_VEHICLE_PED_IS_USING (3 cells, NULL-safe!)
    vise_native_ctx_v1 gv{};
    gv.arg_count = 3;
    gv.args[0] = ped.lo;
    gv.args[1] = ped.hi;
    gv.args[2] = 1; // includeEntering = true
    if (invoke_native_checked(vise_natives_1021::PED_GET_VEHICLE_USING, gv) && gv.return_count >= 2) {
        EntityGuid v{gv.returns[0], gv.returns[1]};
        if (v.valid() && native_does_entity_exist(v)) return v;
    }
    return {};
}

void ViseGameAdapter::clear_active_gps_poi() {
    if (natives_capable_) {
        vise_native_ctx_v1 stop{};
        stop.arg_count = 1;
        stop.args[0] = 1; // mission GPS slot 1 (RE #L [PROVEN])
        invoke_native_checked(vise_natives_1021::PATH_STOP_ROUTE_IN_GPS_SLOT, stop);

        if (gps_poi_blip_ != 0) {
            vise_native_ctx_v1 ex{};
            ex.arg_count = 1;
            ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(gps_poi_blip_));
            if (invoke_native_checked(vise_natives_1021::MAP_DOES_BLIP_EXIST, ex) &&
                ex.return_count >= 1 && (ex.returns[0] & 0xFFULL) != 0) {
                int32_t tmp = gps_poi_blip_;
                vise_native_ctx_v1 rm{};
                rm.arg_count = 1;
                rm.args[0] = reinterpret_cast<uint64_t>(&tmp);
                invoke_native_checked(vise_natives_1021::MAP_REMOVE_BLIP, rm);
            }
        }
    }
    gps_poi_blip_ = 0;
    gps_target_label_.clear();
}

void ViseGameAdapter::delete_owned_vehicle_safe(EntityGuid& veh) const {
    if (!natives_capable_ || !veh.valid()) {
        veh = {};
        return;
    }
    if (!native_does_entity_exist(veh)) {
        veh = {};
        return;
    }
    // RE Report #I [PROVEN]: DELETE_VEHICLE takes 1-cell alignas(16) pointer & zeroes 16B!
    vise_native_ctx_v1 sm{};
    sm.arg_count = 4;
    sm.args[0] = veh.lo;
    sm.args[1] = veh.hi;
    sm.args[2] = 1;
    sm.args[3] = 1;
    invoke_native_checked(vise_natives_1021::ENTITY_SET_AS_MISSION_ENTITY, sm);

    alignas(16) EntityGuid aligned = veh;
    vise_native_ctx_v1 dv{};
    dv.arg_count = 1;
    dv.args[0] = reinterpret_cast<uint64_t>(&aligned);
    invoke_native_checked(vise_natives_1021::VEH_DELETE_VEHICLE, dv);
    veh = {};
}

void ViseGameAdapter::delete_owned_object_safe(EntityGuid& obj) const {
    if (!natives_capable_ || !obj.valid()) {
        obj = {};
        return;
    }
    if (!native_does_entity_exist(obj)) {
        obj = {};
        return;
    }
    // RE Report #I [PROVEN]: DELETE_OBJECT takes 1-cell alignas(16) pointer & zeroes 16B!
    alignas(16) EntityGuid aligned = obj;
    vise_native_ctx_v1 dob{};
    dob.arg_count = 1;
    dob.args[0] = reinterpret_cast<uint64_t>(&aligned);
    invoke_native_checked(vise_natives_1021::OBJ_DELETE_OBJECT, dob);
    obj = {};
}

bool ViseGameAdapter::is_ped_ecs_ready_safe(EntityGuid ped, bool require_c14, bool require_audio) const {
    if (!ped.valid() || !build_1021_matched_ || image_base_ == 0) return ped.valid();
    return seh_is_ped_fully_initialized_sw(image_base_, ped.lo, ped.hi, require_c14, require_audio);
}

bool ViseGameAdapter::is_veh_c12_ready_safe(EntityGuid veh) const {
    if (!veh.valid() || !build_1021_matched_ || image_base_ == 0) return false;
    return seh_is_vehicle_fully_initialized_sw(image_base_, veh.lo, veh.hi, true);
}

void ViseGameAdapter::remove_barricade_navmesh_safe(uint32_t& navmesh_handle) const {
    if (navmesh_handle == 0xFFFFFFFFu) return;
    if (natives_capable_) {
        // RE Report #T [PROVEN]: PATH::REMOVE_NAVMESH_BLOCKING_OBJECT takes 1-cell u32* handlePtr!
        uint32_t h = navmesh_handle;
        vise_native_ctx_v1 rm{};
        rm.arg_count = 1;
        rm.args[0] = reinterpret_cast<uint64_t>(&h);
        invoke_native_checked(vise_natives_1021::PATH_REMOVE_NAVMESH_BLOCKING_OBJ, rm);
    }
    navmesh_handle = 0xFFFFFFFFu;
}

void ViseGameAdapter::cleanup_day1_wrecks_and_barricades() {
    if (natives_capable_) {
        for (const auto& p : pending_day1_spawns_) {
            if (p.req_id != 0) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = p.req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            }
        }
        for (auto& w : owned_wrecks_) {
            stop_ptfx_safe(w.ptfx_handle);
            delete_owned_vehicle_safe(w.veh);
        }
        for (auto& b : owned_barricades_) {
            stop_ptfx_safe(b.ptfx_handle);
            remove_barricade_navmesh_safe(b.navmesh_handle);
            delete_owned_object_safe(b.obj);
        }
    }
    pending_day1_spawns_.clear();
    owned_wrecks_.clear();
    owned_barricades_.clear();
}

void ViseGameAdapter::dump_clipsets_and_animdicts_once() {
    if (clipsets_dumped_ || !build_1021_matched_ || image_base_ == 0) return;
    clipsets_dumped_ = true;

    ClipAnimDumpResult res{};
    seh_dump_clipsets_and_animdicts(image_base_, &res);
    std::ostringstream oss;
    oss << "RE #G RuntimeDump: clipsets=" << res.clipset_count << " [";
    const uint32_t nc = std::min<uint32_t>(res.clipset_count, 8u);
    for (uint32_t i = 0; i < nc; ++i) {
        if (i > 0) oss << ",";
        char hb[16]{};
        std::snprintf(hb, sizeof(hb), "0x%08X", res.clipset_sample[i]);
        oss << hb;
    }
    oss << "] animdicts=" << res.animdict_count << " [";
    const uint32_t na = std::min<uint32_t>(res.animdict_count, 8u);
    for (uint32_t i = 0; i < na; ++i) {
        if (i > 0) oss << ",";
        char hb[16]{};
        std::snprintf(hb, sizeof(hb), "0x%08X", res.animdict_sample[i]);
        oss << hb;
    }
    oss << "]";
    write_adapter_log(oss.str());
}

void ViseGameAdapter::handle_swap_hero_input() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    if (native_is_player_switch_in_progress()) {
        show_zombie_subtitle("Переключение уже выполняется...", 1800);
        return;
    }

    const EntityGuid cur_ped = native_player_ped();
    const uint32_t cur_hash = native_get_player_character_hash();
    const HeroId target_hero = (cur_hash == vise_natives_1021::PERSCHAR_PLAYER_LUCIA) ? HeroId::Jason : HeroId::Lucia;
    const uint32_t target_hash = (target_hero == HeroId::Lucia)
                                     ? vise_natives_1021::PERSCHAR_PLAYER_LUCIA
                                     : vise_natives_1021::PERSCHAR_PLAYER_JASON;

    EntityGuid target_ped = native_partner_ped();
    if (!native_does_entity_exist(target_ped) || target_ped == cur_ped) {
        target_ped = resolve_or_spawn_protagonist_ped(target_hero, true);
    }
    if (!native_does_entity_exist(target_ped) || native_is_entity_dead(target_ped) || target_ped == cur_ped) {
        show_zombie_subtitle("Второй герой ещё не готов в мире — попробуйте через пару секунд", 2800);
        return;
    }

    // RE Report #H [PROVEN]: PLAYER::_CHANGE_PLAYER_TO_PED (6 cells: playerIdx=0, Ped16, bKeepTasks, bP3, bP4)
    vise_native_ctx_v1 sw{};
    sw.arg_count = 6;
    sw.args[0] = 0;
    sw.args[1] = target_ped.lo;
    sw.args[2] = target_ped.hi;
    sw.args[3] = 0;
    sw.args[4] = 0;
    sw.args[5] = 0;
    const bool ok = invoke_native_checked(vise_natives_1021::CHANGE_PLAYER_TO_PED, sw) &&
                    sw.return_count >= 1 && (sw.returns[0] & 0xFFULL) != 0;
    if (ok) {
        last_bound_partner_ = {}; // re-bind previous hero into Buddy companion AI on next sync!
        partner_sync_accum_sec_ = 2.0;
        prev_hero_hp_ = -1;
        prev_hero_ped_key_ = 0;
        const std::string who = (target_hash == vise_natives_1021::PERSCHAR_PLAYER_LUCIA) ? "Люсия" : "Джейсон";
        show_zombie_subtitle("Переключение героя: теперь вы играете за " + who + " ([F7])", 3000);
        write_adapter_log("DualHero Swap OK -> active=" + who);
    } else {
        show_zombie_subtitle("Не удалось переключиться на второго героя", 2400);
    }
}

void ViseGameAdapter::handle_toggle_partner_guard() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    const EntityGuid partner = last_bound_partner_;
    if (!native_does_entity_exist(partner) || native_is_entity_dead(partner) || partner == player_ped) {
        show_zombie_subtitle("Напарник ещё не рядом — дождитесь появления второго героя", 2600);
        return;
    }

    partner_guard_mode_ = !partner_guard_mode_;
    if (partner_guard_mode_) {
        // Remove from follow group and order guard at current position (RE #H [PROVEN] 4-cell ABI)
        vise_native_ctx_v1 rm{};
        rm.arg_count = 2;
        rm.args[0] = partner.lo;
        rm.args[1] = partner.hi;
        invoke_native_checked(vise_natives_1021::PED_REMOVE_FROM_GROUP, rm);

        vise_native_ctx_v1 gd{};
        gd.arg_count = 5;
        gd.args[0] = partner.lo;
        gd.args[1] = partner.hi;
        gd.args[2] = f32_to_cell_sw(14.0f);
        gd.args[3] = f32_to_cell_sw(14.0f);
        gd.args[4] = 1;
        invoke_native_checked(vise_natives_1021::TASK_GUARD_CURRENT_POSITION, gd);
        show_zombie_subtitle("Напарник: ОХРАНЯТЬ ПОЗИЦИЮ ([B] — позвать за собой)", 3200);
    } else {
        last_bound_partner_ = {}; // force immediate re-attach into Buddy + PedGroup follow
        partner_sync_accum_sec_ = 2.0;
        show_zombie_subtitle("Напарник: СЛЕДОВАТЬ ЗА МНОЙ ([B] — охранять точку)", 3200);
    }
}

void ViseGameAdapter::handle_loot_nearby_wreck() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;

    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    // Priority 0: TASK-01 Jason's House Fortification workbench / upgrade / repair / generator [E]
    if (!safehouse_interact_prompt().empty()) {
        handle_safehouse_interact();
        play_ui_notification_sound();
        return;
    }

    // Priority 1: Pick up a nearby dropped 3D physical bag (RE #N / R03)
    if (try_pickup_nearest_bag(player_ped, active_hero)) {
        return;
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};

    OwnedWreck* best = nullptr;
    float best_d = 4.2f;
    for (auto& w : owned_wrecks_) {
        if (w.looted || !native_does_entity_exist(w.veh)) continue;
        float vx = w.pos.x, vy = w.pos.y, vz = w.pos.z;
        native_get_entity_coords(w.veh, vx, vy, vz);
        w.pos = {vx, vy, vz};
        const float d = ZombieOutbreakEngine::distance_3d(ppos, w.pos);
        if (d < best_d) {
            best_d = d;
            best = &w;
        }
    }
    if (!best) {
        // Priority 3: Dynamic Vehicle Trunk open/close ([E] opens trunk -> THEN loot/inventory becomes available!)
        (void)try_toggle_nearby_vehicle_trunk(player_ped);
        return;
    }

    // Two-step realistic trunk flow: first [E] ONLY opens the trunk lid; second [E] loots the open trunk!
    if (!best->trunk_opened) {
        best->trunk_opened = true;
        vise_native_ctx_v1 op{};
        op.arg_count = 5;
        op.args[0] = best->veh.lo;
        op.args[1] = best->veh.hi;
        op.args[2] = 5; // door 5 = Boot/Trunk
        op.args[3] = 0; // loose = false
        op.args[4] = 0; // smooth open
        invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_OPEN, op);
        play_ui_notification_sound();
        prompts_refresh_accum_sec_ = 0.2; // immediately switch prompt from "Открыть багажник" -> "Обыскать"
        return;
    }

    best->looted = true;

    // Clear highlight once looted
    vise_native_ctx_v1 hl{};
    hl.arg_count = 5;
    hl.args[0] = best->veh.lo;
    hl.args[1] = best->veh.hi;
    hl.args[2] = 0;
    hl.args[3] = pack_xy_sw(0.0f, 0.0f);
    hl.args[4] = f32_to_cell_sw(0.0f);
    invoke_native_checked(vise_natives_1021::GRAPHICS_SET_HIGHLIGHT_ENT, hl);

    // Reward medkits + fuel can/toolkit + REAL Inventory items (food/drinks/meds/tools) + spare 3D Bag!
    const int med_gain = 1;
    zombie_engine_.add_medkits(med_gain);
    fuel_cans_ = std::min(9, fuel_cans_ + 1);

    const int lroll = wreck_loot_counter_++;
    // TASK-01 + v0.3.0 economy: rare guns, plentiful scattered ammo packs, food, and wood/metal materials!
    add_safehouse_scavenged_materials(2, 1, ((lroll % 3) == 0) ? 1 : 0, best->is_emergency ? 1 : 0);
    inventory_engine_.add_item_to_hero(active_hero, ItemType::WoodScrap, 2);
    inventory_engine_.add_item_to_hero(active_hero, ItemType::MetalScrap, 1);

    const ItemType ammo_drop = ((lroll % 3) == 0) ? ItemType::AmmoPistol
                             : ((lroll % 3) == 1) ? ItemType::AmmoShotgun
                                                  : ItemType::AmmoRifle;
    inventory_engine_.add_item_to_hero(active_hero, ammo_drop, 1);

    const ItemType food_drop = ((lroll % 3) == 0) ? ItemType::RationBread
                             : ((lroll % 3) == 1) ? ItemType::EnergyDrink
                                                  : ItemType::SodaCan;
    inventory_engine_.add_item_to_hero(active_hero, food_drop, 1);
    inventory_engine_.add_item_to_hero(active_hero, ItemType::FuelCan, 1);
    if (best->is_emergency) {
        inventory_engine_.add_item_to_hero(active_hero, ItemType::Medkit, 1);
        inventory_engine_.add_item_to_hero(active_hero, ItemType::Bandage, 2);
    } else if ((lroll % 2) == 0) {
        inventory_engine_.add_item_to_hero(active_hero, ItemType::Toolbox, 1);
    } else {
        inventory_engine_.add_item_to_hero(active_hero, ItemType::CarBattery, 1);
    }

    // Spawn a physical 3D lootable Bag next to every 2nd wreck or emergency vehicle (RE #N)!
    bool spawned_bag = false;
    if (best->is_emergency || (lroll % 2) == 1) {
        const BagTier btier = best->is_emergency ? BagTier::FirstAidBag : BagTier::DuffleBag;
        const uint32_t new_bag = inventory_engine_.spawn_bag_in_world(
            btier,
            static_cast<double>(px) + 1.15,
            static_cast<double>(py) + 0.65,
            static_cast<double>(pz));
        if (new_bag != 0) {
            inventory_engine_.add_item_to_container(new_bag, ItemType::RationBread, 2);
            inventory_engine_.add_item_to_container(new_bag, best->is_emergency ? ItemType::Medkit : ItemType::EnergyDrink, 1);
            inv_bag_sync_accum_sec_ = 2.0; // spawn 3D bag prop immediately
            spawned_bag = true;
        }
    }

    bool added_armour = false;
    if (best->is_emergency) {
        // RE Report #J [PROVEN]: 6-zone armour via _FORCE_SET_PED_ARMOUR_ON_BODY_PART (zone 0..5 STRICT, dmgMode=false)
        for (int32_t zone = 0; zone <= 5; ++zone) {
            float max_a = 100.0f;
            vise_native_ctx_v1 gm{};
            gm.arg_count = 3;
            gm.args[0] = player_ped.lo; gm.args[1] = player_ped.hi;
            gm.args[2] = static_cast<uint64_t>(zone);
            if (invoke_native_checked(vise_natives_1021::PED_GET_MAX_ARMOUR_BODY_PART, gm) && gm.return_count >= 1) {
                uint32_t bits = static_cast<uint32_t>(gm.returns[0] & 0xFFFFFFFFULL);
                float v = 0.0f;
                std::memcpy(&v, &bits, sizeof(v));
                if (std::isfinite(v) && v > 0.0f && v <= 200.0f) max_a = v;
            }
            vise_native_ctx_v1 fa{};
            fa.arg_count = 5;
            fa.args[0] = player_ped.lo; fa.args[1] = player_ped.hi;
            fa.args[2] = f32_to_cell_sw(max_a * 0.50f);
            fa.args[3] = static_cast<uint64_t>(zone);
            fa.args[4] = 0; // dmgMode = false!
            invoke_native_checked(vise_natives_1021::PED_FORCE_SET_ARMOUR_BODY_PART, fa);
        }
        added_armour = true;
    }

    bool added_ammo = false;
    vise_native_ctx_v1 gw{};
    gw.arg_count = 2;
    gw.args[0] = player_ped.lo;
    gw.args[1] = player_ped.hi;
    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_SELECTED_PED_WEAPON, gw) && gw.return_count >= 1) {
        const uint32_t weap = static_cast<uint32_t>(gw.returns[0] & 0xFFFFFFFFULL);
        if (weap != 0u && weap != vise_natives_1021::WEAPON_HASH_UNARMED) {
            vise_native_ctx_v1 at{};
            at.arg_count = 3;
            at.args[0] = player_ped.lo;
            at.args[1] = player_ped.hi;
            at.args[2] = weap;
            if (invoke_native_checked(vise_natives_1021::WEAPON_GET_AMMO_TYPE_FROM_WEAPON, at) && at.return_count >= 1) {
                const uint32_t ammo_type = static_cast<uint32_t>(at.returns[0] & 0xFFFFFFFFULL);
                if (ammo_type != 0u) {
                    vise_native_ctx_v1 ga{};
                    ga.arg_count = 3;
                    ga.args[0] = player_ped.lo;
                    ga.args[1] = player_ped.hi;
                    ga.args[2] = ammo_type;
                    int32_t cur_ammo = 0;
                    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_PED_AMMO_BY_TYPE, ga) && ga.return_count >= 1) {
                        cur_ammo = static_cast<int32_t>(ga.returns[0] & 0xFFFFFFFFULL);
                    }
                    vise_native_ctx_v1 sa{};
                    sa.arg_count = 5;
                    sa.args[0] = player_ped.lo;
                    sa.args[1] = player_ped.hi;
                    sa.args[2] = ammo_type;
                    sa.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(std::min(999, cur_ammo + 24)));
                    sa.args[4] = vise_natives_1021::WEAPON_AMMO_ACQUIRE_REASON;
                    invoke_native_checked(vise_natives_1021::WEAPON_SET_PED_AMMO_BY_TYPE, sa);
                    added_ammo = true;
                }
            }
        }
    }

    std::string loot_msg = std::string("+ ") + InventoryEngine::item_spec(food_drop).name_ru + "\n+ Канистра  + Материалы";
    if (added_ammo) loot_msg += "\n+ 24 Патроны";
    if (added_armour) loot_msg += "\n+ Броня";
    if (spawned_bag) loot_msg += "\n+ Сумка рядом";
    play_ui_notification_sound();
    show_native_hud_toast("Найдено", loot_msg, 3.6f);
    write_adapter_log("Day1 Wreck looted into InventoryEngine: food=" + std::to_string(static_cast<int>(food_drop)) +
                      (added_ammo ? " +24 ammo" : "") + (added_armour ? " +armour6z" : "") +
                      (spawned_bag ? " +3D_bag" : ""));
}

void ViseGameAdapter::handle_refuel_or_repair_vehicle() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;
    EntityGuid veh = native_vehicle_ped_is_using(player_ped);
    if (!veh.valid()) {
        // REVIEW-01 P2-01 FIX: Actually parse PED_GET_PED_NEARBY_VEHICLES and select closest car <= 4.5m!
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (native_get_entity_coords(player_ped, px, py, pz)) {
            const Vec3f ppos{px, py, pz};
            uint64_t out_ptr = 0;
            vise_native_ctx_v1 gnv{};
            gnv.arg_count = 3;
            gnv.args[0] = player_ped.lo; gnv.args[1] = player_ped.hi;
            gnv.args[2] = reinterpret_cast<uint64_t>(&out_ptr);
            if (invoke_native_checked(vise_natives_1021::PED_GET_PED_NEARBY_VEHICLES, gnv) && out_ptr >= 0x10000ULL) {
                uint64_t pairs[32]{};
                const int cnt = seh_copy_nearby_vehicles_sw(out_ptr, pairs, 16);
                float best_d = 4.5f;
                for (int i = 0; i < cnt; ++i) {
                    const EntityGuid cand{pairs[i * 2 + 0], pairs[i * 2 + 1]};
                    if (!cand.valid() || !native_does_entity_exist(cand)) continue;
                    float vx = 0.0f, vy = 0.0f, vz = 0.0f;
                    if (!native_get_entity_coords(cand, vx, vy, vz)) continue;
                    const float d = ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz});
                    if (d < best_d) {
                        best_d = d;
                        veh = cand;
                    }
                }
            }
        }
    }
    if (!veh.valid() || !native_does_entity_exist(veh)) {
        show_zombie_subtitle("Подойдите вплотную к машине или сядьте в неё для заправки/ремонта [R]", 2800);
        return;
    }

    // Check fuel can / repair supply ONLY AFTER valid vehicle is found (REVIEW-01 P2-01 FIX!)
    bool used_from_inv = false;
    if (fuel_cans_ <= 0) {
        const HeroId cur_h = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                 ? HeroId::Lucia
                                 : HeroId::Jason;
        if (!inventory_engine_.consume_one_item_from_hero(cur_h, ItemType::FuelCan) &&
            !inventory_engine_.consume_one_item_from_hero(cur_h, ItemType::Toolbox) &&
            !inventory_engine_.consume_one_item_from_hero(cur_h, ItemType::CarBattery)) {
            show_zombie_subtitle("Нет канистр/ремкомплектов! Обыскивайте брошенные машины [E] или откройте [I]", 2800);
            return;
        }
        used_from_inv = true;
    } else {
        --fuel_cans_;
    }
    (void)used_from_inv;
    // RE Report #J + #S [PROVEN]: Guard petrol natives with lock-free C12 pre-check so bikes/boats NEVER fault!
    float new_frac = 0.75f;
    if (is_veh_c12_ready_safe(veh)) {
        float cap = 0.0f, lvl = 0.0f;
        vise_native_ctx_v1 gp{};
        gp.arg_count = 4;
        gp.args[0] = veh.lo; gp.args[1] = veh.hi;
        gp.args[2] = reinterpret_cast<uint64_t>(&cap);
        gp.args[3] = reinterpret_cast<uint64_t>(&lvl);
        if (invoke_native_checked(vise_natives_1021::VEH_GET_PETROL_CAP_AND_LEVEL, gp) && cap > 0.01f) {
            new_frac = std::clamp((lvl / cap) + 0.45f, 0.0f, 1.0f);
        }
        vise_native_ctx_v1 sp{};
        sp.arg_count = 3;
        sp.args[0] = veh.lo; sp.args[1] = veh.hi;
        sp.args[2] = f32_to_cell_sw(new_frac);
        invoke_native_checked(vise_natives_1021::VEH_SET_PETROL_LEVEL_FRACTION, sp);
    }

    // Partial mechanical repair: engine to 1.0 + tyres 0..7 + clear undriveable + restart engine!
    vise_native_ctx_v1 eh{};
    eh.arg_count = 3;
    eh.args[0] = veh.lo; eh.args[1] = veh.hi;
    eh.args[2] = f32_to_cell_sw(1.0f);
    invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_HEALTH, eh);

    for (int32_t w = 0; w <= 7; ++w) {
        vise_native_ctx_v1 tf{};
        tf.arg_count = 3;
        tf.args[0] = veh.lo; tf.args[1] = veh.hi;
        tf.args[2] = static_cast<uint64_t>(w);
        invoke_native_checked(vise_natives_1021::VEH_SET_TYRE_FIXED, tf);
    }

    vise_native_ctx_v1 ud{};
    ud.arg_count = 3;
    ud.args[0] = veh.lo; ud.args[1] = veh.hi;
    ud.args[2] = 0;
    invoke_native_checked(vise_natives_1021::VEH_SET_UNDRIVEABLE, ud);

    vise_native_ctx_v1 eo{};
    eo.arg_count = 5;
    eo.args[0] = veh.lo; eo.args[1] = veh.hi;
    eo.args[2] = 1; eo.args[3] = 1; eo.args[4] = 0;
    invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_ON, eo);

    char msg[128]{};
    std::snprintf(msg, sizeof(msg), "Заправка и ремонт: бак %.0f%%, двигатель и шины починены! (Канистр: %d)",
                  new_frac * 100.0f, fuel_cans_);
    show_zombie_subtitle(msg, 3400);
    write_adapter_log("Vehicle refueled & partially repaired (RE #J): fuel=" + std::to_string(static_cast<int>(new_frac * 100.0f)) + "%");
}

void ViseGameAdapter::handle_sleep_in_safehouse() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    if (!can_sleep_now_) {
        show_zombie_subtitle("Спать можно только внутри убежища (нажмите [G] для маршрута до ближайшего)", 3200);
        return;
    }
    const uint64_t now_ms = GetTickCount64();
    if (now_ms - last_sleep_ms_ < 3000u) return;
    last_sleep_ms_ = now_ms;

    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;

    // RE Report #L [PROVEN]: CLOCK::ADD_TO_CLOCK_TIME(8, 0, 0) advances +8h WITHOUT firing SKIP_TIME story event!
    // REVIEW-01 P1-11 FIX: Correctly advance survival_day_ on midnight crossing (e.g. 18:00 -> 02:00)!
    const int next_hour_total = clock_hour_ + 8;
    survival_day_ += (next_hour_total / 24);
    clock_hour_ = next_hour_total % 24;
    prev_clock_hour_ = clock_hour_;

    vise_native_ctx_v1 add_clk{};
    add_clk.arg_count = 3;
    add_clk.args[0] = 8;
    add_clk.args[1] = 0;
    add_clk.args[2] = 0;
    invoke_native_checked(vise_natives_1021::CLOCK_ADD_TO_CLOCK_TIME, add_clk);

    // Restore hero HP (7-cell SET_ENTITY_HEALTH!) & full Stamina (RE #J [PROVEN] PED::_RESTORE_PED_STAMINA)
    const int32_t max_hp = native_get_ped_max_health(player_ped);
    if (max_hp > 0) {
        vise_native_ctx_v1 sh{};
        sh.arg_count = 7;
        sh.args[0] = player_ped.lo; sh.args[1] = player_ped.hi;
        sh.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(max_hp));
        sh.args[3] = 0; sh.args[4] = 0; sh.args[5] = 0; sh.args[6] = 0;
        invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, sh);
    }
    vise_native_ctx_v1 rs{};
    rs.arg_count = 3;
    rs.args[0] = player_ped.lo; rs.args[1] = player_ped.hi;
    rs.args[2] = f32_to_cell_sw(1.0f);
    invoke_native_checked(vise_natives_1021::PED_RESTORE_STAMINA, rs);

    // REVIEW-01 P0-04 + P2-06 + P2-07 FIX: NEVER pass replace_world_clear_old_backup=true on same-world sleep save,
    // check SaveError, and log result!
    bool save_ok = false;
    std::string save_err;
    if (saves_ && fsm_) {
        const std::string pid = fsm_->active_profile_id();
        const int target_slot = fsm_->active_slot().value_or(1);
        const std::string wid = fsm_->active_world_id().empty()
                                    ? SaveEngine::generate_world_id(pid, target_slot)
                                    : fsm_->active_world_id();
        const auto live = capture_live_world_state(wid);
        if (live.has_value() && SaveEngine::is_valid_profile_id(pid)) {
            const SaveError se = saves_->save_slot(pid, target_slot, *live, &save_err, false);
            save_ok = (se == SaveError::Ok);
            fsm_->sync_runtime_state();
            write_adapter_log("Safehouse Sleep Save slot=" + std::to_string(target_slot) +
                              " wid=" + wid + " ok=" + (save_ok ? "YES" : ("NO:" + save_err)));
        }
    }

    if (save_ok) {
        show_zombie_subtitle("Вы проспали 8 часов (День " + std::to_string(survival_day_) + ") — силы восстановлены, мир сохранён!", 3600);
    } else {
        show_zombie_subtitle("Вы проспали 8 часов, но автосохранение не удалось — сохраните через [F6]!", 4200);
    }
}

void ViseGameAdapter::handle_cycle_gps_poi() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};

    clear_active_gps_poi();
    gps_category_cursor_ = (gps_category_cursor_ + 1) % 5; // 0=Off, 1=Safehouse, 2=Medical, 3=Food/Gas, 4=Police/Arms
    if (gps_category_cursor_ == 0) {
        show_zombie_subtitle("GPS-маршрут выживания отключён ([G])", 2400);
        return;
    }

    const PoiCategory want_cat = static_cast<PoiCategory>(gps_category_cursor_);
    const LeonidaPoiEntry* best = nullptr;
    float best_d = 1e9f;
    for (const auto& poi : kLeonidaPois) {
        if (poi.cat != want_cat) continue;
        const float d = ZombieOutbreakEngine::distance_2d(ppos, {poi.x, poi.y, poi.z});
        if (d < best_d) {
            best_d = d;
            best = &poi;
        }
    }
    if (!best) return;

    // RE Report #L [PROVEN]: MAP::BLIP_ADD_FOR_COORDS + _BLIP_SET_TEXT_BY_HASH + BLIP_ADD_MODIFIER + VISE::_START_GPS_ROUTE_TO_BLIP!
    vise_native_ctx_v1 b{};
    b.arg_count = 3;
    b.args[0] = vise_natives_1021::BLIP_STYLE_OBJECTIVE;
    b.args[1] = pack_xy_sw(best->x, best->y);
    b.args[2] = f32_to_cell_sw(best->z);
    if (!invoke_native_checked(vise_natives_1021::MAP_BLIP_ADD_FOR_COORDS, b) || b.return_count < 1) return;
    const int32_t handle = static_cast<int32_t>(b.returns[0] & 0xFFFFFFFFULL);
    if (handle == 0) return;

    gps_poi_blip_ = handle;
    const uint32_t col = (want_cat == PoiCategory::Safehouse) ? vise_natives_1021::BLIP_COLOR_YELLOW
                       : (want_cat == PoiCategory::Medical)   ? vise_natives_1021::BLIP_COLOR_RED
                                                              : vise_natives_1021::GPS_COLOR_ZOMBIE_GREEN;
    vise_native_ctx_v1 ov{};
    ov.arg_count = 3;
    ov.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
    ov.args[1] = 1;
    ov.args[2] = col;
    invoke_native_checked(vise_natives_1021::MAP_BLIP_OVERRIDE_COLOUR, ov);

    if (best->label_hash != 0u) {
        vise_native_ctx_v1 txt{};
        txt.arg_count = 2;
        txt.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
        txt.args[1] = best->label_hash;
        invoke_native_checked(vise_natives_1021::MAP_BLIP_SET_TEXT_BY_HASH, txt);
    }

    vise_native_ctx_v1 mod{};
    mod.arg_count = 2;
    mod.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
    mod.args[1] = vise_natives_1021::BLIP_MOD_SHOW_DISTANCE;
    invoke_native_checked(vise_natives_1021::MAP_BLIP_ADD_MODIFIER, mod);

    vise_native_ctx_v1 gps{};
    gps.arg_count = 4;
    gps.args[0] = 1; // slot 1 (mission GPS route — shows distance!)
    gps.args[1] = vise_natives_1021::GPS_COLOR_ZOMBIE_GREEN;
    gps.args[2] = 0; // default flags
    gps.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
    invoke_native_checked(vise_natives_1021::VISE_START_GPS_ROUTE_TO_BLIP, gps);

    char buf[140]{};
    std::snprintf(buf, sizeof(buf), "%s (%.0f м)", best->name_ru, best_d);
    gps_target_label_ = buf;
    show_zombie_subtitle("GPS-маршрут [G]: " + gps_target_label_, 3600);
    write_adapter_log("Leonida POI GPS route set (RE #L): " + gps_target_label_);
}

void ViseGameAdapter::handle_place_barricade() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped) || native_is_ped_in_any_vehicle(player_ped)) {
        return;
    }

    // Cap at 10 active player-built structures (recycle oldest safely including PTFX & RE #T navmesh blocker!)
    if (owned_barricades_.size() >= 10u) {
        stop_ptfx_safe(owned_barricades_.front().ptfx_handle);
        remove_barricade_navmesh_safe(owned_barricades_.front().navmesh_handle);
        delete_owned_object_safe(owned_barricades_.front().obj);
        owned_barricades_.erase(owned_barricades_.begin());
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const float hdg = native_get_entity_heading_rad(player_ped);
    const float bx = px - std::sin(hdg) * 2.1f;
    const float by = py + std::cos(hdg) * 2.1f;
    const float bz = pz;

    const int variant = barricade_spawn_counter_++;
    const uint64_t model64 = kBarricadePropModels[static_cast<size_t>(variant % static_cast<int>(kBarricadePropModels.size()))];

    vise_native_ctx_v1 rm{};
    rm.arg_count = 2;
    rm.args[0] = model64;
    rm.args[1] = 0; // RE audit fix: STREAMING::REQUEST_MODEL takes 2 cells (u64, b p1=false)!
    invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

    // RE #I + VISE 1.1.0 [PROVEN]: VISE::_CREATE_OBJECT_TRACKED(model64, Vec3(2), bool dynamic) -> u32 reqId
    vise_native_ctx_v1 co{};
    co.arg_count = 4;
    co.args[0] = model64;
    co.args[1] = pack_xy_sw(bx, by);
    co.args[2] = f32_to_cell_sw(bz);
    co.args[3] = 0; // static heavy barricade
    if (invoke_native_checked(vise_natives_1021::VISE_CREATE_OBJECT_TRACKED, co) && co.return_count >= 1) {
        const uint32_t req_id = static_cast<uint32_t>(co.returns[0] & 0xFFFFFFFFULL);
        if (req_id != 0u) {
            PendingTrackedSpawn ps{};
            ps.req_id = req_id;
            ps.is_vehicle = false;
            ps.target_pos = {bx, by, bz};
            ps.heading_rad = hdg;
            ps.variant_idx = variant;
            pending_day1_spawns_.push_back(ps);
            show_zombie_subtitle("Установка баррикады... ([K])", 2200);
        }
    }
}

void ViseGameAdapter::tick_survival_world_systems(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped)) return;

    // Run ClipSet/AnimDict diagnostic dump only when [F8] diagnostic overlay is explicitly opened
    if (diagnostic_open_) {
        dump_clipsets_and_animdicts_once();
    }

    // 1. High-Infection Timecycle Visual FX (RE #H [PROVEN] hash-based Timecycle!)
    {
        const float inf = zombie_engine_.hero_infection_pct(active_hero);
        if (inf >= 55.0f) {
            const uint32_t tc_hash = (inf >= 80.0f) ? vise_natives_1021::TC_HASH_DRUNK : vise_natives_1021::TC_HASH_PLAYER_HEALTH_LOW;
            const float pulse = 0.08f * std::sin(static_cast<float>(in_world_elapsed_sec_) * 3.2f);
            const float str = std::clamp(0.22f + ((inf - 55.0f) / 45.0f) * 0.58f + pulse, 0.15f, 0.85f);

            vise_native_ctx_v1 stc{};
            stc.arg_count = 1;
            stc.args[0] = tc_hash;
            invoke_native_checked(vise_natives_1021::GRAPHICS_SET_TIMECYCLE_HASH, stc);

            vise_native_ctx_v1 ss{};
            ss.arg_count = 1;
            ss.args[0] = f32_to_cell_sw(str);
            invoke_native_checked(vise_natives_1021::GRAPHICS_SET_TIMECYCLE_STR, ss);
            infection_fx_active_ = true;
        } else if (infection_fx_active_) {
            vise_native_ctx_v1 clr{};
            invoke_native_checked(vise_natives_1021::CLEAR_TIMECYCLE_MODIFIER, clr);
            infection_fx_active_ = false;
        }
    }

    // 2. Poll pending VISE tracked Day-1 wreck & 3D barricade spawns
    for (auto it = pending_day1_spawns_.begin(); it != pending_day1_spawns_.end();) {
        it->elapsed_sec += dt_seconds;
        vise_native_ctx_v1 res{};
        res.arg_count = 1;
        res.args[0] = it->req_id;
        int32_t state = 0;
        EntityGuid ent{};
        if (invoke_native_checked(vise_natives_1021::VISE_CREATE_RESULT, res) && res.return_count >= 1) {
            state = static_cast<int32_t>(res.returns[0] & 0xFFFFFFFFULL);
            if (res.return_count >= 3) {
                ent.lo = res.returns[1];
                ent.hi = res.returns[2];
            }
        }

        if (state == 2 && ent.valid() && native_does_entity_exist(ent)) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = it->req_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);

            if (it->is_vehicle) {
                // Apply RE #I [PROVEN] Day-1 Abandoned Wreck Recipe!
                vise_native_ctx_v1 og{};
                og.arg_count = 5;
                og.args[0] = ent.lo; og.args[1] = ent.hi;
                og.args[2] = 0; og.args[3] = 0; og.args[4] = 0;
                invoke_native_checked(vise_natives_1021::VEH_SET_ON_GROUND_PROPERLY, og);

                vise_native_ctx_v1 eo{};
                eo.arg_count = 5;
                eo.args[0] = ent.lo; eo.args[1] = ent.hi;
                eo.args[2] = 0; eo.args[3] = 1; eo.args[4] = 1;
                invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_ON, eo);

                vise_native_ctx_v1 eh{};
                eh.arg_count = 3;
                eh.args[0] = ent.lo; eh.args[1] = ent.hi;
                eh.args[2] = f32_to_cell_sw(0.18f); // 0..1 scale (smoking/dead without exploding!)
                invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_HEALTH, eh);

                vise_native_ctx_v1 bh{};
                bh.arg_count = 3;
                bh.args[0] = ent.lo; bh.args[1] = ent.hi;
                bh.args[2] = f32_to_cell_sw(0.35f);
                invoke_native_checked(vise_natives_1021::VEH_SET_BODY_HEALTH, bh);

                vise_native_ctx_v1 lt{};
                lt.arg_count = 3;
                lt.args[0] = ent.lo; lt.args[1] = ent.hi;
                lt.args[2] = 1; // 1 = off (RE #I [PROVEN])
                invoke_native_checked(vise_natives_1021::VEH_SET_LIGHTS, lt);

                // RE Report #K [PROVEN]: Real flashing emergency lights (muted sirens) on ambulance/police wrecks!
                const bool is_emerg = (it->variant_idx % 6 == 0 || it->variant_idx % 6 == 2);
                if (is_emerg) {
                    vise_native_ctx_v1 ms{};
                    ms.arg_count = 3;
                    ms.args[0] = ent.lo; ms.args[1] = ent.hi; ms.args[2] = 1; // mute siren audio
                    invoke_native_checked(vise_natives_1021::VEH_SET_HAS_MUTED_SIRENS, ms);

                    vise_native_ctx_v1 sl{};
                    sl.arg_count = 3;
                    sl.args[0] = ent.lo; sl.args[1] = ent.hi; sl.args[2] = 1; // flashing emergency lights ON!
                    invoke_native_checked(vise_natives_1021::VEH_SET_SPECIAL_LIGHTS, sl);
                } else if ((it->variant_idx & 1) == 0) {
                    // Hazard flashers on civilian crashed cars
                    vise_native_ctx_v1 ind{};
                    ind.arg_count = 4;
                    ind.args[0] = ent.lo; ind.args[1] = ent.hi;
                    ind.args[2] = 1; ind.args[3] = 1;
                    invoke_native_checked(vise_natives_1021::VEH_SET_INDICATOR_LIGHTS, ind);
                }

                vise_native_ctx_v1 dt_lvl{};
                dt_lvl.arg_count = 3;
                dt_lvl.args[0] = ent.lo; dt_lvl.args[1] = ent.hi;
                dt_lvl.args[2] = f32_to_cell_sw(0.85f); // 0..1 scale!
                invoke_native_checked(vise_natives_1021::VEH_SET_DIRT_LEVEL, dt_lvl);

                vise_native_ctx_v1 ud{};
                ud.arg_count = 3;
                ud.args[0] = ent.lo; ud.args[1] = ent.hi;
                ud.args[2] = 1;
                invoke_native_checked(vise_natives_1021::VEH_SET_UNDRIVEABLE, ud);

                // Pop open driver door or hood
                vise_native_ctx_v1 dr{};
                dr.arg_count = 5;
                dr.args[0] = ent.lo; dr.args[1] = ent.hi;
                dr.args[2] = ((it->variant_idx % 2) == 0) ? 0 : 4;
                dr.args[3] = 1; dr.args[4] = 1;
                invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_OPEN, dr);

                // Smash windshield / front window + burst 1 tire
                vise_native_ctx_v1 sw{};
                sw.arg_count = 3;
                sw.args[0] = ent.lo; sw.args[1] = ent.hi;
                sw.args[2] = 0;
                invoke_native_checked(vise_natives_1021::VEH_SMASH_WINDOW, sw);

                vise_native_ctx_v1 tb{};
                tb.arg_count = 5;
                tb.args[0] = ent.lo; tb.args[1] = ent.hi;
                tb.args[2] = static_cast<uint64_t>(it->variant_idx % 4);
                tb.args[3] = 1;
                tb.args[4] = f32_to_cell_sw(0.0f);
                invoke_native_checked(vise_natives_1021::VEH_SET_TYRE_BURST, tb);

                // Subtle emerald loot highlight (RE #I [PROVEN] NULL-safe!)
                vise_native_ctx_v1 hl{};
                hl.arg_count = 5;
                hl.args[0] = ent.lo; hl.args[1] = ent.hi;
                hl.args[2] = 1;
                hl.args[3] = pack_xy_sw(0.25f, 0.92f);
                hl.args[4] = f32_to_cell_sw(0.45f);
                invoke_native_checked(vise_natives_1021::GRAPHICS_SET_HIGHLIGHT_ENT, hl);

                float vx = it->target_pos.x, vy = it->target_pos.y, vz = it->target_pos.z;
                native_get_entity_coords(ent, vx, vy, vz);

                // RE Report #K [PROVEN]: Attach live-verified 'core' PTFX engine smoke / electric sparks on Day-1 wrecks!
                int32_t fx_h = 0;
                vise_native_ctx_v1 hl_ptfx{};
                hl_ptfx.arg_count = 1;
                hl_ptfx.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
                if (invoke_native_checked(vise_natives_1021::STREAMING_HAS_PTFX_ASSET_LOADED, hl_ptfx) &&
                    hl_ptfx.return_count >= 1 && (hl_ptfx.returns[0] & 0xFFULL) != 0) {
                    vise_native_ctx_v1 up{};
                    up.arg_count = 1;
                    up.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
                    invoke_native_checked(vise_natives_1021::GRAPHICS_USE_PTFX_ASSET, up);

                    const uint32_t fx_hash = ((it->variant_idx % 2) == 0)
                                                 ? vise_natives_1021::PTFX_FX_ENGINE_SMOKE
                                                 : vise_natives_1021::PTFX_FX_ELECTRIC_SPARKS;
                    vise_native_ctx_v1 pf{};
                    pf.arg_count = 11;
                    pf.args[0] = fx_hash;
                    pf.args[1] = pack_xy_sw(vx, vy);
                    pf.args[2] = f32_to_cell_sw(vz + 0.85f);
                    pf.args[3] = pack_xy_sw(0.0f, 0.0f);
                    pf.args[4] = f32_to_cell_sw(0.0f);
                    pf.args[5] = f32_to_cell_sw((it->variant_idx % 2) == 0 ? 1.15f : 0.90f);
                    pf.args[6] = 0; pf.args[7] = 0; pf.args[8] = 0; pf.args[9] = 0; pf.args[10] = 0;
                    if (invoke_native_checked(vise_natives_1021::GRAPHICS_START_PTFX_LOOPED_COORD, pf) && pf.return_count >= 1) {
                        const int32_t h = static_cast<int32_t>(pf.returns[0] & 0xFFFFFFFFULL);
                        if (h > 0) fx_h = h;
                    }
                }

                owned_wrecks_.push_back({ent, {vx, vy, vz}, false, false, is_emerg, fx_h});
                write_adapter_log("Day1 Wreck spawned & damaged OK (total=" + std::to_string(owned_wrecks_.size()) +
                                  ", emerg=" + (is_emerg ? "1" : "0") + ", ptfx=" + std::to_string(fx_h) + ")");
            } else {
                // Configure 3D Safehouse Barricade (RE #I [PROVEN])
                vise_native_ctx_v1 rot{};
                rot.arg_count = 6;
                rot.args[0] = ent.lo; rot.args[1] = ent.hi;
                rot.args[2] = pack_xy_sw(0.0f, 0.0f);
                rot.args[3] = f32_to_cell_sw(it->heading_rad);
                rot.args[4] = 2;
                rot.args[5] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_ROTATION, rot);

                vise_native_ctx_v1 pg{};
                pg.arg_count = 4;
                pg.args[0] = ent.lo; pg.args[1] = ent.hi;
                pg.args[2] = 0; pg.args[3] = 0;
                invoke_native_checked(vise_natives_1021::OBJ_PLACE_ON_GROUND, pg);

                vise_native_ctx_v1 dyn{};
                dyn.arg_count = 3;
                dyn.args[0] = ent.lo; dyn.args[1] = ent.hi;
                dyn.args[2] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_DYNAMIC, dyn);

                vise_native_ctx_v1 col{};
                col.arg_count = 5;
                col.args[0] = ent.lo; col.args[1] = ent.hi;
                col.args[2] = 1; col.args[3] = 1; col.args[4] = 1;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_COLLISION, col);

                vise_native_ctx_v1 frz{};
                frz.arg_count = 3;
                frz.args[0] = ent.lo; frz.args[1] = ent.hi;
                frz.args[2] = 1;
                invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);

                vise_native_ctx_v1 dmg{};
                dmg.arg_count = 3;
                dmg.args[0] = ent.lo; dmg.args[1] = ent.hi;
                dmg.args[2] = 1;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_CAN_BE_DAMAGED, dmg);

                vise_native_ctx_v1 inv{};
                inv.arg_count = 3;
                inv.args[0] = ent.lo; inv.args[1] = ent.hi;
                inv.args[2] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_INVINCIBLE, inv);

                // RE Report #T [PROVEN]: Register real Navmesh Blocking Object (7 cells) so zombies navigate around barricades!
                uint32_t nav_h = 0xFFFFFFFFu;
                float bx = it->target_pos.x, by = it->target_pos.y, bz = it->target_pos.z;
                native_get_entity_coords(ent, bx, by, bz);
                {
                    vise_native_ctx_v1 nb{};
                    nb.arg_count = 7;
                    nb.args[0] = pack_xy_sw(bx, by);
                    nb.args[1] = f32_to_cell_sw(bz);
                    nb.args[2] = pack_xy_sw(2.2f, 0.9f);
                    nb.args[3] = f32_to_cell_sw(1.6f);
                    nb.args[4] = f32_to_cell_sw(it->heading_rad);
                    nb.args[5] = 0; // padding cell (RE #T §3.2)
                    nb.args[6] = 7; // flags: block peds/wander/flee
                    if (invoke_native_checked(vise_natives_1021::PATH_ADD_NAVMESH_BLOCKING_OBJECT, nb) && nb.return_count >= 1) {
                        const int32_t h = static_cast<int32_t>(nb.returns[0] & 0xFFFFFFFFULL);
                        if (h >= 0) nav_h = static_cast<uint32_t>(h);
                    }
                }

                const int r_idx = (it->variant_idx >= 100 && it->variant_idx < 100 + static_cast<int>(kBuildRecipes.size()))
                                      ? (it->variant_idx - 100)
                                      : -1;
                const bool emits_fire = (r_idx >= 0) ? kBuildRecipes[static_cast<size_t>(r_idx)].emits_fire : false;
                const bool emits_light = (r_idx >= 0) ? kBuildRecipes[static_cast<size_t>(r_idx)].emits_light : false;
                int32_t b_ptfx = 0;
                if (emits_fire) {
                    vise_native_ctx_v1 hlp{};
                    hlp.arg_count = 1;
                    hlp.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
                    if (invoke_native_checked(vise_natives_1021::STREAMING_HAS_PTFX_ASSET_LOADED, hlp) &&
                        hlp.return_count >= 1 && (hlp.returns[0] & 0xFFULL) != 0) {
                        vise_native_ctx_v1 up{};
                        up.arg_count = 1;
                        up.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
                        invoke_native_checked(vise_natives_1021::GRAPHICS_USE_PTFX_ASSET, up);

                        vise_native_ctx_v1 pf{};
                        pf.arg_count = 11;
                        pf.args[0] = vise_natives_1021::PTFX_FX_FIRE_BONFIRE;
                        pf.args[1] = pack_xy_sw(bx, by);
                        pf.args[2] = f32_to_cell_sw(bz + 0.65f);
                        pf.args[3] = pack_xy_sw(0.0f, 0.0f);
                        pf.args[4] = f32_to_cell_sw(0.0f);
                        pf.args[5] = f32_to_cell_sw(0.95f);
                        pf.args[6] = 0; pf.args[7] = 0; pf.args[8] = 0; pf.args[9] = 0; pf.args[10] = 0;
                        if (invoke_native_checked(vise_natives_1021::GRAPHICS_START_PTFX_LOOPED_COORD, pf) && pf.return_count >= 1) {
                            const int32_t h = static_cast<int32_t>(pf.returns[0] & 0xFFFFFFFFULL);
                            if (h > 0) b_ptfx = h;
                        }
                    }
                }

                owned_barricades_.push_back({ent, {bx, by, bz}, nav_h, emits_fire, emits_light, b_ptfx});
                const char* bname = (r_idx >= 0) ? kBuildRecipes[static_cast<size_t>(r_idx)].title_ru : "Баррикада";
                show_zombie_subtitle(std::string("Построено: ") + bname + " (" + std::to_string(owned_barricades_.size()) + "/10)", 2400);
                write_adapter_log(std::string("3D Structure placed OK: ") + bname + " (total=" + std::to_string(owned_barricades_.size()) +
                                  ", navmesh_h=" + std::to_string(static_cast<int32_t>(nav_h)) + ")");
            }
            it = pending_day1_spawns_.erase(it);
        } else if (state == 3 || it->elapsed_sec >= 8.0) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = it->req_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            it = pending_day1_spawns_.erase(it);
        } else {
            ++it;
        }
    }

    // 3. Dual Hero Companion Sync (every 2.0s: spawn/bind Lucia or Jason + Buddy AI + auto-enter car!)
    partner_sync_accum_sec_ += dt_seconds;
    if (partner_sync_accum_sec_ >= 2.0 && in_world_elapsed_sec_ >= 2.5) {
        partner_sync_accum_sec_ = 0.0;
        const HeroId partner_hero = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
        const uint32_t partner_hash = (partner_hero == HeroId::Lucia)
                                          ? vise_natives_1021::PERSCHAR_PLAYER_LUCIA
                                          : vise_natives_1021::PERSCHAR_PLAYER_JASON;
        const char* partner_name = (partner_hero == HeroId::Lucia) ? "Люсия" : "Джейсон";

        EntityGuid partner_ped = native_partner_ped();
        if (!native_does_entity_exist(partner_ped) || partner_ped == player_ped) {
            partner_ped = resolve_or_spawn_protagonist_ped(partner_hero, true);
        }

        if (native_does_entity_exist(partner_ped) && !native_is_entity_dead(partner_ped) && partner_ped != player_ped) {
            if (!(partner_ped == last_bound_partner_)) {
                last_bound_partner_ = partner_ped;
                // Apply default outfit collection cleanly if needed (RE #H [PROVEN], non-null &ctx!)
                uint32_t out_ctx = 0xE4DF46D5u;
                vise_native_ctx_v1 gdo{};
                gdo.arg_count = 3;
                gdo.args[0] = partner_hash;
                gdo.args[1] = 0;
                gdo.args[2] = reinterpret_cast<uint64_t>(&out_ctx);
                if (invoke_native_checked(vise_natives_1021::MISC_GET_DEFAULT_OUTFIT_PERS, gdo) && gdo.return_count >= 1) {
                    const uint32_t coll = static_cast<uint32_t>(gdo.returns[0] & 0xFFFFFFFFULL);
                    if (coll != 0u && (coll & 0xFFFFu) != 0xFFFFu) {
                        vise_native_ctx_v1 fao{};
                        fao.arg_count = 5;
                        fao.args[0] = coll;
                        fao.args[1] = 0;
                        fao.args[2] = partner_ped.lo;
                        fao.args[3] = partner_ped.hi;
                        fao.args[4] = 0;
                        invoke_native_checked(vise_natives_1021::MISC_FORCE_APPLY_OUTFIT_COLL, fao);
                    }
                }

                // Place partner near player if they spawned far away (> 90m) and not guarding
                float px = 0.0f, py = 0.0f, pz = 0.0f, bx = 0.0f, by = 0.0f, bz = 0.0f;
                if (!partner_guard_mode_ &&
                    native_get_entity_coords(player_ped, px, py, pz) &&
                    native_get_entity_coords(partner_ped, bx, by, bz)) {
                    if (ZombieOutbreakEngine::distance_3d({px, py, pz}, {bx, by, bz}) > 90.0f) {
                        vise_native_ctx_v1 sc{};
                        sc.arg_count = 8;
                        sc.args[0] = partner_ped.lo;
                        sc.args[1] = partner_ped.hi;
                        sc.args[2] = pack_xy_sw(px + 2.2f, py + 1.5f);
                        sc.args[3] = f32_to_cell_sw(pz);
                        sc.args[4] = 0; sc.args[5] = 0; sc.args[6] = 0; sc.args[7] = 0;
                        invoke_native_checked(vise_natives_1021::SET_ENTITY_COORDS_NO_OFF, sc);
                    }
                }

                // Bind PedGroup + GTA VI Buddy AI (RE #H [PROVEN])
                if (!partner_guard_mode_) {
                    bool grp_ok = false;
                    if (companion_group_.valid()) {
                        vise_native_ctx_v1 dg{};
                        dg.arg_count = 2;
                        dg.args[0] = companion_group_.lo;
                        dg.args[1] = companion_group_.hi;
                        grp_ok = invoke_native_checked(vise_natives_1021::PED_DOES_GROUP_EXIST, dg) &&
                                 dg.return_count >= 1 && (dg.returns[0] & 0xFFULL) != 0;
                    }
                    if (!grp_ok) {
                        vise_native_ctx_v1 cg{};
                        if (invoke_native_checked(vise_natives_1021::PED_CREATE_GROUP, cg) && cg.return_count >= 2) {
                            companion_group_ = {cg.returns[0], cg.returns[1]};
                            grp_ok = companion_group_.valid();
                        }
                    }
                    if (grp_ok) {
                        vise_native_ctx_v1 sl{};
                        sl.arg_count = 5;
                        sl.args[0] = player_ped.lo; sl.args[1] = player_ped.hi;
                        sl.args[2] = companion_group_.lo; sl.args[3] = companion_group_.hi;
                        sl.args[4] = 1;
                        invoke_native_checked(vise_natives_1021::PED_SET_AS_GROUP_LEADER, sl);

                        vise_native_ctx_v1 sm{};
                        sm.arg_count = 4;
                        sm.args[0] = partner_ped.lo; sm.args[1] = partner_ped.hi;
                        sm.args[2] = companion_group_.lo; sm.args[3] = companion_group_.hi;
                        invoke_native_checked(vise_natives_1021::PED_SET_AS_GROUP_MEMBER, sm);

                        vise_native_ctx_v1 sf{};
                        sf.arg_count = 3;
                        sf.args[0] = companion_group_.lo; sf.args[1] = companion_group_.hi;
                        sf.args[2] = 0;
                        invoke_native_checked(vise_natives_1021::PED_SET_GROUP_FORMATION, sf);

                        vise_native_ctx_v1 sr{};
                        sr.arg_count = 3;
                        sr.args[0] = companion_group_.lo; sr.args[1] = companion_group_.hi;
                        sr.args[2] = f32_to_cell_sw(45.0f);
                        invoke_native_checked(vise_natives_1021::PED_SET_GROUP_SEPARATION, sr);

                        vise_native_ctx_v1 tp{};
                        tp.arg_count = 5;
                        tp.args[0] = partner_ped.lo; tp.args[1] = partner_ped.hi;
                        tp.args[2] = companion_group_.lo; tp.args[3] = companion_group_.hi;
                        tp.args[4] = 1;
                        invoke_native_checked(vise_natives_1021::PED_SET_CAN_TP_TO_LEADER, tp);

                        vise_native_ctx_v1 fl{};
                        fl.arg_count = 3;
                        fl.args[0] = companion_group_.lo; fl.args[1] = companion_group_.hi;
                        fl.args[2] = 1;
                        invoke_native_checked(vise_natives_1021::PED_SET_ENABLE_GROUP_FOLLOW, fl);
                    }

                    vise_native_ctx_v1 ba{};
                    ba.arg_count = 4;
                    ba.args[0] = player_ped.lo; ba.args[1] = player_ped.hi;
                    ba.args[2] = partner_ped.lo; ba.args[3] = partner_ped.hi;
                    invoke_native_checked(vise_natives_1021::PED_BUDDY_ADD_PED, ba);

                    vise_native_ctx_v1 bm{};
                    bm.arg_count = 3;
                    bm.args[0] = partner_ped.lo; bm.args[1] = partner_ped.hi;
                    bm.args[2] = 1;
                    invoke_native_checked(vise_natives_1021::PED_SET_ENABLE_BUDDY_MODE, bm);
                }

                // Combat profile vs zombies (RE #H [PROVEN])
                auto set_ca = [&](int32_t attr, bool val) {
                    vise_native_ctx_v1 c{};
                    c.arg_count = 4;
                    c.args[0] = partner_ped.lo; c.args[1] = partner_ped.hi;
                    c.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(attr));
                    c.args[3] = val ? 1 : 0;
                    invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ATTRIBUTES, c);
                };
                set_ca(7, true);   // AlwaysFight
                set_ca(6, true);   // AlwaysEquipBestWeapon
                set_ca(107, true); // UseInfiniteClips

                vise_native_ctx_v1 ab{};
                ab.arg_count = 3;
                ab.args[0] = partner_ped.lo; ab.args[1] = partner_ped.hi; ab.args[2] = 2;
                invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ABILITY, ab);

                vise_native_ctx_v1 ac{};
                ac.arg_count = 3;
                ac.args[0] = partner_ped.lo; ac.args[1] = partner_ped.hi; ac.args[2] = 88;
                invoke_native_checked(vise_natives_1021::PED_SET_ACCURACY, ac);

                // Ensure partner's relationship group hates zombies too!
                vise_native_ctx_v1 prg{};
                prg.arg_count = 2;
                prg.args[0] = partner_ped.lo; prg.args[1] = partner_ped.hi;
                if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
                    ensure_zombie_relationship_group(static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL));
                }

                write_adapter_log(std::string("DualHero Companion bound: ") + partner_name + " (PedGroup + BuddyAI + Combat)");
            }

            // If player is inside a car and partner is on foot nearby (and not guarding), board passenger seat!
            // RE Report #J [PROVEN]: Use direct NULL-safe PED::GET_VEHICLE_PED_IS_USING instead of array scan!
            if (!partner_guard_mode_ && native_is_ped_in_any_vehicle(player_ped) && !native_is_ped_in_any_vehicle(partner_ped)) {
                const uint64_t now_ms = GetTickCount64();
                if (now_ms - last_partner_veh_order_ms_ >= 4500u) {
                    const EntityGuid found_veh = native_vehicle_ped_is_using(player_ped);
                    if (found_veh.valid()) {
                        last_partner_veh_order_ms_ = now_ms;
                        vise_native_ctx_v1 ev{};
                        ev.arg_count = 8;
                        ev.args[0] = partner_ped.lo; ev.args[1] = partner_ped.hi;
                        ev.args[2] = found_veh.lo; ev.args[3] = found_veh.hi;
                        ev.args[4] = static_cast<uint64_t>(static_cast<uint32_t>(-1)); // timeoutMs = -1!
                        ev.args[5] = static_cast<uint64_t>(static_cast<uint32_t>(-2)); // any passenger seat!
                        ev.args[6] = f32_to_cell_sw(2.0f);
                        ev.args[7] = 0;
                        invoke_native_checked(vise_natives_1021::TASK_ENTER_VEHICLE, ev);
                    }
                }
            }

            partner_status_text_ = std::string(partner_name) + (partner_guard_mode_ ? ": Охрана [B]" : ": Рядом [B]");
        } else {
            partner_status_text_.clear();
        }
    }

    // 4. Day-1 Wrecks, PTFX preload, Vehicle Fuel & Engine HUD, Armour, Day/Night & Safehouse Sleep (0.40s tick)
    if (!ptfx_core_requested_) {
        ptfx_core_requested_ = true;
        vise_native_ctx_v1 rq{};
        rq.arg_count = 1;
        rq.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
        invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_PTFX_ASSET, rq);
    }

    day1_tick_accum_sec_ += dt_seconds;
    if (day1_tick_accum_sec_ >= 0.40) {
        const double step_s = day1_tick_accum_sec_;
        day1_tick_accum_sec_ = 0.0;
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (!native_get_entity_coords(player_ped, px, py, pz)) return;
        const Vec3f ppos{px, py, pz};

        // 4A. Clock & Night Horde check (RE #L [PROVEN])
        {
            vise_native_ctx_v1 hr{}, mn{}, nt{};
            if (invoke_native_checked(vise_natives_1021::GET_CLOCK_HOURS, hr) && hr.return_count >= 1) {
                const int h = static_cast<int>(hr.returns[0] & 0xFFULL);
                if (prev_clock_hour_ >= 20 && h < 6) {
                    ++survival_day_; // midnight rollover
                }
                prev_clock_hour_ = h;
                clock_hour_ = h;
            }
            if (invoke_native_checked(vise_natives_1021::GET_CLOCK_MINUTES, mn) && mn.return_count >= 1) {
                clock_min_ = static_cast<int>(mn.returns[0] & 0xFFULL);
            }
            is_night_time_ = invoke_native_checked(vise_natives_1021::CLOCK_IS_NIGHT_TIME, nt) &&
                             nt.return_count >= 1 && (nt.returns[0] & 0xFFULL) != 0;
        }

        // 4B. Total 6-zone Armour readout (RE #J [PROVEN])
        {
            vise_native_ctx_v1 ta{};
            ta.arg_count = 2;
            ta.args[0] = player_ped.lo; ta.args[1] = player_ped.hi;
            if (invoke_native_checked(vise_natives_1021::PED_GET_TOTAL_ARMOUR, ta) && ta.return_count >= 1) {
                uint32_t bits = static_cast<uint32_t>(ta.returns[0] & 0xFFFFFFFFULL);
                float a = 0.0f;
                std::memcpy(&a, &bits, sizeof(a));
                player_armour_total_ = (std::isfinite(a) && a >= 0.0f) ? a : 0.0f;
            }
        }

        // 4C. Live Vehicle Fuel Gauge & Apocalypse Fuel Drain (RE #J [PROVEN])
        {
            const EntityGuid veh = native_vehicle_ped_is_using(player_ped);
            if (veh.valid()) {
                player_in_vehicle_hud_ = true;
                // RE Report #S [PROVEN]: Check C12 component lock-free before reading petrol tank (bikes/boats have no C12!)
                if (is_veh_c12_ready_safe(veh)) {
                    float cap = 0.0f, lvl = 0.0f;
                    vise_native_ctx_v1 gp{};
                    gp.arg_count = 4;
                    gp.args[0] = veh.lo; gp.args[1] = veh.hi;
                    gp.args[2] = reinterpret_cast<uint64_t>(&cap);
                    gp.args[3] = reinterpret_cast<uint64_t>(&lvl);
                    if (invoke_native_checked(vise_natives_1021::VEH_GET_PETROL_CAP_AND_LEVEL, gp) && cap > 0.01f) {
                        float frac = std::clamp(lvl / cap, 0.0f, 1.0f);
                        vise_native_ctx_v1 er{};
                        er.arg_count = 2;
                        er.args[0] = veh.lo; er.args[1] = veh.hi;
                        const bool running = invoke_native_checked(vise_natives_1021::VEH_GET_IS_ENGINE_RUNNING, er) &&
                                             er.return_count >= 1 && (er.returns[0] & 0xFFULL) != 0;
                        if (running && frac > 0.0f) {
                            fuel_drain_accum_sec_ += step_s;
                            if (fuel_drain_accum_sec_ >= 2.0) {
                                frac = std::max(0.0f, frac - static_cast<float>(fuel_drain_accum_sec_) * 0.00055f);
                                fuel_drain_accum_sec_ = 0.0;
                                vise_native_ctx_v1 sp{};
                                sp.arg_count = 3;
                                sp.args[0] = veh.lo; sp.args[1] = veh.hi;
                                sp.args[2] = f32_to_cell_sw(frac);
                                invoke_native_checked(vise_natives_1021::VEH_SET_PETROL_LEVEL_FRACTION, sp);
                            }
                        }
                        player_veh_fuel_pct_ = frac * 100.0f;
                    } else {
                        player_veh_fuel_pct_ = -1.0f;
                    }
                } else {
                    player_veh_fuel_pct_ = -1.0f;
                }

                vise_native_ctx_v1 geh{};
                geh.arg_count = 2;
                geh.args[0] = veh.lo; geh.args[1] = veh.hi;
                if (invoke_native_checked(vise_natives_1021::VEH_GET_ENGINE_HEALTH, geh) && geh.return_count >= 1) {
                    uint32_t bits = static_cast<uint32_t>(geh.returns[0] & 0xFFFFFFFFULL);
                    float eh = 1.0f;
                    std::memcpy(&eh, &bits, sizeof(eh));
                    player_veh_engine_pct_ = std::isfinite(eh) ? std::clamp(eh * 100.0f, 0.0f, 100.0f) : 100.0f;
                }
            } else {
                player_in_vehicle_hud_ = false;
                player_veh_fuel_pct_ = -1.0f;
                fuel_drain_accum_sec_ = 0.0;
            }
        }

        // Cull far owned wrecks (> 260m) safely using 1-cell aligned pointer delete + 1-cell PTFX stop!
        for (auto it = owned_wrecks_.begin(); it != owned_wrecks_.end();) {
            if (!native_does_entity_exist(it->veh)) {
                stop_ptfx_safe(it->ptfx_handle);
                it = owned_wrecks_.erase(it);
                continue;
            }
            if (ZombieOutbreakEngine::distance_3d(ppos, it->pos) > 260.0f) {
                stop_ptfx_safe(it->ptfx_handle);
                delete_owned_vehicle_safe(it->veh);
                it = owned_wrecks_.erase(it);
            } else {
                ++it;
            }
        }

        // Seed 4 abandoned Day-1 wrecks along real nearby road nodes once outdoors (after 4s settle)
        if (!day1_wrecks_seeded_ && in_world_elapsed_sec_ >= 4.0 &&
            !native_is_valid_interior(native_get_interior_from_entity(player_ped)) &&
            pending_day1_spawns_.empty()) {
            day1_wrecks_seeded_ = true;
            static constexpr float kOffsets[4][2] = {
                { 34.0f,  18.0f},
                {-42.0f,  26.0f},
                { 58.0f, -32.0f},
                {-64.0f, -24.0f},
            };
            for (int i = 0; i < 4; ++i) {
                alignas(16) float out_pos[4]{};
                float out_hdg = 0.0f;
                vise_native_ctx_v1 gn{};
                gn.arg_count = 5;
                gn.args[0] = pack_xy_sw(px + kOffsets[i][0], py + kOffsets[i][1]);
                gn.args[1] = f32_to_cell_sw(pz);
                gn.args[2] = reinterpret_cast<uint64_t>(out_pos);
                gn.args[3] = reinterpret_cast<uint64_t>(&out_hdg);
                gn.args[4] = 1; // road node flags
                if (invoke_native_checked(vise_natives_1021::PATH_GET_CLOSEST_VEH_NODE_HDG, gn) &&
                    gn.return_count >= 1 && (gn.returns[0] & 0xFFULL) != 0) {
                    const Vec3f node_pos{out_pos[0], out_pos[1], out_pos[2]};
                    if (ZombieOutbreakEngine::distance_3d(ppos, node_pos) < 18.0f) continue;

                    const uint64_t model64 = kDay1WreckVehicles[static_cast<size_t>(i % static_cast<int>(kDay1WreckVehicles.size()))];
                    vise_native_ctx_v1 rm{};
                    rm.arg_count = 2;
                    rm.args[0] = model64;
                    rm.args[1] = 0; // RE audit fix: STREAMING::REQUEST_MODEL takes 2 cells (u64, b p1=false)!
                    invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

                    // Offset yaw slightly (+/- 0.35 rad) so cars look crashed/abandoned in a Day-1 jam!
                    const float crash_hdg = out_hdg + ((i & 1) ? 0.38f : -0.32f);
                    vise_native_ctx_v1 cv{};
                    cv.arg_count = 4;
                    cv.args[0] = model64;
                    cv.args[1] = pack_xy_sw(node_pos.x, node_pos.y);
                    cv.args[2] = f32_to_cell_sw(node_pos.z + 0.25f);
                    cv.args[3] = f32_to_cell_sw(crash_hdg);
                    if (invoke_native_checked(vise_natives_1021::VISE_CREATE_VEHICLE_TRACKED, cv) && cv.return_count >= 1) {
                        const uint32_t req_id = static_cast<uint32_t>(cv.returns[0] & 0xFFFFFFFFULL);
                        if (req_id != 0u) {
                            PendingTrackedSpawn ps{};
                            ps.req_id = req_id;
                            ps.is_vehicle = true;
                            ps.target_pos = node_pos;
                            ps.heading_rad = crash_hdg;
                            ps.variant_idx = i;
                            pending_day1_spawns_.push_back(ps);
                        }
                    }
                }
            }
        }

        // 4D. Update contextual prompt ([E] Pickup 3D Bag / Loot wreck, [R] Refuel/Repair low car, [N] Sleep inside Safehouse!)
        interact_prompt_text_.clear();
        const bool in_int = native_is_valid_interior(native_get_interior_from_entity(player_ped));
        can_sleep_now_ = false;
        inv_near_safehouse_ = false;
        for (const auto& poi : kLeonidaPois) {
            if (poi.cat != PoiCategory::Safehouse) continue;
            if (ZombieOutbreakEngine::distance_2d(ppos, {poi.x, poi.y, poi.z}) <= 42.0f) {
                inv_near_safehouse_ = true;
                if (in_int && !player_in_vehicle_hud_) {
                    can_sleep_now_ = true;
                    interact_prompt_text_ = "[N] Поспать 8 часов в убежище (восстановить силы и сохранить мир)";
                }
                break;
            }
        }
        // Check nearby dropped 3D bag first
        if (!player_in_vehicle_hud_) {
            double bag_d = 0.0;
            const uint32_t near_bag = inventory_engine_.find_nearest_dropped_bag(px, py, pz, 2.8, &bag_d);
            if (near_bag != 0) {
                if (const auto* bc = inventory_engine_.find_container(near_bag)) {
                    interact_prompt_text_ = "[E] Подобрать сумку «" + bc->name_ru + "» (" +
                                            std::to_string(bc->used_slots()) + "/" + std::to_string(bc->capacity_slots) + ")";
                }
            }
        }
        if (interact_prompt_text_.empty() && player_in_vehicle_hud_ && fuel_cans_ > 0 &&
            ((player_veh_fuel_pct_ >= 0.0f && player_veh_fuel_pct_ <= 25.0f) || player_veh_engine_pct_ <= 45.0f)) {
            interact_prompt_text_ = "[R] Заправить бак и починить двигатель (канистр: " + std::to_string(fuel_cans_) + ")";
        }
        if (interact_prompt_text_.empty() && !player_in_vehicle_hud_) {
            for (auto& w : owned_wrecks_) {
                if (w.looted || !native_does_entity_exist(w.veh)) continue;
                if (ZombieOutbreakEngine::distance_3d(ppos, w.pos) <= 4.0f) {
                    interact_prompt_text_ = w.is_emergency
                                                ? "[E] Обыскать спецтранспорт (еда / аптечка / броня / сумка)"
                                                : "[E] Обыскать брошенную машину (еда / канистра / патроны)";
                    break;
                }
            }
        }
    }

    // 5. v0.3.0 Radial Wheel, Calibrated 3D Bags, Dynamic Trunks & Interruptible Food tick
    tick_inventory_and_bags(player_ped, active_hero, dt_seconds);

    // 5b. Night dynamic lighting on player-built fire barrels & worklights (RE #P [PROVEN])
    if (is_night_time_) {
        for (const auto& b : owned_barricades_) {
            if (!native_does_entity_exist(b.obj)) continue;
            if (b.emits_fire) {
                vise_native_ctx_v1 dl{};
                dl.arg_count = 7;
                dl.args[0] = pack_xy_sw(b.pos.x, b.pos.y);
                dl.args[1] = f32_to_cell_sw(b.pos.z + 1.15f);
                dl.args[2] = 255; dl.args[3] = 148; dl.args[4] = 54;
                dl.args[5] = f32_to_cell_sw(11.5f);
                dl.args[6] = f32_to_cell_sw(4.2f);
                invoke_native_checked(vise_natives_1021::GRAPHICS_DRAW_LIGHT_WITH_RANGE, dl);
            } else if (b.emits_light) {
                vise_native_ctx_v1 dl{};
                dl.arg_count = 7;
                dl.args[0] = pack_xy_sw(b.pos.x, b.pos.y);
                dl.args[1] = f32_to_cell_sw(b.pos.z + 1.55f);
                dl.args[2] = 235; dl.args[3] = 244; dl.args[4] = 255;
                dl.args[5] = f32_to_cell_sw(14.0f);
                dl.args[6] = f32_to_cell_sw(4.0f);
                invoke_native_checked(vise_natives_1021::GRAPHICS_DRAW_LIGHT_WITH_RANGE, dl);
            }
        }
    }

    // 6. TASK-01 Jason's House 3-Tier Fortification tick (30 props, generator, night dynamic lights!)
    tick_safehouse_systems(player_ped, dt_seconds);

    // 6b. Live 3D Build Ghost Preview tick (moves semi-transparent prop in front of player until confirmed/cancelled!)
    tick_build_ghost_preview(player_ped, active_hero, dt_seconds);

    // 7. ADR-002 Native GTA VI World Prompts (10 Hz entity scan + per-frame completion poll — ZERO perf hitch, ZERO custom HUD!)
    prompts_refresh_accum_sec_ += dt_seconds;
    collect_world_key_prompts(player_ped, active_hero);
    poll_native_menu_group(player_ped, active_hero);
    inventory_open_ = false; // ADR-002: ZERO homemade radial wheel! Native GTA VI GameUI groups handle [I]/[U]/Trunk!
    world_prompts_.clear();
    interact_prompt_text_.clear();
}

namespace {

uint64_t bag_tier_to_model64(BagTier tier) {
    switch (tier) {
        case BagTier::ClutchBag:   return vise_natives_1021::PROP_MODEL_CLUTCH_BAG_01A;
        case BagTier::FirstAidBag: return vise_natives_1021::PROP_MODEL_FIRSTAID_BAG_01A;
        case BagTier::DuffleBag:   return vise_natives_1021::PROP_MODEL_DUFFLE_BAG_01A;
        case BagTier::Backpack:
        default:                   return vise_natives_1021::PROP_MODEL_BACKPACK_01A;
    }
}

} // namespace

void ViseGameAdapter::cleanup_bag_props() {
    if (natives_capable_) {
        for (auto& bp : bag_props_) {
            if (bp.spawn_req_id != 0) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = bp.spawn_req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                bp.spawn_req_id = 0;
            }
            if (bp.obj.valid() && native_does_entity_exist(bp.obj)) {
                if (bp.attached_to_hero) {
                    // RE Report #N [PROVEN]: ENTITY::DETACH_ENTITY (4 cells)
                    vise_native_ctx_v1 det{};
                    det.arg_count = 4;
                    det.args[0] = bp.obj.lo; det.args[1] = bp.obj.hi;
                    det.args[2] = 1; det.args[3] = 0;
                    invoke_native_checked(vise_natives_1021::ENTITY_DETACH_ENTITY, det);
                }
                delete_owned_object_safe(bp.obj);
            }
        }
    }
    bag_props_.clear();
}

bool ViseGameAdapter::try_pickup_nearest_bag(const EntityGuid& player_ped, HeroId active_hero) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped) || native_is_ped_in_any_vehicle(player_ped)) {
        return false;
    }
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;

    double dist = 0.0;
    const uint32_t near_id = inventory_engine_.find_nearest_dropped_bag(px, py, pz, 2.8, &dist);
    if (near_id == 0) return false;

    std::string msg;
    if (inventory_engine_.pickup_world_bag(active_hero, near_id, px, py, pz, &msg)) {
        inv_bag_sync_accum_sec_ = 2.0; // immediately resync 3D bag props
        show_zombie_subtitle(msg, 3400);
        write_adapter_log("3D Bag picked up: " + msg);
        return true;
    }
    return false;
}

void ViseGameAdapter::close_active_vehicle_trunk() {
    if (natives_capable_ && opened_trunk_veh_.valid() && native_does_entity_exist(opened_trunk_veh_)) {
        // RE Report #Q [PROVEN]: VEHICLE::SET_VEHICLE_DOOR_SHUT(veh, 5=Boot, instant=false) (4 cells)
        vise_native_ctx_v1 sh{};
        sh.arg_count = 4;
        sh.args[0] = opened_trunk_veh_.lo;
        sh.args[1] = opened_trunk_veh_.hi;
        sh.args[2] = 5; // Boot/Cargo door index 5 [PROVEN]
        sh.args[3] = 0; // smooth close
        invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_SHUT, sh);
    }
    opened_trunk_veh_ = {};
    opened_trunk_container_id_ = 0;
}

bool ViseGameAdapter::try_toggle_nearby_vehicle_trunk(const EntityGuid& player_ped) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped) || native_is_ped_in_any_vehicle(player_ped)) {
        return false;
    }
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;
    const Vec3f ppos{px, py, pz};

    // If an opened trunk is right next to us (<= 5.0m), pressing [E] closes it cleanly!
    if (opened_trunk_veh_.valid() && native_does_entity_exist(opened_trunk_veh_)) {
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (native_get_entity_coords(opened_trunk_veh_, vx, vy, vz) &&
            ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz}) <= 5.0f) {
            close_active_vehicle_trunk();
            if (inventory_open_ && wheel_mode_ == HudRenderSnapshot::WheelMode::VehicleTrunk) {
                inventory_open_ = false;
            }
            return true;
        }
    }

    uint64_t out_ptr = 0;
    vise_native_ctx_v1 gnv{};
    gnv.arg_count = 3;
    gnv.args[0] = player_ped.lo; gnv.args[1] = player_ped.hi;
    gnv.args[2] = reinterpret_cast<uint64_t>(&out_ptr);
    if (!invoke_native_checked(vise_natives_1021::PED_GET_PED_NEARBY_VEHICLES, gnv) || out_ptr < 0x10000ULL) {
        return false;
    }

    uint64_t pairs[32]{};
    const int cnt = seh_copy_nearby_vehicles_sw(out_ptr, pairs, 16);
    EntityGuid best_veh{};
    float best_d = 4.6f;
    for (int i = 0; i < cnt; ++i) {
        const EntityGuid cand{pairs[i * 2 + 0], pairs[i * 2 + 1]};
        if (!cand.valid() || !native_does_entity_exist(cand)) continue;
        vise_native_ctx_v1 hd{};
        hd.arg_count = 3;
        hd.args[0] = cand.lo; hd.args[1] = cand.hi; hd.args[2] = 5;
        if (!invoke_native_checked(vise_natives_1021::VEH_DOES_VEHICLE_HAVE_DOOR, hd) ||
            hd.return_count < 1 || (hd.returns[0] & 0xFFULL) == 0) {
            continue;
        }
        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (!native_get_entity_coords(cand, vx, vy, vz)) continue;
        const float d = ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz});
        if (d < best_d) {
            best_d = d;
            best_veh = cand;
        }
    }
    if (!best_veh.valid()) return false;

    close_active_vehicle_trunk();
    int vclass = 1;
    vise_native_ctx_v1 vc{};
    vc.arg_count = 2;
    vc.args[0] = best_veh.lo; vc.args[1] = best_veh.hi;
    if (invoke_native_checked(vise_natives_1021::VEH_GET_VEHICLE_CLASS, vc) && vc.return_count >= 1) {
        vclass = static_cast<int>(vc.returns[0] & 0xFFULL);
    }
    const int slots = std::max(3, InventoryEngine::trunk_slots_for_vehicle_class(vclass));
    const uint64_t vkey = best_veh.lo ^ (best_veh.hi * 0x9E3779B97F4A7C15ULL);
    opened_trunk_container_id_ = inventory_engine_.get_or_create_vehicle_trunk(vkey, slots, "Багажник авто", true);
    opened_trunk_veh_ = best_veh;

    vise_native_ctx_v1 op{};
    op.arg_count = 5;
    op.args[0] = best_veh.lo; op.args[1] = best_veh.hi;
    op.args[2] = 5; // Boot/Cargo door index 5
    op.args[3] = 0; // loose=false
    op.args[4] = 0; // instant=false
    invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_OPEN, op);
    play_ui_notification_sound();
    return true;
}

void ViseGameAdapter::cleanup_native_interaction_prompts() {
    auto rm = [&](NativePromptSlot& s) {
        if (s.id != 0 && natives_capable_) {
            vise_native_ctx_v1 chk{};
            chk.arg_count = 1;
            chk.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
            if (invoke_native_checked(vise_natives_1021::PLAYER_IS_INTERACTION_VALID, chk) &&
                chk.return_count >= 1 && (chk.returns[0] & 0xFFULL) != 0) {
                vise_native_ctx_v1 un{};
                un.arg_count = 1;
                un.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
                invoke_native_checked(vise_natives_1021::PLAYER_UNREGISTER_STANDALONE_INTERACTION, un);
            }
        }
        s = {};
    };
    rm(native_prompt_bag_);
    rm(native_prompt_wreck_);
    rm(native_prompt_trunk_);
    rm(native_prompt_safehouse_);
    rm(native_prompt_sleep_);
    rm(native_prompt_build_ghost_);
}

bool ViseGameAdapter::hero_has_metaped_bag(EntityGuid ped) const {
    if (!natives_capable_ || !ped.valid() || !native_does_entity_exist(ped)) return false;
    static constexpr std::array<uint32_t, 5> kBagCats = {{
        vise_natives_1021::METAPED_CAT_BACKPACKS,
        vise_natives_1021::METAPED_CAT_DUFFLEBAGS,
        vise_natives_1021::METAPED_CAT_SLINGS,
        vise_natives_1021::METAPED_CAT_HANDBAGS,
        vise_natives_1021::METAPED_CAT_BAGSTRAPS,
    }};
    for (uint32_t cat : kBagCats) {
        vise_native_ctx_v1 c{};
        c.arg_count = 3;
        c.args[0] = ped.lo;
        c.args[1] = ped.hi;
        c.args[2] = cat;
        if (invoke_native_checked(vise_natives_1021::PED_IS_META_PED_USING_COMPONENT, c) &&
            c.return_count >= 1 && (c.returns[0] & 0xFFULL) != 0) {
            return true;
        }
    }
    return false;
}

bool ViseGameAdapter::get_vehicle_trunk_world_pos(EntityGuid veh, Vec3f& out_pos) const {
    if (!natives_capable_ || !veh.valid() || !native_does_entity_exist(veh)) return false;
    auto read_vec3 = [](const vise_native_ctx_v1& c, Vec3f& dst) -> bool {
        if (c.return_count < 2 || (c.returns[0] == 0 && c.returns[1] == 0)) return false;
        uint32_t x0 = static_cast<uint32_t>(c.returns[0] & 0xFFFFFFFFULL);
        uint32_t y0 = static_cast<uint32_t>((c.returns[0] >> 32u) & 0xFFFFFFFFULL);
        uint32_t z0 = static_cast<uint32_t>(c.returns[1] & 0xFFFFFFFFULL);
        std::memcpy(&dst.x, &x0, 4);
        std::memcpy(&dst.y, &y0, 4);
        std::memcpy(&dst.z, &z0, 4);
        return std::isfinite(dst.x) && std::isfinite(dst.y) && std::isfinite(dst.z) &&
               (std::fabs(dst.x) > 0.01f || std::fabs(dst.y) > 0.01f || std::fabs(dst.z) > 0.01f);
    };

    // RE-06 [PROVEN]: Only JOAAT32 "boot" (0xB55E9119) and "bonnet" (0x659DA09B) exist in 1.0.2.1!
    Vec3f cand[2]{};
    bool have[2] = {false, false};
    const uint32_t bones[2] = {vise_natives_1021::BONE_JOAAT_BOOT, vise_natives_1021::BONE_JOAAT_BONNET};
    for (int i = 0; i < 2; ++i) {
        vise_native_ctx_v1 bi{};
        bi.arg_count = 3;
        bi.args[0] = veh.lo; bi.args[1] = veh.hi; bi.args[2] = bones[i];
        if (!invoke_native_checked(vise_natives_1021::ENTITY_GET_BONE_INDEX_BY_NAME, bi) || bi.return_count < 1) continue;
        const int32_t idx = static_cast<int32_t>(bi.returns[0] & 0xFFFFFFFFULL);
        if (idx < 0) continue;
        vise_native_ctx_v1 wp{};
        wp.arg_count = 3;
        wp.args[0] = veh.lo; wp.args[1] = veh.hi;
        wp.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(idx));
        if (invoke_native_checked(vise_natives_1021::ENTITY_GET_WORLD_POS_OF_BONE, wp) && read_vec3(wp, cand[i])) {
            have[i] = true;
        }
    }
    if (have[0] && have[1]) {
        Vec3f ref{};
        bool has_ref = false;
        for (int b = 1; b >= 0 && !has_ref; --b) {
            vise_native_ctx_v1 dw{};
            dw.arg_count = 3;
            dw.args[0] = veh.lo; dw.args[1] = veh.hi; dw.args[2] = static_cast<uint64_t>(b);
            if (invoke_native_checked(vise_natives_1021::VEH_GET_DOORWAY_POSITION, dw) && read_vec3(dw, ref)) {
                has_ref = true;
            }
        }
        if (!has_ref) {
            vise_native_ctx_v1 off{};
            off.arg_count = 4;
            off.args[0] = veh.lo; off.args[1] = veh.hi;
            off.args[2] = pack_xy_sw(0.0f, -2.3f);
            off.args[3] = f32_to_cell_sw(0.75f);
            has_ref = invoke_native_checked(vise_natives_1021::ENTITY_GET_OFFSET_IN_WORLD_COORDS, off) && read_vec3(off, ref);
        }
        if (has_ref) {
            const float d0 = ZombieOutbreakEngine::distance_3d(cand[0], ref);
            const float d1 = ZombieOutbreakEngine::distance_3d(cand[1], ref);
            out_pos = (d0 <= d1) ? cand[0] : cand[1];
            out_pos.z += 0.15f;
            return true;
        }
        out_pos = cand[0];
        out_pos.z += 0.15f;
        return true;
    }
    if (have[0]) { out_pos = cand[0]; out_pos.z += 0.15f; return true; }
    if (have[1]) { out_pos = cand[1]; out_pos.z += 0.15f; return true; }
    return false;
}

void ViseGameAdapter::collect_world_key_prompts(const EntityGuid& player_ped, HeroId active_hero) {
    // ADR-002 Native-Only UI + Perf Fix:
    // Heavy entity/vehicle/bone discovery runs at 10 Hz (0.10s) to eliminate 27-49ms perf hitches,
    // while PLAYER::_GET_HAS_INTERACTION_BEEN_COMPLETED polls cleanly every frame on active native prompts!
    world_prompts_.clear();
    if (!natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_) {
        cleanup_native_interaction_prompts();
        return;
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};
    const bool in_veh = native_is_ped_in_any_vehicle(player_ped);

    // 10 Hz throttled discovery pass (fixes vise.log 27-49ms hitch!)
    if (prompts_refresh_accum_sec_ >= 0.10) {
        prompts_refresh_accum_sec_ = 0.0;

        cached_prompt_bag_ok_ = false;
        cached_prompt_bag_use_ent_ = false;
        cached_prompt_bag_ent_ = {};
        cached_prompt_bag_pos_ = {};
        if (!in_veh) {
            double best_d = 6.5;
            const uint32_t near_bag = inventory_engine_.find_nearest_dropped_bag(px, py, pz, best_d, &best_d);
            if (near_bag != 0) {
                if (const auto* bc = inventory_engine_.find_container(near_bag)) {
                    cached_prompt_bag_ok_ = true;
                    cached_prompt_bag_pos_ = {static_cast<float>(bc->world_x), static_cast<float>(bc->world_y),
                                              static_cast<float>(bc->world_z) + 0.35f};
                    for (const auto& bp : bag_props_) {
                        if (bp.container_id == near_bag && !bp.attached_to_hero && bp.obj.valid() &&
                            native_does_entity_exist(bp.obj)) {
                            cached_prompt_bag_use_ent_ = true;
                            cached_prompt_bag_ent_ = bp.obj;
                            cached_prompt_bag_pos_ = {0.0f, 0.0f, 0.35f};
                            break;
                        }
                    }
                }
            }
        }

        cached_prompt_wreck_veh_ = {};
        cached_prompt_wreck_emergency_ = false;
        cached_prompt_wreck_trunk_open_ = false;
        if (!in_veh) {
            float best_d = 6.5f;
            for (const auto& w : owned_wrecks_) {
                if (w.looted || !native_does_entity_exist(w.veh)) continue;
                const float d = ZombieOutbreakEngine::distance_3d(ppos, w.pos);
                if (d < best_d) {
                    best_d = d;
                    cached_prompt_wreck_veh_ = w.veh;
                    cached_prompt_wreck_emergency_ = w.is_emergency;
                    cached_prompt_wreck_trunk_open_ = w.trunk_opened;
                }
            }
        }

        if (opened_trunk_veh_.valid()) {
            float vx = 0.0f, vy = 0.0f, vz = 0.0f;
            if (!native_does_entity_exist(opened_trunk_veh_) ||
                !native_get_entity_coords(opened_trunk_veh_, vx, vy, vz) ||
                ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz}) > 14.0f) {
                opened_trunk_veh_ = {};
                opened_trunk_container_id_ = 0;
            }
        }

        cached_prompt_trunk_veh_ = {};
        cached_prompt_trunk_has_pos_ = false;
        cached_prompt_trunk_open_ = false;
        if (!in_veh) {
            if (opened_trunk_veh_.valid()) {
                cached_prompt_trunk_veh_ = opened_trunk_veh_;
                cached_prompt_trunk_open_ = true;
                cached_prompt_trunk_has_pos_ = get_vehicle_trunk_world_pos(opened_trunk_veh_, cached_prompt_trunk_pos_);
            } else {
                uint64_t out_ptr = 0;
                vise_native_ctx_v1 gnv{};
                gnv.arg_count = 3;
                gnv.args[0] = player_ped.lo; gnv.args[1] = player_ped.hi;
                gnv.args[2] = reinterpret_cast<uint64_t>(&out_ptr);
                if (invoke_native_checked(vise_natives_1021::PED_GET_PED_NEARBY_VEHICLES, gnv) && out_ptr >= 0x10000ULL) {
                    uint64_t pairs[32]{};
                    const int cnt = seh_copy_nearby_vehicles_sw(out_ptr, pairs, 16);
                    float best_d = 5.5f;
                    for (int i = 0; i < cnt; ++i) {
                        const EntityGuid cand{pairs[i * 2 + 0], pairs[i * 2 + 1]};
                        if (!cand.valid() || !native_does_entity_exist(cand)) continue;
                        bool is_unlooted_wreck = false;
                        for (const auto& w : owned_wrecks_) {
                            if (!w.looted && w.veh == cand) { is_unlooted_wreck = true; break; }
                        }
                        if (is_unlooted_wreck) continue;
                        vise_native_ctx_v1 hd{};
                        hd.arg_count = 3;
                        hd.args[0] = cand.lo; hd.args[1] = cand.hi; hd.args[2] = 5;
                        if (!invoke_native_checked(vise_natives_1021::VEH_DOES_VEHICLE_HAVE_DOOR, hd) ||
                            hd.return_count < 1 || (hd.returns[0] & 0xFFULL) == 0) {
                            continue;
                        }
                        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
                        if (!native_get_entity_coords(cand, vx, vy, vz)) continue;
                        const float d = ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz});
                        if (d < best_d) {
                            best_d = d;
                            cached_prompt_trunk_veh_ = cand;
                        }
                    }
                    if (cached_prompt_trunk_veh_.valid()) {
                        cached_prompt_trunk_has_pos_ = get_vehicle_trunk_world_pos(cached_prompt_trunk_veh_, cached_prompt_trunk_pos_);
                    }
                }
            }
        }
    }

    auto remove_slot = [&](NativePromptSlot& s) {
        if (s.id != 0) {
            vise_native_ctx_v1 chk{};
            chk.arg_count = 1;
            chk.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
            if (invoke_native_checked(vise_natives_1021::PLAYER_IS_INTERACTION_VALID, chk) &&
                chk.return_count >= 1 && (chk.returns[0] & 0xFFULL) != 0) {
                vise_native_ctx_v1 un{};
                un.arg_count = 1;
                un.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
                invoke_native_checked(vise_natives_1021::PLAYER_UNREGISTER_STANDALONE_INTERACTION, un);
            }
        }
        s = {};
    };

    auto sync_slot = [&](NativePromptSlot& s, bool active, bool use_ent, EntityGuid ent,
                         Vec3f pos_or_off, const std::string& label) -> bool {
        if (!active) {
            if (s.id != 0) remove_slot(s);
            return false;
        }
        bool need_recreate = (s.id == 0);
        if (!need_recreate) {
            vise_native_ctx_v1 chk{};
            chk.arg_count = 1;
            chk.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
            const bool alive = invoke_native_checked(vise_natives_1021::PLAYER_IS_INTERACTION_VALID, chk) &&
                               chk.return_count >= 1 && (chk.returns[0] & 0xFFULL) != 0;
            if (!alive || s.use_entity != use_ent ||
                (use_ent && s.attached_ent != ent) ||
                (!use_ent && ZombieOutbreakEngine::distance_3d(s.world_pos, pos_or_off) > 0.75f)) {
                remove_slot(s);
                need_recreate = true;
            }
        }
        if (need_recreate) {
            vise_native_ctx_v1 reg{};
            reg.arg_count = 11;
            reg.args[0] = vise_natives_1021::INTERACTION_DEF_PRESS;
            if (use_ent) {
                const bool has_off = (std::fabs(pos_or_off.x) > 0.01f || std::fabs(pos_or_off.y) > 0.01f || std::fabs(pos_or_off.z) > 0.01f);
                reg.args[1] = pack_xy_sw(0.0f, 0.0f);
                reg.args[2] = f32_to_cell_sw(0.0f);
                reg.args[3] = ent.lo;
                reg.args[4] = ent.hi;
                reg.args[5] = pack_xy_sw(pos_or_off.x, pos_or_off.y);
                reg.args[6] = f32_to_cell_sw(pos_or_off.z);
                reg.args[7] = has_off ? 1 : 0;
            } else {
                reg.args[1] = pack_xy_sw(pos_or_off.x, pos_or_off.y);
                reg.args[2] = f32_to_cell_sw(pos_or_off.z);
                reg.args[3] = 0;
                reg.args[4] = 0;
                reg.args[5] = pack_xy_sw(0.0f, 0.0f);
                reg.args[6] = f32_to_cell_sw(0.0f);
                reg.args[7] = 0;
            }
            reg.args[8] = 0;
            reg.args[9] = 0;
            reg.args[10] = 0;
            if (!invoke_native_checked(vise_natives_1021::PLAYER_REGISTER_STANDALONE_INTERACTION, reg) ||
                reg.return_count < 1) {
                return false;
            }
            const int32_t new_id = static_cast<int32_t>(reg.returns[0] & 0xFFFFFFFFULL);
            if (new_id == 0) return false;

            vise_native_ctx_v1 st{};
            st.arg_count = 2;
            st.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(new_id));
            st.args[1] = reinterpret_cast<uint64_t>(label.c_str());
            invoke_native_checked(vise_natives_1021::VISE_SET_INTERACTION_PROMPT_TEXT, st);

            vise_native_ctx_v1 gr{};
            gr.arg_count = 1;
            gr.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(new_id));
            invoke_native_checked(vise_natives_1021::PLAYER_GRANT_INTERACTION, gr);

            s.id = new_id;
            s.use_entity = use_ent;
            s.attached_ent = ent;
            s.world_pos = pos_or_off;
            s.text = label;
            s.was_pressed = false;
        } else if (s.text != label) {
            vise_native_ctx_v1 st{};
            st.arg_count = 2;
            st.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
            st.args[1] = reinterpret_cast<uint64_t>(label.c_str());
            invoke_native_checked(vise_natives_1021::VISE_SET_INTERACTION_PROMPT_TEXT, st);
            s.text = label;
        }

        vise_native_ctx_v1 cp{};
        cp.arg_count = 1;
        cp.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(s.id));
        const bool now = invoke_native_checked(vise_natives_1021::PLAYER_GET_HAS_INTERACTION_COMPLETED, cp) &&
                         cp.return_count >= 1 && (cp.returns[0] & 0xFFULL) != 0;
        const bool fired = (now && !s.was_pressed);
        s.was_pressed = now;
        return fired;
    };

    // 1. Native GTA VI story-mode prompt on nearest dropped 3D physical bag (icon only, identical to story mode!)
    if (sync_slot(native_prompt_bag_, !in_veh && cached_prompt_bag_ok_, cached_prompt_bag_use_ent_,
                  cached_prompt_bag_ent_, cached_prompt_bag_pos_, "")) {
        remove_slot(native_prompt_bag_);
        (void)try_pickup_nearest_bag(player_ped, active_hero);
    }

    // 2. Native GTA VI prompt on nearest unlooted Day-1 wreck (open trunk FIRST -> THEN "Обыскать"!)
    {
        const std::string w_lbl = !cached_prompt_wreck_trunk_open_
                                      ? "Открыть багажник"
                                      : (cached_prompt_wreck_emergency_ ? "Обыскать спецтранспорт" : "Обыскать");
        if (sync_slot(native_prompt_wreck_, !in_veh && cached_prompt_wreck_veh_.valid(), true,
                      cached_prompt_wreck_veh_, {0.0f, -2.15f, 0.55f}, w_lbl)) {
            remove_slot(native_prompt_wreck_);
            handle_loot_nearby_wreck();
        }
    }

    // 3. RE-06 Native GTA VI prompt anchored directly at exact boot/bonnet trunk lid bone!
    {
        const bool t_ok = (!in_veh && cached_prompt_trunk_veh_.valid());
        const bool use_ent = !cached_prompt_trunk_has_pos_;
        const Vec3f pt = cached_prompt_trunk_has_pos_ ? cached_prompt_trunk_pos_ : Vec3f{0.0f, -2.15f, 0.55f};
        const std::string t_lbl = cached_prompt_trunk_open_ ? "Закрыть багажник ([I] — вещи)" : "Открыть багажник";
        if (sync_slot(native_prompt_trunk_, t_ok, use_ent, cached_prompt_trunk_veh_, pt, t_lbl)) {
            (void)try_toggle_nearby_vehicle_trunk(player_ped);
            prompts_refresh_accum_sec_ = 0.2;
        }
    }

    // 4. Native GTA VI prompt at Jason's House Fortification Yard
    {
        bool sh_ok = false;
        Vec3f sh_pos{};
        std::string sh_lbl;
        if (!in_veh && get_safehouse_prompt_anchor_3d(sh_pos, sh_lbl) &&
            ZombieOutbreakEngine::distance_3d(ppos, sh_pos) <= 12.0f) {
            sh_ok = true;
        }
        if (sync_slot(native_prompt_safehouse_, sh_ok, false, {}, sh_pos, sh_lbl)) {
            handle_safehouse_interact();
            play_ui_notification_sound();
        }
    }

    // 5. Native GTA VI prompt for sleeping inside Safehouse
    {
        const bool sl_ok = (!in_veh && can_sleep_now_);
        if (sync_slot(native_prompt_sleep_, sl_ok, false, {}, {px, py, pz + 0.35f}, "Поспать (8 ч)")) {
            remove_slot(native_prompt_sleep_);
            handle_sleep_in_safehouse();
        }
    }

    // 6. Native GTA VI prompt directly on Live 3D Build Ghost Preview ("Установить" — [Q/E] поворот, [Esc] отмена)
    {
        const bool gh_ok = (build_ghost_.active && build_ghost_.obj.valid() && native_does_entity_exist(build_ghost_.obj));
        if (sync_slot(native_prompt_build_ghost_, gh_ok, true, build_ghost_.obj, {0.0f, 0.0f, 0.75f}, "Установить")) {
            remove_slot(native_prompt_build_ghost_);
            (void)confirm_build_ghost_preview(active_hero);
        }
    }
}

void ViseGameAdapter::close_native_menu_group() {
    if (active_native_group_id_ != 0 && gameui_ready_ && gameui_.group_close && gameui_.ctx) {
        gameui_.group_close(gameui_.ctx, active_native_group_id_);
    }
    active_native_group_id_ = 0;
    active_native_group_page_ = 0;
    native_group_choice_map_.clear();
}

void ViseGameAdapter::open_native_menu_group(HeroId active_hero, int page) {
    ensure_gameui_bridge();
    close_native_menu_group();
    if (!gameui_ready_ || !gameui_.group_show || !gameui_.ctx) {
        show_zombie_subtitle("Нативный UI-мост GTA VI (GameUI) пока не готов", 2600);
        return;
    }

    std::string heading;
    std::vector<std::string> labels;
    native_group_choice_map_.clear();

    const uint32_t pock_id = inventory_engine_.pockets_id(active_hero);
    const uint32_t bag_id = inventory_engine_.equipped_bag_id(active_hero);
    const InventoryContainer* pock = inventory_engine_.find_container(pock_id);
    const InventoryContainer* bag = (bag_id != 0) ? inventory_engine_.find_container(bag_id) : nullptr;
    const int wood = inventory_engine_.count_item_for_hero(active_hero, ItemType::WoodScrap);
    const int metal = inventory_engine_.count_item_for_hero(active_hero, ItemType::MetalScrap);

    if (page == 1) { // Pockets root
        heading = "Карманы";
        if (pock) {
            for (size_t i = 0; i < pock->items.size() && labels.size() < 2u; ++i) {
                const auto& st = pock->items[i];
                const auto sp = InventoryEngine::item_spec(st.type);
                labels.push_back(std::string(sp.short_ru) + " x" + std::to_string(st.count));
                native_group_choice_map_.push_back(static_cast<int>(i)); // >=0 = use pocket item i
            }
        }
        if (bag) {
            labels.push_back("Сумка (" + std::to_string(bag->used_slots()) + "/" + std::to_string(bag->capacity_slots) + ")");
            native_group_choice_map_.push_back(-10); // open InsideBag
        }
        labels.push_back("Пища и мед.");
        native_group_choice_map_.push_back(-11); // open FoodMeds
        if (labels.size() < 4u) {
            labels.push_back("Стройка (" + std::to_string(wood) + "д/" + std::to_string(metal) + "м)");
            native_group_choice_map_.push_back(-12); // open Build
        }
    } else if (page == 2) { // Food & Meds
        heading = "Пища и медицина";
        auto add_food = [&](uint32_t cid, int tag_base) {
            const auto* c = inventory_engine_.find_container(cid);
            if (!c) return;
            for (size_t i = 0; i < c->items.size() && labels.size() < 3u; ++i) {
                const auto sp = InventoryEngine::item_spec(c->items[i].type);
                if (sp.category == ItemCategory::FoodMed) {
                    labels.push_back(std::string(sp.short_ru) + " x" + std::to_string(c->items[i].count));
                    native_group_choice_map_.push_back(tag_base + static_cast<int>(i));
                }
            }
        };
        add_food(pock_id, 100);
        if (bag_id != 0) add_food(bag_id, 200);
        if (labels.empty()) {
            labels.push_back("Пусто");
            native_group_choice_map_.push_back(-99);
        }
        labels.push_back("Назад");
        native_group_choice_map_.push_back(-1);
    } else if (page == 3) { // Build
        heading = "Строительство (" + std::to_string(wood) + "д/" + std::to_string(metal) + "м)";
        // Top 3 most useful field builds + Jason's House Fortification upgrade!
        static constexpr int kQuickRecipes[3] = {0, 1, 4}; // Баррикада, Бетонный блок, Костёр-бочка
        for (int ri : kQuickRecipes) {
            const auto& r = kBuildRecipes[static_cast<size_t>(ri)];
            labels.push_back(r.title_ru);
            native_group_choice_map_.push_back(300 + ri);
        }
        labels.push_back("Дом Джейсона T" + std::to_string(safehouse_tier()) + "/3");
        native_group_choice_map_.push_back(-30);
    } else if (page == 4) { // InsideBag
        heading = bag ? bag->name_ru : "Сумка";
        if (bag) {
            for (size_t i = 0; i < bag->items.size() && labels.size() < 2u; ++i) {
                const auto sp = InventoryEngine::item_spec(bag->items[i].type);
                labels.push_back(std::string(sp.short_ru) + " x" + std::to_string(bag->items[i].count));
                native_group_choice_map_.push_back(200 + static_cast<int>(i));
            }
            labels.push_back(bag->has_stored_weapon() ? ("Достать " + bag->stored_weapon_name) : "Убрать ствол в сумку");
            native_group_choice_map_.push_back(-40);
            labels.push_back("Бросить сумку");
            native_group_choice_map_.push_back(-41);
        } else {
            labels.push_back("Назад");
            native_group_choice_map_.push_back(-1);
        }
    } else if (page == 5) { // Vehicle Trunk
        const auto* tr = inventory_engine_.find_container(opened_trunk_container_id_);
        heading = tr ? ("Багажник (" + std::to_string(tr->used_slots()) + "/" + std::to_string(tr->capacity_slots) + ")")
                     : "Багажник";
        if (tr) {
            for (size_t i = 0; i < tr->items.size() && labels.size() < 3u; ++i) {
                const auto sp = InventoryEngine::item_spec(tr->items[i].type);
                labels.push_back("Взять: " + std::string(sp.short_ru) + " x" + std::to_string(tr->items[i].count));
                native_group_choice_map_.push_back(500 + static_cast<int>(i));
            }
        }
        if (labels.empty()) {
            labels.push_back("Багажник пуст");
            native_group_choice_map_.push_back(-99);
        }
        labels.push_back("Закрыть багажник");
        native_group_choice_map_.push_back(-50);
    }

    if (labels.empty()) return;
    std::vector<const char*> ptrs;
    ptrs.reserve(labels.size());
    for (const auto& s : labels) ptrs.push_back(s.c_str());

    uint32_t gid = 0;
    if (gameui_.group_show(gameui_.ctx, heading.c_str(), ptrs.data(), static_cast<uint32_t>(ptrs.size()), &gid) == VISE_OK && gid != 0) {
        active_native_group_id_ = gid;
        active_native_group_page_ = page;
    }
}

void ViseGameAdapter::poll_native_menu_group(const EntityGuid& player_ped, HeroId active_hero) {
    if (active_native_group_id_ == 0 || !gameui_ready_ || !gameui_.group_poll || !gameui_.ctx) return;
    int32_t choice = 0;
    if (gameui_.group_poll(gameui_.ctx, active_native_group_id_, &choice) != VISE_OK || choice <= 0) {
        return;
    }
    const size_t idx = static_cast<size_t>(choice - 1);
    const int action = (idx < native_group_choice_map_.size()) ? native_group_choice_map_[idx] : -99;
    active_native_group_id_ = 0;
    active_native_group_page_ = 0;
    native_group_choice_map_.clear();

    const uint32_t pock_id = inventory_engine_.pockets_id(active_hero);
    const uint32_t bag_id = inventory_engine_.equipped_bag_id(active_hero);

    auto use_container_item = [&](uint32_t cid, size_t item_i) {
        const auto* c = inventory_engine_.find_container(cid);
        if (!c || item_i >= c->items.size()) return;
        const ItemSpec sp = InventoryEngine::item_spec(c->items[item_i].type);
        if (sp.is_ammo) {
            std::string msg;
            (void)try_apply_ammo_item(player_ped, cid, item_i, msg);
            show_native_hud_toast("Боеприпасы", msg, 3.2f);
            return;
        }
        if (sp.consumable) {
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            native_get_entity_coords(player_ped, px, py, pz);
            const float cur_hp = static_cast<float>(native_get_entity_health(player_ped));
            const float max_hp = static_cast<float>(std::max(100, native_get_ped_max_health(player_ped)));
            const float cur_inf = zombie_engine_.hero_infection_pct(active_hero);
            std::string msg;
            const bool started = inventory_engine_.begin_consume(
                active_hero, cid, item_i, cur_hp, max_hp, cur_inf, px, py, pz, &msg);
            show_native_hud_toast(sp.name_ru, msg, 3.0f);
            if (started) {
                prev_consume_hp_ = native_get_entity_health(player_ped);
                if (!native_is_ped_in_any_vehicle(player_ped)) {
                    const uint32_t scen = sp.is_drink ? vise_natives_1021::SCEN_STAND_DRINK
                                                      : vise_natives_1021::SCEN_STAND_EAT_HANDHELDFOOD;
                    const float hdg = native_get_entity_heading_rad(player_ped);
                    vise_native_ctx_v1 sc{};
                    sc.arg_count = 8;
                    sc.args[0] = player_ped.lo; sc.args[1] = player_ped.hi;
                    sc.args[2] = scen;
                    sc.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int>(sp.consume_duration_sec * 1000.0)));
                    sc.args[4] = 1; sc.args[5] = 0; sc.args[6] = f32_to_cell_sw(hdg); sc.args[7] = 0;
                    invoke_native_checked(vise_natives_1021::TASK_START_SCENARIO_IN_PLACE_HASH, sc);
                }
            }
            return;
        }
        show_native_hud_toast(sp.name_ru, sp.desc_ru, 3.0f);
    };

    if (action == -1) {
        open_native_menu_group(active_hero, 1);
    } else if (action == -10) {
        open_native_menu_group(active_hero, 4);
    } else if (action == -11) {
        open_native_menu_group(active_hero, 2);
    } else if (action == -12) {
        open_native_menu_group(active_hero, 3);
    } else if (action == -30) {
        std::string msg;
        (void)try_upgrade_safehouse_from_wheel(player_ped, active_hero, msg);
        show_native_hud_toast("Укрепление убежища", msg, 3.8f);
    } else if (action == -40 && bag_id != 0) {
        std::string msg;
        (void)try_toggle_bag_weapon(player_ped, bag_id, msg);
        show_native_hud_toast("Сумка", msg, 3.2f);
    } else if (action == -41) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (native_get_entity_coords(player_ped, px, py, pz)) {
            const float hdg = native_get_entity_heading_rad(player_ped);
            uint32_t dropped_id = 0;
            std::string msg;
            if (inventory_engine_.drop_equipped_bag(
                    active_hero, static_cast<double>(px - std::sin(hdg) * 0.95f),
                    static_cast<double>(py + std::cos(hdg) * 0.95f), static_cast<double>(pz), &dropped_id, &msg)) {
                inv_bag_sync_accum_sec_ = 2.0;
                show_native_hud_toast("Сумка", msg, 3.2f);
            }
        }
    } else if (action == -50) {
        close_active_vehicle_trunk();
    } else if (action >= 0 && action < 100) {
        use_container_item(pock_id, static_cast<size_t>(action));
    } else if (action >= 100 && action < 200) {
        use_container_item(pock_id, static_cast<size_t>(action - 100));
    } else if (action >= 200 && action < 300 && bag_id != 0) {
        use_container_item(bag_id, static_cast<size_t>(action - 200));
    } else if (action >= 300 && action < 400) {
        std::string msg;
        if (!begin_build_ghost_preview(player_ped, active_hero, action - 300, msg) && !msg.empty()) {
            show_native_hud_toast("Строительство", msg, 3.2f);
        }
    } else if (action >= 500 && action < 600 && opened_trunk_container_id_ != 0) {
        std::string msg;
        inventory_engine_.take_one_item_from_trunk_to_hero(opened_trunk_container_id_, static_cast<size_t>(action - 500), active_hero, &msg);
        play_ui_notification_sound();
        show_native_hud_toast("Багажник", msg, 3.0f);
    }
}

void ViseGameAdapter::play_ui_notification_sound() {
    if (!natives_capable_) return;
    // RE Report #P [PROVEN: VISE live]: _AUDIO_SOUNDBANK_* with Phone_SoundSet_Default (0x028C8633) -> notification (0x175D347A)!
    if (notif_soundbank_idx_ < 0) {
        vise_native_ctx_v1 cb{};
        cb.arg_count = 2;
        cb.args[0] = vise_natives_1021::SOUNDBANK_PHONE_DEFAULT;
        cb.args[1] = 0;
        if (invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_CREATE, cb) && cb.return_count >= 1) {
            notif_soundbank_idx_ = static_cast<int32_t>(cb.returns[0] & 0xFFFFFFFFULL);
        }
    }
    if (notif_soundbank_idx_ < 0) return;

    // 11-qword alignas(16) options buffer; pass &opts[1] per VISE game_ui.cpp [PROVEN: VISE]
    alignas(16) std::array<uint64_t, 11> opts{};
    const uint64_t opts_ptr = reinterpret_cast<uint64_t>(&opts[1]);
    vise_native_ctx_v1 sc{};
    sc.arg_count = 3;
    sc.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(notif_soundbank_idx_));
    sc.args[1] = vise_natives_1021::SOUND_HASH_NOTIFICATION;
    sc.args[2] = opts_ptr;
    if (!invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_SOUND_CREATE, sc) || sc.return_count < 1) return;
    const int32_t snd_h = static_cast<int32_t>(sc.returns[0] & 0xFFFFFFFFULL);
    if (snd_h < 0) return;

    vise_native_ctx_v1 pr{};
    pr.arg_count = 1;
    pr.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(snd_h));
    invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_SOUND_PREPARE, pr);

    vise_native_ctx_v1 pl{};
    pl.arg_count = 2;
    pl.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(snd_h));
    pl.args[1] = opts_ptr;
    invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_SOUND_PLAY, pl);
}

bool ViseGameAdapter::try_apply_ammo_item(
    const EntityGuid& player_ped,
    uint32_t container_id,
    size_t item_idx,
    std::string& msg_out) {
    const InventoryContainer* c = inventory_engine_.find_container(container_id);
    if (!c || item_idx >= c->items.size()) return false;
    const ItemSpec sp = InventoryEngine::item_spec(c->items[item_idx].type);
    if (!sp.is_ammo || sp.ammo_rounds <= 0) return false;

    vise_native_ctx_v1 gw{};
    gw.arg_count = 2;
    gw.args[0] = player_ped.lo; gw.args[1] = player_ped.hi;
    if (!invoke_native_checked(vise_natives_1021::WEAPON_GET_SELECTED_PED_WEAPON, gw) || gw.return_count < 1) {
        msg_out = "Возьмите оружие в руки, чтобы зарядить патроны!";
        return false;
    }
    const uint32_t weap = static_cast<uint32_t>(gw.returns[0] & 0xFFFFFFFFULL);
    if (weap == 0u || weap == vise_natives_1021::WEAPON_HASH_UNARMED) {
        msg_out = "Возьмите оружие в руки, чтобы зарядить «" + std::string(sp.name_ru) + "»!";
        return false;
    }

    uint32_t ammo_type = 0u;
    vise_native_ctx_v1 at{};
    at.arg_count = 3;
    at.args[0] = player_ped.lo; at.args[1] = player_ped.hi; at.args[2] = weap;
    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_AMMO_TYPE_FROM_WEAPON, at) && at.return_count >= 1) {
        ammo_type = static_cast<uint32_t>(at.returns[0] & 0xFFFFFFFFULL);
    }
    if (ammo_type == 0u) {
        vise_native_ctx_v1 dat{};
        dat.arg_count = 1;
        dat.args[0] = weap;
        if (invoke_native_checked(vise_natives_1021::WEAPON_GET_DEFAULT_AMMO_TYPE, dat) && dat.return_count >= 1) {
            ammo_type = static_cast<uint32_t>(dat.returns[0] & 0xFFFFFFFFULL);
        }
    }
    if (ammo_type == 0u) {
        msg_out = "Для этого оружия в руках не подходят патроны";
        return false;
    }

    int32_t cur_ammo = 0;
    vise_native_ctx_v1 ga{};
    ga.arg_count = 3;
    ga.args[0] = player_ped.lo; ga.args[1] = player_ped.hi; ga.args[2] = ammo_type;
    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_PED_AMMO_BY_TYPE, ga) && ga.return_count >= 1) {
        cur_ammo = static_cast<int32_t>(ga.returns[0] & 0xFFFFFFFFULL);
    }

    vise_native_ctx_v1 sa{};
    sa.arg_count = 5;
    sa.args[0] = player_ped.lo; sa.args[1] = player_ped.hi;
    sa.args[2] = ammo_type;
    sa.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(std::min(999, cur_ammo + sp.ammo_rounds)));
    sa.args[4] = vise_natives_1021::WEAPON_AMMO_ACQUIRE_REASON;
    invoke_native_checked(vise_natives_1021::WEAPON_SET_PED_AMMO_BY_TYPE, sa);

    inventory_engine_.consume_one_item_from_container(container_id, item_idx);
    play_ui_notification_sound();
    msg_out = "Заряжено +" + std::to_string(sp.ammo_rounds) + " патр. в оружие в руках!";
    return true;
}

bool ViseGameAdapter::try_toggle_bag_weapon(const EntityGuid& player_ped, uint32_t bag_id, std::string& msg_out) {
    const InventoryContainer* bag = inventory_engine_.find_container(bag_id);
    if (!bag || !bag->is_bag()) return false;

    if (bag->has_stored_weapon()) {
        // Take the 1 stored weapon out of the bag into player's hands!
        uint32_t wh = 0, ah = 0;
        int32_t ammo = 0;
        std::string wname;
        if (!inventory_engine_.take_weapon_from_bag(bag_id, wh, ah, ammo, wname, &msg_out)) return false;

        vise_native_ctx_v1 gv{};
        gv.arg_count = 5;
        gv.args[0] = player_ped.lo; gv.args[1] = player_ped.hi;
        gv.args[2] = wh;
        gv.args[3] = 1;
        gv.args[4] = 2; // equip/fit
        invoke_native_checked(vise_natives_1021::VISE_GIVE_ITEM_TO_PED, gv);

        if (ah != 0u && ammo > 0) {
            vise_native_ctx_v1 sa{};
            sa.arg_count = 5;
            sa.args[0] = player_ped.lo; sa.args[1] = player_ped.hi;
            sa.args[2] = ah;
            sa.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(ammo));
            sa.args[4] = vise_natives_1021::WEAPON_AMMO_ACQUIRE_REASON;
            invoke_native_checked(vise_natives_1021::WEAPON_SET_PED_AMMO_BY_TYPE, sa);
        }

        vise_native_ctx_v1 eq{};
        eq.arg_count = 8;
        eq.args[0] = player_ped.lo; eq.args[1] = player_ped.hi;
        eq.args[2] = wh; eq.args[3] = 1; eq.args[4] = 0; eq.args[5] = 0; eq.args[6] = 0; eq.args[7] = 4;
        invoke_native_checked(vise_natives_1021::WEAPON_SET_CURRENT_PED_WEAPON, eq);
        play_ui_notification_sound();
        return true;
    }

    // Store currently held weapon into bag (strictly max 1 weapon!)
    vise_native_ctx_v1 gw{};
    gw.arg_count = 2;
    gw.args[0] = player_ped.lo; gw.args[1] = player_ped.hi;
    if (!invoke_native_checked(vise_natives_1021::WEAPON_GET_SELECTED_PED_WEAPON, gw) || gw.return_count < 1) {
        msg_out = "Возьмите оружие в руки, чтобы убрать в сумку";
        return false;
    }
    const uint32_t weap = static_cast<uint32_t>(gw.returns[0] & 0xFFFFFFFFULL);
    if (weap == 0u || weap == vise_natives_1021::WEAPON_HASH_UNARMED) {
        msg_out = "В руках пусто — возьмите оружие, чтобы убрать в сумку";
        return false;
    }
    uint32_t ah = 0u;
    int32_t ammo = 0;
    vise_native_ctx_v1 at{};
    at.arg_count = 3;
    at.args[0] = player_ped.lo; at.args[1] = player_ped.hi; at.args[2] = weap;
    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_AMMO_TYPE_FROM_WEAPON, at) && at.return_count >= 1) {
        ah = static_cast<uint32_t>(at.returns[0] & 0xFFFFFFFFULL);
    }
    if (ah != 0u) {
        vise_native_ctx_v1 ga{};
        ga.arg_count = 3;
        ga.args[0] = player_ped.lo; ga.args[1] = player_ped.hi; ga.args[2] = ah;
        if (invoke_native_checked(vise_natives_1021::WEAPON_GET_PED_AMMO_BY_TYPE, ga) && ga.return_count >= 1) {
            ammo = std::max(0, static_cast<int32_t>(ga.returns[0] & 0xFFFFFFFFULL));
        }
    }
    char wlabel[48]{};
    std::snprintf(wlabel, sizeof(wlabel), "Ствол #%04X", weap & 0xFFFFu);
    if (!inventory_engine_.store_weapon_in_bag(bag_id, weap, ah, ammo, wlabel, &msg_out)) return false;

    // Holster to unarmed so hero hands are free!
    vise_native_ctx_v1 hol{};
    hol.arg_count = 8;
    hol.args[0] = player_ped.lo; hol.args[1] = player_ped.hi;
    hol.args[2] = vise_natives_1021::WEAPON_HASH_UNARMED;
    hol.args[3] = 1; hol.args[4] = 0; hol.args[5] = 0; hol.args[6] = 0; hol.args[7] = 4;
    invoke_native_checked(vise_natives_1021::WEAPON_SET_CURRENT_PED_WEAPON, hol);
    play_ui_notification_sound();
    return true;
}

bool ViseGameAdapter::try_spawn_build_recipe(const EntityGuid& player_ped, HeroId active_hero, int recipe_idx, std::string& msg_out) {
    if (recipe_idx < 0 || recipe_idx >= static_cast<int>(kBuildRecipes.size())) return false;
    if (native_is_ped_in_any_vehicle(player_ped)) {
        msg_out = "Выйдите из машины, чтобы строить!";
        return false;
    }
    const auto& rec = kBuildRecipes[static_cast<size_t>(recipe_idx)];
    if (!inventory_engine_.spend_hero_materials(active_hero, rec.wood_cost, rec.metal_cost)) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "Не хватает материалов для «%s» (нужно %d дер., %d мет.)",
                      rec.title_ru, rec.wood_cost, rec.metal_cost);
        msg_out = buf;
        return false;
    }

    if (owned_barricades_.size() >= 10u) {
        stop_ptfx_safe(owned_barricades_.front().ptfx_handle);
        remove_barricade_navmesh_safe(owned_barricades_.front().navmesh_handle);
        delete_owned_object_safe(owned_barricades_.front().obj);
        owned_barricades_.erase(owned_barricades_.begin());
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;
    const float hdg = native_get_entity_heading_rad(player_ped);
    const float bx = px - std::sin(hdg) * 2.25f;
    const float by = py + std::cos(hdg) * 2.25f;
    float bz = pz;
    {
        float gz = pz;
        alignas(16) float norm[4]{};
        vise_native_ctx_v1 gr{};
        gr.arg_count = 4;
        gr.args[0] = pack_xy_sw(bx, by);
        gr.args[1] = pack_xy_sw(pz + 1.5f, 0.0f);
        gr.args[2] = reinterpret_cast<uint64_t>(&gz);
        gr.args[3] = reinterpret_cast<uint64_t>(norm);
        if (invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, gr) &&
            gr.return_count >= 1 && (gr.returns[0] & 0xFFULL) != 0 && std::isfinite(gz)) {
            bz = gz;
        }
    }

    vise_native_ctx_v1 rm{};
    rm.arg_count = 2;
    rm.args[0] = rec.model64; rm.args[1] = 0;
    invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

    vise_native_ctx_v1 co{};
    co.arg_count = 4;
    co.args[0] = rec.model64;
    co.args[1] = pack_xy_sw(bx, by);
    co.args[2] = f32_to_cell_sw(bz);
    co.args[3] = 0;
    if (invoke_native_checked(vise_natives_1021::VISE_CREATE_OBJECT_TRACKED, co) && co.return_count >= 1) {
        const uint32_t req_id = static_cast<uint32_t>(co.returns[0] & 0xFFFFFFFFULL);
        if (req_id != 0u) {
            PendingTrackedSpawn ps{};
            ps.req_id = req_id;
            ps.is_vehicle = false;
            ps.target_pos = {bx, by, bz};
            ps.heading_rad = hdg;
            ps.variant_idx = 100 + recipe_idx;
            pending_day1_spawns_.push_back(ps);
            play_ui_notification_sound();
            msg_out = std::string("Установка: ") + rec.title_ru + "...";
            return true;
        }
    }
    return false;
}

void ViseGameAdapter::rebuild_wheel_sectors(HeroId active_hero) {
    for (int i = 0; i < 8; ++i) {
        wheel_sectors_[static_cast<size_t>(i)] = {};
        wheel_actions_[static_cast<size_t>(i)] = {};
    }

    auto set_item_sector = [&](int slot, uint32_t cid, size_t idx, const ItemStack& st, const char* custom_desc = nullptr) {
        if (slot < 0 || slot >= 8) return;
        const ItemSpec sp = InventoryEngine::item_spec(st.type);
        auto& ws = wheel_sectors_[static_cast<size_t>(slot)];
        ws.title = sp.short_ru;
        ws.count_str = "x" + std::to_string(st.count);
        ws.full_name = sp.name_ru;
        ws.desc = custom_desc ? std::string(custom_desc) : std::string(sp.desc_ru);
        ws.filled = true;
        ws.available = true;
        auto& wa = wheel_actions_[static_cast<size_t>(slot)];
        wa.kind = WheelSlotAction::Kind::ContainerItem;
        wa.container_id = cid;
        wa.item_index = idx;
    };

    const uint32_t pock_id = inventory_engine_.pockets_id(active_hero);
    const uint32_t bag_id = inventory_engine_.equipped_bag_id(active_hero);
    const InventoryContainer* pock = inventory_engine_.find_container(pock_id);
    const InventoryContainer* bag = (bag_id != 0) ? inventory_engine_.find_container(bag_id) : nullptr;
    const int wood = inventory_engine_.count_item_for_hero(active_hero, ItemType::WoodScrap);
    const int metal = inventory_engine_.count_item_for_hero(active_hero, ItemType::MetalScrap);

    using WM = HudRenderSnapshot::WheelMode;
    if (wheel_mode_ == WM::Pockets) {
        wheel_title_ = "КАРМАНЫ";
        wheel_subtitle_ = "[Q/E] Раздел: Карманы | Пища | Стройка  •  [Enter] Исп./Открыть  •  [T] В сумку";
        if (pock) {
            const int n = std::min<int>(static_cast<int>(pock->items.size()), 6);
            for (int i = 0; i < n; ++i) {
                set_item_sector(i, pock_id, static_cast<size_t>(i), pock->items[static_cast<size_t>(i)]);
            }
        }
        // Sector 6: Physical Bag entry (exactly like GTA VI — press Enter on the bag to open its wheel!)
        {
            auto& ws = wheel_sectors_[6];
            auto& wa = wheel_actions_[6];
            if (bag) {
                ws.title = "Сумка";
                ws.count_str = std::to_string(bag->used_slots()) + "/" + std::to_string(bag->capacity_slots);
                ws.full_name = bag->name_ru + (bag->has_stored_weapon() ? (" [" + bag->stored_weapon_name + "]") : "");
                ws.desc = "[Enter] Открыть круговое меню сумки (1 ствол + перенос вещей)  •  [X] Бросить на землю";
                ws.filled = true;
                ws.accent = true;
                ws.available = true;
                wa.kind = WheelSlotAction::Kind::OpenBag;
                wa.container_id = bag_id;
            } else {
                ws.title = "Нет сумки";
                ws.full_name = "Сумка не надета";
                ws.desc = "Найдите рюкзак/сумку в мире и подберите по [E]";
                ws.filled = true;
                ws.available = false;
            }
        }
        // Sector 7: Safehouse Stash when near Jason's House
        if (inv_near_safehouse_) {
            const auto* st = inventory_engine_.find_container(inventory_engine_.stash_id());
            auto& ws = wheel_sectors_[7];
            auto& wa = wheel_actions_[7];
            ws.title = "Склад";
            ws.count_str = st ? (std::to_string(st->used_slots()) + "/" + std::to_string(st->capacity_slots)) : "";
            ws.full_name = "Склад убежища";
            ws.desc = "[Enter] Открыть круговое меню склада убежища";
            ws.filled = true;
            ws.accent = true;
            ws.available = true;
            wa.kind = WheelSlotAction::Kind::OpenStash;
            wa.container_id = inventory_engine_.stash_id();
        }
    } else if (wheel_mode_ == WM::InsideBag) {
        wheel_title_ = bag ? ("СУМКА: " + bag->name_ru) : "СУМКА";
        wheel_subtitle_ = "[Enter] Исп./Ствол  •  [T] Переложить в Карманы  •  [X] Бросить сумку  •  [Esc] Назад";
        if (bag) {
            const int n = std::min<int>(static_cast<int>(bag->items.size()), 6);
            for (int i = 0; i < n; ++i) {
                set_item_sector(i, bag_id, static_cast<size_t>(i), bag->items[static_cast<size_t>(i)]);
            }
            // Sector 6: 1-Weapon Storage Slot inside Bag!
            auto& ws = wheel_sectors_[6];
            auto& wa = wheel_actions_[6];
            ws.filled = true;
            ws.accent = true;
            ws.available = true;
            if (bag->has_stored_weapon()) {
                ws.title = "Достать";
                ws.count_str = "1/1";
                ws.full_name = "Оружие в сумке: " + bag->stored_weapon_name;
                ws.desc = "[Enter] Достать оружие из сумки в руки (патр.: " + std::to_string(bag->stored_weapon_ammo) + ")";
            } else {
                ws.title = "Слот ствола";
                ws.count_str = "0/1";
                ws.full_name = "Слот оружия в сумке (пусто)";
                ws.desc = "[Enter] Убрать оружие из рук в сумку (лимит: 1 ствол)";
            }
            wa.kind = WheelSlotAction::Kind::BagWeaponSlot;
            wa.container_id = bag_id;
        }
        // Sector 7: Back to Pockets
        wheel_sectors_[7] = {"В карманы", "←", "Вернуться в Карманы", "[Enter / Backspace] Перейти обратно в круговое меню Карманов", true, false, true};
        wheel_actions_[7].kind = WheelSlotAction::Kind::ReturnToPockets;
    } else if (wheel_mode_ == WM::FoodMeds) {
        wheel_title_ = "ПИЩА И МЕДИЦИНА";
        wheel_subtitle_ = "[Q/E] Раздел  •  [Enter] Съесть/Выпить/Применить (движение отменит без потери)";
        int slot = 0;
        auto scan_food = [&](uint32_t cid) {
            const auto* c = inventory_engine_.find_container(cid);
            if (!c) return;
            for (size_t i = 0; i < c->items.size() && slot < 8; ++i) {
                const auto sp = InventoryEngine::item_spec(c->items[i].type);
                if (sp.category == ItemCategory::FoodMed) {
                    set_item_sector(slot++, cid, i, c->items[i]);
                }
            }
        };
        scan_food(pock_id);
        if (bag_id != 0) scan_food(bag_id);
    } else if (wheel_mode_ == WM::Build) {
        char hdr[96]{};
        std::snprintf(hdr, sizeof(hdr), "СТРОИТЕЛЬСТВО  (Дерево: %d  •  Металл: %d)", wood, metal);
        wheel_title_ = hdr;
        wheel_subtitle_ = "[Q/E] Раздел  •  [Enter] Поставить перед собой (с коллизией и блок. навмеша!)";
        for (int i = 0; i < 7; ++i) {
            const auto& r = kBuildRecipes[static_cast<size_t>(i)];
            const bool can = (wood >= r.wood_cost && metal >= r.metal_cost);
            char cost_s[32]{};
            if (r.wood_cost > 0 && r.metal_cost > 0) std::snprintf(cost_s, sizeof(cost_s), "%dд %dм", r.wood_cost, r.metal_cost);
            else if (r.wood_cost > 0) std::snprintf(cost_s, sizeof(cost_s), "%d дер.", r.wood_cost);
            else std::snprintf(cost_s, sizeof(cost_s), "%d мет.", r.metal_cost);
            wheel_sectors_[static_cast<size_t>(i)] = {r.title_ru, cost_s, r.title_ru, r.desc_ru, true, (r.emits_fire || r.emits_light), can};
            wheel_actions_[static_cast<size_t>(i)].kind = WheelSlotAction::Kind::BuildItem;
            wheel_actions_[static_cast<size_t>(i)].build_recipe = i;
        }
        // Sector 7: Upgrade Jason's House (Tier 0 -> 1 -> 2 -> 3)
        const int cur_t = safehouse_tier();
        auto& ws = wheel_sectors_[7];
        ws.title = "Дом Джейсона";
        ws.count_str = "T" + std::to_string(cur_t) + "/3";
        ws.full_name = cur_t < 3 ? ("Укрепить Дом Джейсона (Tier " + std::to_string(cur_t) + " -> " + std::to_string(cur_t + 1) + ")")
                                 : "Крепость Key Lento (Tier 3 MAX)";
        ws.desc = cur_t < 3 ? "[Enter] Укрепить двор дома (подойдите ближе 32 м к дому Джейсона)"
                            : "Все 30 укреплений Дома Джейсона уже построены!";
        ws.filled = true;
        ws.accent = true;
        ws.available = (cur_t < 3);
        wheel_actions_[7].kind = WheelSlotAction::Kind::UpgradeSafehouse;
    } else if (wheel_mode_ == WM::VehicleTrunk) {
        if (!wheel_trunk_put_mode_) {
            const auto* tr = inventory_engine_.find_container(opened_trunk_container_id_);
            wheel_title_ = tr ? ("БАГАЖНИК АВТО (" + std::to_string(tr->used_slots()) + "/" + std::to_string(tr->capacity_slots) + ")")
                              : "БАГАЖНИК АВТО";
            wheel_subtitle_ = "[Enter] Забрать в Карманы/Рюкзак  •  [T] Положить своё в багажник  •  [I/Esc] Закрыть";
            if (tr) {
                const int n = std::min<int>(static_cast<int>(tr->items.size()), 8);
                for (int i = 0; i < n; ++i) {
                    set_item_sector(i, opened_trunk_container_id_, static_cast<size_t>(i), tr->items[static_cast<size_t>(i)],
                                    "[Enter] Забрать в инвентарь Джейсона (Карманы -> Рюкзак)");
                }
            }
        } else {
            wheel_title_ = "ПОЛОЖИТЬ В БАГАЖНИК";
            wheel_subtitle_ = "[Enter] Положить 1 шт. в багажник  •  [T] Обратно к содержимому багажника  •  [Esc] Закрыть";
            int slot = 0;
            auto add_src = [&](uint32_t cid) {
                const auto* c = inventory_engine_.find_container(cid);
                if (!c) return;
                for (size_t i = 0; i < c->items.size() && slot < 8; ++i) {
                    set_item_sector(slot++, cid, i, c->items[i], "[Enter] Переложить 1 шт. в багажник машины");
                }
            };
            add_src(pock_id);
            if (bag_id != 0) add_src(bag_id);
        }
    } else if (wheel_mode_ == WM::Stash) {
        const auto* st = inventory_engine_.find_container(inventory_engine_.stash_id());
        wheel_title_ = "СКЛАД УБЕЖИЩА";
        wheel_subtitle_ = "[Enter] Забрать в Карманы/Рюкзак  •  [Esc/Backspace] Назад в Карманы";
        if (st) {
            const int n = std::min<int>(static_cast<int>(st->items.size()), 7);
            for (int i = 0; i < n; ++i) {
                set_item_sector(i, inventory_engine_.stash_id(), static_cast<size_t>(i), st->items[static_cast<size_t>(i)],
                                "[Enter] Забрать 1 шт. со склада в инвентарь");
            }
        }
        wheel_sectors_[7] = {"В карманы", "←", "Вернуться в Карманы", "[Enter / Backspace] Назад в Карманы", true, false, true};
        wheel_actions_[7].kind = WheelSlotAction::Kind::ReturnToPockets;
    }
}

void ViseGameAdapter::poll_wheel_mouse_selection() {
    if (!inventory_open_) return;
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    RECT rc{};
    if (!GetClientRect(fg, &rc)) return;
    POINT pt{};
    if (!GetCursorPos(&pt) || !ScreenToClient(fg, &pt)) return;

    const float cx = static_cast<float>(rc.right - rc.left) * 0.5f;
    const float cy = static_cast<float>(rc.bottom - rc.top) * 0.5f;
    const float dx = static_cast<float>(pt.x) - cx;
    const float dy = static_cast<float>(pt.y) - cy;
    const float r = std::sqrt(dx * dx + dy * dy);
    if (r >= 45.0f) {
        // Angle clockwise starting from 12 o'clock (-Y = 0 rad) -> sector 0..7
        constexpr float kTwoPi = 6.2831853f;
        float ang = std::atan2(dx, -dy);
        if (ang < 0.0f) ang += kTwoPi;
        const int sec = static_cast<int>(std::floor((ang + kTwoPi / 16.0f) / (kTwoPi / 8.0f))) % 8;
        wheel_selected_ = std::clamp(sec, 0, 7);
    }
}

void ViseGameAdapter::handle_inventory_input(UiInput ev) {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    using WM = HudRenderSnapshot::WheelMode;

    if (ev == UiInput::OpenBuildWheel) {
        if (active_native_group_id_ != 0 && active_native_group_page_ == 3) {
            close_native_menu_group();
        } else {
            test_panel_open_ = false;
            open_native_menu_group(active_hero, 3);
        }
        inventory_open_ = false;
        return;
    }

    if (ev == UiInput::ToggleInventory) {
        if (active_native_group_id_ != 0) {
            close_native_menu_group();
            inventory_open_ = false;
            return;
        }
        test_panel_open_ = false;
        bool open_trunk = false;
        if (!native_is_ped_in_any_vehicle(player_ped) &&
            opened_trunk_veh_.valid() && native_does_entity_exist(opened_trunk_veh_) &&
            opened_trunk_container_id_ != 0) {
            float px = 0, py = 0, pz = 0, vx = 0, vy = 0, vz = 0;
            if (native_get_entity_coords(player_ped, px, py, pz) &&
                native_get_entity_coords(opened_trunk_veh_, vx, vy, vz) &&
                ZombieOutbreakEngine::distance_3d({px, py, pz}, {vx, vy, vz}) <= 5.5f) {
                open_trunk = true;
            }
        }
        open_native_menu_group(active_hero, open_trunk ? 5 : 1);
        inventory_open_ = false;
        return;
    }
    if (!inventory_open_) return;

    if (ev == UiInput::Back) {
        if (wheel_mode_ == WM::InsideBag || wheel_mode_ == WM::Stash) {
            wheel_mode_ = WM::Pockets;
            wheel_selected_ = 0;
            rebuild_wheel_sectors(active_hero);
            return;
        }
        if (wheel_mode_ == WM::VehicleTrunk && wheel_trunk_put_mode_) {
            wheel_trunk_put_mode_ = false;
            wheel_selected_ = 0;
            rebuild_wheel_sectors(active_hero);
            return;
        }
        inventory_open_ = false;
        return;
    }

    // Direct 1..8 sector hotkeys
    if (ev >= UiInput::WheelSlot1 && ev <= UiInput::WheelSlot8) {
        wheel_selected_ = static_cast<int>(ev) - static_cast<int>(UiInput::WheelSlot1);
        rebuild_wheel_sectors(active_hero);
        return;
    }

    if (ev == UiInput::Left || ev == UiInput::Right) {
        // Switch main tabs (Pockets <-> Food&Meds <-> Build)
        if (wheel_mode_ == WM::Pockets || wheel_mode_ == WM::FoodMeds || wheel_mode_ == WM::Build) {
            const int cur = static_cast<int>(wheel_mode_);
            const int nxt = (ev == UiInput::Right) ? ((cur + 1) % 3) : ((cur + 2) % 3);
            wheel_mode_ = static_cast<WM>(nxt);
            wheel_selected_ = 0;
            inv_status_msg_.clear();
            rebuild_wheel_sectors(active_hero);
        } else if (wheel_mode_ == WM::VehicleTrunk) {
            wheel_trunk_put_mode_ = !wheel_trunk_put_mode_;
            wheel_selected_ = 0;
            rebuild_wheel_sectors(active_hero);
        }
        return;
    }

    if (ev == UiInput::Up) {
        wheel_selected_ = (wheel_selected_ + 7) % 8;
        return;
    }
    if (ev == UiInput::Down) {
        wheel_selected_ = (wheel_selected_ + 1) % 8;
        return;
    }

    rebuild_wheel_sectors(active_hero);
    const auto& act = wheel_actions_[static_cast<size_t>(std::clamp(wheel_selected_, 0, 7))];

    if (ev == UiInput::InvTransfer) {
        if (wheel_mode_ == WM::VehicleTrunk) {
            wheel_trunk_put_mode_ = !wheel_trunk_put_mode_;
            wheel_selected_ = 0;
            rebuild_wheel_sectors(active_hero);
            return;
        }
        if (act.kind == WheelSlotAction::Kind::ContainerItem) {
            const uint32_t pock_id = inventory_engine_.pockets_id(active_hero);
            const uint32_t bag_id = inventory_engine_.equipped_bag_id(active_hero);
            uint32_t dst_id = 0;
            if (act.container_id == pock_id && bag_id != 0) dst_id = bag_id;
            else if (act.container_id == bag_id) dst_id = pock_id;
            if (dst_id != 0) {
                std::string msg;
                inventory_engine_.transfer_one_item(act.container_id, act.item_index, dst_id, &msg);
                inv_status_msg_ = msg;
                rebuild_wheel_sectors(active_hero);
            }
        }
        return;
    }

    if (ev == UiInput::InvGivePartner && act.kind == WheelSlotAction::Kind::ContainerItem) {
        if (!inv_partner_nearby_) {
            inv_status_msg_ = "Напарник слишком далеко (подойдите ближе 4.5 м)";
        } else {
            std::string msg;
            inventory_engine_.transfer_one_to_partner(active_hero, act.container_id, act.item_index, &msg);
            inv_status_msg_ = msg;
            rebuild_wheel_sectors(active_hero);
        }
        return;
    }

    if (ev == UiInput::InvDropBag) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (native_get_entity_coords(player_ped, px, py, pz)) {
            const float hdg = native_get_entity_heading_rad(player_ped);
            const double dx = static_cast<double>(px - std::sin(hdg) * 0.95f);
            const double dy = static_cast<double>(py + std::cos(hdg) * 0.95f);
            uint32_t dropped_id = 0;
            std::string msg;
            if (inventory_engine_.drop_equipped_bag(active_hero, dx, dy, static_cast<double>(pz), &dropped_id, &msg)) {
                inv_bag_sync_accum_sec_ = 2.0;
                wheel_mode_ = WM::Pockets;
                wheel_selected_ = 0;
                inv_status_msg_ = msg;
                show_zombie_subtitle(msg, 3200);
                rebuild_wheel_sectors(active_hero);
            } else {
                inv_status_msg_ = msg;
            }
        }
        return;
    }

    if (ev == UiInput::Accept) {
        switch (act.kind) {
            case WheelSlotAction::Kind::OpenBag:
                wheel_mode_ = WM::InsideBag;
                wheel_selected_ = 0;
                inv_status_msg_.clear();
                rebuild_wheel_sectors(active_hero);
                break;
            case WheelSlotAction::Kind::OpenStash:
                wheel_mode_ = WM::Stash;
                wheel_selected_ = 0;
                inv_status_msg_.clear();
                rebuild_wheel_sectors(active_hero);
                break;
            case WheelSlotAction::Kind::ReturnToPockets:
                wheel_mode_ = WM::Pockets;
                wheel_selected_ = 0;
                inv_status_msg_.clear();
                rebuild_wheel_sectors(active_hero);
                break;
            case WheelSlotAction::Kind::BagWeaponSlot: {
                std::string msg;
                (void)try_toggle_bag_weapon(player_ped, act.container_id, msg);
                inv_status_msg_ = msg;
                show_zombie_subtitle(msg, 3000);
                rebuild_wheel_sectors(active_hero);
                break;
            }
            case WheelSlotAction::Kind::BuildItem: {
                std::string msg;
                const bool ok = try_spawn_build_recipe(player_ped, active_hero, act.build_recipe, msg);
                inv_status_msg_ = msg;
                show_zombie_subtitle(msg, 3000);
                if (ok) inventory_open_ = false;
                rebuild_wheel_sectors(active_hero);
                break;
            }
            case WheelSlotAction::Kind::UpgradeSafehouse: {
                std::string msg;
                const bool ok = try_upgrade_safehouse_from_wheel(player_ped, active_hero, msg);
                inv_status_msg_ = msg;
                if (ok) inventory_open_ = false;
                rebuild_wheel_sectors(active_hero);
                break;
            }
            case WheelSlotAction::Kind::ContainerItem: {
                if (wheel_mode_ == WM::VehicleTrunk) {
                    std::string msg;
                    if (!wheel_trunk_put_mode_) {
                        inventory_engine_.take_one_item_from_trunk_to_hero(act.container_id, act.item_index, active_hero, &msg);
                    } else {
                        inventory_engine_.transfer_one_item(act.container_id, act.item_index, opened_trunk_container_id_, &msg);
                    }
                    inv_status_msg_ = msg;
                    play_ui_notification_sound();
                    rebuild_wheel_sectors(active_hero);
                    break;
                }
                if (wheel_mode_ == WM::Stash) {
                    std::string msg;
                    inventory_engine_.take_one_item_from_trunk_to_hero(act.container_id, act.item_index, active_hero, &msg);
                    inv_status_msg_ = msg;
                    play_ui_notification_sound();
                    rebuild_wheel_sectors(active_hero);
                    break;
                }
                const auto* c = inventory_engine_.find_container(act.container_id);
                if (!c || act.item_index >= c->items.size()) break;
                const ItemSpec sp = InventoryEngine::item_spec(c->items[act.item_index].type);
                if (sp.is_ammo) {
                    std::string msg;
                    (void)try_apply_ammo_item(player_ped, act.container_id, act.item_index, msg);
                    inv_status_msg_ = msg;
                    show_zombie_subtitle(msg, 2800);
                    rebuild_wheel_sectors(active_hero);
                    break;
                }
                if (sp.consumable) {
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    native_get_entity_coords(player_ped, px, py, pz);
                    const float cur_hp = static_cast<float>(native_get_entity_health(player_ped));
                    const float max_hp = static_cast<float>(std::max(100, native_get_ped_max_health(player_ped)));
                    const float cur_inf = zombie_engine_.hero_infection_pct(active_hero);
                    std::string msg;
                    const bool started = inventory_engine_.begin_consume(
                        active_hero, act.container_id, act.item_index, cur_hp, max_hp, cur_inf, px, py, pz, &msg);
                    inv_status_msg_ = msg;
                    show_zombie_subtitle(msg, 3000);
                    if (started) {
                        inventory_open_ = false;
                        prev_consume_hp_ = native_get_entity_health(player_ped);
                        if (!native_is_ped_in_any_vehicle(player_ped)) {
                            const uint32_t scen = sp.is_drink ? vise_natives_1021::SCEN_STAND_DRINK
                                                              : vise_natives_1021::SCEN_STAND_EAT_HANDHELDFOOD;
                            const float hdg = native_get_entity_heading_rad(player_ped);
                            vise_native_ctx_v1 sc{};
                            sc.arg_count = 8;
                            sc.args[0] = player_ped.lo; sc.args[1] = player_ped.hi;
                            sc.args[2] = scen;
                            sc.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int>(sp.consume_duration_sec * 1000.0)));
                            sc.args[4] = 1; sc.args[5] = 0; sc.args[6] = f32_to_cell_sw(hdg); sc.args[7] = 0;
                            invoke_native_checked(vise_natives_1021::TASK_START_SCENARIO_IN_PLACE_HASH, sc);
                        }
                    }
                    break;
                }
                inv_status_msg_ = sp.desc_ru;
                break;
            }
            default:
                break;
        }
    }
}

void ViseGameAdapter::tick_inventory_and_bags(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped)) return;

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};

    // 1. Check partner proximity for [P] item sharing
    inv_partner_nearby_ = false;
    if (last_bound_partner_.valid() && native_does_entity_exist(last_bound_partner_) && !native_is_entity_dead(last_bound_partner_)) {
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        if (native_get_entity_coords(last_bound_partner_, bx, by, bz)) {
            inv_partner_nearby_ = (ZombieOutbreakEngine::distance_3d(ppos, {bx, by, bz}) <= 4.5f);
        }
    }

    // 2. Tick R04 Interruptible Food / Meds consumption!
    if (inventory_engine_.active_consumption().active) {
        const int32_t cur_hp = native_get_entity_health(player_ped);
        const bool took_dmg = (prev_consume_hp_ > 0 && cur_hp > 0 && cur_hp < prev_consume_hp_);
        prev_consume_hp_ = cur_hp;

        std::string interrupt_msg;
        const auto done = inventory_engine_.tick_consume(dt_seconds, px, py, pz, took_dmg, &interrupt_msg);
        if (!interrupt_msg.empty()) {
            // Cancelled by movement or damage -> clear eat scenario, item is SAFE in inventory!
            vise_native_ctx_v1 clr{};
            clr.arg_count = 4;
            clr.args[0] = player_ped.lo; clr.args[1] = player_ped.hi;
            clr.args[2] = 0; clr.args[3] = 0;
            invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
            show_zombie_subtitle(interrupt_msg, 3200);
        } else if (done.has_value()) {
            // Apply real HP, Stamina & Infection cure effects!
            const int32_t max_hp = std::max(100, native_get_ped_max_health(player_ped));
            const int32_t new_hp = done->full_cure
                                       ? max_hp
                                       : std::min(max_hp, cur_hp + static_cast<int32_t>(done->hp_restore));
            vise_native_ctx_v1 sh{};
            sh.arg_count = 7;
            sh.args[0] = player_ped.lo; sh.args[1] = player_ped.hi;
            sh.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(new_hp));
            sh.args[3] = 0; sh.args[4] = 0; sh.args[5] = 0; sh.args[6] = 0;
            invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, sh);

            if (done->stamina_restore > 0.01f) {
                vise_native_ctx_v1 rs{};
                rs.arg_count = 3;
                rs.args[0] = player_ped.lo; rs.args[1] = player_ped.hi;
                rs.args[2] = f32_to_cell_sw(std::clamp(done->stamina_restore, 0.05f, 1.0f));
                invoke_native_checked(vise_natives_1021::PED_RESTORE_STAMINA, rs);
            }
            if (done->full_cure) {
                const HeroId other = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
                const float other_inf = zombie_engine_.hero_infection_pct(other);
                zombie_engine_.load_hero_state(
                    active_hero == HeroId::Jason ? 0.0f : other_inf,
                    active_hero == HeroId::Lucia ? 0.0f : other_inf,
                    zombie_engine_.medkit_count());
            } else if (done->infection_reduce > 0.1f) {
                const float new_inf = std::max(0.0f, zombie_engine_.hero_infection_pct(active_hero) - done->infection_reduce);
                const HeroId other = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
                const float other_inf = zombie_engine_.hero_infection_pct(other);
                zombie_engine_.load_hero_state(
                    active_hero == HeroId::Jason ? new_inf : other_inf,
                    active_hero == HeroId::Lucia ? new_inf : other_inf,
                    zombie_engine_.medkit_count());
            }
            show_zombie_subtitle(done->summary_ru + " (HP восстановлено!)", 3200);
        }
    }

    // 3. Poll pending 3D bag prop spawns & attach/place them (RE #N [PROVEN] 14-cell ATTACH_ENTITY_TO_ENTITY!)
    for (auto it = bag_props_.begin(); it != bag_props_.end();) {
        if (it->spawn_req_id != 0) {
            it->elapsed_sec += dt_seconds;
            vise_native_ctx_v1 res{};
            res.arg_count = 1;
            res.args[0] = it->spawn_req_id;
            int32_t state = 0;
            EntityGuid ent{};
            if (invoke_native_checked(vise_natives_1021::VISE_CREATE_RESULT, res) && res.return_count >= 1) {
                state = static_cast<int32_t>(res.returns[0] & 0xFFFFFFFFULL);
                if (res.return_count >= 3) {
                    ent.lo = res.returns[1];
                    ent.hi = res.returns[2];
                }
            }
            if (state == 2 && ent.valid() && native_does_entity_exist(ent)) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->spawn_req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                it->spawn_req_id = 0;
                it->obj = ent;

                if (it->attached_to_hero && native_does_entity_exist(it->attached_ped)) {
                    // Disable collision so backpack never bumps hero camera/physics, then attach to SKEL_Spine3!
                    vise_native_ctx_v1 col{};
                    col.arg_count = 5;
                    col.args[0] = ent.lo; col.args[1] = ent.hi;
                    col.args[2] = 0; col.args[3] = 0; col.args[4] = 0;
                    invoke_native_checked(vise_natives_1021::ENTITY_SET_COLLISION, col);

                    int32_t bone_idx = -1;
                    vise_native_ctx_v1 bi{};
                    bi.arg_count = 3;
                    bi.args[0] = it->attached_ped.lo; bi.args[1] = it->attached_ped.hi;
                    bi.args[2] = static_cast<uint64_t>(vise_natives_1021::BONE_TAG_SKEL_SPINE3);
                    if (invoke_native_checked(vise_natives_1021::PED_GET_BONE_INDEX, bi) && bi.return_count >= 1) {
                        bone_idx = static_cast<int32_t>(bi.returns[0] & 0xFFFFFFFFULL);
                    }
                    if (bone_idx >= 0) {
                        // Step 1 of VISE body_prop.luau calibration: pin at bone origin with ZERO radians so we can read exact bone axes!
                        it->attached_bone_idx = bone_idx;
                        it->bone_calibrated = false;
                        vise_native_ctx_v1 at{};
                        at.arg_count = 14;
                        at.args[0] = ent.lo; at.args[1] = ent.hi;
                        at.args[2] = it->attached_ped.lo; at.args[3] = it->attached_ped.hi;
                        at.args[4] = static_cast<uint64_t>(static_cast<uint32_t>(bone_idx));
                        at.args[5] = pack_xy_sw(0.0f, 0.0f);
                        at.args[6] = f32_to_cell_sw(0.0f);
                        at.args[7] = pack_xy_sw(0.0f, 0.0f); // RADIANS! (NEVER degrees!)
                        at.args[8] = f32_to_cell_sw(0.0f);
                        at.args[9] = 0; at.args[10] = 0; at.args[11] = 0; at.args[12] = 0;
                        at.args[13] = 2; // rotOrder = 2 (axes 2-1-3 in radians, proven by VISE body_prop.test.luau!)
                        invoke_native_checked(vise_natives_1021::ENTITY_ATTACH_TO_ENTITY, at);
                    }
                } else {
                    // Dropped world bag: place cleanly on ground + emerald highlight so player spots it!
                    vise_native_ctx_v1 pg{};
                    pg.arg_count = 4;
                    pg.args[0] = ent.lo; pg.args[1] = ent.hi;
                    pg.args[2] = 0; pg.args[3] = 0;
                    invoke_native_checked(vise_natives_1021::OBJ_PLACE_ON_GROUND, pg);

                    vise_native_ctx_v1 frz{};
                    frz.arg_count = 3;
                    frz.args[0] = ent.lo; frz.args[1] = ent.hi;
                    frz.args[2] = 1;
                    invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);

                    vise_native_ctx_v1 hl{};
                    hl.arg_count = 5;
                    hl.args[0] = ent.lo; hl.args[1] = ent.hi;
                    hl.args[2] = 1;
                    hl.args[3] = pack_xy_sw(0.28f, 0.96f);
                    hl.args[4] = f32_to_cell_sw(0.55f);
                    invoke_native_checked(vise_natives_1021::GRAPHICS_SET_HIGHLIGHT_ENT, hl);
                }
            } else if (state == 3 || it->elapsed_sec >= 8.0) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->spawn_req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                it = bag_props_.erase(it);
                continue;
            }
        } else if (it->attached_to_hero && !it->bone_calibrated && it->obj.valid() &&
                   native_does_entity_exist(it->obj) && native_does_entity_exist(it->attached_ped)) {
            // Step 2 of VISE body_prop.luau calibration: measure actual bone frame B vs ped frame P & solve exact radian Euler!
            auto get_off = [&](EntityGuid e, float ox, float oy, float oz, Vec3f& out) -> bool {
                vise_native_ctx_v1 c{};
                c.arg_count = 4;
                c.args[0] = e.lo; c.args[1] = e.hi;
                c.args[2] = pack_xy_sw(ox, oy);
                c.args[3] = f32_to_cell_sw(oz);
                if (!invoke_native_checked(vise_natives_1021::ENTITY_GET_OFFSET_IN_WORLD_COORDS, c) || c.return_count < 2) return false;
                uint32_t x0 = static_cast<uint32_t>(c.returns[0] & 0xFFFFFFFFULL);
                uint32_t y0 = static_cast<uint32_t>((c.returns[0] >> 32u) & 0xFFFFFFFFULL);
                uint32_t z0 = static_cast<uint32_t>(c.returns[1] & 0xFFFFFFFFULL);
                std::memcpy(&out.x, &x0, 4); std::memcpy(&out.y, &y0, 4); std::memcpy(&out.z, &z0, 4);
                return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
            };
            Vec3f bo{}, bx{}, by{}, bz{}, po{}, pxv{}, pyv{}, pzv{};
            if (get_off(it->obj, 0, 0, 0, bo) && get_off(it->obj, 1, 0, 0, bx) &&
                get_off(it->obj, 0, 1, 0, by) && get_off(it->obj, 0, 0, 1, bz) &&
                get_off(it->attached_ped, 0, 0, 0, po) && get_off(it->attached_ped, 1, 0, 0, pxv) &&
                get_off(it->attached_ped, 0, 1, 0, pyv) && get_off(it->attached_ped, 0, 0, 1, pzv)) {
                auto sub = [](Vec3f a, Vec3f b) -> Vec3f { return {a.x - b.x, a.y - b.y, a.z - b.z}; };
                auto dot = [](Vec3f a, Vec3f b) -> float { return a.x * b.x + a.y * b.y + a.z * b.z; };
                const Vec3f B[3] = {sub(bx, bo), sub(by, bo), sub(bz, bo)};
                const Vec3f P[3] = {sub(pxv, po), sub(pyv, po), sub(pzv, po)};

                // Desired backpack center in PED's own frame: 0.0m right, -0.17m behind back, +0.26m up from ped origin!
                const Vec3f target_w{
                    po.x + P[1].x * (-0.17f) + P[2].x * 0.26f,
                    po.y + P[1].y * (-0.17f) + P[2].y * 0.26f,
                    po.z + P[1].z * (-0.17f) + P[2].z * 0.26f,
                };
                const Vec3f diff = sub(target_w, bo);
                const float pos_b[3] = {dot(B[0], diff), dot(B[1], diff), dot(B[2], diff)};

                // Relative rotation matrix M = B^T * P (aligns backpack upright to ped's back!)
                float M[3][3]{};
                for (int r = 0; r < 3; ++r) {
                    for (int c = 0; c < 3; ++c) {
                        M[r][c] = dot(B[r], P[c]);
                    }
                }
                // Extract radians for rotOrder = 2 (Ry(ry) * Rx(rx) * Rz(rz), proven by VISE body_prop.test.luau!):
                // M[1][2] = -sin(rx); M[0][2] = sin(ry)*cos(rx); M[2][2] = cos(ry)*cos(rx);
                // M[1][0] = cos(rx)*sin(rz); M[1][1] = cos(rx)*cos(rz).
                const float rx = std::asin(std::clamp(-M[1][2], -1.0f, 1.0f));
                const float ry = std::atan2(M[0][2], M[2][2]);
                const float rz = std::atan2(M[1][0], M[1][1]);

                vise_native_ctx_v1 at{};
                at.arg_count = 14;
                at.args[0] = it->obj.lo; at.args[1] = it->obj.hi;
                at.args[2] = it->attached_ped.lo; at.args[3] = it->attached_ped.hi;
                at.args[4] = static_cast<uint64_t>(static_cast<uint32_t>(it->attached_bone_idx));
                at.args[5] = pack_xy_sw(pos_b[0], pos_b[1]);
                at.args[6] = f32_to_cell_sw(pos_b[2]);
                at.args[7] = pack_xy_sw(rx, ry);
                at.args[8] = f32_to_cell_sw(rz);
                at.args[9] = 0; at.args[10] = 0; at.args[11] = 0; at.args[12] = 0;
                at.args[13] = 2;
                invoke_native_checked(vise_natives_1021::ENTITY_ATTACH_TO_ENTITY, at);
                it->bone_calibrated = true;
            }
        }
        ++it;
    }

    // 4. Sync 3D Bag props with InventoryEngine every 1.0s (or immediately after drop/pickup/swap)
    inv_bag_sync_accum_sec_ += dt_seconds;
    if (inv_bag_sync_accum_sec_ < 1.0 || in_world_elapsed_sec_ < 3.0) return;
    inv_bag_sync_accum_sec_ = 0.0;

    const uint32_t equipped_id = inventory_engine_.equipped_bag_id(active_hero);
    const bool in_veh = native_is_ped_in_any_vehicle(player_ped);

    // Remove props whose container changed state/hero, setting toggled off, moved far (> 70m), or player entered car
    for (auto it = bag_props_.begin(); it != bag_props_.end();) {
        const InventoryContainer* c = inventory_engine_.find_container(it->container_id);
        bool keep = (c != nullptr);
        if (keep && it->attached_to_hero) {
            keep = (show_3d_backpack_ && !in_veh && it->container_id == equipped_id && it->attached_ped == player_ped);
        } else if (keep && !it->attached_to_hero) {
            const float d = ZombieOutbreakEngine::distance_3d(
                ppos, {static_cast<float>(c->world_x), static_cast<float>(c->world_y), static_cast<float>(c->world_z)});
            keep = (c->location == ContainerLocation::DroppedInWorld && d <= 70.0f);
        }
        if (keep && it->spawn_req_id == 0 && !native_does_entity_exist(it->obj)) {
            keep = false;
        }
        if (!keep) {
            if (it->spawn_req_id != 0) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->spawn_req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            }
            if (it->obj.valid() && native_does_entity_exist(it->obj)) {
                if (it->attached_to_hero) {
                    vise_native_ctx_v1 det{};
                    det.arg_count = 4;
                    det.args[0] = it->obj.lo; det.args[1] = it->obj.hi;
                    det.args[2] = 1; det.args[3] = 0;
                    invoke_native_checked(vise_natives_1021::ENTITY_DETACH_ENTITY, det);
                }
                delete_owned_object_safe(it->obj);
            }
            it = bag_props_.erase(it);
        } else {
            ++it;
        }
    }

    auto has_prop_for = [&](uint32_t cid) {
        for (const auto& bp : bag_props_) {
            if (bp.container_id == cid) return true;
        }
        return false;
    };

    auto spawn_bag_prop = [&](const InventoryContainer& c, bool attach_hero, float sx, float sy, float sz) {
        if (bag_props_.size() >= 6u) return; // RE #S pool safety cap
        const uint64_t model64 = bag_tier_to_model64(c.bag_tier);
        vise_native_ctx_v1 rm{};
        rm.arg_count = 2;
        rm.args[0] = model64;
        rm.args[1] = 0;
        invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

        vise_native_ctx_v1 co{};
        co.arg_count = 4;
        co.args[0] = model64;
        co.args[1] = pack_xy_sw(sx, sy);
        co.args[2] = f32_to_cell_sw(sz);
        co.args[3] = 0;
        if (invoke_native_checked(vise_natives_1021::VISE_CREATE_OBJECT_TRACKED, co) && co.return_count >= 1) {
            const uint32_t req_id = static_cast<uint32_t>(co.returns[0] & 0xFFFFFFFFULL);
            if (req_id != 0u) {
                WorldBagProp bp{};
                bp.container_id = c.id;
                bp.spawn_req_id = req_id;
                bp.attached_to_hero = attach_hero;
                bp.attached_ped = attach_hero ? player_ped : EntityGuid{};
                bp.tier = c.bag_tier;
                bag_props_.push_back(bp);
            }
        }
    };

    // RE-06 [PROVEN]: Check if hero ALREADY wears a native story-mode MetaPed bag layer!
    // Never attach a fallback 3D prop on top of a native MetaPed bag!
    const bool has_native_bag = hero_has_metaped_bag(player_ped);
    if (!metaped_bag_logged_) {
        metaped_bag_logged_ = true;
        write_adapter_log(std::string("RE-06 MetaPed native bag check on hero: ") +
                          (has_native_bag ? "WEARING NATIVE BAG" : "NONE (prop fallback OFF by default)"));
    }

    // Ensure active hero's equipped bag is visible ONLY if explicitly toggled ON and hero has no native MetaPed bag!
    if (show_3d_backpack_ && !has_native_bag && !in_veh && equipped_id != 0 && !has_prop_for(equipped_id)) {
        if (const auto* eq = inventory_engine_.find_container(equipped_id)) {
            spawn_bag_prop(*eq, true, px, py, pz + 0.5f);
        }
    }

    // Ensure nearby dropped bags (<= 50m) are materialized as 3D objects on the ground!
    for (const auto& c : inventory_engine_.containers()) {
        if (c.location != ContainerLocation::DroppedInWorld || !c.is_bag()) continue;
        if (has_prop_for(c.id)) continue;
        const float bx = static_cast<float>(c.world_x);
        const float by = static_cast<float>(c.world_y);
        const float bz = static_cast<float>(c.world_z);
        if (ZombieOutbreakEngine::distance_3d(ppos, {bx, by, bz}) <= 50.0f) {
            spawn_bag_prop(c, false, bx, by, bz);
        }
    }
}

bool ViseGameAdapter::begin_build_ghost_preview(const EntityGuid& player_ped, HeroId active_hero, int recipe_idx, std::string& msg_out) {
    if (recipe_idx < 0 || recipe_idx >= static_cast<int>(kBuildRecipes.size())) return false;
    if (native_is_ped_in_any_vehicle(player_ped)) {
        msg_out = "Выйдите из машины, чтобы строить!";
        return false;
    }
    const auto& rec = kBuildRecipes[static_cast<size_t>(recipe_idx)];
    const int wood = inventory_engine_.count_item_for_hero(active_hero, ItemType::WoodScrap);
    const int metal = inventory_engine_.count_item_for_hero(active_hero, ItemType::MetalScrap);
    if (wood < rec.wood_cost || metal < rec.metal_cost) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "Не хватает материалов для «%s» (%d дер., %d мет.)",
                      rec.title_ru, rec.wood_cost, rec.metal_cost);
        msg_out = buf;
        return false;
    }

    cancel_build_ghost_preview(true);

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;
    const float hdg = native_get_entity_heading_rad(player_ped);
    const float bx = px - std::sin(hdg) * 2.75f;
    const float by = py + std::cos(hdg) * 2.75f;
    float bz = pz;

    vise_native_ctx_v1 rm{};
    rm.arg_count = 2;
    rm.args[0] = rec.model64; rm.args[1] = 0;
    invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

    vise_native_ctx_v1 co{};
    co.arg_count = 4;
    co.args[0] = rec.model64;
    co.args[1] = pack_xy_sw(bx, by);
    co.args[2] = f32_to_cell_sw(bz);
    co.args[3] = 0;
    if (!invoke_native_checked(vise_natives_1021::VISE_CREATE_OBJECT_TRACKED, co) || co.return_count < 1) {
        return false;
    }
    const uint32_t req_id = static_cast<uint32_t>(co.returns[0] & 0xFFFFFFFFULL);
    if (req_id == 0u) return false;

    build_ghost_.active = true;
    build_ghost_.recipe_idx = recipe_idx;
    build_ghost_.spawn_req_id = req_id;
    build_ghost_.obj = {};
    build_ghost_.yaw_offset_rad = 0.0f;
    build_ghost_.pos = {bx, by, bz};
    build_ghost_.heading_rad = hdg;
    build_ghost_.elapsed_sec = 0.0;
    play_ui_notification_sound();
    return true;
}

void ViseGameAdapter::tick_build_ghost_preview(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds) {
    (void)active_hero;
    if (!build_ghost_.active || !natives_capable_) return;
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped) || native_is_ped_in_any_vehicle(player_ped)) {
        cancel_build_ghost_preview(true);
        return;
    }

    if (build_ghost_.spawn_req_id != 0u) {
        build_ghost_.elapsed_sec += dt_seconds;
        vise_native_ctx_v1 res{};
        res.arg_count = 1;
        res.args[0] = build_ghost_.spawn_req_id;
        int32_t state = 0;
        EntityGuid ent{};
        if (invoke_native_checked(vise_natives_1021::VISE_CREATE_RESULT, res) && res.return_count >= 1) {
            state = static_cast<int32_t>(res.returns[0] & 0xFFFFFFFFULL);
            if (res.return_count >= 3) { ent.lo = res.returns[1]; ent.hi = res.returns[2]; }
        }
        if (state == 2 && ent.valid() && native_does_entity_exist(ent)) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1; rel.args[0] = build_ghost_.spawn_req_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            build_ghost_.spawn_req_id = 0;
            build_ghost_.obj = ent;

            // Make ghost semi-transparent, frozen, collision-free + emerald outline so player sees exact placement!
            vise_native_ctx_v1 col{};
            col.arg_count = 5;
            col.args[0] = ent.lo; col.args[1] = ent.hi; col.args[2] = 0; col.args[3] = 0; col.args[4] = 0;
            invoke_native_checked(vise_natives_1021::ENTITY_SET_COLLISION, col);

            vise_native_ctx_v1 frz{};
            frz.arg_count = 3;
            frz.args[0] = ent.lo; frz.args[1] = ent.hi; frz.args[2] = 1;
            invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);

            vise_native_ctx_v1 al{};
            al.arg_count = 4;
            al.args[0] = ent.lo; al.args[1] = ent.hi; al.args[2] = 155u; al.args[3] = 0;
            invoke_native_checked(vise_natives_1021::SET_ENTITY_ALPHA, al);

            vise_native_ctx_v1 hl{};
            hl.arg_count = 5;
            hl.args[0] = ent.lo; hl.args[1] = ent.hi; hl.args[2] = 1;
            hl.args[3] = pack_xy_sw(0.28f, 0.96f); hl.args[4] = f32_to_cell_sw(0.55f);
            invoke_native_checked(vise_natives_1021::GRAPHICS_SET_HIGHLIGHT_ENT, hl);
        } else if (state == 3 || build_ghost_.elapsed_sec >= 8.0) {
            cancel_build_ghost_preview(true);
            return;
        } else {
            return;
        }
    }

    if (!build_ghost_.obj.valid() || !native_does_entity_exist(build_ghost_.obj)) {
        cancel_build_ghost_preview(true);
        return;
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const float hdg = native_get_entity_heading_rad(player_ped);
    const float gx = px - std::sin(hdg) * 2.75f;
    const float gy = py + std::cos(hdg) * 2.75f;
    float gz = pz;
    {
        float out_z = pz;
        alignas(16) float norm[4]{};
        vise_native_ctx_v1 gr{};
        gr.arg_count = 4;
        gr.args[0] = pack_xy_sw(gx, gy);
        gr.args[1] = pack_xy_sw(pz + 2.5f, 0.0f);
        gr.args[2] = reinterpret_cast<uint64_t>(&out_z);
        gr.args[3] = reinterpret_cast<uint64_t>(norm);
        if (invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, gr) &&
            gr.return_count >= 1 && (gr.returns[0] & 0xFFULL) != 0 &&
            std::isfinite(out_z) && std::fabs(out_z - pz) < 6.0f) {
            gz = out_z;
        }
    }

    const float final_hdg = hdg + build_ghost_.yaw_offset_rad;
    build_ghost_.pos = {gx, gy, gz};
    build_ghost_.heading_rad = final_hdg;

    vise_native_ctx_v1 tp{};
    tp.arg_count = 8;
    tp.args[0] = build_ghost_.obj.lo; tp.args[1] = build_ghost_.obj.hi;
    tp.args[2] = pack_xy_sw(gx, gy);
    tp.args[3] = pack_xy_sw(gz, 0.0f);
    tp.args[4] = f32_to_cell_sw(final_hdg);
    tp.args[5] = 0; tp.args[6] = 0; tp.args[7] = f32_to_cell_sw(0.0f);
    invoke_native_checked(vise_natives_1021::SET_ENTITY_COORDS_HEADING_NO_OFF, tp);

    vise_native_ctx_v1 pg{};
    pg.arg_count = 4;
    pg.args[0] = build_ghost_.obj.lo; pg.args[1] = build_ghost_.obj.hi; pg.args[2] = 0; pg.args[3] = 0;
    invoke_native_checked(vise_natives_1021::OBJ_PLACE_ON_GROUND, pg);
}

bool ViseGameAdapter::confirm_build_ghost_preview(HeroId active_hero) {
    if (!build_ghost_.active || !build_ghost_.obj.valid() || !native_does_entity_exist(build_ghost_.obj)) {
        cancel_build_ghost_preview(true);
        return false;
    }
    const int ri = build_ghost_.recipe_idx;
    if (ri < 0 || ri >= static_cast<int>(kBuildRecipes.size())) {
        cancel_build_ghost_preview(true);
        return false;
    }
    const auto& rec = kBuildRecipes[static_cast<size_t>(ri)];
    if (!inventory_engine_.spend_hero_materials(active_hero, rec.wood_cost, rec.metal_cost)) {
        show_native_hud_toast("Строительство", "Не хватает материалов", 2.8f);
        cancel_build_ghost_preview(true);
        return false;
    }

    if (owned_barricades_.size() >= 10u) {
        stop_ptfx_safe(owned_barricades_.front().ptfx_handle);
        remove_barricade_navmesh_safe(owned_barricades_.front().navmesh_handle);
        delete_owned_object_safe(owned_barricades_.front().obj);
        owned_barricades_.erase(owned_barricades_.begin());
    }

    const EntityGuid obj = build_ghost_.obj;
    const Vec3f bpos = build_ghost_.pos;

    // Solidify: full alpha, real collision, clear preview highlight, add navmesh block & fire PTFX!
    vise_native_ctx_v1 ra{};
    ra.arg_count = 2; ra.args[0] = obj.lo; ra.args[1] = obj.hi;
    invoke_native_checked(vise_natives_1021::RESET_ENTITY_ALPHA, ra);

    vise_native_ctx_v1 col{};
    col.arg_count = 5;
    col.args[0] = obj.lo; col.args[1] = obj.hi; col.args[2] = 1; col.args[3] = 1; col.args[4] = 0;
    invoke_native_checked(vise_natives_1021::ENTITY_SET_COLLISION, col);

    vise_native_ctx_v1 hl{};
    hl.arg_count = 5;
    hl.args[0] = obj.lo; hl.args[1] = obj.hi; hl.args[2] = 0;
    hl.args[3] = pack_xy_sw(0.0f, 0.0f); hl.args[4] = f32_to_cell_sw(0.0f);
    invoke_native_checked(vise_natives_1021::GRAPHICS_SET_HIGHLIGHT_ENT, hl);

    uint32_t nav_h = 0xFFFFFFFFu;
    vise_native_ctx_v1 nav{};
    nav.arg_count = 7;
    nav.args[0] = pack_xy_sw(bpos.x, bpos.y);
    nav.args[1] = f32_to_cell_sw(bpos.z);
    nav.args[2] = pack_xy_sw(2.6f, 1.2f);
    nav.args[3] = f32_to_cell_sw(1.8f);
    nav.args[4] = f32_to_cell_sw(build_ghost_.heading_rad);
    nav.args[5] = 0;
    nav.args[6] = 7u;
    if (invoke_native_checked(vise_natives_1021::PATH_ADD_NAVMESH_BLOCKING_OBJECT, nav) && nav.return_count >= 1) {
        nav_h = static_cast<uint32_t>(nav.returns[0] & 0xFFFFFFFFULL);
    }

    int32_t fx_h = 0;
    if (rec.emits_fire && ptfx_core_requested_) {
        vise_native_ctx_v1 use{};
        use.arg_count = 1; use.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
        invoke_native_checked(vise_natives_1021::GRAPHICS_USE_PTFX_ASSET, use);

        vise_native_ctx_v1 pfx{};
        pfx.arg_count = 11;
        pfx.args[0] = vise_natives_1021::PTFX_FX_FIRE_BONFIRE;
        pfx.args[1] = pack_xy_sw(bpos.x, bpos.y);
        pfx.args[2] = f32_to_cell_sw(bpos.z + 0.85f);
        pfx.args[3] = pack_xy_sw(0.0f, 0.0f);
        pfx.args[4] = f32_to_cell_sw(0.0f);
        pfx.args[5] = f32_to_cell_sw(0.85f);
        pfx.args[6] = 0; pfx.args[7] = 0; pfx.args[8] = 0; pfx.args[9] = 0; pfx.args[10] = 0;
        if (invoke_native_checked(vise_natives_1021::GRAPHICS_START_PTFX_LOOPED_COORD, pfx) && pfx.return_count >= 1) {
            fx_h = static_cast<int32_t>(pfx.returns[0] & 0xFFFFFFFFULL);
        }
    }

    owned_barricades_.push_back({obj, bpos, nav_h, rec.emits_fire, rec.emits_light, fx_h});
    build_ghost_ = {};
    play_ui_notification_sound();
    show_native_hud_toast("Установлено", rec.title_ru, 2.6f);
    return true;
}

void ViseGameAdapter::cancel_build_ghost_preview(bool silent) {
    if (build_ghost_.spawn_req_id != 0u && natives_capable_) {
        vise_native_ctx_v1 rel{};
        rel.arg_count = 1; rel.args[0] = build_ghost_.spawn_req_id;
        invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
    }
    if (build_ghost_.obj.valid() && natives_capable_) {
        delete_owned_object_safe(build_ghost_.obj);
    }
    const bool was_active = build_ghost_.active;
    build_ghost_ = {};
    if (was_active && !silent) {
        show_native_hud_toast("Строительство", "Установка отменена", 2.0f);
    }
}

} // namespace zm
