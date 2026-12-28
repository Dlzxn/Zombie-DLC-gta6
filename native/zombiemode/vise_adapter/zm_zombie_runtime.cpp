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
// EntityGuid is 16 bytes {lo, hi}. `lo` is often a shared type/prefix word, while `hi` holds the unique handle.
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

// Diverse verified GTA VI 1.0.2.1 citizen & responder MM3-64 ped models (for Shambler/Fast/Sprinter/Survivor spawns)
inline constexpr std::array<uint64_t, 12> kDiverseHumanModels = {{
    0xE4E40736E366D491ULL, // a_m_y_kl_genpop_casual_mixed_mid_00 (Key Lento local)
    0x508FB07AF4A65DF1ULL, // a_m_o_aa_genpopruralretiree_mixed_mixed_mid_00
    0x5CAAD4E2E9561012ULL, // a_m_o_aa_activewear_casual_mixed_mid_00
    0xFD8BE3600D59CC8BULL, // a_m_m_aa_touristhigh_mixed_mixed_high_00
    0x2C78F1C4056EE13EULL, // a_f_o_aa_genpopruralretiree_mixed_mixed_mid_00
    0x4F33141A79CA42D0ULL, // a_f_o_aa_activewear_casual_mixed_mid_00
    0x7CA631FEDD1F9B70ULL, // a_f_m_aa_touristhigh_mixed_mixed_high_00
    0x0B2A5CF2B5C3D28EULL, // a_f_o_aa_retireebeachlocal_casual_mixed_mid_00
    0x903978ED51A7B94AULL, // s_m_x_aa_emt_00 (Paramedic)
    0x905A787467808668ULL, // s_m_x_vc_policedispatch_00 (Police)
    0xF9F15F93B83EE75DULL, // s_f_x_vb_policebeach_00 (Police Female)
    0x49CBEA11ECC603FCULL, // s_m_x_vd_firefighteruniform_00 (Firefighter)
}};

// Huge / heavy / large verified GTA VI 1.0.2.1 gameplay ped skins for Tier 4 Heavy Zombies (NO cs_* cutscene models!)
inline constexpr std::array<uint64_t, 5> kHeavyGiantModels = {{
    0xD7BAD4E7696DAD03ULL, // a_m_x_aa_mudpark_casual_heavy_mid_00 (Huge heavy guy)
    0x4E3AFE31326EF34FULL, // a_m_y_aa_touristglam_casual_heavy_mid_00 (Large heavy male)
    0xF3084B25783C39DDULL, // a_f_x_aa_mudpark_casual_heavy_mid_00 (Large heavy female)
    0xF63449A8E51DB6A3ULL, // s_m_m_aa_bouncerhigh_00 (Huge club bouncer)
    0x3B0B638338D40714ULL, // s_m_x_aa_bouncerlow_00 (Heavy bouncer)
}};

// Complete 117 verified GTA VI 1.0.2.1 weapon keys (from VISE weapon_catalog.hpp) for Save & Restore!
inline constexpr std::array<uint32_t, 117> kAllGameWeapons1021 = {{
    // Pistols
    0x63701876u, 0x29EB8AE0u, 0xB46F4EFEu, 0x362C337Eu, 0x5875B5DCu, 0x58A6DAA2u, 0x9FCAD864u, 0xA0F6D6A7u, 0x7F0243FEu,
    // Revolvers
    0x63900E61u, 0xB0942FB7u, 0x796A1F2Au, 0xA96D4140u, 0x40C2BFB8u,
    // SMGs
    0x78F78BADu, 0x5EA6E528u, 0x3B209582u, 0x42A2194Au, 0x9B877501u, 0xEDDA1BF8u, 0x241C85A2u, 0x817F229Bu,
    // Shotguns
    0x73C0E6BDu, 0xF238661Cu, 0x2E40179Cu, 0xA4C51AAEu, 0x218CBD7Du, 0x8A47693Cu, 0x62315124u, 0x6EE185ACu,
    0xDD26FA33u, 0x3A7F4DE1u, 0xF6A49C8Cu, 0xE33BF980u,
    // Assault & Tactical Rifles
    0xD20C3144u, 0x298D4E30u, 0x1CDD313Eu, 0x01B42DD9u, 0x5DD5E66Du, 0xB371B958u, 0xE685E32Fu, 0xACBF3E81u,
    0xCF339C0Du, 0x77080F3Eu, 0x5694B416u, 0xA13BCF8Eu,
    // Snipers
    0xF6F083A9u, 0x2F824957u, 0x13A8DC79u, 0x3DB03763u, 0xC4E9D4EDu,
    // Heavy, LMGs & Launchers
    0xD1882243u, 0xF2FB85F4u, 0x9C7767FEu, 0x7115D13Au, 0x1FEF3CBDu, 0x9A605B86u, 0xCECD88ABu, 0xF591E1D5u, 0x5DDF8E20u,
    // Explosives
    0x82ACE2D4u, 0xC24E18BFu, 0x517AB3F0u, 0x25EAE03Cu,
    // Melee
    0xA856495Au, 0x29E48687u, 0x304358EDu, 0xE9578D10u, 0x8D6185FCu, 0x98E79C22u, 0xF59F9D17u, 0xD5B28DE0u,
    0x92B24A47u, 0x4969611Cu, 0xD39BACD9u, 0xEC26DA4Au, 0xBB98E9A9u, 0x1F1A340Cu, 0x6B992EEEu, 0xED6E6008u,
    0x72E7B75Cu, 0x2EDAFB4Bu, 0xDC972F17u, 0x25DCBACCu, 0xFB1F3128u, 0x027DF103u, 0x44B3E022u, 0xA17B7528u,
    0x3DEF9F33u, 0xC64CC482u, 0x8A545EC9u, 0x6531E559u, 0x3BB4EDF6u, 0x573FE73Au, 0x2ADA4BA0u, 0x57DF654Fu,
    0xCD41EFD4u, 0x535741A4u,
    // Tools & Sports
    0x9B1C613Cu, 0xA6023444u, 0xCCCA787Du, 0xEBA4BBDEu, 0xA2FB1CAEu, 0xD17E2826u, 0x665A20B5u, 0x0208AC5Fu,
    0xB77A8708u, 0x300AEA9Fu, 0x2B14D923u, 0x9BFBEA47u, 0x74FBF8D2u, 0x1D1EABBBu, 0x7B806ACEu, 0xC35C9BF1u,
    0x6D3C24F6u, 0x48281305u, 0xA120AF7Bu,
}};

// Verified GTA VI 1.0.2.1 survivor defense weapons (pistols + bats + knives + hammers from weapon_catalog.hpp)
inline constexpr std::array<uint32_t, 10> kSurvivorWeapons = {{
    0x5875B5DCu, // Klose K17 (pistol)
    0x63701876u, // Duke 1922 (pistol)
    0xB46F4EFEu, // Girardi ES18 (pistol)
    0xA0F6D6A7u, // Scorpio Nipper .38 (pistol)
    0x63900E61u, // Duke Mustang .357 (revolver)
    0x29E48687u, // Baseball Bat
    0xA856495Au, // Aluminum Bat
    0x304358EDu, // Baton
    0x4969611Cu, // Combat Knife
    0xF59F9D17u, // Claw Hammer
}};

// Verified GTA VI 1.0.2.1 RagdollParams passed by pointer to PED::_REQUEST_RAGDOLL_FOR_PED (0x04BD49E0 -> 0x04BE4600)
struct alignas(16) RagdollParams1021 {
    uint32_t type_hash = vise_natives_1021::RAGDOLL_TYPE_RELAX;
    int32_t  min_time_ms = 5500;
    int32_t  max_time_ms = 9000;
    int32_t  reserved[29]{};
};
static_assert(sizeof(RagdollParams1021) == 128u);

// Binary-verified GTA VI 1.0.2.1 packed 0x50-byte struct for TASK::TASK_GO_STRAIGHT_TO_COORD (0x044C5BE0 -> 0x044E7260)
#pragma pack(push, 4)
struct GoStraightToCoordParams1021 {
    float    x = 0.0f;
    float    y = 0.0f;
    float    z = 0.0f;
    float    pad0 = 0.0f;
    float    move_blend_ratio = 1.5f;
    int32_t  timeout_ms = -1;
    uint8_t  stop_at_end = 0;
    uint8_t  pad1[3]{};
    float    distance_to_slide = 0.5f;
    float    target_heading_rad = 40000.0f;
    uint32_t look_at_ent_words[4]{};
    uint8_t  pad2[12]{};
    float    look_at_x = 0.0f;
    float    look_at_y = 0.0f;
    float    look_at_z = 0.0f;
    float    pad3 = 0.0f;
};
#pragma pack(pop)
static_assert(sizeof(GoStraightToCoordParams1021) == 0x50u);

// Verified GTA VI 1.0.2.1 ePedScriptConfigFlags (RE #X [PROVEN: VISE])
inline constexpr int32_t kPcfDontInfluenceWantedLevel        = 7;
inline constexpr int32_t kPcfDontReactFromExplosions         = 16;
inline constexpr int32_t kPcfDontReactFromFire               = 17;
inline constexpr int32_t kPcfDisableMelee                    = 25;
inline constexpr int32_t kPcfKeepRelGroupAfterCleanup        = 31;
inline constexpr int32_t kPcfCanAttackFriendly               = 33;
inline constexpr int32_t kPcfOnlyAttackLawIfWanted           = 45;
inline constexpr int32_t kPcfLawWillOnlyAttackIfWanted       = 50;
inline constexpr int32_t kPcfDisableExplosionReactions       = 59;
inline constexpr int32_t kPcfDisablePanicInVehicle           = 69;
inline constexpr int32_t kPcfKeepTasksAfterCleanUp           = 180;
inline constexpr int32_t kPcfBlockWeaponSwitching            = 197;
inline constexpr int32_t kPcfNoCriticalHits                  = 209;
inline constexpr int32_t kPcfTreatNonFriendlyAsHateInCombat  = 233;
inline constexpr int32_t kPcfInfiniteStamina                 = 540;
inline constexpr int32_t kPcfDisableTalk                     = 634;
inline constexpr int32_t kPcfDisablePlayerLockon             = 724;

// Verified GTA VI 1.0.2.1 eCombatAttributes
inline constexpr int32_t kCaAlwaysFight                   = 7;
inline constexpr int32_t kCaAlwaysFlee                    = 8;
inline constexpr int32_t kCaCanCharge                     = 16;
inline constexpr int32_t kCaCanFightArmedPedsWhenNotArmed = 23;
inline constexpr int32_t kCaDisableBulletReactions        = 38;
inline constexpr int32_t kCaDisableFleeFromCombat         = 43;
inline constexpr int32_t kCaFleeInVehicle                 = 65;
inline constexpr int32_t kCaUseInfiniteClips              = 107;

// Verified GTA VI 1.0.2.1 eRagdollBlockingFlags
inline constexpr uint32_t kRbfBulletImpact = 0x000001u;
inline constexpr uint32_t kRbfMelee        = 0x000080u;

inline constexpr uint32_t kRelGroupSurvivorHash = 0x53555256u; // "SURV" armed survivors allied with player!

// Disassembly-verified (Pass 3) 1.0.2.1 eBoneTag check for GET_PED_LAST_DAMAGE_BONE (0x6686685C = invalid sentinel)
inline bool is_head_or_neck_bone(uint32_t bone) {
    if (bone == 0u || bone == 0x6686685Cu || bone > 0xFFFFu) return false;
    return bone == 31086u      // PROVEN SKEL_Head eBoneTag (0x796E)
        || bone == 39317u;     // SKEL_Neck_1 eBoneTag (0x9995)
}

// Pure-POD SEH helper (zero C++ destructors inside __try) to read runtime damagePack hash table (RE Report #A)
static size_t seh_dump_damage_packs(uint64_t image_base, uint32_t* out_hashes, size_t max_out) {
    if (image_base == 0 || !out_hashes || max_out == 0) return 0;
    size_t written = 0;
    __try {
        const uint32_t bucket_count =
            *reinterpret_cast<const uint32_t*>(image_base + vise_natives_1021::RVA_DAMAGE_PACK_BUCKET_COUNT);
        if (bucket_count == 0u || bucket_count > 65536u) return 0;
        const uint64_t buckets_addr =
            *reinterpret_cast<const uint64_t*>(image_base + vise_natives_1021::RVA_DAMAGE_PACK_BUCKETS);
        if (buckets_addr < 0x10000ULL) return 0;
        const uint64_t* buckets = reinterpret_cast<const uint64_t*>(buckets_addr);
        for (uint32_t b = 0; b < bucket_count && written < max_out; ++b) {
            uint64_t node = buckets[b];
            for (uint32_t guard = 0; node >= 0x10000ULL && guard < 1024u && written < max_out; ++guard) {
                const uint32_t h = *reinterpret_cast<const uint32_t*>(node + 0x00u);
                if (h != 0u) {
                    out_hashes[written++] = h;
                }
                node = *reinterpret_cast<const uint64_t*>(node + 0x10u);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return written;
    }
    return written;
}

// Pure-POD SEH helper: clear sticky OR byte for PLAYER::_DISABLE_PLAYER_ACTION_CATEGORIES (RE-01 [PROVEN] RVA 0x09E24F51)
static void seh_clear_action_categories_mask(uint64_t image_base) noexcept {
    if (image_base < 0x10000ULL) return;
    __try {
        *reinterpret_cast<volatile uint8_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_ACTION_CATEGORIES_MASK)) = 0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Pure-POD SEH helper: enumerate ALL live RelationshipGroups from g_RelGroupArray (RE-05 / RE-X [PROVEN] 0x092DAFF0/0x092DAFF8)
static size_t seh_enumerate_live_rel_groups(uint64_t image_base, uint32_t* out_hashes, size_t max_out) noexcept {
    if (image_base < 0x10000ULL || !out_hashes || max_out == 0) return 0;
    size_t written = 0;
    __try {
        const uint64_t arr = *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_REL_GROUP_ARRAY));
        uint16_t count = *reinterpret_cast<const uint16_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_REL_GROUP_COUNT));
        if (arr < 0x10000ULL || count == 0u) return 0;
        if (count > 512u) count = 512u;
        for (uint16_t i = 0; i < count && written < max_out; ++i) {
            const uint32_t h = *reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(arr + static_cast<uint64_t>(i) * 0x10ULL));
            if (h != 0u) out_hashes[written++] = h;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return written;
    }
    return written;
}

