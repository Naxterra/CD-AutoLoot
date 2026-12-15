#pragma once

#include "config.h"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nax {

enum class LootActionKind : uint8_t {
    None = 0,
    DeadBody = 1,
    GroundItem = 2,
    Gatherable = 3,
    Critter = 4,
};

enum class GatherableSubKind : uint8_t {
    Other = 0,
    Herb = 1,
    OreOrWood = 2,
    Furniture = 3,
};

enum class AutoSellCategory : uint8_t {
    Protected = 0,
    Equipment = 1,
    Edibles = 2,
    Materials = 3,
    JunkValuables = 4,
    Sockets = 5,
    Critters = 6,
    Fish = 7,
    ToolsUtility = 8,
    Housing = 9,
};

enum class UseBoxKind : uint8_t {
    None = 0,
    Bird = 1,
    LootBag = 2,
};

struct SellCandidate {
    uint16_t slot_no = 0xFFFFu;
    uint16_t item_key = 0xFFFFu;
    int64_t count = 0;
    uint8_t item_type = 0xFFu;
    uint16_t category_idx = 0xFFFFu;
    uint8_t item_rarity = 0;
    // Live refinement / enchantment level (ItemData + 0x0A, uint16_t: 0 = unrefined, 1 = +1, etc.).
    uint16_t refinement_level = 0;
    bool locked = false;
    bool unsellable = false;
    bool has_sell_currency = false;
    bool is_camp_donatable = false;
    bool is_romance_gift = false;
    bool is_furniture = false;
    bool is_auto_open_loot_bag = false;
    bool static_info_resolved = false;
    // True when this item_key is required by an active in-journal quest (current or upcoming step).
    bool needed_by_active_quest = false;
    // True when this slot is the highest-quality unequipped item of its Equipment eItemType
    // and the player does not already have an equal-or-better item of that type equipped.
    bool is_best_of_equip_type = false;
    // True only when a non-stackable reusable tool (Shovel, Pickaxe, Axe, Sickle, Rod, Lantern, Torch, Binoculars)
    // has at least one kept copy of the same item_key in another Main Inventory slot (fail-closed default: false).
    bool is_duplicate_tool_copy = false;
    // True only when a readable Document/Recipe (Book 0x08, Paper 0x24, Recipe 0x30, QuestBook 0x2B, QuestPaper 0x2D,
    // or Document-category Quest 0x2A cat=202) has at least one valid knowledge link (from ItemStaticInfo + 0x1D0
    // _inspectDataList stride 0x68 + 0x1A, or ItemStaticInfo + 0x5E _knowledgeInfo) and every linked knowledge index
    // has level >= 1 in CommonKnowledgeActorComponent (+0x150) (fail-closed default: false).
    bool knowledge_learned = false;
    // Inventory bag type: 1 = Main Inventory (default), 4 = Key Items bag (only learned readable papers/books/recipes may sell).
    uint16_t bag_type = 1u;
};

struct InventoryCapacity {
    bool valid = false;
    uint16_t used_slots = 0;
    uint16_t max_slots = 0;

    bool is_full(uint32_t reserve_slots = 0u) const noexcept {
        return valid && max_slots > 0 && free_slots() <= reserve_slots;
    }

    uint32_t free_slots() const noexcept {
        if (!valid || max_slots == 0 || used_slots >= max_slots) {
            return 0u;
        }
        return static_cast<uint32_t>(max_slots - used_slots);
    }
};

