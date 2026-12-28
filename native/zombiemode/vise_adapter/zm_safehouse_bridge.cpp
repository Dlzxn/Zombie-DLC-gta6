// VISE 1.0.2.1 thin bridge for SafehouseFortificationEngine (ADR-001 boundary).
// All game calls live here; the core engine never sees VISE, Windows or natives.
//
// Integration points (see the report for the exact header/save-engine patch):
//   - zm_vise_adapter.hpp: forward-declare SafehouseBridgeState, add shared_ptr + 6 methods.
//   - reset_survival_world_systems(): call reset_safehouse_systems().
//   - tick_survival_world_systems():  call tick_safehouse_systems(player_ped, dt_seconds).
//   - [E] handler:                     if (!safehouse_interact_prompt().empty()) handle_safehouse_interact();
//   - capture/load world save:         serialize_safehouse_kv() / load_safehouse_kv().

#include "zm_vise_adapter.hpp"
#include "zm_safehouse_engine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace zm {

namespace {

struct alignas(16) ShVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float pad = 0.0f;
};
static_assert(alignof(ShVec3) == 16u, "ShVec3 must be 16-byte aligned for vmovaps");

inline uint64_t sh_f32(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return static_cast<uint64_t>(bits);
}

inline float sh_unpack_f32(uint64_t cell) {
    const uint32_t bits = static_cast<uint32_t>(cell & 0xFFFFFFFFULL);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

inline uint64_t sh_pack_xy(float x, float y) {
    return sh_f32(x) | (sh_f32(y) << 32u);
}

inline float sh_dist2d(float ax, float ay, float bx, float by) {
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
}

} // namespace

// Shared only between the script tick thread and the adapter's reset/load/input handlers.
// Nothing in this structure is touched by the HUD/DX12 thread.
struct SafehouseBridgeState {
    SafehouseFortificationEngine engine{};

    struct PropRuntime {
        uint64_t ent_lo = 0;
        uint64_t ent_hi = 0;
        bool entity_live = false;
        bool spawn_queued = false;
        bool spawn_waiting = false;
        uint32_t req_id = 0;
        double pending_elapsed = 0.0;
        double retry_timer = 0.0;
        int attempts = 0;
        SafehouseCommand spawn_cmd{};
        SafehouseVec3 resolved_pos{};
        float resolved_heading = 0.0f;
    };

    std::array<PropRuntime, kSafehouseMaxSegments> props{};
    std::array<int32_t, kSafehouseMaxSegments> fire_handles{};
    std::array<bool, kSafehouseMaxSegments> fire_wanted{};
    std::vector<SafehouseCommand> deferred_spawns;

    bool road_calibrated = false;
    float road_dir_x = 1.0f;
    float road_dir_y = 0.0f;
    double road_probe_accum = 0.0;

    bool ptfx_asset_ready = false;
    double ptfx_req_accum = 0.0;

    int32_t blip = 0;
    uint64_t door_id = 0;
    bool door_lock_wanted = false;
    bool door_locked_by_bridge = false;
    double door_retry_accum = 0.0;
    double guard_cooldown_sec = 0.0;
    std::string last_prompt;
};

void ViseGameAdapter::reset_safehouse_systems() {
    if (!safehouse_) return;
    SafehouseBridgeState& st = *safehouse_;
    if (natives_capable_) {
        for (uint32_t i = 0; i < kSafehouseMaxSegments; ++i) {
            SafehouseBridgeState::PropRuntime& rt = st.props[i];
            if (rt.spawn_queued && rt.req_id != 0u) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = rt.req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                rt.req_id = 0u;
                rt.spawn_queued = false;
            }
            if (st.fire_handles[i] > 0) {
                int32_t h = st.fire_handles[i];
                stop_ptfx_safe(h);
                st.fire_handles[i] = 0;
            }
            st.fire_wanted[i] = false;
            if (rt.entity_live) {
                EntityGuid obj{rt.ent_lo, rt.ent_hi};
                delete_owned_object_safe(obj);
                rt.ent_lo = 0;
                rt.ent_hi = 0;
                rt.entity_live = false;
            }
            rt.spawn_waiting = false;
        }
        if (st.door_id != 0u) {
            vise_native_ctx_v1 fl{};
            fl.arg_count = 5;
            fl.args[0] = st.door_id;
            fl.args[1] = 1;
            fl.args[2] = 1;
            fl.args[3] = 0; // unlock
            fl.args[4] = 0;
            invoke_native_checked(vise_natives_1021::OBJECT_REQUEST_SET_DOOR_FLAGS, fl);
        }
        if (st.blip != 0) {
            int32_t b = st.blip;
            vise_native_ctx_v1 ex{};
            ex.arg_count = 1;
            ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(b));
            if (invoke_native_checked(vise_natives_1021::MAP_DOES_BLIP_EXIST, ex) &&
                ex.return_count >= 1 && (ex.returns[0] & 0xFFULL) != 0) {
                vise_native_ctx_v1 rm{};
                rm.arg_count = 1;
                rm.args[0] = reinterpret_cast<uint64_t>(&b);
                invoke_native_checked(vise_natives_1021::MAP_REMOVE_BLIP, rm);
            }
            st.blip = 0;
        }
    }
    safehouse_.reset();
}

bool ViseGameAdapter::load_safehouse_kv(const std::string& kv) {
    if (kv.empty()) return false;
    if (!safehouse_) {
        safehouse_ = std::make_shared<SafehouseBridgeState>();
        SafehouseConfig cfg{};
        // Center on Jason's open front yard (player spawns at -2350.0, -5536.6, 7.10),
        // NOT inside the house roof/foundation at (-2351.6, -5522.8, 8.40).
        cfg.anchor = SafehouseVec3{-2350.0f, -5534.0f, 7.10f};
        safehouse_->engine.configure(cfg);
    }
    const bool ok = safehouse_->engine.deserialize_kv(kv);
    if (ok) {
        // Runtime handles are always empty after reset_survival_world_systems().
        safehouse_->deferred_spawns.clear();
        safehouse_->fire_wanted.fill(false);
        safehouse_->fire_handles.fill(0);
        safehouse_->door_id = 0;
        safehouse_->door_lock_wanted = false;
        safehouse_->door_locked_by_bridge = false;
        safehouse_->blip = 0;
    }
    return ok;
}

std::string ViseGameAdapter::serialize_safehouse_kv() const {
    if (!safehouse_) return std::string();
    return safehouse_->engine.serialize_kv();
}

std::string ViseGameAdapter::safehouse_interact_prompt() const {
    if (!safehouse_ || !native_does_entity_exist(native_player_ped())) return std::string();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(native_player_ped(), px, py, pz)) return std::string();
    return safehouse_->engine.suggestion_at({px, py, pz});
}

