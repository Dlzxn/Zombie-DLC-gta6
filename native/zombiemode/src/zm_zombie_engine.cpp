#include "zm_zombie_engine.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace zm {

namespace {

inline size_t hero_index(HeroId h) {
    return (h == HeroId::Lucia) ? 1u : 0u;
}

} // namespace

ZombieOutbreakEngine::ZombieOutbreakEngine(uint64_t rng_seed, ZombieEngineConfig cfg)
    : cfg_(cfg), rng_state_(rng_seed ? rng_seed : 0x5A4D363031ULL), medkits_(cfg.starting_medkits) {}

ZombieTierSpec ZombieOutbreakEngine::tier_spec(ZombieTier tier) {
    switch (tier) {
        case ZombieTier::Runner:
            return ZombieTierSpec{
                ZombieTier::Runner,
                "Бегун",
                90,
                1.30f,
                2.75f, // Fast sprint
                42.0f,
                1.35f,
                2.25f,
                1.55f,
                18.0f,
                28.0f,
                false,
                false,
            };
        case ZombieTier::Brute:
            return ZombieTierSpec{
                ZombieTier::Brute,
                "Тяжёлый",
                260,
                0.88f,
                1.25f,
                32.0f,
                0.95f,
                2.45f,
                2.25f,
                30.0f,
                42.0f,
                true,
                true,
            };
        case ZombieTier::Walker:
        default:
            return ZombieTierSpec{
                ZombieTier::Walker,
                "Обычный",
                110,
                0.92f,
                1.35f,
                28.0f,
                1.0f,
                2.15f,
                1.95f,
                12.0f,
                18.0f,
                false,
                false,
            };
    }
}