struct LootCandidate {
    uint32_t actor_key = 0;
    uint16_t gimmick_key = 0;
    uint8_t actor_type = 0;
    uint8_t item_rarity = 0;
    bool has_known_rarity = false;
    float distance_units = 0.0f;
    bool is_self = false;
    bool has_unlooted_dead_drops = false;
    bool has_catchable_critter = false;
    // True when a catchable critter's pushToInventoryItemKey resolves to eItemType::Fish (0x10).
    bool is_fish_critter = false;
    // True when a catchable critter's pushToInventoryItemKey resolves to eItemType::Insect (0x1A).
    bool is_insect_critter = false;
    // True when a catchable critter's ItemStaticInfo eItemType was resolved (false triggers fail-safe skip when sub-toggles differ).
    bool has_known_critter_type = false;
    // True when a catchable critter is player-owned/housing-placed or was intentionally released from inventory.
    bool is_player_placed_or_released_critter = false;
    // True when a catchable critter's CharacterStaticInfo + 0x74 TribeInfo resolves to _isBird (+0x15) != 0.
    bool is_bird_critter = false;
    // True when TribeInfo was resolved for a catchable critter (false triggers fail-safe skip when LootBirds=0).
    bool has_known_bird_type = false;
    // True when a direct ground item or gatherable gimmick is a furniture/housing item
    // (ItemStaticInfo + 0x1F _isHousingOnly != 0 or GimmickStaticInfo + 0x2EC _housingObjectInfo != 0xFFFF).
    bool is_furniture_item = false;
    // Resolved gatherable drop category (Herbs/Plants cat 197, Ores/Stone/Wood cat 194 & branches 1341..1345, Furniture, or Other).
    GatherableSubKind gather_sub_kind = GatherableSubKind::Other;
    bool has_known_gather_sub_kind = false;
    // True only for verified zero-interaction unmined ore veins under /object/cd_gimmick/00_common/collect/mine/
    // whose drop2 entries are 100% Material (0x1F) in category 194 (47 nodes across all 15,596 GimmickStaticInfo rows).
    bool is_unmined_ore_vein = false;
    // True when a gimmick is a dynamically dropped item (detached enemy/broken-object drop with source holder != 0,
    // Discard ownership, dropped Silver/Money, or verified drop-pouch/projectile gimmick) rather than a static placed prop.
    bool is_dropped_item = false;
    bool gimmick_active = false;
    bool has_direct_item = false;
    bool has_gather_drops = false;
    bool has_pickup_interaction = false;
    bool has_steal_interaction = false;
    // True when the gimmick lists a thief-flagged pickup/collect variant (Gimmick_PickUp_Thief, Gimmick_Collect_Thief,
    // Gimmick_Collect_Mon). Ordinary ground items list these next to Gimmick_PickUp, so this is not a theft marker;
    // it only authorizes a ground-item pickup when AllowStealing=1 and no non-thief pickup exists.
    bool has_thief_pickup_interaction = false;
    // True when the gimmick instance's eOwnershipState is Possesion (0), Shop (1), or any non-Wild/Discard state.
    bool is_owned_by_others = false;
    // True when the gimmick is held, owned-attached, or parented to the local player (e.g. Examine Paper / equipped props).
    bool is_attached_to_player = false;
    // True when a direct ground item resolves to an internal non-lootable engine item type (e.g. 0x66 DockingPrefabSwitch
    // such as Abyss Floating Cores, Tokamak puzzle parts, or Troll Lake pillars that route into hidden internal bag_type=12)
    // or failed ItemStaticInfo lookup when item static tables are available.
    bool is_non_lootable_internal_item = false;
    // Must be true before looting a gimmick when AllowStealing is false (fail-closed theft safety).
    bool steal_check_completed = false;
};

// Verified at 0xB488BB / 0xB4DF95 / 0xC542B7 (game_client + 0x78 -> +0x32):
// 0x0D = normal in-world gameplay; values < 0x0D are modal UI phases (e.g. 8 = UIPhaseData_Inspect / Examine Paper)
// where Crimson Desert disables world interaction.
constexpr uint8_t kUiPhaseNormalGameplay = 0x0Du;
constexpr uint8_t kUiPhaseInspect = 0x08u;

bool should_pause_loot_for_ui_phase(uint8_t ui_phase) noexcept;
bool is_gimmick_attached_to_actor(uint32_t holder_actor_key, uint32_t owner_actor_key,
    uint32_t hier_parent_key, uint32_t hier_root_key, uint32_t self_actor_key,
    bool is_ammo_direct_item = false) noexcept;
bool is_server_gimmick_attached_to_actor(uint32_t server_parent_key_290, uint32_t server_attach_key_2cc,
    uint32_t srv_hier_parent_key, uint32_t self_actor_key,
    bool is_ammo_direct_item = false) noexcept;
// Call after checking that the gimmick is detached. A dead character may remain the source of a direct ground item.
bool is_server_parent_actor_safe_for_gimmick_drop(bool parent_found, uint8_t parent_actor_type,
    bool parent_confirmed_dead, LootActionKind kind) noexcept;
// Matches verified Crimson Desert InteractionInfo fields across all 532 interactions:
// returns true for non-thief (+0x09==0) Gimmick_PickUp* / Gimmick_Collect (+0x0B==1, +0x0D==1, +0x12==1)
// and +0x1A==11 (Gimmick_PickUp_NoAction / Ship_PickUp), excluding Gimmick_Catch barrels and Chest_Open.
bool is_pickup_or_collect_interaction(uint8_t thief_flag_09, uint8_t flag_0b,
    uint8_t flag_0d, uint8_t flag_12, uint8_t inter_type_1a) noexcept;
// Thief-flagged variant of the same pickup/collect shape (+0x09 != 0), e.g. Gimmick_PickUp_Thief (43),
// Gimmick_PickUp_Climb_Thief (44), Gimmick_PickUp_Swim_Thief (45), and Gimmick_Collect_Mon (53).
bool is_thief_pickup_or_collect_interaction(uint8_t thief_flag_09, uint8_t flag_0b,
    uint8_t flag_0d, uint8_t flag_12, uint8_t inter_type_1a) noexcept;
// True when a ground-item gimmick exposes a verified non-thief pickup/collect interaction, or a StealItem /
// thief-flagged pickup interaction while AllowStealing=1. Prevents looting non-pickupable world props, puzzle
// sockets, Abyss Floating Cores, housing stations, wagon docking parts, and live battle bombs that carry
// internal GimmickActorComponent + 0xC0 items. Gatherables always require a non-thief pickup/collect interaction.
bool is_gimmick_pickup_interaction_allowed(bool has_pickup_interaction, bool has_steal_or_thief_pickup_interaction,
    bool allow_stealing) noexcept;
