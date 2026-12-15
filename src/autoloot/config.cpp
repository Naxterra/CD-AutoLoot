#include "config.h"

#include "hotkey_chord.h"
#include "localization.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>

namespace nax {

namespace {

std::string trim(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string to_lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool parse_bool(const std::string& val, bool fallback) {
    const std::string low = to_lower(val);
    if (low == "1" || low == "true" || low == "yes" || low == "on") return true;
    if (low == "0" || low == "false" || low == "no" || low == "off") return false;
    return fallback;
}

void parse_language_setting(const std::string& val, UiLanguage& in_out_lang, std::string& in_out_code) {
    const std::string low = to_lower(val);
    if (low == "en" || low == "en-us" || low == "en-gb" || low == "english" || low == "0") {
        in_out_lang = UiLanguage::English;
        in_out_code = "en";
        return;
    }
    if (low == "de" || low == "de-de" || low == "de-at" || low == "de-ch" ||
        low == "german" || low == "deutsch" || low == "1") {
        in_out_lang = UiLanguage::German;
        in_out_code = "de";
        return;
    }
    const std::string custom = normalize_language_code(low);
    if (!custom.empty()) {
        in_out_lang = UiLanguage::English;
        in_out_code = custom;
    }
}

uint32_t parse_u32(const std::string& val, uint32_t fallback) {
    if (val.empty()) return fallback;
    if (val[0] == '-' || val[0] == '+' || std::isspace(static_cast<unsigned char>(val[0]))) {
        return fallback;
    }
    int base = 10;
    const char* begin = val.data();
    const char* end = val.data() + val.size();
    if (val.size() > 2 && val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) {
        base = 16;
        begin += 2;
        if (begin == end) {
            return fallback;
        }
    }
    uint32_t parsed = 0;
    const auto res = std::from_chars(begin, end, parsed, base);
    if (res.ec != std::errc{} || res.ptr != end) {
        return fallback;
    }
    return parsed;
}

struct HotkeyNameEntry {
    uint32_t vk;
    const char* canonical;
    const wchar_t* wide_en;
    const wchar_t* wide_de;
};

constexpr HotkeyNameEntry kNamedHotkeys[] = {
    {0x04u, "MiddleMouse", L"Mouse3", L"Maus3"},
    {0x05u, "Mouse4", L"Mouse4", L"Maus4"},
    {0x06u, "Mouse5", L"Mouse5", L"Maus5"},
    {0x08u, "Backspace", L"Backspace", L"Rücktaste"},
    {0x09u, "Tab", L"Tab", L"Tab"},
    {0x0Du, "Enter", L"Enter", L"Enter"},
    {0x13u, "Pause", L"Pause", L"Pause"},
    {0x14u, "CapsLock", L"CapsLock", L"Feststell"},
    {0x20u, "Space", L"Space", L"Leertaste"},
    {0x21u, "PageUp", L"PageUp", L"Bild ↑"},
    {0x22u, "PageDown", L"PageDown", L"Bild ↓"},
    {0x23u, "End", L"End", L"Ende"},
    {0x24u, "Home", L"Home", L"Pos1"},
    {0x25u, "Left", L"Left", L"Links"},
    {0x26u, "Up", L"Up", L"Hoch"},
    {0x27u, "Right", L"Right", L"Rechts"},
    {0x28u, "Down", L"Down", L"Runter"},
    {0x2Cu, "PrintScreen", L"PrtSc", L"Druck"},
    {0x2Du, "Insert", L"Insert", L"Einfg"},
    {0x2Eu, "Delete", L"Delete", L"Entf"},
    {0x6Au, "NumMul", L"Num *", L"Num *"},
    {0x6Bu, "NumAdd", L"Num +", L"Num +"},
    {0x6Du, "NumSub", L"Num -", L"Num -"},
    {0x6Eu, "NumDec", L"Num .", L"Num ,"},
    {0x6Fu, "NumDiv", L"Num /", L"Num /"},
    {0x90u, "NumLock", L"NumLock", L"NumLock"},
    {0x91u, "ScrollLock", L"ScrollLock", L"Rollen"},
    {0xBAu, "Semicolon", L";", L";"},
    {0xBBu, "Equal", L"=", L"="},
    {0xBCu, "Comma", L",", L","},
    {0xBDu, "Minus", L"-", L"-"},
    {0xBEu, "Period", L".", L"."},
    {0xBFu, "Slash", L"/", L"/"},
    {0xC0u, "Grave", L"`", L"^"},
    {0xDBu, "LBracket", L"[", L"["},
    {0xDCu, "Backslash", L"\\", L"\\"},
    {0xDDu, "RBracket", L"]", L"]"},
    {0xDEu, "Quote", L"'", L"'"},
};

uint32_t parse_hotkey(const std::string& val, uint32_t fallback) {
    return parse_hotkey_name(val, fallback);
}

uint8_t parse_rarity(const std::string& val, uint8_t fallback) {
    const std::string low = to_lower(val);
    if (low == "all" || low == "common" || low == "normal") return kMinRarityAll;
    if (low == "uncommon" || low == "green") return kMinRarityUncommon;
    if (low == "rare" || low == "blue") return kMinRarityRare;
    if (low == "epic" || low == "purple") return kMinRarityEpic;
    if (low == "legendary" || low == "gold" || low == "orange") return kMinRarityLegendary;
    if (low == "mythic" || low == "unique" || low == "red") return kMinRarityMythic;
    const uint32_t parsed = parse_u32(val, 0xFFFFFFFFu);
    if (parsed <= kMaxRarityValue) {
        return static_cast<uint8_t>(parsed);
    }
    return fallback;
}

uint8_t parse_sell_rule(const std::string& val, uint8_t fallback, bool allow_default_token) {
    std::string low;
    low.reserve(val.size());
    for (char c : val) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (allow_default_token && (low == "default" || low == "inherit" || low == "auto")) {
        return kSellRuleUseDefault;
    }
    if (low == "off" || low == "none" || low == "keep" || low == "keepall") return kSellBelowOff;
    if (low == "uncommon" || low == "<uncommon" || low == "common") return kSellBelowUncommon;
    if (low == "rare" || low == "<rare") return kSellBelowRare;
    if (low == "epic" || low == "<epic") return kSellBelowEpic;
    if (low == "legendary" || low == "<legendary") return kSellBelowLegendary;
    if (low == "mythic" || low == "<mythic") return kSellBelowMythic;
    if (low == "all" || low == "sellall") return kSellBelowAll;
    const uint32_t parsed = parse_u32(val, 0xFFFFFFFFu);
    if (parsed <= kMaxSellBelowValue) {
        return static_cast<uint8_t>(parsed);
    }
    if (allow_default_token && parsed == kSellRuleUseDefault) {
        return kSellRuleUseDefault;
    }
    return fallback;
}

std::string format_sell_rule_ini(uint8_t rule, bool allow_default_token) {
    if (allow_default_token && rule == kSellRuleUseDefault) {
        return "Default";
    }
    return std::to_string(static_cast<unsigned>(rule));
}

constexpr size_t kMaxSellExcludeItemKeys = 256;

std::vector<uint16_t> parse_u16_key_list(const std::string& val) {
    std::vector<uint16_t> out;
    size_t pos = 0;
    while (pos < val.size() && out.size() < kMaxSellExcludeItemKeys) {
        while (pos < val.size() &&
               (val[pos] == ',' || std::isspace(static_cast<unsigned char>(val[pos])))) {
            ++pos;
        }
        if (pos >= val.size()) {
            break;
        }
        size_t end = pos;
        while (end < val.size() &&
               val[end] != ',' && !std::isspace(static_cast<unsigned char>(val[end]))) {
            ++end;
        }
        const std::string tok = val.substr(pos, end - pos);
        const uint32_t parsed = parse_u32(tok, 0xFFFFFFFFu);
        if (parsed < 0xFFFFu) {
            out.push_back(static_cast<uint16_t>(parsed));
        }
        pos = end;
    }
    return out;
}

std::string format_u16_key_list(const std::vector<uint16_t>& keys) {
    std::string out;
    for (size_t i = 0; i < keys.size(); ++i) {
        if (i > 0) {
            out.push_back(',');
        }
        out += std::to_string(static_cast<unsigned>(keys[i]));
    }
    return out;
}

float parse_f32(const std::string& val, float fallback) {
    if (val.empty()) return fallback;
    if (std::isspace(static_cast<unsigned char>(val[0])) || val[0] == '+') {
        return fallback;
    }
    float parsed = 0.0f;
    const char* begin = val.data();
    const char* end = val.data() + val.size();
    const auto res = std::from_chars(begin, end, parsed);
    if (res.ec != std::errc{} || res.ptr != end || !std::isfinite(parsed)) {
        return fallback;
    }
    return parsed;
}

std::string format_hotkey(uint32_t vk) {
    return hotkey_name(vk);
}

} // namespace

bool is_bindable_hotkey_vk(uint32_t chord) noexcept {
    if (chord == 0u || (chord & ~(nax::hk::kVkMask | nax::hk::kModMask)) != 0u) {
        return false;
    }
    const uint32_t vk = nax::hk::chord_vk(chord);
    const uint32_t mods = nax::hk::chord_mods(chord);
    if (vk == 0u || vk > 0xFEu) {
        return false;
    }
    if (mods == nax::hk::kModAlt && vk == VK_F4) {
        return false;
    }
    if ((mods & (nax::hk::kModCtrl | nax::hk::kModAlt)) == (nax::hk::kModCtrl | nax::hk::kModAlt) && vk == VK_DELETE) {
        return false;
    }
    if (mods != 0u && (vk == VK_TAB || vk == VK_RETURN || vk == VK_SPACE || vk == VK_BACK)) {
        return false;
    }
    switch (vk) {
        case VK_LBUTTON:
        case VK_RBUTTON:
        case VK_CANCEL:
        case VK_ESCAPE:
        case VK_SHIFT:
        case VK_CONTROL:
        case VK_MENU:
        case VK_LSHIFT:
        case VK_RSHIFT:
        case VK_LCONTROL:
        case VK_RCONTROL:
        case VK_LMENU:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
            return false;
        default:
            return true;
    }
}

uint32_t parse_hotkey_name(std::string_view text, uint32_t fallback) noexcept {
    try {
        const std::string trimmed = trim(text);
        if (trimmed.empty()) {
            return fallback;
        }
        const std::string whole_low = to_lower(trimmed);
        if (whole_low == "none" || whole_low == "off" || whole_low == "disabled" ||
            whole_low == "unbound" || whole_low == "keine" || whole_low == "0") {
            return 0u;
        }

        // Accept direct numeric VK or packed chord (e.g. 0x47, 119, 0x00020071).
        const uint32_t direct_num = parse_u32(trimmed, 0xFFFFFFFFu);
        if (direct_num != 0xFFFFFFFFu) {
            if (direct_num == 0u || is_bindable_hotkey_vk(direct_num)) {
                return direct_num;
            }
            return fallback;
        }

        // Peel optional modifier prefixes separated by '+', whitespace, or '-' (e.g. "Alt+F2", "Ctrl + Shift + G", "Alt F2").
        uint32_t mods = 0u;
        std::string remaining = trimmed;
        for (;;) {
            const size_t sep = remaining.find_first_of("+ \t-");
            if (sep == std::string::npos) {
                break;
            }
            const std::string head = to_lower(trim(remaining.substr(0, sep)));
            uint32_t mod_bit = 0u;
            if (!nax::hk::parse_modifier_token(head, mod_bit)) {
                break;
            }
            mods |= mod_bit;
            size_t next = sep + 1;
            while (next < remaining.size() &&
                   (remaining[next] == '+' || remaining[next] == '-' ||
                    std::isspace(static_cast<unsigned char>(remaining[next])))) {
                ++next;
            }
            remaining = remaining.substr(next);
        }

        if (remaining.empty()) {
            return fallback; // Reject modifier-only strings.
        }

        std::string low;
        low.reserve(remaining.size());
        for (char c : remaining) {
            if (!std::isspace(static_cast<unsigned char>(c)) && c != '_' && c != '-') {
                low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }
        }
        if (low.empty()) {
            return fallback;
        }

        uint32_t base_vk = 0u;
        // Single ASCII letter A..Z
        if (low.size() == 1 && low[0] >= 'a' && low[0] <= 'z') {
            base_vk = static_cast<uint32_t>('A' + (low[0] - 'a'));
        }
        // Top-row digits as D0..D9, Digit0..Digit9, Key0..Key9, or single digit with modifiers (e.g. Alt+1)
        else if ((low.size() == 1 && low[0] >= '0' && low[0] <= '9' && mods != 0u) ||
                 (low.size() == 2 && low[0] == 'd' && low[1] >= '0' && low[1] <= '9') ||
                 (low.size() == 6 && low.rfind("digit", 0) == 0 && low[5] >= '0' && low[5] <= '9') ||
                 (low.size() == 4 && low.rfind("key", 0) == 0 && low[3] >= '0' && low[3] <= '9')) {
            base_vk = static_cast<uint32_t>('0' + (low.back() - '0'));
        }
        // Function keys F1..F24
        else if (low.size() >= 2 && low.size() <= 3 && low[0] == 'f') {
            const uint32_t fn_num = parse_u32(low.substr(1), 0u);
            if (fn_num >= 1u && fn_num <= 24u) {
                base_vk = static_cast<uint32_t>(VK_F1 + (fn_num - 1u));
            }
        }
        // Numpad digits Num0..Num9 / Numpad0..Numpad9
        else if ((low.size() == 4 && low.rfind("num", 0) == 0 && low[3] >= '0' && low[3] <= '9') ||
                 (low.size() == 7 && low.rfind("numpad", 0) == 0 && low[6] >= '0' && low[6] <= '9')) {
            base_vk = static_cast<uint32_t>(VK_NUMPAD0 + (low.back() - '0'));
        }
        // Common aliases (EN + DE)
        else if (low == "ins" || low == "einfg") base_vk = VK_INSERT;
        else if (low == "del" || low == "entf") base_vk = VK_DELETE;
        else if (low == "pos1") base_vk = VK_HOME;
        else if (low == "ende") base_vk = VK_END;
        else if (low == "pgup" || low == "bildup") base_vk = VK_PRIOR;
        else if (low == "pgdn" || low == "pgdown" || low == "bilddown") base_vk = VK_NEXT;
        else if (low == "leertaste") base_vk = VK_SPACE;
        else if (low == "return") base_vk = VK_RETURN;
        else if (low == "m3" || low == "mouse3" || low == "maus3" || low == "mbutton" || low == "mausmitte") base_vk = VK_MBUTTON;
        else if (low == "m4" || low == "maus4" || low == "xbutton1" || low == "xb1") base_vk = VK_XBUTTON1;
        else if (low == "m5" || low == "maus5" || low == "xbutton2" || low == "xb2") base_vk = VK_XBUTTON2;
        else if (low == "tilde") base_vk = 0xC0u;
        else {
            for (const auto& entry : kNamedHotkeys) {
                if (low == to_lower(entry.canonical)) {
                    base_vk = entry.vk;
                    break;
                }
            }
            if (base_vk == 0u) {
                const uint32_t parsed_base = parse_u32(remaining, 0xFFFFFFFFu);
                if (parsed_base > 0u && parsed_base <= 0xFEu) {
                    base_vk = parsed_base;
                }
            }
        }

        if (base_vk == 0u) {
            return fallback;
        }
        const uint32_t chord = nax::hk::make_chord(base_vk, mods);
        return is_bindable_hotkey_vk(chord) ? chord : fallback;
    } catch (...) {
        return fallback;
    }
}

std::string hotkey_name(uint32_t chord) {
    const uint32_t vk = nax::hk::chord_vk(chord);
    if (vk == 0u) {
        return "None";
    }
    const std::string prefix = nax::hk::format_modifier_prefix(nax::hk::chord_mods(chord));
    if (vk >= 'A' && vk <= 'Z') {
        return prefix + std::string(1, static_cast<char>(vk));
    }
    if (vk >= '0' && vk <= '9') {
        return prefix + std::string("D") + static_cast<char>(vk);
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return prefix + "F" + std::to_string(1u + (vk - VK_F1));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return prefix + "Num" + std::to_string(vk - VK_NUMPAD0);
    }
    for (const auto& entry : kNamedHotkeys) {
        if (entry.vk == vk) {
            return prefix + entry.canonical;
        }
    }
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << prefix << "0x" << std::uppercase << std::hex << vk;
    return oss.str();
}

std::wstring hotkey_wide_name(uint32_t chord, UiLanguage lang) {
    const bool de = (lang == UiLanguage::German);
    const uint32_t vk = nax::hk::chord_vk(chord);
    if (vk == 0u) {
        return de ? L"Keine" : L"None";
    }
    const uint32_t mods = nax::hk::chord_mods(chord);
    std::wstring prefix;
    if ((mods & nax::hk::kModCtrl) != 0u) prefix += de ? L"Strg+" : L"Ctrl+";
    if ((mods & nax::hk::kModAlt) != 0u) prefix += L"Alt+";
    if ((mods & nax::hk::kModShift) != 0u) prefix += L"Shift+";
    if (vk >= 'A' && vk <= 'Z') {
        return prefix + std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= '0' && vk <= '9') {
        return prefix + std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return prefix + L"F" + std::to_wstring(1u + (vk - VK_F1));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return prefix + L"Num" + std::to_wstring(vk - VK_NUMPAD0);
    }
    for (const auto& entry : kNamedHotkeys) {
        if (entry.vk == vk) {
            return prefix + (de ? entry.wide_de : entry.wide_en);
        }
    }
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"0x%02X", vk);
    return prefix + buf;
}

const char* rarity_label(uint8_t rarity) noexcept {
    switch (rarity) {
        case kMinRarityAll: return "All (Common+)";
        case kMinRarityUncommon: return "Uncommon+";
        case kMinRarityRare: return "Rare+";
        case kMinRarityEpic: return "Epic+";
        case kMinRarityLegendary: return "Legendary+";
        case kMinRarityMythic: return "Mythic";
        default: return "All (Common+)";
    }
}

const char* sell_rule_label(uint8_t rule) noexcept {
    switch (rule) {
        case kSellRuleUseDefault: return "Default";
        case kSellBelowOff: return "Keep All";
        case kSellBelowUncommon: return "< Uncommon";
        case kSellBelowRare: return "< Rare";
        case kSellBelowEpic: return "< Epic";
        case kSellBelowLegendary: return "< Legendary";
        case kSellBelowMythic: return "< Mythic";
        case kSellBelowAll: return "Sell All";
        default: return "Keep All";
    }
}

const char* language_code(UiLanguage lang) noexcept {
    return (lang == UiLanguage::German) ? "de" : "en";
}

void clamp_config(AutoLootConfig& cfg) noexcept {
    if (!std::isfinite(cfg.range_meters)) cfg.range_meters = 25.0f;
    cfg.range_meters = std::clamp(cfg.range_meters, 1.0f, 200.0f);

    cfg.scan_interval_ms = std::clamp(cfg.scan_interval_ms, 50u, 5000u);
    cfg.actor_cooldown_ms = std::clamp(cfg.actor_cooldown_ms, 200u, 30000u);
    cfg.max_loots_per_tick = std::clamp(cfg.max_loots_per_tick, 1u, 32u);

    if (!std::isfinite(cfg.units_per_meter) || cfg.units_per_meter < 0.0f) {
        cfg.units_per_meter = 0.0f;
    } else if (cfg.units_per_meter > 10000.0f) {
        cfg.units_per_meter = 10000.0f;
    }

    if (cfg.min_rarity > kMaxRarityValue) {
        cfg.min_rarity = kMaxRarityValue;
    }

    cfg.sell_interval_ms = std::clamp(cfg.sell_interval_ms, 250u, 10000u);
    cfg.max_sells_per_tick = std::clamp(cfg.max_sells_per_tick, 1u, 16u);
    if (cfg.inventory_free_slot_reserve > 20u) {
        cfg.inventory_free_slot_reserve = 20u;
    }

    if (cfg.sell_equipment_below_refinement > 20u) {
        cfg.sell_equipment_below_refinement = 20u;
    }

    if (cfg.sell_default_below_rarity > kMaxSellBelowValue) {
        cfg.sell_default_below_rarity = kSellBelowOff;
    }
    auto clamp_override = [](uint8_t& r) noexcept {
        if (r != kSellRuleUseDefault && r > kMaxSellBelowValue) {
            r = kSellRuleUseDefault;
        }
    };
    clamp_override(cfg.sell_equipment_below_rarity);
    clamp_override(cfg.sell_edibles_below_rarity);
    clamp_override(cfg.sell_materials_below_rarity);
    clamp_override(cfg.sell_critters_below_rarity);
    clamp_override(cfg.sell_fish_below_rarity);
    clamp_override(cfg.sell_tools_below_rarity);
    if (cfg.sell_sockets_below_rarity != kSellRuleUseDefault &&
        cfg.sell_sockets_below_rarity > kMaxSellBelowValue) {
        cfg.sell_sockets_below_rarity = kSellBelowOff;
    }
    clamp_override(cfg.sell_housing_below_rarity);
    clamp_override(cfg.sell_junk_below_rarity);

    cfg.sell_exclude_item_keys.erase(
        std::remove(cfg.sell_exclude_item_keys.begin(), cfg.sell_exclude_item_keys.end(), static_cast<uint16_t>(0xFFFFu)),
        cfg.sell_exclude_item_keys.end());
    std::sort(cfg.sell_exclude_item_keys.begin(), cfg.sell_exclude_item_keys.end());
    cfg.sell_exclude_item_keys.erase(
        std::unique(cfg.sell_exclude_item_keys.begin(), cfg.sell_exclude_item_keys.end()),
        cfg.sell_exclude_item_keys.end());
    if (cfg.sell_exclude_item_keys.size() > kMaxSellExcludeItemKeys) {
        cfg.sell_exclude_item_keys.resize(kMaxSellExcludeItemKeys);
    }

    // Menu hotkey must always remain safely bindable (never 0/None, LMB/RMB, Esc, or bare modifier).
    if (!is_bindable_hotkey_vk(cfg.hotkey_menu)) cfg.hotkey_menu = 0x2Du;
    auto sanitize_action_hotkey = [](uint32_t& vk, uint32_t fallback) noexcept {
        if (vk != 0u && !is_bindable_hotkey_vk(vk)) {
            vk = fallback;
        }
    };
    sanitize_action_hotkey(cfg.hotkey_toggle, 0x76u);
    sanitize_action_hotkey(cfg.hotkey_instant_sweep, 0x77u);
    sanitize_action_hotkey(cfg.hotkey_cycle_range, 0x78u);
    sanitize_action_hotkey(cfg.hotkey_dump_nearby, 0x79u);
    sanitize_action_hotkey(cfg.hotkey_sell_now, 0x7Au);

    // Deduplicate non-zero hotkeys with priority: menu > toggle > sweep > range > dump > sell.
    uint32_t* hk_ptrs[6] = {
        &cfg.hotkey_menu,
        &cfg.hotkey_toggle,
        &cfg.hotkey_instant_sweep,
        &cfg.hotkey_cycle_range,
        &cfg.hotkey_dump_nearby,
        &cfg.hotkey_sell_now,
    };
    for (int i = 0; i < 6; ++i) {
        if (*hk_ptrs[i] == 0u) continue;
        for (int j = i + 1; j < 6; ++j) {
            if (*hk_ptrs[j] == *hk_ptrs[i]) {
                *hk_ptrs[j] = 0u;
            }
        }
    }

    if (cfg.ui_language != UiLanguage::English && cfg.ui_language != UiLanguage::German) {
        cfg.ui_language = UiLanguage::English;
    }
    const std::string norm_code = normalize_language_code(cfg.ui_language_code);
    if (norm_code.empty()) {
        cfg.ui_language_code = language_code(cfg.ui_language);
    } else if (norm_code == "de") {
        cfg.ui_language = UiLanguage::German;
        cfg.ui_language_code = "de";
    } else if (norm_code == "en") {
        cfg.ui_language = UiLanguage::English;
        cfg.ui_language_code = "en";
    } else {
        cfg.ui_language = UiLanguage::English;
        cfg.ui_language_code = norm_code;
    }
}

AutoLootConfig parse_config_text(std::string_view text) {
    // Strip UTF-8 BOM if present at the start of the file.
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.remove_prefix(3);
    }

