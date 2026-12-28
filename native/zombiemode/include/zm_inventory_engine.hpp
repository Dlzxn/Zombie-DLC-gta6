#pragma once

#include "zm_save_engine.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace zm {

// Pure ADR-001 Container Inventory, Physical Bags (with 1-Weapon Slot),
// Scattered Ammo Items, Build Materials, Vehicle Trunks & Interruptible Food (R03, R04).
// ZERO Windows or VISE headers allowed here.

enum class ItemType : uint8_t {
    EnergyDrink = 0, // +15 HP, +0.50 stamina, drink 2.0s
    SodaCan     = 1, // +10 HP, +0.25 stamina, drink 1.8s
    RationBread = 2, // +25 HP, +0.20 stamina, eat 2.5s
    Medkit      = 3, // Full cure infection + full HP + full stamina, 2.5s
    Bandage     = 4, // +20 HP, -15% infection, 1.8s
    FuelCan     = 5, // Vehicle refuel/repair material
    CarBattery  = 6, // Vehicle electrical repair material
    Toolbox     = 7, // Vehicle mechanical repair material
    AmmoPistol  = 8, // +12 pistol/handgun rounds (apply to equipped weapon!)
    AmmoShotgun = 9, // +8 shotgun shells (apply to equipped weapon!)
    AmmoRifle   = 10,// +20 rifle/SMG rounds (apply to equipped weapon!)
    WoodScrap   = 11,// Building material (barricades, Jason's House)
    MetalScrap  = 12,// Building material (barriers, fences, Jason's House)
};

enum class ItemCategory : uint8_t {
    FoodMed  = 0,
    Ammo     = 1,
    Vehicle  = 2,
    Material = 3,
};

struct ItemSpec {
    ItemType type = ItemType::SodaCan;
    ItemCategory category = ItemCategory::FoodMed;
    const char* name_ru = "";
    const char* short_ru = "";
    const char* desc_ru = "";
    int max_stack = 4;
    bool consumable = false;
    bool is_drink = false;
    bool heals_infection = false;
    bool is_ammo = false;
    int ammo_rounds = 0;
    float hp_restore = 0.0f;
    float stamina_restore = 0.0f;
    float infection_reduce = 0.0f;
    bool full_cure = false;
    double consume_duration_sec = 2.0;
};

struct ItemStack {
    ItemType type = ItemType::SodaCan;
    int count = 1;
};

enum class BagTier : uint8_t {
    None        = 0, // Pockets, Vehicle Trunk or Safehouse Stash
    ClutchBag   = 1, // +4 slots  (prop_am_bag_clutch_01a)
    FirstAidBag = 2, // +6 slots  (prop_am_com_bag_firstaid_01a)
    Backpack    = 3, // +10 slots (prop_am_backpack_01a)
    DuffleBag   = 4, // +16 slots (prop_am_con_bag_player_duffle_01a)
};

enum class ContainerLocation : uint8_t {
    PocketsJason   = 0,
    PocketsLucia   = 1,
    EquippedJason  = 2,
    EquippedLucia  = 3,
    DroppedInWorld = 4,
    SafehouseStash = 5,
    VehicleTrunk   = 6, // RE Report #Q [PROVEN]: Physical vehicle trunk (doorIdx = 5)
};

struct InventoryContainer {
    uint32_t id = 0;
    std::string name_ru;
    BagTier bag_tier = BagTier::None;
    ContainerLocation location = ContainerLocation::PocketsJason;
    int capacity_slots = 6;
    uint64_t vehicle_key = 0; // Non-zero for VehicleTrunk containers
    double world_x = 0.0;
    double world_y = 0.0;
    double world_z = 0.0;
    std::vector<ItemStack> items;

    // 1-Weapon storage slot inside physical bags (like GTA VI duffle/backpack)
    uint32_t stored_weapon_hash = 0;
    uint32_t stored_ammo_hash = 0;
    int32_t stored_weapon_ammo = 0;
    std::string stored_weapon_name;

    bool is_bag() const { return bag_tier != BagTier::None; }
    bool has_stored_weapon() const { return stored_weapon_hash != 0u; }
    int used_slots() const { return static_cast<int>(items.size()); }
};

struct ActiveConsumption {
    bool active = false;
    HeroId hero = HeroId::Jason;
    uint32_t container_id = 0;
    ItemType item_type = ItemType::SodaCan;
    double elapsed_sec = 0.0;
    double duration_sec = 2.0;
    double start_x = 0.0;
    double start_y = 0.0;
    double start_z = 0.0;

    float progress() const {
        if (!active || duration_sec <= 0.01) return 0.0f;
        const double p = elapsed_sec / duration_sec;
        return static_cast<float>(p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p));
    }
};