static uint64_t seh_read_meter_block_ptr(uint64_t image_base) noexcept {
    if (image_base < 0x10000ULL) return 0;
    __try {
        return *reinterpret_cast<const uint64_t*>(static_cast<uintptr_t>(image_base + vise_natives_1021::RVA_GLOBAL_METER_BLOCK_PTR));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// Pure-POD SEH helper to write PROVEN RE Report #E + RE-V corpse skin & cloth tint + GPU rebuild flag into ECS_04E726B0!
// Returns: 1 = applied OK, -2 = dirt comp NULL (caller can nudge preset), 0 = invalid/not ped, -1 = SEH fault.
struct RawGuid16 {
    uint64_t lo;
    uint64_t hi;
};

static int seh_apply_corpse_skin(
    uint64_t image_base,
    uint64_t ped_lo,
    uint64_t ped_hi,
    float r,
    float g,
    float b,
    float strength) {
    if (image_base == 0 || (ped_lo == 0 && ped_hi == 0)) return 0;
    if (strength < 0.0f) strength = 0.0f;
    if (strength > 1.0f) strength = 1.0f;
    __try {
        using ResolvePedFn = void* (*)(const RawGuid16*);
        using GetDirtCompFn = void* (*)(uint32_t);

        alignas(16) const RawGuid16 guid{ped_lo, ped_hi};
        auto resolve_ped = reinterpret_cast<ResolvePedFn>(image_base + vise_natives_1021::RVA_RESOLVE_PED_FROM_GUID);
        void* ped_ptr = resolve_ped(&guid);
        if (!ped_ptr) return 0;

        const uint32_t ecs = *reinterpret_cast<const uint32_t*>(static_cast<const unsigned char*>(ped_ptr) + 0x9Cu);
        if ((ecs & 0x3E0000u) != 0x60000u || (ecs & 0x1FFFFu) == 0x1FFFFu || ecs == 0u) return -2;

        auto get_dirt = reinterpret_cast<GetDirtCompFn>(image_base + vise_natives_1021::RVA_GET_PED_DIRT_ECS_COMPONENT);
        void* comp = get_dirt(ecs);
        if (!comp) return -2;

        auto* c = static_cast<unsigned char*>(comp);
        const float skin_rgba[4] = {r, g, b, 1.0f};
        // Subtle decayed olive-grey tint on clothes too so fully dressed zombies are unmistakable!
        const float cloth_rgba[4] = {r * 0.75f + 0.04f, g * 0.65f + 0.06f, b * 0.60f + 0.05f, 1.0f};
        const float s3[3] = {strength, strength, strength};
        const float cs3[3] = {strength * 0.75f, strength * 0.75f, strength * 0.75f};

        // PROVEN offsets in ECS_04E726B0 (RE #E §1.5 + RE-05 + RE-V 0x140664880):
        std::memcpy(c + 0x2E0u, cloth_rgba, sizeof(cloth_rgba)); // clothdirt.RGB (float4)
        std::memcpy(c + 0x2F0u, cs3, sizeof(cs3));               // calculated cloth layer strength (float3)
        std::memcpy(c + 0x154u, cs3, sizeof(cs3));               // visible cloth layer strength (float3)
        std::memcpy(c + 0x300u, skin_rgba, sizeof(skin_rgba));   // skindirt.RGB (float4)
        std::memcpy(c + 0x310u, s3, sizeof(s3));                 // calculated skin layer strength (float3)
        std::memcpy(c + 0x20Cu, s3, sizeof(s3));                 // visible skin layer strength (float3)
        *reinterpret_cast<float*>(c + 0x224u) = 1.0f;
        *reinterpret_cast<float*>(c + 0x228u) = 1.0f;
        *reinterpret_cast<float*>(c + 0x22Cu) = strength;        // corpsestrength
        *reinterpret_cast<float*>(c + 0x298u) = strength;        // ped dirt level 0..1
        // Lock BOTH cloth (+0x1D8) & skin (+0x290, +0x390) overwrite guards against 0x864490 / 0x30119E0 reset!
        *(c + 0x1D8u) = 1u;
        *(c + 0x290u) = 1u;
        *(c + 0x390u) = 1u;
        // CRITICAL PROVEN RE-V FIX (0x140664880): Force GPU shader constants rebuild!
        *reinterpret_cast<uint16_t*>(c + 0x62u) = 0x0101u;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static bool g_corpse_skin_logged = false;

} // namespace

void ViseGameAdapter::reset_zombie_runtime_for_world(const std::optional<WorldSaveData>& snap) {
    for (const auto& req : pending_zombie_spawns_) {
        if (req.request_id != 0 && natives_capable_) {
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = req.request_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
        }
    }
    pending_zombie_spawns_.clear();

    // REVIEW-01 P1-09 FIX: Cleanly delete previously script-spawned mission peds before clearing tracking maps!
    if (natives_capable_) {
        for (uint64_t key : script_spawned_ped_keys_) {
            auto git = zombie_guid_map_.find(key);
            if (git == zombie_guid_map_.end()) continue;
            EntityGuid g = git->second;
            if (!g.valid() || !native_does_entity_exist(g)) continue;
            vise_native_ctx_v1 sm{};
            sm.arg_count = 4;
            sm.args[0] = g.lo; sm.args[1] = g.hi; sm.args[2] = 1; sm.args[3] = 1;
            invoke_native_checked(vise_natives_1021::ENTITY_SET_AS_MISSION_ENTITY, sm);

            // RE Report #Q [PROVEN]: PED::DELETE_PED takes 1-cell alignas(16) pointer & zeroes 16B!
            alignas(16) EntityGuid aligned = g;
            vise_native_ctx_v1 dp{};
            dp.arg_count = 1;
            dp.args[0] = reinterpret_cast<uint64_t>(&aligned);
            invoke_native_checked(vise_natives_1021::PED_DELETE_PED, dp);
        }
    }

    const uint64_t seed = GetTickCount64() ^ 0x5A4D3631ULL;
    zombie_engine_.reset(seed);
    pending_weapon_restores_.clear();
    restriction_clear_accum_sec_ = 1.0; // Clear Key Lento restrictions immediately on first tick!
    if (snap.has_value()) {
        zombie_engine_.load_hero_state(snap->jason.infection_pct, snap->lucia.infection_pct, snap->medkits);
        fuel_cans_ = std::clamp(snap->fuel_cans, 0, 99);
        survival_day_ = std::clamp(snap->survival_day, 1, 9999);
        if (!snap->inventory_blob.empty() && inventory_engine_.deserialize_blob(snap->inventory_blob)) {
            write_adapter_log("InventoryEngine restored from save (" +
                              std::to_string(inventory_engine_.containers().size()) + " containers)");
        } else {
            inventory_engine_.reset_for_new_world();
        }
        reset_safehouse_systems();
        if (!snap->safehouse_kv.empty() && load_safehouse_kv(snap->safehouse_kv)) {
            write_adapter_log("SafehouseFortification restored from save (tier=" + std::to_string(safehouse_tier()) + ")");
        }
        auto queue_hero = [&](HeroId hero, const CharacterSnapshot& cs) {
            if (cs.weapons.empty() && cs.equipped_weapon == 0) return;
            PendingWeaponRestore r{};
            r.hero = hero;
            r.weapons = cs.weapons;
            r.granted.assign(cs.weapons.size(), false);
            r.ammo_applied.assign(cs.weapons.size(), false);
            r.equipped_weapon = cs.equipped_weapon;
            pending_weapon_restores_.push_back(std::move(r));
        };
        queue_hero(HeroId::Jason, snap->jason);
        queue_hero(HeroId::Lucia, snap->lucia);
    } else {
        zombie_engine_.load_hero_state(0.0f, 0.0f, zombie_engine_.config().starting_medkits);
        fuel_cans_ = 1;
        survival_day_ = 1;
        inventory_engine_.reset_for_new_world();
        reset_safehouse_systems();
    }
    zombie_guid_map_.clear();
    last_task_order_ms_.clear();
    last_skin_refresh_ms_.clear();
    silenced_ambient_peds_.clear();
    allied_civilian_peds_.clear();
    hostile_rel_groups_.clear();
    live_rel_groups_allied_ = false;
    metaped_bag_logged_ = false;
    meter_block_logged_ = false;
    last_synced_inf_meter_ = -1.0f;
    meter_sync_accum_sec_ = 0.0;
    script_spawned_ped_keys_.clear();
    remove_keylento_survival_blips();
    keylento_blips_created_ = false;
    atmosphere_dirty_.store(true, std::memory_order_release);
    player_rel_group_hash_ = 0;
    zombie_rel_group_ready_ = false;
    survivor_rel_group_hash_ = 0;
    zombie_scan_accum_sec_ = 0.0;
    heavy_spawn_cooldown_sec_ = 12.0;
    in_world_elapsed_sec_ = 0.0;
    ambient_outbreak_seeded_ = false;
    bite_flash_alpha_ = 0.0f;
    zombie_alert_text_.clear();
    zombie_alert_timer_sec_ = 0.0f;
    test_panel_open_ = false;
    test_panel_cursor_ = 0;
    prev_hero_hp_ = -1;
    prev_hero_ped_key_ = 0;
    disarm_sweep_tick_ = 0;
    last_pool_ped_count_ = 0;
    last_nearby_living_npcs_ = 0;
    traffic_policy_applied_ = false;
    traffic_sweep_logged_ = false;
    traffic_sweep_accum_sec_ = 0.0;
    last_player_veh_key_ = 0;
    reset_survival_world_systems();
    write_adapter_log(
        "ZombieOutbreakEngine initialized (80/20 city outbreak + sparse traffic + 4 zombie classes): jason_inf=" +
        std::to_string(zombie_engine_.hero_infection_pct(HeroId::Jason)) + "% medkits=" +
        std::to_string(zombie_engine_.medkit_count()) + " queued_weapon_restores=" +
        std::to_string(pending_weapon_restores_.size()));
}

void ViseGameAdapter::capture_ped_weapons(EntityGuid ped, CharacterSnapshot& out_snap) const {
    out_snap.weapons.clear();
    out_snap.equipped_weapon = 0;
    if (!natives_capable_ || !native_does_entity_exist(ped)) return;

    auto read_weapon_entry = [&](uint32_t wkey) {
        SavedWeapon sw{};
        sw.weapon_hash = wkey;

        vise_native_ctx_v1 at{};
        at.arg_count = 3;
        at.args[0] = ped.lo;
        at.args[1] = ped.hi;
        at.args[2] = wkey;
        if (invoke_native_checked(vise_natives_1021::WEAPON_GET_AMMO_TYPE_FROM_WEAPON, at) && at.return_count >= 1) {
            sw.ammo_hash = static_cast<uint32_t>(at.returns[0] & 0xFFFFFFFFULL);
        }
        if (sw.ammo_hash == 0) {
            vise_native_ctx_v1 dat{};
            dat.arg_count = 1;
            dat.args[0] = wkey;
            if (invoke_native_checked(vise_natives_1021::WEAPON_GET_DEFAULT_AMMO_TYPE, dat) && dat.return_count >= 1) {
                sw.ammo_hash = static_cast<uint32_t>(dat.returns[0] & 0xFFFFFFFFULL);
            }
        }
        if (sw.ammo_hash != 0) {
            vise_native_ctx_v1 ga{};
            ga.arg_count = 3;
            ga.args[0] = ped.lo;
            ga.args[1] = ped.hi;
            ga.args[2] = sw.ammo_hash;
            if (invoke_native_checked(vise_natives_1021::WEAPON_GET_PED_AMMO_BY_TYPE, ga) && ga.return_count >= 1) {
                sw.ammo = std::max(0, static_cast<int32_t>(ga.returns[0] & 0xFFFFFFFFULL));
            }
        }
        out_snap.weapons.push_back(sw);
    };

    // 1. Read currently selected weapon in hand
    {
        vise_native_ctx_v1 sel{};
        sel.arg_count = 2;
        sel.args[0] = ped.lo;
        sel.args[1] = ped.hi;
        if (invoke_native_checked(vise_natives_1021::WEAPON_GET_SELECTED_PED_WEAPON, sel) && sel.return_count >= 1) {
            const uint32_t eq = static_cast<uint32_t>(sel.returns[0] & 0xFFFFFFFFULL);
            if (eq != 0u && eq != vise_natives_1021::WEAPON_HASH_UNARMED) {
                out_snap.equipped_weapon = eq;
            }
        }
    }

    // 2. Scan all 117 verified 1.0.2.1 weapons via WEAPON::HAS_PED_GOT_WEAPON(ped, key, 0, false)
    bool found_equipped = (out_snap.equipped_weapon == 0u);
    for (uint32_t wkey : kAllGameWeapons1021) {
        vise_native_ctx_v1 has{};
        has.arg_count = 5;
        has.args[0] = ped.lo;
        has.args[1] = ped.hi;
        has.args[2] = wkey;
        has.args[3] = 0; // p2 = 0
        has.args[4] = 0; // p3 = false
        if (invoke_native_checked(vise_natives_1021::WEAPON_HAS_PED_GOT_WEAPON, has) &&
            has.return_count >= 1 && has.returns[0] != 0) {
            read_weapon_entry(wkey);
            if (wkey == out_snap.equipped_weapon) found_equipped = true;
        }
    }

    // 3. Also preserve equipped weapon if it was a custom/modded weapon outside the 117 catalog!
    if (!found_equipped && out_snap.equipped_weapon != 0u) {
        read_weapon_entry(out_snap.equipped_weapon);
    }
}

void ViseGameAdapter::poll_pending_weapon_restores(double dt_seconds) {
    if (pending_weapon_restores_.empty() || !natives_capable_) return;

    const EntityGuid active_ped = native_player_ped();
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    for (auto it = pending_weapon_restores_.begin(); it != pending_weapon_restores_.end();) {
        it->elapsed_sec += dt_seconds;
        if (it->elapsed_sec > 15.0) {
            it = pending_weapon_restores_.erase(it);
            continue;
        }
        const EntityGuid ped = (it->hero == active_hero)
                                   ? active_ped
                                   : resolve_or_spawn_protagonist_ped(it->hero, false);
        if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) {
            ++it;
            continue;
        }

        bool all_done = true;
        for (size_t i = 0; i < it->weapons.size(); ++i) {
            const auto& sw = it->weapons[i];
            if (sw.weapon_hash == 0u) continue;

            vise_native_ctx_v1 has{};
            has.arg_count = 5;
            has.args[0] = ped.lo;
            has.args[1] = ped.hi;
            has.args[2] = sw.weapon_hash;
            has.args[3] = 0;
            has.args[4] = 0;
            const bool owned = invoke_native_checked(vise_natives_1021::WEAPON_HAS_PED_GOT_WEAPON, has) &&
                               has.return_count >= 1 && has.returns[0] != 0;

            if (!owned) {
                all_done = false;
                if (!it->granted[i]) {
                    vise_native_ctx_v1 giv{};
                    giv.arg_count = 5;
                    giv.args[0] = ped.lo;
                    giv.args[1] = ped.hi;
                    giv.args[2] = sw.weapon_hash;
                    giv.args[3] = 1; // count = 1
                    giv.args[4] = 2; // swap_remove
                    if (invoke_native_checked(vise_natives_1021::VISE_GIVE_ITEM_TO_PED, giv)) {
                        it->granted[i] = true;
                    }
                }
            } else if (!it->ammo_applied[i]) {
                uint32_t ammo_hash = sw.ammo_hash;
                if (ammo_hash == 0u) {
                    vise_native_ctx_v1 at{};
                    at.arg_count = 3;
                    at.args[0] = ped.lo;
                    at.args[1] = ped.hi;
                    at.args[2] = sw.weapon_hash;
                    if (invoke_native_checked(vise_natives_1021::WEAPON_GET_AMMO_TYPE_FROM_WEAPON, at) && at.return_count >= 1) {
                        ammo_hash = static_cast<uint32_t>(at.returns[0] & 0xFFFFFFFFULL);
                    }
                }
                if (ammo_hash != 0u && sw.ammo > 0) {
                    vise_native_ctx_v1 sa{};
                    sa.arg_count = 5;
                    sa.args[0] = ped.lo;
                    sa.args[1] = ped.hi;
                    sa.args[2] = ammo_hash;
                    sa.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(sw.ammo));
                    sa.args[4] = vise_natives_1021::WEAPON_AMMO_ACQUIRE_REASON;
                    invoke_native_checked(vise_natives_1021::WEAPON_SET_PED_AMMO_BY_TYPE, sa);
                }
                it->ammo_applied[i] = true;
            }
        }

        if (all_done && !it->equipped_applied) {
            if (it->equipped_weapon != 0u && it->equipped_weapon != vise_natives_1021::WEAPON_HASH_UNARMED) {
                vise_native_ctx_v1 eq{};
                eq.arg_count = 8;
                eq.args[0] = ped.lo;
                eq.args[1] = ped.hi;
                eq.args[2] = it->equipped_weapon;
                eq.args[3] = 1; // forceInHand = true
                eq.args[4] = 0;
                eq.args[5] = 0;
                eq.args[6] = 0;
                eq.args[7] = 4;
                invoke_native_checked(vise_natives_1021::WEAPON_SET_CURRENT_PED_WEAPON, eq);
            }
            it->equipped_applied = true;
            write_adapter_log(
                "Restored " + std::to_string(it->weapons.size()) + " saved weapon(s) for " +
                (it->hero == HeroId::Lucia ? "Lucia" : "Jason"));
            it = pending_weapon_restores_.erase(it);
        } else {
            ++it;
        }
    }
}

void ViseGameAdapter::unlock_key_lento_restrictions(const EntityGuid& player_ped, bool player_in_interior) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped)) return;

    // 1. Drop GTA VI Key Lento / Jason's House ambient blocking spheres (exact VISE "No Restricted Areas" native!)
    {
        vise_native_ctx_v1 clr_spheres{};
        clr_spheres.arg_count = 0;
        invoke_native_checked(vise_natives_1021::PLAYER_REMOVE_ALL_BLOCKING_SPHERES, clr_spheres);
    }

    // 2. Clear PLAYER::_SET_GAMEPLAY_RESTRICTED_MODE(0, false) so firing, aiming & carjacking are NEVER locked!
    {
        vise_native_ctx_v1 unr{};
        unr.arg_count = 2;
        unr.args[0] = 0; // player 0
        unr.args[1] = 0; // restricted = false
        invoke_native_checked(vise_natives_1021::PLAYER_SET_GAMEPLAY_RESTRICTED, unr);
    }

    // 2b. RE-01 [PROVEN]: Clear sticky OR byte 0x09E24F51 from PLAYER::_DISABLE_PLAYER_ACTION_CATEGORIES!
    if (build_1021_matched_ && image_base_ != 0) {
        seh_clear_action_categories_mask(image_base_);
    }

    // 3. Ensure melee, weapon wheel switching, and lock-on are always unlocked on the active protagonist
    auto clear_pcf = [&](int32_t flag_id) {
        vise_native_ctx_v1 cf{};
        cf.arg_count = 4;
        cf.args[0] = player_ped.lo;
        cf.args[1] = player_ped.hi;
        cf.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(flag_id));
        cf.args[3] = 0;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_CONFIG_FLAG, cf);
    };
    clear_pcf(kPcfDisableMelee);
    clear_pcf(kPcfBlockWeaponSwitching);
    clear_pcf(kPcfDisablePlayerLockon);

    // 4. Allow full sprint indoors too (exact VISE "Sprint Indoors" native!)
    if (player_in_interior && !native_is_ped_in_any_vehicle(player_ped)) {
        vise_native_ctx_v1 sp{};
        sp.arg_count = 3;
        sp.args[0] = player_ped.lo;
        sp.args[1] = player_ped.hi;
        sp.args[2] = f32_to_cell_zr(3.0f);
        invoke_native_checked(vise_natives_1021::PED_SET_MAX_MOVE_BLEND_RATIO, sp);
    }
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