// Verified across all 8,379 ItemStaticInfo entries in CrimsonDesert.exe:
// eItemType 0x66 (115 items: Item_gimmick_abysscore_0001/0002, Item_gimmick_attach_abyss_core_*,
// Item_gimmick_abyssruins_useartifact_01_attach_part, Item_puzzle_troll_lake_pillar_*,
// Item_gimmick_puzzle_antumbra_tokamak_*, etc.) are internal gimmick-attach/puzzle items that route
// into hidden internal bag_type=12 and must never be auto-looted.
constexpr uint8_t kItemTypeInternalGimmickAttach = 0x66u;
bool is_non_lootable_internal_item_type(uint8_t item_type) noexcept;
bool is_dropped_gimmick_prefab_or_key(std::string_view prefab_path, uint16_t gimmick_key) noexcept;
bool is_dropped_ground_item(uint32_t holder_actor_key, uint32_t hier_parent_key, uint32_t self_actor_key,
    bool holder_is_intact_world_actor, bool is_furniture_item, bool is_drop_pouch_gimmick,
    bool is_ammo_direct_item = false) noexcept;

#pragma pack(push, 1)
struct PickUpItemOnceTimerPayload {
    uint16_t opcode;          // 0x080E (TrocTrProcessPickUpItemOnceTimer)
    uint8_t channel;          // 0xFF
    uint8_t mode;             // 1
    uint32_t target_actor_key;
    uint16_t flags;           // 0x0101
    uint8_t pad;              // 0x00
    uint16_t extra;           // 0x00FF
};

// Verified 8-byte wire layout of opcode 0x0804 (TrocTrPushCharacterToInventoryOnceTimer at 0x308ABC0 / 0x2F8C388).
struct PushCharOnceTimerPayload {
    uint16_t opcode;          // 0x0804 (TrocTrPushCharacterToInventoryOnceTimer)
    uint8_t channel;          // 0xFF
    uint32_t target_actor_key;
    uint8_t add_reason;       // 0x03 (verified at 0x2ECC48A)
};

// 13-byte payload matching the real 0x080E handler's min/max payload size, executed by NaxServerLootHandler
// directly on the player's BlackSpace Server worker shard.
struct NaxServerLootPayload {
    uint32_t magic;           // 0x4E41584C ('NAXL')
    uint32_t target_actor_key;
    uint16_t gimmick_key;
    uint8_t action_kind;      // LootActionKind
    uint8_t flags;
    uint8_t reserved;
};

// 13-byte payload dispatched on the same server timer queue to sell one Main Inventory slot
// on the player's BlackSpace Server worker shard using authentic merchant + reputation pricing.
struct NaxServerSellPayload {
    uint32_t magic;              // 0x4E415853 ('NAXS')
    uint16_t slot_no;
    uint16_t item_key;
    uint8_t flags;
    uint32_t expected_count_low; // Lower 32 bits of expected stack count for TOCTOU guard
};

// 13-byte payload dispatched on the same server timer queue to butcher a collected bird or open
// a lootable satchel/bag/pack via ServerInventoryActorComponent::useRandomBox on the server shard.
struct NaxServerUseBoxPayload {
    uint32_t magic;              // 0x4E415855 ('NAXU')
    uint16_t slot_no;
    uint16_t item_key;
    uint32_t item_use_idx;       // ItemUseInfo index pointing to ItemUseData_RandomBox (type == 2)
    uint8_t flags;
};
#pragma pack(pop)

constexpr uint32_t kNaxServerLootMagic = 0x4E41584Cu;
constexpr uint32_t kNaxServerSellMagic = 0x4E415853u;
constexpr uint32_t kNaxServerUseBoxMagic = 0x4E415855u;
constexpr uint8_t kServerLootFlagAllowStealing = 0x01u;
constexpr uint8_t kServerLootFlagAllowUnminedOreVein = 0x02u;
constexpr uint8_t kServerLootFlagProtectReleasedCreatures = 0x04u;
constexpr uint8_t kServerSellFlagProtectTools = 0x01u;
constexpr uint8_t kServerSellFlagSellLearnedPapers = 0x02u;
constexpr uint8_t kServerSellFlagProtectCampDonation = 0x04u;
constexpr uint8_t kServerSellFlagProtectLootBags = 0x08u;
constexpr uint8_t kServerSellFlagDonateToCamp = 0x10u;
constexpr uint8_t kServerSellFlagProtectRomanceGifts = 0x20u;
constexpr uint8_t kServerSellFlagKeyItemsBag = 0x40u;
constexpr uint16_t kSellBagTypeMainInventory = 1u;
constexpr uint16_t kSellBagTypeKeyItems = 4u;
// Maximum reserve stack kept for stackable direct romance gifts when ProtectRomanceGiftItems=1;
// any overflow above 100 (1 visual UI stack) is sold or donated so items like Feather never bloat multiple slots.
constexpr int64_t kRomanceGiftReserveCount = 100;
constexpr uint8_t kServerUseBoxFlagOpenAll = 0x01u;
constexpr uint8_t kServerUseBoxFlagIsBird = 0x02u;
constexpr uint8_t kServerUseBoxFlagIsLootBag = 0x04u;

