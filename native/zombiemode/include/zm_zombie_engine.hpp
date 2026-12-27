#pragma once

#include "zm_save_engine.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace zm {

// Three severity tiers of zombies (scale HP, speed, bite damage, and green bite-meter fill).
enum class ZombieTier : uint8_t {
    Walker = 1, // Tier 1: fresh/common slow zombie
    Runner = 2, // Tier 2: fast sprinter attracted strongly by noise
    Brute  = 3, // Tier 3: heavy mutated zombie, high HP & bite severity, shrugs off flinch
};

enum class PedInfectionStage : uint8_t {
    Healthy = 0,
    BittenTurning = 1, // Fallen, groaning in pain, progressively turning blue (5..120s)
    TurnedZombie  = 2, // Active undead hunter
    Dead          = 3,
};

enum class ZombieAiState : uint8_t {
    Wander = 0,
    InvestigateNoise = 1,
    Chase = 2,
    AttackBite = 3,
    SearchLastKnown = 4,
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct ZombieTierSpec {
    ZombieTier tier = ZombieTier::Walker;
    const char* name_ru = "Обычный";
    int32_t max_health = 110;
    float move_rate = 1.0f;          // PED::SET_PED_MOVE_RATE_OVERRIDE
    float chase_blend_ratio = 1.35f; // TASK_GO_STRAIGHT_TO_COORD moveBlendRatio
    float sight_range_m = 28.0f;
    float hearing_mult = 1.0f;
    float bite_range_m = 2.15f;
    float bite_cooldown_sec = 2.0f;
    float bite_hp_damage = 12.0f;
    float bite_infection_pct = 18.0f; // Green bite-bar fill per bite
    bool ignore_bullet_flinch = false;
    bool resist_headshots = false;
};

struct PedSample {
    uint64_t entity_id = 0; // Stable runtime key (e.g. EntityGuid.lo)
    Vec3f pos{};
    bool alive = true;
    bool is_hero = false;
    HeroId hero_id = HeroId::Jason;
    bool in_interior = false;
    bool in_vehicle = false;
};

struct NoiseEvent {
    Vec3f pos{};
    float radius_m = 30.0f;
    float loudness = 1.0f; // 0..1
};

struct TrackedPedRecord {
    uint64_t entity_id = 0;
    PedInfectionStage stage = PedInfectionStage::Healthy;
    ZombieTier tier = ZombieTier::Walker;
    ZombieAiState ai_state = ZombieAiState::Wander;

    Vec3f last_pos{};
    Vec3f target_pos{};
    uint64_t target_entity_id = 0;

    // NPC infection chain (BittenTurning -> TurnedZombie over random 5..120s)
    double turn_elapsed_sec = 0.0;
    double turn_duration_sec = 0.0; // Strictly in [5.0, 120.0]
    float bluing_progress = 0.0f;   // 0.0 -> 1.0 cyanosis ramp
    double next_groan_sec = 0.0;
    double next_ragdoll_refresh_sec = 0.0;
    int last_visual_stage = 0;      // 0..4 discrete bluing milestones for adapter decals/tint

    // Active zombie runtime timers
    double bite_cooldown_sec = 0.0;
    double search_timer_sec = 0.0;
    double wander_timer_sec = 0.0;
    double last_seen_sec = 0.0;
    bool configured_in_world = false;
};

// Engine -> Adapter commands emitted on each tick (zero game dependencies in core!).
enum class ZombieCommandKind : uint8_t {
    TriggerCollapseRagdoll = 0, // Bitten NPC collapses to ground
    PlayPainGroan,              // Bitten NPC groans in pain
    UpdateBluingVisual,         // Progressive cyanosis / bluing stage (0..1)
    ConvertToZombie,            // Timer expired -> get up, apply zombie flags/tier/group
    OrderCombatEntity,          // Engage living ped or hero in melee/bite
    OrderMoveToCoord,           // Chase / investigate noise / wander to coord
    ApplyHeroBite,              // Apply HP damage + green bite bar to Jason/Lucia
    HeroSuccumbedToInfection,   // Hero hit 100% green bar -> lethal turn
    ReleaseTrackedPed,          // Despawned / too far -> clean up
};

struct ZombieCommand {
    ZombieCommandKind kind = ZombieCommandKind::PlayPainGroan;
    uint64_t entity_id = 0;
    uint64_t target_entity_id = 0;
    HeroId hero_id = HeroId::Jason;
    ZombieTier tier = ZombieTier::Walker;
    Vec3f coord{};
    float scalar_a = 0.0f; // bluing_progress | move_blend | bite_hp_damage
    float scalar_b = 0.0f; // bite_infection_pct | extra
    int32_t int_param = 0; // visual_stage (1..4) | groan_id
};

struct HeroInfectionState {
    float bite_meter_pct = 0.0f; // 0..100 green bite bar
    double bite_grace_sec = 0.0; // Short i-frame after a bite so one swing doesn't stack
    bool succumbed = false;
};

struct ZombieWorldStats {
    int active_zombies = 0;
    int turning_npcs = 0;
    int total_turned_session = 0;
    int total_bites_taken = 0;
    float active_hero_bite_pct = 0.0f;
    int medkits = 0;
    float player_noise_level = 0.0f; // 0..1 HUD indicator
};

struct ZombieEngineConfig {
    double min_turn_sec = 5.0;
    double max_turn_sec = 120.0;
    int max_active_zombies = 24;
    int max_turning_npcs = 16;
    float despawn_radius_m = 145.0f;
    float hero_bite_grace_sec = 1.4f;
    float npc_bite_range_m = 2.25f;
    int starting_medkits = 2;
};

class ZombieOutbreakEngine {
public:
    explicit ZombieOutbreakEngine(uint64_t rng_seed = 0x5A4D363031ULL, ZombieEngineConfig cfg = {});

