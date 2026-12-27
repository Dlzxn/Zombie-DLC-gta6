#pragma once

#include "zm_save_engine.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace zm {

// Four severity tiers of zombies:
//   1 = Shambler (Обычный — еле плетётся)
//   2 = Fast     (Быстрый — бегает)
//   3 = Sprinter (Бегунок — бегает ещё быстрее, острый слух)
//   4 = Heavy    (Тяжёлый — огромный толстый скин, очень живучий в тело, 2 пули в голову)
enum class ZombieTier : uint8_t {
    Shambler = 1,
    Fast     = 2,
    Sprinter = 3,
    Heavy    = 4,
    // Compatibility aliases for existing tests/code
    Walker   = 1,
    Runner   = 2,
    Brute    = 4,
};

enum class PedInfectionStage : uint8_t {
    Healthy         = 0, // Unclassified or healthy survivor
    WoundedSurvivor = 1, // Living survivor bitten 1..(N-1) times (needs 3..6 bites to collapse!)
    BittenTurning   = 2, // Downed bleeding body / corpse being eaten by nearby zombies (5..120s -> zombie)
    TurnedZombie    = 3, // Active undead hunter
    Dead            = 4, // Killed zombie (no longer active)
};

enum class CityPedRole : uint8_t {
    Unassigned = 0,
    Zombie     = 1, // 80% of city pedestrians
    Survivor   = 2, // 20% of city pedestrians (armed with pistol/bat/knife to defend themselves)
};

enum class ZombieAiState : uint8_t {
    Wander           = 0,
    InvestigateNoise = 1,
    Chase            = 2,
    AttackBite       = 3,
    Feasting         = 4, // Eating a downed/killed NPC corpse until it turns or living meat gets closer!
    SearchLastKnown  = 5,
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct ZombieTierSpec {
    ZombieTier tier = ZombieTier::Shambler;
    const char* name_ru = "Обычный";
    float incoming_damage_mult = 1.0f; // PED::_SET_TOTAL_PED_DAMAGE_MODIFIER (0.18f for Heavy!)
    float move_rate = 0.62f;           // PED::SET_PED_MOVE_RATE_OVERRIDE
    float chase_blend_ratio = 1.0f;    // TASK_GO_STRAIGHT_TO_COORD moveBlendRatio
    float sight_range_m = 28.0f;
    float hearing_mult = 1.0f;
    float bite_range_m = 2.15f;
    float bite_cooldown_sec = 2.1f;
    float bite_hp_damage = 10.0f;
    float bite_infection_pct = 16.0f;  // Green bite-bar fill per bite
    int headshots_to_kill = 1;         // Heavy = 2 headshots!
    bool ignore_bullet_flinch = false;
    bool resist_first_headshot = false;
};

struct PedSample {
    uint64_t entity_id = 0;
    Vec3f pos{};
    bool alive = true;
    bool is_hero = false;
    HeroId hero_id = HeroId::Jason;
    bool in_interior = false;
    bool in_vehicle = false;
    int32_t health = 100;
    int32_t max_health = 100;
};

struct NoiseEvent {
    Vec3f pos{};
    float radius_m = 30.0f;
    float loudness = 1.0f; // 0..1
};

struct TrackedPedRecord {
    uint64_t entity_id = 0;
    PedInfectionStage stage = PedInfectionStage::Healthy;
    CityPedRole city_role = CityPedRole::Unassigned;
    ZombieTier tier = ZombieTier::Shambler;
    ZombieAiState ai_state = ZombieAiState::Wander;

    Vec3f last_pos{};
    Vec3f target_pos{};
    uint64_t target_entity_id = 0;

    // Multi-bite survivor downfall (requires 3..6 bites or low HP to collapse!)
    int bites_taken = 0;
    int bites_to_collapse = 4; // Rolled in [3, 6]
    bool survivor_armed = false;

    // Heavy zombie 2-headshot tracking
    int headshots_taken = 0;

