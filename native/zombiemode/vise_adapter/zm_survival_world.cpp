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

// Verified 1.0.2.1 buildable safehouse barricade MM3-64 hashes (RE Report #D [PROVEN])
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
    close_active_vehicle_trunk();
    reset_safehouse_systems();
    if (notif_soundbank_idx_ >= 0 && natives_capable_) {
        vise_native_ctx_v1 cl{};
        cl.arg_count = 1;
        cl.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(notif_soundbank_idx_));
        invoke_native_checked(vise_natives_1021::AUDIO_SOUNDBANK_CLEANUP, cl);
        notif_soundbank_idx_ = -1;
    }
    inventory_open_ = false;
    inv_container_cursor_ = 0;
    inv_item_cursor_ = 0;
    inv_status_msg_.clear();
    inv_partner_nearby_ = false;
    inv_near_safehouse_ = false;
    inv_bag_sync_accum_sec_ = 1.0;
    prev_consume_hp_ = -1;
    wreck_loot_counter_ = 0;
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
    if (!best) return;

    best->looted = true;
    // Pop open the trunk visually (door 5 = Boot/Trunk, RE #I [PROVEN])
    vise_native_ctx_v1 op{};
    op.arg_count = 5;
    op.args[0] = best->veh.lo;
    op.args[1] = best->veh.hi;
    op.args[2] = 5;
    op.args[3] = 1;
    op.args[4] = 0;
    invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_OPEN, op);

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
    // TASK-01 economy bridge: scavenge wood & metal scrap for Jason's House fortification (Tier 0 -> 3)!
    add_safehouse_scavenged_materials(2, 1, ((lroll % 3) == 0) ? 1 : 0, best->is_emergency ? 1 : 0);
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

    std::string loot_msg = std::string("Обыск [I]: +") + InventoryEngine::item_spec(food_drop).name_ru + ", +канистра, +2 дер./+1 мет.";
    if (added_ammo) loot_msg += ", +24 патр.";
    if (added_armour) loot_msg += ", +броня (6 зон)";
    if (spawned_bag) loot_msg += ", рядом 3D-сумка [E]!";
    play_ui_notification_sound();
    show_zombie_subtitle(loot_msg, 3800);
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

    // Cap at 6 active barricades (recycle oldest safely including its RE #T navmesh blocker!)
    if (owned_barricades_.size() >= 6u) {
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

                owned_wrecks_.push_back({ent, {vx, vy, vz}, false, is_emerg, fx_h});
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

                owned_barricades_.push_back({ent, {bx, by, bz}, nav_h});
                show_zombie_subtitle("Баррикада установлена (" + std::to_string(owned_barricades_.size()) + "/6)", 2400);
                write_adapter_log("3D Barricade placed OK (total=" + std::to_string(owned_barricades_.size()) +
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

    // 5. v0.2.0 Container Inventory, 3D Physical Bags & Interruptible Food tick (RE #N, R03, R04)
    tick_inventory_and_bags(player_ped, active_hero, dt_seconds);

    // 6. TASK-01 Jason's House 3-Tier Fortification tick (30 props, generator, night dynamic lights!)
    tick_safehouse_systems(player_ped, dt_seconds);
    if (interact_prompt_text_.empty()) {
        const std::string shp = safehouse_interact_prompt();
        if (!shp.empty()) {
            interact_prompt_text_ = shp;
        }
    }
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
    if (natives_capable_ && active_trunk_veh_.valid() && native_does_entity_exist(active_trunk_veh_)) {
        // RE Report #Q [PROVEN]: VEHICLE::SET_VEHICLE_DOOR_SHUT(veh, 5=Boot, instant=false) (4 cells)
        vise_native_ctx_v1 sh{};
        sh.arg_count = 4;
        sh.args[0] = active_trunk_veh_.lo;
        sh.args[1] = active_trunk_veh_.hi;
        sh.args[2] = 5; // Boot/Cargo door index 5 [PROVEN]
        sh.args[3] = 0; // smooth close
        invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_SHUT, sh);
    }
    active_trunk_veh_ = {};
    active_trunk_container_id_ = 0;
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

void ViseGameAdapter::handle_inventory_input(UiInput ev) {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    if (ev == UiInput::ToggleInventory) {
        inventory_open_ = !inventory_open_;
        if (inventory_open_) {
            test_panel_open_ = false;
            inv_status_msg_.clear();
            close_active_vehicle_trunk();

            // RE Report #Q [PROVEN]: If standing next to a vehicle with Boot (door 5), pop trunk open & expose it in [I]!
            if (!native_is_ped_in_any_vehicle(player_ped)) {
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
                        EntityGuid best_veh{};
                        float best_d = 4.5f;
                        for (int i = 0; i < cnt; ++i) {
                            const EntityGuid cand{pairs[i * 2 + 0], pairs[i * 2 + 1]};
                            if (!cand.valid() || !native_does_entity_exist(cand)) continue;
                            vise_native_ctx_v1 hd{};
                            hd.arg_count = 3;
                            hd.args[0] = cand.lo; hd.args[1] = cand.hi; hd.args[2] = 5; // door 5 = Boot!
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
                        if (best_veh.valid()) {
                            int vclass = 1;
                            vise_native_ctx_v1 vc{};
                            vc.arg_count = 2;
                            vc.args[0] = best_veh.lo; vc.args[1] = best_veh.hi;
                            if (invoke_native_checked(vise_natives_1021::VEH_GET_VEHICLE_CLASS, vc) && vc.return_count >= 1) {
                                vclass = static_cast<int>(vc.returns[0] & 0xFFULL);
                            }
                            const int slots = std::max(3, InventoryEngine::trunk_slots_for_vehicle_class(vclass));
                            const uint64_t vkey = best_veh.lo ^ (best_veh.hi * 0x9E3779B97F4A7C15ULL);
                            active_trunk_container_id_ = inventory_engine_.get_or_create_vehicle_trunk(vkey, slots, "Багажник авто");
                            active_trunk_veh_ = best_veh;

                            vise_native_ctx_v1 op{};
                            op.arg_count = 5;
                            op.args[0] = best_veh.lo; op.args[1] = best_veh.hi;
                            op.args[2] = 5; // Boot
                            op.args[3] = 0; // loose=false
                            op.args[4] = 0; // instant=false
                            invoke_native_checked(vise_natives_1021::VEH_SET_DOOR_OPEN, op);
                            inv_status_msg_ = "Багажник открыт (" + std::to_string(slots) + " слотов) — переключайтесь [← / →]";
                        }
                    }
                }
            }
        } else {
            close_active_vehicle_trunk();
        }
        return;
    }
    if (!inventory_open_) return;

    if (ev == UiInput::Back) {
        inventory_open_ = false;
        close_active_vehicle_trunk();
        return;
    }

    const auto cids = inventory_engine_.accessible_containers_for_hero(active_hero, inv_near_safehouse_, active_trunk_container_id_);
    if (cids.empty()) return;
    inv_container_cursor_ = std::clamp(inv_container_cursor_, 0, static_cast<int>(cids.size()) - 1);
    const uint32_t cur_cid = cids[static_cast<size_t>(inv_container_cursor_)];
    const InventoryContainer* cur_c = inventory_engine_.find_container(cur_cid);
    const int item_count = cur_c ? static_cast<int>(cur_c->items.size()) : 0;
    if (item_count > 0) {
        inv_item_cursor_ = std::clamp(inv_item_cursor_, 0, item_count - 1);
    } else {
        inv_item_cursor_ = 0;
    }

    if (ev == UiInput::Left) {
        inv_container_cursor_ = (inv_container_cursor_ - 1 + static_cast<int>(cids.size())) % static_cast<int>(cids.size());
        inv_item_cursor_ = 0;
    } else if (ev == UiInput::Right) {
        inv_container_cursor_ = (inv_container_cursor_ + 1) % static_cast<int>(cids.size());
        inv_item_cursor_ = 0;
    } else if (ev == UiInput::Up && item_count > 0) {
        inv_item_cursor_ = (inv_item_cursor_ - 1 + item_count) % item_count;
    } else if (ev == UiInput::Down && item_count > 0) {
        inv_item_cursor_ = (inv_item_cursor_ + 1) % item_count;
    } else if (ev == UiInput::Accept && item_count > 0) {
        // R04: Start interruptible consumption (food / drink / bandage / medkit)!
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        native_get_entity_coords(player_ped, px, py, pz);
        const float cur_hp = static_cast<float>(native_get_entity_health(player_ped));
        const float max_hp = static_cast<float>(std::max(100, native_get_ped_max_health(player_ped)));
        const float cur_inf = zombie_engine_.hero_infection_pct(active_hero);
        std::string msg;
        const bool started = inventory_engine_.begin_consume(
            active_hero, cur_cid, static_cast<size_t>(inv_item_cursor_),
            cur_hp, max_hp, cur_inf, px, py, pz, &msg);
        inv_status_msg_ = msg;
        show_zombie_subtitle(msg, 3000);
        if (started) {
            inventory_open_ = false; // close UI so player sees hero eating/drinking in 3D!
            prev_consume_hp_ = native_get_entity_health(player_ped);
            if (!native_is_ped_in_any_vehicle(player_ped)) {
                const ItemSpec sp = InventoryEngine::item_spec(inventory_engine_.active_consumption().item_type);
                const uint32_t scen = sp.is_drink ? vise_natives_1021::SCEN_STAND_DRINK
                                                  : vise_natives_1021::SCEN_STAND_EAT_HANDHELDFOOD;
                const float hdg = native_get_entity_heading_rad(player_ped);
                vise_native_ctx_v1 sc{};
                sc.arg_count = 8;
                sc.args[0] = player_ped.lo; sc.args[1] = player_ped.hi;
                sc.args[2] = scen;
                sc.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int>(sp.consume_duration_sec * 1000.0)));
                sc.args[4] = 1; // playEnterAnim
                sc.args[5] = 0;
                sc.args[6] = f32_to_cell_sw(hdg);
                sc.args[7] = 0;
                invoke_native_checked(vise_natives_1021::TASK_START_SCENARIO_IN_PLACE_HASH, sc);
            }
        }
    } else if (ev == UiInput::InvTransfer && item_count > 0 && cids.size() >= 2u) {
        const uint32_t dst_cid = cids[static_cast<size_t>((inv_container_cursor_ + 1) % static_cast<int>(cids.size()))];
        std::string msg;
        inventory_engine_.transfer_one_item(cur_cid, static_cast<size_t>(inv_item_cursor_), dst_cid, &msg);
        inv_status_msg_ = msg;
    } else if (ev == UiInput::InvGivePartner && item_count > 0) {
        if (!inv_partner_nearby_) {
            inv_status_msg_ = "Напарник слишком далеко (подойдите ближе 4.5 м)";
        } else {
            std::string msg;
            inventory_engine_.transfer_one_to_partner(active_hero, cur_cid, static_cast<size_t>(inv_item_cursor_), &msg);
            inv_status_msg_ = msg;
        }
    } else if (ev == UiInput::InvDropBag) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (native_get_entity_coords(player_ped, px, py, pz)) {
            const float hdg = native_get_entity_heading_rad(player_ped);
            const double dx = static_cast<double>(px - std::sin(hdg) * 0.95f);
            const double dy = static_cast<double>(py + std::cos(hdg) * 0.95f);
            uint32_t dropped_id = 0;
            std::string msg;
            if (inventory_engine_.drop_equipped_bag(active_hero, dx, dy, static_cast<double>(pz), &dropped_id, &msg)) {
                inv_bag_sync_accum_sec_ = 2.0;
                inv_container_cursor_ = 0;
                inv_item_cursor_ = 0;
                inv_status_msg_ = msg;
                show_zombie_subtitle(msg, 3400);
                write_adapter_log("3D Bag dropped on ground: id=" + std::to_string(dropped_id));
            } else {
                inv_status_msg_ = msg;
            }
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

                    int32_t bone_idx = 0;
                    vise_native_ctx_v1 bi{};
                    bi.arg_count = 3;
                    bi.args[0] = it->attached_ped.lo; bi.args[1] = it->attached_ped.hi;
                    bi.args[2] = static_cast<uint64_t>(vise_natives_1021::BONE_TAG_SKEL_SPINE3);
                    if (invoke_native_checked(vise_natives_1021::PED_GET_BONE_INDEX, bi) && bi.return_count >= 1) {
                        bone_idx = static_cast<int32_t>(bi.returns[0] & 0xFFFFFFFFULL);
                    }

                    // RE Report #N [PROVEN]: ENTITY::ATTACH_ENTITY_TO_ENTITY (14 cells!)
                    vise_native_ctx_v1 at{};
                    at.arg_count = 14;
                    at.args[0] = ent.lo; at.args[1] = ent.hi;
                    at.args[2] = it->attached_ped.lo; at.args[3] = it->attached_ped.hi;
                    at.args[4] = static_cast<uint64_t>(static_cast<uint32_t>(bone_idx));
                    at.args[5] = pack_xy_sw(0.06f, -0.17f); // Spine3 back offset
                    at.args[6] = f32_to_cell_sw(0.0f);
                    at.args[7] = pack_xy_sw(0.0f, 90.0f);   // upright on back
                    at.args[8] = f32_to_cell_sw(180.0f);
                    at.args[9] = 0;  // p9
                    at.args[10] = 0; // useSoftPinning
                    at.args[11] = 0; // collision = false
                    at.args[12] = 0; // isPed = false
                    at.args[13] = 2; // rotOrder = 2
                    invoke_native_checked(vise_natives_1021::ENTITY_ATTACH_TO_ENTITY, at);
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
        }
        ++it;
    }

    // 4. Sync 3D Bag props with InventoryEngine every 1.0s (or immediately after drop/pickup/swap)
    inv_bag_sync_accum_sec_ += dt_seconds;
    if (inv_bag_sync_accum_sec_ < 1.0 || in_world_elapsed_sec_ < 3.0) return;
    inv_bag_sync_accum_sec_ = 0.0;

    const uint32_t equipped_id = inventory_engine_.equipped_bag_id(active_hero);
    const bool in_veh = native_is_ped_in_any_vehicle(player_ped);

    // Remove props whose container changed state/hero or moved far away (> 70m) or while player sits in car
    for (auto it = bag_props_.begin(); it != bag_props_.end();) {
        const InventoryContainer* c = inventory_engine_.find_container(it->container_id);
        bool keep = (c != nullptr);
        if (keep && it->attached_to_hero) {
            keep = (!in_veh && it->container_id == equipped_id && it->attached_ped == player_ped);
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

    // Ensure active hero's equipped bag is visible in 3D on their back when on foot!
    if (!in_veh && equipped_id != 0 && !has_prop_for(equipped_id)) {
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

} // namespace zm
