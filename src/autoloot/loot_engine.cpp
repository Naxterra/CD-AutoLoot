#include "loot_engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace nax {

PickUpItemOnceTimerPayload make_pickup_timer_payload(uint32_t target_actor_key, uint8_t mode) noexcept {
    PickUpItemOnceTimerPayload p{};
    p.opcode = 0x080E;
    p.channel = 0xFF;
    p.mode = mode;
    p.target_actor_key = target_actor_key;
    p.flags = 0x0101;
    p.pad = 0x00;
    p.extra = 0x00FF;
    return p;
}

PushCharOnceTimerPayload make_push_char_timer_payload(uint32_t target_actor_key, uint8_t add_reason) noexcept {
    PushCharOnceTimerPayload p{};
    p.opcode = 0x0804;
    p.channel = 0xFF;
    p.target_actor_key = target_actor_key;
    p.add_reason = add_reason;
    return p;
}

NaxServerLootPayload make_server_loot_payload(uint32_t target_actor_key, LootActionKind kind, uint16_t gimmick_key,
    uint8_t flags) noexcept {
    NaxServerLootPayload p{};
    p.magic = kNaxServerLootMagic;
    p.target_actor_key = target_actor_key;
    p.gimmick_key = gimmick_key;
    p.action_kind = static_cast<uint8_t>(kind);
    p.flags = flags;
    p.reserved = 0;
    return p;
}

NaxServerSellPayload make_server_sell_payload(uint16_t slot_no, uint16_t item_key, uint32_t expected_count_low,
    uint8_t flags) noexcept {
    NaxServerSellPayload p{};
    p.magic = kNaxServerSellMagic;
    p.slot_no = slot_no;
    p.item_key = item_key;
    p.flags = flags;
    p.expected_count_low = expected_count_low;
    return p;
}

NaxServerUseBoxPayload make_server_use_box_payload(uint16_t slot_no, uint16_t item_key, uint32_t item_use_idx,
    uint8_t flags) noexcept {
    NaxServerUseBoxPayload p{};
    p.magic = kNaxServerUseBoxMagic;
    p.slot_no = slot_no;
    p.item_key = item_key;
    p.item_use_idx = item_use_idx;
    p.flags = flags;
    return p;
}

bool is_camp_donation_currency_idx(uint16_t currency_idx) noexcept {
    return currency_idx >= kCurrencyCampMoney && currency_idx <= kCurrencyCampWeapon;
}

bool is_auto_open_loot_bag_item(uint8_t item_type, uint16_t category_idx, bool has_single_rb, bool has_all_rb) noexcept {
    if (!has_single_rb && !has_all_rb) {
        return false;
    }
    if (item_type == kItemTypePackage) {
        // All 8 Copper/Silver Coin Packs (cat=151) and 6 Ammo Packs (cat=53).
        return category_idx == kItemCategoryConsumables || category_idx == kItemCategoryArrows;
    }
    if (item_type == kItemTypeMaterial) {
        // Require paired single+all RandomBox entries in Category_Materials (192), which strictly matches
        // the 11 Collection_Prop_Chest_* satchels/small bags and 3 Item_AbyssArtifact_Chest_* containers
        // while excluding single-use Collection_Prop_Dyewater_* bottles, Wood_Branch_* sticks, and
        // Inventory_Expansion_Sellable_* (cat=203).
        return category_idx == kItemCategoryMaterials && has_single_rb && has_all_rb;
    }
    return false;
}

bool is_fish_item_type(uint8_t item_type) noexcept {
    return item_type == kItemTypeFish;
}

bool is_insect_item_type(uint8_t item_type) noexcept {
    return item_type == kItemTypeInsect;
}

bool is_catchable_creature_item_type(uint8_t item_type) noexcept {
    return item_type == kItemTypeAmphibian ||
           item_type == kItemTypeAnimal ||
           item_type == kItemTypeFish ||
           item_type == kItemTypeInsect;
}

bool is_critter_owned_by_player(uint32_t status_owner_key_320, uint32_t hier_parent_key,
    uint32_t hier_root_key, uint32_t self_actor_key) noexcept {
    if (self_actor_key == 0u) {
        return false;
    }
    return status_owner_key_320 == self_actor_key ||
           hier_parent_key == self_actor_key ||
           hier_root_key == self_actor_key;
}

bool is_player_owned_housing_gimmick(bool is_housing_gimmick, uint32_t owner_actor_key,
    uint32_t self_actor_key) noexcept {
    return is_housing_gimmick && self_actor_key != 0u && owner_actor_key == self_actor_key;
}

bool is_quest_typed_readable_item_type(uint8_t item_type) noexcept {
    return item_type == kItemTypeQuest ||
           item_type == kItemTypeQuestBook ||
           item_type == kItemTypeQuestPaper;
}

bool is_readable_knowledge_item_type(uint8_t item_type, uint16_t category_idx) noexcept {
    if (item_type == kItemTypeBook ||
        item_type == kItemTypePaper ||
        item_type == kItemTypeRecipe ||
        item_type == kItemTypeQuestBook ||
        item_type == kItemTypeQuestPaper) {
        return true;
    }
    return item_type == kItemTypeQuest && category_idx == kItemCategoryDocument;
}

bool append_unique_knowledge_index(uint16_t kn_idx, uint16_t* out_idxs, uint8_t& out_count,
    uint8_t max_count, bool& out_overflow) noexcept {
    if (kn_idx == 0xFFFFu) {
        return true;
    }
    if (!out_idxs || max_count == 0u) {
        out_overflow = true;
        return false;
    }
    for (uint8_t i = 0; i < out_count; ++i) {
        if (out_idxs[i] == kn_idx) {
            return true;
        }
    }
    if (out_count >= max_count) {
        out_overflow = true;
        return false;
    }
    out_idxs[out_count++] = kn_idx;
    return true;
}

bool is_server_sell_category_allowed(uint8_t item_type, uint16_t category_idx, bool has_knowledge_link,
    bool sell_learned_papers, bool knowledge_confirmed_learned) noexcept {
    if (classify_item_sell_category(item_type, category_idx) != AutoSellCategory::Protected) {
        return true;
    }
    return sell_learned_papers &&
           is_readable_knowledge_item_type(item_type, category_idx) &&
           has_knowledge_link &&
           knowledge_confirmed_learned;
}

bool is_furniture_item(bool is_housing_only, uint16_t housing_object_info_idx) noexcept {
    return is_housing_only || housing_object_info_idx != 0xFFFFu;
}