    AutoLootConfig cfg;
    bool seen_loot_furniture = false;
    bool seen_loot_herbs = false;
    bool seen_loot_ores_and_wood = false;
    bool seen_loot_insects = false;
    bool seen_loot_birds = false;
    bool seen_loot_fish = false;
    bool seen_sell_materials = false;
    bool seen_sell_critters = false;
    bool seen_sell_fish = false;
    bool seen_sell_tools = false;
    std::istringstream iss{std::string(text)};
    std::string line;
    while (std::getline(iss, line)) {
        // Strip comments (# or ;)
        const size_t comment_pos = line.find_first_of(";#");
        if (comment_pos != std::string::npos) {
            line.erase(comment_pos);
        }
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed.front() == '[') {
            continue;
        }
        const size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = to_lower(trim(trimmed.substr(0, eq)));
        const std::string val = trim(trimmed.substr(eq + 1));

        if (key == "enabled") cfg.enabled = parse_bool(val, cfg.enabled);
        else if (key == "rangemeters") cfg.range_meters = parse_f32(val, cfg.range_meters);
        else if (key == "scanintervalms") cfg.scan_interval_ms = parse_u32(val, cfg.scan_interval_ms);
        else if (key == "actorcooldownms") cfg.actor_cooldown_ms = parse_u32(val, cfg.actor_cooldown_ms);
        else if (key == "maxlootspertick") cfg.max_loots_per_tick = parse_u32(val, cfg.max_loots_per_tick);
        else if (key == "unitspermeter") cfg.units_per_meter = parse_f32(val, cfg.units_per_meter);
        else if (key == "lootdeadbodies") cfg.loot_dead_bodies = parse_bool(val, cfg.loot_dead_bodies);
        else if (key == "lootgrounditems") cfg.loot_ground_items = parse_bool(val, cfg.loot_ground_items);
        else if (key == "lootfurniture") {
            cfg.loot_furniture = parse_bool(val, cfg.loot_furniture);
            seen_loot_furniture = true;
        } else if (key == "lootherbs") {
            cfg.loot_herbs = parse_bool(val, cfg.loot_herbs);
            seen_loot_herbs = true;
        } else if (key == "lootoresandwood") {
            cfg.loot_ores_and_wood = parse_bool(val, cfg.loot_ores_and_wood);
            seen_loot_ores_and_wood = true;
        } else if (key == "lootunminedoreveins") {
            cfg.loot_unmined_ore_veins = parse_bool(val, cfg.loot_unmined_ore_veins);
        } else if (key == "lootdroppeditemsonly" || key == "droppeditemsonly") {
            cfg.loot_dropped_items_only = parse_bool(val, cfg.loot_dropped_items_only);
        } else if (key == "lootgatherables") cfg.loot_gatherables = parse_bool(val, cfg.loot_gatherables);
        else if (key == "lootinsects") {
            cfg.loot_insects = parse_bool(val, cfg.loot_insects);
            seen_loot_insects = true;
        } else if (key == "lootcritters") cfg.loot_critters = parse_bool(val, cfg.loot_critters);
        else if (key == "lootbirds") {
            cfg.loot_birds = parse_bool(val, cfg.loot_birds);
            seen_loot_birds = true;
        } else if (key == "lootfish") {
            cfg.loot_fish = parse_bool(val, cfg.loot_fish);
            seen_loot_fish = true;
        } else if (key == "autobutcherbirds") {
            cfg.auto_butcher_birds = parse_bool(val, cfg.auto_butcher_birds);
        } else if (key == "autoopenlootbags") {
            cfg.auto_open_loot_bags = parse_bool(val, cfg.auto_open_loot_bags);
        } else if (key == "autoreaddocuments") {
            cfg.auto_read_documents = parse_bool(val, cfg.auto_read_documents);
        }
        else if (key == "minrarity") cfg.min_rarity = parse_rarity(val, cfg.min_rarity);
        else if (key == "stopwheninventoryfull") cfg.stop_when_inventory_full = parse_bool(val, cfg.stop_when_inventory_full);
        else if (key == "inventoryfreeslotreserve" || key == "freeslotreserve") {
            cfg.inventory_free_slot_reserve = parse_u32(val, cfg.inventory_free_slot_reserve);
        } else if (key == "suppresslootnotifications") {
            cfg.suppress_loot_notifications = parse_bool(val, cfg.suppress_loot_notifications);
        } else if (key == "protectreleasedcreatures" || key == "protectplacedcreatures") {
            cfg.protect_released_creatures = parse_bool(val, cfg.protect_released_creatures);
        } else if (key == "pausenearplayerhousing" || key == "pausenearhousing") {
            cfg.pause_near_player_housing = parse_bool(val, cfg.pause_near_player_housing);
        }
        else if (key == "allowstealing") cfg.allow_stealing = parse_bool(val, cfg.allow_stealing);
        else if (key == "requirepickupinteractionforgatherables") {
            cfg.require_pickup_interaction_for_gatherables =
                parse_bool(val, cfg.require_pickup_interaction_for_gatherables);
        } else if (key == "autosellenabled") cfg.auto_sell_enabled = parse_bool(val, cfg.auto_sell_enabled);
        else if (key == "protecttoolsandutility") cfg.protect_tools_and_utility = parse_bool(val, cfg.protect_tools_and_utility);
        else if (key == "protectactivequestitems") cfg.protect_active_quest_items = parse_bool(val, cfg.protect_active_quest_items);
        else if (key == "protectcampdonationitems") cfg.protect_camp_donation_items = parse_bool(val, cfg.protect_camp_donation_items);
        else if (key == "protectromancegiftitems") cfg.protect_romance_gift_items = parse_bool(val, cfg.protect_romance_gift_items);
        else if (key == "keepbestequipmentpertype") cfg.keep_best_equipment_per_type = parse_bool(val, cfg.keep_best_equipment_per_type);
        else if (key == "selllearnedpapers") cfg.sell_learned_papers = parse_bool(val, cfg.sell_learned_papers);
        else if (key == "sellintervalms") cfg.sell_interval_ms = parse_u32(val, cfg.sell_interval_ms);
        else if (key == "maxsellspertick") cfg.max_sells_per_tick = parse_u32(val, cfg.max_sells_per_tick);
        else if (key == "selldefaultbelowrarity") {
            cfg.sell_default_below_rarity = parse_sell_rule(val, cfg.sell_default_below_rarity, false);
        } else if (key == "sellequipmentbelowrarity") {
            cfg.sell_equipment_below_rarity = parse_sell_rule(val, cfg.sell_equipment_below_rarity, true);
        } else if (key == "sellequipmentbelowrefinement" || key == "sellequipmentmaxrefinement") {
            const uint32_t parsed = parse_u32(val, cfg.sell_equipment_below_refinement);
            cfg.sell_equipment_below_refinement = static_cast<uint8_t>(parsed > 20u ? 20u : parsed);
        } else if (key == "sellediblesbelowrarity") {
            cfg.sell_edibles_below_rarity = parse_sell_rule(val, cfg.sell_edibles_below_rarity, true);
        } else if (key == "sellmaterialsbelowrarity") {
            cfg.sell_materials_below_rarity = parse_sell_rule(val, cfg.sell_materials_below_rarity, true);
            seen_sell_materials = true;
        } else if (key == "sellcrittersbelowrarity") {
            cfg.sell_critters_below_rarity = parse_sell_rule(val, cfg.sell_critters_below_rarity, true);
            seen_sell_critters = true;
        } else if (key == "sellfishbelowrarity") {
            cfg.sell_fish_below_rarity = parse_sell_rule(val, cfg.sell_fish_below_rarity, true);
            seen_sell_fish = true;
        } else if (key == "selltoolsbelowrarity") {
            cfg.sell_tools_below_rarity = parse_sell_rule(val, cfg.sell_tools_below_rarity, true);
            seen_sell_tools = true;
        } else if (key == "sellsocketsbelowrarity") {
            cfg.sell_sockets_below_rarity = parse_sell_rule(val, cfg.sell_sockets_below_rarity, true);
        } else if (key == "sellhousingbelowrarity") {
            cfg.sell_housing_below_rarity = parse_sell_rule(val, cfg.sell_housing_below_rarity, true);
        } else if (key == "selljunkbelowrarity") {
            cfg.sell_junk_below_rarity = parse_sell_rule(val, cfg.sell_junk_below_rarity, true);
        } else if (key == "donateequipmenttocamp") {
            cfg.donate_equipment_to_camp = parse_bool(val, cfg.donate_equipment_to_camp);
        } else if (key == "donateediblestocamp") {
            cfg.donate_edibles_to_camp = parse_bool(val, cfg.donate_edibles_to_camp);
        } else if (key == "donatematerialstocamp") {
            cfg.donate_materials_to_camp = parse_bool(val, cfg.donate_materials_to_camp);
        } else if (key == "donatecritterstocamp") {
            cfg.donate_critters_to_camp = parse_bool(val, cfg.donate_critters_to_camp);
        } else if (key == "donatefishtocamp") {
            cfg.donate_fish_to_camp = parse_bool(val, cfg.donate_fish_to_camp);
        } else if (key == "donatetoolstocamp") {
            cfg.donate_tools_to_camp = parse_bool(val, cfg.donate_tools_to_camp);
        } else if (key == "donatesocketstocamp") {
            cfg.donate_sockets_to_camp = parse_bool(val, cfg.donate_sockets_to_camp);
        } else if (key == "donatehousingtocamp") {
            cfg.donate_housing_to_camp = parse_bool(val, cfg.donate_housing_to_camp);
        } else if (key == "donatejunktocamp") {
            cfg.donate_junk_to_camp = parse_bool(val, cfg.donate_junk_to_camp);
        } else if (key == "sellexcludeitemkeys") {
            cfg.sell_exclude_item_keys = parse_u16_key_list(val);
        } else if (key == "hotkeymenu") cfg.hotkey_menu = parse_hotkey(val, cfg.hotkey_menu);
        else if (key == "hotkeytoggle") cfg.hotkey_toggle = parse_hotkey(val, cfg.hotkey_toggle);
        else if (key == "hotkeyinstantsweep") cfg.hotkey_instant_sweep = parse_hotkey(val, cfg.hotkey_instant_sweep);
        else if (key == "hotkeycyclerange") cfg.hotkey_cycle_range = parse_hotkey(val, cfg.hotkey_cycle_range);
        else if (key == "hotkeydumpnearby") cfg.hotkey_dump_nearby = parse_hotkey(val, cfg.hotkey_dump_nearby);
        else if (key == "hotkeysellnow") cfg.hotkey_sell_now = parse_hotkey(val, cfg.hotkey_sell_now);
        else if (key == "language") parse_language_setting(val, cfg.ui_language, cfg.ui_language_code);
        else if (key == "audiofeedback") cfg.audio_feedback = parse_bool(val, cfg.audio_feedback);
        else if (key == "debuglogging") cfg.debug_logging = parse_bool(val, cfg.debug_logging);
    }

    if (!seen_loot_furniture) {
        cfg.loot_furniture = cfg.loot_ground_items;
    }
    if (!seen_loot_herbs) {
        cfg.loot_herbs = cfg.loot_gatherables;
    }
    if (!seen_loot_ores_and_wood) {
        cfg.loot_ores_and_wood = cfg.loot_gatherables;
    }
    if (!seen_loot_insects) {
        // Legacy INI upgrade safety: inherit LootCritters when LootInsects is absent.
        cfg.loot_insects = cfg.loot_critters;
    }
    if (!seen_loot_birds) {
        cfg.loot_birds = cfg.loot_critters;
    }
    if (!seen_loot_fish) {
        // Legacy INI upgrade safety: if an existing NaxAutoLoot.ini predates LootFish,
        // inherit LootCritters so disabling critters never silently re-enables live fish looting.
        cfg.loot_fish = cfg.loot_critters;
    }
    if (seen_sell_materials) {
        // Legacy INI upgrade safety: if an existing INI set SellMaterialsBelowRarity before
        // Critters, Fish, and Tools were split out, inherit that rule for any unspecified split key.
        if (!seen_sell_critters) cfg.sell_critters_below_rarity = cfg.sell_materials_below_rarity;
        if (!seen_sell_fish) cfg.sell_fish_below_rarity = cfg.sell_materials_below_rarity;
        if (!seen_sell_tools) cfg.sell_tools_below_rarity = cfg.sell_materials_below_rarity;
    }
    clamp_config(cfg);
    return cfg;
}