static_assert(sizeof(PickUpItemOnceTimerPayload) == 13, "TrocTrProcessPickUpItemOnceTimer payload must be 13 bytes");
static_assert(sizeof(PushCharOnceTimerPayload) == 8, "TrocTrPushCharacterToInventoryOnceTimer payload must be 8 bytes");
static_assert(sizeof(NaxServerLootPayload) == 13, "NaxServerLootPayload must match 13-byte server timer task payload");
static_assert(sizeof(NaxServerSellPayload) == 13, "NaxServerSellPayload must match 13-byte server timer task payload");
static_assert(sizeof(NaxServerUseBoxPayload) == 13, "NaxServerUseBoxPayload must match 13-byte server timer task payload");

PickUpItemOnceTimerPayload make_pickup_timer_payload(uint32_t target_actor_key, uint8_t mode = 1) noexcept;
PushCharOnceTimerPayload make_push_char_timer_payload(uint32_t target_actor_key, uint8_t add_reason = 3) noexcept;
NaxServerLootPayload make_server_loot_payload(uint32_t target_actor_key, LootActionKind kind, uint16_t gimmick_key = 0,
    uint8_t flags = 0) noexcept;
NaxServerSellPayload make_server_sell_payload(uint16_t slot_no, uint16_t item_key, uint32_t expected_count_low = 0,
    uint8_t flags = 0) noexcept;
NaxServerUseBoxPayload make_server_use_box_payload(uint16_t slot_no, uint16_t item_key, uint32_t item_use_idx,
    uint8_t flags = 0) noexcept;

// Verified across all 223 catchable CharacterStaticInfo entries in CrimsonDesert.exe:
// all 96 live swimming fish & aquatic fishing creatures resolve to eItemType::Fish (0x10).
constexpr uint8_t kItemTypeAmmo = 0x00u;
constexpr uint8_t kItemTypeAmphibian = 0x01u;
constexpr uint8_t kItemTypeAnimal = 0x02u;
constexpr uint8_t kItemTypeFish = 0x10u;
constexpr uint8_t kItemTypeInsect = 0x1Au;
constexpr uint8_t kItemTypeMaterial = 0x1Fu;
constexpr uint8_t kItemTypePackage = 0x23u;
constexpr uint16_t kItemCategoryArrows = 53u;
constexpr uint16_t kItemCategoryConsumables = 151u;
constexpr uint16_t kItemCategoryMaterials = 192u;
constexpr uint16_t kItemCategoryOresAndWood = 194u;
constexpr uint16_t kItemCategoryHerbsAndPlants = 197u;
constexpr uint16_t kItemCategoryGoldBar = 338u;
constexpr uint16_t kItemIdxBranchFirst = 1341u;
constexpr uint16_t kItemIdxBranchLast = 1345u;
constexpr uint32_t kInvalidItemUseIdx = 0xFFFFFFFFu;
constexpr uint8_t kItemUseDataTypeRandomBox = 2u;

// Verified across all 8,379 ItemStaticInfo sell-currency lists (+0x198, stride 0x18, +0x00 currency_item_idx):
//   2086 = Money_Camp_Money (1,387 items)
//   2087 = Money_Camp_Food (630 items)
//   2088 = Money_Camp_Wood (5 items)
//   2089 = Money_Camp_Stone (27 items)
//   2090 = Money_Camp_Weapon (2,949 items)
constexpr uint16_t kCurrencyCampMoney = 2086u;
constexpr uint16_t kCurrencyCampFood = 2087u;
constexpr uint16_t kCurrencyCampWood = 2088u;
constexpr uint16_t kCurrencyCampStone = 2089u;
constexpr uint16_t kCurrencyCampWeapon = 2090u;

bool is_camp_donation_currency_idx(uint16_t currency_idx) noexcept;
bool is_auto_open_loot_bag_item(uint8_t item_type, uint16_t category_idx, bool has_single_rb, bool has_all_rb) noexcept;

// Verified in CrimsonDesert.exe (0x19C06ED serializer, 0x253D435 visibility check, and live caught insects):
// after TrocTrPushCharacterToInventoryOnceTimer (0x2F8A9E0 -> 0x2F85DC0) catches a critter, the pooled actor
// transitions to a hidden/respawn-wait AI state with CommonStatusActorComponent + 0x260 bit 1 (0x02) and
// ClientCharacterControlActorComponent + 0x98 bit 19 (0x80000) set while combat-death (+0x293) remains 0.
constexpr uint64_t kStatusFlagHiddenOrDespawned = 0x02ULL;
constexpr uint32_t kCharCtrlFlagHiddenOrCaught = 0x00080000u;

// Verified from eItemType table at RVA 0x5F903F0 (file offset 0x5F8F7F0) and live Document tab inspection:
//   0x08 = Book, 0x24 = Paper, 0x2A = Quest (only when _categoryInfo == 202 Document), 0x2B = QuestBook,
//   0x2D = QuestPaper, 0x30 = Recipe. QuestKey (0x2C), QuestScroll (0x2E), Permit (0x25), TreasureMap (0x3F),
//   and non-Document Quest items (0x2A with _categoryInfo != 202) remain permanently blocked.
constexpr uint8_t kItemTypeBook = 0x08u;
constexpr uint8_t kItemTypePaper = 0x24u;
constexpr uint8_t kItemTypeQuest = 0x2Au;
constexpr uint8_t kItemTypeQuestBook = 0x2Bu;
constexpr uint8_t kItemTypeQuestPaper = 0x2Du;
constexpr uint8_t kItemTypeRecipe = 0x30u;
constexpr uint16_t kItemCategoryDocument = 202u;