float ZombieOutbreakEngine::distance_3d(const Vec3f& a, const Vec3f& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float ZombieOutbreakEngine::distance_2d(const Vec3f& a, const Vec3f& b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
}

uint64_t ZombieOutbreakEngine::next_u64() {
    // SplitMix64 deterministic PRNG
    uint64_t z = (rng_state_ += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

double ZombieOutbreakEngine::rand_uniform(double lo, double hi) {
    if (hi <= lo) return lo;
    const double u = static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    return lo + u * (hi - lo);
}

ZombieTier ZombieOutbreakEngine::roll_zombie_tier() {
    const double r = rand_uniform(0.0, 1.0);
    if (r < 0.70) return ZombieTier::Walker;
    if (r < 0.90) return ZombieTier::Runner;
    return ZombieTier::Brute;
}

int ZombieOutbreakEngine::count_stage(PedInfectionStage st) const {
    int n = 0;
    for (const auto& kv : records_) {
        if (kv.second.stage == st) ++n;
    }
    return n;
}

void ZombieOutbreakEngine::reset(uint64_t new_seed) {
    if (new_seed != 0) rng_state_ = new_seed;
    sim_time_sec_ = 0.0;
    heroes_[0] = {};
    heroes_[1] = {};
    medkits_ = cfg_.starting_medkits;
    current_noise_level_ = 0.0f;
    total_turned_session_ = 0;
    total_bites_taken_ = 0;
    records_.clear();
    pending_noises_.clear();
}

void ZombieOutbreakEngine::load_hero_state(float jason_infection_pct, float lucia_infection_pct, int medkits) {
    heroes_[0].bite_meter_pct = std::clamp(jason_infection_pct, 0.0f, 100.0f);
    heroes_[0].bite_grace_sec = 0.0;
    heroes_[0].succumbed = (heroes_[0].bite_meter_pct >= 100.0f);

    heroes_[1].bite_meter_pct = std::clamp(lucia_infection_pct, 0.0f, 100.0f);
    heroes_[1].bite_grace_sec = 0.0;
    heroes_[1].succumbed = (heroes_[1].bite_meter_pct >= 100.0f);

    medkits_ = std::max(0, medkits);
}

float ZombieOutbreakEngine::hero_infection_pct(HeroId hero) const {
    return heroes_[hero_index(hero)].bite_meter_pct;
}

void ZombieOutbreakEngine::add_medkits(int delta) {
    medkits_ = std::max(0, medkits_ + delta);
}

bool ZombieOutbreakEngine::use_medkit(HeroId active_hero, bool hero_needs_hp) {
    if (medkits_ <= 0) return false;
    auto& h = heroes_[hero_index(active_hero)];
    if (h.bite_meter_pct <= 0.0f && !hero_needs_hp) {
        return false;
    }
    --medkits_;
    h.bite_meter_pct = 0.0f;
    h.succumbed = false;
    h.bite_grace_sec = std::max(h.bite_grace_sec, 1.0);
    return true;
}

void ZombieOutbreakEngine::emit_noise(const NoiseEvent& noise) {
    if (noise.radius_m <= 0.5f) return;
    pending_noises_.push_back(noise);
}

bool ZombieOutbreakEngine::infect_npc(uint64_t entity_id, const Vec3f& pos, std::vector<ZombieCommand>& out_cmds) {
    return infect_npc_with_duration(entity_id, pos, rand_uniform(cfg_.min_turn_sec, cfg_.max_turn_sec), out_cmds);
}

bool ZombieOutbreakEngine::infect_npc_with_duration(
    uint64_t entity_id,
    const Vec3f& pos,
    double duration_sec,
    std::vector<ZombieCommand>& out_cmds) {
    if (entity_id == 0) return false;
    auto it = records_.find(entity_id);
    if (it != records_.end() && it->second.stage != PedInfectionStage::Healthy) {
        return false; // Already infected, turned, or dead
    }
    if (count_stage(PedInfectionStage::BittenTurning) >= cfg_.max_turning_npcs) {
        return false;
    }

    TrackedPedRecord rec{};
    rec.entity_id = entity_id;
    rec.stage = PedInfectionStage::BittenTurning;
    rec.tier = roll_zombie_tier();
    rec.last_pos = pos;
    rec.turn_elapsed_sec = 0.0;
    rec.turn_duration_sec = std::clamp(duration_sec, cfg_.min_turn_sec, cfg_.max_turn_sec);
    rec.bluing_progress = 0.05f;
    rec.next_groan_sec = 0.15;
    rec.next_ragdoll_refresh_sec = 3.5;
    rec.last_visual_stage = 0;
    rec.last_seen_sec = sim_time_sec_;
    records_[entity_id] = rec;

    // Immediate reaction: NPC collapses to ground and cries out in pain
    ZombieCommand fall{};
    fall.kind = ZombieCommandKind::TriggerCollapseRagdoll;
    fall.entity_id = entity_id;
    fall.coord = pos;
    fall.scalar_a = static_cast<float>(std::min(rec.turn_duration_sec, 8.0));
    out_cmds.push_back(fall);

    ZombieCommand groan{};
    groan.kind = ZombieCommandKind::PlayPainGroan;
    groan.entity_id = entity_id;
    groan.int_param = 7; // Pain scream / groan
    out_cmds.push_back(groan);

    ZombieCommand tint{};
    tint.kind = ZombieCommandKind::UpdateBluingVisual;
    tint.entity_id = entity_id;
    tint.scalar_a = rec.bluing_progress;
    tint.int_param = 1;
    out_cmds.push_back(tint);

    return true;
}

bool ZombieOutbreakEngine::promote_to_zombie_now(
    uint64_t entity_id,
    const Vec3f& pos,
    ZombieTier tier,
    std::vector<ZombieCommand>& out_cmds) {
    if (entity_id == 0) return false;
    if (count_stage(PedInfectionStage::TurnedZombie) >= cfg_.max_active_zombies) {
        return false;
    }
    auto it = records_.find(entity_id);
    if (it != records_.end() && it->second.stage == PedInfectionStage::TurnedZombie) {
        return false;
    }

    TrackedPedRecord rec{};
    rec.entity_id = entity_id;
    rec.stage = PedInfectionStage::TurnedZombie;
    rec.tier = tier;
    rec.ai_state = ZombieAiState::Wander;
    rec.last_pos = pos;
    rec.bluing_progress = 1.0f;
    rec.last_visual_stage = 4;
    rec.last_seen_sec = sim_time_sec_;
    rec.configured_in_world = true;
    records_[entity_id] = rec;
    ++total_turned_session_;

    ZombieCommand conv{};
    conv.kind = ZombieCommandKind::ConvertToZombie;
    conv.entity_id = entity_id;
    conv.tier = tier;
    conv.coord = pos;
    conv.scalar_a = 1.0f;
    out_cmds.push_back(conv);
    return true;
}

void ZombieOutbreakEngine::apply_bite_to_hero(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds) {
    auto& h = heroes_[hero_index(hero)];
    if (h.succumbed || h.bite_grace_sec > 0.0) {
        return;
    }
    const ZombieTierSpec spec = tier_spec(tier);
    h.bite_meter_pct = std::min(100.0f, h.bite_meter_pct + spec.bite_infection_pct);
    h.bite_grace_sec = cfg_.hero_bite_grace_sec;
    ++total_bites_taken_;

    ZombieCommand bite{};
    bite.kind = ZombieCommandKind::ApplyHeroBite;
    bite.hero_id = hero;
    bite.tier = tier;
    bite.scalar_a = spec.bite_hp_damage;
    bite.scalar_b = spec.bite_infection_pct;
    out_cmds.push_back(bite);

    if (h.bite_meter_pct >= 100.0f) {
        h.succumbed = true;
        ZombieCommand die{};
        die.kind = ZombieCommandKind::HeroSuccumbedToInfection;
        die.hero_id = hero;
        die.tier = tier;
        out_cmds.push_back(die);
    }
}

void ZombieOutbreakEngine::simulate_hero_bite(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds) {
    heroes_[hero_index(hero)].bite_grace_sec = 0.0;
    apply_bite_to_hero(hero, tier, out_cmds);
}

void ZombieOutbreakEngine::clear_outbreak_and_infection() {
    records_.clear();
    pending_noises_.clear();
    for (auto& h : heroes_) {
        h.bite_meter_pct = 0.0f;
        h.bite_grace_sec = 0.0;
        h.succumbed = false;
    }
}

bool ZombieOutbreakEngine::register_zombie_bite_on_hero(
    uint64_t zombie_id,
    HeroId hero,
    std::vector<ZombieCommand>& out_cmds) {
    auto it = records_.find(zombie_id);
    if (it == records_.end() || it->second.stage != PedInfectionStage::TurnedZombie) {
        return false;
    }
    const auto& h = heroes_[hero_index(hero)];
    if (h.succumbed || h.bite_grace_sec > 0.0) {
        return false;
    }
    const ZombieTierSpec spec = tier_spec(it->second.tier);
    it->second.bite_cooldown_sec = spec.bite_cooldown_sec;
    apply_bite_to_hero(hero, it->second.tier, out_cmds);
    return true;
}

bool ZombieOutbreakEngine::register_zombie_bite_on_npc(
    uint64_t zombie_id,
    uint64_t npc_id,
    const Vec3f& npc_pos,
    std::vector<ZombieCommand>& out_cmds) {
    auto it = records_.find(zombie_id);
    if (it == records_.end() || it->second.stage != PedInfectionStage::TurnedZombie) {
        return false;
    }
    if (npc_id == 0 || npc_id == zombie_id) return false;
    const ZombieTierSpec spec = tier_spec(it->second.tier);
    if (infect_npc(npc_id, npc_pos, out_cmds)) {
        it->second.bite_cooldown_sec = spec.bite_cooldown_sec;
        return true;
    }
    return false;
}

void ZombieOutbreakEngine::tick(
    double dt_seconds,
    HeroId /*active_hero*/,
    const Vec3f& active_hero_pos,
    float current_player_noise,
    const std::vector<PedSample>& nearby_peds,
    std::vector<ZombieCommand>& out_cmds) {
    const double dt = std::clamp(dt_seconds, 0.0, 0.5);
    sim_time_sec_ += dt;
    current_noise_level_ = std::clamp(current_player_noise, 0.0f, 1.0f);

    for (auto& h : heroes_) {
        if (h.bite_grace_sec > 0.0) {
            h.bite_grace_sec = std::max(0.0, h.bite_grace_sec - dt);
        }
    }

    // Index live ped samples for O(1) lookup
    std::unordered_map<uint64_t, const PedSample*> sample_map;
    sample_map.reserve(nearby_peds.size() + 8);
    std::vector<const PedSample*> living_targets;
    living_targets.reserve(nearby_peds.size());

    for (const auto& s : nearby_peds) {
        if (s.entity_id == 0) continue;
        sample_map[s.entity_id] = &s;
        if (!s.alive) continue;
        const auto rec_it = records_.find(s.entity_id);
        const bool is_infected_or_zombie =
            (rec_it != records_.end() && rec_it->second.stage != PedInfectionStage::Healthy);
        if (!is_infected_or_zombie) {
            living_targets.push_back(&s);
        }
    }

    // Collect records to remove after iteration
    std::vector<uint64_t> to_erase;

    // Step 1: Update all tracked NPCs (turning & zombies)
    for (auto& kv : records_) {
        auto& rec = kv.second;
        const auto sit = sample_map.find(rec.entity_id);
        if (sit != sample_map.end()) {
            const PedSample& ps = *sit->second;
            rec.last_pos = ps.pos;
            rec.last_seen_sec = sim_time_sec_;
            if (!ps.alive && rec.stage == PedInfectionStage::TurnedZombie) {
                rec.stage = PedInfectionStage::Dead;
                to_erase.push_back(rec.entity_id);
                continue;
            }
        } else {
            // Ped disappeared from pool or drifted outside despawn radius
            if ((sim_time_sec_ - rec.last_seen_sec) > 8.0 ||
                distance_2d(rec.last_pos, active_hero_pos) > cfg_.despawn_radius_m) {
                ZombieCommand rel{};
                rel.kind = ZombieCommandKind::ReleaseTrackedPed;
                rel.entity_id = rec.entity_id;
                out_cmds.push_back(rel);
                to_erase.push_back(rec.entity_id);
                continue;
            }
        }

        if (distance_2d(rec.last_pos, active_hero_pos) > cfg_.despawn_radius_m) {
            ZombieCommand rel{};
            rel.kind = ZombieCommandKind::ReleaseTrackedPed;
            rel.entity_id = rec.entity_id;
            out_cmds.push_back(rel);
            to_erase.push_back(rec.entity_id);
            continue;
        }

        // --- Stage A: Bitten NPC writhing in pain, turning blue, counting down 5..120s ---
        if (rec.stage == PedInfectionStage::BittenTurning) {
            rec.turn_elapsed_sec += dt;
            const double dur = std::max(cfg_.min_turn_sec, rec.turn_duration_sec);
            rec.bluing_progress = static_cast<float>(std::clamp(rec.turn_elapsed_sec / dur, 0.0, 1.0));

            // Progressive cyanosis milestones (1..4 at 25%, 50%, 75%, 95%)
            const int vstage = (rec.bluing_progress >= 0.95f) ? 4
                             : (rec.bluing_progress >= 0.68f) ? 3
                             : (rec.bluing_progress >= 0.35f) ? 2
                                                              : 1;
            if (vstage > rec.last_visual_stage) {
                rec.last_visual_stage = vstage;
                ZombieCommand tint{};
                tint.kind = ZombieCommandKind::UpdateBluingVisual;
                tint.entity_id = rec.entity_id;
                tint.scalar_a = rec.bluing_progress;
                tint.int_param = vstage;
                out_cmds.push_back(tint);
            }

            // Periodic pain groans while on the ground
            rec.next_groan_sec -= dt;
            if (rec.next_groan_sec <= 0.0) {
                rec.next_groan_sec = rand_uniform(2.2, 4.0);
                ZombieCommand groan{};
                groan.kind = ZombieCommandKind::PlayPainGroan;
                groan.entity_id = rec.entity_id;
                groan.int_param = (rec.bluing_progress > 0.6f) ? 11 : 6; // Verified 1.0.2.1 PLAY_PAIN range 0..13
                out_cmds.push_back(groan);
            }

            // Keep bitten NPC collapsed on the ground until transformation finishes
            rec.next_ragdoll_refresh_sec -= dt;
            if (rec.next_ragdoll_refresh_sec <= 0.0 && (dur - rec.turn_elapsed_sec) > 1.5) {
                rec.next_ragdoll_refresh_sec = 4.0;
                ZombieCommand fall{};
                fall.kind = ZombieCommandKind::TriggerCollapseRagdoll;
                fall.entity_id = rec.entity_id;
                fall.coord = rec.last_pos;
                fall.scalar_a = static_cast<float>(std::min(dur - rec.turn_elapsed_sec, 6.0));
                out_cmds.push_back(fall);
            }

            // Transformation complete -> rise as a zombie!
            if (rec.turn_elapsed_sec >= dur) {
                if (count_stage(PedInfectionStage::TurnedZombie) < cfg_.max_active_zombies) {
                    rec.stage = PedInfectionStage::TurnedZombie;
                    rec.ai_state = ZombieAiState::Wander;
                    rec.bluing_progress = 1.0f;
                    rec.configured_in_world = true;
                    ++total_turned_session_;

                    ZombieCommand conv{};
                    conv.kind = ZombieCommandKind::ConvertToZombie;
                    conv.entity_id = rec.entity_id;
                    conv.tier = rec.tier;
                    conv.coord = rec.last_pos;
                    conv.scalar_a = 1.0f;
                    out_cmds.push_back(conv);
                } else {
                    // Pool cap hit; hold until a slot frees up
                    rec.turn_elapsed_sec = dur;
                }
            }
            continue;
        }

        // --- Stage B: Active Zombie AI ---
        if (rec.stage == PedInfectionStage::TurnedZombie) {
            const ZombieTierSpec spec = tier_spec(rec.tier);
            if (rec.bite_cooldown_sec > 0.0) {
                rec.bite_cooldown_sec = std::max(0.0, rec.bite_cooldown_sec - dt);
            }

            // 1. Check for nearest visible living target (hero or non-infected NPC)
            const PedSample* best_target = nullptr;
            float best_dist = std::numeric_limits<float>::max();
            for (const PedSample* cand : living_targets) {
                if (cand->entity_id == rec.entity_id) continue;
                // Don't aggro targets hidden inside an interior from far outside
                const float d = distance_3d(rec.last_pos, cand->pos);
                const float eff_sight = cand->in_interior ? (spec.sight_range_m * 0.45f) : spec.sight_range_m;
                if (d <= eff_sight && d < best_dist) {
                    best_dist = d;
                    best_target = cand;
                }
            }

            if (best_target != nullptr) {
                rec.target_entity_id = best_target->entity_id;
                rec.target_pos = best_target->pos;
                rec.search_timer_sec = 8.0;

                if (best_dist <= spec.bite_range_m) {
                    rec.ai_state = ZombieAiState::AttackBite;
                    // IMPORTANT: Hero bites MUST come from real melee hit contact (register_zombie_bite_on_hero via
                    // ENTITY::GET_LAST_ENTITY_TO_DAMAGE_ENTITY), NEVER from proximity alone!
                    // For zombie -> NPC, real hit attribution is preferred; close-range fallback (<1.35m) covers
                    // off-screen melee scuffles when both peds are engaged.
                    if (!best_target->is_hero && best_dist <= 1.35f &&
                        rec.bite_cooldown_sec <= 0.0 && !best_target->in_vehicle) {
                        rec.bite_cooldown_sec = spec.bite_cooldown_sec;
                        infect_npc(best_target->entity_id, best_target->pos, out_cmds);
                    }
                    ZombieCommand combat{};
                    combat.kind = ZombieCommandKind::OrderCombatEntity;
                    combat.entity_id = rec.entity_id;
                    combat.target_entity_id = best_target->entity_id;
                    combat.tier = rec.tier;
                    combat.coord = best_target->pos;
                    combat.scalar_a = spec.chase_blend_ratio;
                    out_cmds.push_back(combat);
                } else {
                    rec.ai_state = ZombieAiState::Chase;
                    ZombieCommand chase{};
                    // Close-to-medium chase uses combat ped so melee seamlessly engages
                    if (best_dist <= 16.0f) {
                        chase.kind = ZombieCommandKind::OrderCombatEntity;
                        chase.target_entity_id = best_target->entity_id;
                    } else {
                        chase.kind = ZombieCommandKind::OrderMoveToCoord;
                    }
                    chase.entity_id = rec.entity_id;
                    chase.tier = rec.tier;
                    chase.coord = best_target->pos;
                    chase.scalar_a = spec.chase_blend_ratio;
                    out_cmds.push_back(chase);
                }
                continue;
            }

            // 2. No direct living target in sight -> react to loudest audible noise event
            bool heard_noise = false;
            for (const auto& ne : pending_noises_) {
                const float d = distance_2d(rec.last_pos, ne.pos);
                if (d <= ne.radius_m * spec.hearing_mult) {
                    rec.ai_state = ZombieAiState::InvestigateNoise;
                    rec.target_entity_id = 0;
                    rec.target_pos = ne.pos;
                    rec.search_timer_sec = 10.0;
                    heard_noise = true;
                    break;
                }
            }
            if (heard_noise) {
                ZombieCommand move{};
                move.kind = ZombieCommandKind::OrderMoveToCoord;
                move.entity_id = rec.entity_id;
                move.tier = rec.tier;
                move.coord = rec.target_pos;
                move.scalar_a = spec.chase_blend_ratio;
                out_cmds.push_back(move);
                continue;
            }

            // 3. Continue searching last known target / noise coord
            if (rec.ai_state == ZombieAiState::Chase ||
                rec.ai_state == ZombieAiState::AttackBite ||
                rec.ai_state == ZombieAiState::InvestigateNoise ||
                rec.ai_state == ZombieAiState::SearchLastKnown) {
                rec.ai_state = ZombieAiState::SearchLastKnown;
                rec.search_timer_sec -= dt;
                if (rec.search_timer_sec > 0.0 && distance_2d(rec.last_pos, rec.target_pos) > 2.5f) {
                    ZombieCommand move{};
                    move.kind = ZombieCommandKind::OrderMoveToCoord;
                    move.entity_id = rec.entity_id;
                    move.tier = rec.tier;
                    move.coord = rec.target_pos;
                    move.scalar_a = std::min(spec.chase_blend_ratio, 1.6f);
                    out_cmds.push_back(move);
                    continue;
                }
                rec.ai_state = ZombieAiState::Wander;
                rec.target_entity_id = 0;
                rec.wander_timer_sec = 0.0;
            }

            // 4. Slow ambient wander
            rec.wander_timer_sec -= dt;
            if (rec.wander_timer_sec <= 0.0) {
                rec.wander_timer_sec = rand_uniform(5.0, 11.0);
                const double angle = rand_uniform(0.0, 6.2831853);
                const float step_m = static_cast<float>(rand_uniform(6.0, 16.0));
                rec.target_pos = {
                    rec.last_pos.x + std::cos(static_cast<float>(angle)) * step_m,
                    rec.last_pos.y + std::sin(static_cast<float>(angle)) * step_m,
                    rec.last_pos.z,
                };
                ZombieCommand wander{};
                wander.kind = ZombieCommandKind::OrderMoveToCoord;
                wander.entity_id = rec.entity_id;
                wander.tier = rec.tier;
                wander.coord = rec.target_pos;
                wander.scalar_a = 1.0f; // Slow shamble
                out_cmds.push_back(wander);
            }
        }
    }

    for (uint64_t id : to_erase) {
        records_.erase(id);
    }
    pending_noises_.clear();
}

bool ZombieOutbreakEngine::is_zombie(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return it != records_.end() && it->second.stage == PedInfectionStage::TurnedZombie;
}

bool ZombieOutbreakEngine::is_turning(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return it != records_.end() && it->second.stage == PedInfectionStage::BittenTurning;
}

const TrackedPedRecord* ZombieOutbreakEngine::find_record(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return (it != records_.end()) ? &it->second : nullptr;
}

ZombieWorldStats ZombieOutbreakEngine::stats(HeroId active_hero) const {
    ZombieWorldStats st{};
    st.active_zombies = count_stage(PedInfectionStage::TurnedZombie);
    st.turning_npcs = count_stage(PedInfectionStage::BittenTurning);
    st.total_turned_session = total_turned_session_;
    st.total_bites_taken = total_bites_taken_;
    st.active_hero_bite_pct = heroes_[hero_index(active_hero)].bite_meter_pct;
    st.medkits = medkits_;
    st.player_noise_level = current_noise_level_;
    return st;
}

} // namespace zm
