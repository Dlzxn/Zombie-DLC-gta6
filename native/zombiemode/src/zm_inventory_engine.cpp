#include "zm_inventory_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace zm {

namespace {

std::string sanitize_token(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char c : in) {
        if (c == ';' || c == '|' || c == ',' || c == ':' || c == '=' || c == '\n' || c == '\r' || c == '~') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

InventoryEngine::InventoryEngine() {
    reset_for_new_world();
}

ItemSpec InventoryEngine::item_spec(ItemType type) {
    switch (type) {
        case ItemType::EnergyDrink:
            return {type, ItemCategory::FoodMed, "Энергетик", "Энергетик",
                    "+15 HP и +50% выносливости (2.0с, можно прервать)", 4, true, true, false, false, 0, 15.0f, 0.50f, 0.0f, false, 2.0};
        case ItemType::SodaCan:
            return {type, ItemCategory::FoodMed, "Газировка", "Газировка",
                    "+10 HP и +25% выносливости (1.8с, можно прервать)", 4, true, true, false, false, 0, 10.0f, 0.25f, 0.0f, false, 1.8};
        case ItemType::RationBread:
            return {type, ItemCategory::FoodMed, "Сухпаёк / Хлеб", "Сухпаёк",
                    "+25 HP и +20% выносливости (2.5с, можно прервать)", 3, true, false, false, false, 0, 25.0f, 0.20f, 0.0f, false, 2.5};
        case ItemType::Medkit:
            return {type, ItemCategory::FoodMed, "Аптечка", "Аптечка",
                    "Полностью снимает заражение, лечит HP и выносливость (2.5с)", 2, true, false, true, false, 0, 100.0f, 1.0f, 100.0f, true, 2.5};
        case ItemType::Bandage:
            return {type, ItemCategory::FoodMed, "Бинт", "Бинт",
                    "+20 HP и -15% шкалы заражения (1.8с)", 4, true, false, true, false, 0, 20.0f, 0.15f, 15.0f, false, 1.8};
        case ItemType::FuelCan:
            return {type, ItemCategory::Vehicle, "Канистра топлива", "Канистра",
                    "Заправка авто (+45% бака) по [R] или генератора дома", 2, false, false, false, false, 0, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::CarBattery:
            return {type, ItemCategory::Vehicle, "Аккумулятор", "Аккум.",
                    "Восстанавливает зажигание и двигатель авто по [R]", 1, false, false, false, false, 0, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::Toolbox:
            return {type, ItemCategory::Vehicle, "Ремкомплект", "Ремкомпл.",
                    "Чинит двигатель и все шины авто по [R]", 2, false, false, false, false, 0, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::AmmoPistol:
            return {type, ItemCategory::Ammo, "Патроны 9мм (x12)", "9мм x12",
                    "Нажмите [Enter], чтобы зарядить +12 патронов в оружие в руках", 6, false, false, false, true, 12, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::AmmoShotgun:
            return {type, ItemCategory::Ammo, "Картечь 12к (x8)", "12к x8",
                    "Нажмите [Enter], чтобы зарядить +8 патронов в оружие в руках", 6, false, false, false, true, 8, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::AmmoRifle:
            return {type, ItemCategory::Ammo, "Патроны 5.56 (x20)", "5.56 x20",
                    "Нажмите [Enter], чтобы зарядить +20 патронов в оружие в руках", 6, false, false, false, true, 20, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::WoodScrap:
            return {type, ItemCategory::Material, "Доски / Дерево", "Дерево",
                    "Стройматериал для баррикад и укрепления Дома Джейсона", 20, false, false, false, false, 0, 0.0f, 0.0f, 0.0f, false, 0.0};
        case ItemType::MetalScrap:
            return {type, ItemCategory::Material, "Металлолом", "Металл",
                    "Стройматериал для барьеров, заборов, костров и Дома Джейсона", 20, false, false, false, false, 0, 0.0f, 0.0f, 0.0f, false, 0.0};
    }
    return {ItemType::SodaCan, ItemCategory::FoodMed, "Газировка", "Газировка", "+10 HP", 4, true, true, false, false, 0, 10.0f, 0.25f, 0.0f, false, 1.8};
}

int InventoryEngine::bag_capacity(BagTier tier) {
    switch (tier) {
        case BagTier::ClutchBag:   return 4;
        case BagTier::FirstAidBag: return 6;
        case BagTier::Backpack:    return 10;
        case BagTier::DuffleBag:   return 16;
        case BagTier::None:
        default:                   return 6;
    }
}

const char* InventoryEngine::bag_default_name_ru(BagTier tier) {
    switch (tier) {
        case BagTier::ClutchBag:   return "Поясная сумка";
        case BagTier::FirstAidBag: return "Медсумка";
        case BagTier::Backpack:    return "Рюкзак";
        case BagTier::DuffleBag:   return "Большая сумка";
        case BagTier::None:
        default:                   return "Контейнер";
    }
}

int InventoryEngine::trunk_slots_for_vehicle_class(int veh_class) {
    // RE Report #Q §4.3 eVehicleClass 0..29 capacity table
    switch (veh_class) {
        case 0: return 4;   // Compact
        case 1: return 6;   // Sedan
        case 2: return 8;   // SUV
        case 3: return 4;   // Coupe
        case 4: return 4;   // Muscle
        case 5: return 4;   // Sports Classics
        case 6: return 3;   // Sports
        case 7: return 2;   // Super
        case 8: return 0;   // Motorcycle
        case 9: return 6;   // Off-road
        case 10: return 14; // Industrial
        case 11: return 10; // Utility
        case 12: return 12; // Van
        case 13: return 0;  // Cycle
        case 14: return 4;  // Boat
        case 15: return 3;  // Helicopter
        case 16: return 6;  // Plane
        case 17: return 10; // Service
        case 18: return 6;  // Emergency
        case 19: return 8;  // Military
        case 20: return 14; // Commercial
        case 21: return 0;  // Rail
        case 22: return 2;  // Buggy
        case 23: return 2;  // Cart
        case 29: return 8;  // Pickup
        default: return 5;  // Fallback when _DOES_VEHICLE_HAVE_DOOR(veh, 5) == true
    }
}

void InventoryEngine::reset_for_new_world() {
    containers_.clear();
    active_consume_ = {};
    next_container_id_ = 1;

    InventoryContainer jp{};
    jp.id = next_container_id_++;
    jp.name_ru = "Карманы (Джейсон)";
    jp.bag_tier = BagTier::None;
    jp.location = ContainerLocation::PocketsJason;
    jp.capacity_slots = 6;
    jason_pockets_id_ = jp.id;
    containers_.push_back(jp);

    InventoryContainer lp{};
    lp.id = next_container_id_++;
    lp.name_ru = "Карманы (Люсия)";
    lp.bag_tier = BagTier::None;
    lp.location = ContainerLocation::PocketsLucia;
    lp.capacity_slots = 6;
    lucia_pockets_id_ = lp.id;
    containers_.push_back(lp);

    InventoryContainer st{};
    st.id = next_container_id_++;
    st.name_ru = "Склад убежища";
    st.bag_tier = BagTier::None;
    st.location = ContainerLocation::SafehouseStash;
    st.capacity_slots = 24;
    stash_id_ = st.id;
    containers_.push_back(st);

    InventoryContainer jb{};
    jb.id = next_container_id_++;
    jb.name_ru = "Рюкзак Джейсона";
    jb.bag_tier = BagTier::Backpack;
    jb.location = ContainerLocation::EquippedJason;
    jb.capacity_slots = bag_capacity(BagTier::Backpack);
    const uint32_t jason_bag_id = jb.id;
    containers_.push_back(jb);

    InventoryContainer lb{};
    lb.id = next_container_id_++;
    lb.name_ru = "Медсумка Люсии";
    lb.bag_tier = BagTier::FirstAidBag;
    lb.location = ContainerLocation::EquippedLucia;
    lb.capacity_slots = bag_capacity(BagTier::FirstAidBag);
    const uint32_t lucia_bag_id = lb.id;
    containers_.push_back(lb);

    // Starter Day-1 supplies: scattered ammo, food/meds, starter wood & metal for building!
    add_item_to_container(jason_pockets_id_, ItemType::Bandage, 2);
    add_item_to_container(jason_pockets_id_, ItemType::EnergyDrink, 2);
    add_item_to_container(jason_pockets_id_, ItemType::AmmoPistol, 2);

    add_item_to_container(jason_bag_id, ItemType::RationBread, 2);
    add_item_to_container(jason_bag_id, ItemType::Medkit, 1);
    add_item_to_container(jason_bag_id, ItemType::FuelCan, 1);
    add_item_to_container(jason_bag_id, ItemType::WoodScrap, 4);
    add_item_to_container(jason_bag_id, ItemType::MetalScrap, 2);

    add_item_to_container(lucia_pockets_id_, ItemType::SodaCan, 2);
    add_item_to_container(lucia_pockets_id_, ItemType::AmmoPistol, 1);
    add_item_to_container(lucia_bag_id, ItemType::Medkit, 1);
    add_item_to_container(lucia_bag_id, ItemType::Bandage, 2);

    add_item_to_container(stash_id_, ItemType::RationBread, 3);
    add_item_to_container(stash_id_, ItemType::Toolbox, 1);
    add_item_to_container(stash_id_, ItemType::CarBattery, 1);
    add_item_to_container(stash_id_, ItemType::AmmoShotgun, 2);
    add_item_to_container(stash_id_, ItemType::WoodScrap, 4);
    add_item_to_container(stash_id_, ItemType::MetalScrap, 4);
}

const InventoryContainer* InventoryEngine::find_container(uint32_t id) const {
    for (const auto& c : containers_) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

InventoryContainer* InventoryEngine::find_container_mut(uint32_t id) {
    for (auto& c : containers_) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

uint32_t InventoryEngine::pockets_id(HeroId hero) const {
    return (hero == HeroId::Lucia) ? lucia_pockets_id_ : jason_pockets_id_;
}

uint32_t InventoryEngine::equipped_bag_id(HeroId hero) const {
    const ContainerLocation want =
        (hero == HeroId::Lucia) ? ContainerLocation::EquippedLucia : ContainerLocation::EquippedJason;
    for (const auto& c : containers_) {
        if (c.location == want) return c.id;
    }
    return 0;
}

uint32_t InventoryEngine::get_or_create_vehicle_trunk(
    uint64_t vehicle_key,
    int capacity_slots,
    const std::string& label_ru,
    bool seed_loot) {
    if (vehicle_key == 0 || capacity_slots <= 0) return 0;
    for (const auto& c : containers_) {
        if (c.location == ContainerLocation::VehicleTrunk && c.vehicle_key == vehicle_key) {
            return c.id;
        }
    }
    int trunk_count = 0;
    for (const auto& c : containers_) {
        if (c.location == ContainerLocation::VehicleTrunk) ++trunk_count;
    }
    if (trunk_count >= 12) {
        for (auto it = containers_.begin(); it != containers_.end(); ++it) {
            if (it->location == ContainerLocation::VehicleTrunk && it->items.empty()) {
                containers_.erase(it);
                break;
            }
        }
    }
    InventoryContainer tr{};
    tr.id = next_container_id_++;
    tr.name_ru = label_ru.empty() ? std::string("Багажник авто") : label_ru;
    tr.bag_tier = BagTier::None;
    tr.location = ContainerLocation::VehicleTrunk;
    tr.capacity_slots = std::clamp(capacity_slots, 2, 20);
    tr.vehicle_key = vehicle_key;
    const uint32_t new_id = tr.id;
    containers_.push_back(tr);

    if (seed_loot) {
        // Deterministic apocalypse trunk loot: scattered ammo, food/drinks, materials, fuel/tools — rare guns!
        const uint64_t r = vehicle_key ^ (vehicle_key >> 17u) ^ 0x9E3779B97F4A7C15ULL;
        const ItemType ammo_pick = ((r % 3u) == 0u) ? ItemType::AmmoPistol
                                 : ((r % 3u) == 1u) ? ItemType::AmmoShotgun
                                                    : ItemType::AmmoRifle;
        const ItemType food_pick = (((r >> 3u) % 3u) == 0u) ? ItemType::RationBread
                                 : (((r >> 3u) % 3u) == 1u) ? ItemType::EnergyDrink
                                                            : ItemType::SodaCan;
        add_item_to_container(new_id, ammo_pick, 1 + static_cast<int>((r >> 6u) % 2u));
        add_item_to_container(new_id, food_pick, 1);
        add_item_to_container(new_id, ItemType::WoodScrap, 1 + static_cast<int>((r >> 8u) % 2u));
        if (((r >> 10u) & 1u) != 0u) {
            add_item_to_container(new_id, ItemType::MetalScrap, 1 + static_cast<int>((r >> 11u) % 2u));
        }
        if (((r >> 12u) % 3u) == 0u) {
            add_item_to_container(new_id, ItemType::Bandage, 1);
        }
        if (((r >> 14u) % 3u) == 0u) {
            add_item_to_container(new_id, ItemType::FuelCan, 1);
        }
    }
    return new_id;
}

std::vector<uint32_t> InventoryEngine::accessible_containers_for_hero(
    HeroId hero,
    bool near_safehouse,
    uint32_t nearby_trunk_id) const {
    std::vector<uint32_t> out;
    out.push_back(pockets_id(hero));
    const uint32_t bag = equipped_bag_id(hero);
    if (bag != 0) out.push_back(bag);
    if (nearby_trunk_id != 0 && find_container(nearby_trunk_id) != nullptr) out.push_back(nearby_trunk_id);
    if (near_safehouse && stash_id_ != 0) out.push_back(stash_id_);
    return out;
}

bool InventoryEngine::add_item_to_container(uint32_t container_id, ItemType type, int count) {
    if (count <= 0) return false;
    InventoryContainer* c = find_container_mut(container_id);
    if (!c) return false;

    const int max_stack = std::max(1, item_spec(type).max_stack);
    int remaining = count;

    for (auto& st : c->items) {
        if (st.type == type && st.count < max_stack) {
            const int take = std::min(remaining, max_stack - st.count);
            st.count += take;
            remaining -= take;
            if (remaining <= 0) return true;
        }
    }

    while (remaining > 0 && static_cast<int>(c->items.size()) < c->capacity_slots) {
        const int take = std::min(remaining, max_stack);
        c->items.push_back({type, take});
        remaining -= take;
    }

    return remaining < count;
}

bool InventoryEngine::add_item_to_hero(HeroId hero, ItemType type, int count) {
    if (count <= 0) return false;
    const uint32_t bag = equipped_bag_id(hero);
    const uint32_t pock = pockets_id(hero);

    const bool prefer_pockets = (type == ItemType::EnergyDrink || type == ItemType::SodaCan ||
                                 type == ItemType::Bandage || type == ItemType::AmmoPistol ||
                                 type == ItemType::AmmoShotgun || type == ItemType::AmmoRifle);
    const uint32_t first = (prefer_pockets || bag == 0) ? pock : bag;
    const uint32_t second = (first == pock) ? bag : pock;

    int added = 0;
    for (int i = 0; i < count; ++i) {
        if (add_item_to_container(first, type, 1) || (second != 0 && add_item_to_container(second, type, 1))) {
            ++added;
        } else {
            break;
        }
    }
    return added > 0;
}

bool InventoryEngine::consume_one_item_from_container(uint32_t container_id, size_t item_idx) {
    InventoryContainer* c = find_container_mut(container_id);
    if (!c || item_idx >= c->items.size() || c->items[item_idx].count <= 0) return false;
    --c->items[item_idx].count;
    if (c->items[item_idx].count <= 0) {
        c->items.erase(c->items.begin() + static_cast<std::ptrdiff_t>(item_idx));
    }
    return true;
}

bool InventoryEngine::remove_one_by_type(uint32_t container_id, ItemType type) {
    InventoryContainer* c = find_container_mut(container_id);
    if (!c) return false;
    for (auto it = c->items.begin(); it != c->items.end(); ++it) {
        if (it->type == type && it->count > 0) {
            --it->count;
            if (it->count <= 0) c->items.erase(it);
            return true;
        }
    }
    return false;
}

bool InventoryEngine::consume_one_item_from_hero(HeroId hero, ItemType type) {
    if (remove_one_by_type(pockets_id(hero), type)) return true;
    const uint32_t bag = equipped_bag_id(hero);
    if (bag != 0 && remove_one_by_type(bag, type)) return true;
    return false;
}

bool InventoryEngine::spend_hero_materials(HeroId hero, int wood, int metal) {
    if (wood < 0 || metal < 0) return false;
    if (count_item_for_hero(hero, ItemType::WoodScrap) < wood ||
        count_item_for_hero(hero, ItemType::MetalScrap) < metal) {
        return false;
    }
    for (int i = 0; i < wood; ++i) consume_one_item_from_hero(hero, ItemType::WoodScrap);
    for (int i = 0; i < metal; ++i) consume_one_item_from_hero(hero, ItemType::MetalScrap);
    return true;
}

int InventoryEngine::count_item_for_hero(HeroId hero, ItemType type) const {
    int total = 0;
    auto count_in = [&](uint32_t cid) {
        const InventoryContainer* c = find_container(cid);
        if (!c) return;
        for (const auto& st : c->items) {
            if (st.type == type) total += st.count;
        }
    };
    count_in(pockets_id(hero));
    const uint32_t bag = equipped_bag_id(hero);
    if (bag != 0) count_in(bag);
    return total;
}

bool InventoryEngine::store_weapon_in_bag(
    uint32_t bag_id,
    uint32_t weapon_hash,
    uint32_t ammo_hash,
    int32_t ammo,
    const std::string& weapon_name_ru,
    std::string* msg_out) {
    InventoryContainer* bag = find_container_mut(bag_id);
    if (!bag || !bag->is_bag()) {
        if (msg_out) *msg_out = "Оружие можно убрать только в сумку/рюкзак";
        return false;
    }
    if (weapon_hash == 0u) {
        if (msg_out) *msg_out = "Возьмите оружие в руки, чтобы убрать его в сумку";
        return false;
    }
    if (bag->has_stored_weapon()) {
        if (msg_out) *msg_out = "В сумке уже лежит оружие («" + bag->stored_weapon_name + "» — лимит 1 ствол)";
        return false;
    }
    bag->stored_weapon_hash = weapon_hash;
    bag->stored_ammo_hash = ammo_hash;
    bag->stored_weapon_ammo = std::max(0, ammo);
    bag->stored_weapon_name = weapon_name_ru.empty() ? std::string("Оружие") : weapon_name_ru;
    if (msg_out) {
        *msg_out = "Убрано в сумку: " + bag->stored_weapon_name + " (патр.: " + std::to_string(bag->stored_weapon_ammo) + ")";
    }
    return true;
}

bool InventoryEngine::take_weapon_from_bag(
    uint32_t bag_id,
    uint32_t& out_weapon_hash,
    uint32_t& out_ammo_hash,
    int32_t& out_ammo,
    std::string& out_weapon_name_ru,
    std::string* msg_out) {
    InventoryContainer* bag = find_container_mut(bag_id);
    if (!bag || !bag->is_bag() || !bag->has_stored_weapon()) {
        if (msg_out) *msg_out = "В этой сумке нет сохранённого оружия";
        return false;
    }
    out_weapon_hash = bag->stored_weapon_hash;
    out_ammo_hash = bag->stored_ammo_hash;
    out_ammo = bag->stored_weapon_ammo;
    out_weapon_name_ru = bag->stored_weapon_name;
    bag->stored_weapon_hash = 0;
    bag->stored_ammo_hash = 0;
    bag->stored_weapon_ammo = 0;
    bag->stored_weapon_name.clear();
    if (msg_out) {
        *msg_out = "Достали из сумки: " + out_weapon_name_ru;
    }
    return true;
}

bool InventoryEngine::transfer_one_item(uint32_t src_id, size_t item_idx, uint32_t dst_id, std::string* msg_out) {
    if (src_id == dst_id) return false;
    InventoryContainer* src = find_container_mut(src_id);
    InventoryContainer* dst = find_container_mut(dst_id);
    if (!src || !dst || item_idx >= src->items.size()) return false;

    const ItemType t = src->items[item_idx].type;
    if (!add_item_to_container(dst_id, t, 1)) {
        if (msg_out) *msg_out = "В «" + dst->name_ru + "» нет места!";
        return false;
    }

    --src->items[item_idx].count;
    if (src->items[item_idx].count <= 0) {
        src->items.erase(src->items.begin() + static_cast<std::ptrdiff_t>(item_idx));
    }
    if (msg_out) *msg_out = std::string("Переложено: ") + item_spec(t).name_ru + " -> " + dst->name_ru;
    return true;
}

bool InventoryEngine::take_one_item_from_trunk_to_hero(uint32_t trunk_id, size_t item_idx, HeroId hero, std::string* msg_out) {
    const uint32_t pock = pockets_id(hero);
    const uint32_t bag = equipped_bag_id(hero);
    if (transfer_one_item(trunk_id, item_idx, pock, msg_out)) return true;
    if (bag != 0 && transfer_one_item(trunk_id, item_idx, bag, msg_out)) return true;
    if (msg_out) *msg_out = "Карманы и рюкзак заполнены!";
    return false;
}

bool InventoryEngine::transfer_one_to_partner(HeroId from_hero, uint32_t src_id, size_t item_idx, std::string* msg_out) {
    const HeroId partner = (from_hero == HeroId::Jason) ? HeroId::Lucia : HeroId::Jason;
    const uint32_t p_bag = equipped_bag_id(partner);
    const uint32_t p_pock = pockets_id(partner);
    if (p_bag != 0 && transfer_one_item(src_id, item_idx, p_bag, msg_out)) {
        return true;
    }
    return transfer_one_item(src_id, item_idx, p_pock, msg_out);
}

uint32_t InventoryEngine::spawn_bag_in_world(BagTier tier, double x, double y, double z, const std::string& custom_name) {
    if (tier == BagTier::None) return 0;
    InventoryContainer bag{};
    bag.id = next_container_id_++;
    bag.name_ru = custom_name.empty() ? std::string(bag_default_name_ru(tier)) : custom_name;
    bag.bag_tier = tier;
    bag.location = ContainerLocation::DroppedInWorld;
    bag.capacity_slots = bag_capacity(tier);
    bag.world_x = x;
    bag.world_y = y;
    bag.world_z = z;
    containers_.push_back(bag);
    return bag.id;
}

bool InventoryEngine::drop_equipped_bag(
    HeroId hero,
    double x,
    double y,
    double z,
    uint32_t* dropped_id_out,
    std::string* msg_out) {
    const uint32_t bag_id = equipped_bag_id(hero);
    if (bag_id == 0) {
        if (msg_out) *msg_out = "У героя нет надетой сумки";
        return false;
    }
    InventoryContainer* bag = find_container_mut(bag_id);
    if (!bag) return false;

    bag->location = ContainerLocation::DroppedInWorld;
    bag->world_x = x;
    bag->world_y = y;
    bag->world_z = z;
    if (dropped_id_out) *dropped_id_out = bag_id;
    if (msg_out) {
        *msg_out = "Сумка «" + bag->name_ru + "» оставлена на земле";
    }
    return true;
}

bool InventoryEngine::pickup_world_bag(
    HeroId hero,
    uint32_t bag_id,
    double drop_old_x,
    double drop_old_y,
    double drop_old_z,
    std::string* msg_out) {
    InventoryContainer* target = find_container_mut(bag_id);
    if (!target || !target->is_bag() || target->location != ContainerLocation::DroppedInWorld) {
        return false;
    }

    const uint32_t old_bag_id = equipped_bag_id(hero);
    if (old_bag_id != 0 && old_bag_id != bag_id) {
        InventoryContainer* old_bag = find_container_mut(old_bag_id);
        if (old_bag) {
            old_bag->location = ContainerLocation::DroppedInWorld;
            old_bag->world_x = drop_old_x;
            old_bag->world_y = drop_old_y;
            old_bag->world_z = drop_old_z;
        }
    }

    target->location = (hero == HeroId::Lucia) ? ContainerLocation::EquippedLucia : ContainerLocation::EquippedJason;
    if (msg_out) {
        *msg_out = "Надета сумка «" + target->name_ru + "» (" + std::to_string(target->used_slots()) + "/" +
                   std::to_string(target->capacity_slots) + ")";
    }
    return true;
}

uint32_t InventoryEngine::find_nearest_dropped_bag(double x, double y, double z, double max_dist_m, double* out_dist) const {
    uint32_t best_id = 0;
    double best_d = max_dist_m;
    for (const auto& c : containers_) {
        if (c.location != ContainerLocation::DroppedInWorld || !c.is_bag()) continue;
        const double dx = c.world_x - x;
        const double dy = c.world_y - y;
        const double dz = c.world_z - z;
        const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d <= best_d) {
            best_d = d;
            best_id = c.id;
        }
    }
    if (best_id != 0 && out_dist) *out_dist = best_d;
    return best_id;
}

bool InventoryEngine::begin_consume(
    HeroId hero,
    uint32_t container_id,
    size_t item_idx,
    float cur_hp,
    float max_hp,
    float cur_infection_pct,
    double hero_x,
    double hero_y,
    double hero_z,
    std::string* msg_out) {
    if (active_consume_.active) {
        if (msg_out) *msg_out = "Вы уже используете предмет...";
        return false;
    }
    const InventoryContainer* c = find_container(container_id);
    if (!c || item_idx >= c->items.size()) return false;

    const ItemType t = c->items[item_idx].type;
    const ItemSpec sp = item_spec(t);
    if (!sp.consumable) {
        if (msg_out) *msg_out = std::string(sp.name_ru) + " нельзя съесть";
        return false;
    }

    const bool hp_full = (max_hp > 0.0f && cur_hp >= max_hp - 0.5f);
    if (hp_full && (!sp.heals_infection || cur_infection_pct <= 0.1f)) {
        if (msg_out) *msg_out = "Здоровье уже полное — «" + std::string(sp.name_ru) + "» не потрачено!";
        return false;
    }

    active_consume_.active = true;
    active_consume_.hero = hero;
    active_consume_.container_id = container_id;
    active_consume_.item_type = t;
    active_consume_.elapsed_sec = 0.0;
    active_consume_.duration_sec = sp.consume_duration_sec;
    active_consume_.start_x = hero_x;
    active_consume_.start_y = hero_y;
    active_consume_.start_z = hero_z;
    if (msg_out) {
        *msg_out = std::string(sp.is_drink ? "Пьём: " : "Используем: ") + sp.name_ru;
    }
    return true;
}

void InventoryEngine::cancel_consume(const std::string& reason_ru, std::string* msg_out) {
    if (!active_consume_.active) return;
    const ItemSpec sp = item_spec(active_consume_.item_type);
    active_consume_ = {};
    if (msg_out) {
        *msg_out = "Прервано (" + (reason_ru.empty() ? std::string("отмена") : reason_ru) +
                   "): «" + sp.name_ru + "» осталось в инвентаре!";
    }
}

std::optional<ConsumeCompletion> InventoryEngine::tick_consume(
    double dt_seconds,
    double hero_x,
    double hero_y,
    double hero_z,
    bool hero_took_damage,
    std::string* interrupted_msg_out) {
    if (!active_consume_.active) return std::nullopt;

    if (hero_took_damage) {
        cancel_consume("получен урон", interrupted_msg_out);
        return std::nullopt;
    }

    const double dx = hero_x - active_consume_.start_x;
    const double dy = hero_y - active_consume_.start_y;
    const double dz = hero_z - active_consume_.start_z;
    if ((dx * dx + dy * dy + dz * dz) > (0.85 * 0.85)) {
        cancel_consume("движение", interrupted_msg_out);
        return std::nullopt;
    }

    active_consume_.elapsed_sec += std::max(0.0, dt_seconds);
    if (active_consume_.elapsed_sec < active_consume_.duration_sec) {
        return std::nullopt;
    }

    const ActiveConsumption done = active_consume_;
    active_consume_ = {};
    if (!remove_one_by_type(done.container_id, done.item_type)) {
        return std::nullopt;
    }

    const ItemSpec sp = item_spec(done.item_type);
    ConsumeCompletion out{};
    out.hero = done.hero;
    out.item_type = done.item_type;
    out.hp_restore = sp.hp_restore;
    out.stamina_restore = sp.stamina_restore;
    out.infection_reduce = sp.infection_reduce;
    out.full_cure = sp.full_cure;
    out.summary_ru = std::string("Использовано: ") + sp.name_ru;
    return out;
}

std::string InventoryEngine::serialize_blob() const {
    std::ostringstream oss;
    oss << "v2|";
    for (size_t i = 0; i < containers_.size(); ++i) {
        const auto& c = containers_[i];
        if (i > 0) oss << ";";
        char coord_buf[96]{};
        std::snprintf(coord_buf, sizeof(coord_buf), "%.2f,%.2f,%.2f", c.world_x, c.world_y, c.world_z);
        char weap_buf[128]{};
        std::snprintf(weap_buf, sizeof(weap_buf), "%08X~%08X~%d~%s",
                      c.stored_weapon_hash, c.stored_ammo_hash, c.stored_weapon_ammo,
                      sanitize_token(c.stored_weapon_name).c_str());
        char vk_buf[24]{};
        std::snprintf(vk_buf, sizeof(vk_buf), "%016llX", static_cast<unsigned long long>(c.vehicle_key));
        oss << c.id << ":" << static_cast<int>(c.bag_tier) << ":" << static_cast<int>(c.location)
            << ":" << c.capacity_slots << ":" << sanitize_token(c.name_ru) << ":" << coord_buf
            << ":" << vk_buf << ":" << weap_buf << ":";
        for (size_t j = 0; j < c.items.size(); ++j) {
            if (j > 0) oss << ",";
            oss << static_cast<int>(c.items[j].type) << "x" << c.items[j].count;
        }
    }
    return oss.str();
}

bool InventoryEngine::deserialize_blob(const std::string& blob) {
    const bool is_v1 = (blob.size() >= 3 && blob.compare(0, 3, "v1|") == 0);
    const bool is_v2 = (blob.size() >= 3 && blob.compare(0, 3, "v2|") == 0);
    if (!is_v1 && !is_v2) return false;

    std::vector<InventoryContainer> parsed;
    uint32_t max_id = 0;
    uint32_t jp = 0, lp = 0, st = 0;

    std::istringstream ss(blob.substr(3));
    std::string seg;
    try {
        while (std::getline(ss, seg, ';')) {
            if (seg.empty()) continue;
            const int num_fields = is_v2 ? 8 : 6;
            std::vector<std::string> parts;
            size_t start = 0;
            for (int f = 0; f < num_fields; ++f) {
                const size_t colon = seg.find(':', start);
                if (colon == std::string::npos) return false;
                parts.push_back(seg.substr(start, colon - start));
                start = colon + 1;
            }
            const std::string items_str = seg.substr(start);

            InventoryContainer c{};
            c.id = static_cast<uint32_t>(std::stoul(parts[0]));
            c.bag_tier = static_cast<BagTier>(std::stoi(parts[1]));
            c.location = static_cast<ContainerLocation>(std::stoi(parts[2]));
            c.capacity_slots = std::clamp(std::stoi(parts[3]), 1, 64);
            c.name_ru = parts[4];

            {
                std::istringstream cs(parts[5]);
                std::string tok;
                if (std::getline(cs, tok, ',')) c.world_x = std::stod(tok);
                if (std::getline(cs, tok, ',')) c.world_y = std::stod(tok);
                if (std::getline(cs, tok, ',')) c.world_z = std::stod(tok);
            }

            if (is_v2) {
                c.vehicle_key = std::stoull(parts[6], nullptr, 16);
                std::istringstream ws(parts[7]);
                std::string wt;
                if (std::getline(ws, wt, '~') && !wt.empty()) c.stored_weapon_hash = static_cast<uint32_t>(std::stoul(wt, nullptr, 16));
                if (std::getline(ws, wt, '~') && !wt.empty()) c.stored_ammo_hash = static_cast<uint32_t>(std::stoul(wt, nullptr, 16));
                if (std::getline(ws, wt, '~') && !wt.empty()) c.stored_weapon_ammo = std::max(0, std::stoi(wt));
                if (std::getline(ws, wt, '~')) c.stored_weapon_name = wt;
            }

            if (!items_str.empty()) {
                std::istringstream is(items_str);
                std::string itok;
                while (std::getline(is, itok, ',')) {
                    const size_t x_pos = itok.find('x');
                    if (x_pos == std::string::npos) continue;
                    const int ti = std::stoi(itok.substr(0, x_pos));
                    const int cnt = std::stoi(itok.substr(x_pos + 1));
                    if (ti >= 0 && ti <= static_cast<int>(ItemType::MetalScrap) && cnt > 0) {
                        c.items.push_back({static_cast<ItemType>(ti), std::min(cnt, 99)});
                    }
                }
            }

            if (c.location == ContainerLocation::PocketsJason) jp = c.id;
            else if (c.location == ContainerLocation::PocketsLucia) lp = c.id;
            else if (c.location == ContainerLocation::SafehouseStash) st = c.id;
            if (c.id > max_id) max_id = c.id;
            parsed.push_back(std::move(c));
        }
    } catch (...) {
        return false;
    }

    if (jp == 0 || lp == 0 || st == 0) return false;
    containers_ = std::move(parsed);
    jason_pockets_id_ = jp;
    lucia_pockets_id_ = lp;
    stash_id_ = st;
    next_container_id_ = max_id + 1;
    active_consume_ = {};
    return true;
}

} // namespace zm