struct ConsumeCompletion {
    HeroId hero = HeroId::Jason;
    ItemType item_type = ItemType::SodaCan;
    float hp_restore = 0.0f;
    float stamina_restore = 0.0f;
    float infection_reduce = 0.0f;
    bool full_cure = false;
    std::string summary_ru;
};

class InventoryEngine {
public:
    InventoryEngine();

    static ItemSpec item_spec(ItemType type);
    static int bag_capacity(BagTier tier);
    static const char* bag_default_name_ru(BagTier tier);
    static int trunk_slots_for_vehicle_class(int veh_class);

    void reset_for_new_world();

    // Container accessors
    const std::vector<InventoryContainer>& containers() const { return containers_; }
    const InventoryContainer* find_container(uint32_t id) const;
    InventoryContainer* find_container_mut(uint32_t id);

    uint32_t pockets_id(HeroId hero) const;
    uint32_t stash_id() const { return stash_id_; }
    uint32_t equipped_bag_id(HeroId hero) const; // 0 if no bag equipped
    uint32_t get_or_create_vehicle_trunk(uint64_t vehicle_key, int capacity_slots, const std::string& label_ru, bool seed_loot = false);
    std::vector<uint32_t> accessible_containers_for_hero(HeroId hero, bool near_safehouse, uint32_t nearby_trunk_id = 0) const;

    // Add/Remove items
    bool add_item_to_container(uint32_t container_id, ItemType type, int count = 1);
    bool add_item_to_hero(HeroId hero, ItemType type, int count = 1);
    bool consume_one_item_from_container(uint32_t container_id, size_t item_idx);
    bool consume_one_item_from_hero(HeroId hero, ItemType type);
    bool spend_hero_materials(HeroId hero, int wood, int metal);
    int count_item_for_hero(HeroId hero, ItemType type) const;

    // 1-Weapon storage inside a physical bag (strictly max 1 gun per bag!)
    bool store_weapon_in_bag(
        uint32_t bag_id,
        uint32_t weapon_hash,
        uint32_t ammo_hash,
        int32_t ammo,
        const std::string& weapon_name_ru,
        std::string* msg_out = nullptr);
    bool take_weapon_from_bag(
        uint32_t bag_id,
        uint32_t& out_weapon_hash,
        uint32_t& out_ammo_hash,
        int32_t& out_ammo,
        std::string& out_weapon_name_ru,
        std::string* msg_out = nullptr);

    // Transfer & Bag lifecycle
    bool transfer_one_item(uint32_t src_id, size_t item_idx, uint32_t dst_id, std::string* msg_out = nullptr);
    bool take_one_item_from_trunk_to_hero(uint32_t trunk_id, size_t item_idx, HeroId hero, std::string* msg_out = nullptr);
    bool transfer_one_to_partner(HeroId from_hero, uint32_t src_id, size_t item_idx, std::string* msg_out = nullptr);
    uint32_t spawn_bag_in_world(BagTier tier, double x, double y, double z, const std::string& custom_name = "");
    bool drop_equipped_bag(HeroId hero, double x, double y, double z, uint32_t* dropped_id_out = nullptr, std::string* msg_out = nullptr);
    bool pickup_world_bag(HeroId hero, uint32_t bag_id, double drop_old_x, double drop_old_y, double drop_old_z, std::string* msg_out = nullptr);
    uint32_t find_nearest_dropped_bag(double x, double y, double z, double max_dist_m, double* out_dist = nullptr) const;

    // R04 Interruptible Food / Meds consumption
    bool begin_consume(
        HeroId hero,
        uint32_t container_id,
        size_t item_idx,
        float cur_hp,
        float max_hp,
        float cur_infection_pct,
        double hero_x,
        double hero_y,
        double hero_z,
        std::string* msg_out = nullptr);
    void cancel_consume(const std::string& reason_ru = "", std::string* msg_out = nullptr);
    std::optional<ConsumeCompletion> tick_consume(
        double dt_seconds,
        double hero_x,
        double hero_y,
        double hero_z,
        bool hero_took_damage,
        std::string* interrupted_msg_out = nullptr);
    const ActiveConsumption& active_consumption() const { return active_consume_; }

    // Backward-compatible single-line serialization for WorldSaveData::inventory_blob
    std::string serialize_blob() const;
    bool deserialize_blob(const std::string& blob);

private:
    uint32_t next_container_id_ = 1;
    uint32_t jason_pockets_id_ = 0;
    uint32_t lucia_pockets_id_ = 0;
    uint32_t stash_id_ = 0;
    std::vector<InventoryContainer> containers_;
    ActiveConsumption active_consume_{};

    bool remove_one_by_type(uint32_t container_id, ItemType type);
};

} // namespace zm
