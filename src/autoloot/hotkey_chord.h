#pragma once

#include <windows.h>

#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace nax::hk {

// Packed hotkey chord layout inside a single uint32_t (100% backward-compatible with bare Win32 VK codes):
//   bits  0..15: Win32 virtual-key code (0 = unbound / "None")
//   bit   16:    Ctrl modifier
//   bit   17:    Alt modifier
//   bit   18:    Shift modifier
inline constexpr uint32_t kVkMask   = 0x0000FFFFu;
inline constexpr uint32_t kModCtrl  = 0x00010000u;
inline constexpr uint32_t kModAlt   = 0x00020000u;
inline constexpr uint32_t kModShift = 0x00040000u;
inline constexpr uint32_t kModMask  = kModCtrl | kModAlt | kModShift;

inline constexpr uint32_t chord_vk(uint32_t chord) noexcept {
    return chord & kVkMask;
}

inline constexpr uint32_t chord_mods(uint32_t chord) noexcept {
    return chord & kModMask;
}

inline constexpr uint32_t make_chord(uint32_t vk, uint32_t mods) noexcept {
    const uint32_t clean_vk = vk & kVkMask;
    if (clean_vk == 0u) {
        return 0u;
    }
    return clean_vk | (mods & kModMask);
}

inline constexpr bool is_modifier_vk(uint32_t vk) noexcept {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
}

inline constexpr bool is_safe_base_vk(uint32_t vk) noexcept {
    if (vk == 0u) {
        return true;
    }
    if (is_modifier_vk(vk) ||
        vk == VK_LBUTTON || vk == VK_RBUTTON ||
        vk == VK_ESCAPE || vk == VK_RETURN ||
        vk == VK_SPACE || vk == VK_TAB || vk == VK_BACK ||
        vk == VK_APPS || vk == VK_CAPITAL) {
        return false;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return true;
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return true;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) {
        return true;
    }
    switch (vk) {
        case VK_INSERT:
        case VK_DELETE:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_PAUSE:
        case VK_SCROLL:
        case VK_MBUTTON:
        case VK_XBUTTON1:
        case VK_XBUTTON2:
        case VK_OEM_3:
        case VK_OEM_MINUS:
        case VK_OEM_PLUS:
        case VK_OEM_4:
        case VK_OEM_6:
        case VK_OEM_5:
        case VK_OEM_1:
        case VK_OEM_7:
        case VK_OEM_COMMA:
        case VK_OEM_PERIOD:
        case VK_OEM_2:
            return true;
        default:
            return false;
    }
}

inline constexpr bool is_safe_hotkey_chord(uint32_t chord) noexcept {
    if (chord == 0u) {
        return true; // Unbound ("None")
    }
    if ((chord & ~(kVkMask | kModMask)) != 0u) {
        return false;
    }
    const uint32_t vk = chord_vk(chord);
    const uint32_t mods = chord_mods(chord);
    if (vk == 0u || !is_safe_base_vk(vk)) {
        return false;
    }
    // Never allow OS-level window-close or secure-attention combos.
    if (mods == kModAlt && vk == VK_F4) {
        return false;
    }
    if ((mods & (kModCtrl | kModAlt)) == (kModCtrl | kModAlt) && vk == VK_DELETE) {
        return false;
    }
    return true;
}