bool is_unmined_ore_vein_prefab_path(std::string_view prefab_path) noexcept {
    constexpr std::string_view kPrefix = "/object/cd_gimmick/00_common/collect/mine/gimmick_mine_";
    constexpr std::string_view kPlaceToken = "_place_";
    if (prefab_path.size() <= kPrefix.size() + kPlaceToken.size()) {
        return false;
    }
    for (size_t i = 0; i < kPrefix.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(prefab_path[i]);
        const unsigned char b = static_cast<unsigned char>(kPrefix[i]);
        const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
        if (la != b) {
            return false;
        }
    }
    // Require "_place_" in the filename so only genuine placed ore veins (38 nodes) match,
    // permanently excluding plain breakable/quest rocks (gimmick_mine_stone_01.prefab and
    // gimmick_collect_her_rock_b_*).
    const size_t rem_start = kPrefix.size();
    const size_t max_pos = prefab_path.size() - kPlaceToken.size();
    for (size_t pos = rem_start; pos <= max_pos; ++pos) {
        bool match = true;
        for (size_t j = 0; j < kPlaceToken.size(); ++j) {
            const unsigned char a = static_cast<unsigned char>(prefab_path[pos + j]);
            const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
            if (la != static_cast<unsigned char>(kPlaceToken[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

GatherableSubKind classify_gatherable_item_category(uint16_t item_category_idx, uint16_t item_idx,
    bool is_furniture) noexcept {
    if (is_furniture) {
        return GatherableSubKind::Furniture;
    }
    if (item_category_idx == kItemCategoryHerbsAndPlants) {
        return GatherableSubKind::Herb;
    }
    if (item_category_idx == kItemCategoryOresAndWood ||
        (item_idx >= kItemIdxBranchFirst && item_idx <= kItemIdxBranchLast)) {
        return GatherableSubKind::OreOrWood;
    }
    return GatherableSubKind::Other;
}

bool is_critter_alive_and_catchable(uint8_t is_dead_flag, uint64_t status_flags, uint32_t char_ctrl_flags) noexcept {
    return is_dead_flag == 0u &&
           (status_flags & kStatusFlagHiddenOrDespawned) == 0ULL &&
           (char_ctrl_flags & kCharCtrlFlagHiddenOrCaught) == 0u;
}

bool is_critter_owned_by_others(uint32_t status_owner_key_320, uint8_t status_owned_flag_324,
    uint32_t status_faction_count_318, uint32_t target_actor_key, uint32_t self_actor_key) noexcept {
    if (status_owned_flag_324 != 0u || status_faction_count_318 > 0u) {
        return true;
    }
    if (status_owner_key_320 != 0u &&
        status_owner_key_320 != target_actor_key &&
        (self_actor_key == 0u || status_owner_key_320 != self_actor_key)) {
        return true;
    }
    return false;
}

bool is_dead_body_actor_type(uint8_t actor_type) noexcept {
    switch (actor_type) {
        case 1:
        case 3:
        case 4:
        case 5:
        case 6:
        case 8:
        case 9:
            return true;
        default:
            return false;
    }
}

bool has_raw_dead_body_drops(uint8_t is_rolled, const uint32_t* primary_mode_flags, uint32_t primary_count,
    const RawDeadSubItemEntry* sub_items, uint32_t sub_count) noexcept {
    if (is_rolled != 0u && primary_mode_flags != nullptr && primary_count > 0u) {
        const uint32_t lim = (primary_count <= 256u) ? primary_count : 256u;
        for (uint32_t i = 0; i < lim; ++i) {
            if ((primary_mode_flags[i] & 1u) != 0u) {
                return true;
            }
        }
    }
    if (sub_items != nullptr && sub_count > 0u) {
        const uint32_t lim = (sub_count <= 256u) ? sub_count : 256u;
        for (uint32_t i = 0; i < lim; ++i) {
            if ((sub_items[i].mode_flags & 1u) != 0u &&
                sub_items[i].item_key != 0xFFFFu &&
                sub_items[i].item_count > 0) {
                return true;
            }
        }
    }
    return false;
}

// Mandatory / utility low-rarity items verified from live CrimsonDesert.exe ItemStaticInfo:
//   Stackable utility consumables (ALWAYS keep all stacks when ProtectToolsAndUtility=1):
//   - 0x00 Ammo (all 27 items are rarity 0): Arrow, Poison/Sleep/Bomb/Fire/Lightning/Ice_Arrow, Bullets, CannonBalls, MagicBullets
//   - 0x1C Lure (rarity 0): Bomb_Smoke, Glow_Fruit, Decoy_Human_I, Trap_Summon_Decoy_Ball_I
//   - 0x17 HandBomb / 0x61 Grenade: Field bombs and throwable explosives
//   Non-stackable reusable tools (keep 1 copy per item_key in Main Inventory, allow selling extra duplicates):
//   - 0x3A Tool (all 29+ items are rarity 0): Equip_Shovel, Equip_Pickaxe*, Equip_Felling_Axe*, Equip_Rake*,
//     Equip_Hoe, Equip_Large_Agricultural_Sickle*, Equip_Work_Hammer, Equip_Saw, Equip_Broom*, Equip_Magic_Scythe, etc.
//   - 0x3B Torch (rarity 0): Torch
//   - 0x11 FishingRod / 0x59 NetFishingRod (rarity 0): FishingRod, FishingRod_II, FishingRod_III, ItemCatch_FishingRod
//   - 0x39 Throw (all Lanterns, rarity 0): Lantern, Pirate_Lantern, Light_Of_Giant_Lantern, FireFly_Lantern, etc.
//   - ItemIdx 7790 (Tool_Binoculars, stored under 0x1F Material, rarity 0; 20877 retained for legacy key checks)
bool is_always_protected_utility_consumable(uint8_t item_type) noexcept {
    switch (item_type) {
        case 0x00: // Ammo (Arrows, Bullets, CannonBalls, MagicBullets)
        case 0x17: // HandBomb
        case 0x1C: // Lure
        case 0x61: // Grenade
            return true;
        default:
            return false;
    }
}

bool is_deduplicable_tool_item(uint8_t item_type, uint16_t item_key) noexcept {
    if (item_key == 7790u || item_key == 20877u) {
        return true;
    }
    switch (item_type) {
        case 0x11: // FishingRod
        case 0x39: // Throw (Lanterns)
        case 0x3A: // Tool (Shovel, Pickaxe, Felling Axe, Hoe, Sickle, Scythe, Saw, Hammer, Rake, Broom, etc.)
        case 0x3B: // Torch
        case 0x59: // NetFishingRod
            return true;
        default:
            return false;
    }
}

bool is_tool_or_utility_item(uint8_t item_type, uint16_t item_key) noexcept {
    return is_always_protected_utility_consumable(item_type) || is_deduplicable_tool_item(item_type, item_key);
}

bool is_server_tool_sell_allowed(uint8_t item_type, uint16_t item_key, bool protect_tools,
    bool has_other_bag_copy) noexcept {
    if (!protect_tools) {
        return true;
    }
    if (is_always_protected_utility_consumable(item_type)) {
        return false;
    }
    if (is_deduplicable_tool_item(item_type, item_key)) {
        return has_other_bag_copy;
    }
    return true;
}

bool is_item_key_excluded_from_sell(uint16_t item_key, const AutoLootConfig& cfg) noexcept {
    if (cfg.sell_exclude_item_keys.empty()) {
        return false;
    }
    return std::find(cfg.sell_exclude_item_keys.begin(), cfg.sell_exclude_item_keys.end(), item_key) !=
           cfg.sell_exclude_item_keys.end();
}

// Map verified Crimson Desert eItemType (ItemStaticInfo + 0x38, 0..104) to an Auto-Sell category.
// Protected items (Money, Keys, Quests, Recipes, Books, Permits, TreasureMaps, Trade Goods, unknown types)
// are fail-closed so Auto-Sell can never liquidate irreplaceable or trade-route items.
AutoSellCategory classify_item_sell_category(uint8_t item_type, uint16_t category_idx, bool is_furniture) noexcept {
    // Bank Gold Bars (2084 GoldBar, 2085 GoldBar_Fake, 7792 Item_Natural_Pearl) are stored under
    // eItemType::Material (0x1F) with _categoryInfo == 338 (Category_GoldBar) and must never be auto-sold.
    if (category_idx == kItemCategoryGoldBar) {
        return AutoSellCategory::Protected;
    }
    // Housing & Furniture items (510 is_housing_only items in live ItemStaticInfo, 509 sellable) are stored
    // under eItemType::Material (0x1F), so route them into their own independent AutoSellCategory::Housing.
    if (is_furniture) {
        return AutoSellCategory::Housing;
    }
    switch (item_type) {
        // Equipment (weapons, armor, accessories, shields, mount/pet gear, backpacks, quivers)
        case 0x03: // Armor
        case 0x04: // Artifact
        case 0x05: // Ax
        case 0x06: // BackPack
        case 0x09: // Boots
        case 0x0A: // Bow
        case 0x0B: // CrossBow
        case 0x0C: // Dagger
        case 0x0E: // DragonEquip
        case 0x0F: // Earring
        case 0x12: // Fist
        case 0x14: // Gauntlet
        case 0x16: // Gloves
        case 0x18: // Helm
        case 0x19: // HorseEquip
        case 0x1D: // Mace
        case 0x1E: // Mask
        case 0x21: // Musket
        case 0x22: // Necklace
        case 0x26: // PetArmor
        case 0x27: // PetHelm
        case 0x28: // Pistol
        case 0x2F: // Rapier
        case 0x31: // Ring
        case 0x32: // RobotEquip
        case 0x34: // Shield
        case 0x35: // Shotgun
        case 0x38: // SwordLong
        case 0x3C: // TowerShield
        case 0x40: // TwoHandedAlebard
        case 0x41: // TwoHandedAx
        case 0x42: // TwoHandedGiantHammer
        case 0x43: // TwoHandedGiantSpear
        case 0x44: // TwoHandedGiantSwordLong
        case 0x45: // TwoHandedHammer
        case 0x46: // TwoHandedSpear
        case 0x47: // TwoHandedSpecialWeapon
        case 0x48: // TwoHandedSwordLong
        case 0x49: // TwoHandedWarHammer
        case 0x4D: // Foot
        case 0x4E: // Goggle
        case 0x53: // Hammer
        case 0x5F: // Quiver
        case 0x60: // Spear
        case 0x62: // Rifle
        case 0x63: // Handgun
        case 0x64: // SniperRifle
        case 0x65: // Gear
        case 0x68: // PetAccessory
            return AutoSellCategory::Equipment;

        // Edibles & Consumables (Food & Potions)
        case 0x13: // Food
        case 0x29: // Potion
            return AutoSellCategory::Edibles;

        // Crafting & Refining Materials
        case 0x1F: // Material
            return AutoSellCategory::Materials;

        // Live Critters (Amphibians, Animals/Birds, Insects)
        case 0x01: // Amphibians
        case 0x02: // Animal
        case 0x1A: // Insect
            return AutoSellCategory::Critters;

        // Fish
        case 0x10: // Fish
            return AutoSellCategory::Fish;

        // Tools, Ammo & Utility Consumables
        case 0x00: // Ammo
        case 0x11: // FishingRod
        case 0x17: // HandBomb
        case 0x1C: // Lure
        case 0x39: // Throw (Lanterns)
        case 0x3A: // Tool
        case 0x3B: // Torch
        case 0x59: // NetFishingRod
        case 0x61: // Grenade
            return AutoSellCategory::ToolsUtility;

        // Sockets & Jewels (eItemType 0x4A: all 209 socket crystals are Common rarity 0, separated from JunkValuables)
        case 0x4A: // Jewel
            return AutoSellCategory::Sockets;

        // Junk & Valuables (vendor trash, DreamStars)
        case 0x4B: // Junk
        case 0x4C: // DreamStar
            return AutoSellCategory::JunkValuables;

        // Everything else (Money, Key, Quest*, Recipe, Permit, Book, Paper, SheetMusic,
        // TreasureMap, Trade, Trade_Resource, Package, Badge, Special, Dev, unknown) is Protected.
        default:
            return AutoSellCategory::Protected;
    }
}

uint8_t resolve_sell_threshold(AutoSellCategory cat, const AutoLootConfig& cfg) noexcept {
    uint8_t rule = kSellBelowOff;
    switch (cat) {
        case AutoSellCategory::Equipment: rule = cfg.sell_equipment_below_rarity; break;
        case AutoSellCategory::Edibles: rule = cfg.sell_edibles_below_rarity; break;
        case AutoSellCategory::Materials: rule = cfg.sell_materials_below_rarity; break;
        case AutoSellCategory::Critters: rule = cfg.sell_critters_below_rarity; break;
        case AutoSellCategory::Fish: rule = cfg.sell_fish_below_rarity; break;
        case AutoSellCategory::ToolsUtility: rule = cfg.sell_tools_below_rarity; break;
        case AutoSellCategory::Sockets: rule = cfg.sell_sockets_below_rarity; break;
        case AutoSellCategory::Housing: rule = cfg.sell_housing_below_rarity; break;
        case AutoSellCategory::JunkValuables: rule = cfg.sell_junk_below_rarity; break;
        case AutoSellCategory::Protected:
        default:
            return kSellBelowOff;
    }
    if (rule == kSellRuleUseDefault) {
        rule = cfg.sell_default_below_rarity;
    }
    return (rule <= kMaxSellBelowValue) ? rule : kSellBelowOff;
}

bool should_donate_category_to_camp(AutoSellCategory cat, const AutoLootConfig& cfg) noexcept {
    switch (cat) {
        case AutoSellCategory::Equipment: return cfg.donate_equipment_to_camp;
        case AutoSellCategory::Edibles: return cfg.donate_edibles_to_camp;
        case AutoSellCategory::Materials: return cfg.donate_materials_to_camp;
        case AutoSellCategory::Critters: return cfg.donate_critters_to_camp;
        case AutoSellCategory::Fish: return cfg.donate_fish_to_camp;
        case AutoSellCategory::ToolsUtility: return cfg.donate_tools_to_camp;
        case AutoSellCategory::Sockets: return cfg.donate_sockets_to_camp;
        case AutoSellCategory::Housing: return cfg.donate_housing_to_camp;
        case AutoSellCategory::JunkValuables: return cfg.donate_junk_to_camp;
        case AutoSellCategory::Protected:
        default:
            return false;
    }
}

void mark_duplicate_tools_sellable(std::vector<SellCandidate>& items) {
    // Fail-closed reset: every slot starts protected as non-duplicate.
    for (auto& cand : items) {
        cand.is_duplicate_tool_copy = false;
    }

    // Track the single best keeper slot per reusable tool item_key.
    // Priority: locked > unsellable > higher rarity > higher count > lower slot_no.
    std::unordered_map<uint16_t, size_t> keeper_idx_by_key;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& cand = items[i];
        if (cand.slot_no == 0xFFFFu || cand.item_key == 0xFFFFu || cand.count <= 0 || !cand.static_info_resolved) {
            continue;
        }
        if (!is_deduplicable_tool_item(cand.item_type, cand.item_key)) {
            continue;
        }
        const auto it = keeper_idx_by_key.find(cand.item_key);
        if (it == keeper_idx_by_key.end()) {
            keeper_idx_by_key.emplace(cand.item_key, i);
            continue;
        }
        const auto& cur = items[it->second];
        bool better = false;
        if (cand.locked != cur.locked) {
            better = cand.locked;
        } else if (cand.unsellable != cur.unsellable) {
            better = cand.unsellable;
        } else if (cand.item_rarity != cur.item_rarity) {
            better = (cand.item_rarity > cur.item_rarity);
        } else if (cand.count != cur.count) {
            better = (cand.count > cur.count);
        } else {
            better = (cand.slot_no < cur.slot_no);
        }
        if (better) {
            it->second = i;
        }
    }

    for (size_t i = 0; i < items.size(); ++i) {
        auto& cand = items[i];
        if (cand.slot_no == 0xFFFFu || cand.item_key == 0xFFFFu || cand.count <= 0 || !cand.static_info_resolved) {
            continue;
        }
        if (!is_deduplicable_tool_item(cand.item_type, cand.item_key)) {
            continue;
        }
        const auto it = keeper_idx_by_key.find(cand.item_key);
        if (it != keeper_idx_by_key.end() && it->second != i) {
            cand.is_duplicate_tool_copy = true;
        }
    }
}

void mark_best_equipment_per_type_protected(
    std::vector<SellCandidate>& items,
    const std::unordered_map<uint8_t, uint8_t>& equipped_best_rarity_by_type) noexcept {
    int best_idx[256];
    for (int& idx : best_idx) {
        idx = -1;
    }

    for (size_t i = 0; i < items.size(); ++i) {
        auto& cand = items[i];
        cand.is_best_of_equip_type = false;
        if (cand.slot_no == 0xFFFFu || cand.item_key == 0xFFFFu || cand.count <= 0 || !cand.static_info_resolved) {
            continue;
        }
        if (classify_item_sell_category(cand.item_type) != AutoSellCategory::Equipment) {
            continue;
        }

        const int prev = best_idx[cand.item_type];
        if (prev < 0) {
            best_idx[cand.item_type] = static_cast<int>(i);
            continue;
        }
        const auto& cur = items[static_cast<size_t>(prev)];
        bool better = false;
        if (cand.item_rarity != cur.item_rarity) {
            better = (cand.item_rarity > cur.item_rarity);
        } else if (cand.locked != cur.locked) {
            // Prefer an already-locked equal-rarity item so unlocked duplicates can be sold cleanly.
            better = cand.locked;
        } else if (cand.unsellable != cur.unsellable) {
            // Prefer an unsellable equal-rarity weapon/gear piece so sellable duplicates can be cleared.
            better = cand.unsellable;
        } else {
            better = (cand.slot_no < cur.slot_no);
        }
        if (better) {
            best_idx[cand.item_type] = static_cast<int>(i);
        }
    }

    for (uint32_t t = 0; t < 256u; ++t) {
        if (best_idx[t] < 0) {
            continue;
        }
        auto& best = items[static_cast<size_t>(best_idx[t])];
        const auto eq_it = equipped_best_rarity_by_type.find(static_cast<uint8_t>(t));
        // Protect when nothing of this Equipment eItemType is equipped, OR when the best bag item
        // is strictly higher rarity than the equipped piece (prevents selling an unequipped upgrade).
        if (eq_it == equipped_best_rarity_by_type.end() || best.item_rarity > eq_it->second) {
            best.is_best_of_equip_type = true;
        }
    }
}

bool should_auto_sell_item(const SellCandidate& item, const AutoLootConfig& cfg) noexcept {
    if (item.slot_no == 0xFFFFu || item.item_key == 0xFFFFu || item.count <= 0) {
        return false;
    }
    if (!item.static_info_resolved || item.locked || item.unsellable || !item.has_sell_currency) {
        return false;
    }
    if (cfg.protect_tools_and_utility) {
        if (is_always_protected_utility_consumable(item.item_type)) {
            return false;
        }
        if (is_deduplicable_tool_item(item.item_type, item.item_key) && !item.is_duplicate_tool_copy) {
            return false;
        }
    }
    if (cfg.protect_active_quest_items && item.needed_by_active_quest &&
        !(cfg.protect_tools_and_utility && item.is_duplicate_tool_copy)) {
        return false;
    }
    if (cfg.protect_romance_gift_items && item.is_romance_gift &&
        !(cfg.protect_tools_and_utility && item.is_duplicate_tool_copy) &&
        item.count <= kRomanceGiftReserveCount) {
        return false;
    }
    // Key Items bag (bag_type == 4) may ONLY sell verified-learned readable books/papers/recipes when SellLearnedPapers=1.
    if (item.bag_type == kSellBagTypeKeyItems) {
        if (!cfg.sell_learned_papers ||
            !is_readable_knowledge_item_type(item.item_type, item.category_idx) ||
            !item.knowledge_learned) {
            return false;
        }
        if (is_quest_typed_readable_item_type(item.item_type) && item.needed_by_active_quest) {
            return false;
        }
        return !is_item_key_excluded_from_sell(item.item_key, cfg);
    }
    const AutoSellCategory cat = classify_item_sell_category(item.item_type, item.category_idx, item.is_furniture);
    const bool donate_cat = should_donate_category_to_camp(cat, cfg);
    if (cfg.protect_camp_donation_items && item.is_camp_donatable && !donate_cat) {
        return false;
    }
    if (cfg.auto_open_loot_bags && item.is_auto_open_loot_bag) {
        return false;
    }
    if (cfg.keep_best_equipment_per_type && item.is_best_of_equip_type) {
        return false;
    }
    if (cat == AutoSellCategory::Equipment &&
        cfg.sell_equipment_below_refinement > 0u &&
        item.refinement_level >= static_cast<uint16_t>(cfg.sell_equipment_below_refinement)) {
        return false;
    }
    if (is_item_key_excluded_from_sell(item.item_key, cfg)) {
        return false;
    }
    if (cat == AutoSellCategory::Protected) {
        if (is_quest_typed_readable_item_type(item.item_type) && item.needed_by_active_quest) {
            return false;
        }
        return cfg.sell_learned_papers &&
               is_readable_knowledge_item_type(item.item_type, item.category_idx) &&
               item.knowledge_learned;
    }
    const uint8_t threshold = resolve_sell_threshold(cat, cfg);
    if (threshold == kSellBelowOff) {
        return false;
    }
    return item.item_rarity < threshold;
}

bool is_within_proximity_quest_area(
    float player_x, float player_y, float player_z,
    float anchor_x, float anchor_y, float anchor_z, float anchor_radius_m,
    float min_radius_m, float max_radius_m) noexcept {
    if (!std::isfinite(player_x) || !std::isfinite(player_y) || !std::isfinite(player_z) ||
        !std::isfinite(anchor_x) || !std::isfinite(anchor_y) || !std::isfinite(anchor_z)) {
        return false;
    }
    if ((std::fabs(player_x) < 0.01f && std::fabs(player_y) < 0.01f && std::fabs(player_z) < 0.01f) ||
        (std::fabs(anchor_x) < 0.01f && std::fabs(anchor_y) < 0.01f && std::fabs(anchor_z) < 0.01f)) {
        return false;
    }
    const float raw_r = (std::isfinite(anchor_radius_m) && anchor_radius_m > 0.0f) ? anchor_radius_m : min_radius_m;
    const float eff_r = std::clamp(std::max(raw_r, min_radius_m), min_radius_m, max_radius_m);
    const float dx = player_x - anchor_x;
    const float dy = player_y - anchor_y;
    const float dz = player_z - anchor_z;
    return (dx * dx + dy * dy + dz * dz) <= (eff_r * eff_r);
}

ConditionNodeKind classify_condition_rtti_name(const char* rtti_name) noexcept {
    if (!rtti_name || rtti_name[0] == '\0') {
        return ConditionNodeKind::Unknown;
    }
    if (std::strcmp(rtti_name, ".?AVAndContentsLogicFunction@pa@@") == 0 ||
        std::strcmp(rtti_name, ".?AVOrContentsLogicFunction@pa@@") == 0) {
        return ConditionNodeKind::BinaryLogic;
    }
    if (std::strcmp(rtti_name, ".?AVNotContentsLogicFunction@pa@@") == 0) {
        return ConditionNodeKind::UnaryLogic;
    }
    if (std::strcmp(rtti_name, ".?AVConditionData_GameEventParam@pa@@") == 0) {
        return ConditionNodeKind::GameEventParam;
    }
    if (std::strcmp(rtti_name, ".?AVConditionData_CheckHaveItem@pa@@") == 0) {
        return ConditionNodeKind::CheckHaveItem;
    }
    if (std::strcmp(rtti_name, ".?AVConditionData_CheckEquipItem@pa@@") == 0) {
        return ConditionNodeKind::CheckEquipItem;
    }
    if (std::strcmp(rtti_name, ".?AVBranchConditionData_Item@pa@@") == 0) {
        return ConditionNodeKind::BranchItem;
    }
    if (std::strcmp(rtti_name, ".?AVConditionData_GetCampDonatedItemCount@pa@@") == 0) {
        return ConditionNodeKind::CampDonatedItem;
    }
    return ConditionNodeKind::Unknown;
}

ConditionNodeKind classify_condition_type_name(const char* type_name) noexcept {
    if (!type_name || type_name[0] == '\0') {
        return ConditionNodeKind::Unknown;
    }
    if (std::strcmp(type_name, "GameEventParam") == 0) {
        return ConditionNodeKind::GameEventParam;
    }
    if (std::strcmp(type_name, "CheckHaveItem") == 0) {
        return ConditionNodeKind::CheckHaveItem;
    }
    if (std::strcmp(type_name, "CheckEquipItem") == 0) {
        return ConditionNodeKind::CheckEquipItem;
    }
    if (std::strcmp(type_name, "GetCampDonatedItemCount") == 0) {
        return ConditionNodeKind::CampDonatedItem;
    }
    return ConditionNodeKind::Unknown;
}

bool extract_condition_leaf_item_idx(
    ConditionNodeKind kind,
    uint16_t type_id,
    uint16_t gep_param_kind,
    uint32_t gep_item_key,
    uint16_t raw_item_idx,
    uint32_t item_count,
    const std::unordered_map<uint32_t, uint16_t>& item_key_to_idx,
    uint16_t& out_item_idx) noexcept {
    out_item_idx = 0xFFFFu;
    switch (kind) {
        case ConditionNodeKind::GameEventParam: {
            if (type_id != kCondTypeGameEventParam) {
                return false;
            }
            if (gep_param_kind != kGepParamItemKey && gep_param_kind != kGepParamResultItemKey) {
                return false;
            }
            const auto it = item_key_to_idx.find(gep_item_key);
            if (it == item_key_to_idx.end() || it->second == 0xFFFFu || it->second >= item_count) {
                return false;
            }
            out_item_idx = it->second;
            return true;
        }
        case ConditionNodeKind::CheckHaveItem:
            if (type_id != kCondTypeCheckHaveItem || raw_item_idx == 0xFFFFu || raw_item_idx >= item_count) {
                return false;
            }
            out_item_idx = raw_item_idx;
            return true;
        case ConditionNodeKind::CheckEquipItem:
            if (type_id != kCondTypeCheckEquipItem || raw_item_idx == 0xFFFFu || raw_item_idx >= item_count) {
                return false;
            }
            out_item_idx = raw_item_idx;
            return true;
        case ConditionNodeKind::BranchItem:
            if (raw_item_idx == 0xFFFFu || raw_item_idx >= item_count) {
                return false;
            }
            out_item_idx = raw_item_idx;
            return true;
        case ConditionNodeKind::CampDonatedItem:
            if (type_id != kCondTypeCampDonatedItem || raw_item_idx == 0xFFFFu || raw_item_idx >= item_count) {
                return false;
            }
            out_item_idx = raw_item_idx;
            return true;
        case ConditionNodeKind::Unknown:
        case ConditionNodeKind::BinaryLogic:
        case ConditionNodeKind::UnaryLogic:
        default:
            return false;
    }
}

bool extract_dropset_item_idx(
    uint8_t drop_kind,
    uint16_t raw_item_idx,
    uint32_t raw_item_key,
    uint32_t item_count,
    const std::unordered_map<uint32_t, uint16_t>& item_key_to_idx,
    uint16_t& out_item_idx) noexcept {
    out_item_idx = 0xFFFFu;
    // Verified across all 16,645 Item elements in DropSetInfoManager: +0x78 == 0 marks an Item drop
    // whose +0x50 item_idx matches the +0x80 item_key in ItemInfoManager with 0 mismatches.
    if (drop_kind != 0u || raw_item_idx == 0xFFFFu || raw_item_idx >= item_count) {
        return false;
    }
    const auto it = item_key_to_idx.find(raw_item_key);
    if (it == item_key_to_idx.end() || it->second != raw_item_idx) {
        return false;
    }
    out_item_idx = raw_item_idx;
    return true;
}

void record_multichange_recipe_materials(
    uint8_t recipe_kind,
    const uint16_t* result_item_idxs,
    uint32_t result_count,
    const uint16_t* material_item_idxs,
    uint32_t material_count,
    uint32_t item_count,
    std::unordered_map<uint16_t, std::vector<uint16_t>>& craft_mats_by_result,
    std::unordered_map<uint16_t, std::vector<uint16_t>>& refine_mats_by_target) {
    if (!material_item_idxs || material_count == 0 || item_count == 0) {
        return;
    }

    std::vector<uint16_t> valid_mats;
    valid_mats.reserve(material_count);
    for (uint32_t i = 0; i < material_count; ++i) {
        const uint16_t m = material_item_idxs[i];
        if (m == 0xFFFFu || m >= item_count) {
            continue;
        }
        if (std::find(valid_mats.begin(), valid_mats.end(), m) == valid_mats.end()) {
            valid_mats.push_back(m);
        }
    }
    if (valid_mats.empty()) {
        return;
    }

    if (recipe_kind == kMultiChangeKindCraft) {
        if (!result_item_idxs || result_count == 0) {
            return;
        }
        for (uint32_t r = 0; r < result_count; ++r) {
            const uint16_t res = result_item_idxs[r];
            if (res == 0xFFFFu || res >= item_count) {
                continue;
            }
            auto& dst = craft_mats_by_result[res];
            for (uint16_t m : valid_mats) {
                if (std::find(dst.begin(), dst.end(), m) == dst.end()) {
                    dst.push_back(m);
                }
            }
        }
    } else if (recipe_kind == kMultiChangeKindRefine) {
        // Refining recipes list the target gear piece as material[0] followed by its refining ingredients
        // (e.g. Old_Wood_OneHandShield_1: [6642 Old_Wood_OneHandShield, 1338 Wood]).
        // Keep only the lowest-tier (+0 -> +1) recipe with the fewest distinct materials (at least 2: gear + ingredient)
        // so refining quests protect base materials like Timber without hoarding unrelated high-tier boss drops.
        const uint16_t target = material_item_idxs[0];
        if (target == 0xFFFFu || target >= item_count || valid_mats.size() < 2u) {
            return;
        }
        auto it = refine_mats_by_target.find(target);
        if (it == refine_mats_by_target.end() || valid_mats.size() < it->second.size()) {
            refine_mats_by_target[target] = std::move(valid_mats);
        }
    }
}

bool is_equipped_gimmick_attached_to_player(
    uint32_t holder_actor_key,
    uint32_t hier_parent_key,
    uint32_t self_actor_key) noexcept {
    // Mounted players retain holder == self and hier_parent == self on equipped bow/shield/lantern gimmicks
    // while hier_root becomes the mount actor key, so require holder + parent attachment rather than root equality.
    return self_actor_key != 0u && holder_actor_key == self_actor_key && hier_parent_key == self_actor_key;
}

uint64_t SellScheduler::make_key(uint16_t bag_type, uint16_t slot_no, uint16_t item_key) noexcept {
    return (static_cast<uint64_t>(bag_type) << 32) |
           (static_cast<uint64_t>(slot_no) << 16) |
           static_cast<uint64_t>(item_key);
}

std::vector<SellScheduler::PlannedSell> SellScheduler::select_sells(
    const std::vector<SellCandidate>& items,
    const AutoLootConfig& cfg,
    uint64_t now_ms,
    uint32_t min_retry_ms) {
    std::vector<PlannedSell> planned;
    if (cfg.max_sells_per_tick == 0) {
        return planned;
    }
    planned.reserve(cfg.max_sells_per_tick);
    std::unordered_set<uint32_t> seen_slots;
    seen_slots.reserve(cfg.max_sells_per_tick * 2);

    for (const auto& item : items) {
        if (planned.size() >= cfg.max_sells_per_tick) {
            break;
        }
        if (!should_auto_sell_item(item, cfg)) {
            continue;
        }
        const uint32_t bag_slot = (static_cast<uint32_t>(item.bag_type) << 16) | static_cast<uint32_t>(item.slot_no);
        if (!seen_slots.insert(bag_slot).second) {
            continue;
        }
        const uint64_t k = make_key(item.bag_type, item.slot_no, item.item_key);
        const auto it = last_attempt_.find(k);
        if (it != last_attempt_.end()) {
            const uint32_t eff_cd = (it->second.min_cooldown_ms > min_retry_ms)
                ? it->second.min_cooldown_ms
                : min_retry_ms;
            if (now_ms < it->second.last_ms || (now_ms - it->second.last_ms) < eff_cd) {
                continue;
            }
        }
        const AutoSellCategory planned_cat = classify_item_sell_category(item.item_type, item.category_idx, item.is_furniture);
        const bool planned_donate = (item.bag_type == kSellBagTypeMainInventory) &&
            should_donate_category_to_camp(planned_cat, cfg) && item.is_camp_donatable;
        planned.push_back(PlannedSell{item.slot_no, item.item_key, item.count, planned_cat, planned_donate, item.bag_type});
    }
    return planned;
}

void SellScheduler::record_dispatched(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint16_t bag_type) {
    last_attempt_[make_key(bag_type, slot_no, item_key)] = CooldownEntry{now_ms, 0u};
}

void SellScheduler::record_backoff(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint32_t backoff_ms, uint16_t bag_type) {
    last_attempt_[make_key(bag_type, slot_no, item_key)] = CooldownEntry{now_ms, backoff_ms};
}

void SellScheduler::prune_expired(uint64_t now_ms, uint32_t base_cooldown_ms) {
    for (auto it = last_attempt_.begin(); it != last_attempt_.end(); ) {
        const uint32_t eff_cd = (it->second.min_cooldown_ms > base_cooldown_ms)
            ? it->second.min_cooldown_ms
            : base_cooldown_ms;
        const uint64_t expiry = static_cast<uint64_t>(eff_cd) * 4ULL;
        if (now_ms > it->second.last_ms && (now_ms - it->second.last_ms) > expiry) {
            it = last_attempt_.erase(it);
        } else {
            ++it;
        }
    }
}

void SellScheduler::clear() {
    last_attempt_.clear();
}

UseBoxKind classify_use_box_candidate(
    const UseBoxCandidate& item,
    const AutoLootConfig& cfg,
    uint32_t& out_use_idx,
    bool& out_open_all) noexcept {
    out_use_idx = kInvalidItemUseIdx;
    out_open_all = false;
    if (item.slot_no == 0xFFFFu || item.item_key == 0xFFFFu || item.count <= 0) {
        return UseBoxKind::None;
    }
    if (!item.static_info_resolved || item.locked) {
        return UseBoxKind::None;
    }
    if (cfg.protect_active_quest_items && item.needed_by_active_quest) {
        return UseBoxKind::None;
    }
    const bool has_single = (item.rb_use_single_idx != kInvalidItemUseIdx);
    const bool has_all = (item.rb_use_all_idx != kInvalidItemUseIdx);
    if (!has_single && !has_all) {
        return UseBoxKind::None;
    }
    if (cfg.auto_butcher_birds && item.is_bird_item && item.item_type == kItemTypeAnimal) {
        out_use_idx = has_all ? item.rb_use_all_idx : item.rb_use_single_idx;
        // ServerInventoryActorComponent::useRandomBox (0x2F954C0 / 0x2B41390) rolls use_count times
        // regardless of ItemUseData_RandomBox::_isOpenAll, so always request full-stack mass butchering.
        out_open_all = true;
        return UseBoxKind::Bird;
    }
    if (cfg.auto_open_loot_bags &&
        is_auto_open_loot_bag_item(item.item_type, item.category_idx, has_single, has_all)) {
        out_use_idx = has_all ? item.rb_use_all_idx : item.rb_use_single_idx;
        out_open_all = true;
        return UseBoxKind::LootBag;
    }
    return UseBoxKind::None;
}

uint64_t UseBoxScheduler::make_key(uint16_t slot_no, uint16_t item_key) noexcept {
    return (static_cast<uint64_t>(slot_no) << 16) | static_cast<uint64_t>(item_key);
}

std::vector<UseBoxScheduler::PlannedUseBox> UseBoxScheduler::select_uses(
    const std::vector<UseBoxCandidate>& items,
    const AutoLootConfig& cfg,
    uint64_t now_ms,
    uint32_t max_uses_per_tick,
    uint32_t min_retry_ms) {
    std::vector<PlannedUseBox> planned;
    if (max_uses_per_tick == 0 || (!cfg.auto_butcher_birds && !cfg.auto_open_loot_bags)) {
        return planned;
    }
    planned.reserve(max_uses_per_tick);
    std::unordered_set<uint16_t> seen_slots;
    seen_slots.reserve(max_uses_per_tick * 2);

    for (const auto& item : items) {
        if (planned.size() >= max_uses_per_tick) {
            break;
        }
        uint32_t use_idx = kInvalidItemUseIdx;
        bool open_all = false;
        const UseBoxKind kind = classify_use_box_candidate(item, cfg, use_idx, open_all);
        if (kind == UseBoxKind::None || use_idx == kInvalidItemUseIdx) {
            continue;
        }
        if (!seen_slots.insert(item.slot_no).second) {
            continue;
        }
        const uint64_t k = make_key(item.slot_no, item.item_key);
        const auto it = last_attempt_.find(k);
        if (it != last_attempt_.end()) {
            const uint32_t eff_cd = (it->second.min_cooldown_ms > min_retry_ms)
                ? it->second.min_cooldown_ms
                : min_retry_ms;
            if (now_ms < it->second.last_ms || (now_ms - it->second.last_ms) < eff_cd) {
                continue;
            }
        }
        planned.push_back(PlannedUseBox{item.slot_no, item.item_key, item.count, use_idx, open_all, kind});
    }
    return planned;
}

void UseBoxScheduler::record_dispatched(uint16_t slot_no, uint16_t item_key, uint64_t now_ms) {
    last_attempt_[make_key(slot_no, item_key)] = CooldownEntry{now_ms, 0u};
}

void UseBoxScheduler::record_backoff(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint32_t backoff_ms) {
    last_attempt_[make_key(slot_no, item_key)] = CooldownEntry{now_ms, backoff_ms};
}

void UseBoxScheduler::prune_expired(uint64_t now_ms, uint32_t base_cooldown_ms) {
    for (auto it = last_attempt_.begin(); it != last_attempt_.end(); ) {
        const uint32_t eff_cd = (it->second.min_cooldown_ms > base_cooldown_ms)
            ? it->second.min_cooldown_ms
            : base_cooldown_ms;
        const uint64_t expiry = static_cast<uint64_t>(eff_cd) * 4ULL;
        if (now_ms > it->second.last_ms && (now_ms - it->second.last_ms) > expiry) {
            it = last_attempt_.erase(it);
        } else {
            ++it;
        }
    }
}

void UseBoxScheduler::clear() {
    last_attempt_.clear();
}

bool should_pause_loot_for_ui_phase(uint8_t ui_phase) noexcept {
    return ui_phase < kUiPhaseNormalGameplay;
}

bool is_gimmick_attached_to_actor(uint32_t holder_actor_key, uint32_t /*spawner_actor_key*/,
    uint32_t hier_parent_key, uint32_t hier_root_key, uint32_t self_actor_key,
    bool is_ammo_direct_item) noexcept {
    // Verified live across Crimson Desert actors:
    // - ClientGimmickActorComponent + 0x1E0 (spawner_actor_key) is set on wild herbs and chopped drops; ignore it.
    // - CommonGimmickActorComponent + 0x2B8 (holder_actor_key) stores the parent gimmick key on free world drops
    //   spawned by chopped trees/logs (firewood_*, Collect_Wood_Branch_*) and mined ore veins (ore_*_01), and the
    //   shooter actor key on fired arrows stuck in the ground (gKey=8928, iKey=1, eItemType=0x00), where
    //   ClientHierarchyActorComponent + 0x1C (hier_parent_key) is 0 and hier_root_key is the drop itself (non-zero).
    // - Player-equipped props and Examine/Inspect papers have holder == self or hier_parent/root == self.
    // - NPC-held props (baskets, tools, backpacks, weapons) have BOTH holder != 0 and hier_parent != 0.
    // - Wild table-placed ground items have holder == 0 and hier_parent == table (!= self).
    // - Fail closed when self_actor_key == 0 with any attachment key set, or when holder != 0 and hier_root == 0
    //   (missing/unreadable ClientHierarchyActorComponent).
    if (self_actor_key == 0u) {
        return holder_actor_key != 0u || hier_parent_key != 0u || hier_root_key != 0u;
    }
    if (hier_parent_key == self_actor_key || hier_root_key == self_actor_key) {
        return true;
    }
    if (holder_actor_key == self_actor_key) {
        return !(is_ammo_direct_item && hier_parent_key == 0u && hier_root_key != 0u);
    }
    if (holder_actor_key != 0u && (hier_parent_key != 0u || hier_root_key == 0u)) {
        return true;
    }
    return false;
}

bool is_server_gimmick_attached_to_actor(uint32_t server_parent_key_290, uint32_t server_attach_key_2cc,
    uint32_t srv_hier_parent_key, uint32_t self_actor_key, bool is_ammo_direct_item) noexcept {
    // Server-side defense in depth verified on live ServerGimmickActorComponent + ServerHierarchyActorComponent:
    // - +0x310 is non-zero on attached gimmick sub-parts/cores (e.g. rock dissolve cores, windmill blades).
    // - +0x2B8 equals self_actor_key on Kliff's equipped weapons/shields/lanterns (even when +0x310 and srv_hier+0x1C are 0),
    //   whereas chopped-tree Timber, fallen Branches, mined Ore chunks, and fired ground arrows (eItemType=0x00) store their
    //   source gimmick or shooter actor at +0x2B8 with +0x310 == 0 and srv_hier_parent_key == 0.
    // - Fail closed if self_actor_key == 0 and any parent/hierarchy key is non-zero.
    if (server_attach_key_2cc != 0u) {
        return true;
    }
    if (self_actor_key == 0u) {
        return server_parent_key_290 != 0u || srv_hier_parent_key != 0u;
    }
    if (srv_hier_parent_key == self_actor_key) {
        return true;
    }
    if (server_parent_key_290 == self_actor_key) {
        return !(is_ammo_direct_item && srv_hier_parent_key == 0u);
    }
    if (server_parent_key_290 != 0u && srv_hier_parent_key != 0u) {
        return true;
    }
    return false;
}

bool is_server_parent_actor_safe_for_gimmick_drop(bool parent_found, uint8_t parent_actor_type,
    bool parent_confirmed_dead, LootActionKind kind) noexcept {
    return !parent_found || parent_actor_type == 7u ||
           (kind == LootActionKind::GroundItem && parent_confirmed_dead && is_dead_body_actor_type(parent_actor_type));
}

bool is_pickup_or_collect_interaction(uint8_t thief_flag_09, uint8_t flag_0b,
    uint8_t flag_0d, uint8_t flag_12, uint8_t inter_type_1a) noexcept {
    if (thief_flag_09 != 0u) {
        return false;
    }
    if (inter_type_1a == 11u) {
        return true;
    }
    return flag_0b == 1u && flag_0d == 1u && flag_12 == 1u;
}

bool is_thief_pickup_or_collect_interaction(uint8_t thief_flag_09, uint8_t flag_0b,
    uint8_t flag_0d, uint8_t flag_12, uint8_t inter_type_1a) noexcept {
    if (thief_flag_09 == 0u) {
        return false;
    }
    return is_pickup_or_collect_interaction(0u, flag_0b, flag_0d, flag_12, inter_type_1a);
}

bool is_gimmick_pickup_interaction_allowed(bool has_pickup_interaction, bool has_steal_or_thief_pickup_interaction,
    bool allow_stealing) noexcept {
    if (has_pickup_interaction) {
        return true;
    }
    return allow_stealing && has_steal_or_thief_pickup_interaction;
}

bool is_non_lootable_internal_item_type(uint8_t item_type) noexcept {
    return item_type == kItemTypeInternalGimmickAttach;
}

bool is_dropped_gimmick_prefab_or_key(std::string_view prefab_path, uint16_t gimmick_key) noexcept {
    // Verified from live F10 combat/road dumps: enemy/broken-object loot pouches (8916, 8948) and dropped Silver coins (8924).
    // Do NOT whitelist generic arrow/weapon/coin world props (e.g. 8942 arrows or static table coins/pouches).
    if (gimmick_key == 8916u || gimmick_key == 8924u || gimmick_key == 8948u) {
        return true;
    }
    if (prefab_path.empty() || is_unmined_ore_vein_prefab_path(prefab_path)) {
        return false;
    }
    auto contains_ci = [](std::string_view hay, std::string_view needle) noexcept {
        if (needle.empty() || hay.size() < needle.size()) {
            return false;
        }
        const size_t max_pos = hay.size() - needle.size();
        for (size_t pos = 0; pos <= max_pos; ++pos) {
            bool match = true;
            for (size_t j = 0; j < needle.size(); ++j) {
                unsigned char a = static_cast<unsigned char>(hay[pos + j]);
                unsigned char b = static_cast<unsigned char>(needle[j]);
                if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a + ('a' - 'A'));
                if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b + ('a' - 'A'));
                if (a != b) {
                    match = false;
                    break;
                }
            }
            if (match) {
                return true;
            }
        }
        return false;
    };
    return contains_ci(prefab_path, "loot_drop") || contains_ci(prefab_path, "drop_item") ||
        contains_ci(prefab_path, "item_drop");
}

bool is_dropped_ground_item(uint32_t holder_actor_key, uint32_t hier_parent_key, uint32_t self_actor_key,
    bool holder_is_intact_world_actor, bool is_furniture_item, bool is_drop_pouch_gimmick,
    bool is_ammo_direct_item) noexcept {
    if (is_furniture_item) {
        return false;
    }
    // Fired combat arrows (eItemType=0x00) stuck in the ground keep their shooter's actor key in holder (+0x2B8)
    // with hier_parent == 0, whereas static camp arrows on racks/tables have holder == 0.
    if (is_ammo_direct_item && holder_actor_key != 0u && hier_parent_key == 0u) {
        return true;
    }
    if (holder_is_intact_world_actor) {
        return false;
    }
    // 1. Verified engine loot-drop pouch or Silver drop gimmick.
    if (is_drop_pouch_gimmick) {
        return true;
    }
    // 2. Detached drop whose source holder is a dead enemy or destroyed/despawned object (never an intact world prop).
    if (holder_actor_key != 0u && holder_actor_key != self_actor_key && hier_parent_key == 0u) {
        return true;
    }
    return false;
}

uint32_t compute_effective_loot_budget(const AutoLootConfig& cfg, const InventoryCapacity& inv,
    uint32_t in_flight_dispatches) noexcept {
    if (cfg.max_loots_per_tick == 0) {
        return 0u;
    }
    if (!cfg.stop_when_inventory_full || !inv.valid || inv.max_slots == 0) {
        return cfg.max_loots_per_tick;
    }
    const uint32_t free_slots = inv.free_slots();
    const uint32_t reserve = cfg.inventory_free_slot_reserve;
    if (free_slots <= reserve) {
        return 0u;
    }
    const uint32_t usable_free = free_slots - reserve;
    if (usable_free <= in_flight_dispatches) {
        return 0u;
    }
    const uint32_t remaining = usable_free - in_flight_dispatches;
    return (remaining < cfg.max_loots_per_tick) ? remaining : cfg.max_loots_per_tick;
}

float resolve_units_per_meter(const AutoLootConfig& cfg, float engine_default_radius) noexcept {
    if (cfg.units_per_meter > 0.0f && std::isfinite(cfg.units_per_meter)) {
        return cfg.units_per_meter;
    }
    // Use 1.0 units/m only when the engine reports a positive meter-scale default radius (<= 50.0).
    // When unavailable (<= 0.0) or centimeter-scale (> 50.0), default safely to BlackSpace's 100.0 cm/m scale.
    if (std::isfinite(engine_default_radius) && engine_default_radius > 0.0f && engine_default_radius <= 50.0f) {
        return 1.0f;
    }
    return 100.0f;
}

LootActionKind classify_candidate(const LootCandidate& cand, const AutoLootConfig& cfg, float max_distance_units) noexcept {
    if (cand.actor_key == 0 || cand.is_self) {
        return LootActionKind::None;
    }
    if (!std::isfinite(cand.distance_units) || !std::isfinite(max_distance_units) ||
        cand.distance_units < 0.0f || cand.distance_units > max_distance_units) {
        return LootActionKind::None;
    }
    if (cfg.min_rarity > kMinRarityAll && cand.has_known_rarity && cand.item_rarity < cfg.min_rarity) {
        return LootActionKind::None;
    }

    // 1. Dead bodies & animal carcasses
    if (cand.has_unlooted_dead_drops) {
        if (cfg.loot_dead_bodies && is_dead_body_actor_type(cand.actor_type)) {
            return LootActionKind::DeadBody;
        }
        return LootActionKind::None;
    }

    // 2. Live catchable critters (actorType == 6):
    //    - Player-placed housing creatures and intentionally released creatures are skipped when ProtectReleasedCreatures=1.
    //    - Aquatic fish (eItemType == 0x10) follow LootFish so players can leave swimming fish for their fishing rod.
    //    - Live birds (TribeInfo::_isBird != 0) follow LootBirds so players can leave birds alone.
    //    - Insects and butterflies (eItemType == 0x1A) follow LootInsects.
    //    - Amphibians and small land animals follow LootCritters.
    //    - Fail safe: if critter item type or bird tribe could not be resolved, skip whenever a disabled sub-category could match.
    if (cand.actor_type == 6 && cand.has_catchable_critter) {
        if (cfg.loot_dropped_items_only) {
            return LootActionKind::None;
        }
        if (cfg.protect_released_creatures && cand.is_player_placed_or_released_critter) {
            return LootActionKind::None;
        }
        if (!cfg.allow_stealing && cand.is_owned_by_others) {
            return LootActionKind::None;
        }
        if (cand.is_fish_critter) {
            return cfg.loot_fish ? LootActionKind::Critter : LootActionKind::None;
        }
        if (cand.is_bird_critter) {
            return cfg.loot_birds ? LootActionKind::Critter : LootActionKind::None;
        }
        if (cand.is_insect_critter) {
            return cfg.loot_insects ? LootActionKind::Critter : LootActionKind::None;
        }
        if (!cand.has_known_critter_type && (!cfg.loot_fish || !cfg.loot_insects || !cfg.loot_critters)) {
            return LootActionKind::None;
        }
        if (!cand.has_known_bird_type && !cfg.loot_birds) {
            return LootActionKind::None;
        }
        return cfg.loot_critters ? LootActionKind::Critter : LootActionKind::None;
    }

    // 3. Gimmick actors (actorType == 7): ground items, furniture & gatherables
    if (cand.actor_type == 7) {
        if (!cand.gimmick_active || cand.is_attached_to_player) {
            return LootActionKind::None;
        }
        // Fail closed: when stealing is disabled, skip any gimmick owned by NPCs/shops (eOwnershipState != Wild/Discard),
        // any gimmick exposing StealItem, and any gimmick whose steal-interaction check did not complete.
        if (!cfg.allow_stealing &&
            (cand.is_owned_by_others || !cand.steal_check_completed || cand.has_steal_interaction)) {
            return LootActionKind::None;
        }
        if (cand.has_direct_item) {
            if (cand.is_non_lootable_internal_item) {
                return LootActionKind::None;
            }
            if (!is_gimmick_pickup_interaction_allowed(cand.has_pickup_interaction,
                    cand.has_steal_interaction || cand.has_thief_pickup_interaction, cfg.allow_stealing)) {
                return LootActionKind::None;
            }
            if (cand.is_furniture_item) {
                if (cfg.loot_dropped_items_only) {
                    return LootActionKind::None;
                }
                return cfg.loot_furniture ? LootActionKind::GroundItem : LootActionKind::None;
            }
            if (cfg.loot_dropped_items_only && !cand.is_dropped_item) {
                return LootActionKind::None;
            }
            return cfg.loot_ground_items ? LootActionKind::GroundItem : LootActionKind::None;
        }
        if (cand.has_gather_drops) {
            // Gatherables require a verified non-thief pickup/collect interaction (standing trees, barrels,
            // chests, docking targets, and puzzle props expose drop lists without one). The sole opt-in
            // exception is verified zero-interaction unmined ore veins (/00_common/collect/mine/ pure
            // Material cat-194 nodes) when both LootOresAndWood and LootUnminedOreVeins are enabled,
            // matching the server-shard re-verification in seh_invoke_server_loot_on_actor.
            if (cfg.loot_dropped_items_only &&
                (!cand.is_dropped_item || !cand.has_pickup_interaction ||
                    cand.is_furniture_item || cand.gather_sub_kind == GatherableSubKind::Furniture)) {
                return LootActionKind::None;
            }
            if (!cand.has_pickup_interaction) {
                if (cand.is_unmined_ore_vein && !cand.is_furniture_item &&
                    cfg.loot_ores_and_wood && cfg.loot_unmined_ore_veins) {
                    return LootActionKind::Gatherable;
                }
                return LootActionKind::None;
            }
            if (cand.is_furniture_item || cand.gather_sub_kind == GatherableSubKind::Furniture) {
                return cfg.loot_furniture ? LootActionKind::Gatherable : LootActionKind::None;
            }
            if (!cand.has_known_gather_sub_kind) {
                const bool all_gather_enabled =
                    cfg.loot_herbs && cfg.loot_ores_and_wood && cfg.loot_gatherables && cfg.loot_furniture;
                return all_gather_enabled ? LootActionKind::Gatherable : LootActionKind::None;
            }
            switch (cand.gather_sub_kind) {
                case GatherableSubKind::Herb:
                    return cfg.loot_herbs ? LootActionKind::Gatherable : LootActionKind::None;
                case GatherableSubKind::OreOrWood:
                    return cfg.loot_ores_and_wood ? LootActionKind::Gatherable : LootActionKind::None;
                case GatherableSubKind::Other:
                default:
                    return cfg.loot_gatherables ? LootActionKind::Gatherable : LootActionKind::None;
            }
        }
        return LootActionKind::None;
    }

    return LootActionKind::None;
}

std::vector<LootScheduler::PlannedAction> LootScheduler::select_actions(
    const std::vector<LootCandidate>& candidates,
    const AutoLootConfig& cfg,
    float max_distance_units,
    uint64_t now_ms) {
    if (!caught_critters_.empty()) {
        for (const auto& cand : candidates) {
            if (cand.has_catchable_critter) {
                auto cit = caught_critters_.find(cand.actor_key);
                if (cit != caught_critters_.end() && now_ms >= cit->second) {
                    cit->second = now_ms;
                }
            }
        }
        for (auto it = caught_critters_.begin(); it != caught_critters_.end(); ) {
            if (now_ms > it->second && (now_ms - it->second) > kCritterRespawnGraceMs) {
                it = caught_critters_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::vector<PlannedAction> planned;
    if (cfg.max_loots_per_tick == 0) {
        return planned;
    }

    planned.reserve(cfg.max_loots_per_tick);
    std::unordered_set<uint32_t> seen_this_tick;
    seen_this_tick.reserve(cfg.max_loots_per_tick * 2);

    for (const auto& cand : candidates) {
        if (planned.size() >= cfg.max_loots_per_tick) {
            break;
        }
        const LootActionKind kind = classify_candidate(cand, cfg, max_distance_units);
        if (kind == LootActionKind::None) {
            continue;
        }
        if (kind == LootActionKind::Critter && caught_critters_.find(cand.actor_key) != caught_critters_.end()) {
            continue;
        }
        if (!seen_this_tick.insert(cand.actor_key).second) {
            continue;
        }

        const auto it = last_attempt_.find(cand.actor_key);
        if (it != last_attempt_.end()) {
            const uint32_t effective_cd = (it->second.min_cooldown_ms > cfg.actor_cooldown_ms)
                ? it->second.min_cooldown_ms
                : cfg.actor_cooldown_ms;
            if (now_ms < it->second.last_ms || (now_ms - it->second.last_ms) < effective_cd) {
                continue;
            }
        }

        planned.push_back(PlannedAction{cand.actor_key, cand.gimmick_key, kind});
    }
    return planned;
}

void LootScheduler::record_dispatched(uint32_t actor_key, uint64_t now_ms) {
    last_attempt_[actor_key] = CooldownEntry{now_ms, 0u};
}

void LootScheduler::record_critter_caught(uint32_t actor_key, uint64_t now_ms) {
    caught_critters_[actor_key] = now_ms;
}

void LootScheduler::record_backoff(uint32_t actor_key, uint64_t now_ms, uint32_t backoff_ms) {
    last_attempt_[actor_key] = CooldownEntry{now_ms, backoff_ms};
}

void LootScheduler::prune_expired(uint64_t now_ms, uint32_t cooldown_ms) {
    for (auto it = last_attempt_.begin(); it != last_attempt_.end(); ) {
        const uint32_t base_cd = (it->second.min_cooldown_ms > cooldown_ms)
            ? it->second.min_cooldown_ms
            : cooldown_ms;
        const uint64_t expiry = static_cast<uint64_t>(base_cd) * 4ULL;
        if (now_ms > it->second.last_ms && (now_ms - it->second.last_ms) > expiry) {
            it = last_attempt_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = caught_critters_.begin(); it != caught_critters_.end(); ) {
        if (now_ms > it->second && (now_ms - it->second) > kCritterRespawnGraceMs) {
            it = caught_critters_.erase(it);
        } else {
            ++it;
        }
    }
}

void LootScheduler::clear() {
    last_attempt_.clear();
    caught_critters_.clear();
}

bool is_valid_server_timer_handler_vtable(
    uintptr_t vtable_va,
    uintptr_t /*rtti_col_va*/,
    uintptr_t slot2_va,
    size_t required_slots,
    uintptr_t module_base,
    uint32_t image_size,
    uintptr_t slot0_va,
    uintptr_t slot1_va,
    uintptr_t code_base,
    size_t code_size) noexcept {
    if (module_base == 0 || image_size < sizeof(uintptr_t) || required_slots == 0 ||
        vtable_va < sizeof(uintptr_t) || slot2_va == 0) {
        return false;
    }
    const uintptr_t module_end = module_base + static_cast<uintptr_t>(image_size);
    if (module_end < module_base) {
        return false;
    }
    const size_t table_bytes = required_slots * sizeof(uintptr_t);
    if (table_bytes / sizeof(uintptr_t) != required_slots) {
        return false;
    }
    const bool has_code_bounds = (code_base != 0 && code_size != 0 && (code_base + code_size) >= code_base);
    const uintptr_t code_end = has_code_bounds ? (code_base + code_size) : 0u;
    const bool slot0_or_1_in_code = has_code_bounds &&
        ((slot0_va >= code_base && slot0_va < code_end) || (slot1_va >= code_base && slot1_va < code_end));

    // Case 1: Original in-module vtable. Under /GR- (no RTTI), vtable[-1] is the adjacent handler's last slot
    // (which a third-party ASI mod like AbyssFortune may hook to point outside CrimsonDesert.exe), so never reject
    // an in-module vtable based on vtable[-1].
    if (vtable_va >= module_base && vtable_va <= module_end - table_bytes) {
        const uintptr_t rtti_slot_va = vtable_va - sizeof(uintptr_t);
        if (rtti_slot_va >= module_base && rtti_slot_va < module_end) {
            return !has_code_bounds || slot0_or_1_in_code;
        }
    }
    // Case 2: Third-party heap-cloned or external-DLL vtable (e.g. another ASI mod hooking 0x080E/0x0804).
    // Accept only when at least one unmodified virtual slot (slot 0 or slot 1) still points into the game's code section.
    return slot0_or_1_in_code;
}

std::string format_gift_group_label(std::string_view raw_group_name, uint32_t member_count) {
    std::string s(raw_group_name);
    auto strip_prefix_ci = [](std::string& str, std::string_view prefix) {
        if (str.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i) {
            const char a = str[i];
            const char b = prefix[i];
            const char la = (a >= 'A' && a <= 'Z') ? static_cast<char>(a - 'A' + 'a') : a;
            const char lb = (b >= 'A' && b <= 'Z') ? static_cast<char>(b - 'A' + 'a') : b;
            if (la != lb) return false;
        }
        str.erase(0, prefix.size());
        return true;
    };
    static constexpr std::string_view kPrefixes[] = {
        "ItemGroup_Friendly_", "ItemGroup_Gift_", "ItemGroup_", "Group_Friendly_", "Group_", "IG_", "Friendly_", "Gift_"
    };
    for (int pass = 0; pass < 2; ++pass) {
        for (const auto p : kPrefixes) {
            if (strip_prefix_ci(s, p)) break;
        }
    }
    std::string clean;
    clean.reserve(s.size() + 20);
    bool prev_space = true;
    for (char c : s) {
        if (c == '_' || c == '-' || c == '\t' || c == ' ') {
            if (!prev_space) {
                clean.push_back(' ');
                prev_space = true;
            }
        } else {
            clean.push_back(c);
            prev_space = false;
        }
    }
    while (!clean.empty() && clean.back() == ' ') {
        clean.pop_back();
    }
    if (clean.empty()) {
        clean = "Gift Group";
    }
    return "Any " + clean + " (" + std::to_string(member_count) + ")";
}

void sort_and_dedup_love_interest_gifts(std::vector<NearbyLoveInterestGift>& gifts, size_t max_entries) {
    if (gifts.empty()) {
        return;
    }
    auto better = [](const NearbyLoveInterestGift& a, const NearbyLoveInterestGift& b) noexcept {
        if (a.reward_affinity != b.reward_affinity) return a.reward_affinity > b.reward_affinity;
        if (a.reward_friendly != b.reward_friendly) return a.reward_friendly > b.reward_friendly;
        if (a.is_group != b.is_group) return !a.is_group;
        return a.is_group ? (a.group_idx < b.group_idx) : (a.item_idx < b.item_idx);
    };
    std::sort(gifts.begin(), gifts.end(), better);
    std::vector<NearbyLoveInterestGift> dedup;
    dedup.reserve(std::min<size_t>(gifts.size(), max_entries));
    for (auto& g : gifts) {
        if (!g.is_group && g.item_idx == 0xFFFFu) continue;
        if (g.is_group && g.group_idx == 0xFFFFu) continue;
        bool seen = false;
        for (const auto& ex : dedup) {
            if (ex.is_group == g.is_group &&
                (g.is_group ? (ex.group_idx == g.group_idx) : (ex.item_idx == g.item_idx))) {
                seen = true;
                break;
            }
        }
        if (seen) continue;
        dedup.push_back(std::move(g));
        if (dedup.size() >= max_entries) {
            break;
        }
    }
    gifts = std::move(dedup);
}

bool should_auto_read_document(const ReadDocCandidate& doc, const AutoLootConfig& cfg) noexcept {
    if (!cfg.auto_read_documents) {
        return false;
    }
    if (doc.slot_no == 0xFFFFu || doc.item_key == 0xFFFFu || doc.count <= 0) {
        return false;
    }
    if (!is_readable_knowledge_item_type(doc.item_type, doc.category_idx)) {
        return false;
    }
    return !doc.unlearned_knowledge_idxs.empty();
}

std::vector<PlannedReadBatch> ReadDocScheduler::select_batches(
    const std::vector<ReadDocCandidate>& docs,
    const AutoLootConfig& cfg,
    uint64_t now_ms,
    uint32_t max_knowledge_per_tick,
    uint32_t min_retry_ms) {
    std::vector<PlannedReadBatch> batches;
    if (!cfg.auto_read_documents || max_knowledge_per_tick == 0u) {
        return batches;
    }

    std::unordered_set<uint16_t> seen_kn;
    uint32_t selected_total = 0;

    for (const auto& doc : docs) {
        if (selected_total >= max_knowledge_per_tick) {
            break;
        }
        if (!should_auto_read_document(doc, cfg)) {
            continue;
        }
        for (const uint16_t kn_idx : doc.unlearned_knowledge_idxs) {
            if (selected_total >= max_knowledge_per_tick) {
                break;
            }
            if (kn_idx == 0xFFFFu || !seen_kn.insert(kn_idx).second) {
                continue;
            }
            uint8_t ft_idx = 0;
            const auto it = attempts_.find(kn_idx);
            if (it != attempts_.end()) {
                if (it->second.next_from_type_idx >= kKnowledgeLearnFromTypeCount) {
                    continue;
                }
                if (now_ms >= it->second.last_ms && (now_ms - it->second.last_ms) < min_retry_ms) {
                    continue;
                }
                ft_idx = it->second.next_from_type_idx;
            }
            const uint8_t from_type = kKnowledgeLearnFromTypes[ft_idx];
            PlannedReadBatch* target_batch = nullptr;
            for (auto& b : batches) {
                if (b.from_type == from_type) {
                    target_batch = &b;
                    break;
                }
            }
            if (!target_batch) {
                batches.push_back(PlannedReadBatch{from_type, {}});
                target_batch = &batches.back();
            }
            target_batch->knowledge_idxs.push_back(kn_idx);
            ++selected_total;
        }
    }
    return batches;
}

void ReadDocScheduler::record_dispatched(const PlannedReadBatch& batch, uint64_t now_ms) {
    for (const uint16_t kn_idx : batch.knowledge_idxs) {
        if (kn_idx == 0xFFFFu) {
            continue;
        }
        auto& st = attempts_[kn_idx];
        st.last_ms = now_ms;
        st.dispatched_once = true;
        if (st.next_from_type_idx < kKnowledgeLearnFromTypeCount) {
            ++st.next_from_type_idx;
        }
    }
    // Bound map size defensively against extreme edge cases.
    if (attempts_.size() > 2048u) {
        attempts_.clear();
    }
}

void ReadDocScheduler::clear() {
    attempts_.clear();
}

void ReleasedCreatureTracker::note_mod_removed_item(uint16_t item_key, int64_t count, uint64_t now_ms) {
    if (!initialized_ || item_key == 0xFFFFu || count <= 0) {
        return;
    }
    auto& cred = mod_removed_credits_[item_key];
    if (cred.count > 0 && (now_ms < cred.timestamp_ms || (now_ms - cred.timestamp_ms) > kModCreditTtlMs)) {
        cred.count = 0;
    }
    cred.count += count;
    cred.timestamp_ms = now_ms;
}

void ReleasedCreatureTracker::observe_inventory(
    const std::unordered_map<uint16_t, int64_t>& bag_creature_counts, uint64_t now_ms) {
    if (!initialized_) {
        last_bag_counts_ = bag_creature_counts;
        mod_removed_credits_.clear();
        initialized_ = true;
        return;
    }
    for (const auto& kv : last_bag_counts_) {
        const uint16_t item_key = kv.first;
        const int64_t prev_count = kv.second;
        int64_t cur_count = 0;
        if (const auto it = bag_creature_counts.find(item_key); it != bag_creature_counts.end()) {
            cur_count = it->second;
        }
        if (cur_count < prev_count) {
            int64_t drop = prev_count - cur_count;
            if (auto cit = mod_removed_credits_.find(item_key); cit != mod_removed_credits_.end()) {
                const bool expired = (now_ms < cit->second.timestamp_ms) ||
                                     ((now_ms - cit->second.timestamp_ms) > kModCreditTtlMs);
                if (expired) {
                    mod_removed_credits_.erase(cit);
                } else {
                    const int64_t credited = (cit->second.count < drop) ? cit->second.count : drop;
                    drop -= credited;
                    cit->second.count -= credited;
                    if (cit->second.count <= 0) {
                        mod_removed_credits_.erase(cit);
                    }
                }
            }
            if (drop > 0) {
                active_release_windows_[item_key] = now_ms;
            }
        }
    }
    last_bag_counts_ = bag_creature_counts;
}

bool ReleasedCreatureTracker::observe_and_check_critter(uint32_t actor_key, uint16_t push_item_key,
    float distance_meters, uint64_t now_ms) {
    if (actor_key == 0u) {
        return false;
    }
    if (auto pit = protected_actors_.find(actor_key); pit != protected_actors_.end()) {
        pit->second = now_ms;
        return true;
    }
    bool newly_seen = false;
    auto sit = seen_actors_.find(actor_key);
    if (sit == seen_actors_.end()) {
        seen_actors_.emplace(actor_key, now_ms);
        newly_seen = true;
    }
    if (push_item_key != 0xFFFFu && distance_meters <= kReleaseRadiusMeters) {
        if (const auto wit = active_release_windows_.find(push_item_key); wit != active_release_windows_.end()) {
            const uint64_t win_start = wit->second;
            if (now_ms >= win_start && (now_ms - win_start) <= kReleaseWindowMs) {
                if (newly_seen || (sit != seen_actors_.end() && sit->second + 1500ULL >= win_start)) {
                    protected_actors_[actor_key] = now_ms;
                }
                return true;
            }
        }
    }
    return false;
}

void ReleasedCreatureTracker::prune(uint64_t now_ms) {
    for (auto it = mod_removed_credits_.begin(); it != mod_removed_credits_.end();) {
        if (now_ms < it->second.timestamp_ms || (now_ms - it->second.timestamp_ms) > kModCreditTtlMs) {
            it = mod_removed_credits_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = active_release_windows_.begin(); it != active_release_windows_.end();) {
        if (now_ms < it->second || (now_ms - it->second) > kReleaseWindowMs) {
            it = active_release_windows_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = protected_actors_.begin(); it != protected_actors_.end();) {
        if (now_ms < it->second || (now_ms - it->second) > kProtectedAbsenceGraceMs) {
            it = protected_actors_.erase(it);
        } else {
            ++it;
        }
    }
    if (seen_actors_.size() > 2048u && active_release_windows_.empty()) {
        for (auto it = seen_actors_.begin(); it != seen_actors_.end();) {
            if (now_ms < it->second || (now_ms - it->second) > kProtectedAbsenceGraceMs) {
                it = seen_actors_.erase(it);
            } else {
                ++it;
            }
        }
        if (seen_actors_.size() > 4096u) {
            seen_actors_.clear();
        }
    }
}

void ReleasedCreatureTracker::clear() {
    initialized_ = false;
    last_bag_counts_.clear();
    mod_removed_credits_.clear();
    active_release_windows_.clear();
    seen_actors_.clear();
    protected_actors_.clear();
}

} // namespace nax
