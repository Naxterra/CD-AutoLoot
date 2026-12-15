#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nax {

inline constexpr const char* kAutoLootVersionA = "v1.9.1";
inline constexpr const wchar_t* kAutoLootVersionW = L"v1.9.1";

// Verified from ItemStaticInfo + 0x3A across all 8,379 items in CrimsonDesert.exe:
//   0=Common (4778), 1=Uncommon (1283), 2=Rare (897), 3=Epic (805), 4=Legendary (377), 5=Mythic (239).
constexpr uint8_t kMinRarityAll = 0;
constexpr uint8_t kMinRarityUncommon = 1;
constexpr uint8_t kMinRarityRare = 2;
constexpr uint8_t kMinRarityEpic = 3;
constexpr uint8_t kMinRarityLegendary = 4;
constexpr uint8_t kMinRarityMythic = 5;
constexpr uint8_t kMaxRarityValue = 5;

// Auto-Sell rarity threshold: items with rarity < threshold are sold.
//   0 = Keep All (Off)
//   1 = Sell < Uncommon (sell Common only; keep Uncommon+)
//   2 = Sell < Rare (sell Common & Uncommon; keep Rare+ / higher than Uncommon)
//   3 = Sell < Epic (sell Common..Rare; keep Epic+)
//   4 = Sell < Legendary (sell Common..Epic; keep Legendary+)
//   5 = Sell < Mythic (sell Common..Legendary; keep Mythic only)
//   6 = Sell All rarities (0..5)
//   0xFF = Inherit Default rule (valid for per-category overrides)
constexpr uint8_t kSellBelowOff = 0;
constexpr uint8_t kSellBelowUncommon = 1;
constexpr uint8_t kSellBelowRare = 2;
constexpr uint8_t kSellBelowEpic = 3;
constexpr uint8_t kSellBelowLegendary = 4;
constexpr uint8_t kSellBelowMythic = 5;
constexpr uint8_t kSellBelowAll = 6;
constexpr uint8_t kMaxSellBelowValue = 6;
constexpr uint8_t kSellRuleUseDefault = 0xFF;

enum class UiLanguage : uint8_t {
    English = 0,
    German = 1,
};

struct AutoLootConfig {
    bool enabled = true;
    float range_meters = 25.0f;
    uint32_t scan_interval_ms = 250;
    uint32_t actor_cooldown_ms = 1500;
    uint32_t max_loots_per_tick = 8;

    // 0.0 = auto-detect from engine default interaction radius (100.0 for cm, 1.0 for m).
    float units_per_meter = 0.0f;

    // Loot categories
    bool loot_dead_bodies = true;
    bool loot_ground_items = true;
    bool loot_furniture = true;
    bool loot_herbs = true;
    bool loot_ores_and_wood = true;
    // Opt-in (default OFF): extract unmined ore veins (/00_common/collect/mine/ pure Material cat-194 nodes) without mining.
    bool loot_unmined_ore_veins = false;
    // Opt-in (default OFF): only loot corpses/carcasses and dynamically dropped items (enemy/broken-object drops),
    // skipping static world-placed camp items, gatherables, and live critters.
    bool loot_dropped_items_only = false;
    bool loot_gatherables = true;
    bool loot_insects = true;
    bool loot_critters = true;
    bool loot_birds = true;
    bool loot_fish = true;

    // Auto-processing for collected inventory items (opt-in, default OFF)
    bool auto_butcher_birds = false;
    bool auto_open_loot_bags = false;
    bool auto_read_documents = false;

    // Rarity filter (0=All/Common, 1=Uncommon+, 2=Rare+, 3=Epic+, 4=Legendary+, 5=Mythic)
    uint8_t min_rarity = kMinRarityAll;

    // Safety filters
    bool stop_when_inventory_full = true;
    // Free inventory slots kept open when StopWhenInventoryFull=1 (0..20, default 2) so quest reward cutscenes never stall.
    uint32_t inventory_free_slot_reserve = 2u;
    // Opt-in (default OFF): clear and hide Crimson Desert's in-game ItemLog loot popup queue while playing.
    bool suppress_loot_notifications = false;
    // Keep 1 (default ON): exclude player-placed housing fish/insects/animals and prevent re-collecting creatures released from inventory.
    bool protect_released_creatures = true;
    // Keep 1 (default ON): automatically pause auto-looting when near player-owned housing objects.
    bool pause_near_player_housing = true;
    bool allow_stealing = false;
    bool require_pickup_interaction_for_gatherables = false;

