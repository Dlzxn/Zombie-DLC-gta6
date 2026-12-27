#include "zm_vise_adapter.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace zm {

namespace {

// CRITICAL FOR RAGE9 / GTA VI 1.0.2.1:
// EntityGuid is 16 bytes {lo, hi}. In 1.0.2.1, `lo` is often a shared type/prefix word
// (e.g. 0xF6FCCC2C225BA07E across peds!), while `hi` carries the unique pool slot & generation.
// ALWAYS mix BOTH lo and hi into a collision-free 64-bit key (never key on `lo` alone!).
inline uint64_t entity_guid_key(uint64_t lo, uint64_t hi) {
    if (lo == 0 && hi == 0) return 0;
    uint64_t x = lo ^ (hi * 0x9E3779B97F4A7C15ULL) ^ (hi >> 23);
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x = x ^ (x >> 31);
    return x ? x : 1ULL;
}

inline uint64_t pack_f32_pair_zr(float a, float b) {
    uint32_t ua = 0, ub = 0;
    std::memcpy(&ua, &a, sizeof(ua));
    std::memcpy(&ub, &b, sizeof(ub));
    return static_cast<uint64_t>(ua) | (static_cast<uint64_t>(ub) << 32);
}

inline uint64_t f32_to_cell_zr(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return static_cast<uint64_t>(bits);
}

// Verified GTA VI 1.0.2.1 curated human MM3-64 ped models (from VISE v1.1.0 kPedQuickPicks + ped_catalog_data.hpp)
inline constexpr std::array<uint64_t, 6> kWalkerRunnerModels = {{
    0x903978ED51A7B94AULL, // s_m_x_aa_emt_00 (Paramedic / EMT)
    0x905A787467808668ULL, // s_m_x_vc_policedispatch_00 (Vice City Police)
    0xF9F15F93B83EE75DULL, // s_f_x_vb_policebeach_00 (Vice Beach Police Female)
    0xA5624D7F943BF2D0ULL, // s_m_x_aa_parkranger_00 (Park Ranger)
    0x49CBEA11ECC603FCULL, // s_m_x_vd_firefighteruniform_00 (Firefighter)
    0xE4E40736E366D491ULL, // a_m_y_kl_genpop_casual_mixed_mid_00 (Key Lento local)
}};
inline constexpr uint64_t kBruteModel = 0xE30935864A8FDB5AULL; // s_m_x_aa_armoredswat_00 (Armored SWAT Brute!)

// Binary-verified GTA VI 1.0.2.1 RagdollParams passed by pointer to PED::_REQUEST_RAGDOLL_FOR_PED (0x04BD49E0 -> 0x04BE4600)
struct alignas(16) RagdollParams1021 {
    uint32_t type_hash = vise_natives_1021::RAGDOLL_TYPE_RELAX; // +0x00
    int32_t  min_time_ms = 4500;                                // +0x04
    int32_t  max_time_ms = 7500;                                // +0x08
    int32_t  reserved[29]{};                                    // pad to 128B (16 cells) safely zeroed
};
static_assert(sizeof(RagdollParams1021) == 128u);

// Binary-verified GTA VI 1.0.2.1 packed 0x50-byte struct for TASK::TASK_GO_STRAIGHT_TO_COORD (0x044C5BE0 -> 0x044E7260)
#pragma pack(push, 4)
struct GoStraightToCoordParams1021 {
    float    x = 0.0f;                      // +0x00
    float    y = 0.0f;                      // +0x04
    float    z = 0.0f;                      // +0x08
    float    pad0 = 0.0f;                   // +0x0C
    float    move_blend_ratio = 1.5f;       // +0x10 (walk=1.0, run=2.0, sprint=3.0)
    int32_t  timeout_ms = -1;               // +0x14 (MUST be -1 or > 0; 0 silently aborts!)
    uint8_t  stop_at_end = 0;               // +0x18
    uint8_t  pad1[3]{};                     // +0x19..+0x1B
    float    distance_to_slide = 0.5f;      // +0x1C
    float    target_heading_rad = 40000.0f; // +0x20
    uint32_t look_at_ent_words[4]{};        // +0x24..+0x33
    uint8_t  pad2[12]{};                    // +0x34..+0x3F
    float    look_at_x = 0.0f;              // +0x40
    float    look_at_y = 0.0f;              // +0x44
    float    look_at_z = 0.0f;              // +0x48
    float    pad3 = 0.0f;                   // +0x4C
};
#pragma pack(pop)
static_assert(sizeof(GoStraightToCoordParams1021) == 0x50u);

// Verified GTA VI 1.0.2.1 ePedScriptConfigFlags
inline constexpr int32_t kPcfDontInfluenceWantedLevel  = 7;
inline constexpr int32_t kPcfDontReactFromExplosions   = 16;
inline constexpr int32_t kPcfDontReactFromFire         = 17;
inline constexpr int32_t kPcfDisableExplosionReactions = 59;
inline constexpr int32_t kPcfKeepTasksAfterCleanUp     = 180;
inline constexpr int32_t kPcfNoCriticalHits            = 209;
inline constexpr int32_t kPcfInfiniteStamina           = 540;
inline constexpr int32_t kPcfDisableTalk               = 634;

// Verified GTA VI 1.0.2.1 eCombatAttributes
inline constexpr int32_t kCaAlwaysFight                   = 7;
inline constexpr int32_t kCaAlwaysFlee                    = 8;
inline constexpr int32_t kCaCanCharge                     = 16;
inline constexpr int32_t kCaCanFightArmedPedsWhenNotArmed = 23;
inline constexpr int32_t kCaDisableBulletReactions        = 38;
inline constexpr int32_t kCaDisableFleeFromCombat         = 43;
inline constexpr int32_t kCaFleeInVehicle                 = 65;

// Verified GTA VI 1.0.2.1 eRagdollBlockingFlags
inline constexpr uint32_t kRbfBulletImpact = 0x000001u;
inline constexpr uint32_t kRbfMelee        = 0x000080u;

} // namespace

void ViseGameAdapter::reset_zombie_runtime_for_world(const std::optional<WorldSaveData>& snap) {
    // Release any tracked VISE spawn requests before clearing
    for (const auto& req : pending_zombie_spawns_) {
        if (req.request_id != 0 && natives_capable_) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = req.request_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
        }
    }
    pending_zombie_spawns_.clear();

    const uint64_t seed = GetTickCount64() ^ 0x5A4D3631ULL;
    zombie_engine_.reset(seed);
    if (snap.has_value()) {
        zombie_engine_.load_hero_state(snap->jason.infection_pct, snap->lucia.infection_pct, snap->medkits);
    } else {
        zombie_engine_.load_hero_state(0.0f, 0.0f, zombie_engine_.config().starting_medkits);
    }
    zombie_guid_map_.clear();
    last_task_order_ms_.clear();
    hostile_rel_groups_.clear();
    zombie_rel_group_ready_ = false;
    zombie_scan_accum_sec_ = 0.0;
    in_world_elapsed_sec_ = 0.0;
    ambient_outbreak_seeded_ = false;
    bite_flash_alpha_ = 0.0f;
    zombie_alert_text_.clear();
    zombie_alert_timer_sec_ = 0.0f;
    test_panel_open_ = false;
    test_panel_cursor_ = 0;
    last_pool_ped_count_ = 0;
    last_nearby_living_npcs_ = 0;
    write_adapter_log(
        "ZombieOutbreakEngine initialized: jason_inf=" + std::to_string(zombie_engine_.hero_infection_pct(HeroId::Jason)) +
        "% lucia_inf=" + std::to_string(zombie_engine_.hero_infection_pct(HeroId::Lucia)) +
        "% medkits=" + std::to_string(zombie_engine_.medkit_count()));
}

