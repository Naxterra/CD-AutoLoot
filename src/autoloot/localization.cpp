#include "localization.h"

#include "config.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <sstream>

namespace nax {

namespace {

constexpr size_t kMaxLangCodeLen = 32;
constexpr size_t kMaxBadgeLen = 5;
constexpr size_t kMaxValueChars = 512;
constexpr DWORD kMaxLangFileBytes = 256u * 1024u;

bool is_ascii_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

std::string trim_ascii(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && is_ascii_space(sv[start])) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && is_ascii_space(sv[end - 1])) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

std::wstring utf8_to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    int len = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    DWORD flags = MB_ERR_INVALID_CHARS;
    if (len <= 0) {
        // Retry without strict invalid-char rejection so a stray byte does not drop the whole line.
        flags = 0;
        len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    }
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, flags, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    if (written <= 0) {
        return {};
    }
    if (out.size() > kMaxValueChars) {
        out.resize(kMaxValueChars);
    }
    return out;
}

std::string wide_to_utf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    if (written <= 0) {
        return {};
    }
    return out;
}

std::wstring make_badge_from_code(std::string_view code) {
    std::wstring badge;
    badge.reserve(std::min(code.size(), kMaxBadgeLen));
    for (char c : code) {
        if (badge.size() >= kMaxBadgeLen) {
            break;
        }
        badge.push_back(static_cast<wchar_t>(std::toupper(static_cast<unsigned char>(c))));
    }
    if (badge.empty()) {
        return L"EN";
    }
    return badge;
}

std::wstring sanitize_badge(std::wstring_view raw, std::string_view fallback_code) {
    std::wstring cleaned;
    cleaned.reserve(kMaxBadgeLen);
    for (wchar_t ch : raw) {
        if (std::iswspace(ch) || ch < 0x20) {
            continue;
        }
        cleaned.push_back(static_cast<wchar_t>(std::towupper(ch)));
        if (cleaned.size() >= kMaxBadgeLen) {
            break;
        }
    }
    return cleaned.empty() ? make_badge_from_code(fallback_code) : cleaned;
}

struct KeyBinding {
    const char* section;
    const char* key;
    const char* comment; // Optional translator note emitted above the key in the template.
    std::wstring& (*accessor)(UiStrings&) noexcept;
};

#define NAX_STR_FIELD(field) [](UiStrings& s) noexcept -> std::wstring& { return s.field; }
#define NAX_ARR_FIELD(field, idx) [](UiStrings& s) noexcept -> std::wstring& { return s.field[idx]; }