bool is_fish_item_type(uint8_t item_type) noexcept;
bool is_insect_item_type(uint8_t item_type) noexcept;
bool is_catchable_creature_item_type(uint8_t item_type) noexcept;
bool is_critter_owned_by_player(uint32_t status_owner_key_320, uint32_t hier_parent_key,
    uint32_t hier_root_key, uint32_t self_actor_key) noexcept;
bool is_player_owned_housing_gimmick(bool is_housing_gimmick, uint32_t owner_actor_key,
    uint32_t self_actor_key) noexcept;
bool is_quest_typed_readable_item_type(uint8_t item_type) noexcept;
bool is_readable_knowledge_item_type(uint8_t item_type, uint16_t category_idx) noexcept;
bool append_unique_knowledge_index(uint16_t kn_idx, uint16_t* out_idxs, uint8_t& out_count,
    uint8_t max_count, bool& out_overflow) noexcept;
bool is_server_sell_category_allowed(uint8_t item_type, uint16_t category_idx, bool has_knowledge_link,
    bool sell_learned_papers, bool knowledge_confirmed_learned) noexcept;
bool is_furniture_item(bool is_housing_only, uint16_t housing_object_info_idx) noexcept;
bool is_unmined_ore_vein_prefab_path(std::string_view prefab_path) noexcept;
GatherableSubKind classify_gatherable_item_category(uint16_t item_category_idx, uint16_t item_idx,
    bool is_furniture) noexcept;
bool is_critter_alive_and_catchable(uint8_t is_dead_flag, uint64_t status_flags, uint32_t char_ctrl_flags) noexcept;
// Matches WantedActorComponent::canTriggerCrime (0x298AB53..0x298AB7A) + 0x19BDB10 on CommonStatusActorComponent + 0x308:
// returns true when a live critter/fish/animal is owned by another actor (+0x320), flagged owned (+0x324),
// or belongs to an owning faction list (+0x318 count > 0), which triggers Crime: Theft when caught via 0x0804.
bool is_critter_owned_by_others(uint32_t status_owner_key_320, uint8_t status_owned_flag_324,
    uint32_t status_faction_count_318, uint32_t target_actor_key, uint32_t self_actor_key) noexcept;
// Matches ServerLootDropActorComponent::lootDrop (0x2FD2057..0x2FD207C): accepts actor types 1, 3, 4, 5, 6, 8, 9 (rejects 7=Gimmick).
bool is_dead_body_actor_type(uint8_t actor_type) noexcept;
// Fallback raw CommonLootDropActorComponent drop check matching 0x2FD5A36 (+0x58/+0x60 stride 0x40)
// and 0x2FD5AF3 / 0x2458950 (+0x48/+0x50 LootDropSubItemData stride 0x18, valid even when +0x6C == 0).
struct RawDeadSubItemEntry {
    uint32_t mode_flags = 0;
    uint16_t item_key = 0xFFFFu;
    int64_t item_count = 0;
};
bool has_raw_dead_body_drops(uint8_t is_rolled, const uint32_t* primary_mode_flags, uint32_t primary_count,
    const RawDeadSubItemEntry* sub_items, uint32_t sub_count) noexcept;

// Pure Auto-Sell item categorization, tool/utility protection, single-copy tool deduplication,
// best-equipment guardrail, and rule evaluation.
bool is_always_protected_utility_consumable(uint8_t item_type) noexcept;
bool is_deduplicable_tool_item(uint8_t item_type, uint16_t item_key) noexcept;
bool is_tool_or_utility_item(uint8_t item_type, uint16_t item_key) noexcept;
// Server-side guard helper: returns true when a server sell is allowed under ProtectToolsAndUtility
// (always blocks stackable utility consumables; allows non-stackable tools only when another Main Inventory
// slot carries the same item_key with positive count so the last copy can never be sold).
bool is_server_tool_sell_allowed(uint8_t item_type, uint16_t item_key, bool protect_tools, bool has_other_bag_copy) noexcept;
bool is_item_key_excluded_from_sell(uint16_t item_key, const AutoLootConfig& cfg) noexcept;
AutoSellCategory classify_item_sell_category(uint8_t item_type, uint16_t category_idx = 0xFFFFu, bool is_furniture = false) noexcept;
uint8_t resolve_sell_threshold(AutoSellCategory cat, const AutoLootConfig& cfg) noexcept;
bool should_donate_category_to_camp(AutoSellCategory cat, const AutoLootConfig& cfg) noexcept;
void mark_duplicate_tools_sellable(std::vector<SellCandidate>& items);
void mark_best_equipment_per_type_protected(
    std::vector<SellCandidate>& items,
    const std::unordered_map<uint8_t, uint8_t>& equipped_best_rarity_by_type) noexcept;
bool should_auto_sell_item(const SellCandidate& item, const AutoLootConfig& cfg) noexcept;

bool is_within_proximity_quest_area(
    float player_x, float player_y, float player_z,
    float anchor_x, float anchor_y, float anchor_z, float anchor_radius_m,
    float min_radius_m = 50.0f, float max_radius_m = 150.0f) noexcept;