void ViseGameAdapter::show_zombie_subtitle(const std::string& utf8_text, int32_t duration_ms) {
    zombie_alert_text_ = utf8_text;
    zombie_alert_timer_sec_ = std::max(2.0f, static_cast<float>(duration_ms) / 1000.0f);
    if (!natives_capable_ || utf8_text.empty()) return;
    vise_native_ctx_v1 sub{};
    sub.arg_count = 2;
    sub.args[0] = reinterpret_cast<uint64_t>(utf8_text.c_str());
    sub.args[1] = static_cast<uint64_t>(static_cast<uint32_t>(duration_ms));
    invoke_native_checked(vise_natives_1021::VISE_SHOW_SUBTITLE, sub);
}

void ViseGameAdapter::ensure_zombie_relationship_group(uint32_t live_rel_hash) {
    if (!natives_capable_) return;
    if (!zombie_rel_group_ready_) {
        uint32_t out_hash = vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
        vise_native_ctx_v1 add{};
        add.arg_count = 2;
        add.args[0] = vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
        add.args[1] = reinterpret_cast<uint64_t>(&out_hash);
        if (invoke_native_checked(vise_natives_1021::PED_ADD_RELATIONSHIP_GROUP, add)) {
            zombie_rel_group_hash_ = (out_hash != 0) ? out_hash : vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
            zombie_rel_group_ready_ = true;

            vise_native_ctx_v1 self_rel{};
            self_rel.arg_count = 3;
            self_rel.args[0] = static_cast<uint64_t>(vise_natives_1021::ACQUAINTANCE_RESPECT);
            self_rel.args[1] = zombie_rel_group_hash_;
            self_rel.args[2] = zombie_rel_group_hash_;
            invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, self_rel);
            write_adapter_log("ZombieRelationshipGroup registered: hash=0x" +
                              ([](uint32_t v) { char b[16]{}; std::snprintf(b, sizeof(b), "%08X", v); return std::string(b); })(zombie_rel_group_hash_));
        }
    }

    if (!zombie_rel_group_ready_ || live_rel_hash == 0 || live_rel_hash == zombie_rel_group_hash_) {
        return;
    }
    if (hostile_rel_groups_.find(live_rel_hash) != hostile_rel_groups_.end()) {
        return;
    }
    hostile_rel_groups_.insert(live_rel_hash);

    vise_native_ctx_v1 h1{};
    h1.arg_count = 3;
    h1.args[0] = static_cast<uint64_t>(vise_natives_1021::ACQUAINTANCE_HATE);
    h1.args[1] = zombie_rel_group_hash_;
    h1.args[2] = live_rel_hash;
    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, h1);

    vise_native_ctx_v1 h2{};
    h2.arg_count = 3;
    h2.args[0] = static_cast<uint64_t>(vise_natives_1021::ACQUAINTANCE_HATE);
    h2.args[1] = live_rel_hash;
    h2.args[2] = zombie_rel_group_hash_;
    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, h2);
}

void ViseGameAdapter::trigger_ped_collapse_ragdoll(EntityGuid ped, int32_t min_ms, int32_t max_ms) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;
    // Clear any blocking flags & tasks so ragdoll collapse ALWAYS takes effect immediately!
    {
        vise_native_ctx_v1 crb{};
        crb.arg_count = 3;
        crb.args[0] = ped.lo;
        crb.args[1] = ped.hi;
        crb.args[2] = 0x1FFFFFu;
        invoke_native_checked(vise_natives_1021::PED_CLEAR_RAGDOLL_BLOCKING_FLAGS, crb);

        vise_native_ctx_v1 clr{};
        clr.arg_count = 4;
        clr.args[0] = ped.lo;
        clr.args[1] = ped.hi;
        clr.args[2] = 0;
        clr.args[3] = 0;
        invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
    }

    vise_native_ctx_v1 can_r{};
    can_r.arg_count = 3;
    can_r.args[0] = ped.lo;
    can_r.args[1] = ped.hi;
    can_r.args[2] = 1;
    invoke_native_checked(vise_natives_1021::PED_SET_PED_CAN_RAGDOLL, can_r);

    RagdollParams1021 params{};
    params.type_hash = vise_natives_1021::RAGDOLL_TYPE_RELAX;
    params.min_time_ms = std::clamp(min_ms, 2500, 12000);
    params.max_time_ms = std::clamp(max_ms, params.min_time_ms, 15000);

    vise_native_ctx_v1 req{};
    req.arg_count = 3;
    req.args[0] = ped.lo;
    req.args[1] = ped.hi;
    req.args[2] = reinterpret_cast<uint64_t>(&params);
    invoke_native_checked(vise_natives_1021::PED_REQUEST_RAGDOLL_FOR_PED, req);

    // Subtle downward stumble velocity so a standing ped visibly crumples to the pavement
    vise_native_ctx_v1 vel{};
    vel.arg_count = 4;
    vel.args[0] = ped.lo;
    vel.args[1] = ped.hi;
    vel.args[2] = pack_f32_pair_zr(0.4f, 0.4f);
    vel.args[3] = pack_f32_pair_zr(-1.8f, 0.0f);
    invoke_native_checked(vise_natives_1021::SET_ENTITY_VELOCITY, vel);
}

void ViseGameAdapter::play_ped_pain_groan(EntityGuid ped, int32_t pain_id) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;
    // Verified 1.0.2.1 PLAY_PAIN range is strictly 0..13 (cmp edx, 0xD at 0x04C0DA6F)
    const int32_t clamped_id = std::clamp(pain_id, 0, 13);
    vise_native_ctx_v1 p{};
    p.arg_count = 5;
    p.args[0] = ped.lo;
    p.args[1] = ped.hi;
    p.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(clamped_id));
    p.args[3] = f32_to_cell_zr(0.0f);
    p.args[4] = 0;
    invoke_native_checked(vise_natives_1021::AUDIO_PLAY_PAIN, p);
}

void ViseGameAdapter::apply_ped_bluing_visual(EntityGuid ped, float /*bluing_progress*/, int /*visual_stage*/) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;
    // NOTE: Do NOT call AUDIO::SET_PED_IS_DRUNK (0x04BF8F30 -> NULL+0xE48 crash)
    // and do NOT call ENTITY::_SET_LIQUID_TINT_INDEX_FOR_ENTITY (0x65813967860DE210 -> breaks entity visibility!).
    // Hook point ready for verified PED::APPLY_PED_DAMAGE_PACK hashes from RE Pass #2.
}