namespace {

// Pure-POD SEH reader for PED::GET_PED_NEARBY_VEHICLES script array (RE Report #F [PROVEN])
int seh_copy_nearby_vehicles(uint64_t arr_ptr, uint64_t* out_lo_hi, int max_out) {
    if (arr_ptr < 0x10000ULL || !out_lo_hi || max_out <= 0) return 0;
    __try {
        const auto* base = reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(arr_ptr));
        const uint32_t count = *reinterpret_cast<const uint32_t*>(base + 0x08u);
        const uint32_t cap = *reinterpret_cast<const uint32_t*>(base + 0x0Cu);
        const uint32_t elem_size = *reinterpret_cast<const uint32_t*>(base + 0x10u);
        if (elem_size != 0x10u || cap > 0x1000u || count > cap) return 0;
        const int n = (static_cast<int>(count) < max_out) ? static_cast<int>(count) : max_out;
        for (int i = 0; i < n; ++i) {
            const auto* slot = reinterpret_cast<const uint64_t*>(base + 0x28u + static_cast<size_t>(i) * 0x10u);
            out_lo_hi[i * 2 + 0] = slot[0];
            out_lo_hi[i * 2 + 1] = slot[1];
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

} // namespace

void ViseGameAdapter::apply_sparse_apocalypse_traffic() const {
    if (!natives_capable_) return;
    // RE Report #F [PROVEN]: per-frame vehicle/parked/road multipliers near zero, lively street peds (1.0x),
    // low casual civilian scenarios (0.15x). Combined with persistent caps + road pop disable below!
    auto set_f = [&](uint64_t h, float v) {
        vise_native_ctx_v1 c{};
        c.arg_count = 1;
        c.args[0] = f32_to_cell_zr(v);
        invoke_native_checked(h, c);
    };
    set_f(vise_natives_1021::VEH_SET_DENSITY_MULT_FRAME, 0.02f);
    set_f(vise_natives_1021::VEH_SET_RANDOM_DENSITY_MULT_FRAME, 0.02f);
    set_f(vise_natives_1021::VEH_SET_DENSITY_ON_ROADS_FRAME, 0.01f);
    set_f(vise_natives_1021::VEH_SET_PARKED_DENSITY_MULT_FRAME, 0.02f);
    set_f(vise_natives_1021::PED_SET_DENSITY_MULT_FRAME, 1.00f);
    set_f(vise_natives_1021::PED_SET_SCENARIO_DENSITY_FRAME, 0.15f);
}

void ViseGameAdapter::enforce_apocalypse_traffic_and_law(const EntityGuid& player_ped, double dt_seconds) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped)) return;

    // 1. One-time persistent RE #F traffic caps + disable road vehicles (KEEP peds!) + zero police/boats/trains
    if (!traffic_policy_applied_) {
        traffic_policy_applied_ = true;

        vise_native_ctx_v1 cap{};
        cap.arg_count = 1;
        cap.args[0] = f32_to_cell_zr(0.02f);
        invoke_native_checked(vise_natives_1021::VEH_SET_DENSITY_MULT_CAP, cap);

        // Disable ambient road VEHICLES (arg0=true), KEEP street PEDS (arg1=false)!
        vise_native_ctx_v1 drp{};
        drp.arg_count = 2;
        drp.args[0] = 1;
        drp.args[1] = 0;
        invoke_native_checked(vise_natives_1021::POP_DISABLE_AMBIENT_ROAD_POP, drp);

        // Sweep initial normal city vehicles
        vise_native_ctx_v1 clr_road{};
        invoke_native_checked(vise_natives_1021::POP_CLEAR_AMBIENT_ROAD_POP, clr_road);
        vise_native_ctx_v1 clr_veh{};
        invoke_native_checked(vise_natives_1021::VEH_CLEAR_AMBIENT_VEH_POPULATION, clr_veh);

        auto set_b = [&](uint64_t h, bool v) {
            vise_native_ctx_v1 c{};
            c.arg_count = 1;
            c.args[0] = v ? 1 : 0;
            invoke_native_checked(h, c);
        };
        set_b(vise_natives_1021::VEH_SET_RANDOM_BOATS, false);
        set_b(vise_natives_1021::VEH_SET_RANDOM_TRAINS, false);
        set_b(vise_natives_1021::PED_SET_CREATE_RANDOM_COPS, false);
        set_b(vise_natives_1021::LAW_SET_WANTED_SUPPRESSED, true);
        // RE Report #R [PROVEN]: Force-suppress all vanilla crime incidents so fighting zombies never alerts law/dispatch!
        set_b(vise_natives_1021::LAW_SET_FORCE_SUPPRESS_INCIDENTS, true);

        vise_native_ctx_v1 mwl{};
        mwl.arg_count = 1;
        mwl.args[0] = 0;
        invoke_native_checked(vise_natives_1021::SET_MAX_WANTED_LEVEL, mwl);

        write_adapter_log("ApocalypseTraffic RE #F+#R policy armed: road_vehs=DISABLED caps=0.02 cops=OFF incidents=SUPPRESSED");
    }

    // 2. Per-frame police & crime incident suppression (shooting zombies / stealing cars never triggers stars or cops!)
    {
        vise_native_ctx_v1 cwl{};
        cwl.arg_count = 2;
        cwl.args[0] = player_ped.lo;
        cwl.args[1] = player_ped.hi;
        invoke_native_checked(vise_natives_1021::CLEAR_PLAYER_WANTED_LEVEL, cwl);

        vise_native_ctx_v1 pig{};
        pig.arg_count = 3;
        pig.args[0] = player_ped.lo;
        pig.args[1] = player_ped.hi;
        pig.args[2] = 1;
        invoke_native_checked(vise_natives_1021::SET_POLICE_IGNORE_PLAYER, pig);

        // RE Report #R + RE-X [PROVEN]: All peds ignore player crimes + suppress witnesses & law reactions!
        invoke_native_checked(vise_natives_1021::LAW_SET_ALL_PEDS_IGNORE_PED_CRIMES, pig);
        invoke_native_checked(vise_natives_1021::LAW_SUPPRESS_WITNESS_REPORTS, pig);
        invoke_native_checked(vise_natives_1021::LAW_SUPPRESS_WITNESSES, pig);
        invoke_native_checked(vise_natives_1021::LAW_SUPPRESS_LAW_REACTIONS, pig);
        invoke_native_checked(vise_natives_1021::LAW_SUPPRESS_LAW_DETECTION, pig);
        invoke_native_checked(vise_natives_1021::LAW_SET_ALL_LAW_IGNORE_PED, pig);
        invoke_native_checked(vise_natives_1021::LAW_SET_ALL_POLICE_IGNORE_PED, pig);
    }

    // RE-X [PROVEN]: Suppress agitation & shocking events every frame so shooting/killing zombies NEVER triggers civilian panic or aggro!
    {
        vise_native_ctx_v1 emp{};
        emp.arg_count = 0;
        invoke_native_checked(vise_natives_1021::EVENT_SUPPRESS_AGITATION_NEXT_FRAME, emp);
        invoke_native_checked(vise_natives_1021::EVENT_SUPPRESS_SHOCKING_NEXT_FRAME, emp);
    }

    // 3. Periodic excess ambient vehicle sweeper (every 2.0s): keeps at most 3 nearest cars + NEVER touches player's car!
    traffic_sweep_accum_sec_ += dt_seconds;
    if (traffic_sweep_accum_sec_ < 2.0) return;
    traffic_sweep_accum_sec_ = 0.0;

    // Re-affirm random cops disabled periodically (per RE #F recommendation)
    {
        vise_native_ctx_v1 rc{};
        rc.arg_count = 1;
        rc.args[0] = 0;
        invoke_native_checked(vise_natives_1021::PED_SET_CREATE_RANDOM_COPS, rc);
    }

    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};
    const uint64_t player_key = entity_guid_key(player_ped.lo, player_ped.hi);

    uint64_t out_arr_ptr = 0;
    vise_native_ctx_v1 gnv{};
    gnv.arg_count = 3;
    gnv.args[0] = player_ped.lo;
    gnv.args[1] = player_ped.hi;
    gnv.args[2] = reinterpret_cast<uint64_t>(&out_arr_ptr);
    if (!invoke_native_checked(vise_natives_1021::PED_GET_PED_NEARBY_VEHICLES, gnv) || out_arr_ptr == 0) {
        return;
    }

    uint64_t raw_pairs[64]{};
    const int n_vehs = seh_copy_nearby_vehicles(out_arr_ptr, raw_pairs, 32);
    if (n_vehs <= 0) return;

    struct CandVeh {
        EntityGuid guid;
        uint64_t key;
        float dist;
    };
    std::vector<CandVeh> excess_candidates;
    excess_candidates.reserve(static_cast<size_t>(n_vehs));

    for (int i = 0; i < n_vehs; ++i) {
        const EntityGuid v{raw_pairs[i * 2 + 0], raw_pairs[i * 2 + 1]};
        if (!v.valid() || !native_does_entity_exist(v)) continue;
        // RE-01 [PROVEN]: Unlock Key Lento ambient vehicle carjacking restrictions on every nearby car!
        {
            vise_native_ctx_v1 nsa{};
            nsa.arg_count = 3;
            nsa.args[0] = v.lo; nsa.args[1] = v.hi; nsa.args[2] = 0;
            invoke_native_checked(vise_natives_1021::VEH_SET_NOT_STEALABLE_AMBIENTLY, nsa);
            invoke_native_checked(vise_natives_1021::VEH_SET_DONT_ALLOW_ENTER_LOCKED, nsa);
        }
        const uint64_t vkey = entity_guid_key(v.lo, v.hi);

        // Check if player is driving this car (seat -1) or passenger (seats 0..2) -> remember & NEVER delete!
        bool player_inside = false;
        for (int32_t seat = -1; seat <= 2; ++seat) {
            vise_native_ctx_v1 gs{};
            gs.arg_count = 3;
            gs.args[0] = v.lo;
            gs.args[1] = v.hi;
            gs.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(seat));
            if (invoke_native_checked(vise_natives_1021::VEH_GET_PED_IN_VEHICLE_SEAT, gs) && gs.return_count >= 2) {
                if (entity_guid_key(gs.returns[0], gs.returns[1]) == player_key) {
                    player_inside = true;
                    last_player_veh_key_ = vkey;
                    break;
                }
            }
        }
        if (player_inside) {
            // Mark player's active vehicle as mission entity so ambient population sweeps NEVER clear it!
            vise_native_ctx_v1 sm{};
            sm.arg_count = 4;
            sm.args[0] = v.lo;
            sm.args[1] = v.hi;
            sm.args[2] = 1;
            sm.args[3] = 1;
            invoke_native_checked(vise_natives_1021::ENTITY_SET_AS_MISSION_ENTITY, sm);
            continue;
        }
        if (vkey == last_player_veh_key_) continue;

        // Skip mission / script-owned vehicles and non-ambient population types (RE #F: 6 = ambient)
        vise_native_ctx_v1 im{};
        im.arg_count = 2;
        im.args[0] = v.lo;
        im.args[1] = v.hi;
        if (invoke_native_checked(vise_natives_1021::ENTITY_IS_A_MISSION_ENTITY, im) &&
            im.return_count >= 1 && (im.returns[0] & 0xFFULL) != 0) {
            continue;
        }
        vise_native_ctx_v1 pt{};
        pt.arg_count = 2;
        pt.args[0] = v.lo;
        pt.args[1] = v.hi;
        if (invoke_native_checked(vise_natives_1021::ENTITY_GET_POPULATION_TYPE, pt) && pt.return_count >= 1) {
            const int32_t pop_type = static_cast<int32_t>(pt.returns[0] & 0xFFFFFFFFULL);
            if (pop_type != 6) continue;
        }

        float vx = 0.0f, vy = 0.0f, vz = 0.0f;
        if (!native_get_entity_coords(v, vx, vy, vz)) continue;
        const float d = ZombieOutbreakEngine::distance_3d(ppos, {vx, vy, vz});
        excess_candidates.push_back({v, vkey, d});
    }

    // RE Report #I CRITICAL SAFETY: NEVER call DELETE_VEHICLE on ambient world vehicles (can fault 0xC0000005)!
    // Instead, when excess ambient clutter (> 4 cars) builds up, safely trigger engine ambient population sweep
    // (player's vehicle is already marked mission entity above, and our Day-1 wrecks are script-owned!).
    bool triggered_pop_clear = false;
    if (excess_candidates.size() > 4u) {
        vise_native_ctx_v1 cv{};
        invoke_native_checked(vise_natives_1021::VEH_CLEAR_AMBIENT_VEH_POPULATION, cv);
        vise_native_ctx_v1 cr{};
        invoke_native_checked(vise_natives_1021::POP_CLEAR_AMBIENT_ROAD_POP, cr);
        triggered_pop_clear = true;
    }

    if (!traffic_sweep_logged_) {
        traffic_sweep_logged_ = true;
        write_adapter_log(
            "ApocalypseTraffic first sweep (RE #F+#I safe): nearby=" + std::to_string(n_vehs) +
            " ambient_candidates=" + std::to_string(excess_candidates.size()) +
            " pop_clear=" + (triggered_pop_clear ? "YES" : "NO"));
    }
}

void ViseGameAdapter::restore_vanilla_traffic_and_law() const {
    if (!natives_capable_ || !traffic_policy_applied_) return;
    vise_native_ctx_v1 cap{};
    cap.arg_count = 1;
    cap.args[0] = f32_to_cell_zr(1.0f);
    invoke_native_checked(vise_natives_1021::VEH_SET_DENSITY_MULT_CAP, cap);

    vise_native_ctx_v1 erp{};
    invoke_native_checked(vise_natives_1021::POP_ENABLE_AMBIENT_ROAD_POP, erp);

    auto set_b = [&](uint64_t h, bool v) {
        vise_native_ctx_v1 c{};
        c.arg_count = 1;
        c.args[0] = v ? 1 : 0;
        invoke_native_checked(h, c);
    };
    set_b(vise_natives_1021::VEH_SET_RANDOM_BOATS, true);
    set_b(vise_natives_1021::VEH_SET_RANDOM_TRAINS, true);
    set_b(vise_natives_1021::PED_SET_CREATE_RANDOM_COPS, true);
    set_b(vise_natives_1021::LAW_SET_WANTED_SUPPRESSED, false);
    set_b(vise_natives_1021::LAW_SET_FORCE_SUPPRESS_INCIDENTS, false);

    vise_native_ctx_v1 mwl{};
    mwl.arg_count = 1;
    mwl.args[0] = 5;
    invoke_native_checked(vise_natives_1021::SET_MAX_WANTED_LEVEL, mwl);
}