inline std::string_view trim_sv(std::string_view s) noexcept {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

inline std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline bool parse_u32_token(std::string_view raw, uint32_t& out_val) noexcept {
    const std::string_view t = trim_sv(raw);
    if (t.empty()) {
        return false;
    }
    int base = 10;
    std::string_view num = t;
    if (num.size() > 2 && num[0] == '0' && (num[1] == 'x' || num[1] == 'X')) {
        base = 16;
        num.remove_prefix(2);
    }
    if (num.empty()) {
        return false;
    }
    uint32_t parsed = 0;
    const auto [ptr, ec] = std::from_chars(num.data(), num.data() + num.size(), parsed, base);
    if (ec != std::errc{} || ptr != num.data() + num.size()) {
        return false;
    }
    out_val = parsed;
    return true;
}

inline std::string format_base_vk_name(uint32_t vk) {
    if (vk == 0u) {
        return "None";
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return "F" + std::to_string(vk - VK_F1 + 1u);
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return std::string(1, static_cast<char>(vk));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return "Num" + std::to_string(vk - VK_NUMPAD0);
    }
    switch (vk) {
        case VK_INSERT:     return "Insert";
        case VK_DELETE:     return "Delete";
        case VK_HOME:       return "Home";
        case VK_END:        return "End";
        case VK_PRIOR:      return "PageUp";
        case VK_NEXT:       return "PageDown";
        case VK_PAUSE:      return "Pause";
        case VK_SCROLL:     return "ScrollLock";
        case VK_MBUTTON:    return "Mouse3";
        case VK_XBUTTON1:   return "Mouse4";
        case VK_XBUTTON2:   return "Mouse5";
        case VK_MULTIPLY:   return "NumMul";
        case VK_ADD:        return "NumAdd";
        case VK_SUBTRACT:   return "NumSub";
        case VK_DECIMAL:    return "NumDec";
        case VK_DIVIDE:     return "NumDiv";
        case VK_OEM_3:      return "Backtick";
        case VK_OEM_MINUS:  return "Minus";
        case VK_OEM_PLUS:   return "Plus";
        case VK_OEM_4:      return "LeftBracket";
        case VK_OEM_6:      return "RightBracket";
        case VK_OEM_5:      return "Backslash";
        case VK_OEM_1:      return "Semicolon";
        case VK_OEM_7:      return "Quote";
        case VK_OEM_COMMA:  return "Comma";
        case VK_OEM_PERIOD: return "Period";
        case VK_OEM_2:      return "Slash";
        default: {
            char buf[16]{};
            std::snprintf(buf, sizeof(buf), "0x%02X", vk);
            return std::string(buf);
        }
    }
}

inline std::string format_modifier_prefix(uint32_t mods) {
    std::string out;
    if ((mods & kModCtrl) != 0u) {
        out += "Ctrl+";
    }
    if ((mods & kModAlt) != 0u) {
        out += "Alt+";
    }
    if ((mods & kModShift) != 0u) {
        out += "Shift+";
    }
    return out;
}

inline std::wstring format_modifier_prefix_w(uint32_t mods) {
    const std::string s = format_modifier_prefix(mods);
    return std::wstring(s.begin(), s.end());
}

inline std::string format_hotkey_chord(uint32_t chord) {
    const uint32_t vk = chord_vk(chord);
    if (vk == 0u) {
        return "None";
    }
    return format_modifier_prefix(chord_mods(chord)) + format_base_vk_name(vk);
}

inline std::wstring format_hotkey_chord_w(uint32_t chord) {
    const std::string s = format_hotkey_chord(chord);
    return std::wstring(s.begin(), s.end());
}

inline bool parse_modifier_token(const std::string& low, uint32_t& out_mod) noexcept {
    if (low == "ctrl" || low == "control" || low == "lctrl" || low == "rctrl" || low == "strg") {
        out_mod = kModCtrl;
        return true;
    }
    if (low == "alt" || low == "lalt" || low == "ralt" || low == "menu") {
        out_mod = kModAlt;
        return true;
    }
    if (low == "shift" || low == "lshift" || low == "rshift") {
        out_mod = kModShift;
        return true;
    }
    return false;
}

inline bool parse_base_vk_token(const std::string& low, uint32_t& out_vk) noexcept {
    if (low.empty()) {
        return false;
    }
    if (low.size() == 1) {
        const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(low[0])));
        if ((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')) {
            out_vk = static_cast<uint32_t>(ch);
            return is_safe_base_vk(out_vk);
        }
    }
    if (low.size() >= 2 && low[0] == 'f') {
        uint32_t fn = 0;
        if (parse_u32_token(std::string_view(low).substr(1), fn) && fn >= 1u && fn <= 24u) {
            out_vk = static_cast<uint32_t>(VK_F1 + (fn - 1u));
            return true;
        }
    }
    if (low.size() == 2 && low[0] == 'd' && low[1] >= '0' && low[1] <= '9') {
        out_vk = static_cast<uint32_t>(low[1]);
        return true;
    }
    if (low.size() == 4 && low.rfind("num", 0) == 0 && low[3] >= '0' && low[3] <= '9') {
        out_vk = static_cast<uint32_t>(VK_NUMPAD0 + (low[3] - '0'));
        return true;
    }
    if (low.size() == 7 && low.rfind("numpad", 0) == 0 && low[6] >= '0' && low[6] <= '9') {
        out_vk = static_cast<uint32_t>(VK_NUMPAD0 + (low[6] - '0'));
        return true;
    }
    if (low == "insert" || low == "ins")                              { out_vk = VK_INSERT; return true; }
    if (low == "delete" || low == "del")                              { out_vk = VK_DELETE; return true; }
    if (low == "home")                                                { out_vk = VK_HOME; return true; }
    if (low == "end")                                                 { out_vk = VK_END; return true; }
    if (low == "pageup" || low == "pgup")                             { out_vk = VK_PRIOR; return true; }
    if (low == "pagedown" || low == "pgdn")                           { out_vk = VK_NEXT; return true; }
    if (low == "pause")                                               { out_vk = VK_PAUSE; return true; }
    if (low == "scrolllock" || low == "scroll")                       { out_vk = VK_SCROLL; return true; }
    if (low == "mouse3" || low == "mbutton")                          { out_vk = VK_MBUTTON; return true; }
    if (low == "mouse4" || low == "xbutton1")                         { out_vk = VK_XBUTTON1; return true; }
    if (low == "mouse5" || low == "xbutton2")                         { out_vk = VK_XBUTTON2; return true; }
    if (low == "nummul" || low == "multiply")                         { out_vk = VK_MULTIPLY; return true; }
    if (low == "numadd" || low == "add")                              { out_vk = VK_ADD; return true; }
    if (low == "numsub" || low == "subtract")                         { out_vk = VK_SUBTRACT; return true; }
    if (low == "numdec" || low == "decimal")                          { out_vk = VK_DECIMAL; return true; }
    if (low == "numdiv" || low == "divide")                           { out_vk = VK_DIVIDE; return true; }
    if (low == "backtick" || low == "tilde" || low == "oem3" || low == "grave") { out_vk = VK_OEM_3; return true; }
    if (low == "minus" || low == "oemminus")                          { out_vk = VK_OEM_MINUS; return true; }
    if (low == "plus" || low == "equals" || low == "oemplus")         { out_vk = VK_OEM_PLUS; return true; }
    if (low == "leftbracket" || low == "lbracket" || low == "oem4")   { out_vk = VK_OEM_4; return true; }
    if (low == "rightbracket" || low == "rbracket" || low == "oem6")  { out_vk = VK_OEM_6; return true; }
    if (low == "backslash" || low == "oem5")                          { out_vk = VK_OEM_5; return true; }
    if (low == "semicolon" || low == "oem1")                          { out_vk = VK_OEM_1; return true; }
    if (low == "quote" || low == "apostrophe" || low == "oem7")       { out_vk = VK_OEM_7; return true; }
    if (low == "comma" || low == "oemcomma")                          { out_vk = VK_OEM_COMMA; return true; }
    if (low == "period" || low == "dot" || low == "oemperiod")        { out_vk = VK_OEM_PERIOD; return true; }
    if (low == "slash" || low == "oem2")                              { out_vk = VK_OEM_2; return true; }

    uint32_t num_vk = 0;
    if (parse_u32_token(low, num_vk) && num_vk != 0u && num_vk <= 0xFFu && is_safe_base_vk(num_vk)) {
        out_vk = num_vk;
        return true;
    }
    return false;
}

