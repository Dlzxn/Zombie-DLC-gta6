#include "zm_vise_adapter.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace zm {

namespace {

inline uint64_t f32_to_cell_zr(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return static_cast<uint64_t>(bits);
}

inline float cell_to_f32_zr(uint64_t cell) {
    uint32_t bits = static_cast<uint32_t>(cell & 0xFFFFFFFFULL);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

// Binary-verified GTA VI 1.0.2.1 RagdollParams passed by pointer to PED::_REQUEST_RAGDOLL_FOR_PED (0x04BD49E0 -> 0x04BE4600)
struct alignas(16) RagdollParams1021 {
    uint32_t type_hash = vise_natives_1021::RAGDOLL_TYPE_RELAX; // +0x00
    int32_t  min_time_ms = 4500;                                // +0x04
    int32_t  max_time_ms = 7500;                                // +0x08
    int32_t  reserved[29]{};                                    // pad to 128B (16 cells) safely zeroed
};
static_assert(sizeof(RagdollParams1021) == 128u);

// Binary-verified GTA VI 1.0.2.1 packed 0x50-byte struct for TASK::TASK_GO_STRAIGHT_TO_COORD (0x044C5BE0 -> 0x044E7260)
// Must use 4-byte alignment so look_at_ent sits at exact offset +0x24 (not padded to +0x28!).
#pragma pack(push, 4)
struct GoStraightToCoordParams1021 {
    float    x = 0.0f;                  // +0x00
    float    y = 0.0f;                  // +0x04
    float    z = 0.0f;                  // +0x08
    float    pad0 = 0.0f;               // +0x0C
    float    move_blend_ratio = 1.5f;   // +0x10 (walk=1.0, run=2.0, sprint=3.0)
    int32_t  timeout_ms = -1;           // +0x14 (MUST be -1 or > 0; 0 silently aborts!)
    uint8_t  stop_at_end = 0;           // +0x18
    uint8_t  pad1[3]{};                 // +0x19..+0x1B
    float    distance_to_slide = 0.5f;  // +0x1C
    float    target_heading_rad = 40000.0f; // +0x20
    uint32_t look_at_ent_words[4]{};    // +0x24..+0x33 (optional 16B Entity scrGuid)
    uint8_t  pad2[12]{};                // +0x34..+0x3F
    float    look_at_x = 0.0f;          // +0x40
    float    look_at_y = 0.0f;          // +0x44
    float    look_at_z = 0.0f;          // +0x48
    float    pad3 = 0.0f;               // +0x4C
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
inline constexpr int32_t kCaCanCharge                     = 16;
inline constexpr int32_t kCaCanFightArmedPedsWhenNotArmed = 23;
inline constexpr int32_t kCaDisableBulletReactions        = 38;
inline constexpr int32_t kCaDisableFleeFromCombat         = 43;

// Verified GTA VI 1.0.2.1 eRagdollBlockingFlags
inline constexpr uint32_t kRbfBulletImpact = 0x000001u;
inline constexpr uint32_t kRbfMelee        = 0x000080u;

} // namespace

void ViseGameAdapter::reset_zombie_runtime_for_world(const std::optional<WorldSaveData>& snap) {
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

            // Zombies respect fellow zombies (never infight!)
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

    // Bidirectional HATE (5) between zombies and every live player/civilian faction dynamically discovered in Leonida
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
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;
    vise_native_ctx_v1 can_r{};
    can_r.arg_count = 3;
    can_r.args[0] = ped.lo;
    can_r.args[1] = ped.hi;
    can_r.args[2] = 1;
    invoke_native_checked(vise_natives_1021::PED_SET_PED_CAN_RAGDOLL, can_r);

    RagdollParams1021 params{};
    params.type_hash = vise_natives_1021::RAGDOLL_TYPE_RELAX;
    params.min_time_ms = std::clamp(min_ms, 1500, 12000);
    params.max_time_ms = std::clamp(max_ms, params.min_time_ms, 15000);

    vise_native_ctx_v1 req{};
    req.arg_count = 3;
    req.args[0] = ped.lo;
    req.args[1] = ped.hi;
    req.args[2] = reinterpret_cast<uint64_t>(&params);
    invoke_native_checked(vise_natives_1021::PED_REQUEST_RAGDOLL_FOR_PED, req);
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

void ViseGameAdapter::apply_ped_bluing_visual(EntityGuid ped, float /*bluing_progress*/, int visual_stage) {
    if (!native_does_entity_exist(ped)) return;
    // Stage hook point: currently applies drunk/stagger state + entity liquid tint progression.
    // Ready to plug in exact cyanotic skin shader / overlay hash once RE pass completes!
    vise_native_ctx_v1 dr{};
    dr.arg_count = 3;
    dr.args[0] = ped.lo;
    dr.args[1] = ped.hi;
    dr.args[2] = 1;
    invoke_native_checked(vise_natives_1021::AUDIO_SET_PED_IS_DRUNK, dr);

    if (visual_stage >= 2) {
        vise_native_ctx_v1 tint{};
        tint.arg_count = 3;
        tint.args[0] = ped.lo;
        tint.args[1] = ped.hi;
        tint.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(std::clamp(visual_stage, 1, 4)));
        invoke_native_checked(vise_natives_1021::ENTITY_SET_LIQUID_TINT_INDEX, tint);
    }
}

void ViseGameAdapter::configure_ped_as_zombie(EntityGuid ped, ZombieTier tier) {
    if (!native_does_entity_exist(ped)) return;
    const ZombieTierSpec spec = ZombieOutbreakEngine::tier_spec(tier);

    // Clear tasks so the newly turned zombie gets up cleanly off the ground
    if (native_is_entity_dead(ped)) {
        vise_native_ctx_v1 rev{};
        rev.arg_count = 2;
        rev.args[0] = ped.lo;
        rev.args[1] = ped.hi;
        invoke_native_checked(vise_natives_1021::REVIVE_INJURED_PED, rev);
        invoke_native_checked(vise_natives_1021::RESURRECT_PED, rev);
    }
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

    // Set tier health & movement speed multiplier
    {
        vise_native_ctx_v1 mh{};
        mh.arg_count = 3;
        mh.args[0] = ped.lo;
        mh.args[1] = ped.hi;
        mh.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(spec.max_health));
        invoke_native_checked(vise_natives_1021::PED_SET_PED_MAX_HEALTH, mh);

        vise_native_ctx_v1 hp{};
        hp.arg_count = 7;
        hp.args[0] = ped.lo;
        hp.args[1] = ped.hi;
        hp.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(spec.max_health));
        hp.args[3] = 0;
        hp.args[4] = 0;
        hp.args[5] = 0;
        hp.args[6] = 0;
        invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, hp);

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