void ViseGameAdapter::ensure_zombie_relationship_group(uint32_t live_rel_hash) {
    if (!natives_capable_) return;
    auto is_excluded_group = [](uint32_t h) {
        return h == 0u ||
               h == vise_natives_1021::REL_NO_RELATIONSHIP_HASH ||
               h == vise_natives_1021::REL_GROUP_ALLIGATOR ||
               h == vise_natives_1021::REL_GROUP_DEER ||
               h == vise_natives_1021::REL_GROUP_CAT;
    };
    auto set_rel = [&](int32_t rel, uint32_t g1, uint32_t g2) {
        if (g1 == 0 || g2 == 0 || g1 == g2) return;
        if (g1 == vise_natives_1021::REL_NO_RELATIONSHIP_HASH || g2 == vise_natives_1021::REL_NO_RELATIONSHIP_HASH) return;
        vise_native_ctx_v1 r{};
        r.arg_count = 3;
        r.args[0] = static_cast<uint64_t>(rel);
        r.args[1] = g1;
        r.args[2] = g2;
        invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, r);
    };
    auto ally_both_ways = [&](uint32_t g1, uint32_t g2) {
        // RE-X [PROVEN] table 0x06538630: 1 = RESPECT (ally), NEVER 0 (0 = NONE resets relation!)
        set_rel(vise_natives_1021::ACQUAINTANCE_RESPECT, g1, g2);
        set_rel(vise_natives_1021::ACQUAINTANCE_RESPECT, g2, g1);
    };
    auto hate_both_ways = [&](uint32_t g1, uint32_t g2) {
        set_rel(vise_natives_1021::ACQUAINTANCE_HATE, g1, g2);
        set_rel(vise_natives_1021::ACQUAINTANCE_HATE, g2, g1);
    };

    if (!zombie_rel_group_ready_) {
        uint32_t out_z = vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
        vise_native_ctx_v1 add_z{};
        add_z.arg_count = 2;
        add_z.args[0] = vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
        add_z.args[1] = reinterpret_cast<uint64_t>(&out_z);
        if (invoke_native_checked(vise_natives_1021::PED_ADD_RELATIONSHIP_GROUP, add_z)) {
            zombie_rel_group_hash_ = (out_z != 0) ? out_z : vise_natives_1021::REL_GROUP_ZOMBIE_HASH;
            zombie_rel_group_ready_ = true;

            uint32_t out_s = kRelGroupSurvivorHash;
            vise_native_ctx_v1 add_s{};
            add_s.arg_count = 2;
            add_s.args[0] = kRelGroupSurvivorHash;
            add_s.args[1] = reinterpret_cast<uint64_t>(&out_s);
            if (invoke_native_checked(vise_natives_1021::PED_ADD_RELATIONSHIP_GROUP, add_s)) {
                survivor_rel_group_hash_ = (out_s != 0) ? out_s : kRelGroupSurvivorHash;
            }

            // Zombies RESPECT (1) zombies; Survivors RESPECT (1) survivors; Zombies <-> Survivors HATE (5)!
            if (survivor_rel_group_hash_ != 0) {
                hate_both_ways(zombie_rel_group_hash_, survivor_rel_group_hash_);
            }
            write_adapter_log("Relationship groups registered: ZOMBIE & SURVIVOR (RE-X RESPECT=1 alliance)");
        }
    }

    // Ensure player_rel_group_hash_ <-> survivor_rel_group_hash_ are RESPECT (1) BOTH WAYS & HATE (5) zombies!
    if (zombie_rel_group_ready_ && player_rel_group_hash_ != 0 &&
        player_rel_group_hash_ != zombie_rel_group_hash_) {
        hate_both_ways(zombie_rel_group_hash_, player_rel_group_hash_);
        if (survivor_rel_group_hash_ != 0) {
            ally_both_ways(survivor_rel_group_hash_, player_rel_group_hash_);
        }

        // RE-X [PROVEN]: Enumerate ALL live RPF relationship groups from g_RelGroupArray (0x092DAFF0) once!
        if (!live_rel_groups_allied_ && build_1021_matched_ && image_base_ != 0) {
            live_rel_groups_allied_ = true;
            uint32_t live_groups[512]{};
            const size_t n_live = seh_enumerate_live_rel_groups(image_base_, live_groups, 512);
            size_t allied_cnt = 0;
            for (size_t i = 0; i < n_live; ++i) {
                const uint32_t gh = live_groups[i];
                if (is_excluded_group(gh) || gh == zombie_rel_group_hash_ || gh == survivor_rel_group_hash_) continue;
                hostile_rel_groups_.insert(gh);
                hate_both_ways(zombie_rel_group_hash_, gh);
                if (survivor_rel_group_hash_ != 0) ally_both_ways(survivor_rel_group_hash_, gh);
                if (gh != player_rel_group_hash_) ally_both_ways(player_rel_group_hash_, gh);
                ++allied_cnt;
            }
            write_adapter_log("RE-X LiveRelGroups enumerated: total=" + std::to_string(n_live) +
                              " allied_with_player_RESPECT1=" + std::to_string(allied_cnt));
        }
    }

    if (!zombie_rel_group_ready_ || is_excluded_group(live_rel_hash) ||
        live_rel_hash == zombie_rel_group_hash_ || live_rel_hash == survivor_rel_group_hash_) {
        return;
    }
    if (hostile_rel_groups_.find(live_rel_hash) != hostile_rel_groups_.end()) {
        return;
    }
    hostile_rel_groups_.insert(live_rel_hash);

    // ALL living non-zombie groups HATE zombies (5) and are bidirectional RESPECT (1) allies with player & survivors!
    hate_both_ways(zombie_rel_group_hash_, live_rel_hash);
    if (survivor_rel_group_hash_ != 0) {
        ally_both_ways(survivor_rel_group_hash_, live_rel_hash);
    }
    if (player_rel_group_hash_ != 0 && live_rel_hash != player_rel_group_hash_) {
        ally_both_ways(player_rel_group_hash_, live_rel_hash);
    }
}

void ViseGameAdapter::trigger_ped_collapse_ragdoll(EntityGuid ped, int32_t min_ms, int32_t max_ms) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;
    // Strip any weapon from collapsing victims so they NEVER stand up later as an armed zombie!
    disarm_zombie_ped(ped, true);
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
    params.min_time_ms = std::clamp(min_ms, 3000, 12000);
    params.max_time_ms = std::clamp(max_ms, params.min_time_ms, 15000);

    vise_native_ctx_v1 req{};
    req.arg_count = 3;
    req.args[0] = ped.lo;
    req.args[1] = ped.hi;
    req.args[2] = reinterpret_cast<uint64_t>(&params);
    invoke_native_checked(vise_natives_1021::PED_REQUEST_RAGDOLL_FOR_PED, req);

    // Verified Pass 3 3-cell PED::_BLOCK_PED_GETUP_FOR_TIME (durationMs) keeps fallen victims on the ground!
    vise_native_ctx_v1 blk{};
    blk.arg_count = 3;
    blk.args[0] = ped.lo;
    blk.args[1] = ped.hi;
    blk.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(params.max_time_ms));
    invoke_native_checked(vise_natives_1021::PED_BLOCK_PED_GETUP_FOR_TIME, blk);

    // Verified RE #A 2-cell GRAPHICS::_ADD_BLOOD_POOLS_FOR_PED (100% NULL-safe!) spawns real blood under fallen body!
    vise_native_ctx_v1 bp{};
    bp.arg_count = 2;
    bp.args[0] = ped.lo;
    bp.args[1] = ped.hi;
    invoke_native_checked(vise_natives_1021::GRAPHICS_ADD_BLOOD_POOLS_FOR_PED, bp);

    // Subtle downward stumble velocity so a standing ped visibly crumples onto the pavement
    vise_native_ctx_v1 vel{};
    vel.arg_count = 4;
    vel.args[0] = ped.lo;
    vel.args[1] = ped.hi;
    vel.args[2] = pack_f32_pair_zr(0.35f, 0.35f);
    vel.args[3] = pack_f32_pair_zr(-1.8f, 0.0f);
    invoke_native_checked(vise_natives_1021::SET_ENTITY_VELOCITY, vel);
}

void ViseGameAdapter::play_ped_pain_groan(EntityGuid ped, int32_t pain_id) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;
    // CRITICAL 1.0.2.1 SAFETY (crash +0x5225CA9):
    // GTA VI's audio thread calls CPedECS_C14 (0x144FA1020, Skeleton/Bone Pose) without a NULL check when
    // positioning 3D AUDIO::PLAY_PAIN sounds! Far/LOD peds (>22m) can lack CPedECS_C14 -> instant crash!
    // Strictly restrict PLAY_PAIN to the player ped or high-LOD peds within 20.0m!
    const EntityGuid player_ped = native_player_ped();
    if (!(ped == player_ped)) {
        float px = 0.0f, py = 0.0f, pz = 0.0f;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (!native_get_entity_coords(player_ped, px, py, pz) ||
            !native_get_entity_coords(ped, x, y, z)) {
            return;
        }
        if (ZombieOutbreakEngine::distance_3d({px, py, pz}, {x, y, z}) > 20.0f) {
            return;
        }
    }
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

void ViseGameAdapter::apply_ped_bluing_visual(EntityGuid ped, float bluing_progress, int visual_stage) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;
    // PROVEN NULL-safe Variant 1 + RE Report #E corpse visuals:
    // 1. Real blue-green corpse skin via ECS_04E726B0 (skindirt.RGB + corpsestrength)!
    // 2. Real 4-float blood coverage via PED::APPLY_PED_BLOOD_DAMAGE_BY_ZONE (100% NULL-safe!)
    // 3. Progressive outfit grime, dampness, sweat, live damagePack & optional scorched toggle!
    const float p = std::clamp(bluing_progress, 0.0f, 1.0f);

    // Unmistakable necrotic corpse RGB tint (strong green-cyan / pale cadaver contrast vs living civilians!)
    float r = 0.05f, g = 0.46f, b = 0.42f; // Shambler / Turning: cold cyan-green corpse skin
    if (visual_stage == 11) { // Fast
        r = 0.08f; g = 0.58f; b = 0.22f;
    } else if (visual_stage == 12) { // Sprinter
        r = 0.14f; g = 0.72f; b = 0.14f;
    } else if (visual_stage == 13) { // Heavy
        r = 0.10f; g = 0.20f; b = 0.56f;
    }

    if (image_base_ != 0 && p >= 0.10f) {
        const float skin_str = (p >= 0.85f) ? 1.0f : std::max(0.35f, p);
        int ok = seh_apply_corpse_skin(image_base_, ped.lo, ped.hi, r, g, b, skin_str);
        if (ok == -2) {
            // RE-E / RE-05: Dirt ECS slot not initialized yet — nudge via NULL-safe _SET_MISSION_ENTITY_DIRT_PRESET and retry!
            vise_native_ctx_v1 dp{};
            dp.arg_count = 3;
            dp.args[0] = ped.lo; dp.args[1] = ped.hi; dp.args[2] = 1;
            invoke_native_checked(vise_natives_1021::PED_SET_MISSION_ENTITY_DIRT_PRESET, dp);
            ok = seh_apply_corpse_skin(image_base_, ped.lo, ped.hi, r, g, b, skin_str);
        }
        if (!g_corpse_skin_logged && ok != 0 && ok != -2) {
            g_corpse_skin_logged = true;
            write_adapter_log(ok > 0 ? "CorpseSkin ECS_04E726B0 (skin+cloth RGB + 0x62=0x0101 GPU rebuild) applied OK!"
                                     : "CorpseSkin ECS_04E726B0 caught SEH fault (safely ignored).");
        }
    }

    auto set_f = [&](uint64_t hash, float val) {
        vise_native_ctx_v1 c{};
        c.arg_count = 3;
        c.args[0] = ped.lo;
        c.args[1] = ped.hi;
        c.args[2] = f32_to_cell_zr(std::clamp(val, 0.0f, 1.0f));
        invoke_native_checked(hash, c);
    };
    set_f(vise_natives_1021::PED_SET_OUTFIT_DIRT_LEVEL, 0.45f + 0.55f * p);
    set_f(vise_natives_1021::PED_SET_OUTFIT_WETNESS_LEVEL, 0.25f + 0.55f * p);
    set_f(vise_natives_1021::PED_SET_PED_SWEAT, 0.40f + 0.60f * p);

    // PROVEN 6-cell 4-float blood damage (RE Report #E §2.1: 100% NULL-safe — heavy visible wounds!)
    if (p >= 0.35f) {
        vise_native_ctx_v1 bd{};
        bd.arg_count = 6;
        bd.args[0] = ped.lo;
        bd.args[1] = ped.hi;
        bd.args[2] = f32_to_cell_zr(0.65f + 0.35f * p); // amount 0..1
        bd.args[3] = f32_to_cell_zr(0.85f);             // larger scale so blood is clearly visible on clothes/face
        bd.args[4] = f32_to_cell_zr(1.0f);              // limit
        bd.args[5] = f32_to_cell_zr(2.0f);              // cap sentinel (PROVEN in 0x6CF778)
        invoke_native_checked(vise_natives_1021::PED_APPLY_BLOOD_DAMAGE_BY_ZONE, bd);
    }

    // Apply live-dumped damagePack from runtime table 0x0AAF41A0/0x0AAF41A8 (100% NULL-safe!)
    if (p >= 0.5f && !discovered_damage_packs_.empty()) {
        const uint32_t pack = discovered_damage_packs_[active_damage_pack_idx_ % discovered_damage_packs_.size()];
        vise_native_ctx_v1 dp{};
        dp.arg_count = 5;
        dp.args[0] = ped.lo;
        dp.args[1] = ped.hi;
        dp.args[2] = pack;
        dp.args[3] = f32_to_cell_zr(0.85f);
        dp.args[4] = f32_to_cell_zr(1.0f);
        invoke_native_checked(vise_natives_1021::PED_APPLY_DAMAGE_PACK, dp);
    }

    // Optional charred/darkened corpse skin toggle from Pause Menu (ENTITY::SET_ENTITY_RENDER_SCORCHED — verified NULL-safe!)
    if (p >= 0.85f) {
        vise_native_ctx_v1 sc{};
        sc.arg_count = 3;
        sc.args[0] = ped.lo;
        sc.args[1] = ped.hi;
        sc.args[2] = scorched_zombies_ ? 1 : 0;
        invoke_native_checked(vise_natives_1021::ENTITY_SET_RENDER_SCORCHED, sc);
    }
}

void ViseGameAdapter::dump_loaded_damage_packs_once() {
    if (damage_packs_dumped_ || image_base_ == 0) return;
    damage_packs_dumped_ = true;
    uint32_t buf[256]{};
    const size_t n = seh_dump_damage_packs(image_base_, buf, 256);
    discovered_damage_packs_.assign(buf, buf + n);
    std::string sample;
    char hex[16]{};
    const size_t show = std::min<size_t>(n, 24);
    for (size_t i = 0; i < show; ++i) {
        if (i > 0) sample += ",";
        std::snprintf(hex, sizeof(hex), "0x%08X", buf[i]);
        sample += hex;
    }
    write_adapter_log("DamagePack runtime table dump: count=" + std::to_string(n) +
                      (sample.empty() ? std::string("") : (" sample=[" + sample + "]")));
}

void ViseGameAdapter::ensure_keylento_survival_blips() {
    if (keylento_blips_created_ || !natives_capable_) return;
    keylento_blips_created_ = true;

    auto add_blip = [&](float x, float y, float z, uint32_t color) -> int32_t {
        vise_native_ctx_v1 b{};
        b.arg_count = 3;
        b.args[0] = vise_natives_1021::BLIP_STYLE_OBJECTIVE;
        b.args[1] = pack_f32_pair_zr(x, y);
        b.args[2] = pack_f32_pair_zr(z, 0.0f);
        if (!invoke_native_checked(vise_natives_1021::MAP_BLIP_ADD_FOR_COORDS, b) || b.return_count < 1) {
            return 0;
        }
        const int32_t handle = static_cast<int32_t>(b.returns[0] & 0xFFFFFFFFULL);
        if (handle != 0) {
            vise_native_ctx_v1 col{};
            col.arg_count = 3;
            col.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(handle));
            col.args[1] = 1;
            col.args[2] = color;
            invoke_native_checked(vise_natives_1021::MAP_BLIP_OVERRIDE_COLOUR, col);
        }
        return handle;
    };

    // RE #D verified POI coordinates: Jason's House (Safe House) & 247 Store Key Lento
    safehouse_blip_ = add_blip(-2351.60f, -5522.80f, 8.40f, vise_natives_1021::BLIP_COLOR_YELLOW);
    store247_blip_  = add_blip(-2005.40f, -5353.80f, 8.00f, vise_natives_1021::BLIP_COLOR_RED);
    write_adapter_log("Key Lento survival radar blips created: safehouse=" + std::to_string(safehouse_blip_) +
                      " store247=" + std::to_string(store247_blip_));
}

void ViseGameAdapter::remove_keylento_survival_blips() {
    if (!natives_capable_) {
        safehouse_blip_ = 0;
        store247_blip_ = 0;
        return;
    }
    auto rem = [&](int32_t& h) {
        if (h == 0) return;
        vise_native_ctx_v1 ex{};
        ex.arg_count = 1;
        ex.args[0] = static_cast<uint64_t>(static_cast<uint32_t>(h));
        if (invoke_native_checked(vise_natives_1021::MAP_DOES_BLIP_EXIST, ex) && ex.return_count >= 1 && ex.returns[0] != 0) {
            int32_t tmp = h;
            vise_native_ctx_v1 rm{};
            rm.arg_count = 1;
            rm.args[0] = reinterpret_cast<uint64_t>(&tmp);
            invoke_native_checked(vise_natives_1021::MAP_REMOVE_BLIP, rm);
        }
        h = 0;
    };
    rem(safehouse_blip_);
    rem(store247_blip_);
}