inline bool parse_hotkey_chord(std::string_view raw, uint32_t& out_chord) noexcept {
    const std::string_view trimmed = trim_sv(raw);
    if (trimmed.empty()) {
        return false;
    }
    const std::string whole_low = to_lower_ascii(trimmed);
    if (whole_low == "none" || whole_low == "unbound" || whole_low == "off" ||
        whole_low == "0" || whole_low == "0x0" || whole_low == "0x00") {
        out_chord = 0u;
        return true;
    }

    // Allow direct numeric packed chords (for example 0x00020071) or bare VK numbers (0x71 / 113).
    uint32_t direct_num = 0;
    if (parse_u32_token(whole_low, direct_num) && is_safe_hotkey_chord(direct_num)) {
        out_chord = direct_num;
        return true;
    }

    // Split on '+', whitespace, or '-' so "Alt+F2", "Alt + F2", "Alt F2", and "Ctrl-Alt-F2" all parse cleanly.
    uint32_t mods = 0u;
    uint32_t base_vk = 0u;
    bool has_base = false;

    size_t pos = 0;
    while (pos < whole_low.size()) {
        while (pos < whole_low.size() &&
               (whole_low[pos] == '+' || whole_low[pos] == '-' ||
                std::isspace(static_cast<unsigned char>(whole_low[pos])))) {
            ++pos;
        }
        if (pos >= whole_low.size()) {
            break;
        }
        size_t end = pos;
        while (end < whole_low.size() &&
               whole_low[end] != '+' && whole_low[end] != '-' &&
               !std::isspace(static_cast<unsigned char>(whole_low[end]))) {
            ++end;
        }
        const std::string tok = whole_low.substr(pos, end - pos);
        pos = end;

        uint32_t mod_bit = 0u;
        if (parse_modifier_token(tok, mod_bit)) {
            mods |= mod_bit;
            continue;
        }
        if (has_base) {
            return false; // Reject multiple primary keys such as "F2+F3".
        }
        if (!parse_base_vk_token(tok, base_vk)) {
            return false;
        }
        has_base = true;
    }

    if (!has_base) {
        return false; // Reject modifier-only strings such as "Alt" or "Ctrl+Shift".
    }
    const uint32_t chord = make_chord(base_vk, mods);
    if (!is_safe_hotkey_chord(chord)) {
        return false;
    }
    out_chord = chord;
    return true;
}