void ViseGameAdapter::configure_ped_as_zombie(EntityGuid ped, ZombieTier tier) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;

    // Never turn a player protagonist into an AI zombie!
    {
        vise_native_ctx_v1 is_pl{};
        is_pl.arg_count = 2;
        is_pl.args[0] = ped.lo;
        is_pl.args[1] = ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_IS_PED_A_PLAYER, is_pl) &&
            is_pl.return_count >= 1 && is_pl.returns[0] != 0) {
            return;
        }
    }

    const ZombieTierSpec spec = ZombieOutbreakEngine::tier_spec(tier);

    // Clear tasks so the newly turned zombie gets up cleanly off the ground
    {
        vise_native_ctx_v1 clr{};
        clr.arg_count = 4;
        clr.args[0] = ped.lo;
        clr.args[1] = ped.hi;
        clr.args[2] = 0;
        clr.args[3] = 0;
        invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
    }

    // Disarm firearms so zombies strictly bite/melee (carry classes 1, 2, 3)
    for (int32_t cat = 1; cat <= 3; ++cat) {
        vise_native_ctx_v1 rmw{};
        rmw.arg_count = 3;
        rmw.args[0] = ped.lo;
        rmw.args[1] = ped.hi;
        rmw.args[2] = static_cast<uint64_t>(cat);
        invoke_native_checked(vise_natives_1021::WEAPON_REMOVE_ALL_OF_CATEGORY, rmw);
    }

    // IMPORTANT (1.0.2.1 crash fix verified at +0x1A44954):
    // Do NOT call PED::SET_PED_MAX_HEALTH (0x04BD9830) or ENTITY::SET_ENTITY_HEALTH (0x03C13BE0) on ambient AI peds!
    // Some ambient/low-LOD peds lack ECS component 0x145049640, causing NULL+0x20 AV inside 0x141A44954 and locking g_NativeMutex.
    // Instead, tune zombie toughness safely via PCF_NoCriticalHits + DisableBulletReactions + ragdoll blocking flags below!
    {
        vise_native_ctx_v1 mr{};
        mr.arg_count = 3;
        mr.args[0] = ped.lo;
        mr.args[1] = ped.hi;
        mr.args[2] = f32_to_cell_zr(spec.move_rate);
        invoke_native_checked(vise_natives_1021::PED_SET_PED_MOVE_RATE_OVERRIDE, mr);
    }

    // Verified 1.0.2.1 ePedScriptConfigFlags
    auto set_cfg = [&](int32_t flag_id, bool val) {
        vise_native_ctx_v1 c{};
        c.arg_count = 4;
        c.args[0] = ped.lo;
        c.args[1] = ped.hi;
        c.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(flag_id));
        c.args[3] = val ? 1 : 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_CONFIG_FLAG, c);
    };
    set_cfg(kPcfDontInfluenceWantedLevel, true);
    set_cfg(kPcfDontReactFromExplosions, true);
    set_cfg(kPcfDontReactFromFire, true);
    set_cfg(kPcfDisableExplosionReactions, true);
    set_cfg(kPcfKeepTasksAfterCleanUp, true);
    set_cfg(kPcfInfiniteStamina, true);
    set_cfg(kPcfDisableTalk, true);
    set_cfg(kPcfNoCriticalHits, spec.resist_headshots);

    // Verified 1.0.2.1 eCombatAttributes (matches VISE trainer.cpp:5050 + unarmed melee)
    auto set_ca = [&](int32_t attr, bool val) {
        vise_native_ctx_v1 c{};
        c.arg_count = 4;
        c.args[0] = ped.lo;
        c.args[1] = ped.hi;
        c.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(attr));
        c.args[3] = val ? 1 : 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ATTRIBUTES, c);
    };
    set_ca(kCaAlwaysFight, true);
    set_ca(kCaAlwaysFlee, false);
    set_ca(kCaFleeInVehicle, false);
    set_ca(kCaCanCharge, true);
    set_ca(kCaCanFightArmedPedsWhenNotArmed, true);
    set_ca(kCaDisableBulletReactions, spec.ignore_bullet_flinch);
    set_ca(kCaDisableFleeFromCombat, true);

    if (spec.ignore_bullet_flinch) {
        vise_native_ctx_v1 rbf{};
        rbf.arg_count = 3;
        rbf.args[0] = ped.lo;
        rbf.args[1] = ped.hi;
        rbf.args[2] = kRbfBulletImpact | kRbfMelee;
        invoke_native_checked(vise_natives_1021::PED_SET_RAGDOLL_BLOCKING_FLAGS, rbf);
    }

    {
        vise_native_ctx_v1 fl{};
        fl.arg_count = 4;
        fl.args[0] = ped.lo;
        fl.args[1] = ped.hi;
        fl.args[2] = 0;
        fl.args[3] = 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_FLEE_ATTRIBUTES, fl);

        vise_native_ctx_v1 ca{};
        ca.arg_count = 3;
        ca.args[0] = ped.lo;
        ca.args[1] = ped.hi;
        ca.args[2] = 2;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ABILITY, ca);

        vise_native_ctx_v1 cm{};
        cm.arg_count = 3;
        cm.args[0] = ped.lo;
        cm.args[1] = ped.hi;
        cm.args[2] = 3;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_MOVEMENT, cm);

        vise_native_ctx_v1 cr{};
        cr.arg_count = 3;
        cr.args[0] = ped.lo;
        cr.args[1] = ped.hi;
        cr.args[2] = 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_RANGE, cr);

        vise_native_ctx_v1 mute{};
        mute.arg_count = 3;
        mute.args[0] = ped.lo;
        mute.args[1] = ped.hi;
        mute.args[2] = 1;
        invoke_native_checked(vise_natives_1021::AUDIO_STOP_PED_SPEAKING, mute);
    }

    if (zombie_rel_group_ready_) {
        vise_native_ctx_v1 rg{};
        rg.arg_count = 3;
        rg.args[0] = ped.lo;
        rg.args[1] = ped.hi;
        rg.args[2] = zombie_rel_group_hash_;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_RELATIONSHIP_GROUP, rg);
    }

    // Immediately engage player if nearby so newly spawned/turned zombies attack right away!
    const EntityGuid player_ped = native_player_ped();
    if (native_does_entity_exist(player_ped) && !native_is_entity_dead(player_ped)) {
        vise_native_ctx_v1 tc{};
        tc.arg_count = 8;
        tc.args[0] = ped.lo;
        tc.args[1] = ped.hi;
        tc.args[2] = player_ped.lo;
        tc.args[3] = player_ped.hi;
        tc.args[4] = 0;      // combatFlags
        tc.args[5] = 0;      // threatFlags (exact VISE trainer.cpp:5060!)
        tc.args[6] = 15000u; // POSITIVE durMs (NEVER -1 — engine multiplies by 0.001f!)
        tc.args[7] = 0;
        invoke_native_checked(vise_natives_1021::TASK_TASK_COMBAT_PED, tc);
    }

    {
        vise_native_ctx_v1 kt{};
        kt.arg_count = 3;
        kt.args[0] = ped.lo;
        kt.args[1] = ped.hi;
        kt.args[2] = 1;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_KEEP_TASK, kt);
    }

    play_ped_pain_groan(ped, 11);
}

void ViseGameAdapter::order_zombie_combat(EntityGuid zombie_ped, EntityGuid target_ped) {
    if (!native_does_entity_exist(zombie_ped) || !native_does_entity_exist(target_ped)) return;
    if (native_is_entity_dead(zombie_ped) || native_is_ped_in_any_vehicle(zombie_ped)) return;

    // Don't interrupt an active melee/combat task if zombie is already fighting this target!
    {
        vise_native_ctx_v1 ic{};
        ic.arg_count = 4;
        ic.args[0] = zombie_ped.lo;
        ic.args[1] = zombie_ped.hi;
        ic.args[2] = target_ped.lo;
        ic.args[3] = target_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_IS_PED_IN_COMBAT, ic) &&
            ic.return_count >= 1 && ic.returns[0] != 0) {
            return;
        }
    }

    const uint64_t zkey = entity_guid_key(zombie_ped.lo, zombie_ped.hi);
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zkey];
    if (now_ms - last < 1800u) return;
    last = now_ms;

    // Exact VISE live-verified 1.0.2.1 TASK_COMBAT_PED args (trainer.cpp:5060: positive ms!)
    vise_native_ctx_v1 tc{};
    tc.arg_count = 8;
    tc.args[0] = zombie_ped.lo;
    tc.args[1] = zombie_ped.hi;
    tc.args[2] = target_ped.lo;
    tc.args[3] = target_ped.hi;
    tc.args[4] = 0;
    tc.args[5] = 0;
    tc.args[6] = 15000u;
    tc.args[7] = 0;
    invoke_native_checked(vise_natives_1021::TASK_TASK_COMBAT_PED, tc);

    vise_native_ctx_v1 kt{};
    kt.arg_count = 3;
    kt.args[0] = zombie_ped.lo;
    kt.args[1] = zombie_ped.hi;
    kt.args[2] = 1;
    invoke_native_checked(vise_natives_1021::PED_SET_PED_KEEP_TASK, kt);
}

