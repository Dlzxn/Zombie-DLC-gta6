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
        case ZombieTier::Fast:
            return ZombieTierSpec{
                ZombieTier::Fast,
                "Быстрый",
                1.0f,
                1.15f,
                2.05f, // Jog / run
                42.0f,
                1.15f,
                2.15f,
                1.70f,
                15.0f,
                24.0f,
                1,
                false,
                false,
            };
        case ZombieTier::Sprinter:
            return ZombieTierSpec{
                ZombieTier::Sprinter,
                "Бегунок",
                1.10f,
                1.48f,
                3.00f, // Full frantic sprint!
                50.0f,
                1.45f,
                2.25f,
                1.40f,
                18.0f,
                30.0f,
                1,
                false,
                false,
            };
        case ZombieTier::Heavy:
            return ZombieTierSpec{
                ZombieTier::Heavy,
                "Тяжёлый",
                0.18f, // ~5.5x tougher vs body shots; 2nd headshot kills!
                0.80f,
                1.25f,
                38.0f,
                0.95f,
                2.45f,
                2.25f,
                30.0f,
                42.0f,
                2,
                true,
                true,
            };
        case ZombieTier::Shambler:
        default:
            return ZombieTierSpec{
                ZombieTier::Shambler,
                "Обычный",
                1.0f,
                0.62f, // Barely shambles!
                1.00f,
                35.0f,
                0.95f,
                2.10f,
                2.10f,
                10.0f,
                16.0f,
                1,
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

int ZombieOutbreakEngine::rand_int(int lo, int hi) {
    if (hi <= lo) return lo;
    const uint64_t span = static_cast<uint64_t>(hi - lo + 1);
    return lo + static_cast<int>(next_u64() % span);
}

ZombieTier ZombieOutbreakEngine::roll_zombie_tier(bool allow_heavy) {
    const double r = rand_uniform(0.0, 1.0);
    if (!allow_heavy) {
        if (r < 0.54) return ZombieTier::Shambler;
        if (r < 0.84) return ZombieTier::Fast;
        return ZombieTier::Sprinter;
    }
    if (r < 0.48) return ZombieTier::Shambler;
    if (r < 0.75) return ZombieTier::Fast;
    if (r < 0.90) return ZombieTier::Sprinter;
    return ZombieTier::Heavy;
}

int ZombieOutbreakEngine::count_stage(PedInfectionStage st) const {
    int n = 0;
    for (const auto& kv : records_) {
        if (kv.second.stage == st) ++n;
    }
    return n;
}

int ZombieOutbreakEngine::count_role(CityPedRole role) const {
    int n = 0;
    for (const auto& kv : records_) {
        if (kv.second.city_role == role && kv.second.stage != PedInfectionStage::Dead) ++n;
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

CityPedRole ZombieOutbreakEngine::classify_city_ped(
    uint64_t entity_id,
    const Vec3f& pos,
    bool in_vehicle,
    std::vector<ZombieCommand>& out_cmds) {
    if (entity_id == 0) return CityPedRole::Unassigned;
    auto it = records_.find(entity_id);
    if (it != records_.end() && it->second.city_role != CityPedRole::Unassigned) {
        return it->second.city_role;
    }

    // Vehicle drivers are ALWAYS living survivors (driving sparse traffic cars!)
    if (in_vehicle) {
        register_armed_survivor(entity_id, pos, out_cmds);
        return CityPedRole::Survivor;
    }

    const int cur_z = count_stage(PedInfectionStage::TurnedZombie);
    const int cur_s = count_role(CityPedRole::Survivor);
    const bool want_zombie = (rand_uniform(0.0, 1.0) < static_cast<double>(cfg_.zombie_city_ratio));

    if (want_zombie && cur_z < cfg_.max_active_zombies) {
        // City street peds become Tiers 1..3 directly (Tier 4 Heavy uses dedicated huge skins via spawner!)
        const ZombieTier t = roll_zombie_tier(/*allow_heavy=*/false);
        promote_to_zombie_now(entity_id, pos, t, out_cmds);
        return CityPedRole::Zombie;
    }

    if (cur_s < cfg_.max_armed_survivors) {
        register_armed_survivor(entity_id, pos, out_cmds);
        return CityPedRole::Survivor;
    }

    // Track as living survivor without over-arming past budget
    TrackedPedRecord rec{};
    rec.entity_id = entity_id;
    rec.stage = PedInfectionStage::Healthy;
    rec.city_role = CityPedRole::Survivor;
    rec.last_pos = pos;
    rec.bites_to_collapse = rand_int(cfg_.min_npc_bites_to_collapse, cfg_.max_npc_bites_to_collapse);
    rec.last_seen_sec = sim_time_sec_;
    records_[entity_id] = rec;
    return CityPedRole::Survivor;
}

bool ZombieOutbreakEngine::register_armed_survivor(
    uint64_t entity_id,
    const Vec3f& pos,
    std::vector<ZombieCommand>& out_cmds) {
    if (entity_id == 0) return false;
    auto it = records_.find(entity_id);
    if (it != records_.end() &&
        (it->second.stage == PedInfectionStage::TurnedZombie || it->second.stage == PedInfectionStage::BittenTurning)) {
        return false;
    }

    TrackedPedRecord rec{};
    rec.entity_id = entity_id;
    rec.stage = PedInfectionStage::Healthy;
    rec.city_role = CityPedRole::Survivor;
    rec.last_pos = pos;
    rec.bites_taken = 0;
    rec.bites_to_collapse = rand_int(cfg_.min_npc_bites_to_collapse, cfg_.max_npc_bites_to_collapse);
    rec.survivor_armed = true;
    rec.last_seen_sec = sim_time_sec_;
    records_[entity_id] = rec;

    ZombieCommand arm{};
    arm.kind = ZombieCommandKind::ConfigureArmedSurvivor;
    arm.entity_id = entity_id;
    arm.coord = pos;
    arm.int_param = rand_int(0, 999);
    out_cmds.push_back(arm);
    return true;
}

bool ZombieOutbreakEngine::collapse_npc_to_meat(
    uint64_t entity_id,
    const Vec3f& pos,
    double duration_sec,
    std::vector<ZombieCommand>& out_cmds) {
    if (entity_id == 0) return false;
    auto it = records_.find(entity_id);
    if (it != records_.end() &&
        (it->second.stage == PedInfectionStage::BittenTurning || it->second.stage == PedInfectionStage::TurnedZombie)) {
        return false;
    }
    if (count_stage(PedInfectionStage::BittenTurning) >= cfg_.max_turning_npcs) {
        return false;
    }

    TrackedPedRecord rec = (it != records_.end()) ? it->second : TrackedPedRecord{};
    rec.entity_id = entity_id;
    rec.stage = PedInfectionStage::BittenTurning;
    rec.city_role = CityPedRole::Zombie;
    rec.tier = roll_zombie_tier(/*allow_heavy=*/false);
    rec.last_pos = pos;
    rec.turn_elapsed_sec = 0.0;
    rec.turn_duration_sec = std::clamp(duration_sec, cfg_.min_turn_sec, cfg_.max_turn_sec);
    rec.bluing_progress = 0.05f;
    rec.next_groan_sec = 0.15;
    rec.next_ragdoll_refresh_sec = 4.5;
    rec.last_visual_stage = 0;
    rec.last_seen_sec = sim_time_sec_;
    records_[entity_id] = rec;

    ZombieCommand fall{};
    fall.kind = ZombieCommandKind::TriggerCollapseRagdoll;
    fall.entity_id = entity_id;
    fall.coord = pos;
    fall.scalar_a = static_cast<float>(rec.turn_duration_sec);
    out_cmds.push_back(fall);

    ZombieCommand groan{};
    groan.kind = ZombieCommandKind::PlayPainGroan;
    groan.entity_id = entity_id;
    groan.int_param = 7;
    out_cmds.push_back(groan);

    ZombieCommand tint{};
    tint.kind = ZombieCommandKind::UpdateBluingVisual;
    tint.entity_id = entity_id;
    tint.scalar_a = rec.bluing_progress;
    tint.int_param = 1;
    out_cmds.push_back(tint);
    return true;
}

bool ZombieOutbreakEngine::infect_npc(uint64_t entity_id, const Vec3f& pos, std::vector<ZombieCommand>& out_cmds) {
    return collapse_npc_to_meat(entity_id, pos, rand_uniform(cfg_.min_turn_sec, cfg_.max_turn_sec), out_cmds);
}

bool ZombieOutbreakEngine::infect_npc_with_duration(
    uint64_t entity_id,
    const Vec3f& pos,
    double duration_sec,
    std::vector<ZombieCommand>& out_cmds) {
    return collapse_npc_to_meat(entity_id, pos, duration_sec, out_cmds);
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
    rec.city_role = CityPedRole::Zombie;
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
    bool force_down_from_low_hp,
    std::vector<ZombieCommand>& out_cmds) {
    auto zit = records_.find(zombie_id);
    if (zit == records_.end() || zit->second.stage != PedInfectionStage::TurnedZombie) {
        return false;
    }
    if (npc_id == 0 || npc_id == zombie_id) return false;

    auto nit = records_.find(npc_id);
    if (nit != records_.end() &&
        (nit->second.stage == PedInfectionStage::TurnedZombie || nit->second.stage == PedInfectionStage::BittenTurning)) {
        return false;
    }

    // Create/update living survivor record with 3..6 bite collapse threshold
    TrackedPedRecord& victim = records_[npc_id];
    if (victim.entity_id == 0) {
        victim.entity_id = npc_id;
        victim.stage = PedInfectionStage::WoundedSurvivor;
        victim.city_role = CityPedRole::Survivor;
        victim.bites_to_collapse = rand_int(cfg_.min_npc_bites_to_collapse, cfg_.max_npc_bites_to_collapse);
    }
    victim.last_pos = npc_pos;
    victim.last_seen_sec = sim_time_sec_;
    if (victim.stage == PedInfectionStage::Healthy) {
        victim.stage = PedInfectionStage::WoundedSurvivor;
    }
    if (victim.bites_to_collapse < cfg_.min_npc_bites_to_collapse) {
        victim.bites_to_collapse = rand_int(cfg_.min_npc_bites_to_collapse, cfg_.max_npc_bites_to_collapse);
    }

    const ZombieTierSpec spec = tier_spec(zit->second.tier);
    zit->second.bite_cooldown_sec = spec.bite_cooldown_sec;
    // Heavy zombie bite counts as 2 bites against a regular human!
    victim.bites_taken += (zit->second.tier == ZombieTier::Heavy) ? 2 : 1;

    if (force_down_from_low_hp || victim.bites_taken >= victim.bites_to_collapse) {
        return collapse_npc_to_meat(npc_id, npc_pos, rand_uniform(cfg_.min_turn_sec, cfg_.max_turn_sec), out_cmds);
    }

    // Still standing & fighting back — just emit pain groan!
    ZombieCommand groan{};
    groan.kind = ZombieCommandKind::PlayPainGroan;
    groan.entity_id = npc_id;
    groan.int_param = 6;
    out_cmds.push_back(groan);
    return true;
}

bool ZombieOutbreakEngine::register_headshot_on_zombie(uint64_t zombie_id, std::vector<ZombieCommand>& out_cmds) {
    auto it = records_.find(zombie_id);
    if (it == records_.end() || it->second.stage != PedInfectionStage::TurnedZombie) {
        return false;
    }
    const ZombieTierSpec spec = tier_spec(it->second.tier);
    it->second.headshots_taken += 1;
    if (spec.headshots_to_kill > 1 && it->second.headshots_taken >= spec.headshots_to_kill) {
        ZombieCommand kill{};
        kill.kind = ZombieCommandKind::KillHeavyZombieHeadshot;
        kill.entity_id = zombie_id;
        kill.tier = it->second.tier;
        out_cmds.push_back(kill);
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

    // Index live samples & separate living meat vs downed bleeding corpses!
    std::unordered_map<uint64_t, const PedSample*> sample_map;
    sample_map.reserve(nearby_peds.size() + 8);
    std::vector<const PedSample*> living_targets;
    living_targets.reserve(nearby_peds.size());

    struct FeastCorpse {
        uint64_t entity_id;
        Vec3f pos;
    };
    std::vector<FeastCorpse> feast_corpses;

    for (const auto& s : nearby_peds) {
        if (s.entity_id == 0) continue;
        sample_map[s.entity_id] = &s;
        const auto rec_it = records_.find(s.entity_id);

        // If a wounded survivor got killed by zombies, turn their fresh corpse into feastable meat!
        if (!s.alive) {
            if (rec_it != records_.end() && rec_it->second.stage == PedInfectionStage::WoundedSurvivor) {
                collapse_npc_to_meat(s.entity_id, s.pos, rand_uniform(cfg_.min_turn_sec, cfg_.max_turn_sec), out_cmds);
            }
            continue;
        }

        const bool is_zombie_or_downed =
            (rec_it != records_.end() &&
             (rec_it->second.stage == PedInfectionStage::TurnedZombie ||
              rec_it->second.stage == PedInfectionStage::BittenTurning));
        if (!is_zombie_or_downed) {
            living_targets.push_back(&s);
        }
    }

    // Gather all downed bleeding corpses (BittenTurning) available for greedy feasting!
    for (const auto& kv : records_) {
        if (kv.second.stage == PedInfectionStage::BittenTurning) {
            feast_corpses.push_back({kv.second.entity_id, kv.second.last_pos});
        }
    }

    std::vector<uint64_t> to_erase;
    // REVIEW-01 P0-05 FIX: Never insert into records_ while iterating records_ (rehash invalidates range-for iterator!)
    struct DeferredNpcBite {
        uint64_t zombie_id = 0;
        uint64_t npc_id = 0;
        Vec3f pos{};
        bool low_hp = false;
    };
    std::vector<DeferredNpcBite> deferred_npc_bites;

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
            if (!ps.alive && rec.stage == PedInfectionStage::Healthy) {
                to_erase.push_back(rec.entity_id);
                continue;
            }
        } else {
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

        // Healthy / Wounded living survivors: handled by native combat vs ZOMBIE relationship group
        if (rec.stage == PedInfectionStage::Healthy || rec.stage == PedInfectionStage::WoundedSurvivor) {
            continue;
        }

        // --- Stage A: Downed bleeding body / corpse being eaten (5..120s -> turns into zombie!) ---
        if (rec.stage == PedInfectionStage::BittenTurning) {
            rec.turn_elapsed_sec += dt;
            const double dur = std::max(cfg_.min_turn_sec, rec.turn_duration_sec);
            rec.bluing_progress = static_cast<float>(std::clamp(rec.turn_elapsed_sec / dur, 0.0, 1.0));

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

            rec.next_groan_sec -= dt;
            if (rec.next_groan_sec <= 0.0) {
                rec.next_groan_sec = rand_uniform(2.2, 4.0);
                ZombieCommand groan{};
                groan.kind = ZombieCommandKind::PlayPainGroan;
                groan.entity_id = rec.entity_id;
                groan.int_param = (rec.bluing_progress > 0.6f) ? 11 : 6;
                out_cmds.push_back(groan);
            }

            rec.next_ragdoll_refresh_sec -= dt;
            if (rec.next_ragdoll_refresh_sec <= 0.0 && (dur - rec.turn_elapsed_sec) > 1.5) {
                rec.next_ragdoll_refresh_sec = 4.5;
                ZombieCommand fall{};
                fall.kind = ZombieCommandKind::TriggerCollapseRagdoll;
                fall.entity_id = rec.entity_id;
                fall.coord = rec.last_pos;
                fall.scalar_a = static_cast<float>(std::min(dur - rec.turn_elapsed_sec, 6.0));
                out_cmds.push_back(fall);
            }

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
                    rec.turn_elapsed_sec = dur;
                }
            }
            continue;
        }

        // --- Stage B: Greedy Meat-Eating Zombie AI («тупой жадный алгоритм на мясо») ---
        if (rec.stage == PedInfectionStage::TurnedZombie) {
            const ZombieTierSpec spec = tier_spec(rec.tier);
            if (rec.bite_cooldown_sec > 0.0) {
                rec.bite_cooldown_sec = std::max(0.0, rec.bite_cooldown_sec - dt);
            }
            if (rec.feast_sound_timer_sec > 0.0) {
                rec.feast_sound_timer_sec = std::max(0.0, rec.feast_sound_timer_sec - dt);
            }

            // 1. Find nearest living target (player or standing survivor)
            const PedSample* best_living = nullptr;
            float best_living_dist = std::numeric_limits<float>::max();
            for (const PedSample* cand : living_targets) {
                if (cand->entity_id == rec.entity_id) continue;
                const float d = distance_3d(rec.last_pos, cand->pos);
                const float eff_sight = cand->in_interior ? (spec.sight_range_m * 0.45f) : spec.sight_range_m;
                if (d <= eff_sight && d < best_living_dist) {
                    best_living_dist = d;
                    best_living = cand;
                }
            }

            // 2. Find nearest downed bleeding corpse («свежее мясо» before it turns!)
            const FeastCorpse* best_corpse = nullptr;
            float best_corpse_dist = std::numeric_limits<float>::max();
            for (const auto& fc : feast_corpses) {
                if (fc.entity_id == rec.entity_id) continue;
                const float d = distance_3d(rec.last_pos, fc.pos);
                if (d <= cfg_.feast_detect_radius_m && d < best_corpse_dist) {
                    best_corpse_dist = d;
                    best_corpse = &fc;
                }
            }

            // 3. Pure greedy meat choice:
            //    - If a downed bleeding corpse is CLOSER than any living target (and nobody living is right
            //      in our face < 4.5m), rush to the corpse and FEAST on it!
            //    - Otherwise, if a living target is closer (e.g., player walks nearer!), chase the living target!
            const bool choose_feast =
                (best_corpse != nullptr) &&
                (best_living == nullptr || (best_corpse_dist < best_living_dist && best_living_dist > 4.5f));

            if (choose_feast) {
                rec.ai_state = ZombieAiState::Feasting;
                rec.target_entity_id = best_corpse->entity_id;
                rec.target_pos = best_corpse->pos;

                ZombieCommand feast{};
                feast.kind = ZombieCommandKind::OrderFeastOnCorpse;
                feast.entity_id = rec.entity_id;
                feast.target_entity_id = best_corpse->entity_id;
                feast.tier = rec.tier;
                feast.coord = best_corpse->pos;
                feast.scalar_a = (best_corpse_dist <= 1.8f) ? 0.0f : spec.chase_blend_ratio;
                out_cmds.push_back(feast);

                if (best_corpse_dist <= 2.2f && rec.feast_sound_timer_sec <= 0.0) {
                    rec.feast_sound_timer_sec = rand_uniform(2.0, 3.8);
                    ZombieCommand chomp{};
                    chomp.kind = ZombieCommandKind::PlayPainGroan;
                    chomp.entity_id = rec.entity_id;
                    chomp.int_param = 9;
                    out_cmds.push_back(chomp);
                }
                continue;
            }

            if (best_living != nullptr) {
                rec.target_entity_id = best_living->entity_id;
                rec.target_pos = best_living->pos;
                rec.search_timer_sec = 8.0;

                if (best_living_dist <= spec.bite_range_m) {
                    rec.ai_state = ZombieAiState::AttackBite;
                    // Hero bites ONLY from real melee hit attribution (never proximity!).
                    // Close-range melee scuffle against standing NPC contributes 1 bite toward their 3..6 collapse.
                    if (!best_living->is_hero && best_living_dist <= 1.45f &&
                        rec.bite_cooldown_sec <= 0.0 && !best_living->in_vehicle) {
                        const bool low_hp = (best_living->max_health > 0 &&
                                             best_living->health > 0 &&
                                             best_living->health * 100 <= best_living->max_health * 35);
                        deferred_npc_bites.push_back({rec.entity_id, best_living->entity_id, best_living->pos, low_hp});
                    }
                    ZombieCommand combat{};
                    combat.kind = ZombieCommandKind::OrderCombatEntity;
                    combat.entity_id = rec.entity_id;
                    combat.target_entity_id = best_living->entity_id;
                    combat.tier = rec.tier;
                    combat.coord = best_living->pos;
                    combat.scalar_a = spec.chase_blend_ratio;
                    out_cmds.push_back(combat);
                } else {
                    rec.ai_state = ZombieAiState::Chase;
                    ZombieCommand chase{};
                    if (best_living_dist <= 32.0f) {
                        chase.kind = ZombieCommandKind::OrderCombatEntity;
                        chase.target_entity_id = best_living->entity_id;
                    } else {
                        chase.kind = ZombieCommandKind::OrderMoveToCoord;
                    }
                    chase.entity_id = rec.entity_id;
                    chase.tier = rec.tier;
                    chase.coord = best_living->pos;
                    chase.scalar_a = spec.chase_blend_ratio;
                    out_cmds.push_back(chase);
                }
                continue;
            }

            // 4. React to loudest audible noise event (gunshot / car / sprint)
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

            // 5. Search last known position
            if (rec.ai_state == ZombieAiState::Chase ||
                rec.ai_state == ZombieAiState::AttackBite ||
                rec.ai_state == ZombieAiState::Feasting ||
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

            // 6. Slow ambient wander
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
                wander.scalar_a = std::min(spec.chase_blend_ratio, 1.0f);
                out_cmds.push_back(wander);
            }
        }
    }

    for (uint64_t id : to_erase) {
        records_.erase(id);
    }
    // Apply deferred NPC bites AFTER iteration completes (zero iterator invalidation on rehash!)
    for (const auto& db : deferred_npc_bites) {
        register_zombie_bite_on_npc(db.zombie_id, db.npc_id, db.pos, db.low_hp, out_cmds);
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

bool ZombieOutbreakEngine::is_survivor(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return it != records_.end() && it->second.city_role == CityPedRole::Survivor &&
           (it->second.stage == PedInfectionStage::Healthy || it->second.stage == PedInfectionStage::WoundedSurvivor);
}

bool ZombieOutbreakEngine::is_classified(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return it != records_.end() && it->second.city_role != CityPedRole::Unassigned;
}

const TrackedPedRecord* ZombieOutbreakEngine::find_record(uint64_t entity_id) const {
    const auto it = records_.find(entity_id);
    return (it != records_.end()) ? &it->second : nullptr;
}

ZombieWorldStats ZombieOutbreakEngine::stats(HeroId active_hero) const {
    ZombieWorldStats st{};
    for (const auto& kv : records_) {
        if (kv.second.stage == PedInfectionStage::TurnedZombie) {
            ++st.active_zombies;
            if (kv.second.ai_state == ZombieAiState::Feasting) ++st.feasting_zombies;
        } else if (kv.second.stage == PedInfectionStage::BittenTurning) {
            ++st.turning_npcs;
        } else if (kv.second.city_role == CityPedRole::Survivor &&
                   (kv.second.stage == PedInfectionStage::Healthy || kv.second.stage == PedInfectionStage::WoundedSurvivor)) {
            ++st.armed_survivors;
        }
    }
    st.total_turned_session = total_turned_session_;
    st.total_bites_taken = total_bites_taken_;
    st.active_hero_bite_pct = heroes_[hero_index(active_hero)].bite_meter_pct;
    st.medkits = medkits_;
    st.player_noise_level = current_noise_level_;
    return st;
}

} // namespace zm