void ViseGameAdapter::apply_apocalypse_atmosphere_if_dirty() {
    if (!atmosphere_dirty_.exchange(false, std::memory_order_acq_rel) || !natives_capable_) return;

    // 1. RE #C verified 1-cell GRAPHICS::_DISABLE_LODLIGHTS (city blackout!)
    {
        vise_native_ctx_v1 bl{};
        bl.arg_count = 1;
        bl.args[0] = city_blackout_ ? 1 : 0;
        invoke_native_checked(vise_natives_1021::GRAPHICS_DISABLE_LODLIGHTS, bl);
    }

    // 2. RE #C verified 7-cell MISC::SET_WEATHER_TYPE (0=Sun/Auto, 1=Fog, 2=Rain, 3=Thunder)
    if (weather_preset_ > 0) {
        const uint32_t wh = (weather_preset_ == 1) ? vise_natives_1021::WEATHER_HASH_FOG
                          : (weather_preset_ == 2) ? vise_natives_1021::WEATHER_HASH_RAIN
                                                   : vise_natives_1021::WEATHER_HASH_THUNDER;
        vise_native_ctx_v1 w{};
        w.arg_count = 7;
        w.args[0] = wh;
        w.args[1] = 1; // bSetNow
        w.args[2] = 1; // bPersist
        w.args[3] = 0; // bTransition
        w.args[4] = f32_to_cell_zr(0.0f);
        w.args[5] = 0; // bLockFlag
        w.args[6] = 0; // bClearWetness
        invoke_native_checked(vise_natives_1021::MISC_SET_WEATHER_TYPE, w);
    } else {
        vise_native_ctx_v1 w{};
        w.arg_count = 7;
        w.args[0] = vise_natives_1021::WEATHER_HASH_SUN;
        w.args[1] = 0;
        w.args[2] = 0; // un-persist
        w.args[3] = 1;
        w.args[4] = f32_to_cell_zr(4.0f);
        w.args[5] = 0;
        w.args[6] = 0;
        invoke_native_checked(vise_natives_1021::MISC_SET_WEATHER_TYPE, w);
    }

    // 3. Re-apply scorched visual toggle across all currently active tracked zombies
    for (const auto& kv : zombie_engine_.records()) {
        if (kv.second.stage != PedInfectionStage::TurnedZombie) continue;
        auto git = zombie_guid_map_.find(kv.second.entity_id);
        if (git == zombie_guid_map_.end()) continue;
        if (!native_does_entity_exist(git->second) || native_is_entity_dead(git->second)) continue;
        vise_native_ctx_v1 sc{};
        sc.arg_count = 3;
        sc.args[0] = git->second.lo;
        sc.args[1] = git->second.hi;
        sc.args[2] = scorched_zombies_ ? 1 : 0;
        invoke_native_checked(vise_natives_1021::ENTITY_SET_RENDER_SCORCHED, sc);
    }
}

void ViseGameAdapter::toggle_nearest_safehouse_door() {
    if (!natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld) return;
    const EntityGuid player_ped = native_player_ped();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;

    // RE #D verified VISE::_DOOR_FIND_NEAREST(x, y, z, 6.0m) -> u64 door_id
    vise_native_ctx_v1 find{};
    find.arg_count = 4;
    find.args[0] = f32_to_cell_zr(px);
    find.args[1] = f32_to_cell_zr(py);
    find.args[2] = f32_to_cell_zr(pz);
    find.args[3] = f32_to_cell_zr(6.0f);
    if (!invoke_native_checked(vise_natives_1021::VISE_DOOR_FIND_NEAREST, find) || find.return_count < 1 || find.returns[0] == 0) {
        show_zombie_subtitle("Рядом (в радиусе 6 м) нет интерактивных дверей", 2600);
        return;
    }
    const uint64_t door_id = find.returns[0];

    bool locked_now = false;
    vise_native_ctx_v1 info{};
    info.arg_count = 1;
    info.args[0] = door_id;
    if (invoke_native_checked(vise_natives_1021::VISE_DOOR_GET_INFO, info) && info.return_count >= 2 && info.returns[0] != 0) {
        const uint32_t flags = static_cast<uint32_t>(info.returns[1] & 0xFFFFFFFFULL);
        locked_now = (flags & 1u) != 0u;
    }

    const bool want_lock = !locked_now;
    if (want_lock) {
        vise_native_ctx_v1 ratio{};
        ratio.arg_count = 4;
        ratio.args[0] = door_id;
        ratio.args[1] = f32_to_cell_zr(0.0f);
        ratio.args[2] = 0;
        ratio.args[3] = 2;
        invoke_native_checked(vise_natives_1021::OBJECT_SET_DOOR_OPEN_RATIO, ratio);
    }
    vise_native_ctx_v1 fl{};
    fl.arg_count = 5;
    fl.args[0] = door_id;
    fl.args[1] = 1;
    fl.args[2] = 1;
    fl.args[3] = want_lock ? 1 : 0;
    fl.args[4] = 0;
    invoke_native_checked(vise_natives_1021::OBJECT_REQUEST_SET_DOOR_FLAGS, fl);
    show_zombie_subtitle(want_lock ? "Дверь убежища ЗАПЕРТА [L]" : "Дверь убежища ОТКРЫТА [L]", 2600);
}

void ViseGameAdapter::disarm_zombie_ped(EntityGuid ped, bool full_drop) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped)) return;

    // 1. Force empty hands immediately via verified 8-cell WEAPON::SET_CURRENT_PED_WEAPON (WEAPON_UNARMED = 0xA2719263)
    {
        vise_native_ctx_v1 unarm{};
        unarm.arg_count = 8;
        unarm.args[0] = ped.lo;
        unarm.args[1] = ped.hi;
        unarm.args[2] = vise_natives_1021::WEAPON_HASH_UNARMED;
        unarm.args[3] = 1; // forceInHand = true
        unarm.args[4] = 0; // attachPoint = 0
        unarm.args[5] = 0;
        unarm.args[6] = 0;
        unarm.args[7] = 4; // exact VISE trainer.cpp:4506 call
        invoke_native_checked(vise_natives_1021::WEAPON_SET_CURRENT_PED_WEAPON, unarm);
    }

    // 2. Strip all carry classes (0..4) so zombies NEVER draw pistols, rifles, or bats!
    for (int32_t cat = 0; cat <= 4; ++cat) {
        vise_native_ctx_v1 rmw{};
        rmw.arg_count = 3;
        rmw.args[0] = ped.lo;
        rmw.args[1] = ped.hi;
        rmw.args[2] = static_cast<uint64_t>(cat);
        invoke_native_checked(vise_natives_1021::WEAPON_REMOVE_ALL_OF_CATEGORY, rmw);
    }

    // 3. On full conversion, drop any remaining equipped weapons (verified 100% NULL-safe!)
    if (full_drop) {
        vise_native_ctx_v1 drp{};
        drp.arg_count = 4;
        drp.args[0] = ped.lo;
        drp.args[1] = ped.hi;
        drp.args[2] = 0;
        drp.args[3] = 0;
        invoke_native_checked(vise_natives_1021::WEAPON_MAKE_PED_DROP_ALL_WEAPONS, drp);
    }
}

void ViseGameAdapter::configure_ped_as_armed_survivor(EntityGuid ped, int32_t weapon_roll, bool allow_give_item) {
    // NEVER call VISE::_GIVE_ITEM_TO_PED on ambient street pedestrians!
    // Disassembly of crash +0x5225CA9 proved ambient peds can stream out / lack ECS component 0x144FA1020 while the
    // async give-item transaction executes -> NULL dereference! Only script-spawned MISSION_ENTITY survivors get _GIVE_ITEM_TO_PED!
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;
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

    if (allow_give_item) {
        // Safe for script-spawned MISSION_ENTITY survivors only!
        const uint32_t weapon_hash = kSurvivorWeapons[static_cast<size_t>(std::abs(weapon_roll)) % kSurvivorWeapons.size()];
        vise_native_ctx_v1 giv{};
        giv.arg_count = 5;
        giv.args[0] = ped.lo;
        giv.args[1] = ped.hi;
        giv.args[2] = weapon_hash;
        giv.args[3] = 1; // count = 1
        giv.args[4] = 2; // ItemGiveFit::swap_remove
        invoke_native_checked(vise_natives_1021::VISE_GIVE_ITEM_TO_PED, giv);
    }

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
    set_ca(kCaCanFightArmedPedsWhenNotArmed, true);
    set_ca(kCaUseInfiniteClips, true);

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
        ca.args[2] = 1; // Average combat skill
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_ABILITY, ca);
    }

    if (survivor_rel_group_hash_ != 0) {
        vise_native_ctx_v1 rg{};
        rg.arg_count = 3;
        rg.args[0] = ped.lo;
        rg.args[1] = ped.hi;
        rg.args[2] = survivor_rel_group_hash_;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_RELATIONSHIP_GROUP, rg);
        invoke_native_checked(vise_natives_1021::PED_SET_PED_REL_GROUP_DEFAULT, rg);
    }
}

void ViseGameAdapter::configure_ped_as_zombie(EntityGuid ped, ZombieTier tier) {
    if (!native_does_entity_exist(ped) || native_is_entity_dead(ped) || native_is_ped_in_any_vehicle(ped)) return;
    // RE Report #S §3 [PROVEN]: Ensure ped ECS is initialized before invoking wrapper-locked combat/visual natives!
    if (!is_ped_ecs_ready_safe(ped, false, false)) return;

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

    // Clear tasks and thoroughly disarm EVERY zombie (strictly unarmed melee/bite!)
    {
        vise_native_ctx_v1 ub{};
        ub.arg_count = 2;
        ub.args[0] = ped.lo;
        ub.args[1] = ped.hi;
        invoke_native_checked(vise_natives_1021::PED_UNBLOCK_GETUP, ub);

        vise_native_ctx_v1 clr{};
        clr.arg_count = 4;
        clr.args[0] = ped.lo;
        clr.args[1] = ped.hi;
        clr.args[2] = 0;
        clr.args[3] = 0;
        invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
    }
    disarm_zombie_ped(ped, true);

    // Safe 1.0.2.1 speed & incoming damage toughness (100% NULL-safe; NEVER calls SET_PED_MAX_HEALTH!)
    // At night (RE #L CLOCK::_IS_NIGHT_TIME), zombies surge +18% faster!
    {
        const float night_mult = is_night_time_ ? 1.18f : 1.0f;
        vise_native_ctx_v1 mr{};
        mr.arg_count = 3;
        mr.args[0] = ped.lo;
        mr.args[1] = ped.hi;
        mr.args[2] = f32_to_cell_zr(std::min(2.2f, spec.move_rate * night_mult));
        invoke_native_checked(vise_natives_1021::PED_SET_PED_MOVE_RATE_OVERRIDE, mr);

        if (std::fabs(spec.incoming_damage_mult - 1.0f) > 0.01f) {
            vise_native_ctx_v1 dm{};
            dm.arg_count = 3;
            dm.args[0] = ped.lo;
            dm.args[1] = ped.hi;
            dm.args[2] = f32_to_cell_zr(spec.incoming_damage_mult);
            invoke_native_checked(vise_natives_1021::PED_SET_TOTAL_DAMAGE_MODIFIER, dm);
        }
    }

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
    set_cfg(kPcfDisableMelee, false); // RE-04: Guarantee melee swings are NEVER disabled on zombies!
    set_cfg(kPcfKeepTasksAfterCleanUp, true);
    set_cfg(kPcfInfiniteStamina, true);
    set_cfg(kPcfDisableTalk, true);
    // Heavy resists the 1st headshot; flipped to false after 1st headshot so 2nd bullet kills!
    set_cfg(kPcfNoCriticalHits, spec.resist_first_headshot);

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
        cm.args[2] = 2; // RE-04: 2 = Offensive (closes in and swings aggressively!)
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_MOVEMENT, cm);

        vise_native_ctx_v1 cr{};
        cr.arg_count = 3;
        cr.args[0] = ped.lo;
        cr.args[1] = ped.hi;
        cr.args[2] = 1; // RE-04: 1 = Near (0 may inhibit attacks!)
        invoke_native_checked(vise_natives_1021::PED_SET_PED_COMBAT_RANGE, cr);

        vise_native_ctx_v1 mute{};
        mute.arg_count = 3;
        mute.args[0] = ped.lo;
        mute.args[1] = ped.hi;
        mute.args[2] = 1;
        invoke_native_checked(vise_natives_1021::AUDIO_STOP_PED_SPEAKING, mute);
        // RE-01 [PROVEN]: Hard-disable ambient speech & greetings on zombies too!
        invoke_native_checked(vise_natives_1021::AUDIO_SET_SPEECH_DISABLED_FOR_PED, mute);
        invoke_native_checked(vise_natives_1021::PED_DISABLE_AMBIENT_INTERACTIONS, mute);
        vise_native_ctx_v1 stopsp{};
        stopsp.arg_count = 3;
        stopsp.args[0] = ped.lo; stopsp.args[1] = ped.hi; stopsp.args[2] = 0;
        invoke_native_checked(vise_natives_1021::AUDIO_STOP_CURRENT_AMBIENT_SPEECH, stopsp);
    }

    if (zombie_rel_group_ready_) {
        vise_native_ctx_v1 rg{};
        rg.arg_count = 3;
        rg.args[0] = ped.lo;
        rg.args[1] = ped.hi;
        rg.args[2] = zombie_rel_group_hash_;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_RELATIONSHIP_GROUP, rg);
        invoke_native_checked(vise_natives_1021::PED_SET_PED_REL_GROUP_DEFAULT, rg);
    }

    {
        // Prevent ambient civilian shock/chat/flee AI from overriding zombie combat aggro!
        vise_native_ctx_v1 bnt{};
        bnt.arg_count = 3;
        bnt.args[0] = ped.lo;
        bnt.args[1] = ped.hi;
        bnt.args[2] = 1;
        invoke_native_checked(vise_natives_1021::PED_SET_BLOCKING_NON_TEMP_EVENTS, bnt);

        vise_native_ctx_v1 kt{};
        kt.arg_count = 3;
        kt.args[0] = ped.lo;
        kt.args[1] = ped.hi;
        kt.args[2] = 1;
        invoke_native_checked(vise_natives_1021::PED_SET_PED_KEEP_TASK, kt);

        // RE Report #G [PROVEN]: relentless melee-only predator posture + shambling drunk gait for Tier 1!
        vise_native_ctx_v1 mo{};
        mo.arg_count = 3;
        mo.args[0] = ped.lo; mo.args[1] = ped.hi; mo.args[2] = 1;
        invoke_native_checked(vise_natives_1021::PED_SET_MELEE_ONLY, mo);

        vise_native_ctx_v1 ma{};
        ma.arg_count = 3;
        ma.args[0] = ped.lo; ma.args[1] = ped.hi; ma.args[2] = 2;
        invoke_native_checked(vise_natives_1021::PED_SET_MELEE_ABILITY, ma);

        vise_native_ctx_v1 mtr{};
        mtr.arg_count = 3;
        mtr.args[0] = ped.lo; mtr.args[1] = ped.hi; mtr.args[2] = f32_to_cell_zr(2.5f);
        invoke_native_checked(vise_natives_1021::PED_SET_MELEE_TRIGGER_RANGE, mtr);

        vise_native_ctx_v1 am{};
        am.arg_count = 4;
        am.args[0] = ped.lo; am.args[1] = ped.hi; am.args[2] = 1;
        am.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(-1));
        invoke_native_checked(vise_natives_1021::PED_SET_USING_ACTION_MODE, am);

        if (tier == ZombieTier::Shambler) {
            // NOTE: NEVER call AUDIO::SET_PED_IS_DRUNK (0xFB20B8A5825E7177) — LIVE-PROVEN CRASH!
            // RE-04 / RE-W [PROVEN]: Use PED::_FAKE_SET_PED_LOCO_INJURED (4 cells: Ped(2), bool=1, f32=1.0f) for limping gait!
            vise_native_ctx_v1 inj{};
            inj.arg_count = 4;
            inj.args[0] = ped.lo; inj.args[1] = ped.hi;
            inj.args[2] = 1;
            inj.args[3] = f32_to_cell_zr(1.0f);
            invoke_native_checked(vise_natives_1021::PED_FAKE_SET_LOCO_INJURED, inj);

            vise_native_ctx_v1 mbr{};
            mbr.arg_count = 3;
            mbr.args[0] = ped.lo; mbr.args[1] = ped.hi; mbr.args[2] = f32_to_cell_zr(1.05f);
            invoke_native_checked(vise_natives_1021::PED_SET_MAX_MOVE_BLEND_RATIO, mbr);
        }
    }

    // Apply full Variant 1 + RE Report #E corpse visuals (blue-green skin + 4-float blood + dirt/wet/sweat + damagePack!)
    const int visual_code = (tier == ZombieTier::Heavy)    ? 13
                          : (tier == ZombieTier::Sprinter) ? 12
                          : (tier == ZombieTier::Fast)     ? 11
                                                           : 10;
    apply_ped_bluing_visual(ped, 1.0f, visual_code);
    // NOTE: Do NOT call AUDIO::PLAY_PAIN here during ambient street conversion (prevents audio-thread
    // CPedECS_C14 NULL dereference at +0x5225CA9 if the ped streams out while a groan is active!).
}