void ViseGameAdapter::collect_zombie_screen_markers(std::vector<HudRenderSnapshot::WorldMarker>& out_markers) const {
    out_markers.clear();
    if (!natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_) return;

    const EntityGuid player_ped = native_player_ped();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};

    for (const auto& kv : zombie_engine_.records()) {
        const auto& rec = kv.second;
        if (rec.stage != PedInfectionStage::BittenTurning && rec.stage != PedInfectionStage::TurnedZombie) {
            continue;
        }
        auto git = zombie_guid_map_.find(rec.entity_id);
        if (git == zombie_guid_map_.end()) continue;
        const EntityGuid g = git->second;
        if (!native_does_entity_exist(g) || native_is_entity_dead(g)) continue;

        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (!native_get_entity_coords(g, x, y, z)) continue;
        const float dist = ZombieOutbreakEngine::distance_3d(ppos, {x, y, z});
        if (dist > 48.0f) continue;

        float sx = 0.0f, sy = 0.0f;
        vise_native_ctx_v1 w2s{};
        w2s.arg_count = 4;
        w2s.args[0] = pack_f32_pair_zr(x, y);
        w2s.args[1] = pack_f32_pair_zr(z + 1.12f, 0.0f);
        w2s.args[2] = reinterpret_cast<uint64_t>(&sx);
        w2s.args[3] = reinterpret_cast<uint64_t>(&sy);
        if (invoke_native_checked(vise_natives_1021::GRAPHICS_WORLD_TO_SCREEN, w2s) &&
            w2s.return_count >= 1 && w2s.returns[0] != 0 &&
            sx >= 0.02f && sx <= 0.98f && sy >= 0.02f && sy <= 0.95f) {
            HudRenderSnapshot::WorldMarker m{};
            m.sx = sx;
            m.sy = sy;
            m.is_turning = (rec.stage == PedInfectionStage::BittenTurning);
            m.tier = rec.tier;
            m.progress = rec.bluing_progress;
            m.remaining_sec = m.is_turning
                                  ? std::max(0, static_cast<int>(std::ceil(rec.turn_duration_sec - rec.turn_elapsed_sec)))
                                  : 0;
            m.dist_m = dist;
            out_markers.push_back(m);
            if (out_markers.size() >= 24) break;
        }
    }
}

void ViseGameAdapter::order_zombie_move_to(EntityGuid zombie_ped, const Vec3f& coord, float move_blend_ratio) {
    if (!native_does_entity_exist(zombie_ped) || native_is_entity_dead(zombie_ped) || native_is_ped_in_any_vehicle(zombie_ped)) return;
    const uint64_t zkey = entity_guid_key(zombie_ped.lo, zombie_ped.hi);
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zkey];
    if (now_ms - last < 1500u) return;
    last = now_ms;

    GoStraightToCoordParams1021 params{};
    params.x = coord.x;
    params.y = coord.y;
    params.z = coord.z;
    params.move_blend_ratio = std::clamp(move_blend_ratio, 1.0f, 3.0f);
    params.timeout_ms = -1;
    params.stop_at_end = 0;
    params.distance_to_slide = 0.5f;
    params.target_heading_rad = 40000.0f;

    vise_native_ctx_v1 go{};
    go.arg_count = 12;
    go.args[0] = zombie_ped.lo;
    go.args[1] = zombie_ped.hi;
    std::memcpy(&go.args[2], &params, sizeof(params));
    invoke_native_checked(vise_natives_1021::TASK_TASK_GO_STRAIGHT_TO_COORD, go);
}

void ViseGameAdapter::execute_zombie_commands(
    const std::vector<ZombieCommand>& cmds,
    const EntityGuid& active_ped,
    HeroId active_hero) {
    for (const auto& cmd : cmds) {
        auto find_guid = [&](uint64_t id) -> EntityGuid {
            auto it = zombie_guid_map_.find(id);
            return (it != zombie_guid_map_.end()) ? it->second : EntityGuid{};
        };

        switch (cmd.kind) {
            case ZombieCommandKind::TriggerCollapseRagdoll: {
                const EntityGuid g = find_guid(cmd.entity_id);
                const int32_t ms = static_cast<int32_t>(std::clamp(cmd.scalar_a * 1000.0f, 3000.0f, 9000.0f));
                trigger_ped_collapse_ragdoll(g, ms, ms + 2500);
                break;
            }
            case ZombieCommandKind::PlayPainGroan: {
                const EntityGuid g = find_guid(cmd.entity_id);
                play_ped_pain_groan(g, cmd.int_param > 0 ? cmd.int_param : 6);
                break;
            }
            case ZombieCommandKind::UpdateBluingVisual: {
                const EntityGuid g = find_guid(cmd.entity_id);
                apply_ped_bluing_visual(g, cmd.scalar_a, cmd.int_param);
                break;
            }
            case ZombieCommandKind::ConvertToZombie: {
                const EntityGuid g = find_guid(cmd.entity_id);
                configure_ped_as_zombie(g, cmd.tier);
                char hbuf[48]{};
                std::snprintf(hbuf, sizeof(hbuf), "%016llX:%016llX", g.lo, g.hi);
                write_adapter_log("ZombieTurned: guid=" + std::string(hbuf) +
                                  " key=0x" + ([](uint64_t v) { char b[24]{}; std::snprintf(b, sizeof(b), "%llX", v); return std::string(b); })(cmd.entity_id) +
                                  " tier=" + std::to_string(static_cast<int>(cmd.tier)));
                break;
            }
            case ZombieCommandKind::OrderCombatEntity: {
                const EntityGuid z = find_guid(cmd.entity_id);
                const EntityGuid t = find_guid(cmd.target_entity_id);
                if (z.valid() && t.valid()) {
                    order_zombie_combat(z, t);
                }
                break;
            }
            case ZombieCommandKind::OrderMoveToCoord: {
                const EntityGuid z = find_guid(cmd.entity_id);
                if (z.valid()) {
                    order_zombie_move_to(z, cmd.coord, cmd.scalar_a);
                }
                break;
            }
            case ZombieCommandKind::ApplyHeroBite: {
                const EntityGuid victim = (cmd.hero_id == active_hero)
                                              ? active_ped
                                              : resolve_or_spawn_protagonist_ped(cmd.hero_id, false);
                if (native_does_entity_exist(victim) && !native_is_entity_dead(victim)) {
                    const int32_t cur_hp = native_get_entity_health(victim);
                    if (cur_hp > 1) {
                        const int32_t new_hp = std::max(1, cur_hp - static_cast<int32_t>(std::lround(cmd.scalar_a)));
                        vise_native_ctx_v1 hp{};
                        hp.arg_count = 7;
                        hp.args[0] = victim.lo;
                        hp.args[1] = victim.hi;
                        hp.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(new_hp));
                        hp.args[3] = 0;
                        hp.args[4] = 0;
                        hp.args[5] = 0;
                        hp.args[6] = 0;
                        invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, hp);
                    }
                    play_ped_pain_groan(victim, 7);
                }
                if (cmd.hero_id == active_hero) {
                    bite_flash_alpha_ = 0.85f;
                    vise_native_ctx_v1 fx{};
                    fx.arg_count = 2;
                    fx.args[0] = vise_natives_1021::ANIMPOSTFX_PLAYER_IMPACT_FALL;
                    fx.args[1] = 450u;
                    invoke_native_checked(vise_natives_1021::PLAY_ANIMPOSTFX_STACKHASH_TIMED, fx);
                    const int pct = static_cast<int>(std::lround(zombie_engine_.hero_infection_pct(active_hero)));
                    const ZombieTierSpec sp = ZombieOutbreakEngine::tier_spec(cmd.tier);
                    show_zombie_subtitle(
                        std::string("Укус (") + sp.name_ru + ")! Заражение: " + std::to_string(pct) +
                            "% — нажмите [H] для аптечки",
                        3800);
                }
                break;
            }
            case ZombieCommandKind::HeroSuccumbedToInfection: {
                const EntityGuid victim = (cmd.hero_id == active_hero)
                                              ? active_ped
                                              : resolve_or_spawn_protagonist_ped(cmd.hero_id, false);
                if (native_does_entity_exist(victim) && native_get_entity_health(victim) > 0) {
                    vise_native_ctx_v1 hp{};
                    hp.arg_count = 7;
                    hp.args[0] = victim.lo;
                    hp.args[1] = victim.hi;
                    hp.args[2] = 0;
                    hp.args[3] = 0;
                    hp.args[4] = 0;
                    hp.args[5] = 0;
                    hp.args[6] = 0;
                    invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, hp);
                }
                show_zombie_subtitle("Заражение достигло 100% — герой не выжил", 4500);
                break;
            }
            case ZombieCommandKind::ReleaseTrackedPed: {
                zombie_guid_map_.erase(cmd.entity_id);
                last_task_order_ms_.erase(cmd.entity_id);
                break;
            }
        }
    }
}