    // Verified 1.0.2.1 eCombatAttributes (crucial: CanFightArmedPedsWhenNotArmed = 23!)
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

    // Never flee, ignore non-temporary civilian panic events, keep zombie tasks
    {
        vise_native_ctx_v1 fl{};
        fl.arg_count = 4;
        fl.args[0] = ped.lo;
        fl.args[1] = ped.hi;
        fl.args[2] = 0;
        fl.args[3] = 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_FLEE_ATTRIBUTES, fl);

        vise_native_ctx_v1 blk{};
        blk.arg_count = 3;
        blk.args[0] = ped.lo;
        blk.args[1] = ped.hi;
        blk.args[2] = 1;
        invoke_native_checked(vise_natives_1021::TASK_SET_BLOCK_NON_TEMP_EVENTS, blk);

        vise_native_ctx_v1 kt{};
        kt.arg_count = 3;
        kt.args[0] = ped.lo;
        kt.args[1] = ped.hi;
        kt.args[2] = 1;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_KEEP_TASK, kt);

        vise_native_ctx_v1 ca{};
        ca.arg_count = 3;
        ca.args[0] = ped.lo;
        ca.args[1] = ped.hi;
        ca.args[2] = 2; // Aggressive combat ability
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ABILITY, ca);

        vise_native_ctx_v1 cm{};
        cm.arg_count = 3;
        cm.args[0] = ped.lo;
        cm.args[1] = ped.hi;
        cm.args[2] = 3; // Suicidal offensive charge
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_MOVEMENT, cm);

        vise_native_ctx_v1 cr{};
        cr.arg_count = 3;
        cr.args[0] = ped.lo;
        cr.args[1] = ped.hi;
        cr.args[2] = 0; // Near / melee
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_RANGE, cr);
    }

    // Mute human chatter, apply staggering drunk/undead feel + final cyanotic stage tint
    {
        vise_native_ctx_v1 mute{};
        mute.arg_count = 3;
        mute.args[0] = ped.lo;
        mute.args[1] = ped.hi;
        mute.args[2] = 1;
        invoke_native_checked(vise_natives_1021::AUDIO_STOP_PED_SPEAKING, mute);
    }
    apply_ped_bluing_visual(ped, 1.0f, 4);

    // Put ped into ZOMBIE relationship group
    if (zombie_rel_group_ready_) {
        vise_native_ctx_v1 rg{};
        rg.arg_count = 3;
        rg.args[0] = ped.lo;
        rg.args[1] = ped.hi;
        rg.args[2] = zombie_rel_group_hash_;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_RELATIONSHIP_GROUP, rg);
    }

    play_ped_pain_groan(ped, 11); // Valid 0..13 pain roar on turn
}