    // Downed corpse / NPC infection chain (BittenTurning -> TurnedZombie over random 5..120s)
    double turn_elapsed_sec = 0.0;
    double turn_duration_sec = 0.0; // Strictly in [5.0, 120.0]
    float bluing_progress = 0.0f;   // 0.0 -> 1.0 cyanosis ramp
    double next_groan_sec = 0.0;
    double next_ragdoll_refresh_sec = 0.0;
    int last_visual_stage = 0;

    // Active zombie runtime timers
    double bite_cooldown_sec = 0.0;
    double feast_sound_timer_sec = 0.0;
    double search_timer_sec = 0.0;
    double wander_timer_sec = 0.0;
    double last_seen_sec = 0.0;
    bool configured_in_world = false;
};

// Engine -> Adapter commands emitted on each tick (zero game dependencies in core!).
enum class ZombieCommandKind : uint8_t {
    TriggerCollapseRagdoll = 0, // Downed NPC collapses & stays pinned while zombies eat them
    PlayPainGroan,              // Groaning / eating sound
    UpdateBluingVisual,         // Progressive cyanosis / bluing stage (0..1)
    ConvertToZombie,            // Timer expired or 80% city director -> apply zombie tier/flags/group
    ConfigureArmedSurvivor,     // 20% city director -> equip pistol/bat/knife & combat-vs-zombies profile
    OrderCombatEntity,          // Engage living ped or hero in melee/bite
    OrderMoveToCoord,           // Chase / investigate noise / wander to coord
    OrderFeastOnCorpse,         // Greedy meat-eating: approach downed corpse and feast on it
    ApplyHeroBite,              // Apply HP damage + green bite bar to Jason/Lucia (real hit only!)
    HeroSuccumbedToInfection,   // Hero hit 100% green bar -> lethal turn
    KillHeavyZombieHeadshot,    // 2nd headshot on Tier 4 Heavy -> drop body/damage protection & kill
    ReleaseTrackedPed,          // Despawned / too far -> clean up
};

struct ZombieCommand {
    ZombieCommandKind kind = ZombieCommandKind::PlayPainGroan;
    uint64_t entity_id = 0;
    uint64_t target_entity_id = 0;
    HeroId hero_id = HeroId::Jason;
    ZombieTier tier = ZombieTier::Shambler;
    Vec3f coord{};
    float scalar_a = 0.0f; // bluing_progress | move_blend | bite_hp_damage | turn_duration
    float scalar_b = 0.0f; // bite_infection_pct
    int32_t int_param = 0; // visual_stage (1..4) | groan_id | weapon_roll
};

struct HeroInfectionState {
    float bite_meter_pct = 0.0f; // 0..100 green bite bar
    double bite_grace_sec = 0.0;
    bool succumbed = false;
};

struct ZombieWorldStats {
    int active_zombies = 0;
    int turning_npcs = 0;
    int feasting_zombies = 0;
    int armed_survivors = 0;
    int total_turned_session = 0;
    int total_bites_taken = 0;
    float active_hero_bite_pct = 0.0f;
    int medkits = 0;
    float player_noise_level = 0.0f;
};

struct ZombieEngineConfig {
    double min_turn_sec = 5.0;
    double max_turn_sec = 120.0;
    int min_npc_bites_to_collapse = 3;
    int max_npc_bites_to_collapse = 6;
    float zombie_city_ratio = 0.80f;  // 80% zombies, 20% armed survivors
    int max_active_zombies = 36;
    int max_turning_npcs = 16;
    int max_armed_survivors = 14;
    float despawn_radius_m = 145.0f;
    float hero_bite_grace_sec = 1.4f;
    float feast_detect_radius_m = 26.0f;
    int starting_medkits = 2;
};

class ZombieOutbreakEngine {
public:
    explicit ZombieOutbreakEngine(uint64_t rng_seed = 0x5A4D363031ULL, ZombieEngineConfig cfg = {});

    static ZombieTierSpec tier_spec(ZombieTier tier);
    static float distance_3d(const Vec3f& a, const Vec3f& b);
    static float distance_2d(const Vec3f& a, const Vec3f& b);

    void reset(uint64_t new_seed = 0);

    void load_hero_state(float jason_infection_pct, float lucia_infection_pct, int medkits);
    float hero_infection_pct(HeroId hero) const;
    int medkit_count() const { return medkits_; }
    void add_medkits(int delta);