void ViseGameAdapter::handle_safehouse_interact() {
    if (!safehouse_ || !natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) return;
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;

    const SafehouseVec3 ppos{px, py, pz};
    SafehouseFortificationEngine& eng = safehouse_->engine;
    const std::string prompt = eng.suggestion_at(ppos);
    if (prompt.empty()) return;

    std::vector<SafehouseCommand> cmds;
    if (prompt.find("полевой ремонт") != std::string::npos) {
        const EntityGuid veh = native_vehicle_ped_is_using(player_ped);
        const bool vehicle_near = veh.valid() && native_does_entity_exist(veh);
        (void)eng.try_refuel_at_workbench(ppos, vehicle_near, cmds);
    } else if (prompt.find("лечение") != std::string::npos) {
        const int32_t hp = native_get_entity_health(player_ped);
        const int32_t max_hp = native_get_ped_max_health(player_ped);
        (void)eng.try_heal_at_med_table(ppos, static_cast<float>(hp), static_cast<float>(max_hp), cmds);
    } else if (prompt.find("улучшить убежище") != std::string::npos) {
        const int next = static_cast<int>(eng.state().tier) + 1;
        if (next >= 1 && next <= 3) {
            (void)eng.try_upgrade_tier(static_cast<SafehouseTier>(next), ppos, cmds);
        }
    } else if (prompt.find("починить") != std::string::npos) {
        (void)eng.try_repair_damaged(ppos, cmds);
    } else if (prompt.find("заправить генератор") != std::string::npos) {
        (void)eng.try_refuel_generator(ppos, cmds);
    } else if (prompt.find("начать укрепление") != std::string::npos) {
        (void)eng.try_upgrade_tier(SafehouseTier::Tier1, ppos, cmds);
    }

    for (const SafehouseCommand& cmd : cmds) {
        switch (cmd.kind) {
            case SafehouseCommandKind::ShowSubtitle:
                show_zombie_subtitle(cmd.text, cmd.int_param > 0 ? cmd.int_param : 3200);
                break;
            case SafehouseCommandKind::HealAtMedTable: {
                const int32_t max_hp = native_get_ped_max_health(player_ped);
                if (max_hp > 0) {
                    vise_native_ctx_v1 sh{};
                    sh.arg_count = 7;
                    sh.args[0] = player_ped.lo;
                    sh.args[1] = player_ped.hi;
                    sh.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(max_hp));
                    sh.args[3] = 0; sh.args[4] = 0; sh.args[5] = 0; sh.args[6] = 0;
                    invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, sh);
                }
                vise_native_ctx_v1 rs{};
                rs.arg_count = 3;
                rs.args[0] = player_ped.lo;
                rs.args[1] = player_ped.hi;
                rs.args[2] = sh_f32(1.0f);
                invoke_native_checked(vise_natives_1021::PED_RESTORE_STAMINA, rs);
                break;
            }
            case SafehouseCommandKind::RefuelAtWorkbench: {
                const EntityGuid veh = native_vehicle_ped_is_using(player_ped);
                if (!veh.valid() || !native_does_entity_exist(veh)) break;
                float cur = 0.0f;
                vise_native_ctx_v1 geh{};
                geh.arg_count = 2;
                geh.args[0] = veh.lo;
                geh.args[1] = veh.hi;
                if (invoke_native_checked(vise_natives_1021::VEH_GET_ENGINE_HEALTH, geh) && geh.return_count >= 1) {
                    cur = sh_unpack_f32(geh.returns[0]);
                }
                const float next = std::clamp(cur + 0.35f, 0.0f, 1.0f);
                vise_native_ctx_v1 seh{};
                seh.arg_count = 3;
                seh.args[0] = veh.lo; seh.args[1] = veh.hi; seh.args[2] = sh_f32(next);
                invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_HEALTH, seh);
                for (int32_t w = 0; w <= 7; ++w) {
                    vise_native_ctx_v1 tf{};
                    tf.arg_count = 3;
                    tf.args[0] = veh.lo; tf.args[1] = veh.hi; tf.args[2] = static_cast<uint64_t>(w);
                    invoke_native_checked(vise_natives_1021::VEH_SET_TYRE_FIXED, tf);
                }
                vise_native_ctx_v1 ud{};
                ud.arg_count = 3;
                ud.args[0] = veh.lo; ud.args[1] = veh.hi; ud.args[2] = 0;
                invoke_native_checked(vise_natives_1021::VEH_SET_UNDRIVEABLE, ud);
                break;
            }
            default:
                break;
        }
    }
}