bool ViseGameAdapter::queue_spawn_test_zombie(ZombieTier tier, float dist_m, bool infect_demo, double infect_dur_sec) {
    if (!natives_capable_) return false;
    if (pending_zombie_spawns_.size() >= 6) {
        show_zombie_subtitle("Подождите секунду: предыдущий спавн ещё загружается", 2200);
        return false;
    }
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped)) return false;

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;
    const float hdg_rad = native_get_entity_heading_rad(player_ped);

    // Spawn in front of player (RAGE forward vector: -sin(hdg), +cos(hdg))
    const float sx = px - std::sin(hdg_rad) * dist_m;
    const float sy = py + std::cos(hdg_rad) * dist_m;
    const float sz = pz + 0.25f;

    const uint64_t model = (tier == ZombieTier::Brute)
                               ? kBruteModel
                               : kWalkerRunnerModels[spawn_model_cursor_++ % kWalkerRunnerModels.size()];

    // VISE::_CREATE_PED_TRACKED(u64 model64, Vec3(2), f32 headingRad) -> u32 reqId
    vise_native_ctx_v1 sp{};
    sp.arg_count = 4;
    sp.args[0] = model;
    sp.args[1] = pack_f32_pair_zr(sx, sy);
    sp.args[2] = pack_f32_pair_zr(sz, 0.0f);
    sp.args[3] = f32_to_cell_zr(hdg_rad + 3.1415926f); // Face the player
    if (!invoke_native_checked(vise_natives_1021::VISE_CREATE_PED_TRACKED, sp) || sp.return_count < 1) {
        show_zombie_subtitle("Не удалось вызвать VISE::_CREATE_PED_TRACKED", 3000);
        return false;
    }
    const uint32_t req_id = static_cast<uint32_t>(sp.returns[0] & 0xFFFFFFFFULL);
    if (req_id == 0) {
        show_zombie_subtitle("Спавнер VISE занят — повторите через секунду", 2500);
        return false;
    }

    PendingZombieSpawn p{};
    p.request_id = req_id;
    p.tier = tier;
    p.infect_instead_of_instant_turn = infect_demo;
    p.infect_duration_sec = infect_dur_sec;
    pending_zombie_spawns_.push_back(p);
    write_adapter_log("Queued VISE tracked zombie spawn req=" + std::to_string(req_id) +
                      " tier=" + std::to_string(static_cast<int>(tier)) +
                      " infect_demo=" + (infect_demo ? "1" : "0"));
    return true;
}

void ViseGameAdapter::poll_pending_zombie_spawns(double dt_seconds, const EntityGuid& active_ped, HeroId active_hero) {
    if (pending_zombie_spawns_.empty()) return;

    std::vector<ZombieCommand> cmds;
    for (auto it = pending_zombie_spawns_.begin(); it != pending_zombie_spawns_.end();) {
        it->elapsed_sec += dt_seconds;
        if (it->elapsed_sec > 12.0) {
            if (it->request_id != 0) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->request_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            }
            it = pending_zombie_spawns_.erase(it);
            continue;
        }

        if (!it->spawned_ped.valid()) {
            vise_native_ctx_v1 res{};
            res.arg_count = 1;
            res.args[0] = it->request_id;
            if (!invoke_native_checked(vise_natives_1021::VISE_CREATE_RESULT, res) || res.return_count < 3) {
                ++it;
                continue;
            }
            const int32_t state = static_cast<int32_t>(res.returns[0] & 0xFFFFFFFFULL);
            if (state == 3) { // failed
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->request_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                show_zombie_subtitle("Ошибка спавна тестового NPC", 2500);
                it = pending_zombie_spawns_.erase(it);
                continue;
            }
            if (state != 2) { // still pending
                ++it;
                continue;
            }
            it->spawned_ped = {res.returns[1], res.returns[2]};
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = it->request_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            it->request_id = 0;

            // Ensure newly created ped is 100% visible (exact VISE set_entity_visibility_safe recipe!)
            if (native_does_entity_exist(it->spawned_ped)) {
                vise_native_ctx_v1 ra{};
                ra.arg_count = 2;
                ra.args[0] = it->spawned_ped.lo;
                ra.args[1] = it->spawned_ped.hi;
                invoke_native_checked(vise_natives_1021::RESET_ENTITY_ALPHA, ra);

                vise_native_ctx_v1 sa{};
                sa.arg_count = 4;
                sa.args[0] = it->spawned_ped.lo;
                sa.args[1] = it->spawned_ped.hi;
                sa.args[2] = 255u;
                sa.args[3] = 0;
                invoke_native_checked(vise_natives_1021::SET_ENTITY_ALPHA, sa);

                vise_native_ctx_v1 vis1{};
                vis1.arg_count = 3;
                vis1.args[0] = it->spawned_ped.lo;
                vis1.args[1] = it->spawned_ped.hi;
                vis1.args[2] = 1;
                invoke_native_checked(vise_natives_1021::SET_ENTITY_VISIBLE, vis1);

                vise_native_ctx_v1 vis2{};
                vis2.arg_count = 4;
                vis2.args[0] = it->spawned_ped.lo;
                vis2.args[1] = it->spawned_ped.hi;
                vis2.args[2] = 1;
                vis2.args[3] = 1;
                invoke_native_checked(vise_natives_1021::SET_ENTITY_VISIBLE_REAL, vis2);

                vise_native_ctx_v1 me{};
                me.arg_count = 4;
                me.args[0] = it->spawned_ped.lo;
                me.args[1] = it->spawned_ped.hi;
                me.args[2] = 1;
                me.args[3] = 1;
                invoke_native_checked(vise_natives_1021::SET_ENTITY_AS_MISSION_ENTITY, me);
            }
            ++it;
            continue;
        }

        // Wait until health component is ready (> 0) and settle 2 ticks so SET_ENTITY_HEALTH never faults!
        if (!native_does_entity_exist(it->spawned_ped) || native_get_entity_health(it->spawned_ped) <= 0) {
            ++it;
            continue;
        }
        if (++it->ready_settle_ticks < 2) {
            ++it;
            continue;
        }

        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (native_get_entity_coords(it->spawned_ped, x, y, z)) {
            const uint64_t key = entity_guid_key(it->spawned_ped.lo, it->spawned_ped.hi);
            zombie_guid_map_[key] = it->spawned_ped;
            if (it->infect_instead_of_instant_turn) {
                zombie_engine_.infect_npc_with_duration(key, {x, y, z}, it->infect_duration_sec, cmds);
                show_zombie_subtitle("Тест: NPC заражён — падает, стонет, превратится через ~12 с!", 4000);
            } else {
                zombie_engine_.promote_to_zombie_now(key, {x, y, z}, it->tier, cmds);
                const ZombieTierSpec sp = ZombieOutbreakEngine::tier_spec(it->tier);
                show_zombie_subtitle(std::string("Заспавнен зомби: ") + sp.name_ru, 3000);
            }
        }
        it = pending_zombie_spawns_.erase(it);
    }

    if (!cmds.empty()) {
        execute_zombie_commands(cmds, active_ped, active_hero);
    }
}