    // Auto-Sell (anywhere, using the engine's merchant + territory reputation pricing)
    bool auto_sell_enabled = false;
    bool protect_tools_and_utility = true;
    bool protect_active_quest_items = true;
    bool protect_camp_donation_items = false;
    bool protect_romance_gift_items = true;
    bool keep_best_equipment_per_type = true;
    bool sell_learned_papers = false;
    uint32_t sell_interval_ms = 1000;
    uint32_t max_sells_per_tick = 4;
    uint8_t sell_default_below_rarity = kSellBelowOff;
    uint8_t sell_equipment_below_rarity = kSellRuleUseDefault;
    // Refinement/enhancement filter for Equipment (0 = Any / Off, 1..20 = only sell Equipment with refinement < N; keep +N and higher).
    uint8_t sell_equipment_below_refinement = 0u;
    uint8_t sell_edibles_below_rarity = kSellRuleUseDefault;
    uint8_t sell_materials_below_rarity = kSellRuleUseDefault;
    uint8_t sell_critters_below_rarity = kSellRuleUseDefault;
    uint8_t sell_fish_below_rarity = kSellRuleUseDefault;
    uint8_t sell_tools_below_rarity = kSellRuleUseDefault;
    // Sockets/Jewels (eItemType 0x4A) are all Common (rarity 0) in Crimson Desert, so default to Keep All (0)
    // instead of inheriting Default to prevent accidental liquidation when Default is raised.
    uint8_t sell_sockets_below_rarity = kSellBelowOff;
    // Housing & Furniture items (is_housing_only / HousingObjectInfo) are stored under eItemType::Material (0x1F)
    // with unsellable == 0, so separate them and default to Keep All (0) until the player opts to sell or donate them.
    uint8_t sell_housing_below_rarity = kSellBelowOff;
    uint8_t sell_junk_below_rarity = kSellRuleUseDefault;
    // Per-category Greymane Camp Donation routing (default false = Sell for Silver; true = Donate to Camp via Store_Camp_Storage, falling back to Silver if item has no camp currency).
    bool donate_equipment_to_camp = false;
    bool donate_edibles_to_camp = false;
    bool donate_materials_to_camp = false;
    bool donate_critters_to_camp = false;
    bool donate_fish_to_camp = false;
    bool donate_tools_to_camp = false;
    bool donate_sockets_to_camp = false;
    bool donate_housing_to_camp = false;
    bool donate_junk_to_camp = false;
    // Optional custom item_key exclusion list (sorted, deduplicated, up to 256 keys).
    std::vector<uint16_t> sell_exclude_item_keys;

    // Hotkeys (Win32 VK codes 0..0xFE; 0 disables a hotkey)
    uint32_t hotkey_menu = 0x2D;          // VK_INSERT
    uint32_t hotkey_toggle = 0x76;        // VK_F7
    uint32_t hotkey_instant_sweep = 0x77; // VK_F8
    uint32_t hotkey_cycle_range = 0x78;   // VK_F9
    uint32_t hotkey_dump_nearby = 0x79;   // VK_F10
    uint32_t hotkey_sell_now = 0x7A;      // VK_F11

    UiLanguage ui_language = UiLanguage::English;
    // Normalized lowercase language code ("en", "de", or external NaxAutoLoot_lang\<code>.ini stem such as "pt-br").
    // Empty means inherit from ui_language during clamp_config.
    std::string ui_language_code;
    bool audio_feedback = true;
    bool debug_logging = false;
};

// Parse INI text into an AutoLootConfig, clamping out-of-range values to safe bounds.
AutoLootConfig parse_config_text(std::string_view text);

// Serialize a cleanly commented INI file for first-run generation and menu persistence using the classic locale.
std::string build_default_config_ini(const AutoLootConfig& cfg = {});

// Clamp all numeric fields of cfg into safe operational bounds.
void clamp_config(AutoLootConfig& cfg) noexcept;

// Return a human-readable label for a rarity tier (0..5).
const char* rarity_label(uint8_t rarity) noexcept;

// Return a human-readable label for a sell-below-rarity rule (0..6 or kSellRuleUseDefault).
const char* sell_rule_label(uint8_t rule) noexcept;

// Return the canonical INI language code ("en" or "de") for a UI language.
const char* language_code(UiLanguage lang) noexcept;

// Return true if a Win32 virtual-key code is safe to bind as a user hotkey (excludes LMB, RMB, Esc, and bare modifiers).
bool is_bindable_hotkey_vk(uint32_t vk) noexcept;

// Parse a human-readable key name (e.g. "G", "F8", "Mouse4", "Insert", "None") or hex/decimal VK code into a VK code.
uint32_t parse_hotkey_name(std::string_view text, uint32_t fallback) noexcept;

// Format a Win32 VK code as a human-readable canonical INI name (e.g. "Insert", "F8", "G", "Mouse4", "None").
std::string hotkey_name(uint32_t vk);

// Format a Win32 VK code as a localized display label for the overlay menu (English or German).
std::wstring hotkey_wide_name(uint32_t vk, UiLanguage lang = UiLanguage::English);

enum class ConfigLoadStatus : uint8_t {
    Loaded = 0,
    Created = 1,
    Failed = 2,
};

// Load config from UTF-16 file path; creates the default INI only if the file does not exist.
ConfigLoadStatus load_or_create_config_file(const std::wstring& path, AutoLootConfig& out_cfg);

// Reload an existing INI file without ever creating or truncating it.
// Returns true and updates in_out_cfg only when the file opens cleanly and is non-empty.
bool reload_config_file(const std::wstring& path, AutoLootConfig& in_out_cfg);

// Atomically save config to UTF-16 file path via a sibling temporary file + MoveFileExW replace.
bool save_config_file(const std::wstring& path, const AutoLootConfig& cfg);

// Cycle through convenient range presets (10, 20, 35, 50, 100 meters).
float next_range_preset(float current_meters) noexcept;

} // namespace nax