    // 1 medkit COMPLETELY zeroes the active hero's green bite meter
    bool use_medkit(HeroId active_hero, bool hero_needs_hp);

    void emit_noise(const NoiseEvent& noise);

    // City 80/20 Population Director: classifies a newly seen outdoor ambient ped into
    // 80% Zombie (mixed tiers 1..4) or 20% Armed Survivor (pistol/bat/knife).
    CityPedRole classify_city_ped(uint64_t entity_id, const Vec3f& pos, bool in_vehicle,
                                  std::vector<ZombieCommand>& out_cmds);

    // Immediately collapse an NPC into downed bleeding meat (5..120s turn timer)
    bool infect_npc(uint64_t entity_id, const Vec3f& pos, std::vector<ZombieCommand>& out_cmds);
    bool infect_npc_with_duration(uint64_t entity_id, const Vec3f& pos, double duration_sec,
                                  std::vector<ZombieCommand>& out_cmds);

    // Directly promote a ped into an active zombie of a given tier
    bool promote_to_zombie_now(uint64_t entity_id, const Vec3f& pos, ZombieTier tier,
                               std::vector<ZombieCommand>& out_cmds);

    // Explicitly register an armed living survivor (e.g. from F5 test panel)
    bool register_armed_survivor(uint64_t entity_id, const Vec3f& pos, std::vector<ZombieCommand>& out_cmds);

    // Simulate hero bite (F5 test panel) & full reset
    void simulate_hero_bite(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds);
    void clear_outbreak_and_infection();

    // Real melee hit attribution from game engine
    bool register_zombie_bite_on_hero(uint64_t zombie_id, HeroId hero, std::vector<ZombieCommand>& out_cmds);

    // Living NPC takes a bite: needs 3..6 bites (or low HP) to collapse into downed meat!
    bool register_zombie_bite_on_npc(uint64_t zombie_id, uint64_t npc_id, const Vec3f& npc_pos,
                                     bool force_down_from_low_hp, std::vector<ZombieCommand>& out_cmds);

    // Report a headshot hit on a Heavy (Tier 4) zombie -> returns true on 2nd headshot (lethal!)
    bool register_headshot_on_zombie(uint64_t zombie_id, std::vector<ZombieCommand>& out_cmds);

    void tick(double dt_seconds,
              HeroId active_hero,
              const Vec3f& active_hero_pos,
              float current_player_noise,
              const std::vector<PedSample>& nearby_peds,
              std::vector<ZombieCommand>& out_cmds);

    bool is_zombie(uint64_t entity_id) const;
    bool is_turning(uint64_t entity_id) const;
    bool is_survivor(uint64_t entity_id) const;
    bool is_classified(uint64_t entity_id) const;
    const TrackedPedRecord* find_record(uint64_t entity_id) const;
    const std::unordered_map<uint64_t, TrackedPedRecord>& records() const { return records_; }
    ZombieWorldStats stats(HeroId active_hero) const;
    const ZombieEngineConfig& config() const { return cfg_; }

private:
    ZombieEngineConfig cfg_{};
    uint64_t rng_state_ = 0x5A4D363031ULL;
    double sim_time_sec_ = 0.0;

    HeroInfectionState heroes_[2]{};
    int medkits_ = 2;
    float current_noise_level_ = 0.0f;
    int total_turned_session_ = 0;
    int total_bites_taken_ = 0;

    std::unordered_map<uint64_t, TrackedPedRecord> records_;
    std::vector<NoiseEvent> pending_noises_;

    uint64_t next_u64();
    double rand_uniform(double lo, double hi);
    int rand_int(int lo, int hi);
    ZombieTier roll_zombie_tier(bool allow_heavy = true);
    int count_stage(PedInfectionStage st) const;
    int count_role(CityPedRole role) const;
    void apply_bite_to_hero(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds);
    bool collapse_npc_to_meat(uint64_t entity_id, const Vec3f& pos, double duration_sec,
                              std::vector<ZombieCommand>& out_cmds);
};

} // namespace zm