std::string build_default_config_ini(const AutoLootConfig& cfg) {
    AutoLootConfig clamped = cfg;
    clamp_config(clamped);

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "; Nax-AutoLoot Configuration\n"
        << "; Changes to this file are hot-reloaded automatically while playing.\n"
        << "; Press Insert in-game to open the settings overlay menu.\n\n"
        << "[General]\n"
        << "Enabled=" << (clamped.enabled ? 1 : 0) << "\n"
        << "; Loot radius in meters (1.0 to 200.0).\n"
        << "RangeMeters=" << clamped.range_meters << "\n"
        << "; Scan interval in milliseconds (50 to 5000).\n"
        << "ScanIntervalMs=" << clamped.scan_interval_ms << "\n"
        << "; Minimum delay in milliseconds before retrying the same actor (200 to 30000).\n"
        << "ActorCooldownMs=" << clamped.actor_cooldown_ms << "\n"
        << "; Maximum loot actions dispatched per tick (1 to 32).\n"
        << "MaxLootsPerTick=" << clamped.max_loots_per_tick << "\n"
        << "; Engine world units per meter (0 = auto-detect from engine).\n"
        << "UnitsPerMeter=" << clamped.units_per_meter << "\n"
        << "; In-game overlay menu language (en = English, de = Deutsch, or any NaxAutoLoot_lang\\<code>.ini file such as pt-br).\n"
        << "Language=" << clamped.ui_language_code << "\n"
        << "AudioFeedback=" << (clamped.audio_feedback ? 1 : 0) << "\n"
        << "DebugLogging=" << (clamped.debug_logging ? 1 : 0) << "\n\n"
        << "[Categories]\n"
        << "; Loot defeated enemies and animal carcasses.\n"
        << "LootDeadBodies=" << (clamped.loot_dead_bodies ? 1 : 0) << "\n"
        << "; Pick up ground items, dropped gear, pouches, and loose loot.\n"
        << "LootGroundItems=" << (clamped.loot_ground_items ? 1 : 0) << "\n"
        << "; Pick up furniture and housing decoration items.\n"
        << "LootFurniture=" << (clamped.loot_furniture ? 1 : 0) << "\n"
        << "; Collect gatherable herbs, plants, mushrooms, fruits, and crops.\n"
        << "LootHerbs=" << (clamped.loot_herbs ? 1 : 0) << "\n"
        << "; Collect gatherable ores, stone, timber, and fallen branches.\n"
        << "LootOresAndWood=" << (clamped.loot_ores_and_wood ? 1 : 0) << "\n"
        << "; Opt-in (default 0): extract unmined ore veins (/00_common/collect/mine/) without using a pickaxe.\n"
        << "LootUnminedOreVeins=" << (clamped.loot_unmined_ore_veins ? 1 : 0) << "\n"
        << "; Opt-in (default 0): only loot corpses and dynamically dropped items (slain enemies / broken objects), skipping static camp items, gatherables, and critters.\n"
        << "LootDroppedItemsOnly=" << (clamped.loot_dropped_items_only ? 1 : 0) << "\n"
        << "; Collect other world gatherables and supplies (baskets, dried fish, ceramics, etc.).\n"
        << "LootGatherables=" << (clamped.loot_gatherables ? 1 : 0) << "\n"
        << "; Catch live insects and butterflies directly into inventory (independent from small land animals).\n"
        << "LootInsects=" << (clamped.loot_insects ? 1 : 0) << "\n"
        << "; Catch live small land animals and amphibians directly into inventory.\n"
        << "LootCritters=" << (clamped.loot_critters ? 1 : 0) << "\n"
        << "; Catch live birds directly into inventory (set 0 to leave birds alone).\n"
        << "LootBirds=" << (clamped.loot_birds ? 1 : 0) << "\n"
        << "; Catch live swimming fish and aquatic critters directly into inventory (set 0 to use your fishing rod).\n"
        << "LootFish=" << (clamped.loot_fish ? 1 : 0) << "\n"
        << "; Opt-in (default 0): automatically butcher collected birds in Main Inventory so you do not have to butcher them one by one.\n"
        << "AutoButcherBirds=" << (clamped.auto_butcher_birds ? 1 : 0) << "\n"
        << "; Opt-in (default 0): automatically open lootable satchels, small bags, coin packs, and ammo packs in Main Inventory.\n"
        << "AutoOpenLootBags=" << (clamped.auto_open_loot_bags ? 1 : 0) << "\n"
        << "; Opt-in (default 0): automatically learn unread knowledge from books, papers, notes, and recipes in Main Inventory (pairs with SellLearnedPapers=1 to auto-sell them afterward).\n"
        << "AutoReadDocuments=" << (clamped.auto_read_documents ? 1 : 0) << "\n\n"
        << "[Filters]\n"
        << "; Minimum item rarity for items with known rarity (0=All, 1=Uncommon+, 2=Rare+, 3=Epic+, 4=Legendary+, 5=Mythic).\n"
        << "MinRarity=" << static_cast<unsigned>(clamped.min_rarity) << "\n\n"
        << "[Safety]\n"
        << "; Keep 1 to pause auto-looting when the main inventory reaches its slot limit.\n"
        << "StopWhenInventoryFull=" << (clamped.stop_when_inventory_full ? 1 : 0) << "\n"
        << "; Number of free inventory slots kept open when StopWhenInventoryFull=1 (0 to 20, default 2) so quest rewards never stall cutscenes.\n"
        << "InventoryFreeSlotReserve=" << clamped.inventory_free_slot_reserve << "\n"
        << "; Opt-in (default 0): suppress and clear the in-game ItemLog loot notification popups.\n"
        << "SuppressLootNotifications=" << (clamped.suppress_loot_notifications ? 1 : 0) << "\n"
        << "; Keep 1 (default 1): exclude player-placed housing fish/insects/animals and prevent re-collecting creatures released from inventory.\n"
        << "ProtectReleasedCreatures=" << (clamped.protect_released_creatures ? 1 : 0) << "\n"
        << "; Keep 1 (default 1): automatically pause auto-looting when near player-owned housing.\n"
        << "PauseNearPlayerHousing=" << (clamped.pause_near_player_housing ? 1 : 0) << "\n"
        << "; Keep 0 to skip stealable town/NPC items and prevent accidental crimes.\n"
        << "AllowStealing=" << (clamped.allow_stealing ? 1 : 0) << "\n"
        << "; Legacy option kept for compatibility. Gatherables and ground items now always require a verified pickup interaction.\n"
        << "RequirePickUpInteractionForGatherables=" << (clamped.require_pickup_interaction_for_gatherables ? 1 : 0) << "\n\n"
        << "[AutoSell]\n"
        << "; Sells matching main-inventory items anywhere using authentic merchant + reputation pricing.\n"
        << "; Protected items (equipped, locked, quest, keys, money, unread/unlinked papers, trade goods) are NEVER sold.\n"
        << "AutoSellEnabled=" << (clamped.auto_sell_enabled ? 1 : 0) << "\n"
        << "; Keep 1 to keep 1 copy of each field tool (Shovel, Pickaxe, Axe, Sickle, Scythe, Rod, Lantern, Torch, Binoculars) while selling duplicates, and protect all Ammo/Bombs/Lures.\n"
        << "ProtectToolsAndUtility=" << (clamped.protect_tools_and_utility ? 1 : 0) << "\n"
        << "; Keep 1 to protect crafting materials and items required by your currently active quests.\n"
        << "ProtectActiveQuestItems=" << (clamped.protect_active_quest_items ? 1 : 0) << "\n"
        << "; Set 1 to protect items that can be donated to Greymane Camp (Camp Money, Food, Wood, Stone, and Weapon supplies).\n"
        << "ProtectCampDonationItems=" << (clamped.protect_camp_donation_items ? 1 : 0) << "\n"
        << "; Keep 1 to protect preferred gifts for marriageable love interests (Witches and other marriageable NPCs) from Auto-Sell and Auto-Donate.\n"
        << "ProtectRomanceGiftItems=" << (clamped.protect_romance_gift_items ? 1 : 0) << "\n"
        << "; Keep 1 to keep at least one highest-quality item of each weapon/gear type (e.g. Spear, Bow, Shield) across equipped + inventory.\n"
        << "KeepBestEquipmentPerType=" << (clamped.keep_best_equipment_per_type ? 1 : 0) << "\n"
        << "; Set 1 to also auto-sell sellable Papers, Books, and Recipes whose linked Knowledge is already learned.\n"
        << "; Unread items, unlinked lore notes, unsellable papers, and QuestPaper/QuestBook/QuestScroll/TreasureMap are always kept.\n"
        << "SellLearnedPapers=" << (clamped.sell_learned_papers ? 1 : 0) << "\n"
        << "; Auto-sell scan interval in milliseconds (250 to 10000).\n"
        << "SellIntervalMs=" << clamped.sell_interval_ms << "\n"
        << "; Maximum inventory slots sold per auto-sell tick (1 to 16).\n"
        << "MaxSellsPerTick=" << clamped.max_sells_per_tick << "\n"
        << "; Thresholds: 0=Keep All, 1=<Uncommon, 2=<Rare, 3=<Epic, 4=<Legendary, 5=<Mythic, 6=Sell All, Default=Inherit.\n"
        << "; Example: SellDefaultBelowRarity=4 (<Legendary) + SellEdiblesBelowRarity=2 (<Rare, keeps Rare+ / higher than Uncommon).\n"
        << "SellDefaultBelowRarity=" << format_sell_rule_ini(clamped.sell_default_below_rarity, false) << "\n"
        << "SellEquipmentBelowRarity=" << format_sell_rule_ini(clamped.sell_equipment_below_rarity, true) << "\n"
        << "; Equipment refinement filter (0=Any, 1=<+1 unrefined only, 2=<+2, ... up to 20; keeps equipment at or above +N).\n"
        << "SellEquipmentBelowRefinement=" << static_cast<unsigned>(clamped.sell_equipment_below_refinement) << "\n"
        << "SellEdiblesBelowRarity=" << format_sell_rule_ini(clamped.sell_edibles_below_rarity, true) << "\n"
        << "SellMaterialsBelowRarity=" << format_sell_rule_ini(clamped.sell_materials_below_rarity, true) << "\n"
        << "SellCrittersBelowRarity=" << format_sell_rule_ini(clamped.sell_critters_below_rarity, true) << "\n"
        << "SellFishBelowRarity=" << format_sell_rule_ini(clamped.sell_fish_below_rarity, true) << "\n"
        << "SellToolsBelowRarity=" << format_sell_rule_ini(clamped.sell_tools_below_rarity, true) << "\n"
        << "; Sockets and Jewels (eItemType 0x4A) are Common (rarity 0), so default is 0 (Keep All).\n"
        << "SellSocketsBelowRarity=" << format_sell_rule_ini(clamped.sell_sockets_below_rarity, true) << "\n"
        << "SellHousingBelowRarity=" << format_sell_rule_ini(clamped.sell_housing_below_rarity, true) << "\n"
        << "SellJunkBelowRarity=" << format_sell_rule_ini(clamped.sell_junk_below_rarity, true) << "\n"
        << "; Per-category Greymane Camp Donation routing (0=Sell for Silver, 1=Donate to Camp via Store_Camp_Storage with Silver fallback).\n"
        << "DonateEquipmentToCamp=" << (clamped.donate_equipment_to_camp ? 1 : 0) << "\n"
        << "DonateEdiblesToCamp=" << (clamped.donate_edibles_to_camp ? 1 : 0) << "\n"
        << "DonateMaterialsToCamp=" << (clamped.donate_materials_to_camp ? 1 : 0) << "\n"
        << "DonateCrittersToCamp=" << (clamped.donate_critters_to_camp ? 1 : 0) << "\n"
        << "DonateFishToCamp=" << (clamped.donate_fish_to_camp ? 1 : 0) << "\n"
        << "DonateToolsToCamp=" << (clamped.donate_tools_to_camp ? 1 : 0) << "\n"
        << "DonateSocketsToCamp=" << (clamped.donate_sockets_to_camp ? 1 : 0) << "\n"
        << "DonateHousingToCamp=" << (clamped.donate_housing_to_camp ? 1 : 0) << "\n"
        << "DonateJunkToCamp=" << (clamped.donate_junk_to_camp ? 1 : 0) << "\n"
        << "; Optional comma-separated ItemKey IDs to always exclude from Auto-Sell (e.g. 32499,32500).\n"
        << "SellExcludeItemKeys=" << format_u16_key_list(clamped.sell_exclude_item_keys) << "\n\n"
        << "[Hotkeys]\n"
        << "; Key names (e.g. Insert, F7, F8, G, V, Mouse4, Mouse5, Num0, None) or Win32 hex VK codes (0x47, 0 = disabled).\n"
        << "; You can also rebind any hotkey live inside the Insert overlay menu under the Hotkeys tab.\n"
        << "HotkeyMenu=" << format_hotkey(clamped.hotkey_menu) << "\n"
        << "HotkeyToggle=" << format_hotkey(clamped.hotkey_toggle) << "\n"
        << "HotkeyInstantSweep=" << format_hotkey(clamped.hotkey_instant_sweep) << "\n"
        << "HotkeyCycleRange=" << format_hotkey(clamped.hotkey_cycle_range) << "\n"
        << "HotkeyDumpNearby=" << format_hotkey(clamped.hotkey_dump_nearby) << "\n"
        << "HotkeySellNow=" << format_hotkey(clamped.hotkey_sell_now) << "\n";
    return oss.str();
}