void ViseGameAdapter::order_zombie_combat(EntityGuid zombie_ped, EntityGuid target_ped) {
    if (!native_does_entity_exist(zombie_ped) || !native_does_entity_exist(target_ped)) return;
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zombie_ped.lo];
    if (now_ms - last < 1500u) return;
    last = now_ms;

    // Verified 8-cell TASK::TASK_COMBAT_PED
    vise_native_ctx_v1 tc{};
    tc.arg_count = 8;
    tc.args[0] = zombie_ped.lo;
    tc.args[1] = zombie_ped.hi;
    tc.args[2] = target_ped.lo;
    tc.args[3] = target_ped.hi;
    tc.args[4] = 0;  // combatFlags
    tc.args[5] = 16; // threatResponseFlags
    tc.args[6] = static_cast<uint64_t>(static_cast<uint32_t>(-1)); // durMs = infinite
    tc.args[7] = 0;
    invoke_native_checked(vise_natives_1021::TASK_TASK_COMBAT_PED, tc);
}

void ViseGameAdapter::order_zombie_move_to(EntityGuid zombie_ped, const Vec3f& coord, float move_blend_ratio) {
    if (!native_does_entity_exist(zombie_ped)) return;
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zombie_ped.lo];
    if (now_ms - last < 1500u) return;
    last = now_ms;

    GoStraightToCoordParams1021 params{};
    params.x = coord.x;
    params.y = coord.y;
    params.z = coord.z;
    params.move_blend_ratio = std::clamp(move_blend_ratio, 1.0f, 3.0f);
    params.timeout_ms = -1; // MUST be -1 or > 0 (0 aborts in 1.0.2.1!)
    params.stop_at_end = 0;
    params.distance_to_slide = 0.5f;
    params.target_heading_rad = 40000.0f;

    vise_native_ctx_v1 go{};
    go.arg_count = 12; // 2 cells Ped + 10 cells (0x50 bytes) packed struct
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
                write_adapter_log("ZombieTurned: id=0x" +
                                  ([](uint64_t v) { char b[24]{}; std::snprintf(b, sizeof(b), "%llX", v); return std::string(b); })(cmd.entity_id) +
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
                    // Brief native impact jolt on bite (verified PlayerImpactFall stackhash)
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
                if (native_does_entity_exist(victim)) {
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

void ViseGameAdapter::handle_use_medkit_input() {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_) return;
    const EntityGuid ped = native_player_ped();
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;

    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    const int32_t cur_hp = native_get_entity_health(ped);
    const int32_t max_hp = native_get_ped_max_health(ped);

    if (zombie_engine_.use_medkit(active_hero, cur_hp < max_hp)) {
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

    // Ensure zombie relationship group is linked with player's live group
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
    snap.args[0] = 0; // EntityPoolKind::ped
    if (!invoke_native_checked(vise_natives_1021::VISE_POOL_SNAPSHOT, snap) || snap.return_count < 1) {
        show_zombie_subtitle("Пул NPC недоступен в текущей сборке VISE", 3000);
        return;
    }
    const int32_t count = static_cast<int32_t>(snap.returns[0] & 0xFFFFFFFFULL);

    struct Cand {
        EntityGuid g;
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
        if (zombie_engine_.is_zombie(g.lo) || zombie_engine_.is_turning(g.lo)) continue;
        if (!native_does_entity_exist(g) || native_is_entity_dead(g)) continue;

        vise_native_ctx_v1 hum{};
        hum.arg_count = 2;
        hum.args[0] = g.lo;
        hum.args[1] = g.hi;
        if (!invoke_native_checked(vise_natives_1021::PED_IS_PED_HUMAN, hum) || hum.return_count < 1 || hum.returns[0] == 0) continue;

        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (!native_get_entity_coords(g, x, y, z)) continue;
        const float d = ZombieOutbreakEngine::distance_2d(ppos, {x, y, z});
        if (d >= 6.0f && d <= 75.0f) {
            cands.push_back({g, {x, y, z}, d});
        }
    }

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });

    std::vector<ZombieCommand> cmds;
    int spawned_z = 0;
    int infected_n = 0;
    for (const auto& c : cands) {
        zombie_guid_map_[c.g.lo] = c.g;
        if (infected_n == 0 && c.dist <= 35.0f) {
            if (zombie_engine_.infect_npc(c.g.lo, c.pos, cmds)) {
                ++infected_n;
                continue;
            }
        }
        if (spawned_z < 2) {
            const ZombieTier t = (spawned_z == 0) ? ZombieTier::Walker : ZombieTier::Runner;
            if (zombie_engine_.promote_to_zombie_now(c.g.lo, c.pos, t, cmds)) {
                ++spawned_z;
            }
        }
        if (spawned_z >= 2 && infected_n >= 1) break;
    }

    if (zombie_engine_.medkit_count() == 0) {
        zombie_engine_.add_medkits(1);
    }

    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    execute_zombie_commands(cmds, player_ped, active_hero);

    if (spawned_z > 0 || infected_n > 0) {
        show_zombie_subtitle(
            "Вспышка [F9]: зомби +" + std::to_string(spawned_z) + ", заражено NPC +" + std::to_string(infected_n),
            3500);
        write_adapter_log("TestOutbreak[F9]: zombies=" + std::to_string(spawned_z) + " turning=" + std::to_string(infected_n));
    } else {
        show_zombie_subtitle("Рядом нет прохожих для вспышки — выйдите на улицу и нажмите [F9]", 3500);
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

    in_world_elapsed_sec_ += dt_seconds;
    zombie_scan_accum_sec_ += dt_seconds;
    if (zombie_scan_accum_sec_ < 0.25) {
        return; // Run pool scan & zombie AI cleanly at 4 Hz (zero FPS impact)
    }
    const double step_dt = zombie_scan_accum_sec_;
    zombie_scan_accum_sec_ = 0.0;

    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) {
        return;
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) {
        return;
    }
    const Vec3f player_pos{px, py, pz};
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    const bool player_in_interior = native_is_valid_interior(native_get_interior_from_entity(player_ped));
    const bool player_in_vehicle = native_is_ped_in_any_vehicle(player_ped);

    zombie_guid_map_[player_ped.lo] = player_ped;

    // Register ZOMBIE relationship group against player's live rel group
    {
        vise_native_ctx_v1 hrm{};
        hrm.arg_count = 2;
        hrm.args[0] = 0; // player 0
        hrm.args[1] = f32_to_cell_zr(0.0f); // No passive vanilla HP regen in Zombie DLC!
        invoke_native_checked(vise_natives_1021::PLAYER_SET_HEALTH_RECHARGE_MULT, hrm);

        vise_native_ctx_v1 prg{};
        prg.arg_count = 2;
        prg.args[0] = player_ped.lo;
        prg.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
            ensure_zombie_relationship_group(static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL));
        }
    }

    // Measure player noise (gunshots, sprint, run, vehicle speed)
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
            vise_native_ctx_v1 spd{};
            spd.arg_count = 2;
            spd.args[0] = player_ped.lo;
            spd.args[1] = player_ped.hi;
            float v = 0.0f;
            if (invoke_native_checked(vise_natives_1021::ENTITY_GET_ENTITY_SPEED, spd) && spd.return_count >= 1) {
                v = cell_to_f32_zr(spd.returns[0]);
            }
            if (v > 5.0f) {
                noise_level = std::min(0.80f, 0.30f + v * 0.03f);
                zombie_engine_.emit_noise({player_pos, 38.0f, noise_level});
            }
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
    samples.push_back({player_ped.lo, player_pos, true, true, active_hero, player_in_interior, player_in_vehicle});

    const EntityGuid partner_ped = native_partner_ped();
    const HeroId partner_hero = (active_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
    if (native_does_entity_exist(partner_ped) && !(partner_ped == player_ped)) {
        float bx = 0.0f, by = 0.0f, bz = 0.0f;
        if (native_get_entity_coords(partner_ped, bx, by, bz)) {
            zombie_guid_map_[partner_ped.lo] = partner_ped;
            samples.push_back({
                partner_ped.lo,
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
            if (dmg.valid() && zombie_engine_.is_zombie(dmg.lo)) {
                zombie_engine_.register_zombie_bite_on_hero(dmg.lo, active_hero, cmds);
                vise_native_ctx_v1 clr{};
                clr.arg_count = 2;
                clr.args[0] = player_ped.lo;
                clr.args[1] = player_ped.hi;
                invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
            }
        }
    }

    // Enumerate nearby ambient & tracked peds from RAGE9 ped pool
    std::vector<std::pair<EntityGuid, Vec3f>> outdoor_seed_candidates;
    vise_native_ctx_v1 snap{};
    snap.arg_count = 1;
    snap.args[0] = 0; // ped pool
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
            if (!native_does_entity_exist(g)) continue;

            const bool tracked = (zombie_engine_.find_record(g.lo) != nullptr);
            const bool dead = native_is_entity_dead(g);
            if (dead && !tracked) continue;

            if (!tracked) {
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

            zombie_guid_map_[g.lo] = g;
            const bool in_int = native_is_valid_interior(native_get_interior_from_entity(g));
            const bool in_veh = native_is_ped_in_any_vehicle(g);

            // Dynamically register civilian faction as HATE vs ZOMBIE
            if (!tracked && !dead) {
                vise_native_ctx_v1 rg{};
                rg.arg_count = 2;
                rg.args[0] = g.lo;
                rg.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, rg) && rg.return_count >= 1) {
                    ensure_zombie_relationship_group(static_cast<uint32_t>(rg.returns[0] & 0xFFFFFFFFULL));
                }

                // Detect direct zombie -> civilian hit for instant fall/groan/blue/5..120s chain
                vise_native_ctx_v1 ld{};
                ld.arg_count = 2;
                ld.args[0] = g.lo;
                ld.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, ld) && ld.return_count >= 2) {
                    const EntityGuid dmg{ld.returns[0], ld.returns[1]};
                    if (dmg.valid() && zombie_engine_.is_zombie(dmg.lo)) {
                        zombie_engine_.register_zombie_bite_on_npc(dmg.lo, g.lo, pos, cmds);
                        vise_native_ctx_v1 clr{};
                        clr.arg_count = 2;
                        clr.args[0] = g.lo;
                        clr.args[1] = g.hi;
                        invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
                    }
                }

                if (!in_int && !in_veh && dist2d >= 22.0f && dist2d <= 78.0f) {
                    outdoor_seed_candidates.emplace_back(g, pos);
                }
            }

            samples.push_back({g.lo, pos, !dead, false, HeroId::Jason, in_int, in_veh});
        }
    }

    // Automatic ambient Patient Zero seeder once player steps outdoors (never inside safe house!)
    const ZombieWorldStats cur_stats = zombie_engine_.stats(active_hero);
    if (!player_in_interior && in_world_elapsed_sec_ >= 5.0 &&
        cur_stats.active_zombies == 0 && cur_stats.turning_npcs == 0 &&
        !outdoor_seed_candidates.empty()) {
        int seeded = 0;
        for (const auto& kv : outdoor_seed_candidates) {
            const ZombieTier tier = (seeded == 2) ? ZombieTier::Runner : ZombieTier::Walker;
            if (zombie_engine_.promote_to_zombie_now(kv.first.lo, kv.second, tier, cmds)) {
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

    // Advance core ADR-001 simulation & execute emitted 1.0.2.1 commands
    zombie_engine_.tick(step_dt, active_hero, player_pos, noise_level, samples, cmds);
    execute_zombie_commands(cmds, player_ped, active_hero);
}

} // namespace zm