struct ProximityQuestAnchor {
    uint32_t mission_key = 0;
    uint32_t parent_key = 0;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float radius_m = 0.0f;
    std::vector<uint16_t> required_items;
};

// Pure active-quest ConditionInfoManager / DropSetInfoManager / equipped-gimmick helpers
// verified across all 9,315 ConditionInfoManager and 17,192 DropSetInfoManager entries in CrimsonDesert.exe.
enum class ConditionNodeKind : uint8_t {
    Unknown = 0,
    BinaryLogic = 1,
    UnaryLogic = 2,
    GameEventParam = 3,
    CheckHaveItem = 4,
    CheckEquipItem = 5,
    BranchItem = 6,
    CampDonatedItem = 7,
};

constexpr uint16_t kCondTypeGameEventParam = 0x0120u;
constexpr uint16_t kCondTypeCheckHaveItem = 0x0027u;
constexpr uint16_t kCondTypeCheckEquipItem = 0x000Bu;
constexpr uint16_t kCondTypeCampDonatedItem = 0x0172u;
constexpr uint16_t kGepParamItemKey = 0x0600u;
constexpr uint16_t kGepParamResultItemKey = 0x064Du;
constexpr uint8_t kMissionEventCraftResult = 0x06u;
constexpr uint8_t kMissionEventRefineItem = 0x5Du;
constexpr uint8_t kMultiChangeKindCraft = 1u;
constexpr uint8_t kMultiChangeKindRefine = 3u;

ConditionNodeKind classify_condition_rtti_name(const char* rtti_name) noexcept;
ConditionNodeKind classify_condition_type_name(const char* type_name) noexcept;
bool extract_condition_leaf_item_idx(
    ConditionNodeKind kind,
    uint16_t type_id,
    uint16_t gep_param_kind,
    uint32_t gep_item_key,
    uint16_t raw_item_idx,
    uint32_t item_count,
    const std::unordered_map<uint32_t, uint16_t>& item_key_to_idx,
    uint16_t& out_item_idx) noexcept;
bool extract_dropset_item_idx(
    uint8_t drop_kind,
    uint16_t raw_item_idx,
    uint32_t raw_item_key,
    uint32_t item_count,
    const std::unordered_map<uint32_t, uint16_t>& item_key_to_idx,
    uint16_t& out_item_idx) noexcept;
void record_multichange_recipe_materials(
    uint8_t recipe_kind,
    const uint16_t* result_item_idxs,
    uint32_t result_count,
    const uint16_t* material_item_idxs,
    uint32_t material_count,
    uint32_t item_count,
    std::unordered_map<uint16_t, std::vector<uint16_t>>& craft_mats_by_result,
    std::unordered_map<uint16_t, std::vector<uint16_t>>& refine_mats_by_target);
bool is_equipped_gimmick_attached_to_player(
    uint32_t holder_actor_key,
    uint32_t hier_parent_key,
    uint32_t self_actor_key) noexcept;

// Compute effective per-tick dispatch cap respecting StopWhenInventoryFull, available free slots,
// and currently unconfirmed in-flight server loot dispatches.
// Returns 0 when inventory is full (or all free slots are already reserved by in-flight dispatches).
uint32_t compute_effective_loot_budget(const AutoLootConfig& cfg, const InventoryCapacity& inv,
    uint32_t in_flight_dispatches = 0) noexcept;

// Pure classifier for a single nearby actor against config & range.
LootActionKind classify_candidate(const LootCandidate& cand, const AutoLootConfig& cfg, float max_distance_units) noexcept;

// Resolve effective world units per meter from config and engine default search radius.
float resolve_units_per_meter(const AutoLootConfig& cfg, float engine_default_radius) noexcept;

class LootScheduler {
public:
    struct PlannedAction {
        uint32_t actor_key = 0;
        uint16_t gimmick_key = 0;
        LootActionKind kind = LootActionKind::None;
    };

    // Select up to cfg.max_loots_per_tick candidates honoring cooldowns, deduplication, range, rarity, and safety filters.
    std::vector<PlannedAction> select_actions(
        const std::vector<LootCandidate>& candidates,
        const AutoLootConfig& cfg,
        float max_distance_units,
        uint64_t now_ms);

    void record_dispatched(uint32_t actor_key, uint64_t now_ms);
    void record_critter_caught(uint32_t actor_key, uint64_t now_ms);
    void record_backoff(uint32_t actor_key, uint64_t now_ms, uint32_t backoff_ms);
    void prune_expired(uint64_t now_ms, uint32_t cooldown_ms);
    void clear();

private:
    static constexpr uint64_t kCritterRespawnGraceMs = 15000ULL;

    struct CooldownEntry {
        uint64_t last_ms = 0;
        uint32_t min_cooldown_ms = 0;
    };

    std::unordered_map<uint32_t, CooldownEntry> last_attempt_;
    // Tracks actor keys of already-caught live critters/birds/fish mapped to the last timestamp
    // they were observed continuously alive and visible. Prevents infinite re-catch loops when
    // TrocTrPushCharacterToInventoryOnceTimer does not despawn or set status bit 0x02 on an actor.
    std::unordered_map<uint32_t, uint64_t> caught_critters_;
};