void ViseGameAdapter::tick_safehouse_systems(const EntityGuid& player_ped, double dt_seconds) {
    if (!natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld) return;
    if (!native_does_entity_exist(player_ped)) return;

    if (!safehouse_) {
        safehouse_ = std::make_shared<SafehouseBridgeState>();
        SafehouseConfig cfg{};
        // Center on Jason's open front yard (player spawns at -2350.0, -5536.6, 7.10),
        // NOT inside the house roof/foundation at (-2351.6, -5522.8, 8.40).
        cfg.anchor = SafehouseVec3{-2350.0f, -5534.0f, 7.10f};
        safehouse_->engine.configure(cfg);
        safehouse_->engine.add_scavenged_materials(2, 1, 0, 0);
    }
    SafehouseBridgeState& st = *safehouse_;
    SafehouseFortificationEngine& eng = st.engine;
    if (!std::isfinite(dt_seconds) || dt_seconds < 0.0) dt_seconds = 0.0;
    const double dt = std::min(dt_seconds, 0.5);

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const SafehouseVec3 player_pos{px, py, pz};

    // Ensure Jason's House ALWAYS starts visibly fortified on Day 1 (Tier 2 pandemic perimeter:
    // 4 concrete barriers, 2 road barricades, burning fire barrel, generator, worklight, med table,
    // storage crates & wood planks — 18 visible props right in front of Jason's House!).
    // Tier 3 (Fortress: 30 props with chainlink fence, sandbags, light tower, ammo/weapon tables) remains upgradeable.
    if (static_cast<int>(eng.state().tier) < static_cast<int>(SafehouseTier::Tier2)) {
        std::vector<SafehouseCommand> init_cmds;
        if (eng.state().tier == SafehouseTier::Tier0) {
            const SafehouseCost c1 = SafehouseFortificationEngine::upgrade_cost(SafehouseTier::Tier1);
            eng.add_scavenged_materials(c1.wood_scrap, c1.metal_scrap, c1.fuel_cans, 0);
            (void)eng.try_upgrade_tier(SafehouseTier::Tier1, eng.config().anchor, init_cmds);
        }
        if (eng.state().tier == SafehouseTier::Tier1 && eng.state().active_props > 0u) {
            const SafehouseCost c2 = SafehouseFortificationEngine::upgrade_cost(SafehouseTier::Tier2);
            eng.add_scavenged_materials(c2.wood_scrap, c2.metal_scrap, c2.fuel_cans, 0);
            SafehouseVec3 upgrade_pos = eng.config().anchor;
            for (uint32_t i = 0; i < eng.segment_count(); ++i) {
                if (eng.segments()[i].role == SafehousePropRole::StorageCrate) {
                    upgrade_pos = eng.segments()[i].pos;
                    break;
                }
            }
            if (eng.try_upgrade_tier(SafehouseTier::Tier2, upgrade_pos, init_cmds)) {
                write_adapter_log("SafehouseFortification auto-initialized to Tier 2 pandemic perimeter (18 visible props at Jason's front yard)!");
            }
        }
    }

    // --- PTFX asset "core" (requested once, reused by all fire barrels) ---
    st.ptfx_req_accum += dt;
    if (!st.ptfx_asset_ready) {
        vise_native_ctx_v1 hl{};
        hl.arg_count = 1;
        hl.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
        if (invoke_native_checked(vise_natives_1021::STREAMING_HAS_PTFX_ASSET_LOADED, hl) &&
            hl.return_count >= 1 && (hl.returns[0] & 0xFFULL) != 0) {
            st.ptfx_asset_ready = true;
        } else if (st.ptfx_req_accum >= 2.0) {
            st.ptfx_req_accum = 0.0;
            vise_native_ctx_v1 req{};
            req.arg_count = 1;
            req.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
            invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_PTFX_ASSET, req);
        }
    }

    // --- Road vector + ground Z at the verified yard POI ---
    bool ground_ok = false;
    float yard_ground_z = eng.config().anchor.z;
    bool road_probe_ok = false;
    SafehouseVec3 road_dir{st.road_dir_x, st.road_dir_y, 0.0f};
    st.road_probe_accum += dt;
    if (!st.road_calibrated || st.road_probe_accum >= 2.0) {
        st.road_probe_accum = 0.0;
        const float ax = eng.config().anchor.x;
        const float ay = eng.config().anchor.y;
        const float az = eng.config().anchor.z;
        float gz = az;
        ShVec3 normal{};
        vise_native_ctx_v1 ground{};
        ground.arg_count = 4;
        ground.args[0] = sh_pack_xy(ax, ay);
        ground.args[1] = sh_pack_xy(az + 2.8f, 0.0f); // Probe from yard height (NEVER +14m which hits roofs!)
        ground.args[2] = reinterpret_cast<uint64_t>(&gz);
        ground.args[3] = reinterpret_cast<uint64_t>(&normal);
        if (invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, ground) &&
            ground.return_count >= 1 && (ground.returns[0] & 0xFFULL) != 0 &&
            std::isfinite(gz) && std::fabs(gz - az) <= 3.5f) {
            ground_ok = true;
            yard_ground_z = gz;
        }

        // PATH::GET_CLOSEST_VEHICLE_NODE_WITH_HEADING: 5 script cells.
        // outPos MUST be 16-byte aligned; outHeading is mandatory (never NULL).
        alignas(16) ShVec3 out_pos{};
        float out_hdg = 0.0f;
        vise_native_ctx_v1 node{};
        node.arg_count = 5;
        node.args[0] = sh_pack_xy(ax, ay);
        node.args[1] = sh_f32((ground_ok ? yard_ground_z : az) + 0.5f);
        node.args[2] = reinterpret_cast<uint64_t>(&out_pos);
        node.args[3] = reinterpret_cast<uint64_t>(&out_hdg);
        node.args[4] = 1; // vehicle node flags used by the existing Day-1 wreck recipe
        if (invoke_native_checked(vise_natives_1021::PATH_GET_CLOSEST_VEH_NODE_HDG, node) &&
            node.return_count >= 1 && (node.returns[0] & 0xFFULL) != 0 &&
            std::isfinite(out_pos.x) && std::isfinite(out_pos.y)) {
            const float dx = out_pos.x - ax;
            const float dy = out_pos.y - ay;
            const float len = std::sqrt(dx * dx + dy * dy);
            if (len > 2.0f && std::isfinite(len)) {
                st.road_dir_x = dx / len;
                st.road_dir_y = dy / len;
                st.road_calibrated = true;
                road_probe_ok = true;
                road_dir = SafehouseVec3{st.road_dir_x, st.road_dir_y, 0.0f};
            }
        }
        // Fallback: NEVER block fortification prop spawning forever if road node probe fails!
        if (!st.road_calibrated && sh_dist2d(px, py, ax, ay) <= eng.config().spawn_radius_m) {
            st.road_dir_x = 0.0f;
            st.road_dir_y = -1.0f; // Faces South toward Key Lento street from Jason's yard
            st.road_calibrated = true;
            road_probe_ok = true;
            road_dir = SafehouseVec3{st.road_dir_x, st.road_dir_y, 0.0f};
        }
    }

    // --- Night flag: CLOCK::_IS_NIGHT_TIME() -> BOOL ---
    bool is_night = false;
    {
        vise_native_ctx_v1 nt{};
        nt.arg_count = 0;
        if (invoke_native_checked(vise_natives_1021::CLOCK_IS_NIGHT_TIME, nt) &&
            nt.return_count >= 1) {
            is_night = (nt.returns[0] & 0xFFULL) != 0;
        }
    }

    std::vector<SafehouseCommand> cmds;
    SafehouseTickInput in{};
    in.player_pos = player_pos;
    in.in_world = true;
    in.player_alive = !native_is_entity_dead(player_ped);
    in.is_night = is_night;
    in.alarm_active = false;
    in.road_valid = st.road_calibrated || road_probe_ok;
    in.road_dir = road_dir;
    in.yard_ground_valid = ground_ok;
    in.yard_ground_z = yard_ground_z;

    // --- Zombie battering at the perimeter: bounded, deterministic DPS into the pure core ---
    if (eng.state().active_props > 0u && dt > 0.0) {
        std::array<int, kSafehouseMaxSegments> attackers{};
        for (const auto& kv : zombie_engine_.records()) {
            const TrackedPedRecord& rec = kv.second;
            if (rec.stage != PedInfectionStage::TurnedZombie) continue;
            if (rec.ai_state != ZombieAiState::AttackBite && rec.ai_state != ZombieAiState::Chase) continue;
            if (sh_dist2d(rec.last_pos.x, rec.last_pos.y, px, py) > 60.0f) continue;
            for (uint32_t i = 0; i < eng.segment_count(); ++i) {
                const SafehouseSegmentState& seg = eng.segments()[i];
                if (!seg.attackable || !seg.perimeter || !eng.is_segment_active(seg.id)) continue;
                if (sh_dist2d(rec.last_pos.x, rec.last_pos.y, seg.pos.x, seg.pos.y) <= 2.2f) {
                    if (attackers[i] < 4) ++attackers[i];
                    break;
                }
            }
        }
        for (uint32_t i = 0; i < eng.segment_count(); ++i) {
            if (attackers[i] <= 0) continue;
            const float damage = 3.0f * static_cast<float>(attackers[i]) * static_cast<float>(dt);
            (void)eng.apply_zombie_attack_on_segment(static_cast<uint16_t>(i), damage, cmds);
        }
    }

    eng.tick(dt, in, cmds);
    st.last_prompt = eng.suggestion_at(player_pos);

    int creates_this_tick = 0;

    auto erase_deferred_for = [&st](uint16_t seg_id) {
        st.deferred_spawns.erase(
            std::remove_if(st.deferred_spawns.begin(), st.deferred_spawns.end(),
                           [seg_id](const SafehouseCommand& c) { return c.segment_id == seg_id; }),
            st.deferred_spawns.end());
    };

    auto stop_fire_slot = [this, &st](uint32_t idx) {
        if (idx >= kSafehouseMaxSegments) return;
        st.fire_wanted[idx] = false;
        if (st.fire_handles[idx] > 0) {
            int32_t h = st.fire_handles[idx];
            stop_ptfx_safe(h);
            st.fire_handles[idx] = 0;
        }
    };

    auto delete_prop_slot = [this, &st, &stop_fire_slot](uint32_t idx) {
        if (idx >= kSafehouseMaxSegments) return;
        SafehouseBridgeState::PropRuntime& rt = st.props[idx];
        rt.spawn_waiting = false;
        rt.retry_timer = 0.0;
        if (rt.spawn_queued && rt.req_id != 0u) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = rt.req_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            rt.req_id = 0u;
            rt.spawn_queued = false;
        }
        if (rt.entity_live) {
            EntityGuid obj{rt.ent_lo, rt.ent_hi};
            delete_owned_object_safe(obj);
            rt.ent_lo = 0;
            rt.ent_hi = 0;
            rt.entity_live = false;
        }
        stop_fire_slot(idx);
    };

    // Returns true only when a native VISE_CREATE_OBJECT_TRACKED request was actually issued.
    auto begin_spawn = [this, &st](const SafehouseCommand& cmd, SafehouseBridgeState::PropRuntime& rt) -> bool {
        const uint32_t idx = static_cast<uint32_t>(cmd.segment_id);
        if (idx >= kSafehouseMaxSegments) return false;
        if (rt.entity_live || rt.spawn_queued) return false;
        if (cmd.model_hash == 0ULL) return false;

        // Ground snap probe from +2.8m above yard level (NEVER +14m which hits house roofs,
        // and clamp within ±3.5m of yard Z so props NEVER spawn 5m underground!).
        float gz = cmd.pos.z;
        ShVec3 normal{};
        vise_native_ctx_v1 ground{};
        ground.arg_count = 4;
        ground.args[0] = sh_pack_xy(cmd.pos.x, cmd.pos.y);
        ground.args[1] = sh_pack_xy(cmd.pos.z + 2.8f, 0.0f);
        ground.args[2] = reinterpret_cast<uint64_t>(&gz);
        ground.args[3] = reinterpret_cast<uint64_t>(&normal);
        const bool snap_ok =
            invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, ground) &&
            ground.return_count >= 1 && (ground.returns[0] & 0xFFULL) != 0 &&
            std::isfinite(gz) && std::fabs(gz - cmd.pos.z) <= 3.5f;
        if (!snap_ok) {
            if (rt.attempts < 2) {
                rt.attempts += 1;
                rt.spawn_waiting = true;
                rt.spawn_cmd = cmd;
                rt.retry_timer = 0.40;
                return false;
            }
            gz = cmd.pos.z;
        }

        const float spawn_z = gz + 0.05f;
        vise_native_ctx_v1 rm{};
        rm.arg_count = 2; // STREAMING::REQUEST_MODEL is 2 cells (u64, BOOL=false)
        rm.args[0] = cmd.model_hash;
        rm.args[1] = 0;
        invoke_native_checked(vise_natives_1021::STREAMING_REQUEST_MODEL, rm);

        // VISE::_CREATE_OBJECT_TRACKED(model64, Vec3(16B), dynamic=false) -> u32 reqId (4 cells)
        vise_native_ctx_v1 co{};
        co.arg_count = 4;
        co.args[0] = cmd.model_hash;
        co.args[1] = sh_pack_xy(cmd.pos.x, cmd.pos.y);
        co.args[2] = sh_f32(spawn_z);
        co.args[3] = 0; // static
        if (!invoke_native_checked(vise_natives_1021::VISE_CREATE_OBJECT_TRACKED, co) ||
            co.return_count < 1) {
            rt.spawn_waiting = true;
            rt.spawn_cmd = cmd;
            rt.retry_timer = 0.75;
            return false;
        }
        const uint32_t req_id = static_cast<uint32_t>(co.returns[0] & 0xFFFFFFFFULL);
        if (req_id == 0u) {
            rt.spawn_waiting = true;
            rt.spawn_cmd = cmd;
            rt.retry_timer = 0.75;
            return false;
        }
        rt.spawn_cmd = cmd;
        rt.spawn_queued = true;
        rt.spawn_waiting = false;
        rt.req_id = req_id;
        rt.pending_elapsed = 0.0;
        rt.retry_timer = 0.0;
        rt.resolved_pos = SafehouseVec3{cmd.pos.x, cmd.pos.y, spawn_z};
        rt.resolved_heading = cmd.heading_rad;
        rt.attempts = std::min(rt.attempts + 1, 1000);
        return true;
    };

    auto try_lock_door = [this, &st, px, py, pz](float anchor_x, float anchor_y, float anchor_z) -> bool {
        if (st.door_locked_by_bridge && st.door_id != 0u) return true;
        uint64_t found = 0u;
        // 1) Prefer the verified yard POI; 2) fall back to the player's current position.
        const float try_x[2] = {anchor_x, px};
        const float try_y[2] = {anchor_y, py};
        const float try_z[2] = {anchor_z, pz};
        for (int attempt = 0; attempt < 2 && found == 0u; ++attempt) {
            vise_native_ctx_v1 find{};
            find.arg_count = 4;
            find.args[0] = sh_f32(try_x[attempt]);
            find.args[1] = sh_f32(try_y[attempt]);
            find.args[2] = sh_f32(try_z[attempt]);
            find.args[3] = sh_f32(attempt == 0 ? 5.0f : 6.0f);
            if (invoke_native_checked(vise_natives_1021::VISE_DOOR_FIND_NEAREST, find) &&
                find.return_count >= 1 && find.returns[0] != 0ULL) {
                found = find.returns[0];
            }
        }
        if (found == 0ULL) return false;
        st.door_id = found;

        // Installed in the repo: OBJECT_SET_DOOR_OPEN_RATIO(doorId, 0, false, 2) + REQUEST_SET_DOOR_FLAGS(...,1,1,1,0)
        vise_native_ctx_v1 ratio{};
        ratio.arg_count = 4;
        ratio.args[0] = st.door_id;
        ratio.args[1] = sh_f32(0.0f);
        ratio.args[2] = 0;
        ratio.args[3] = 2;
        invoke_native_checked(vise_natives_1021::OBJECT_SET_DOOR_OPEN_RATIO, ratio);

        vise_native_ctx_v1 fl{};
        fl.arg_count = 5;
        fl.args[0] = st.door_id;
        fl.args[1] = 1;
        fl.args[2] = 1;
        fl.args[3] = 1;
        fl.args[4] = 0;
        invoke_native_checked(vise_natives_1021::OBJECT_REQUEST_SET_DOOR_FLAGS, fl);
        st.door_locked_by_bridge = true;
        return true;
    };

    auto unlock_door = [this, &st]() {
        if (st.door_id == 0u || !st.door_locked_by_bridge) {
            st.door_id = 0u;
            st.door_locked_by_bridge = false;
            return;
        }
        vise_native_ctx_v1 fl{};
        fl.arg_count = 5;
        fl.args[0] = st.door_id;
        fl.args[1] = 1;
        fl.args[2] = 1;
        fl.args[3] = 0;
        fl.args[4] = 0;
        invoke_native_checked(vise_natives_1021::OBJECT_REQUEST_SET_DOOR_FLAGS, fl);
        st.door_locked_by_bridge = false;
        st.door_id = 0u;
    };

    auto remove_blip_slot = [this, &st]() {
        if (st.blip == 0) return;
        int32_t b = st.blip;
        vise_native_ctx_v1 ex{};
        ex.arg_count = 1;
        ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(b));
        if (invoke_native_checked(vise_natives_1021::MAP_DOES_BLIP_EXIST, ex) &&
            ex.return_count >= 1 && (ex.returns[0] & 0xFFULL) != 0) {
            vise_native_ctx_v1 rm{};
            rm.arg_count = 1;
            rm.args[0] = reinterpret_cast<uint64_t>(&b);
            invoke_native_checked(vise_natives_1021::MAP_REMOVE_BLIP, rm);
        }
        st.blip = 0;
    };

    // --- Execute core commands ---
    for (size_t ci = 0; ci < cmds.size(); ++ci) {
        const SafehouseCommand& cmd = cmds[ci];
        const uint32_t idx = static_cast<uint32_t>(cmd.segment_id);
        switch (cmd.kind) {
            case SafehouseCommandKind::SpawnProp: {
                if (idx >= kSafehouseMaxSegments) break;
                if (creates_this_tick >= static_cast<int>(kSafehouseSpawnBudgetPerTick)) {
                    st.deferred_spawns.push_back(cmd);
                    break;
                }
                if (begin_spawn(cmd, st.props[idx])) ++creates_this_tick;
                break;
            }
            case SafehouseCommandKind::DespawnProp: {
                if (idx >= kSafehouseMaxSegments) break;
                erase_deferred_for(cmd.segment_id);
                delete_prop_slot(idx);
                break;
            }
            case SafehouseCommandKind::StartFirePtfx: {
                if (idx < kSafehouseMaxSegments) st.fire_wanted[idx] = true;
                break;
            }
            case SafehouseCommandKind::StopFirePtfx: {
                if (idx < kSafehouseMaxSegments) stop_fire_slot(idx);
                break;
            }
            case SafehouseCommandKind::ShowSubtitle: {
                show_zombie_subtitle(cmd.text, cmd.int_param > 0 ? cmd.int_param : 3200);
                break;
            }
            case SafehouseCommandKind::HealAtMedTable: {
                const int32_t max_hp = native_get_ped_max_health(player_ped);
                if (max_hp > 0) {
                    vise_native_ctx_v1 sh{};
                    sh.arg_count = 7;
                    sh.args[0] = player_ped.lo;
                    sh.args[1] = player_ped.hi;
                    sh.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(max_hp));
                    sh.args[3] = 0; sh.args[4] = 0; sh.args[5] = 0; sh.args[6] = 0;
                    invoke_native_checked(vise_natives_1021::SET_ENTITY_HEALTH, sh);
                }
                vise_native_ctx_v1 rs{};
                rs.arg_count = 3;
                rs.args[0] = player_ped.lo;
                rs.args[1] = player_ped.hi;
                rs.args[2] = sh_f32(1.0f);
                invoke_native_checked(vise_natives_1021::PED_RESTORE_STAMINA, rs);
                break;
            }
            case SafehouseCommandKind::RefuelAtWorkbench: {
                const EntityGuid veh = native_vehicle_ped_is_using(player_ped);
                if (!veh.valid() || !native_does_entity_exist(veh)) break;
                float cur = 0.0f;
                vise_native_ctx_v1 geh{};
                geh.arg_count = 2;
                geh.args[0] = veh.lo;
                geh.args[1] = veh.hi;
                if (invoke_native_checked(vise_natives_1021::VEH_GET_ENGINE_HEALTH, geh) && geh.return_count >= 1) {
                    cur = sh_unpack_f32(geh.returns[0]);
                }
                const float next = std::clamp(cur + 0.35f, 0.0f, 1.0f);
                vise_native_ctx_v1 seh{};
                seh.arg_count = 3;
                seh.args[0] = veh.lo; seh.args[1] = veh.hi; seh.args[2] = sh_f32(next);
                invoke_native_checked(vise_natives_1021::VEH_SET_ENGINE_HEALTH, seh);
                for (int32_t w = 0; w <= 7; ++w) {
                    vise_native_ctx_v1 tf{};
                    tf.arg_count = 3;
                    tf.args[0] = veh.lo; tf.args[1] = veh.hi; tf.args[2] = static_cast<uint64_t>(w);
                    invoke_native_checked(vise_natives_1021::VEH_SET_TYRE_FIXED, tf);
                }
                vise_native_ctx_v1 ud{};
                ud.arg_count = 3;
                ud.args[0] = veh.lo; ud.args[1] = veh.hi; ud.args[2] = 0;
                invoke_native_checked(vise_natives_1021::VEH_SET_UNDRIVEABLE, ud);
                break;
            }
            case SafehouseCommandKind::OrderPartnerGuard: {
                if (st.guard_cooldown_sec > 0.0) break;
                EntityGuid partner = last_bound_partner_;
                if (!native_does_entity_exist(partner)) partner = native_partner_ped();
                if (!native_does_entity_exist(partner) || native_is_entity_dead(partner) || partner == player_ped) break;
                if (native_is_ped_in_any_vehicle(partner)) break;
                float tx = 0.0f, ty = 0.0f, tz = 0.0f;
                if (!native_get_entity_coords(partner, tx, ty, tz)) break;
                if (sh_dist2d(tx, ty, cmd.pos.x, cmd.pos.y) > 6.0f) break; // never freeze a companion across the map
                // Do not remove from group here: TASK_GUARD_CURRENT_POSITION, 5 script cells (Ped16B, f32, f32, BOOL).
                vise_native_ctx_v1 gd{};
                gd.arg_count = 5;
                gd.args[0] = partner.lo;
                gd.args[1] = partner.hi;
                gd.args[2] = sh_f32(12.0f);
                gd.args[3] = sh_f32(12.0f);
                gd.args[4] = 1;
                invoke_native_checked(vise_natives_1021::TASK_GUARD_CURRENT_POSITION, gd);
                st.guard_cooldown_sec = 1.5;
                break;
            }
            case SafehouseCommandKind::SetDoorLock: {
                if (cmd.flag) {
                    st.door_lock_wanted = true;
                    st.door_retry_accum = 0.0;
                    (void)try_lock_door(eng.config().anchor.x, eng.config().anchor.y, eng.config().anchor.z);
                } else {
                    st.door_lock_wanted = false;
                    unlock_door();
                }
                break;
            }
            case SafehouseCommandKind::SetFortressBlip: {
                if (cmd.flag) {
                    if (st.blip == 0) {
                        // MAP_BLIP_ADD_FOR_COORDS(styleHash, Vec3) -> i32 (3 cells)
                        vise_native_ctx_v1 add{};
                        add.arg_count = 3;
                        add.args[0] = vise_natives_1021::BLIP_STYLE_OBJECTIVE;
                        add.args[1] = sh_pack_xy(cmd.pos.x, cmd.pos.y);
                        add.args[2] = sh_f32(cmd.pos.z + 1.5f);
                        if (invoke_native_checked(vise_natives_1021::MAP_BLIP_ADD_FOR_COORDS, add) &&
                            add.return_count >= 1) {
                            const int32_t h = static_cast<int32_t>(add.returns[0] & 0xFFFFFFFFULL);
                            if (h != 0) {
                                st.blip = h;
                                vise_native_ctx_v1 col{};
                                col.arg_count = 4;
                                col.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(h));
                                col.args[1] = 1;
                                col.args[2] = vise_natives_1021::BLIP_COLOR_YELLOW;
                                col.args[3] = 0;
                                invoke_native_checked(vise_natives_1021::MAP_BLIP_OVERRIDE_COLOUR, col);
                            }
                        }
                    }
                } else {
                    remove_blip_slot();
                }
                break;
            }
            default:
                break;
        }
    }

    // Drain deferred spawns with the remaining per-tick budget (hard cap = 2 creates/tick).
    while (creates_this_tick < static_cast<int>(kSafehouseSpawnBudgetPerTick) && !st.deferred_spawns.empty()) {
        SafehouseCommand cmd = st.deferred_spawns.front();
        const uint32_t idx = static_cast<uint32_t>(cmd.segment_id);
        const SafehouseSegmentState* seg = eng.segment(cmd.segment_id);
        if (idx >= kSafehouseMaxSegments || seg == nullptr || !eng.is_segment_active(cmd.segment_id)) {
            st.deferred_spawns.erase(st.deferred_spawns.begin());
            continue;
        }
        if (st.props[idx].entity_live || st.props[idx].spawn_queued) {
            st.deferred_spawns.erase(st.deferred_spawns.begin());
            continue;
        }
        if (begin_spawn(cmd, st.props[idx])) ++creates_this_tick;
        st.deferred_spawns.erase(st.deferred_spawns.begin());
    }

    // Retry ground-probe failures one per frame until budget is exhausted.
    for (uint32_t i = 0; i < kSafehouseMaxSegments && creates_this_tick < static_cast<int>(kSafehouseSpawnBudgetPerTick); ++i) {
        SafehouseBridgeState::PropRuntime& rt = st.props[i];
        if (!rt.spawn_waiting || rt.spawn_queued || rt.entity_live) continue;
        if (rt.retry_timer > 0.0) {
            rt.retry_timer = std::max(0.0, rt.retry_timer - dt);
            continue;
        }
        if (!eng.is_segment_active(static_cast<uint16_t>(i))) {
            rt.spawn_waiting = false;
            continue;
        }
        if (begin_spawn(rt.spawn_cmd, rt)) ++creates_this_tick;
    }

    // --- Poll VISE tracked creates and configure finished objects ---
    for (uint32_t i = 0; i < kSafehouseMaxSegments; ++i) {
        SafehouseBridgeState::PropRuntime& rt = st.props[i];
        if (!rt.spawn_queued) continue;
        rt.pending_elapsed += dt;

        vise_native_ctx_v1 res{};
        res.arg_count = 1;
        res.args[0] = rt.req_id;
        int32_t state = 0;
        uint64_t lo = 0u, hi = 0u;
        if (invoke_native_checked(vise_natives_1021::VISE_CREATE_RESULT, res) && res.return_count >= 1) {
            state = static_cast<int32_t>(res.returns[0] & 0xFFFFFFFFULL);
            if (res.return_count >= 3) {
                lo = res.returns[1];
                hi = res.returns[2];
            }
        }

        if (state == 2 && (lo != 0ULL || hi != 0ULL)) {
            EntityGuid ent{lo, hi};
            if (native_does_entity_exist(ent)) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = rt.req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                rt.req_id = 0u;
                rt.spawn_queued = false;
                rt.entity_live = true;
                rt.ent_lo = lo;
                rt.ent_hi = hi;

                // 6-cell ENTITY_SET_ROTATION(Entity16B, Vec3, rotOrder=2, b=false)
                vise_native_ctx_v1 rot{};
                rot.arg_count = 6;
                rot.args[0] = lo; rot.args[1] = hi;
                rot.args[2] = sh_pack_xy(0.0f, 0.0f);
                rot.args[3] = sh_f32(rt.resolved_heading);
                rot.args[4] = 2;
                rot.args[5] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_ROTATION, rot);

                // 4-cell OBJ_PLACE_ON_GROUND(Entity16B, b, b) - final snap after creation.
                vise_native_ctx_v1 pg{};
                pg.arg_count = 4;
                pg.args[0] = lo; pg.args[1] = hi;
                pg.args[2] = 0; pg.args[3] = 0;
                invoke_native_checked(vise_natives_1021::OBJ_PLACE_ON_GROUND, pg);

                // Guarantee object visibility & full opacity after creation
                vise_native_ctx_v1 vis{};
                vis.arg_count = 4;
                vis.args[0] = lo; vis.args[1] = hi; vis.args[2] = 1; vis.args[3] = 0;
                invoke_native_checked(vise_natives_1021::SET_ENTITY_VISIBLE_REAL, vis);

                vise_native_ctx_v1 alp{};
                alp.arg_count = 2;
                alp.args[0] = lo; alp.args[1] = hi;
                invoke_native_checked(vise_natives_1021::RESET_ENTITY_ALPHA, alp);

                float ax_live = rt.resolved_pos.x, ay_live = rt.resolved_pos.y, az_live = rt.resolved_pos.z;
                if (native_get_entity_coords(ent, ax_live, ay_live, az_live)) {
                    rt.resolved_pos = SafehouseVec3{ax_live, ay_live, az_live};
                }

                vise_native_ctx_v1 dyn{};
                dyn.arg_count = 3;
                dyn.args[0] = lo; dyn.args[1] = hi; dyn.args[2] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_DYNAMIC, dyn);

                // 5-cell ENTITY_SET_COLLISION(Entity16B, true, true, true)
                vise_native_ctx_v1 col{};
                col.arg_count = 5;
                col.args[0] = lo; col.args[1] = hi;
                col.args[2] = 1; col.args[3] = 1; col.args[4] = 1;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_COLLISION, col);

                // 3-cell FREEZE_ENTITY_POSITION(Entity16B, true)
                vise_native_ctx_v1 frz{};
                frz.arg_count = 3;
                frz.args[0] = lo; frz.args[1] = hi; frz.args[2] = 1;
                invoke_native_checked(vise_natives_1021::FREEZE_ENTITY_POSITION, frz);

                vise_native_ctx_v1 dmg{};
                dmg.arg_count = 3;
                dmg.args[0] = lo; dmg.args[1] = hi; dmg.args[2] = 1;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_CAN_BE_DAMAGED, dmg);

                vise_native_ctx_v1 inv{};
                inv.arg_count = 3;
                inv.args[0] = lo; inv.args[1] = hi; inv.args[2] = 0;
                invoke_native_checked(vise_natives_1021::ENTITY_SET_INVINCIBLE, inv);

                uint32_t live_cnt = 0;
                for (const auto& pr : st.props) {
                    if (pr.entity_live) ++live_cnt;
                }
                if (live_cnt == 1u || live_cnt == eng.state().active_props) {
                    write_adapter_log(
                        "SafehouseFortification prop spawned OK: tier=" +
                        std::to_string(static_cast<int>(eng.state().tier)) +
                        " live=" + std::to_string(live_cnt) + "/" + std::to_string(eng.state().active_props) +
                        " at (" + std::to_string(rt.resolved_pos.x) + "," + std::to_string(rt.resolved_pos.y) +
                        "," + std::to_string(rt.resolved_pos.z) + ")");
                }
            } else {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = rt.req_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                rt.req_id = 0u;
                rt.spawn_queued = false;
                rt.spawn_waiting = true;
                rt.retry_timer = 1.0;
            }
        } else if (state == 3 || rt.pending_elapsed >= 8.0) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = rt.req_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            rt.req_id = 0u;
            rt.spawn_queued = false;
            if (eng.is_segment_active(static_cast<uint16_t>(i))) {
                rt.spawn_waiting = true;
                rt.retry_timer = 1.0;
            }
        }
    }

    // --- Start/refresh fire barrel PTFX (11-cell coord start; 1-cell stop/remove on teardown) ---
    for (uint32_t i = 0; i < kSafehouseMaxSegments; ++i) {
        if (!st.fire_wanted[i]) continue;
        if (st.fire_handles[i] > 0) continue;
        SafehouseBridgeState::PropRuntime& rt = st.props[i];
        if (!rt.entity_live || !st.ptfx_asset_ready) continue;
        const SafehouseSegmentState* seg = eng.segment(static_cast<uint16_t>(i));
        if (seg == nullptr || !seg->fire_ptfx) continue;

        vise_native_ctx_v1 use{};
        use.arg_count = 1;
        use.args[0] = vise_natives_1021::PTFX_ASSET_CORE;
        invoke_native_checked(vise_natives_1021::GRAPHICS_USE_PTFX_ASSET, use);

        vise_native_ctx_v1 pf{};
        pf.arg_count = 11;
        pf.args[0] = vise_natives_1021::PTFX_FX_FIRE_BONFIRE;
        pf.args[1] = sh_pack_xy(rt.resolved_pos.x, rt.resolved_pos.y);
        pf.args[2] = sh_f32(rt.resolved_pos.z + 0.65f);
        pf.args[3] = sh_pack_xy(0.0f, 0.0f);
        pf.args[4] = sh_f32(0.0f);
        pf.args[5] = sh_f32(0.90f);
        pf.args[6] = 0; pf.args[7] = 0; pf.args[8] = 0; pf.args[9] = 0; pf.args[10] = 0;
        if (invoke_native_checked(vise_natives_1021::GRAPHICS_START_PTFX_LOOPED_COORD, pf) &&
            pf.return_count >= 1) {
            const int32_t h = static_cast<int32_t>(pf.returns[0] & 0xFFFFFFFFULL);
            if (h > 0) st.fire_handles[i] = h;
        }
    }

    // --- RE Report #P [PROVEN]: Real warm dynamic light at active FireBarrels & LightTower/Worklight at night! ---
    if (is_night_time_) {
        for (uint32_t i = 0; i < kSafehouseMaxSegments; ++i) {
            const SafehouseBridgeState::PropRuntime& rt = st.props[i];
            if (!rt.entity_live) continue;
            const SafehouseSegmentState* seg = eng.segment(static_cast<uint16_t>(i));
            if (!seg) continue;

            if (st.fire_handles[i] > 0) {
                vise_native_ctx_v1 dl{};
                dl.arg_count = 7;
                dl.args[0] = sh_pack_xy(rt.resolved_pos.x, rt.resolved_pos.y);
                dl.args[1] = sh_f32(rt.resolved_pos.z + 1.15f);
                dl.args[2] = 255; // warm fire R
                dl.args[3] = 148; // warm fire G
                dl.args[4] = 56;  // warm fire B
                dl.args[5] = sh_f32(11.5f);
                dl.args[6] = sh_f32(4.2f);
                invoke_native_checked(vise_natives_1021::GRAPHICS_DRAW_LIGHT_WITH_RANGE, dl);
            } else if (eng.state().generator_fuel_pct > 0.1f &&
                       (seg->role == SafehousePropRole::LightTower || seg->role == SafehousePropRole::Worklight)) {
                const bool is_tower = (seg->role == SafehousePropRole::LightTower);
                vise_native_ctx_v1 dl{};
                dl.arg_count = 7;
                dl.args[0] = sh_pack_xy(rt.resolved_pos.x, rt.resolved_pos.y);
                dl.args[1] = sh_f32(rt.resolved_pos.z + (is_tower ? 3.2f : 1.5f));
                dl.args[2] = 235;
                dl.args[3] = 242;
                dl.args[4] = 255;
                dl.args[5] = sh_f32(is_tower ? 22.0f : 12.0f);
                dl.args[6] = sh_f32(is_tower ? 5.5f : 3.4f);
                invoke_native_checked(vise_natives_1021::GRAPHICS_DRAW_LIGHT_WITH_RANGE, dl);
            }
        }
    }

    // Door-lock retry if VISE_DOOR_FIND_NEAREST returned 0 on the first attempt.
    if (st.door_lock_wanted && !st.door_locked_by_bridge) {
        st.door_retry_accum += dt;
        if (st.door_retry_accum >= 0.5) {
            st.door_retry_accum = 0.0;
            (void)try_lock_door(eng.config().anchor.x, eng.config().anchor.y, eng.config().anchor.z);
        }
    }
    if (st.guard_cooldown_sec > 0.0) st.guard_cooldown_sec = std::max(0.0, st.guard_cooldown_sec - dt);
}