void ViseGameAdapter::handle_use_medkit_input() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_) return;
    const EntityGuid ped = native_player_ped();
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;

    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    const int32_t cur_hp = native_get_entity_health(ped);
    const int32_t max_hp = native_get_ped_max_health(ped);

    if (zombie_engine_.use_medkit(active_hero, cur_hp > 0 && cur_hp < max_hp)) {
        if (cur_hp > 0) {
            vise_native_ctx_v1 hp{};
            hp.arg_count = 7;
            hp.args[0] = ped.lo;
            hp.args[1] = ped.hi;
            hp.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(max_hp));
            hp.args[3] = 0;
            hp.args[4] = 0;
            hp.args[5] = 0;
            hp.args[6] = 0;
            invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, hp);
        }
        bite_flash_alpha_ = 0.0f;
        show_zombie_subtitle(
            "Аптечка использована: заражение полностью снято (осталось: " +
                std::to_string(zombie_engine_.medkit_count()) + ")",
            3500);
        write_adapter_log("Medkit used by hero: bite meter reset to 0%, HP restored to " + std::to_string(max_hp));
    } else if (zombie_engine_.medkit_count() <= 0) {
        show_zombie_subtitle("Нет аптечек!", 2500);
    } else {
        show_zombie_subtitle("Заражения нет и здоровье полное", 2200);
    }
}

void ViseGameAdapter::handle_test_outbreak_input() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_ || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped)) return;
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};
    const EntityGuid partner_ped = native_partner_ped();

    {
        vise_native_ctx_v1 prg{};
        prg.arg_count = 2;
        prg.args[0] = player_ped.lo;
        prg.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
            ensure_zombie_relationship_group(static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL));
        }
    }

    vise_native_ctx_v1 snap{};
    snap.arg_count = 1;
    snap.args[0] = 0;
    if (!invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT, snap) || snap.return_count < 1) {
        show_zombie_subtitle("Пул NPC недоступен — спавним тестовых зомби напрямую", 3000);
        queue_spawn_test_zombie(ZombieTier::Walker, 10.0f, false, 12.0);
        return;
    }
    const int32_t count = static_cast<int32_t>(snap.returns[0] & 0xFFFFFFFFULL);

    struct Cand {
        EntityGuid g;
        uint64_t key;
        Vec3f pos;
        float dist;
    };
    std::vector<Cand> cands;
    for (int32_t i = 0; i < count && i < 256; ++i) {
        vise_native_ctx_v1 at{};
        at.arg_count = 2;
        at.args[0] = 0;
        at.args[1] = static_cast<uint64_t>(i);
        if (!invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT_AT, at) || at.return_count < 2) continue;
        const EntityGuid g{at.returns[0], at.returns[1]};
        if (!g.valid() || g == player_ped || g == partner_ped) continue;
        const uint64_t key = entity_guid_key(g.lo, g.hi);
        if (zombie_engine_.is_zombie(key) || zombie_engine_.is_turning(key)) continue;
        if (!native_does_entity_exist(g) || native_is_entity_dead(g) || native_is_ped_in_any_vehicle(g)) continue;

        vise_native_ctx_v1 is_pl{};
        is_pl.arg_count = 2;
        is_pl.args[0] = g.lo;
        is_pl.args[1] = g.hi;
        if (invoke_native_checked(vise_natives_1021::PED_IS_PED_A_PLAYER, is_pl) &&
            is_pl.return_count >= 1 && is_pl.returns[0] != 0) continue;

        vise_native_ctx_v1 hum{};
        hum.arg_count = 2;
        hum.args[0] = g.lo;
        hum.args[1] = g.hi;
        if (!invoke_native_checked(vise_natives_1021::PED_IS_PED_HUMAN, hum) || hum.return_count < 1 || hum.returns[0] == 0) continue;

        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (!native_get_entity_coords(g, x, y, z)) continue;
        const float d = ZombieOutbreakEngine::distance_2d(ppos, {x, y, z});
        if (d >= 3.0f && d <= 85.0f) {
            cands.push_back({g, key, {x, y, z}, d});
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });

    std::vector<ZombieCommand> cmds;
    int spawned_z = 0;
    int infected_n = 0;
    for (const auto& c : cands) {
        zombie_guid_map_[c.key] = c.g;
        if (infected_n == 0 && c.dist <= 40.0f) {
            if (zombie_engine_.infect_npc_with_duration(c.key, c.pos, 12.0, cmds)) {
                ++infected_n;
                continue;
            }
        }
        if (spawned_z < 3) {
            const ZombieTier t = (spawned_z == 0) ? ZombieTier::Walker
                               : (spawned_z == 1) ? ZombieTier::Runner
                                                  : ZombieTier::Brute;
            if (zombie_engine_.promote_to_zombie_now(c.key, c.pos, t, cmds)) {
                ++spawned_z;
            }
        }
        if (spawned_z >= 3 && infected_n >= 1) break;
    }

    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    execute_zombie_commands(cmds, player_ped, active_hero);

    if (spawned_z > 0 || infected_n > 0) {
        show_zombie_subtitle(
            "Вспышка: превращено зомби +" + std::to_string(spawned_z) + ", заражено NPC +" + std::to_string(infected_n),
            3800);
        write_adapter_log("TestOutbreak: zombies=" + std::to_string(spawned_z) + " turning=" + std::to_string(infected_n) +
                          " pool_cands=" + std::to_string(cands.size()));
    } else {
        // Fallback: automatically spawn 1 zombie right in front of the player via VISE spawner!
        queue_spawn_test_zombie(ZombieTier::Walker, 10.0f, false, 12.0);
        show_zombie_subtitle("Пешеходов рядом мало — спавним тестового зомби перед тобой!", 3200);
    }
}