// Pure rising-edge evaluator for unit tests and live polling:
// fires on the rising edge of the primary VK while the exact modifier set is held.
inline bool evaluate_chord_rising_edge(
    uint32_t chord,
    bool vk_down,
    uint32_t live_mods,
    bool& prev_vk_down) noexcept {
    const uint32_t vk = chord_vk(chord);
    if (vk == 0u) {
        prev_vk_down = false;
        return false;
    }
    const bool fired = vk_down && !prev_vk_down && ((live_mods & kModMask) == chord_mods(chord));
    prev_vk_down = vk_down;
    return fired;
}

inline uint32_t current_async_modifiers() noexcept {
    uint32_t mods = 0u;
    if ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) mods |= kModCtrl;
    if ((GetAsyncKeyState(VK_MENU) & 0x8000) != 0)    mods |= kModAlt;
    if ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0)   mods |= kModShift;
    return mods;
}

inline uint32_t current_sync_modifiers() noexcept {
    uint32_t mods = 0u;
    if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= kModCtrl;
    if ((GetKeyState(VK_MENU) & 0x8000) != 0)    mods |= kModAlt;
    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0)   mods |= kModShift;
    return mods;
}

inline bool is_chord_vk_down_async(uint32_t chord) noexcept {
    const uint32_t vk = chord_vk(chord);
    if (vk == 0u || vk > 0xFEu) {
        return false;
    }
    return (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
}

inline bool is_chord_pressed_async(uint32_t chord) noexcept {
    const uint32_t vk = chord_vk(chord);
    if (vk == 0u || vk > 0xFEu) {
        return false;
    }
    if ((GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) == 0) {
        return false;
    }
    return current_async_modifiers() == chord_mods(chord);
}

inline bool consume_chord_rising_edge_async(uint32_t chord, bool& prev_vk_down) noexcept {
    const uint32_t vk = chord_vk(chord);
    if (vk == 0u || vk > 0xFEu) {
        prev_vk_down = false;
        return false;
    }
    const bool vk_down = (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
    return evaluate_chord_rising_edge(chord, vk_down, current_async_modifiers(), prev_vk_down);
}

inline std::wstring format_capture_prompt_w(uint32_t live_mods) {
    if ((live_mods & kModMask) != 0u) {
        return format_modifier_prefix_w(live_mods) + L"...";
    }
    return L"Press key...";
}

} // namespace nax::hk