void ViseGameAdapter::add_safehouse_scavenged_materials(int wood, int metal, int fuel, int medkits) {
    if (!safehouse_) {
        safehouse_ = std::make_shared<SafehouseBridgeState>();
        // Give starter materials matching InventoryEngine (4 wood, 2 metal total) so Tier 0->1 is immediately buildable at Jason's House!
        safehouse_->engine.add_scavenged_materials(2, 1, 0, 0);
    }
    safehouse_->engine.add_scavenged_materials(wood, metal, fuel, medkits);
}

int ViseGameAdapter::safehouse_tier() const {
    return safehouse_ ? static_cast<int>(safehouse_->engine.state().tier) : 0;
}

bool ViseGameAdapter::get_safehouse_prompt_anchor_3d(Vec3f& out_pos, std::string& out_label) const {
    if (!safehouse_) return false;
    const SafehouseFortificationEngine& eng = safehouse_->engine;
    // Prefer active StorageCrate position on Tier 1+, or yard anchor on Tier 0
    SafehouseVec3 anchor = eng.config().anchor;
    if (eng.state().tier >= SafehouseTier::Tier1) {
        for (uint32_t i = 0; i < eng.segment_count(); ++i) {
            const SafehouseSegmentState& seg = eng.segments()[i];
            if (seg.role == SafehousePropRole::StorageCrate && safehouse_->props[i].entity_live) {
                anchor = safehouse_->props[i].resolved_pos;
                break;
            }
        }
    }
    out_pos = {anchor.x, anchor.y, anchor.z + 1.05f};
    const int t = static_cast<int>(eng.state().tier);
    if (!safehouse_->last_prompt.empty()) {
        out_label = safehouse_->last_prompt;
    } else if (t < 3) {
        const auto c = SafehouseFortificationEngine::upgrade_cost(static_cast<SafehouseTier>(t + 1));
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "Дом Джейсона (T%d->T%d: %d дер/%d мет)", t, t + 1, c.wood_scrap, c.metal_scrap);
        out_label = buf;
    } else {
        out_label = "Крепость Key Lento (Tier 3)";
    }
    return true;
}