void ViseGameAdapter::execute_test_panel_action(int index) {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped)) return;
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    // Make sure ZOMBIE relationship group is ready before any test spawn
    {
        vise_native_ctx_v1 prg{};
        prg.arg_count = 2;
        prg.args[0] = player_ped.lo;
        prg.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
            ensure_zombie_relationship_group(static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL));
        }
    }

    switch (index) {
        case 0: // Spawn Tier 1 Walker
            queue_spawn_test_zombie(ZombieTier::Walker, 10.0f, false, 12.0);
            break;
        case 1: // Spawn Tier 2 Runner
            queue_spawn_test_zombie(ZombieTier::Runner, 12.0f, false, 12.0);
            break;
        case 2: // Spawn Tier 3 Brute
            queue_spawn_test_zombie(ZombieTier::Brute, 12.0f, false, 12.0);
            break;
        case 3: { // Infect nearest NPC (or spawn one 7m away) -> fall, groan, 12s -> zombie
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            if (!native_get_entity_coords(player_ped, px, py, pz)) break;
            const Vec3f ppos{px, py, pz};
            const EntityGuid partner_ped = native_partner_ped();

            EntityGuid best_g{};
            uint64_t best_key = 0;
            Vec3f best_pos{};
            float best_d = 35.0f;

            vise_native_ctx_v1 snap{};
            snap.arg_count = 1;
            snap.args[0] = 0;
            if (invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT, snap) && snap.return_count >= 1) {
                const int32_t count = static_cast<int32_t>(snap.returns[0] & 0xFFFFFFFFULL);
                for (int32_t i = 0; i < count && i < 256; ++i) {
                    vise_native_ctx_v1 at{};
                    at.arg_count = 2;
                    at.args[0] = 0;
                    at.args[1] = static_cast<uint64_t>(i);
                    if (!invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT_AT, at) || at.return_count < 2) continue;
                    const EntityGuid g{at.returns[0], at.returns[1]};
                    if (!g.valid() || g == player_ped || g == partner_ped) continue;
                    const uint64_t key = entity_guid_key(g.lo, g.hi);
                    if (zombie_engine_.is_zombie(key) || zombie_engine_.is_turning(key)) continue;
                    if (!native_does_entity_exist(g) || native_is_entity_dead(g) || native_is_ped_in_any_vehicle(g)) continue;

                    vise_native_ctx_v1 hum{};
                    hum.arg_count = 2;
                    hum.args[0] = g.lo;
                    hum.args[1] = g.hi;
                    if (!invoke_native_checked(vise_natives_1021::PED_IS_PED_HUMAN, hum) || hum.return_count < 1 || hum.returns[0] == 0) continue;

                    float x = 0.0f, y = 0.0f, z = 0.0f;
                    if (!native_get_entity_coords(g, x, y, z)) continue;
                    const float d = ZombieOutbreakEngine::distance_2d(ppos, {x, y, z});
                    if (d >= 2.0f && d < best_d) {
                        best_d = d;
                        best_g = g;
                        best_key = key;
                        best_pos = {x, y, z};
                    }
                }
            }

            if (best_g.valid()) {
                std::vector<ZombieCommand> cmds;
                zombie_guid_map_[best_key] = best_g;
                if (zombie_engine_.infect_npc_with_duration(best_key, best_pos, 12.0, cmds)) {
                    execute_zombie_commands(cmds, player_ped, active_hero);
                    show_zombie_subtitle("Ближайший NPC заражён: падение → стоны → зомби через 12 с!", 4000);
                }
            } else {
                queue_spawn_test_zombie(ZombieTier::Walker, 7.0f, true, 12.0);
            }
            break;
        }
        case 4: // Convert up to 3 nearby civilians into zombies
            handle_test_outbreak_input();
            break;
        case 5: { // Simulate bite on active hero
            std::vector<ZombieCommand> cmds;
            zombie_engine_.simulate_hero_bite(active_hero, ZombieTier::Runner, cmds);
            execute_zombie_commands(cmds, player_ped, active_hero);
            break;
        }
        case 6: // Use medkit (reset green bar to 0%)
            handle_use_medkit_input();
            break;
        case 7: // Give +3 medkits
            zombie_engine_.add_medkits(3);
            show_zombie_subtitle("Выдано +3 аптечки (всего: " + std::to_string(zombie_engine_.medkit_count()) + ")", 2800);
            break;
        case 8: { // Emit loud gunshot noise (85m)
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            if (native_get_entity_coords(player_ped, px, py, pz)) {
                zombie_engine_.emit_noise({{px, py, pz}, 85.0f, 1.0f});
                show_zombie_subtitle("Тест шума: громкий выстрел (85 м) — зомби идут на звук!", 3200);
            }
            break;
        }
        case 9: // Reset outbreak & cure hero
            zombie_engine_.clear_outbreak_and_infection();
            zombie_guid_map_.clear();
            last_task_order_ms_.clear();
            bite_flash_alpha_ = 0.0f;
            show_zombie_subtitle("Заражение сброшено, список тестовых зомби очищен", 3000);
            break;
        default:
            break;
    }
}