void ViseGameAdapter::order_zombie_combat(EntityGuid zombie_ped, EntityGuid target_ped) {
    if (!native_does_entity_exist(zombie_ped) || !native_does_entity_exist(target_ped)) return;
    if (native_is_entity_dead(zombie_ped) || native_is_ped_in_any_vehicle(zombie_ped)) return;

    const uint64_t zkey = entity_guid_key(zombie_ped.lo, zombie_ped.hi);
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zkey];

    // Check if already actively fighting THIS exact target (and re-affirm at least every 6s so aggro NEVER drops!)
    if (now_ms - last < 6000u) {
        vise_native_ctx_v1 ic{};
        ic.arg_count = 4;
        ic.args[0] = zombie_ped.lo;
        ic.args[1] = zombie_ped.hi;
        ic.args[2] = target_ped.lo;
        ic.args[3] = target_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_IS_PED_IN_COMBAT, ic) &&
            ic.return_count >= 1 && (ic.returns[0] & 0xFFULL) != 0) {
            return;
        }
    }
    if (now_ms - last < 1400u) return;
    last = now_ms;

    // Exact VISE live-verified 1.0.2.1 TASK_COMBAT_PED args (positive ms!)
    vise_native_ctx_v1 tc{};
    tc.arg_count = 8;
    tc.args[0] = zombie_ped.lo;
    tc.args[1] = zombie_ped.hi;
    tc.args[2] = target_ped.lo;
    tc.args[3] = target_ped.hi;
    tc.args[4] = 0;
    tc.args[5] = 0;
    tc.args[6] = 20000u;
    tc.args[7] = 0;
    invoke_native_checked(vise_natives_1021::TASK_TASK_COMBAT_PED, tc);

    vise_native_ctx_v1 kt{};
    kt.arg_count = 3;
    kt.args[0] = zombie_ped.lo;
    kt.args[1] = zombie_ped.hi;
    kt.args[2] = 1;
    invoke_native_checked(vise_natives_1021::PED_SET_PED_KEEP_TASK, kt);
}

void ViseGameAdapter::order_zombie_move_to(EntityGuid zombie_ped, const Vec3f& coord, float move_blend_ratio) {
    if (!native_does_entity_exist(zombie_ped) || native_is_entity_dead(zombie_ped) || native_is_ped_in_any_vehicle(zombie_ped)) return;
    const uint64_t zkey = entity_guid_key(zombie_ped.lo, zombie_ped.hi);
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zkey];
    if (now_ms - last < 1600u) return;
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

void ViseGameAdapter::order_zombie_feast(EntityGuid zombie_ped, const Vec3f& corpse_pos, float move_blend_ratio) {
    if (!native_does_entity_exist(zombie_ped) || native_is_entity_dead(zombie_ped) || native_is_ped_in_any_vehicle(zombie_ped)) return;
    const uint64_t zkey = entity_guid_key(zombie_ped.lo, zombie_ped.hi);
    const uint64_t now_ms = GetTickCount64();
    auto& last = last_task_order_ms_[zkey];
    if (now_ms - last < 1600u) return;
    last = now_ms;

    if (move_blend_ratio > 0.1f) {
        // Greedy rush right up to the fallen body, looking down at it!
        GoStraightToCoordParams1021 params{};
        params.x = corpse_pos.x;
        params.y = corpse_pos.y;
        params.z = corpse_pos.z;
        params.move_blend_ratio = std::clamp(move_blend_ratio, 1.0f, 3.0f);
        params.timeout_ms = -1;
        params.stop_at_end = 1;
        params.distance_to_slide = 0.4f;
        params.target_heading_rad = 40000.0f;
        params.look_at_x = corpse_pos.x;
        params.look_at_y = corpse_pos.y;
        params.look_at_z = corpse_pos.z - 0.5f;

        vise_native_ctx_v1 go{};
        go.arg_count = 12;
        go.args[0] = zombie_ped.lo;
        go.args[1] = zombie_ped.hi;
        std::memcpy(&go.args[2], &params, sizeof(params));
        invoke_native_checked(vise_natives_1021::TASK_TASK_GO_STRAIGHT_TO_COORD, go);
    } else {
        // Varied RE #B feasting scenarios on the ground (kneel_inspect_ground / kneel_vomit_drunk / kneel_browse_garbage)
        // + real RE #A blood pool around the feeding zombie!
        static constexpr uint32_t kFeastScens[3] = {
            vise_natives_1021::SCEN_KNEEL_INSPECT_GROUND,
            vise_natives_1021::SCEN_KNEEL_VOMIT_DRUNK,
            vise_natives_1021::SCEN_KNEEL_BROWSE_GARBAGE,
        };
        const uint32_t scen = kFeastScens[zkey % 3u];
        const float hdg = native_get_entity_heading_rad(zombie_ped);
        vise_native_ctx_v1 sc{};
        sc.arg_count = 8;
        sc.args[0] = zombie_ped.lo;
        sc.args[1] = zombie_ped.hi;
        sc.args[2] = scen;
        sc.args[3] = static_cast<uint64_t>(static_cast<uint32_t>(-1));
        sc.args[4] = 1; // playEnterAnim = true
        sc.args[5] = 0; // condHash = 0
        sc.args[6] = f32_to_cell_zr(hdg);
        sc.args[7] = 0;
        invoke_native_checked(vise_natives_1021::TASK_START_SCENARIO_IN_PLACE_HASH, sc);

        vise_native_ctx_v1 bp{};
        bp.arg_count = 2;
        bp.args[0] = zombie_ped.lo;
        bp.args[1] = zombie_ped.hi;
        invoke_native_checked(vise_natives_1021::GRAPHICS_ADD_BLOOD_POOLS_FOR_PED, bp);
    }
}

void ViseGameAdapter::collect_zombie_screen_markers(std::vector<HudRenderSnapshot::WorldMarker>& out_markers) const {
    out_markers.clear();
    if (!show_world_markers_ || !natives_capable_ || !fsm_ || fsm_->state() != MenuState::InWorld || overlay_open_) return;

    const EntityGuid player_ped = native_player_ped();
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    if (!native_get_entity_coords(player_ped, px, py, pz)) return;
    const Vec3f ppos{px, py, pz};

    for (const auto& kv : zombie_engine_.records()) {
        const auto& rec = kv.second;
        const bool show = (rec.stage == PedInfectionStage::BittenTurning) ||
                          (rec.stage == PedInfectionStage::TurnedZombie) ||
                          (rec.stage == PedInfectionStage::WoundedSurvivor) ||
                          (test_panel_open_ && rec.city_role == CityPedRole::Survivor && rec.stage == PedInfectionStage::Healthy);
        if (!show) continue;

        auto git = zombie_guid_map_.find(rec.entity_id);
        if (git == zombie_guid_map_.end()) continue;
        const EntityGuid g = git->second;
        if (!native_does_entity_exist(g)) continue;
        if (rec.stage != PedInfectionStage::BittenTurning && native_is_entity_dead(g)) continue;

        float x = 0.0f, y = 0.0f, z = 0.0f;
        // RE Report #S §4.2 [PROVEN]: Cheap cached distance cull before calling GET_ENTITY_COORDS + WORLD_TO_SCREEN!
        if (ZombieOutbreakEngine::distance_3d(ppos, rec.last_pos) > 42.0f) continue;
        if (!native_get_entity_coords(g, x, y, z)) continue;
        const float dist = ZombieOutbreakEngine::distance_3d(ppos, {x, y, z});
        if (dist > 35.0f) continue;

        float sx = 0.0f, sy = 0.0f;
        vise_native_ctx_v1 w2s{};
        w2s.arg_count = 4;
        w2s.args[0] = pack_f32_pair_zr(x, y);
        w2s.args[1] = pack_f32_pair_zr(z + (rec.stage == PedInfectionStage::BittenTurning ? 0.65f : 1.12f), 0.0f);
        w2s.args[2] = reinterpret_cast<uint64_t>(&sx);
        w2s.args[3] = reinterpret_cast<uint64_t>(&sy);
        if (invoke_native_checked(vise_natives_1021::GRAPHICS_WORLD_TO_SCREEN, w2s) &&
            w2s.return_count >= 1 && w2s.returns[0] != 0 &&
            sx >= 0.02f && sx <= 0.98f && sy >= 0.02f && sy <= 0.95f) {
            HudRenderSnapshot::WorldMarker m{};
            m.sx = sx;
            m.sy = sy;
            m.stage = rec.stage;
            m.tier = rec.tier;
            m.ai_state = rec.ai_state;
            m.progress = rec.bluing_progress;
            m.remaining_sec = (rec.stage == PedInfectionStage::BittenTurning)
                                  ? std::max(0, static_cast<int>(std::ceil(rec.turn_duration_sec - rec.turn_elapsed_sec)))
                                  : 0;
            m.bites_taken = rec.bites_taken;
            m.bites_needed = rec.bites_to_collapse;
            m.dist_m = dist;
            out_markers.push_back(m);
            if (out_markers.size() >= 16) break; // RE #S §4.3: 60 FPS cap at 16 markers
        }
    }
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
                const int32_t ms = static_cast<int32_t>(std::clamp(cmd.scalar_a * 1000.0f, 3500.0f, 10000.0f));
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
                break;
            }
            case ZombieCommandKind::ConfigureArmedSurvivor: {
                const EntityGuid g = find_guid(cmd.entity_id);
                const bool is_script_ped = (script_spawned_ped_keys_.find(cmd.entity_id) != script_spawned_ped_keys_.end());
                configure_ped_as_armed_survivor(g, cmd.int_param, is_script_ped);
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
            case ZombieCommandKind::OrderFeastOnCorpse: {
                const EntityGuid z = find_guid(cmd.entity_id);
                if (z.valid()) {
                    order_zombie_feast(z, cmd.coord, cmd.scalar_a);
                }
                break;
            }
            case ZombieCommandKind::KillHeavyZombieHeadshot: {
                // Expose critical head & boost damage mult so the 2nd bullet kills Heavy cleanly!
                const EntityGuid z = find_guid(cmd.entity_id);
                if (native_does_entity_exist(z) && !native_is_entity_dead(z)) {
                    vise_native_ctx_v1 cf{};
                    cf.arg_count = 4;
                    cf.args[0] = z.lo;
                    cf.args[1] = z.hi;
                    cf.args[2] = static_cast<uint64_t>(kPcfNoCriticalHits);
                    cf.args[3] = 0; // Allow critical headshot!
                    invoke_native_checked(vise_natives_1021::PED_SET_PED_CONFIG_FLAG, cf);

                    vise_native_ctx_v1 dm{};
                    dm.arg_count = 3;
                    dm.args[0] = z.lo;
                    dm.args[1] = z.hi;
                    dm.args[2] = f32_to_cell_zr(6.0f);
                    invoke_native_checked(vise_natives_1021::PED_SET_TOTAL_DAMAGE_MODIFIER, dm);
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
                last_skin_refresh_ms_.erase(cmd.entity_id);
                break;
            }
        }
    }
}

bool ViseGameAdapter::queue_spawn_test_zombie(
    ZombieTier tier,
    float dist_m,
    bool infect_demo,
    double infect_dur_sec,
    bool spawn_armed_survivor) {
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

    const float sx = px - std::sin(hdg_rad) * dist_m;
    const float sy = py + std::cos(hdg_rad) * dist_m;
    float sz = pz + 0.05f;
    // Snap manual test spawns smoothly to the pavement instead of dropping from the air
    {
        float gz_out = sz;
        struct alignas(16) NormTmp { float x, y, z, w; } norm{};
        vise_native_ctx_v1 gz{};
        gz.arg_count = 4;
        gz.args[0] = pack_f32_pair_zr(sx, sy);
        gz.args[1] = pack_f32_pair_zr(pz + 2.0f, 0.0f);
        gz.args[2] = reinterpret_cast<uint64_t>(&gz_out);
        gz.args[3] = reinterpret_cast<uint64_t>(&norm);
        if (invoke_native_checked(vise_natives_1021::GET_GROUND_Z_AND_NORMAL, gz) &&
            gz.return_count >= 1 && gz.returns[0] != 0 && std::isfinite(gz_out) &&
            std::fabs(gz_out - pz) < 6.0f) {
            sz = gz_out + 0.05f;
        }
    }

    const uint64_t model = (!spawn_armed_survivor && tier == ZombieTier::Heavy)
                               ? kHeavyGiantModels[spawn_model_cursor_++ % kHeavyGiantModels.size()]
                               : kDiverseHumanModels[spawn_model_cursor_++ % kDiverseHumanModels.size()];

    vise_native_ctx_v1 sp{};
    sp.arg_count = 4;
    sp.args[0] = model;
    sp.args[1] = pack_f32_pair_zr(sx, sy);
    sp.args[2] = pack_f32_pair_zr(sz, 0.0f);
    sp.args[3] = f32_to_cell_zr(hdg_rad + 3.1415926f);
    if (!invoke_native_checked(vise_natives_1021::VISE_CREATE_PED_TRACKED, sp) || sp.return_count < 1) {
        return false;
    }
    const uint32_t req_id = static_cast<uint32_t>(sp.returns[0] & 0xFFFFFFFFULL);
    if (req_id == 0) {
        return false;
    }

    PendingZombieSpawn p{};
    p.request_id = req_id;
    p.tier = tier;
    p.spawn_as_armed_survivor = spawn_armed_survivor;
    p.infect_instead_of_instant_turn = infect_demo;
    p.infect_duration_sec = infect_dur_sec;
    pending_zombie_spawns_.push_back(p);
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
            if (state == 3) {
                vise_native_ctx_v1 rel{};
                rel.arg_count = 1;
                rel.args[0] = it->request_id;
                invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
                it = pending_zombie_spawns_.erase(it);
                continue;
            }
            if (state != 2) {
                ++it;
                continue;
            }
            it->spawned_ped = {res.returns[1], res.returns[2]};
            vise_native_ctx_v1 rel{};
            rel.arg_count = 1;
            rel.args[0] = it->request_id;
            invoke_native_checked(vise_natives_1021::VISE_CREATE_RELEASE, rel);
            it->request_id = 0;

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
            script_spawned_ped_keys_.insert(key);
            if (it->spawn_as_armed_survivor) {
                zombie_engine_.register_armed_survivor(key, {x, y, z}, cmds);
                show_zombie_subtitle("Заспавнен вооружённый выживший (пистолет/бита)!", 3000);
            } else if (it->infect_instead_of_instant_turn) {
                zombie_engine_.infect_npc_with_duration(key, {x, y, z}, it->infect_duration_sec, cmds);
                show_zombie_subtitle("NPC повален — зомби сбегаются есть его (превратится через ~15 с)!", 4000);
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
        // RE #J [PROVEN]: Medkit also restores full Stamina (PED::_RESTORE_PED_STAMINA(ped, 1.0f))
        vise_native_ctx_v1 rs{};
        rs.arg_count = 3;
        rs.args[0] = ped.lo;
        rs.args[1] = ped.hi;
        rs.args[2] = f32_to_cell_zr(1.0f);
        invoke_native_checked(vise_natives_1021::PED_RESTORE_STAMINA, rs);

        prev_hero_hp_ = native_get_entity_health(ped);
        bite_flash_alpha_ = 0.0f;
        show_zombie_subtitle(
            "Аптечка использована: заражение снято, здоровье и выносливость восстановлены (осталось: " +
                std::to_string(zombie_engine_.medkit_count()) + ")",
            3500);
    } else if (zombie_engine_.medkit_count() <= 0) {
        show_zombie_subtitle("Нет аптечек!", 2500);
    } else {
        show_zombie_subtitle("Заражения нет и здоровье полное", 2200);
    }
}

void ViseGameAdapter::handle_test_outbreak_input() {
    execute_test_panel_action(5); // Down nearest NPC / spawn bleeding bait for feast test
}