constexpr KeyBinding kUiKeyBindings[] = {
    // [Header]
    {"Header", "HeaderHint", "Placeholders: {key}", NAX_STR_FIELD(header_hint)},
    {"Header", "BagFullFmt", "Placeholders: {used}, {max}", NAX_STR_FIELD(bag_full_fmt)},
    {"Header", "BagFmt", "Placeholders: {used}, {max}", NAX_STR_FIELD(bag_fmt)},
    {"Header", "BagHousing", nullptr, NAX_STR_FIELD(bag_housing)},
    {"Header", "WorldIdle", nullptr, NAX_STR_FIELD(world_idle)},
    {"Header", "TabLootOn", nullptr, NAX_STR_FIELD(tab_loot_on)},
    {"Header", "TabLootOff", nullptr, NAX_STR_FIELD(tab_loot_off)},
    {"Header", "TabSellOn", nullptr, NAX_STR_FIELD(tab_sell_on)},
    {"Header", "TabSellOff", nullptr, NAX_STR_FIELD(tab_sell_off)},
    {"Header", "TabGifts", nullptr, NAX_STR_FIELD(tab_gifts)},
    {"Header", "TabHotkeys", nullptr, NAX_STR_FIELD(tab_hotkeys)},

    // [AutoLoot]
    {"AutoLoot", "RangeFmt", "Placeholders: {range}", NAX_STR_FIELD(range_fmt)},
    {"AutoLoot", "SecLootTypes", nullptr, NAX_STR_FIELD(sec_loot_types)},
    {"AutoLoot", "ToggleEnabled", nullptr, NAX_ARR_FIELD(toggle_labels, 0)},
    {"AutoLoot", "ToggleDeadBodies", nullptr, NAX_ARR_FIELD(toggle_labels, 1)},
    {"AutoLoot", "ToggleGroundItems", nullptr, NAX_ARR_FIELD(toggle_labels, 2)},
    {"AutoLoot", "ToggleFurniture", nullptr, NAX_ARR_FIELD(toggle_labels, 3)},
    {"AutoLoot", "ToggleHerbs", nullptr, NAX_ARR_FIELD(toggle_labels, 4)},
    {"AutoLoot", "ToggleOresAndWood", nullptr, NAX_ARR_FIELD(toggle_labels, 5)},
    {"AutoLoot", "ToggleOtherSupplies", nullptr, NAX_ARR_FIELD(toggle_labels, 6)},
    {"AutoLoot", "ToggleCritters", nullptr, NAX_ARR_FIELD(toggle_labels, 7)},
    {"AutoLoot", "ToggleBirds", nullptr, NAX_ARR_FIELD(toggle_labels, 8)},
    {"AutoLoot", "ToggleFish", nullptr, NAX_ARR_FIELD(toggle_labels, 9)},
    {"AutoLoot", "ToggleStopWhenFull", nullptr, NAX_ARR_FIELD(toggle_labels, 10)},
    {"AutoLoot", "ToggleAutoButcherBirds", nullptr, NAX_ARR_FIELD(toggle_labels, 11)},
    {"AutoLoot", "ToggleAutoOpenLootBags", nullptr, NAX_ARR_FIELD(toggle_labels, 12)},
    {"AutoLoot", "ToggleDroppedItemsOnly", nullptr, NAX_ARR_FIELD(toggle_labels, 13)},
    {"AutoLoot", "ToggleUnminedOreVeins", nullptr, NAX_ARR_FIELD(toggle_labels, 14)},
    {"AutoLoot", "ToggleAllowStealing", nullptr, NAX_ARR_FIELD(toggle_labels, 15)},
    {"AutoLoot", "ToggleInsects", nullptr, NAX_STR_FIELD(toggle_insects)},
    {"AutoLoot", "ToggleProtectReleasedCreatures", nullptr, NAX_STR_FIELD(toggle_protect_released)},
    {"AutoLoot", "TogglePauseNearHousing", nullptr, NAX_STR_FIELD(toggle_pause_housing)},
    {"AutoLoot", "ToggleSuppressLootNotifications", nullptr, NAX_STR_FIELD(toggle_suppress_loot_notif)},
    {"AutoLoot", "InvReserveFmt", "Placeholders: {slots}", NAX_STR_FIELD(inv_reserve_fmt)},
    {"AutoLoot", "SecMinRarity", nullptr, NAX_STR_FIELD(sec_min_rarity)},
    {"AutoLoot", "RarityAll", nullptr, NAX_ARR_FIELD(rarity_names, 0)},
    {"AutoLoot", "RarityUncommon", nullptr, NAX_ARR_FIELD(rarity_names, 1)},
    {"AutoLoot", "RarityRare", nullptr, NAX_ARR_FIELD(rarity_names, 2)},
    {"AutoLoot", "RarityEpic", nullptr, NAX_ARR_FIELD(rarity_names, 3)},
    {"AutoLoot", "RarityLegendary", nullptr, NAX_ARR_FIELD(rarity_names, 4)},
    {"AutoLoot", "RarityMythic", nullptr, NAX_ARR_FIELD(rarity_names, 5)},
    {"AutoLoot", "RarityHint", nullptr, NAX_STR_FIELD(rarity_hint)},
    {"AutoLoot", "BtnSweep", nullptr, NAX_STR_FIELD(btn_sweep)},
    {"AutoLoot", "BtnDump", nullptr, NAX_STR_FIELD(btn_dump)},

    // [AutoSell]
    {"AutoSell", "SellEnableTitle", nullptr, NAX_STR_FIELD(sell_enable_title)},
    {"AutoSell", "SellEnableSubOk", nullptr, NAX_STR_FIELD(sell_enable_sub_ok)},
    {"AutoSell", "SellEnableSubUnavail", nullptr, NAX_STR_FIELD(sell_enable_sub_unavail)},
    {"AutoSell", "SellProtectTools", nullptr, NAX_STR_FIELD(sell_protect_tools)},
    {"AutoSell", "SellProtectQuest", nullptr, NAX_STR_FIELD(sell_protect_quest)},
    {"AutoSell", "SellProtectCamp", nullptr, NAX_STR_FIELD(sell_protect_camp)},
    {"AutoSell", "SellProtectRomanceGifts", nullptr, NAX_STR_FIELD(sell_protect_romance_gifts)},
    {"AutoSell", "SellKeepBestEquip", nullptr, NAX_STR_FIELD(sell_keep_best_equip)},
    {"AutoSell", "SellEquipRefAny", nullptr, NAX_STR_FIELD(sell_equip_ref_any)},
    {"AutoSell", "SellEquipRefFmt", "Placeholders: {level}", NAX_STR_FIELD(sell_equip_ref_fmt)},
    {"AutoSell", "SellAutoReadDocuments", nullptr, NAX_STR_FIELD(sell_auto_read_documents)},
    {"AutoSell", "SellLearnedPapers", nullptr, NAX_STR_FIELD(sell_learned_papers)},
    {"AutoSell", "SecDefaultSell", nullptr, NAX_STR_FIELD(sec_default_sell)},
    {"AutoSell", "DefaultSellLabel", nullptr, NAX_STR_FIELD(default_sell_label)},
    {"AutoSell", "SecCatOverrides", nullptr, NAX_STR_FIELD(sec_cat_overrides)},
    {"AutoSell", "CatEquipmentTitle", nullptr, NAX_ARR_FIELD(cat_titles, 0)},
    {"AutoSell", "CatEdiblesTitle", nullptr, NAX_ARR_FIELD(cat_titles, 1)},
    {"AutoSell", "CatMaterialsTitle", nullptr, NAX_ARR_FIELD(cat_titles, 2)},
    {"AutoSell", "CatCrittersTitle", nullptr, NAX_ARR_FIELD(cat_titles, 3)},
    {"AutoSell", "CatFishTitle", nullptr, NAX_ARR_FIELD(cat_titles, 4)},
    {"AutoSell", "CatToolsTitle", nullptr, NAX_ARR_FIELD(cat_titles, 5)},
    {"AutoSell", "CatSocketsTitle", nullptr, NAX_ARR_FIELD(cat_titles, 6)},
    {"AutoSell", "CatHousingTitle", nullptr, NAX_ARR_FIELD(cat_titles, 7)},
    {"AutoSell", "CatJunkTitle", nullptr, NAX_ARR_FIELD(cat_titles, 8)},
    {"AutoSell", "CatEquipmentSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 0)},
    {"AutoSell", "CatEdiblesSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 1)},
    {"AutoSell", "CatMaterialsSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 2)},
    {"AutoSell", "CatCrittersSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 3)},
    {"AutoSell", "CatFishSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 4)},
    {"AutoSell", "CatToolsSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 5)},
    {"AutoSell", "CatSocketsSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 6)},
    {"AutoSell", "CatHousingSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 7)},
    {"AutoSell", "CatJunkSub", nullptr, NAX_ARR_FIELD(cat_subtitles, 8)},
    {"AutoSell", "SellRuleKeepAll", nullptr, NAX_ARR_FIELD(sell_rules, 0)},
    {"AutoSell", "SellRuleBelowUncommon", nullptr, NAX_ARR_FIELD(sell_rules, 1)},
    {"AutoSell", "SellRuleBelowRare", nullptr, NAX_ARR_FIELD(sell_rules, 2)},
    {"AutoSell", "SellRuleBelowEpic", nullptr, NAX_ARR_FIELD(sell_rules, 3)},
    {"AutoSell", "SellRuleBelowLegendary", nullptr, NAX_ARR_FIELD(sell_rules, 4)},
    {"AutoSell", "SellRuleBelowMythic", nullptr, NAX_ARR_FIELD(sell_rules, 5)},
    {"AutoSell", "SellRuleSellAll", nullptr, NAX_ARR_FIELD(sell_rules, 6)},
    {"AutoSell", "SellDefFmt", "Placeholders: {rule}", NAX_STR_FIELD(sell_def_fmt)},
    {"AutoSell", "SellModeSell", nullptr, NAX_STR_FIELD(sell_mode_sell)},
    {"AutoSell", "SellModeCamp", nullptr, NAX_STR_FIELD(sell_mode_camp)},
    {"AutoSell", "SecProtected", nullptr, NAX_STR_FIELD(sec_protected)},
    {"AutoSell", "ProtectedBody", nullptr, NAX_STR_FIELD(protected_body)},
    {"AutoSell", "StatsFmt", "Placeholders: {sold}, {silver}, {rate}", NAX_STR_FIELD(stats_fmt)},
    {"AutoSell", "BtnSellNow", nullptr, NAX_STR_FIELD(btn_sell_now)},
    {"AutoSell", "BtnResetSell", nullptr, NAX_STR_FIELD(btn_reset_sell)},

    // [Gifts]
    {"Gifts", "GiftsBannerNearFmt", "Placeholders: {name}, {dist}", NAX_STR_FIELD(gifts_banner_near_fmt)},
    {"Gifts", "GiftsBannerNone", nullptr, NAX_STR_FIELD(gifts_banner_none)},
    {"Gifts", "GiftsBannerSubNear", nullptr, NAX_STR_FIELD(gifts_banner_sub_near)},
    {"Gifts", "GiftsBannerSubNone", nullptr, NAX_STR_FIELD(gifts_banner_sub_none)},
    {"Gifts", "GiftsProtectToggleFmt", "Placeholders: {count}", NAX_STR_FIELD(gifts_protect_toggle_fmt)},
    {"Gifts", "GiftsSecList", nullptr, NAX_STR_FIELD(gifts_sec_list)},
    {"Gifts", "GiftsColItem", nullptr, NAX_STR_FIELD(gifts_col_item)},
    {"Gifts", "GiftsColBonus", nullptr, NAX_STR_FIELD(gifts_col_bonus)},
    {"Gifts", "GiftsColBag", nullptr, NAX_STR_FIELD(gifts_col_bag)},
    {"Gifts", "GiftsInBagFmt", "Placeholders: {count}", NAX_STR_FIELD(gifts_in_bag_fmt)},
    {"Gifts", "GiftsMissing", nullptr, NAX_STR_FIELD(gifts_missing)},
    {"Gifts", "GiftsEmptyBody", nullptr, NAX_STR_FIELD(gifts_empty_body)},

    // [Hotkeys]
    {"Hotkeys", "HkBannerTitle", nullptr, NAX_STR_FIELD(hk_banner_title)},
    {"Hotkeys", "HkBannerSub", nullptr, NAX_STR_FIELD(hk_banner_sub)},
    {"Hotkeys", "HkMenuTitle", nullptr, NAX_ARR_FIELD(hk_titles, 0)},
    {"Hotkeys", "HkToggleTitle", nullptr, NAX_ARR_FIELD(hk_titles, 1)},
    {"Hotkeys", "HkSweepTitle", nullptr, NAX_ARR_FIELD(hk_titles, 2)},
    {"Hotkeys", "HkRangeTitle", nullptr, NAX_ARR_FIELD(hk_titles, 3)},
    {"Hotkeys", "HkDumpTitle", nullptr, NAX_ARR_FIELD(hk_titles, 4)},
    {"Hotkeys", "HkSellNowTitle", nullptr, NAX_ARR_FIELD(hk_titles, 5)},
    {"Hotkeys", "HkMenuSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 0)},
    {"Hotkeys", "HkToggleSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 1)},
    {"Hotkeys", "HkSweepSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 2)},
    {"Hotkeys", "HkRangeSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 3)},
    {"Hotkeys", "HkDumpSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 4)},
    {"Hotkeys", "HkSellNowSub", nullptr, NAX_ARR_FIELD(hk_subtitles, 5)},
    {"Hotkeys", "HkAudioTitle", nullptr, NAX_STR_FIELD(hk_audio_title)},
    {"Hotkeys", "HkAudioSub", nullptr, NAX_STR_FIELD(hk_audio_sub)},
    {"Hotkeys", "HkPressKey", nullptr, NAX_STR_FIELD(hk_press_key)},
    {"Hotkeys", "HkCaptureTitle", nullptr, NAX_STR_FIELD(hk_capture_title)},
    {"Hotkeys", "HkCaptureBody", nullptr, NAX_STR_FIELD(hk_capture_body)},
    {"Hotkeys", "HkIdleTitle", nullptr, NAX_STR_FIELD(hk_idle_title)},
    {"Hotkeys", "HkIdleBody", nullptr, NAX_STR_FIELD(hk_idle_body)},
    {"Hotkeys", "BtnResetHotkeys", nullptr, NAX_STR_FIELD(btn_reset_hotkeys)},
    {"Hotkeys", "BtnUnbindHotkey", nullptr, NAX_STR_FIELD(btn_unbind_hotkey)},

    // [Footer]
    {"Footer", "BtnClose", nullptr, NAX_STR_FIELD(btn_close)},
};

#undef NAX_STR_FIELD
#undef NAX_ARR_FIELD

bool read_utf8_file_bounded(const std::wstring& path, std::string& out_content) {
    HANDLE h = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > kMaxLangFileBytes) {
        CloseHandle(h);
        return false;
    }
    std::string buf(static_cast<size_t>(sz.QuadPart), '\0');
    size_t total = 0;
    while (total < buf.size()) {
        DWORD chunk = 0;
        if (!ReadFile(h, buf.data() + total, static_cast<DWORD>(buf.size() - total), &chunk, nullptr) || chunk == 0) {
            break;
        }
        total += chunk;
    }
    CloseHandle(h);
    if (total != buf.size()) {
        return false;
    }
    out_content = std::move(buf);
    return true;
}

} // namespace

bool is_valid_language_code(std::string_view code) noexcept {
    if (code.empty() || code.size() > kMaxLangCodeLen) {
        return false;
    }
    const unsigned char first = static_cast<unsigned char>(code[0]);
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) {
        return false;
    }
    for (char c : code) {
        const unsigned char uc = static_cast<unsigned char>(c);
        const bool ok = (uc >= 'a' && uc <= 'z') || (uc >= '0' && uc <= '9') || c == '-' || c == '_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::string normalize_language_code(std::string_view raw) {
    std::string low = to_lower_ascii(trim_ascii(raw));
    if (!is_valid_language_code(low)) {
        return {};
    }
    return low;
}

LanguagePack make_builtin_english_pack() {
    LanguagePack pack{};
    pack.code = "en";
    pack.badge = L"EN";
    pack.name = L"English";
    pack.builtin = true;

    UiStrings& s = pack.strings;
    s.header_hint = L"Drag | Tab: switch | {key}/Esc: close";
    s.bag_full_fmt = L"BAG {used}/{max} FULL";
    s.bag_fmt = L"BAG {used}/{max}";
    s.bag_housing = L"HOUSING PAUSED";
    s.world_idle = L"WORLD IDLE";
    s.tab_loot_on = L"LOOT (ON)";
    s.tab_loot_off = L"LOOT (OFF)";
    s.tab_sell_on = L"SELL (ON)";
    s.tab_sell_off = L"SELL (OFF)";
    s.tab_gifts = L"GIFTS";
    s.tab_hotkeys = L"HOTKEYS";

    s.range_fmt = L"LOOT RANGE:  {range} m";
    s.sec_loot_types = L"LOOT TYPES & SAFETY";
    s.toggle_labels = {
        L"Auto-Loot Enabled",
        L"Dead Bodies & Carcasses",
        L"Ground Items",
        L"Furniture & Housing",
        L"Herbs & Plants",
        L"Ores, Stone & Wood",
        L"Other Supplies",
        L"Small Animals & Critters",
        L"Live Birds",
        L"Live Fish",
        L"Stop When Full",
        L"Auto-Butcher Birds",
        L"Auto-Open Bags & Satchels",
        L"Dropped Items Only (Corpses & Drops)",
        L"Extract Unmined Ore Veins (No Pickaxe)",
        L"Allow Stealing (Town / Owned Items)",
    };
    s.toggle_insects = L"Insects & Butterflies";
    s.toggle_protect_released = L"Protect Placed/Released";
    s.toggle_pause_housing = L"Pause Near Housing";
    s.toggle_suppress_loot_notif = L"Hide Loot Popups";
    s.inv_reserve_fmt = L"Keep Free: {slots}";
    s.sec_min_rarity = L"MINIMUM LOOT RARITY";
    s.rarity_names = {L"All", L"Uncommon", L"Rare", L"Epic", L"Legendary", L"Mythic"};
    s.rarity_hint = L"Applies to ground loot, furniture, critters, birds, and fish.";
    s.btn_sweep = L"Sweep Now";
    s.btn_dump = L"Dump Log";

    s.sell_enable_title = L"Auto-Sell Anywhere (Merchant + Reputation Price)";
    s.sell_enable_sub_ok = L"Sells matching bag items at exact region merchant prices.";
    s.sell_enable_sub_unavail = L"Auto-Sell symbols unavailable for this game binary build.";
    s.sell_protect_tools = L"Keep 1 of Each Tool & Protect Ammo (Sell Extra Tools)";
    s.sell_protect_quest = L"Protect Active Quest Items & Materials";
    s.sell_protect_camp = L"Protect Camp-Donatable Items (Money, Food, Wood, Stone, Gear)";
    s.sell_protect_romance_gifts = L"Protect Romance Gift Items (Witches & Love Interests)";
    s.sell_keep_best_equip = L"Keep Best Gear / Type";
    s.sell_equip_ref_any = L"Equip Ref: Any";
    s.sell_equip_ref_fmt = L"Equip Ref: < +{level}";
    s.sell_auto_read_documents = L"Auto-Read Books & Papers";
    s.sell_learned_papers = L"Sell Learned Books & Papers";
    s.sec_default_sell = L"DEFAULT SELL THRESHOLD";
    s.default_sell_label = L"Default Sell Rule";
    s.sec_cat_overrides = L"SELL RULES BY CATEGORY";
    s.cat_titles = {
        L"Equipment",
        L"Edibles",
        L"Crafting Materials",
        L"Critters",
        L"Fish",
        L"Tools & Utility",
        L"Sockets & Jewels",
        L"Housing & Furniture",
        L"Junk & Valuables",
    };
    s.cat_subtitles = {
        L"Weapons, Armor, Shields, Accessories",
        L"Food & Potions",
        L"Ores, Wood, Refining & Crafting Materials",
        L"Insects, Amphibians & Small Animals",
        L"Caught Fish & Aquatic Critters",
        L"Extra Tools, Rods, Lanterns, Ammo & Bombs",
        L"Socket Crystals & Jewels (Kept by Default)",
        L"Furniture, Decor & Housing Items (Kept by Default)",
        L"Vendor Junk & DreamStars",
    };
    s.sell_rules = {L"Keep All", L"< Uncommon", L"< Rare", L"< Epic", L"< Legendary", L"< Mythic", L"Sell All"};
    s.sell_def_fmt = L"Def ({rule})";
    s.sell_mode_sell = L"SELL";
    s.sell_mode_camp = L"CAMP";
    s.sec_protected = L"ALWAYS PROTECTED (NEVER SOLD)";
    s.protected_body = L"Equipped gear, locked items, unsellables, quest items, keys, money, unread/unlinked papers, permits, trade goods & SellExcludeItemKeys.";
    s.stats_fmt = L"Session Sold: {sold} stack(s)   |   Earned: +{silver} Silver   |   Rep Rate: {rate}%";
    s.btn_sell_now = L"Sell Now";
    s.btn_reset_sell = L"Reset Rules";

    s.gifts_banner_near_fmt = L"Nearby: {name} ({dist}m)";
    s.gifts_banner_none = L"No Marriageable NPC Nearby";
    s.gifts_banner_sub_near = L"Top preferred gifts read live from Crimson Desert's character gift table.";
    s.gifts_banner_sub_none = L"Stand within 25m of a Witch or marriageable NPC to see her favorite gifts.";
    s.gifts_protect_toggle_fmt = L"Protect Romance Gifts from Auto-Sell ({count} items)";
    s.gifts_sec_list = L"PREFERRED GIFTS (SORTED BY HIGHEST BONUS)";
    s.gifts_col_item = L"GIFT ITEM";
    s.gifts_col_bonus = L"BONUS";
    s.gifts_col_bag = L"IN BAG";
    s.gifts_in_bag_fmt = L"HAVE x{count}";
    s.gifts_missing = L"0";
    s.gifts_empty_body = L"Walk near a Witch or any marriageable NPC and open this tab to see which gifts she loves and which ones you already carry in your bag.";

    s.hk_banner_title = L"Click any row to rebind (Keyboard or Mouse 3/4/5)";
    s.hk_banner_sub = L"Tip: Turn off Auto-Loot to loot only on Manual Sweep.";
    s.hk_titles = {
        L"Open / Close Menu",
        L"Toggle Auto-Loot",
        L"Manual Loot Sweep",
        L"Cycle Loot Range",
        L"Dump Nearby Log",
        L"Sell Matching Now",
    };
    s.hk_subtitles = {
        L"Shows or hides this overlay (always stays bound)",
        L"Switches continuous Auto-Loot on or off",
        L"Loots your radius once (works with Auto-Loot off)",
        L"Cycles range presets (10m, 20m, 35m, 50m, 100m)",
        L"Writes nearby actors & inventory details to log",
        L"Runs a one-shot Auto-Sell pass with your rules",
    };
    s.hk_audio_title = L"Audio Feedback (Menu & Hotkey Sounds)";
    s.hk_audio_sub = L"Plays soft chimes when opening the menu or pressing hotkeys";
    s.hk_press_key = L"Press key...";
    s.hk_capture_title = L"WAITING FOR KEY OR MOUSE 3 / 4 / 5...";
    s.hk_capture_body = L"Press Esc to cancel, or Delete / Backspace to unbind (Menu key stays bound). LMB, RMB, and bare Shift/Ctrl/Alt are ignored.";
    s.hk_idle_title = L"SAVED AUTOMATICALLY TO NAXAUTOLOOT.INI";
    s.hk_idle_body = L"Readable names (G, F8, Mouse4, Insert, None) and hex VK codes both work in NaxAutoLoot.ini.";
    s.btn_reset_hotkeys = L"Reset Hotkeys";
    s.btn_unbind_hotkey = L"Unbind Key";

    s.btn_close = L"Close";
    return pack;
}

LanguagePack make_builtin_german_pack() {
    LanguagePack pack{};
    pack.code = "de";
    pack.badge = L"DE";
    pack.name = L"Deutsch";
    pack.builtin = true;

    UiStrings& s = pack.strings;
    s.header_hint = L"Ziehen · Tab wechselt · {key}/Esc schließt";
    s.bag_full_fmt = L"{used}/{max} VOLL";
    s.bag_fmt = L"{used}/{max} PLÄTZE";
    s.bag_housing = L"HAUS PAUSIERT";
    s.world_idle = L"KEINE SPIELDATEN";
    s.tab_loot_on = L"BEUTE (AN)";
    s.tab_loot_off = L"BEUTE (AUS)";
    s.tab_sell_on = L"VERKAUF (AN)";
    s.tab_sell_off = L"VERKAUF (AUS)";
    s.tab_gifts = L"GESCHENKE";
    s.tab_hotkeys = L"TASTENBELEGUNG";

    s.range_fmt = L"SAMMELRADIUS:  {range} m";
    s.sec_loot_types = L"BEUTEARTEN UND SCHUTZ";
    s.toggle_labels = {
        L"Automatisch einsammeln",
        L"Leichen & Kadaver",
        L"Beute am Boden",
        L"Möbel & Deko",
        L"Kräuter & Pflanzen",
        L"Erz, Stein & Holz",
        L"Sonstige Vorräte",
        L"Kleintiere",
        L"Lebende Vögel",
        L"Lebende Fische",
        L"Bei vollem Inventar aus",
        L"Vögel automatisch zerlegen",
        L"Beutel & Taschen öffnen",
        L"Nur gedroppte Beute (Leichen & Drops)",
        L"Unabgebaute Erzadern extrahieren",
        L"Diebstahl erlauben (Stadt / Besitz)",
    };
    s.toggle_insects = L"Insekten & Schmetterlinge";
    s.toggle_protect_released = L"Platzierte/Freigel. schützen";
    s.toggle_pause_housing = L"Bei Haus pausieren";
    s.toggle_suppress_loot_notif = L"Beute-Popups ausblenden";
    s.inv_reserve_fmt = L"Frei halten: {slots}";
    s.sec_min_rarity = L"MINDESTSELTENHEIT";
    s.rarity_names = {L"Alle", L"Ungewöhnlich", L"Selten", L"Episch", L"Legendär", L"Mythisch"};
    s.rarity_hint = L"Gilt für Bodenbeute, Möbel, Kleintiere, Vögel und Fische.";
    s.btn_sweep = L"Jetzt sammeln";
    s.btn_dump = L"Diagnose";

    s.sell_enable_title = L"Automatisch verkaufen";
    s.sell_enable_sub_ok = L"Zum örtlichen Händlerpreis unter Berücksichtigung des Rufs.";
    s.sell_enable_sub_unavail = L"In dieser Spielversion nicht verfügbar.";
    s.sell_protect_tools = L"Je ein Werkzeug behalten & Munition schützen";
    s.sell_protect_quest = L"Gegenstände für aktive Quests schützen";
    s.sell_protect_camp = L"Lager-Spendengegenstände schützen (Geld, Nahrung, Holz, Stein)";
    s.sell_protect_romance_gifts = L"Liebesgeschenke schützen (Hexen & Heiratskandidaten)";
    s.sell_keep_best_equip = L"Beste Ausrüstung / Typ";
    s.sell_equip_ref_any = L"Ausr.-Stufe: Alle";
    s.sell_equip_ref_fmt = L"Ausr.-Stufe: < +{level}";
    s.sell_auto_read_documents = L"Bücher & Papiere auto-lesen";
    s.sell_learned_papers = L"Gelernte Papiere verkaufen";
    s.sec_default_sell = L"STANDARDREGEL FÜR DEN VERKAUF";
    s.default_sell_label = L"Verkaufsgrenze";
    s.sec_cat_overrides = L"VERKAUFSREGELN NACH KATEGORIE";
    s.cat_titles = {
        L"Ausrüstung",
        L"Nahrung & Tränke",
        L"Handwerksmaterial",
        L"Kleintiere",
        L"Fische",
        L"Werkzeuge & Zubehör",
        L"Sockel & Juwelen",
        L"Haus & Möbel",
        L"Tand & Wertsachen",
    };
    s.cat_subtitles = {
        L"Waffen, Rüstung, Schilde, Schmuck",
        L"Lebensmittel und Tränke",
        L"Erze, Holz, Veredelungs- & Handwerksmaterial",
        L"Insekten, Amphibien & Kleintiere",
        L"Gefangene Fische & Wassertiere",
        L"Übrige Werkzeuge, Angeln, Laternen, Munition",
        L"Sockel-Kristalle & Juwelen (Standard: Behalten)",
        L"Möbel, Deko & Hausgegenstände (Standard: Behalten)",
        L"Tand & Traumsterne",
    };
    s.sell_rules = {L"Alles behalten", L"< Ungew.", L"< Selten", L"< Episch", L"< Legendär", L"< Mythisch", L"Alles verkaufen"};
    s.sell_def_fmt = L"Std. ({rule})";
    s.sell_mode_sell = L"VERK.";
    s.sell_mode_camp = L"LAGER";
    s.sec_protected = L"VOM VERKAUF AUSGESCHLOSSEN";
    s.protected_body = L"Ausgerüstete, gesperrte und unverkäufliche Gegenstände, Questgegenstände, Schlüssel, Geld, ungelesene Papiere, Genehmigungen, Handelswaren und SellExcludeItemKeys.";
    s.stats_fmt = L"Verkauft: {sold} Stapel   |   Erlös: +{silver} Silber   |   Preisfaktor: {rate}%";
    s.btn_sell_now = L"Jetzt verkaufen";
    s.btn_reset_sell = L"Regeln zurücksetzen";

    s.gifts_banner_near_fmt = L"In der Nähe: {name} ({dist}m)";
    s.gifts_banner_none = L"Kein Heirats-NPC in der Nähe";
    s.gifts_banner_sub_near = L"Bevorzugte Geschenke live aus der Spieltabelle ausgelesen.";
    s.gifts_banner_sub_none = L"Stelle dich bis zu 25 m neben eine Hexe oder einen Heirats-NPC.";
    s.gifts_protect_toggle_fmt = L"Liebesgeschenke vor Verkauf schützen ({count} Items)";
    s.gifts_sec_list = L"BEVORZUGTE GESCHENKE (NACH BONUS SORTIERT)";
    s.gifts_col_item = L"GESCHENK";
    s.gifts_col_bonus = L"BONUS";
    s.gifts_col_bag = L"IM BEUTEL";
    s.gifts_in_bag_fmt = L"x{count} DA";
    s.gifts_missing = L"0";
    s.gifts_empty_body = L"Gehe in die Nähe einer Hexe oder eines Heirats-NPCs, um hier ihre liebsten Geschenke und deinen aktuellen Bestand im Inventar zu sehen.";

    s.hk_banner_title = L"Zeile anklicken, dann Taste oder Maustaste 3, 4 oder 5 drücken";
    s.hk_banner_sub = L"Bei ausgeschalteter Automatik kannst du per Tastendruck sammeln.";
    s.hk_titles = {
        L"Menü öffnen oder schließen",
        L"Automatisches Sammeln umschalten",
        L"Einmalig einsammeln",
        L"Sammelradius wechseln",
        L"Diagnoseprotokoll schreiben",
        L"Jetzt verkaufen",
    };
    s.hk_subtitles = {
        L"Diese Taste bleibt immer belegt",
        L"Schaltet automatisches Sammeln ein oder aus",
        L"Sammelt auch bei ausgeschalteter Automatik",
        L"Wechselt zwischen 10, 20, 35, 50 und 100 m",
        L"Protokolliert Objekte in der Nähe und das Inventar",
        L"Verkauft einmalig nach den eingestellten Regeln",
    };
    s.hk_audio_title = L"Menü- und Tastentöne";
    s.hk_audio_sub = L"Spielt Töne beim Öffnen des Menüs und bei Tastenkürzeln";
    s.hk_press_key = L"Taste drücken …";
    s.hk_capture_title = L"TASTE ODER MAUSTASTE 3, 4 ODER 5 DRÜCKEN";
    s.hk_capture_body = L"Esc bricht ab. Entf oder Rücktaste hebt die Belegung auf. Die Menütaste bleibt belegt. Linke und rechte Maustaste sowie Strg, Umschalt und Alt allein werden ignoriert.";
    s.hk_idle_title = L"AUTOMATISCH IN NAXAUTOLOOT.INI GESPEICHERT";
    s.hk_idle_body = L"Die INI-Datei akzeptiert Tastennamen wie G, F8, Mouse4, Insert und None sowie hexadezimale Tastencodes.";
    s.btn_reset_hotkeys = L"Tasten zurücksetzen";
    s.btn_unbind_hotkey = L"Belegung löschen";

    s.btn_close = L"Schließen";
    return pack;
}

LanguagePack parse_language_pack_text(std::string_view code, std::string_view utf8_text, const LanguagePack& base) {
    LanguagePack pack = base;
    const std::string norm_code = normalize_language_code(code);
    pack.code = norm_code.empty() ? base.code : norm_code;
    pack.builtin = (pack.code == "en" || pack.code == "de");
    if (pack.code != base.code) {
        pack.badge = make_badge_from_code(pack.code);
        pack.name = pack.badge;
    }

    if (utf8_text.size() >= 3 &&
        static_cast<unsigned char>(utf8_text[0]) == 0xEF &&
        static_cast<unsigned char>(utf8_text[1]) == 0xBB &&
        static_cast<unsigned char>(utf8_text[2]) == 0xBF) {
        utf8_text.remove_prefix(3);
    }

    size_t pos = 0;
    while (pos < utf8_text.size()) {
        size_t eol = utf8_text.find('\n', pos);
        if (eol == std::string_view::npos) {
            eol = utf8_text.size();
        }
        std::string_view raw_line = utf8_text.substr(pos, eol - pos);
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.remove_suffix(1);
        }
        pos = (eol < utf8_text.size()) ? (eol + 1) : utf8_text.size();

        const std::string line = trim_ascii(raw_line);
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') {
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }

        const std::string key = to_lower_ascii(trim_ascii(std::string_view(line).substr(0, eq)));
        const std::string val_utf8 = trim_ascii(std::string_view(line).substr(eq + 1));
        if (key.empty() || val_utf8.empty()) {
            continue;
        }

        const std::wstring val_wide = utf8_to_wide(val_utf8);
        if (val_wide.empty()) {
            continue;
        }

        if (key == "name") {
            pack.name = val_wide;
            continue;
        }
        if (key == "badge") {
            pack.badge = sanitize_badge(val_wide, pack.code);
            continue;
        }

        for (const auto& binding : kUiKeyBindings) {
            if (key == to_lower_ascii(binding.key)) {
                binding.accessor(pack.strings) = val_wide;
                break;
            }
        }
    }

    return pack;
}

std::wstring format_ui_template(
    std::wstring_view tmpl,
    std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> replacements) {
    std::wstring out;
    out.reserve(tmpl.size() + 32);

    size_t i = 0;
    while (i < tmpl.size()) {
        if (tmpl[i] == L'{') {
            const size_t close = tmpl.find(L'}', i + 1);
            if (close != std::wstring_view::npos) {
                const std::wstring_view token = tmpl.substr(i + 1, close - i - 1);
                bool matched = false;
                for (const auto& kv : replacements) {
                    if (kv.first == token) {
                        out.append(kv.second);
                        matched = true;
                        break;
                    }
                }
                if (matched) {
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tmpl[i]);
        ++i;
    }
    return out;
}

std::string build_language_template_ini() {
    LanguagePack en = make_builtin_english_pack();
    std::ostringstream oss;
    oss << "; Nax-AutoLoot " << kAutoLootVersionA << " Translation Template (UTF-8)\n"
        << ";\n"
        << "; How to create a standalone translation:\n"
        << ";   1. Copy this file to: NaxAutoLoot_lang\\<code>.ini  (for example: NaxAutoLoot_lang\\pt-BR.ini)\n"
        << ";   2. Save the file as UTF-8 (with or without BOM).\n"
        << ";   3. Translate the text on the right side of '='. Keep {placeholders} such as {key} or {range} intact.\n"
        << ";   4. Any missing or blank key automatically falls back to English.\n"
        << ";   5. Open or reopen the in-game Insert menu and click the header language pill to cycle to your language,\n"
        << ";      or set Language=pt-br in NaxAutoLoot.ini.\n\n"
        << "[Meta]\n"
        << "; Human-readable language name.\n"
        << "Name=" << wide_to_utf8(en.name) << "\n"
        << "; Short pill label shown in the header (max 5 characters, e.g. EN, DE, PT-BR, ES, TR).\n"
        << "Badge=" << wide_to_utf8(en.badge) << "\n";

    std::string current_section;
    for (const auto& binding : kUiKeyBindings) {
        if (current_section != binding.section) {
            current_section = binding.section;
            oss << "\n[" << current_section << "]\n";
        }
        if (binding.comment != nullptr && binding.comment[0] != '\0') {
            oss << "; " << binding.comment << "\n";
        }
        oss << binding.key << "=" << wide_to_utf8(binding.accessor(en.strings)) << "\n";
    }
    return oss.str();
}

std::wstring derive_language_dir_from_ini_path(const std::wstring& ini_path) {
    const size_t slash = ini_path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L"NaxAutoLoot_lang";
    }
    return ini_path.substr(0, slash + 1) + L"NaxAutoLoot_lang";
}

LanguageCatalog::LanguageCatalog() {
    packs_.push_back(make_builtin_english_pack());
    packs_.push_back(make_builtin_german_pack());
}

void LanguageCatalog::load_from_directory(const std::wstring& lang_dir) {
    packs_.clear();
    packs_.push_back(make_builtin_english_pack());
    packs_.push_back(make_builtin_german_pack());

    if (lang_dir.empty()) {
        return;
    }

    const std::wstring pattern = lang_dir + L"\\*.ini";
    WIN32_FIND_DATAW fd{};
    HANDLE find_h = FindFirstFileW(pattern.c_str(), &fd);
    if (find_h == INVALID_HANDLE_VALUE) {
        return;
    }

    const LanguagePack base_en = make_builtin_english_pack();
    std::vector<LanguagePack> extras;
    do {
        if ((fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0) {
            continue;
        }
        const std::wstring filename(fd.cFileName);
        if (filename.size() <= 4) {
            continue;
        }
        const std::wstring stem_w = filename.substr(0, filename.size() - 4);
        // Require ASCII-only safe language code stems.
        std::string stem_a;
        stem_a.reserve(stem_w.size());
        bool ascii_ok = true;
        for (wchar_t ch : stem_w) {
            if (ch < 0x20 || ch > 0x7E) {
                ascii_ok = false;
                break;
            }
            stem_a.push_back(static_cast<char>(ch));
        }
        if (!ascii_ok) {
            continue;
        }
        const std::string code = normalize_language_code(stem_a);
        if (code.empty()) {
            continue;
        }

        const std::wstring full_path = lang_dir + L"\\" + filename;
        std::string content;
        if (!read_utf8_file_bounded(full_path, content)) {
            continue;
        }

        if (code == "en") {
            packs_[0] = parse_language_pack_text(code, content, base_en);
        } else if (code == "de") {
            packs_[1] = parse_language_pack_text(code, content, make_builtin_german_pack());
        } else {
            const bool dup = std::any_of(extras.begin(), extras.end(), [&](const LanguagePack& p) {
                return p.code == code;
            });
            if (!dup) {
                extras.push_back(parse_language_pack_text(code, content, base_en));
            }
        }
    } while (FindNextFileW(find_h, &fd));

    FindClose(find_h);

    std::sort(extras.begin(), extras.end(), [](const LanguagePack& a, const LanguagePack& b) {
        return a.code < b.code;
    });
    for (auto& p : extras) {
        packs_.push_back(std::move(p));
    }
}

size_t LanguageCatalog::find_index(std::string_view code) const noexcept {
    const std::string norm = normalize_language_code(code);
    if (norm.empty()) {
        return 0;
    }
    for (size_t i = 0; i < packs_.size(); ++i) {
        if (packs_[i].code == norm) {
            return i;
        }
    }
    return 0;
}

const LanguagePack& LanguageCatalog::resolve(std::string_view code) const noexcept {
    return packs_[find_index(code)];
}

std::string LanguageCatalog::step_code(std::string_view current_code, int delta) const {
    if (packs_.empty()) {
        return "en";
    }
    const size_t cur = find_index(current_code);
    const size_t count = packs_.size();
    const size_t next = (delta >= 0) ? ((cur + 1) % count) : ((cur + count - 1) % count);
    return packs_[next].code;
}

} // namespace nax