class SellScheduler {
public:
    struct PlannedSell {
        uint16_t slot_no = 0xFFFFu;
        uint16_t item_key = 0xFFFFu;
        int64_t count = 0;
        AutoSellCategory category = AutoSellCategory::Protected;
        bool donate_to_camp = false;
        uint16_t bag_type = kSellBagTypeMainInventory;
    };

    std::vector<PlannedSell> select_sells(
        const std::vector<SellCandidate>& items,
        const AutoLootConfig& cfg,
        uint64_t now_ms,
        uint32_t min_retry_ms = 2000u);

    void record_dispatched(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint16_t bag_type = kSellBagTypeMainInventory);
    void record_backoff(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint32_t backoff_ms, uint16_t bag_type = kSellBagTypeMainInventory);
    void prune_expired(uint64_t now_ms, uint32_t base_cooldown_ms = 2000u);
    void clear();

private:
    static uint64_t make_key(uint16_t bag_type, uint16_t slot_no, uint16_t item_key) noexcept;

    struct CooldownEntry {
        uint64_t last_ms = 0;
        uint32_t min_cooldown_ms = 0;
    };

    std::unordered_map<uint64_t, CooldownEntry> last_attempt_;
};

struct UseBoxCandidate {
    uint16_t slot_no = 0xFFFFu;
    uint16_t item_key = 0xFFFFu;
    int64_t count = 0;
    uint8_t item_type = 0xFFu;
    uint16_t category_idx = 0xFFFFu;
    bool locked = false;
    bool static_info_resolved = false;
    bool needed_by_active_quest = false;
    bool is_bird_item = false;
    uint32_t rb_use_single_idx = kInvalidItemUseIdx;
    uint32_t rb_use_all_idx = kInvalidItemUseIdx;
};

UseBoxKind classify_use_box_candidate(
    const UseBoxCandidate& item,
    const AutoLootConfig& cfg,
    uint32_t& out_use_idx,
    bool& out_open_all) noexcept;

class UseBoxScheduler {
public:
    struct PlannedUseBox {
        uint16_t slot_no = 0xFFFFu;
        uint16_t item_key = 0xFFFFu;
        int64_t count = 0;
        uint32_t item_use_idx = kInvalidItemUseIdx;
        bool open_all = false;
        UseBoxKind kind = UseBoxKind::None;
    };

    std::vector<PlannedUseBox> select_uses(
        const std::vector<UseBoxCandidate>& items,
        const AutoLootConfig& cfg,
        uint64_t now_ms,
        uint32_t max_uses_per_tick = 4u,
        uint32_t min_retry_ms = 2000u);

    void record_dispatched(uint16_t slot_no, uint16_t item_key, uint64_t now_ms);
    void record_backoff(uint16_t slot_no, uint16_t item_key, uint64_t now_ms, uint32_t backoff_ms);
    void prune_expired(uint64_t now_ms, uint32_t base_cooldown_ms = 2000u);
    void clear();

private:
    static uint64_t make_key(uint16_t slot_no, uint16_t item_key) noexcept;

    struct CooldownEntry {
        uint64_t last_ms = 0;
        uint32_t min_cooldown_ms = 0;
    };

    std::unordered_map<uint64_t, CooldownEntry> last_attempt_;
};

// Validates a TrocTr server timer handler vtable before cloning (0x080E) or
// resolving the handler object for an AOB-verified engine timer callback (0x0804).
// Under /GR- (no RTTI, Crimson Desert 1.0.0.3999+), consecutive TrocTr handler vtables
// are packed back-to-back in .bss with no RTTI locator between them, so vtable[-1] is
// the previous handler's slot 2 (which a third-party ASI mod such as AbyssFortune may
// hook to point outside CrimsonDesert.exe). Accept in-module vtables whenever slot 2
// is non-null (and slot0/slot1 is in-code when code bounds are provided), and accept
// external heap-cloned vtables whenever slot 2 is non-null and slot0 or slot1 points
// into the game's code section.
bool is_valid_server_timer_handler_vtable(
    uintptr_t vtable_va,
    uintptr_t rtti_col_va,
    uintptr_t slot2_va,
    size_t required_slots,
    uintptr_t module_base,
    uint32_t image_size,
    uintptr_t slot0_va = 0,
    uintptr_t slot1_va = 0,
    uintptr_t code_base = 0,
    size_t code_size = 0) noexcept;

struct NearbyLoveInterestGift {
    uint16_t item_idx = 0xFFFFu;
    uint16_t group_idx = 0xFFFFu;
    bool is_group = false;
    int64_t reward_affinity = 0;
    int64_t reward_friendly = 0;
    uint32_t owned_count = 0;
    std::string item_name;
};

struct NearbyLoveInterestGuide {
    bool found = false;
    uint16_t char_idx = 0xFFFFu;
    float distance_meters = 0.0f;
    std::string npc_name;
    std::vector<NearbyLoveInterestGift> gifts;
};

// Formats a raw ItemGroupInfo internal identifier (for example "ItemGroup_FlowerPot") into a clean UI label
// such as "Any FlowerPot (42)".
std::string format_gift_group_label(std::string_view raw_group_name, uint32_t member_count);

// Sorts gifts by highest reward_affinity, then highest reward_friendly, then direct items before groups,
// deduplicating direct items by item_idx and collapsed groups by group_idx, capped at max_entries.
void sort_and_dedup_love_interest_gifts(std::vector<NearbyLoveInterestGift>& gifts, size_t max_entries = 10u);