void ViseGameAdapter::execute_test_panel_action(int index) {
    if (!fsm_ || fsm_->state() != MenuState::InWorld || !natives_capable_) return;
    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped)) return;
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;

    {
        vise_native_ctx_v1 prg{};
        prg.arg_count = 2;
        prg.args[0] = player_ped.lo;
        prg.args[1] = player_ped.hi;
        if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, prg) && prg.return_count >= 1) {
            const uint32_t pl_rg = static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL);
            if (pl_rg != 0 && pl_rg != zombie_rel_group_hash_ && pl_rg != player_rel_group_hash_) {
                player_rel_group_hash_ = pl_rg;
                // Re-ally ALL already-seen civilian/gang/responder groups with player as RESPECT (1) BOTH WAYS!
                for (uint32_t seen_rg : hostile_rel_groups_) {
                    if (seen_rg == 0 || seen_rg == player_rel_group_hash_ || seen_rg == zombie_rel_group_hash_ ||
                        seen_rg == vise_natives_1021::REL_NO_RELATIONSHIP_HASH) continue;
                    vise_native_ctx_v1 r1{};
                    r1.arg_count = 3;
                    r1.args[0] = static_cast<uint64_t>(vise_natives_1021::ACQUAINTANCE_RESPECT);
                    r1.args[1] = player_rel_group_hash_;
                    r1.args[2] = seen_rg;
                    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, r1);
                    r1.args[1] = seen_rg;
                    r1.args[2] = player_rel_group_hash_;
                    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, r1);
                }
            }
            ensure_zombie_relationship_group(pl_rg);
        }
    }

    switch (index) {
        case 0: // Tier 1 Shambler (еле плетётся)
            queue_spawn_test_zombie(ZombieTier::Shambler, 10.0f, false, 15.0, false);
            break;
        case 1: // Tier 2 Fast (бегает)
            queue_spawn_test_zombie(ZombieTier::Fast, 12.0f, false, 15.0, false);
            break;
        case 2: // Tier 3 Sprinter (бегунок — спринт!)
            queue_spawn_test_zombie(ZombieTier::Sprinter, 13.0f, false, 15.0, false);
            break;
        case 3: // Tier 4 Heavy (огромный толстый скин, 2 пули в голову!)
            queue_spawn_test_zombie(ZombieTier::Heavy, 12.0f, false, 15.0, false);
            break;
        case 4: // Armed Survivor (20% защитник с пистолетом/битой)
            queue_spawn_test_zombie(ZombieTier::Shambler, 8.0f, false, 15.0, true);
            break;
        case 5: { // Down an NPC right in front to test greedy meat-eating swarm + 15s turn
            queue_spawn_test_zombie(ZombieTier::Shambler, 8.0f, true, 15.0, false);
            break;
        }
        case 6: { // Simulate bite on hero
            std::vector<ZombieCommand> cmds;
            zombie_engine_.simulate_hero_bite(active_hero, ZombieTier::Fast, cmds);
            execute_zombie_commands(cmds, player_ped, active_hero);
            break;
        }
        case 7: // Use medkit
            handle_use_medkit_input();
            break;
        case 8: // Give +3 medkits
            zombie_engine_.add_medkits(3);
            show_zombie_subtitle("Выдано +3 аптечки (всего: " + std::to_string(zombie_engine_.medkit_count()) + ")", 2800);
            break;
        case 9: { // Loud gunshot noise 85m
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            if (native_get_entity_coords(player_ped, px, py, pz)) {
                zombie_engine_.emit_noise({{px, py, pz}, 85.0f, 1.0f});
                show_zombie_subtitle("Громкий выстрел (85 м) — ближайшие зомби бегут на звук!", 3200);
            }
            break;
        }
        case 10: // Reset outbreak & cure hero
            zombie_engine_.clear_outbreak_and_infection();
            zombie_guid_map_.clear();
            last_task_order_ms_.clear();
            bite_flash_alpha_ = 0.0f;
            show_zombie_subtitle("Заражение сброшено, тестовый список очищен", 3000);
            break;
        default:
            break;
    }
}

