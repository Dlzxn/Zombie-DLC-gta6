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

inline uint64_t guid_key_sw(uint64_t lo, uint64_t hi) {
    return lo ^ (hi * 0x9E3779B97F4A7C15ULL);
}

// Verified 1.0.2.1 Day-1 Key Lento wreck car MM3-64 hashes (RE Report #D [PROVEN])
constexpr std::array<uint64_t, 6> kDay1WreckVehicles = {{
    0x72373068D9E0599EULL, // stanier
    0x81BDC927EE9C8D03ULL, // bison
    0x5003005B5D442414ULL, // bobcatxl
    0xFBE64412FD712CE6ULL, // speedo
    0x3B0670BEA7102573ULL, // ambulance
    0xE72C86983FEF4C16ULL, // lowline (police)
}};

// Verified 1.0.2.1 buildable safehouse barricade MM3-64 hashes (RE Report #D [PROVEN])
constexpr std::array<uint64_t, 3> kBarricadePropModels = {{
    0xF10876D7D991343BULL, // prop_am_trafficbarricade_01a
    0xE6C230A9527076A7ULL, // prop_am_crate_wood_01a
    0x594066C8AE7FEC66ULL, // prop_am_barrel_metal_01a
}};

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

bool seh_is_switch_flag_set(uint64_t image_base) {
    if (image_base < 0x10000ULL) return false;
    __try {
        return *reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_PLAYER_SWITCH_IN_PROGRESS)) != 0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_find_vehicle_by_key(uint64_t arr_ptr, uint64_t target_key, uint64_t* out_lo, uint64_t* out_hi) {
    if (arr_ptr < 0x10000ULL || target_key == 0 || !out_lo || !out_hi) return false;
    __try {
        const auto* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(arr_ptr));
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(base + 0x08u);
        const uint32_t cap = *reinterpret_cast<const uint32_t*>(base + 0x0Cu);
        const uint32_t esz = *reinterpret_cast<const uint32_t*>(base + 0x10u);
        if (esz != 0x10u || cap > 0x1000u || cnt > cap) return false;
        const uint32_t n = (cnt < 32u) ? cnt : 32u;
        for (uint32_t i = 0; i < n; ++i) {
            const auto* sl = reinterpret_cast<const uint64_t*>(base + 0x28u + static_cast<size_t>(i) * 0x10u);
            if (guid_key_sw(sl[0], sl[1]) == target_key) {
                *out_lo = sl[0];
                *out_hi = sl[1];
                return true;
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

void ViseGameAdapter::reset_survival_world_systems() {
    cleanup_day1_wrecks_and_barricades();
    companion_group_ = {};
    last_bound_partner_ = {};
    partner_guard_mode_ = false;
    partner_sync_accum_sec_ = 2.0;
    last_partner_veh_order_ms_ = 0;
    day1_wrecks_seeded_ = false;
    day1_tick_accum_sec_ = 0.0;
    interact_prompt_text_.clear();
    partner_status_text_.clear();
    if (infection_fx_active_ && natives_capable_) {
        vise_native_ctx_v1 clr{};
        invoke_native_checked(vise_natives_1021::CLEAR_TIMECYCLE_MODIFIER, clr);
        infection_fx_active_ = false;
    }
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
            delete_owned_vehicle_safe(w.veh);
        }
        for (auto& b : owned_barricades_) {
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
    if (seh_is_switch_flag_set(image_base_) || native_is_player_switch_in_progress()) {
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

    // Reward medkits + ammo for current weapon!
    const int med_gain = 1;
    zombie_engine_.add_medkits(med_gain);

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
                    sa.arg_count = 4;
                    sa.args[0] = player_ped.lo;
                    sa.args[1] = player_ped.hi;
                    sa.args[2] = ammo_type;
                    sa.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(std::min(999, cur_ammo + 24)));
                    invoke_native_checked(vise_natives_1021::WEAPON_SET_PED_AMMO_BY_TYPE, sa);
                    added_ammo = true;
                }
            }
        }
    }

    show_zombie_subtitle(
        added_ammo
            ? "Обыск машины: найдена +1 аптечка и +24 патрона! (Аптечек: " + std::to_string(zombie_engine_.medkit_count()) + ")"
            : "Обыск машины: найдена +1 аптечка! (Всего: " + std::to_string(zombie_engine_.medkit_count()) + ")",
        3400);
    write_adapter_log("Day1 Wreck looted: +1 medkit" + std::string(added_ammo ? " +24 ammo" : ""));
}