bool reload_config_file(const std::wstring& path, AutoLootConfig& in_out_cfg) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER pre_size{};
    if (!GetFileSizeEx(h, &pre_size) || pre_size.QuadPart <= 0 || pre_size.QuadPart > (1024LL * 1024LL)) {
        CloseHandle(h);
        return false;
    }

    std::string content(static_cast<size_t>(pre_size.QuadPart), '\0');
    DWORD total_read = 0;
    while (total_read < content.size()) {
        DWORD chunk = 0;
        if (!ReadFile(h, content.data() + total_read, static_cast<DWORD>(content.size() - total_read), &chunk, nullptr)) {
            CloseHandle(h);
            return false;
        }
        if (chunk == 0) {
            break;
        }
        total_read += chunk;
    }

    LARGE_INTEGER post_size{};
    const bool got_post = GetFileSizeEx(h, &post_size) != 0;
    CloseHandle(h);

    if (!got_post || post_size.QuadPart != pre_size.QuadPart || total_read != content.size()) {
        // Reject mid-write partial or racing reads so the caller preserves current settings and retries next tick.
        return false;
    }
    in_out_cfg = parse_config_text(content);
    return true;
}

bool save_config_file(const std::wstring& path, const AutoLootConfig& cfg) {
    if (path.empty()) {
        return false;
    }
    const std::string text = build_default_config_ini(cfg);
    const std::wstring tmp_path = path + L".tmp";

    HANDLE h = CreateFileW(tmp_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool write_ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 &&
                          written == static_cast<DWORD>(text.size());
    const bool flush_ok = write_ok && (FlushFileBuffers(h) != 0);
    CloseHandle(h);

    if (!flush_ok) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    if (!MoveFileExW(tmp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp_path.c_str());
        return false;
    }
    return true;
}

ConfigLoadStatus load_or_create_config_file(const std::wstring& path, AutoLootConfig& out_cfg) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const DWORD err = GetLastError();
        out_cfg = AutoLootConfig{};
        if (err == ERROR_FILE_NOT_FOUND) {
            // Create only when genuinely absent; never overwrite an existing or locked user file.
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                const std::string text = build_default_config_ini(out_cfg);
                DWORD written = 0;
                const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 &&
                                written == static_cast<DWORD>(text.size());
                CloseHandle(h);
                return ok ? ConfigLoadStatus::Created : ConfigLoadStatus::Failed;
            }
        }
        return ConfigLoadStatus::Failed;
    }

    AutoLootConfig parsed = out_cfg;
    if (reload_config_file(path, parsed)) {
        out_cfg = parsed;
        return ConfigLoadStatus::Loaded;
    }
    return ConfigLoadStatus::Failed;
}

float next_range_preset(float current_meters) noexcept {
    constexpr float kPresets[] = {10.0f, 20.0f, 35.0f, 50.0f, 100.0f};
    for (float p : kPresets) {
        if (current_meters < p - 0.5f) {
            return p;
        }
    }
    return kPresets[0];
}

} // namespace nax