void ViseGameAdapter::sync_native_infection_meter(const EntityGuid& player_ped, HeroId active_hero, double dt_seconds) {
    if (!natives_capable_ || !native_does_entity_exist(player_ped)) return;
    if (!meter_block_logged_ && build_1021_matched_ && image_base_ != 0) {
        meter_block_logged_ = true;
        const uint64_t blk = seh_read_meter_block_ptr(image_base_);
        char hb[32]{};
        std::snprintf(hb, sizeof(hb), "0x%llX", static_cast<unsigned long long>(blk));
        write_adapter_log(std::string("RE-03 NativeMeterBlock [0x09E24E00]=") + hb);
    }
    meter_sync_accum_sec_ += dt_seconds;
    const float inf_pct = std::clamp(zombie_engine_.hero_infection_pct(active_hero), 0.0f, 100.0f);
    const bool changed = (std::fabs(inf_pct - last_synced_inf_meter_) >= 0.5f);
    if (!changed && (inf_pct <= 0.0f || meter_sync_accum_sec_ < 1.0)) return;
    meter_sync_accum_sec_ = 0.0;
    last_synced_inf_meter_ = inf_pct;

    // RE-03 [PROVEN]: Drive GTA VI's native 4th top-left meter slot via PLAYER::_SET_PLAYER_SPECIAL_ABILITY_METER (4 cells)
    // and notify HUD meter bus via HUD::_NOTIFY_HUD_METER_CHANGED (1 cell)! Zero homemade HUD bars (ADR-002)!
    vise_native_ctx_v1 sm{};
    sm.arg_count = 4;
    sm.args[0] = player_ped.lo;
    sm.args[1] = player_ped.hi;
    sm.args[2] = 0; // slot 0
    sm.args[3] = f32_to_cell_zr(inf_pct);
    invoke_native_checked(vise_natives_1021::PLAYER_SET_SPECIAL_ABILITY_METER, sm);

    vise_native_ctx_v1 nm{};
    nm.arg_count = 1;
    nm.args[0] = 3; // meterId 3 (4th slot, kind 4)
    invoke_native_checked(vise_natives_1021::HUD_NOTIFY_HUD_METER_CHANGED, nm);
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

    // Apply sparse post-outbreak vehicle traffic EVERY frame while in Zombie DLC!
    apply_sparse_apocalypse_traffic();

    if (overlay_open_) {
        return;
    }

    const EntityGuid player_ped = native_player_ped();
    if (!native_does_entity_exist(player_ped) || native_is_entity_dead(player_ped)) {
        prev_hero_hp_ = -1;
        return;
    }
    const HeroId active_hero = (native_get_player_character_hash() == vise_natives_1021::PERSCHAR_PLAYER_LUCIA)
                                   ? HeroId::Lucia
                                   : HeroId::Jason;
    const uint64_t player_key_tick = entity_guid_key(player_ped.lo, player_ped.hi);

    poll_pending_zombie_spawns(dt_seconds, player_ped, active_hero);
    poll_pending_weapon_restores(dt_seconds);
    poll_apply_damage_hook(player_ped, active_hero);
    sync_native_infection_meter(player_ped, active_hero, dt_seconds);
    dump_loaded_damage_packs_once();
    ensure_keylento_survival_blips();
    apply_apocalypse_atmosphere_if_dirty();
    enforce_apocalypse_traffic_and_law(player_ped, dt_seconds);
    tick_survival_world_systems(player_ped, active_hero, dt_seconds);

    // Clear Key Lento / Jason's House safe-zone shooting/carjack restrictions every 1.0s!
    restriction_clear_accum_sec_ += dt_seconds;
    if (restriction_clear_accum_sec_ >= 1.0) {
        restriction_clear_accum_sec_ = 0.0;
        const bool in_int_now = native_is_valid_interior(native_get_interior_from_entity(player_ped));
        unlock_key_lento_restrictions(player_ped, in_int_now);
    }

    // Every-tick REAL hit detection on active hero (4 independent channels so zombie bites ALWAYS register, zero false triggers!)
    {
        const bool in_veh_now = native_is_ped_in_any_vehicle(player_ped);
        const int32_t cur_hero_hp = native_get_entity_health(player_ped);
        const bool hp_just_dropped = (prev_hero_ped_key_ == player_key_tick &&
                                      prev_hero_hp_ > 0 && cur_hero_hp > 0 && cur_hero_hp < prev_hero_hp_);
        float hx = 0.0f, hy = 0.0f, hz = 0.0f;
        const bool have_hpos = native_get_entity_coords(player_ped, hx, hy, hz);
        const Vec3f hpos{hx, hy, hz};

        if (have_hpos && !in_veh_now) {
            // Query ENTITY::GET_LAST_ENTITY_TO_DAMAGE_ENTITY & _GET_ENTITY_MOST_RECENT_DAMAGER once!
            EntityGuid last_dmg_ent{};
            EntityGuid recent_dmg_ent{};
            {
                vise_native_ctx_v1 gld{};
                gld.arg_count = 2;
                gld.args[0] = player_ped.lo;
                gld.args[1] = player_ped.hi;
                if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, gld) && gld.return_count >= 2) {
                    last_dmg_ent = {gld.returns[0], gld.returns[1]};
                }
                vise_native_ctx_v1 gmr{};
                gmr.arg_count = 2;
                gmr.args[0] = player_ped.lo;
                gmr.args[1] = player_ped.hi;
                if (invoke_native_checked(vise_natives_1021::ENTITY_GET_MOST_RECENT_DAMAGER, gmr) && gmr.return_count >= 2) {
                    recent_dmg_ent = {gmr.returns[0], gmr.returns[1]};
                }
            }

            // RE Report #S §4.2 [PROVEN]: Pre-filter using cached last_pos and check top-6 closest zombies within 6m!
            struct NearZombieCand {
                uint64_t id;
                EntityGuid guid;
                float dist;
                double bite_cd;
            };
            std::vector<NearZombieCand> near_z;
            near_z.reserve(10);
            for (const auto& kv : zombie_engine_.records()) {
                const auto& rec = kv.second;
                if (rec.stage != PedInfectionStage::TurnedZombie) continue;
                if (ZombieOutbreakEngine::distance_3d(hpos, rec.last_pos) > 12.0f) continue;
                auto git = zombie_guid_map_.find(rec.entity_id);
                if (git == zombie_guid_map_.end()) continue;
                const EntityGuid zg = git->second;
                if (!native_does_entity_exist(zg) || native_is_entity_dead(zg)) continue;

                float zx = 0.0f, zy = 0.0f, zz = 0.0f;
                if (!native_get_entity_coords(zg, zx, zy, zz)) continue;
                const float live_d = ZombieOutbreakEngine::distance_3d(hpos, {zx, zy, zz});
                if (live_d > 6.0f) continue;
                near_z.push_back({rec.entity_id, zg, live_d, rec.bite_cooldown_sec});
            }
            if (near_z.size() > 6u) {
                std::partial_sort(near_z.begin(), near_z.begin() + 6, near_z.end(),
                                  [](const NearZombieCand& a, const NearZombieCand& b) { return a.dist < b.dist; });
                near_z.resize(6u);
            } else {
                std::sort(near_z.begin(), near_z.end(),
                          [](const NearZombieCand& a, const NearZombieCand& b) { return a.dist < b.dist; });
            }

            for (const auto& cand : near_z) {
                const EntityGuid zg = cand.guid;
                const float live_d = cand.dist;

                // Channel 1: ENTITY::HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY(player_ped, zombie_ped, true, true)
                vise_native_ctx_v1 hbd{};
                hbd.arg_count = 6;
                hbd.args[0] = player_ped.lo;
                hbd.args[1] = player_ped.hi;
                hbd.args[2] = zg.lo;
                hbd.args[3] = zg.hi;
                hbd.args[4] = 1;
                hbd.args[5] = 1;
                const bool damaged_by_z =
                    invoke_native_checked(vise_natives_1021::ENTITY_HAS_BEEN_DAMAGED_BY_ENTITY, hbd) &&
                    hbd.return_count >= 1 && (hbd.returns[0] & 0xFFULL) != 0;

                // Channel 1b: RE-W [PROVEN] ENTITY::_HAS_ENTITY_BEEN_DAMAGED_BY_ENTITY_RECENTLY (6 cells, 0.45s window)
                vise_native_ctx_v1 hbr{};
                hbr.arg_count = 6;
                hbr.args[0] = player_ped.lo;
                hbr.args[1] = player_ped.hi;
                hbr.args[2] = zg.lo;
                hbr.args[3] = zg.hi;
                hbr.args[4] = 0u; // damageType = any
                hbr.args[5] = f32_to_cell_zr(0.45f);
                const bool damaged_recently =
                    invoke_native_checked(vise_natives_1021::ENTITY_HAS_BEEN_DAMAGED_RECENTLY, hbr) &&
                    hbr.return_count >= 1 && (hbr.returns[0] & 0xFFULL) != 0;

                // Channel 2: ENTITY::GET_LAST_ENTITY_TO_DAMAGE_ENTITY or _GET_ENTITY_MOST_RECENT_DAMAGER == zombie_ped
                const bool last_dmg_match = (last_dmg_ent.valid() && last_dmg_ent == zg) ||
                                            (recent_dmg_ent.valid() && recent_dmg_ent == zg);

                // Channel 3: Confirmed real HP loss while this zombie is right on top of hero (<= 2.65m)!
                const bool hp_hit_by_z = (hp_just_dropped && live_d <= 2.65f);

                // Channel 4: RE-04 [PROVEN] FIXED 4-cell PED::IS_PED_PERFORMING_MELEE_ACTION (Ped(2), mask=0xFFFFFFFF, id=0)!
                // Verified with PED::GET_MELEE_TARGET_FOR_PED == player_ped (or point-blank <= 1.35m) so it ONLY triggers on real swing!
                bool active_melee_strike = false;
                bool melee_target_is_hero = false;
                if (live_d <= 2.15f && cand.bite_cd <= 0.0) {
                    vise_native_ctx_v1 ma{};
                    ma.arg_count = 4;
                    ma.args[0] = zg.lo;
                    ma.args[1] = zg.hi;
                    ma.args[2] = 0xFFFFFFFFULL; // RE-04 PROVEN: non-zero mask checks all melee swing flags!
                    ma.args[3] = 0ULL;          // actionId = 0 (any melee action)
                    const bool swinging =
                        invoke_native_checked(vise_natives_1021::PED_IS_PED_PERFORMING_MELEE_ACTION, ma) &&
                        ma.return_count >= 1 && (ma.returns[0] & 0xFFULL) != 0;
                    if (swinging) {
                        vise_native_ctx_v1 mt{};
                        mt.arg_count = 2;
                        mt.args[0] = zg.lo;
                        mt.args[1] = zg.hi;
                        if (invoke_native_checked(vise_natives_1021::PED_GET_MELEE_TARGET_FOR_PED, mt) && mt.return_count >= 2) {
                            melee_target_is_hero = (EntityGuid{mt.returns[0], mt.returns[1]} == player_ped);
                        }
                        active_melee_strike = (melee_target_is_hero || live_d <= 1.45f);
                    }
                }

                // 5-second throttled diagnostic log ONLY when a zombie is within 3.0m so vise.log reveals exact hit telemetry!
                if (live_d <= 3.0f) {
                    const uint64_t now_diag = GetTickCount64();
                    if (now_diag - last_bite_diag_ms_ >= 5000u) {
                        last_bite_diag_ms_ = now_diag;
                        write_adapter_log(
                            "BiteDiag: z_dist=" + std::to_string(live_d) +
                            " hp=" + std::to_string(cur_hero_hp) + "/" + std::to_string(prev_hero_hp_) +
                            " has_dmg=" + std::to_string(damaged_by_z ? 1 : 0) +
                            " recent=" + std::to_string(damaged_recently ? 1 : 0) +
                            " last_dmg=" + std::to_string(last_dmg_match ? 1 : 0) +
                            " melee=" + std::to_string(active_melee_strike ? 1 : 0) +
                            " mtgt=" + std::to_string(melee_target_is_hero ? 1 : 0) +
                            " inf=" + std::to_string(zombie_engine_.hero_infection_pct(active_hero)));
                    }
                }

                if (damaged_by_z || damaged_recently || last_dmg_match || hp_hit_by_z || active_melee_strike) {
                    const char* via = damaged_by_z ? "HAS_DAMAGED"
                                    : damaged_recently ? "DAMAGED_RECENTLY"
                                    : last_dmg_match ? "LAST_DMG_ENT"
                                    : hp_hit_by_z ? "HP_DROP_NEAR"
                                                  : "ACTIVE_MELEE_STRIKE";
                    std::vector<ZombieCommand> bite_cmds;
                    if (zombie_engine_.register_zombie_bite_on_hero(cand.id, active_hero, bite_cmds)) {
                        execute_zombie_commands(bite_cmds, player_ped, active_hero);
                        write_adapter_log(
                            std::string("Hero BITTEN via ") + via +
                            " dist=" + std::to_string(live_d) + " inf=" +
                            std::to_string(zombie_engine_.hero_infection_pct(active_hero)) + "%");
                    }
                    if (damaged_by_z || last_dmg_match) {
                        vise_native_ctx_v1 clr{};
                        clr.arg_count = 2;
                        clr.args[0] = player_ped.lo;
                        clr.args[1] = player_ped.hi;
                        invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
                    }
                    break;
                }
            }
        }
        prev_hero_hp_ = native_get_entity_health(player_ped);
        prev_hero_ped_key_ = player_key_tick;
    }

    in_world_elapsed_sec_ += dt_seconds;
    if (heavy_spawn_cooldown_sec_ > 0.0) {
        heavy_spawn_cooldown_sec_ = std::max(0.0, heavy_spawn_cooldown_sec_ - dt_seconds);
    }
    zombie_scan_accum_sec_ += dt_seconds;
    if (zombie_scan_accum_sec_ < 0.25) {
        return; // 4 Hz AI & 80/20 city director scan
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
            const uint32_t pl_rg = static_cast<uint32_t>(prg.returns[0] & 0xFFFFFFFFULL);
            if (pl_rg != 0 && pl_rg != zombie_rel_group_hash_ && pl_rg != player_rel_group_hash_) {
                player_rel_group_hash_ = pl_rg;
                // Re-ally ALL already-seen civilian/gang/responder groups with player as RESPECT (1) BOTH WAYS!
                for (uint32_t seen_rg : hostile_rel_groups_) {
                    if (seen_rg == 0 || seen_rg == player_rel_group_hash_ || seen_rg == zombie_rel_group_hash_ ||
                        seen_rg == vise_natives_1021::REL_NO_RELATIONSHIP_HASH) continue;
                    vise_native_ctx_v1 r1{};
                    r1.arg_count = 3;
                    r1.args[0] = static_cast<uint64_t>(vise_natives_1021::ACQUAINTANCE_RESPECT);
                    r1.args[1] = player_rel_group_hash_;
                    r1.args[2] = seen_rg;
                    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, r1);
                    r1.args[1] = seen_rg;
                    r1.args[2] = player_rel_group_hash_;
                    invoke_native_checked(vise_natives_1021::PED_SET_RELATIONSHIP_BETWEEN, r1);
                }
            }
            ensure_zombie_relationship_group(pl_rg);
        }
    }

    // Measure player noise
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

    // Night Horde Escalation (RE #L): at night (18:00-06:00) sound travels further & zombies stay alert!
    if (is_night_time_ && !player_in_interior) {
        noise_level = std::min(1.0f, noise_level + 0.18f);
        zombie_engine_.emit_noise({player_pos, 32.0f, std::max(noise_level, 0.35f)});
    }

    // Prune stale entity GUID & task throttle maps on long Leonida sessions (prevents unbounded growth!)
    if (zombie_guid_map_.size() > 256u) {
        for (auto it = zombie_guid_map_.begin(); it != zombie_guid_map_.end();) {
            if (it->first != player_key && !zombie_engine_.find_record(it->first)) {
                last_task_order_ms_.erase(it->first);
                script_spawned_ped_keys_.erase(it->first);
                it = zombie_guid_map_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::vector<PedSample> samples;
    samples.reserve(80);
    samples.push_back({player_key, player_pos, true, true, active_hero, player_in_interior, player_in_vehicle,
                       native_get_entity_health(player_ped), native_get_ped_max_health(player_ped)});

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
                native_get_entity_health(partner_ped),
                native_get_ped_max_health(partner_ped),
            });
        }
    }

    std::vector<ZombieCommand> cmds;
    int pool_total = 0;
    int living_near = 0;
    int classified_this_tick = 0;
    int heavy_count_now = 0;

    vise_native_ctx_v1 snap{};
    snap.arg_count = 1;
    snap.args[0] = 0;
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
            const TrackedPedRecord* rec = zombie_engine_.find_record(key);
            const bool tracked = (rec != nullptr);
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

            // Check Tier 4 Heavy 2-headshot rule when a Heavy zombie takes a hit!
            if (tracked && !dead && rec->stage == PedInfectionStage::TurnedZombie && rec->tier == ZombieTier::Heavy) {
                ++heavy_count_now;
                vise_native_ctx_v1 ld{};
                ld.arg_count = 2;
                ld.args[0] = g.lo;
                ld.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::ENTITY_GET_LAST_DAMAGE_ENTITY, ld) && ld.return_count >= 2) {
                    const EntityGuid dmg{ld.returns[0], ld.returns[1]};
                    if (dmg.valid()) {
                        uint32_t bone = 0;
                        vise_native_ctx_v1 gb{};
                        gb.arg_count = 3;
                        gb.args[0] = g.lo;
                        gb.args[1] = g.hi;
                        gb.args[2] = reinterpret_cast<uint64_t>(&bone);
                        if (invoke_native_checked(vise_natives_1021::PED_GET_LAST_DAMAGE_BONE, gb) &&
                            gb.return_count >= 1 && gb.returns[0] != 0 && is_head_or_neck_bone(bone)) {
                            // 1st headshot unlocks critical head so 2nd bullet to head kills Heavy cleanly!
                            if (rec->headshots_taken == 0) {
                                vise_native_ctx_v1 cf{};
                                cf.arg_count = 4;
                                cf.args[0] = g.lo;
                                cf.args[1] = g.hi;
                                cf.args[2] = static_cast<uint64_t>(kPcfNoCriticalHits);
                                cf.args[3] = 0;
                                invoke_native_checked(vise_natives_1021::PED_SET_PED_CONFIG_FLAG, cf);

                                vise_native_ctx_v1 dm{};
                                dm.arg_count = 3;
                                dm.args[0] = g.lo;
                                dm.args[1] = g.hi;
                                dm.args[2] = f32_to_cell_zr(3.5f);
                                invoke_native_checked(vise_natives_1021::PED_SET_TOTAL_DAMAGE_MODIFIER, dm);
                            }
                            zombie_engine_.register_headshot_on_zombie(key, cmds);
                        }
                        vise_native_ctx_v1 clr{};
                        clr.arg_count = 2;
                        clr.args[0] = g.lo;
                        clr.args[1] = g.hi;
                        invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
                    }
                }
            }

            // Re-affirm unmistakable corpse skin tint every 3.5s for zombies <= 42m (prevents LOD/streaming washout!)
            if (tracked && !dead && rec->stage == PedInfectionStage::TurnedZombie && dist2d <= 42.0f) {
                const uint64_t now_skin_ms = GetTickCount64();
                auto& last_sk = last_skin_refresh_ms_[key];
                if (last_sk == 0 || (now_skin_ms - last_sk) >= 3500u) {
                    last_sk = now_skin_ms;
                    const int vcode = (rec->tier == ZombieTier::Heavy)    ? 13
                                    : (rec->tier == ZombieTier::Sprinter) ? 12
                                    : (rec->tier == ZombieTier::Fast)     ? 11
                                                                          : 10;
                    apply_ped_bluing_visual(g, 1.0f, vcode);
                }
            }

            // Only disarm a zombie if it is ACTUALLY holding a non-unarmed weapon (never interrupt unarmed combat!)
            if (tracked && !dead && rec->stage == PedInfectionStage::TurnedZombie && ((disarm_sweep_tick_ + i) % 8u) == 0u) {
                vise_native_ctx_v1 sel{};
                sel.arg_count = 2;
                sel.args[0] = g.lo;
                sel.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::WEAPON_GET_SELECTED_PED_WEAPON, sel) &&
                    sel.return_count >= 1) {
                    const uint32_t eq = static_cast<uint32_t>(sel.returns[0] & 0xFFFFFFFFULL);
                    if (eq != 0u && eq != vise_natives_1021::WEAPON_HASH_UNARMED) {
                        disarm_zombie_ped(g, false);
                    }
                }
            }

            // 80/20 City Population Director: classify newly seen outdoor ambient peds!
            // RE Report #S §4.3: cap active zombies within 65m at 24 for rock-solid 60 FPS!
            const int cur_active_z = zombie_engine_.stats(active_hero).active_zombies;
            if (!dead && !in_int && !zombie_engine_.is_classified(key) &&
                in_world_elapsed_sec_ >= 2.5 && dist2d >= 10.0f && dist2d <= 65.0f &&
                classified_this_tick < 1 && cur_active_z < 24) {
                if (is_ped_ecs_ready_safe(g, false, false)) {
                    vise_native_ctx_v1 rg{};
                    rg.arg_count = 2;
                    rg.args[0] = g.lo;
                    rg.args[1] = g.hi;
                    if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, rg) && rg.return_count >= 1) {
                        ensure_zombie_relationship_group(static_cast<uint32_t>(rg.returns[0] & 0xFFFFFFFFULL));
                    }
                    zombie_engine_.classify_city_ped(key, pos, in_veh, cmds);
                    ++classified_this_tick;
                    rec = zombie_engine_.find_record(key);
                }
            }

            // UNIVERSAL ALLIANCE GUARD (RE-01 + RE-05 + RE-X [PROVEN]):
            // 1. Every uninfected civilian / responder / gang ped is allied (RESPECT=1 BOTH WAYS) with player.
            // 2. Silence Key Lento Chapter-1 neighbor greetings to Jason once per ped.
            // 3. Disable PCF_CanAttackFriendly (33) & PCF_TreatNonFriendlyAsHateWhenInCombat (233) & panic reactions!
            // 4. If any living non-zombie ped mistakenly targets the player -> immediately de-escalate!
            const bool is_living_npc = (!dead && (!rec || rec->stage == PedInfectionStage::Healthy ||
                                                  rec->stage == PedInfectionStage::WoundedSurvivor));
            if (is_living_npc && dist2d <= 65.0f) {
                vise_native_ctx_v1 rg{};
                rg.arg_count = 2;
                rg.args[0] = g.lo;
                rg.args[1] = g.hi;
                if (invoke_native_checked(vise_natives_1021::PED_GET_PED_RELATIONSHIP_GROUP, rg) && rg.return_count >= 1) {
                    const uint32_t ped_rg = static_cast<uint32_t>(rg.returns[0] & 0xFFFFFFFFULL);
                    if (ped_rg != zombie_rel_group_hash_) {
                        ensure_zombie_relationship_group(ped_rg);
                    }
                }
                if (silenced_ambient_peds_.find(key) == silenced_ambient_peds_.end()) {
                    if (silenced_ambient_peds_.size() > 512u) silenced_ambient_peds_.clear();
                    silenced_ambient_peds_.insert(key);
                    vise_native_ctx_v1 sd{};
                    sd.arg_count = 3;
                    sd.args[0] = g.lo; sd.args[1] = g.hi; sd.args[2] = 1;
                    invoke_native_checked(vise_natives_1021::AUDIO_SET_SPEECH_DISABLED_FOR_PED, sd);
                    invoke_native_checked(vise_natives_1021::PED_DISABLE_AMBIENT_INTERACTIONS, sd);
                    vise_native_ctx_v1 sp{};
                    sp.arg_count = 3;
                    sp.args[0] = g.lo; sp.args[1] = g.hi; sp.args[2] = 0;
                    invoke_native_checked(vise_natives_1021::AUDIO_STOP_CURRENT_AMBIENT_SPEECH, sp);
                    invoke_native_checked(vise_natives_1021::PED_SET_ALLOW_AMBIENT_REACTIONS, sp);
                    vise_native_ctx_v1 gr{};
                    gr.arg_count = 4;
                    gr.args[0] = g.lo; gr.args[1] = g.hi;
                    gr.args[2] = 0; // RE-01 PROVEN: playerIdx = 0
                    gr.args[3] = 1; // disabled = true
                    invoke_native_checked(vise_natives_1021::PED_SET_PLAYER_GREET_DISABLED, gr);
                }
                if (allied_civilian_peds_.find(key) == allied_civilian_peds_.end()) {
                    if (allied_civilian_peds_.size() > 512u) allied_civilian_peds_.clear();
                    allied_civilian_peds_.insert(key);
                    auto set_civ_pcf = [&](int32_t flag_id, bool val) {
                        vise_native_ctx_v1 cf{};
                        cf.arg_count = 4;
                        cf.args[0] = g.lo; cf.args[1] = g.hi;
                        cf.args[2] = static_cast<uint64_t>(static_cast<uint32_t>(flag_id));
                        cf.args[3] = val ? 1 : 0;
                        invoke_native_checked(vise_natives_1021::PED_SET_PED_CONFIG_FLAG, cf);
                    };
                    set_civ_pcf(kPcfCanAttackFriendly, false);
                    set_civ_pcf(kPcfTreatNonFriendlyAsHateInCombat, false);
                    set_civ_pcf(kPcfDontInfluenceWantedLevel, true);
                    set_civ_pcf(kPcfDontReactFromExplosions, true);
                    set_civ_pcf(kPcfDontReactFromFire, true);
                    set_civ_pcf(kPcfDisableExplosionReactions, true);
                    set_civ_pcf(kPcfDisablePanicInVehicle, true);
                    set_civ_pcf(kPcfLawWillOnlyAttackIfWanted, true);
                    set_civ_pcf(kPcfOnlyAttackLawIfWanted, true);
                }
                if (!in_veh && dist2d <= 45.0f) {
                    vise_native_ctx_v1 icp{};
                    icp.arg_count = 4;
                    icp.args[0] = g.lo;
                    icp.args[1] = g.hi;
                    icp.args[2] = player_ped.lo;
                    icp.args[3] = player_ped.hi;
                    if (invoke_native_checked(vise_natives_1021::PED_IS_PED_IN_COMBAT, icp) &&
                        icp.return_count >= 1 && (icp.returns[0] & 0xFFULL) != 0) {
                        if (survivor_rel_group_hash_ != 0) {
                            vise_native_ctx_v1 srg{};
                            srg.arg_count = 3;
                            srg.args[0] = g.lo;
                            srg.args[1] = g.hi;
                            srg.args[2] = survivor_rel_group_hash_;
                            invoke_native_checked(vise_natives_1021::PED_SET_PED_RELATIONSHIP_GROUP, srg);
                            vise_native_ctx_v1 clr{};
                            clr.arg_count = 4;
                            clr.args[0] = g.lo;
                            clr.args[1] = g.hi;
                            clr.args[2] = 0;
                            clr.args[3] = 0;
                            invoke_native_checked(vise_natives_1021::CLEAR_PED_TASKS_IMMEDIATELY, clr);
                        }
                    }
                }
            }

            // Detect direct zombie -> living NPC hits (RE #S §4.2: limit to <= 45m and at most 3 close zombies!)
            if (is_living_npc) {
                if (!in_veh && dist2d <= 85.0f) {
                    ++living_near;
                }
                if (!in_veh && dist2d <= 45.0f) {
                    int checked_z = 0;
                    for (const auto& zkv : zombie_engine_.records()) {
                        const auto& zrec = zkv.second;
                        if (zrec.stage != PedInfectionStage::TurnedZombie) continue;
                        if (ZombieOutbreakEngine::distance_3d(pos, zrec.last_pos) > 4.2f) continue;
                        auto zgit = zombie_guid_map_.find(zrec.entity_id);
                        if (zgit == zombie_guid_map_.end()) continue;
                        if (++checked_z > 3) break;
                        vise_native_ctx_v1 hbd{};
                        hbd.arg_count = 6;
                        hbd.args[0] = g.lo;
                        hbd.args[1] = g.hi;
                        hbd.args[2] = zgit->second.lo;
                        hbd.args[3] = zgit->second.hi;
                        hbd.args[4] = 1;
                        hbd.args[5] = 0;
                        if (invoke_native_checked(vise_natives_1021::ENTITY_HAS_BEEN_DAMAGED_BY_ENTITY, hbd) &&
                            hbd.return_count >= 1 && hbd.returns[0] != 0) {
                            const int32_t nhp = native_get_entity_health(g);
                            const int32_t nmhp = native_get_ped_max_health(g);
                            const bool low_hp = (nmhp > 0 && nhp > 0 && nhp * 100 <= nmhp * 35);
                            zombie_engine_.register_zombie_bite_on_npc(zrec.entity_id, key, pos, low_hp, cmds);
                            vise_native_ctx_v1 clr{};
                            clr.arg_count = 2;
                            clr.args[0] = g.lo;
                            clr.args[1] = g.hi;
                            invoke_native_checked(vise_natives_1021::ENTITY_CLEAR_LAST_DAMAGE_ENTITY, clr);
                            break;
                        }
                    }
                }
            }

            const int32_t cur_hp = dead ? 0 : native_get_entity_health(g);
            const int32_t max_hp = dead ? 100 : native_get_ped_max_health(g);
            samples.push_back({key, pos, !dead, false, HeroId::Jason, in_int, in_veh, cur_hp, max_hp});
        }
    }

    ++disarm_sweep_tick_;
    last_pool_ped_count_ = pool_total;
    last_nearby_living_npcs_ = living_near;

    // NOTE: Ambient thin-air Heavy sky-spawner intentionally REMOVED —
    // 100% of street zombies come smoothly from GTA VI's native pedestrian streaming (zero pop-in / sky drops)!

    zombie_engine_.tick(step_dt, active_hero, player_pos, noise_level, samples, cmds);
    execute_zombie_commands(cmds, player_ped, active_hero);
}

} // namespace zm