// Pure Auto-Read Documents (Books, Papers, Notes, Recipes) candidate filter and retry/batch scheduler.
// Verified eKnowledgeFromType values passed to ClientKnowledgeActorComponent::requestLearnKnowledgeList (0x00B75D80):
//   0x0D (item +0x5E), 0x15 (inventory scan), 0x09 / 0x0F / 0x1B (inspect/interaction), 0x00 (default).
inline constexpr uint8_t kKnowledgeLearnFromTypes[6] = {0x0Du, 0x15u, 0x09u, 0x0Fu, 0x1Bu, 0x00u};
inline constexpr size_t kKnowledgeLearnFromTypeCount = 6u;

struct ReadDocCandidate {
    uint16_t slot_no = 0xFFFFu;
    uint16_t item_key = 0xFFFFu;
    int64_t count = 0;
    uint8_t item_type = 0;
    uint16_t category_idx = 0xFFFFu;
    std::vector<uint16_t> unlearned_knowledge_idxs;
};

bool should_auto_read_document(const ReadDocCandidate& doc, const AutoLootConfig& cfg) noexcept;

struct PlannedReadBatch {
    uint8_t from_type = 0x0Du;
    std::vector<uint16_t> knowledge_idxs;
};

class ReadDocScheduler {
public:
    // Count previously dispatched knowledge indices verified as learned (level >= 1) by is_learned(kn_idx)
    // and remove them from pending retry tracking. Unlearned entries whose items left inventory are NOT counted.
    template <typename Pred>
    uint32_t reconcile_confirmed_if(Pred&& is_learned) {
        uint32_t confirmed = 0;
        for (auto it = attempts_.begin(); it != attempts_.end();) {
            if (it->second.dispatched_once && is_learned(it->first)) {
                ++confirmed;
                it = attempts_.erase(it);
            } else {
                ++it;
            }
        }
        return confirmed;
    }

    // Select up to max_knowledge_per_tick unlearned knowledge indices from eligible documents,
    // grouped by their next eKnowledgeFromType attempt, respecting min_retry_ms and stopping after all
    // kKnowledgeLearnFromTypeCount candidates have been attempted without success.
    std::vector<PlannedReadBatch> select_batches(
        const std::vector<ReadDocCandidate>& docs,
        const AutoLootConfig& cfg,
        uint64_t now_ms,
        uint32_t max_knowledge_per_tick = 8u,
        uint32_t min_retry_ms = 1500u);

    // Record that a batch of knowledge indices was dispatched at now_ms.
    void record_dispatched(const PlannedReadBatch& batch, uint64_t now_ms);

    void clear();

private:
    struct AttemptState {
        uint64_t last_ms = 0;
        uint8_t next_from_type_idx = 0;
        bool dispatched_once = false;
    };

    std::unordered_map<uint16_t, AttemptState> attempts_;
};

// Tracks catchable creature items (insects, fish, amphibians, animals) manually released or placed
// from the player's Main Inventory so Auto-Loot never immediately scoops them back up.
class ReleasedCreatureTracker {
public:
    static constexpr uint64_t kReleaseWindowMs = 12000ULL;
    static constexpr uint64_t kModCreditTtlMs = 10000ULL;
    static constexpr uint64_t kProtectedAbsenceGraceMs = 60000ULL;
    static constexpr float kReleaseRadiusMeters = 18.0f;

    // Record a creature item removal performed by Nax-AutoLoot itself (Auto-Sell / Auto-Butcher)
    // so mod-driven inventory decreases never falsely trigger release protection.
    // Ignored until observe_inventory() has initialized, and automatically expires after kModCreditTtlMs.
    void note_mod_removed_item(uint16_t item_key, int64_t count, uint64_t now_ms);

    // Compare current Main Inventory creature item counts against the previous snapshot and open
    // a release protection window for any creature item_key whose count dropped due to player action.
    void observe_inventory(const std::unordered_map<uint16_t, int64_t>& bag_creature_counts, uint64_t now_ms);

    // Observe a live catchable creature in proximity and return true if it should be protected
    // (already marked released, or newly spawned near the player during an active release window).
    bool observe_and_check_critter(uint32_t actor_key, uint16_t push_item_key,
        float distance_meters, uint64_t now_ms);

    void prune(uint64_t now_ms);
    void clear();

private:
    struct ModCredit {
        int64_t count = 0;
        uint64_t timestamp_ms = 0;
    };

    bool initialized_ = false;
    std::unordered_map<uint16_t, int64_t> last_bag_counts_;
    std::unordered_map<uint16_t, ModCredit> mod_removed_credits_;
    // item_key -> timestamp when player manually decreased this creature item in Main Inventory.
    std::unordered_map<uint16_t, uint64_t> active_release_windows_;
    // actor_key -> first timestamp seen alive (used to distinguish newly released actors from pre-existing wild ones).
    std::unordered_map<uint32_t, uint64_t> seen_actors_;
    // actor_key -> last timestamp seen alive (protected from auto-catch while alive in the world).
    std::unordered_map<uint32_t, uint64_t> protected_actors_;
};

} // namespace nax