bool ViseGameAdapter::try_upgrade_safehouse_from_wheel(const EntityGuid& player_ped, HeroId hero, std::string& msg_out) {
    if (!safehouse_) {
        safehouse_ = std::make_shared<SafehouseBridgeState>();
        safehouse_->engine.add_scavenged_materials(2, 1, 0, 0);
    }
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return false;

    SafehouseFortificationEngine& eng = safehouse_->engine;
    const int cur_t = static_cast<int>(eng.state().tier);
    if (cur_t >= 3) {
        msg_out = "Дом Джейсона уже укреплён до максимума (Tier 3)!";
        return false;
    }
    const float dist = SafehouseFortificationEngine::distance_2d({px, py, pz}, eng.config().anchor);
    if (dist > 32.0f) {
        msg_out = "Подойдите ближе к Дому Джейсона (<= 32 м), чтобы строить укрепления базы!";
        return false;
    }

    const SafehouseTier next = static_cast<SafehouseTier>(cur_t + 1);
    const SafehouseCost cost = SafehouseFortificationEngine::upgrade_cost(next);
    // Sync materials from player InventoryEngine if safehouse reserves are short!
    const int need_w = std::max(0, cost.wood_scrap - eng.state().resources.wood_scrap);
    const int need_m = std::max(0, cost.metal_scrap - eng.state().resources.metal_scrap);
    if (need_w > 0 || need_m > 0) {
        if (inventory_engine_.spend_hero_materials(hero, need_w, need_m)) {
            eng.add_scavenged_materials(need_w, need_m, 0, 0);
        }
    }

    // Use anchor position when within 32m so wheel upgrade works anywhere in the yard!
    const SafehouseVec3 use_pos = (dist <= 7.5f) ? SafehouseVec3{px, py, pz} : eng.config().anchor;
    std::vector<SafehouseCommand> cmds;
    const bool ok = eng.try_upgrade_tier(next, use_pos, cmds);
    for (const auto& cmd : cmds) {
        if (cmd.kind == SafehouseCommandKind::ShowSubtitle) {
            msg_out = cmd.text;
            show_zombie_subtitle(cmd.text, 3400);
        }
    }
    if (ok) {
        play_ui_notification_sound();
        if (msg_out.empty()) {
            msg_out = "Дом Джейсона улучшен до Tier " + std::to_string(cur_t + 1) + "!";
        }
    } else if (msg_out.empty()) {
        char buf[128]{};
        std::snprintf(buf, sizeof(buf), "Не хватает ресурсов для Tier %d (нужно %d дер., %d мет., %d кан.)",
                      cur_t + 1, cost.wood_scrap, cost.metal_scrap, cost.fuel_cans);
        msg_out = buf;
    }
    return ok;
}

} // namespace zm