    static ZombieTierSpec tier_spec(ZombieTier tier);
    static float distance_3d(const Vec3f& a, const Vec3f& b);
    static float distance_2d(const Vec3f& a, const Vec3f& b);

    void reset(uint64_t new_seed = 0);

    // Sync persisted hero infection & medkits when loading or saving a slot
    void load_hero_state(float jason_infection_pct, float lucia_infection_pct, int medkits);
    float hero_infection_pct(HeroId hero) const;
    int medkit_count() const { return medkits_; }
    void add_medkits(int delta);

    // 1 medkit COMPLETELY zeroes the active hero's green bite meter (user requirement)
    // Returns true if a medkit was consumed (when infection > 0 or hero_needs_hp).
    bool use_medkit(HeroId active_hero, bool hero_needs_hp);

    // Register a noise burst (gunshot, explosion, sprint, vehicle horn)
    void emit_noise(const NoiseEvent& noise);

    // Directly apply a custom-duration NPC infection (e.g. fast 12s demo in F5 test panel)
    bool infect_npc_with_duration(uint64_t entity_id, const Vec3f& pos, double duration_sec,
                                  std::vector<ZombieCommand>& out_cmds);

    // Directly infect a living NPC (from zombie bite or outbreak seed) -> starts 5..120s fall/groan/blue chain
    bool infect_npc(uint64_t entity_id, const Vec3f& pos, std::vector<ZombieCommand>& out_cmds);

    // Directly apply a simulated test bite to a hero (for F5 test panel)
    void simulate_hero_bite(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds);

    // Clear all tracked zombies & reset hero infection to 0% (for F5 test panel reset)
    void clear_outbreak_and_infection();

    // Directly spawn/promote a ped into an active zombie (e.g. Patient Zero ambient seed or F9 test wave)
    bool promote_to_zombie_now(uint64_t entity_id, const Vec3f& pos, ZombieTier tier,
                               std::vector<ZombieCommand>& out_cmds);

    // Explicitly report a verified combat hit from a zombie onto a hero (e.g. from engine damage native)
    bool register_zombie_bite_on_hero(uint64_t zombie_id, HeroId hero, std::vector<ZombieCommand>& out_cmds);

    // Explicitly report a verified combat hit from a zombie onto a living NPC
    bool register_zombie_bite_on_npc(uint64_t zombie_id, uint64_t npc_id, const Vec3f& npc_pos,
                                     std::vector<ZombieCommand>& out_cmds);

    // Main simulation step: ingests visible nearby ped snapshot and emits commands for the game adapter
    void tick(double dt_seconds,
              HeroId active_hero,
              const Vec3f& active_hero_pos,
              float current_player_noise,
              const std::vector<PedSample>& nearby_peds,
              std::vector<ZombieCommand>& out_cmds);

    bool is_zombie(uint64_t entity_id) const;
    bool is_turning(uint64_t entity_id) const;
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
    ZombieTier roll_zombie_tier();
    int count_stage(PedInfectionStage st) const;
    void apply_bite_to_hero(HeroId hero, ZombieTier tier, std::vector<ZombieCommand>& out_cmds);
};

} // namespace zm