void ViseGameAdapter::tick_zombie_outbreak(double dt_seconds) {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) {
        return;
    }
    if (bite_flash_alpha_ > 0.0f) {
        bite_flash_alpha_ = std::max(0.0f, bite_flash_alpha_ - static_cast<float>(dt_seconds) * 1.4f);
    }
    if (zombie_alert_timer_sec_ > 0.0f) {
        zombie_alert_timer_sec_ = std::max(0.0f, zombie_alert_timer_sec_ - static_cast<float>(dt_seconds));
    }
    if (overlay_open_) {
        return;
    }

    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) {
        return;
    }
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    // Always poll async VISE tracked spawns promptly
    poll_pending_zombie_spawns(dt_seconds, player_ped, active_hero);

    // Every-tick real melee hit detection on the active hero (ONLY triggers on actual zombie strike, NEVER proximity!)
    {
        vise_native_ctx_v1 ld{};
        ld.arg_count = 2;
        ld.args[0] = player_ped.lo;
        ld.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, ld) && ld.return_count >= 2) {
            const EntityGuid dmg{ld.returns[0], ld.returns[1]};
            const uint64_t dkey = entity_guid_key(dmg.lo, dmg.hi);
            if (dmg.valid() && zombie_engine_.is_zombie(dkey)) {
                std::vector<ZombieCommand> bite_cmds;
                if (zombie_engine_.register_zombie_bite_on_hero(dkey, active_hero, bite_cmds)) {
                    execute_zombie_commands(bite_cmds, player_ped, active_hero);
                }
                vise_native_ctx_v1 clr{};
                clr.arg_count = 2;
                clr.args[0] = player_ped.lo;
                clr.args[1] = player_ped.hi;
                invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
            }
        }
    }

    in_world_elapsed_sec_ += dt_seconds;
    zombie_scan_accum_sec_ += dt_seconds;
    if (zombie_scan_accum_sec_ < 0.25) {
        return; // Run pool scan & zombie AI cleanly at 4 Hz (zero FPS impact)
    }
    const double step_dt = zombie_scan_accum_sec_;
    zombie_scan_accum_sec_ = 0.0;

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) {
        return;
    }
    const Vec3f player_pos{px, py, pz};
    const bool player_in_interior = native_is_valid_interior(native_get_interior_from_entity(player_ped));
    const bool player_in_vehicle = native_is_ped_in_any_vehicle(player_ped);
    const uint64_t player_key = entity_guid_key(player_ped.lo, player_ped.hi);
    zombie_guid_map_[player_key] = player_ped;

    // Disable vanilla passive HP regen & register ZOMBIE relationship group against player's live rel group
    {
        vise_native_ctx_v1 hrm{};
        hrm.arg_count = 2;
        hrm.args[0] = 0;
        hrm.args[1] = f32_to_cell_zr(0.0f);
        invoke_native_checked(vise_natives_1021::PLAYER_SET_HEALTH_RECHARGE_MULT, hrm);

        vise_native_ctx_v1 prg{};
        prg.arg_count = 2;
        prg.args[0] = player_ped.lo;
        prg.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
            ensure_zombie_relationship_group(static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL));
        }
    }

    // Measure player noise (safe both on foot and in vehicle — no unsafe speed queries on vehicle seats)
    float noise_level = 0.05f;
    {
        vise_native_ctx_v1 sh{};
        sh.arg_count = 2;
        sh.args[0] = player_ped.lo;
        sh.args[1] = player_ped.hi;
        const bool shooting = invoke_native_checked(vise_natives_1021::PED_IS_PED_SHOOTING, sh) &&
                              sh.return_count >= 1 && sh.returns[0] != 0;
        if (shooting) {
            noise_level = 1.0f;
            zombie_engine_.emit_noise({player_pos, 85.0f, 1.0f});
        } else if (player_in_vehicle) {
            noise_level = 0.55f;
            zombie_engine_.emit_noise({player_pos, 35.0f, 0.55f});
        } else {
            vise_native_ctx_v1 sp{};
            sp.arg_count = 2;
            sp.args[0] = player_ped.lo;
            sp.args[1] = player_ped.hi;
            const bool sprinting = invoke_native_checked(vise_natives_1021::TASK_IS_PED_SPRINTING, sp) &&
                                   sp.return_count >= 1 && sp.returns[0] != 0;
            if (sprinting) {
                noise_level = 0.65f;
                zombie_engine_.emit_noise({player_pos, 24.0f, 0.65f});
            } else {
                vise_native_ctx_v1 rn{};
                rn.arg_count = 2;
                rn.args[0] = player_ped.lo;
                rn.args[1] = player_ped.hi;
                const bool running = invoke_native_checked(vise_natives_1021::TASK_IS_PED_RUNNING, rn) &&
                                     rn.return_count >= 1 && rn.returns[0] != 0;
                if (running) {
                    noise_level = 0.35f;
                    zombie_engine_.emit_noise({player_pos, 12.0f, 0.35f});
                }
            }
        }
    }

    // Build nearby PedSample snapshot via VISE's fault-guarded entity pool API
    std::vector<PedSample> samples;
    samples.reserve(64);
    samples.push_back({player_key, player_pos, true, true, active_hero, player_in_interior, player_in_vehicle});

    const EntityGuid partner_ped = native_partner_ped();
    const HeroId partner_hero = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
    if (native_does_entity_exist(partner_ped) && !(partner_ped == player_ped)) {
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        if (native_get_entity_coords(partner_ped, bx, by, bz)) {
            const uint64_t pkey = entity_guid_key(partner_ped.lo, partner_ped.hi);
            zombie_guid_map_[pkey] = partner_ped;
            samples.push_back({
                pkey,
                {bx, by, bz},
                !native_is_entity_dead(partner_ped),
                true,
                partner_hero,
                native_is_valid_interior(native_get_interior_from_entity(partner_ped)),
                native_is_ped_in_any_vehicle(partner_ped),
            });
        }
    }

    std::vector<ZombieCommand> cmds;

    // Check direct engine damage attribution on active player (instant bite detection on melee hit!)
    {
        vise_native_ctx_v1 ld{};
        ld.arg_count = 2;
        ld.args[0] = player_ped.lo;
        ld.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, ld) && ld.return_count >= 2) {
            const EntityGuid dmg{ld.returns[0], ld.returns[1]};
            const uint64_t dkey = entity_guid_key(dmg.lo, dmg.hi);
            if (dmg.valid() && zombie_engine_.is_zombie(dkey)) {
                zombie_engine_.register_zombie_bite_on_hero(dkey, active_hero, cmds);
                vise_native_ctx_v1 clr{};
                clr.arg_count = 2;
                clr.args[0] = player_ped.lo;
                clr.args[1] = player_ped.hi;
                invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
            }
        }
    }

    // Enumerate nearby ambient & tracked peds from RAGE9 ped pool using FULL 128-bit EntityGuid keys!
    struct SeedCand {
        EntityGuid g;
        uint64_t key;
        Vec3f pos;
    };
    std::vector<SeedCand> outdoor_seed_candidates;
    int pool_total = 0;
    int living_near = 0;

    vise_native_ctx_v1 snap{};
    snap.arg_count = 1;
    snap.args[0] = 0; // ped pool
    if (invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT, snap) && snap.return_count >= 1) {
        pool_total = static_cast<int>(snap.returns[0] & 0xFFFFFFFFULL);
        for (int32_t i = 0; i < pool_total && i < 256; ++i) {
            vise_native_ctx_v1 at{};
            at.arg_count = 2;
            at.args[0] = 0;
            at.args[1] = static_cast<uint64_t>(i);
            if (!invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT_AT, at) || at.return_count < 2) continue;
            const EntityGuid g{at.returns[0], at.returns[1]};
            if (!g.valid() || g == player_ped || g == partner_ped) continue;
            if (!native_does_entity_exist(g)) continue;

            const uint64_t key = entity_guid_key(g.lo, g.hi);
            const bool tracked = (zombie_engine_.find_record(key) != nullptr);
            const bool dead = native_is_entity_dead(g);
            if (dead && !tracked) continue;

            if (!tracked) {
                vise_native_ctx_v1 is_pl{};
                is_pl.arg_count = 2;
                is_pl.args[0] = g.lo;
                is_pl.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::PED_IS_PED_A_PLAYER, is_pl) &&
                    is_pl.return_count >= 1 && is_pl.returns[0] != 0) {
                    continue;
                }

                vise_native_ctx_v1 hum{};
                hum.arg_count = 2;
                hum.args[0] = g.lo;
                hum.args[1] = g.hi;
                if (!invoke_native_checked(vise_natives_1021::PED_IS_PED_HUMAN, hum) ||
                    hum.return_count < 1 || hum.returns[0] == 0) {
                    continue;
                }
            }

            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (!native_get_entity_coords(g, x, y, z)) continue;
            const Vec3f pos{x, y, z};
            const float dist2d = ZombieOutbreakEngine::distance_2d(player_pos, pos);
            if (!tracked && dist2d > 120.0f) continue;

            zombie_guid_map_[key] = g;
            const bool in_int = native_is_valid_interior(native_get_interior_from_entity(g));
            const bool in_veh = native_is_ped_in_any_vehicle(g);

            if (!tracked && !dead) {
                if (!in_veh && dist2d <= 85.0f) {
                    ++living_near;
                }

                vise_native_ctx_v1 rg{};
                rg.arg_count = 2;
                rg.args[0] = g.lo;
                rg.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, rg) && rg.return_count >= 1) {
                    ensure_zombie_relationship_group(static_cast<uint32_t>(rg.returns[0] & 0xFFFFFFFFULL));
                }

                // Detect direct zombie -> civilian hit for instant fall/groan/blue/5..120s chain
                if (!in_veh) {
                    vise_native_ctx_v1 ld{};
                    ld.arg_count = 2;
                    ld.args[0] = g.lo;
                    ld.args[1] = g.hi;
                    if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, ld) && ld.return_count >= 2) {
                        const EntityGuid dmg{ld.returns[0], ld.returns[1]};
                        const uint64_t dkey = entity_guid_key(dmg.lo, dmg.hi);
                        if (dmg.valid() && zombie_engine_.is_zombie(dkey)) {
                            zombie_engine_.register_zombie_bite_on_npc(dkey, key, pos, cmds);
                            vise_native_ctx_v1 clr{};
                            clr.arg_count = 2;
                            clr.args[0] = g.lo;
                            clr.args[1] = g.hi;
                            invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
                        }
                    }
                }

                if (!in_int && !in_veh && dist2d >= 18.0f && dist2d <= 78.0f && native_get_entity_health(g) > 0) {
                    outdoor_seed_candidates.push_back({g, key, pos});
                }
            }

            samples.push_back({key, pos, !dead, false, HeroId::Jason, in_int, in_veh});
        }
    }

    last_pool_ped_count_ = pool_total;
    last_nearby_living_npcs_ = living_near;

    // Automatic ambient Patient Zero seeder once player steps outdoors on foot (never inside safe house!)
    const ZombieWorldStats cur_stats = zombie_engine_.stats(active_hero);
    if (!player_in_interior && !player_in_vehicle && in_world_elapsed_sec_ >= 5.0 &&
        cur_stats.active_zombies == 0 && cur_stats.turning_npcs == 0 &&
        !outdoor_seed_candidates.empty()) {
        int seeded = 0;
        for (const auto& sc : outdoor_seed_candidates) {
            const ZombieTier tier = (seeded == 2) ? ZombieTier::Runner : ZombieTier::Walker;
            if (zombie_engine_.promote_to_zombie_now(sc.key, sc.pos, tier, cmds)) {
                ++seeded;
                if (seeded >= 3) break;
            }
        }
        if (seeded > 0 && !ambient_outbreak_seeded_) {
            ambient_outbreak_seeded_ = true;
            show_zombie_subtitle("На улицах замечены заражённые... Держитесь начеку!", 4200);
            write_adapter_log("AmbientOutbreak seeded Patient Zero zombies=" + std::to_string(seeded));
        }
    }

    zombie_engine_.tick(step_dt, active_hero, player_pos, noise_level, samples, cmds);
    execute_zombie_commands(cmds, player_ped, active_hero);
}

} // namespace zm