void ViseGameAdapter::handle_place_barricade() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped) || native_is_ped_in_any_vehicle(player_ped)) {
        return;
    }

    // Cap at 6 active barricades (recycle oldest safely if full)
    if (owned_barricades_.size() >= 6u) {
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
    rm.arg_count = 1;
    rm.args[0] = model64;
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

    dump_clipsets_and_animdicts_once();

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

                // Hazard flashers on every second wrecked car for eerie Day-1 atmosphere!
                if ((it->variant_idx & 1) == 0) {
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
                owned_wrecks_.push_back({ent, {vx, vy, vz}, false});
                write_adapter_log("Day1 Wreck spawned & damaged OK (total=" + std::to_string(owned_wrecks_.size()) + ")");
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

                owned_barricades_.push_back({ent, it->target_pos});
                show_zombie_subtitle("Баррикада установлена (" + std::to_string(owned_barricades_.size()) + "/6)", 2400);
                write_adapter_log("3D Barricade placed OK (total=" + std::to_string(owned_barricades_.size()) + ")");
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
            if (!partner_guard_mode_ && native_is_ped_in_any_vehicle(player_ped) && !native_is_ped_in_any_vehicle(partner_ped)) {
                const uint64_t now_ms = GetTickCount64();
                if (now_ms - last_partner_veh_order_ms_ >= 4500u && last_player_veh_key_ != 0) {
                    // Find player's current car via GET_PED_NEARBY_VEHICLES
                    uint64_t out_ptr = 0;
                    vise_native_ctx_v1 gnv{};
                    gnv.arg_count = 3;
                    gnv.args[0] = player_ped.lo; gnv.args[1] = player_ped.hi;
                    gnv.args[2] = reinterpret_cast<uint64_t>(&out_ptr);
                    if (invoke_native_checked(vise_natives_1021::PED_GET_PED_NEARBY_VEHICLES, gnv) && out_ptr >= 0x10000ULL) {
                        uint64_t vlo = 0, vhi = 0;
                        if (seh_find_vehicle_by_key(out_ptr, last_player_veh_key_, &vlo, &vhi)) {
                            const EntityGuid found_veh{vlo, vhi};
                            if (found_veh.valid() && native_does_entity_exist(found_veh)) {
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
                }
            }

            partner_status_text_ = std::string(partner_name) + (partner_guard_mode_ ? ": Охрана [B]" : ": Рядом [B]");
        } else {
            partner_status_text_.clear();
        }
    }

    // 4. Day-1 Key Lento Road Wrecks (seed 4 abandoned lootable cars on real road nodes + update [E] prompt + cull >260m)
    day1_tick_accum_sec_ += dt_seconds;
    if (day1_tick_accum_sec_ >= 0.40) {
        day1_tick_accum_sec_ = 0.0;
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        if (!native_get_entity_coords(player_ped, px, py, pz)) return;
        const Vec3f ppos{px, py, pz};

        // Cull far owned wrecks (> 260m) safely using 1-cell aligned pointer delete!
        for (auto it = owned_wrecks_.begin(); it != owned_wrecks_.end();) {
            if (!native_does_entity_exist(it->veh)) {
                it = owned_wrecks_.erase(it);
                continue;
            }
            if (ZombieOutbreakEngine::distance_3d(ppos, it->pos) > 260.0f) {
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
                    rm.arg_count = 1;
                    rm.args[0] = model64;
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

        // Update contextual [E] Loot prompt when standing near an unlooted Day-1 wreck
        interact_prompt_text_.clear();
        if (!native_is_ped_in_any_vehicle(player_ped)) {
            for (auto& w : owned_wrecks_) {
                if (w.looted || !native_does_entity_exist(w.veh)) continue;
                if (ZombieOutbreakEngine::distance_3d(ppos, w.pos) <= 4.0f) {
                    interact_prompt_text_ = "[E] Обыскать брошенную машину (аптечка / патроны)";
                    break;
                }
            }
        }
    }
}

} // namespace zm
