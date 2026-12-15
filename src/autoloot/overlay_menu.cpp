#include "overlay_menu.h"

#include "hotkey_chord.h"

#include "logger.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace nax {

namespace {

constexpr UINT kMsgToggleOverlay = WM_APP + 101;
constexpr UINT kMsgSyncConfig = WM_APP + 102;
constexpr UINT_PTR kTimerRefreshId = 1;

constexpr int kWinWidth = 456;
constexpr int kWinHeight = 829;
constexpr int kPadX = 20;
constexpr int kHeaderHeight = 52;
constexpr int kTabBarHeight = 36;

// Color palette (Windows 11 Dark Mode + Crimson Desert accent)
constexpr COLORREF kColBg = RGB(18, 20, 26);
constexpr COLORREF kColHeader = RGB(24, 27, 35);
constexpr COLORREF kColCard = RGB(26, 29, 38);
constexpr COLORREF kColCardHover = RGB(35, 39, 52);
constexpr COLORREF kColBorder = RGB(52, 58, 74);
constexpr COLORREF kColAccent = RGB(217, 56, 72);
constexpr COLORREF kColAccentHover = RGB(238, 74, 90);
constexpr COLORREF kColGreen = RGB(58, 198, 108);
constexpr COLORREF kColWarn = RGB(235, 168, 45);
constexpr COLORREF kColGold = RGB(255, 196, 61);
constexpr COLORREF kColText = RGB(236, 240, 248);
constexpr COLORREF kColMuted = RGB(148, 156, 176);
constexpr COLORREF kColTrack = RGB(44, 49, 64);

constexpr COLORREF kRarityColors[6] = {
    RGB(224, 228, 236), // 0: All / Common (White)
    RGB(76, 217, 100),  // 1: Uncommon (Green)
    RGB(77, 166, 255),  // 2: Rare (Blue)
    RGB(179, 102, 255), // 3: Epic (Purple)
    RGB(255, 176, 32),  // 4: Legendary (Gold)
    RGB(255, 77, 94),   // 5: Mythic (Crimson)
};

constexpr float kRangePresets[5] = {10.0f, 25.0f, 50.0f, 100.0f, 200.0f};
constexpr const wchar_t* kRangePresetLabels[5] = {L"10m", L"25m", L"50m", L"100m", L"200m"};

// Step order for per-category override rules: Default -> Keep All -> < Uncommon -> ... -> Sell All
constexpr uint8_t kCategoryRuleCycle[8] = {
    kSellRuleUseDefault,
    kSellBelowOff,
    kSellBelowUncommon,
    kSellBelowRare,
    kSellBelowEpic,
    kSellBelowLegendary,
    kSellBelowMythic,
    kSellBelowAll,
};

uint8_t step_default_sell_rule(uint8_t cur, int delta) noexcept {
    const int n = static_cast<int>(kMaxSellBelowValue) + 1;
    int idx = (cur <= kMaxSellBelowValue) ? static_cast<int>(cur) : 0;
    idx = (idx + delta + n) % n;
    return static_cast<uint8_t>(idx);
}

uint8_t step_category_sell_rule(uint8_t cur, int delta) noexcept {
    constexpr int n = 8;
    int idx = 0;
    for (int i = 0; i < n; ++i) {
        if (kCategoryRuleCycle[i] == cur) {
            idx = i;
            break;
        }
    }
    idx = (idx + delta + n) % n;
    return kCategoryRuleCycle[idx];
}

COLORREF sell_rule_color(uint8_t effective_rule) noexcept {
    switch (effective_rule) {
        case kSellBelowOff: return kColMuted;
        case kSellBelowUncommon: return kRarityColors[0];
        case kSellBelowRare: return kRarityColors[1];
        case kSellBelowEpic: return kRarityColors[2];
        case kSellBelowLegendary: return kRarityColors[3];
        case kSellBelowMythic: return kRarityColors[4];
        case kSellBelowAll: return kRarityColors[5];
        default: return kColMuted;
    }
}

const std::wstring& sell_rule_wide_short(uint8_t rule, const UiStrings& tr) noexcept {
    if (rule <= kMaxSellBelowValue) {
        return tr.sell_rules[rule];
    }
    return tr.sell_rules[0];
}

enum ControlId : int {
    kIdTabLoot = 10,
    kIdTabSell = 11,
    kIdTabGifts = 12,
    kIdTabHotkeys = 13,
    kIdBtnLang = 14,

    // Auto-Loot tab controls
    kIdSlider = 100,
    kIdRangeMinus = 101,
    kIdRangePlus = 102,
    kIdPreset0 = 110, // 110..114
    kIdToggleEnabled = 200,
    kIdToggleDead = 201,
    kIdToggleGround = 202,
    kIdToggleFurniture = 203,
    kIdToggleHerbs = 204,
    kIdToggleOresWood = 205,
    kIdToggleGather = 206,
    kIdToggleCritters = 207,
    kIdToggleBirds = 208,
    kIdToggleFish = 209,
    kIdToggleInvFull = 210,
    kIdToggleAutoButcherBirds = 211,
    kIdToggleAutoOpenBags = 212,
    kIdToggleDroppedOnly = 213,
    kIdToggleUnminedOre = 214,
    kIdToggleSteal = 215,
    kIdToggleSuppressNotif = 216,
    kIdInvReserveMinus = 217,
    kIdInvReservePlus = 218,
    kIdToggleInsects = 219,
    kIdToggleProtectReleased = 220,
    kIdTogglePauseHousing = 221,
    kIdRarity0 = 300, // 300..305
    kIdBtnSweep = 400,
    kIdBtnDump = 401,
    kIdBtnClose = 402,

    // Auto-Sell tab controls
    kIdToggleAutoSell = 500,
    kIdToggleProtectTools = 501,
    kIdToggleProtectQuest = 502,
    kIdToggleProtectCamp = 503,
    kIdToggleProtectRomanceGifts = 504,
    kIdToggleKeepBestEquip = 505,
    kIdToggleSellLearnedPapers = 506,
    kIdToggleAutoReadDocuments = 507,
    kIdSellEquipRefPrev = 508,
    kIdSellEquipRefNext = 509,
    kIdSellDefaultPrev = 510,
    kIdSellDefaultNext = 511,
    kIdSellDefaultRow = 512,
    kIdSellCatPrevBase = 520, // 520..528
    kIdSellCatNextBase = 530, // 530..538
    kIdSellCatRowBase = 540,  // 540..548
    kIdSellCatDonateBase = 550, // 550..558
    kIdBtnSellNow = 560,
    kIdBtnResetSell = 561,

    // Hotkeys tab controls
    kIdHotkeyRowBase = 600, // 600..605
    kIdToggleAudioFeedback = 610,
    kIdBtnResetHotkeys = 620,
    kIdBtnUnbindHotkey = 621,
};

struct LayoutRects {
    RECT header{};
    RECT btn_lang{};
    RECT tab_loot{};
    RECT tab_sell{};
    RECT tab_gifts{};
    RECT tab_hotkeys{};

    // Auto-Loot tab rects
    RECT slider_bar{};
    RECT range_minus{};
    RECT range_plus{};
    RECT presets[5]{};
    RECT toggles[16]{};
    RECT toggle_insects{};
    RECT toggle_protect_released{};
    RECT toggle_pause_housing{};
    RECT toggle_suppress_notif{};
    RECT inv_reserve_row{};
    RECT inv_reserve_minus{};
    RECT inv_reserve_plus{};
    RECT rarities[6]{};

    // Auto-Sell tab rects
    RECT sell_enable_toggle{};
    RECT sell_protect_tools_toggle{};
    RECT sell_protect_quest_toggle{};
    RECT sell_protect_camp_toggle{};
    RECT sell_protect_romance_toggle{};
    RECT sell_keep_best_equip_toggle{};
    RECT sell_equip_ref_row{};
    RECT sell_equip_ref_prev{};
    RECT sell_equip_ref_next{};
    RECT sell_auto_read_docs_toggle{};
    RECT sell_learned_papers_toggle{};
    RECT sell_default_row{};
    RECT sell_default_prev{};
    RECT sell_default_next{};
    RECT sell_cat_row[9]{};
    RECT sell_cat_donate[9]{};
    RECT sell_cat_prev[9]{};
    RECT sell_cat_next[9]{};
    RECT sell_safety_box{};
    RECT sell_stats_box{};

    // Gifts tab rects
    RECT gifts_banner{};
    RECT gifts_protect_toggle{};
    RECT gifts_table_hdr{};
    RECT gifts_rows[10]{};
    RECT gifts_empty_box{};

    // Hotkeys tab rects
    RECT hk_banner{};
    RECT hk_rows[6]{};
    RECT hk_audio_toggle{};
    RECT hk_info_box{};

    // Footer buttons (shared 3-column bar)
    RECT btn_left{};
    RECT btn_mid{};
    RECT btn_close{};
};

LayoutRects compute_layout() noexcept {
    LayoutRects l{};
    l.header = {0, 0, kWinWidth, kHeaderHeight};
    l.btn_lang = {kWinWidth - kPadX - 122 - 6 - 56, 13, kWinWidth - kPadX - 122 - 6, 39};

    const int tab_y = kHeaderHeight + 6;
    const int tab_gap = 6;
    const int tab_w = (kWinWidth - kPadX * 2 - tab_gap * 3) / 4;
    l.tab_loot = {kPadX, tab_y, kPadX + tab_w, tab_y + 28};
    l.tab_sell = {kPadX + tab_w + tab_gap, tab_y, kPadX + tab_w * 2 + tab_gap, tab_y + 28};
    l.tab_gifts = {kPadX + (tab_w + tab_gap) * 2, tab_y, kPadX + tab_w * 3 + tab_gap * 2, tab_y + 28};
    l.tab_hotkeys = {kPadX + (tab_w + tab_gap) * 3, tab_y, kWinWidth - kPadX, tab_y + 28};

    const int content_top = kHeaderHeight + kTabBarHeight + 12;

    // --- Auto-Loot Tab ---
    int y = content_top;
    l.range_minus = {kWinWidth - kPadX - 72, y - 2, kWinWidth - kPadX - 40, y + 22};
    l.range_plus = {kWinWidth - kPadX - 34, y - 2, kWinWidth - kPadX, y + 22};
    y += 28;
    l.slider_bar = {kPadX, y, kWinWidth - kPadX, y + 18};
    y += 26;
    const int preset_gap = 6;
    const int preset_w = (kWinWidth - kPadX * 2 - preset_gap * 4) / 5;
    for (int i = 0; i < 5; ++i) {
        const int x0 = kPadX + i * (preset_w + preset_gap);
        l.presets[i] = {x0, y, x0 + preset_w, y + 25};
    }

    y += 44;
    // Row 0: Full-width master Auto-Loot Enabled toggle
    l.toggles[0] = {kPadX, y, kWinWidth - kPadX, y + 26};
    y += 30;
    // Rows 1..8: 2-column compact grid (24px tall, 28px stride) for all loot categories, reserve, and housing guards
    const int col_gap = 8;
    const int col_w = (kWinWidth - kPadX * 2 - col_gap) / 2;
    const int x_left = kPadX;
    const int x_right = kPadX + col_w + col_gap;
    auto set_pair = [&](RECT& left_rc, RECT& right_rc) {
        left_rc = {x_left, y, x_left + col_w, y + 24};
        right_rc = {x_right, y, kWinWidth - kPadX, y + 24};
        y += 28;
    };
    set_pair(l.toggles[1], l.toggles[2]);   // Dead Bodies | Ground Items
    set_pair(l.toggles[3], l.toggles[4]);   // Furniture | Herbs
    set_pair(l.toggles[5], l.toggles[6]);   // Ores & Wood | Other Supplies
    set_pair(l.toggle_insects, l.toggles[7]); // Insects & Butterflies | Small Animals & Critters
    set_pair(l.toggles[8], l.toggles[9]);   // Live Birds | Live Fish
    set_pair(l.toggles[10], l.inv_reserve_row); // Stop When Full | Keep Free: N
    l.inv_reserve_minus = {l.inv_reserve_row.right - 56, l.inv_reserve_row.top + 2, l.inv_reserve_row.right - 32, l.inv_reserve_row.bottom - 2};
    l.inv_reserve_plus = {l.inv_reserve_row.right - 28, l.inv_reserve_row.top + 2, l.inv_reserve_row.right - 4, l.inv_reserve_row.bottom - 2};
    set_pair(l.toggles[11], l.toggles[12]); // Auto-Butcher Birds | Auto-Open Bags
    set_pair(l.toggle_protect_released, l.toggle_pause_housing); // Protect Placed/Released | Pause Near Housing
    // Row 9: Full-width opt-in Hide Loot Popups toggle
    l.toggle_suppress_notif = {kPadX, y, kWinWidth - kPadX, y + 24};
    y += 28;
    // Row 10: Full-width opt-in Dropped Items Only toggle
    l.toggles[13] = {kPadX, y, kWinWidth - kPadX, y + 24};
    y += 28;
    // Row 11: Full-width opt-in Unmined Ore Veins toggle
    l.toggles[14] = {kPadX, y, kWinWidth - kPadX, y + 24};
    y += 28;
    // Row 12: Full-width Allow Stealing warning toggle
    l.toggles[15] = {kPadX, y, kWinWidth - kPadX, y + 24};
    y += 28;

    y += 20;
    const int rar_gap = 8;
    const int rar_w = (kWinWidth - kPadX * 2 - rar_gap * 2) / 3;
    for (int i = 0; i < 6; ++i) {
        const int row = i / 3;
        const int col = i % 3;
        const int x0 = kPadX + col * (rar_w + rar_gap);
        const int y0 = y + row * 32;
        l.rarities[i] = {x0, y0, x0 + rar_w, y0 + 26};
    }

    // --- Auto-Sell Tab ---
    int sy = content_top;
    l.sell_enable_toggle = {kPadX, sy, kWinWidth - kPadX, sy + 36};
    sy += 40;

    l.sell_protect_tools_toggle = {kPadX, sy, kWinWidth - kPadX, sy + 24};
    sy += 27;

    l.sell_protect_quest_toggle = {kPadX, sy, kWinWidth - kPadX, sy + 24};
    sy += 27;

    l.sell_protect_camp_toggle = {kPadX, sy, kWinWidth - kPadX, sy + 24};
    sy += 27;

    l.sell_protect_romance_toggle = {kPadX, sy, kWinWidth - kPadX, sy + 24};
    sy += 27;

    const int paper_col_gap = 8;
    const int paper_col_w = (kWinWidth - kPadX * 2 - paper_col_gap) / 2;
    l.sell_keep_best_equip_toggle = {kPadX, sy, kPadX + paper_col_w, sy + 24};
    l.sell_equip_ref_row = {kPadX + paper_col_w + paper_col_gap, sy, kWinWidth - kPadX, sy + 24};
    l.sell_equip_ref_prev = {l.sell_equip_ref_row.right - 56, sy + 2, l.sell_equip_ref_row.right - 32, sy + 22};
    l.sell_equip_ref_next = {l.sell_equip_ref_row.right - 28, sy + 2, l.sell_equip_ref_row.right - 4, sy + 22};
    sy += 27;

    l.sell_auto_read_docs_toggle = {kPadX, sy, kPadX + paper_col_w, sy + 24};
    l.sell_learned_papers_toggle = {kPadX + paper_col_w + paper_col_gap, sy, kWinWidth - kPadX, sy + 24};
    sy += 40;

    l.sell_default_row = {kPadX, sy, kWinWidth - kPadX, sy + 28};
    l.sell_default_prev = {kWinWidth - kPadX - 178, sy + 3, kWinWidth - kPadX - 152, sy + 25};
    l.sell_default_next = {kWinWidth - kPadX - 34, sy + 3, kWinWidth - kPadX - 8, sy + 25};
    sy += 44;

    for (int i = 0; i < 9; ++i) {
        l.sell_cat_row[i] = {kPadX, sy, kWinWidth - kPadX, sy + 31};
        l.sell_cat_donate[i] = {kWinWidth - kPadX - 230, sy + 4, kWinWidth - kPadX - 183, sy + 27};
        l.sell_cat_prev[i] = {kWinWidth - kPadX - 178, sy + 3, kWinWidth - kPadX - 152, sy + 28};
        l.sell_cat_next[i] = {kWinWidth - kPadX - 34, sy + 3, kWinWidth - kPadX - 8, sy + 28};
        sy += 34;
    }

    sy += 2;
    l.sell_safety_box = {kPadX, sy, kWinWidth - kPadX, sy + 52};
    sy = l.sell_safety_box.bottom + 5;
    l.sell_stats_box = {kPadX, sy, kWinWidth - kPadX, sy + 30};

    // --- Gifts Tab ---
    int gy = content_top;
    l.gifts_banner = {kPadX, gy, kWinWidth - kPadX, gy + 46};
    gy += 54;
    l.gifts_protect_toggle = {kPadX, gy, kWinWidth - kPadX, gy + 30};
    gy += 48;
    l.gifts_table_hdr = {kPadX, gy, kWinWidth - kPadX, gy + 20};
    gy += 24;
    for (int i = 0; i < 10; ++i) {
        l.gifts_rows[i] = {kPadX, gy, kWinWidth - kPadX, gy + 32};
        gy += 36;
    }
    l.gifts_empty_box = {kPadX, l.gifts_table_hdr.top, kWinWidth - kPadX, l.gifts_table_hdr.top + 96};

    // --- Hotkeys Tab ---
    int hy = content_top;
    l.hk_banner = {kPadX, hy, kWinWidth - kPadX, hy + 44};
    hy += 50;
    for (int i = 0; i < 6; ++i) {
        l.hk_rows[i] = {kPadX, hy, kWinWidth - kPadX, hy + 44};
        hy += 48;
    }
    hy += 2;
    l.hk_audio_toggle = {kPadX, hy, kWinWidth - kPadX, hy + 36};
    hy += 42;
    l.hk_info_box = {kPadX, hy, kWinWidth - kPadX, hy + 80};

    // --- Shared Footer ---
    const int footer_y = kWinHeight - 46;
    const int btn_gap = 8;
    const int btn_w = (kWinWidth - kPadX * 2 - btn_gap * 2) / 3;
    l.btn_left = {kPadX, footer_y, kPadX + btn_w, footer_y + 32};
    l.btn_mid = {kPadX + btn_w + btn_gap, footer_y, kPadX + btn_w * 2 + btn_gap, footer_y + 32};
    l.btn_close = {kPadX + (btn_w + btn_gap) * 2, footer_y, kWinWidth - kPadX, footer_y + 32};
    return l;
}

bool pt_in_rect(const RECT& r, int x, int y) noexcept {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

int hit_test(const LayoutRects& l, int active_tab, int x, int y) noexcept {
    if (pt_in_rect(l.btn_lang, x, y)) return kIdBtnLang;
    if (pt_in_rect(l.tab_loot, x, y)) return kIdTabLoot;
    if (pt_in_rect(l.tab_sell, x, y)) return kIdTabSell;
    if (pt_in_rect(l.tab_gifts, x, y)) return kIdTabGifts;
    if (pt_in_rect(l.tab_hotkeys, x, y)) return kIdTabHotkeys;
    if (pt_in_rect(l.btn_close, x, y)) return kIdBtnClose;

    if (active_tab == 0) {
        if (pt_in_rect(l.slider_bar, x, y)) return kIdSlider;
        if (pt_in_rect(l.range_minus, x, y)) return kIdRangeMinus;
        if (pt_in_rect(l.range_plus, x, y)) return kIdRangePlus;
        for (int i = 0; i < 5; ++i) {
            if (pt_in_rect(l.presets[i], x, y)) return kIdPreset0 + i;
        }
        for (int i = 0; i < 16; ++i) {
            if (pt_in_rect(l.toggles[i], x, y)) return kIdToggleEnabled + i;
        }
        if (pt_in_rect(l.toggle_insects, x, y)) return kIdToggleInsects;
        if (pt_in_rect(l.toggle_protect_released, x, y)) return kIdToggleProtectReleased;
        if (pt_in_rect(l.toggle_pause_housing, x, y)) return kIdTogglePauseHousing;
        if (pt_in_rect(l.toggle_suppress_notif, x, y)) return kIdToggleSuppressNotif;
        if (pt_in_rect(l.inv_reserve_minus, x, y)) return kIdInvReserveMinus;
        if (pt_in_rect(l.inv_reserve_plus, x, y)) return kIdInvReservePlus;
        for (int i = 0; i < 6; ++i) {
            if (pt_in_rect(l.rarities[i], x, y)) return kIdRarity0 + i;
        }
        if (pt_in_rect(l.btn_left, x, y)) return kIdBtnSweep;
        if (pt_in_rect(l.btn_mid, x, y)) return kIdBtnDump;
    } else if (active_tab == 1) {
        if (pt_in_rect(l.sell_enable_toggle, x, y)) return kIdToggleAutoSell;
        if (pt_in_rect(l.sell_protect_tools_toggle, x, y)) return kIdToggleProtectTools;
        if (pt_in_rect(l.sell_protect_quest_toggle, x, y)) return kIdToggleProtectQuest;
        if (pt_in_rect(l.sell_protect_camp_toggle, x, y)) return kIdToggleProtectCamp;
        if (pt_in_rect(l.sell_protect_romance_toggle, x, y)) return kIdToggleProtectRomanceGifts;
        if (pt_in_rect(l.sell_keep_best_equip_toggle, x, y)) return kIdToggleKeepBestEquip;
        if (pt_in_rect(l.sell_equip_ref_prev, x, y)) return kIdSellEquipRefPrev;
        if (pt_in_rect(l.sell_equip_ref_next, x, y)) return kIdSellEquipRefNext;
        if (pt_in_rect(l.sell_auto_read_docs_toggle, x, y)) return kIdToggleAutoReadDocuments;
        if (pt_in_rect(l.sell_learned_papers_toggle, x, y)) return kIdToggleSellLearnedPapers;
        if (pt_in_rect(l.sell_default_prev, x, y)) return kIdSellDefaultPrev;
        if (pt_in_rect(l.sell_default_next, x, y)) return kIdSellDefaultNext;
        if (pt_in_rect(l.sell_default_row, x, y)) return kIdSellDefaultRow;
        for (int i = 0; i < 9; ++i) {
            if (pt_in_rect(l.sell_cat_donate[i], x, y)) return kIdSellCatDonateBase + i;
            if (pt_in_rect(l.sell_cat_prev[i], x, y)) return kIdSellCatPrevBase + i;
            if (pt_in_rect(l.sell_cat_next[i], x, y)) return kIdSellCatNextBase + i;
            if (pt_in_rect(l.sell_cat_row[i], x, y)) return kIdSellCatRowBase + i;
        }
        if (pt_in_rect(l.btn_left, x, y)) return kIdBtnSellNow;
        if (pt_in_rect(l.btn_mid, x, y)) return kIdBtnResetSell;
    } else if (active_tab == 2) {
        if (pt_in_rect(l.gifts_protect_toggle, x, y)) return kIdToggleProtectRomanceGifts;
        if (pt_in_rect(l.btn_left, x, y)) return kIdBtnDump;
    } else {
        for (int i = 0; i < 6; ++i) {
            if (pt_in_rect(l.hk_rows[i], x, y)) return kIdHotkeyRowBase + i;
        }
        if (pt_in_rect(l.hk_audio_toggle, x, y)) return kIdToggleAudioFeedback;
        if (pt_in_rect(l.btn_left, x, y)) return kIdBtnResetHotkeys;
        if (pt_in_rect(l.btn_mid, x, y)) return kIdBtnUnbindHotkey;
    }
    return -1;
}

std::wstring utf8_to_wide_ui(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::wstring format_gift_bonus_w(int64_t aff, int64_t fr) {
    if (aff > 0 && fr > 0) {
        return L"+" + std::to_wstring(aff) + L" Aff / +" + std::to_wstring(fr) + L" Fr";
    }
    if (aff > 0) {
        return L"+" + std::to_wstring(aff) + L" Aff";
    }
    return L"+" + std::to_wstring(fr) + L" Fr";
}

void draw_round_box(HDC dc, const RECT& rc, COLORREF fill, COLORREF border, int radius = 6) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_br = SelectObject(dc, br);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, old_br);
    SelectObject(dc, old_pen);
    DeleteObject(br);
    DeleteObject(pen);
}

void apply_dwm_dark_and_rounded(HWND hwnd) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) {
        return;
    }
    using FnDwmSetWindowAttribute = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto fn = reinterpret_cast<FnDwmSetWindowAttribute>(GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (fn) {
        const BOOL dark = TRUE;
        fn(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
        const DWORD corner = 2 /* DWMWCP_ROUND */;
        fn(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    }
    FreeLibrary(dwm);
}

bool read_file_mtime(const std::wstring& path, FILETIME& out_ft) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    out_ft = fad.ftLastWriteTime;
    return true;
}

struct EnumGameWindowCtx {
    DWORD pid = 0;
    HWND best_hwnd = nullptr;
    HWND exclude_hwnd = nullptr;
};

BOOL CALLBACK find_game_window_cb(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumGameWindowCtx*>(lp);
    if (!ctx || hwnd == ctx->exclude_hwnd || !IsWindowVisible(hwnd)) {
        return TRUE;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid) {
        RECT rc{};
        if (GetWindowRect(hwnd, &rc) && (rc.right - rc.left) >= 640 && (rc.bottom - rc.top) >= 360) {
            ctx->best_hwnd = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

HWND find_own_game_hwnd(HWND exclude_hwnd) {
    EnumGameWindowCtx ctx{};
    ctx.pid = GetCurrentProcessId();
    ctx.exclude_hwnd = exclude_hwnd;
    EnumWindows(find_game_window_cb, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best_hwnd;
}

uint8_t* category_rule_ptr(AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return &cfg.sell_equipment_below_rarity;
        case 1: return &cfg.sell_edibles_below_rarity;
        case 2: return &cfg.sell_materials_below_rarity;
        case 3: return &cfg.sell_critters_below_rarity;
        case 4: return &cfg.sell_fish_below_rarity;
        case 5: return &cfg.sell_tools_below_rarity;
        case 6: return &cfg.sell_sockets_below_rarity;
        case 7: return &cfg.sell_housing_below_rarity;
        case 8: return &cfg.sell_junk_below_rarity;
        default: return nullptr;
    }
}

uint8_t category_rule_val(const AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return cfg.sell_equipment_below_rarity;
        case 1: return cfg.sell_edibles_below_rarity;
        case 2: return cfg.sell_materials_below_rarity;
        case 3: return cfg.sell_critters_below_rarity;
        case 4: return cfg.sell_fish_below_rarity;
        case 5: return cfg.sell_tools_below_rarity;
        case 6: return cfg.sell_sockets_below_rarity;
        case 7: return cfg.sell_housing_below_rarity;
        case 8: return cfg.sell_junk_below_rarity;
        default: return kSellRuleUseDefault;
    }
}

bool* category_donate_ptr(AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return &cfg.donate_equipment_to_camp;
        case 1: return &cfg.donate_edibles_to_camp;
        case 2: return &cfg.donate_materials_to_camp;
        case 3: return &cfg.donate_critters_to_camp;
        case 4: return &cfg.donate_fish_to_camp;
        case 5: return &cfg.donate_tools_to_camp;
        case 6: return &cfg.donate_sockets_to_camp;
        case 7: return &cfg.donate_housing_to_camp;
        case 8: return &cfg.donate_junk_to_camp;
        default: return nullptr;
    }
}

bool category_donate_val(const AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return cfg.donate_equipment_to_camp;
        case 1: return cfg.donate_edibles_to_camp;
        case 2: return cfg.donate_materials_to_camp;
        case 3: return cfg.donate_critters_to_camp;
        case 4: return cfg.donate_fish_to_camp;
        case 5: return cfg.donate_tools_to_camp;
        case 6: return cfg.donate_sockets_to_camp;
        case 7: return cfg.donate_housing_to_camp;
        case 8: return cfg.donate_junk_to_camp;
        default: return false;
    }
}

uint32_t* hotkey_field_ptr(AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return &cfg.hotkey_menu;
        case 1: return &cfg.hotkey_toggle;
        case 2: return &cfg.hotkey_instant_sweep;
        case 3: return &cfg.hotkey_cycle_range;
        case 4: return &cfg.hotkey_dump_nearby;
        case 5: return &cfg.hotkey_sell_now;
        default: return nullptr;
    }
}

uint32_t hotkey_field_val(const AutoLootConfig& cfg, int idx) noexcept {
    switch (idx) {
        case 0: return cfg.hotkey_menu;
        case 1: return cfg.hotkey_toggle;
        case 2: return cfg.hotkey_instant_sweep;
        case 3: return cfg.hotkey_cycle_range;
        case 4: return cfg.hotkey_dump_nearby;
        case 5: return cfg.hotkey_sell_now;
        default: return 0u;
    }
}

std::wstring format_label_with_hotkey(const std::wstring& base, uint32_t vk, UiLanguage lang) {
    if (vk == 0u) {
        return base;
    }
    return base + L" (" + hotkey_wide_name(vk, lang) + L")";
}

void draw_fitted_button_text(HDC dc, HFONT primary_font, HFONT small_font, const std::wstring& text, const RECT& rc) {
    RECT inner{rc.left + 4, rc.top, rc.right - 4, rc.bottom};
    const int avail_w = std::max<int>(1, static_cast<int>(inner.right - inner.left));
    SelectObject(dc, primary_font);
    RECT calc{};
    DrawTextW(dc, text.c_str(), -1, &calc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
    if ((calc.right - calc.left) > avail_w) {
        SelectObject(dc, small_font);
    }
    DrawTextW(dc, text.c_str(), -1, &inner, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

} // namespace

OverlayMenu::~OverlayMenu() {
    shutdown();
}

void OverlayMenu::start(const std::wstring& ini_path, const AutoLootConfig& initial_cfg) {
    if (thread_handle_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ini_path_ = ini_path;
        cfg_ = initial_cfg;
    }
    stop_requested_.store(false, std::memory_order_seq_cst);
    thread_handle_ = CreateThread(nullptr, 0, ui_thread_proc, this, 0, nullptr);
}

void OverlayMenu::shutdown() {
    // Pair seq_cst stop_requested_ store with seq_cst hwnd_ load so a startup/shutdown race cannot miss WM_CLOSE.
    stop_requested_.store(true, std::memory_order_seq_cst);
    HWND h = hwnd_.load(std::memory_order_seq_cst);
    if (h && IsWindow(h)) {
        PostMessageW(h, WM_CLOSE, 0, 0);
    }
    if (thread_handle_) {
        const DWORD wait_rc = WaitForSingleObject(thread_handle_, 1500);
        if (wait_rc == WAIT_OBJECT_0) {
            CloseHandle(thread_handle_);
            thread_handle_ = nullptr;
            hwnd_.store(nullptr, std::memory_order_seq_cst);
        }
    }
}

void OverlayMenu::toggle_visibility() {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h && IsWindow(h)) {
        PostMessageW(h, kMsgToggleOverlay, 0, 0);
    }
}

void OverlayMenu::try_sync_external_config(const AutoLootConfig& cfg) noexcept {
    // Never block the simulation thread and never overwrite in-flight or unconsumed menu edits.
    if (has_pending_config_activity()) {
        return;
    }
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return;
    }
    if (has_pending_config_activity()) {
        return;
    }
    try {
        cfg_ = cfg;
    } catch (...) {
        return;
    }
    lock.unlock();

    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h && IsWindow(h) && visible_.load(std::memory_order_acquire)) {
        PostMessageW(h, kMsgSyncConfig, 0, 0);
    }
}

void OverlayMenu::try_publish_status(const OverlayRuntimeStatus& status) noexcept {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return;
    }
    try {
        status_ = status;
    } catch (...) {
        return;
    }
}

bool OverlayMenu::try_consume_config_update(AutoLootConfig& out_cfg, FILETIME& out_saved_mtime) noexcept {
    const uint64_t ver = menu_config_version_.load(std::memory_order_acquire);
    if (ver == last_consumed_version_.load(std::memory_order_acquire)) {
        return false;
    }
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return false;
    }
    try {
        out_cfg = cfg_;
    } catch (...) {
        return false;
    }
    out_saved_mtime = last_saved_mtime_;
    last_consumed_version_.store(ver, std::memory_order_release);
    return true;
}

bool OverlayMenu::has_pending_config_activity() const noexcept {
    return save_in_flight_.load(std::memory_order_acquire) ||
           menu_config_version_.load(std::memory_order_acquire) !=
               last_consumed_version_.load(std::memory_order_acquire);
}

bool OverlayMenu::consume_sweep_request() noexcept {
    return sweep_requested_.exchange(false, std::memory_order_acq_rel);
}

bool OverlayMenu::consume_dump_request() noexcept {
    return dump_requested_.exchange(false, std::memory_order_acq_rel);
}

bool OverlayMenu::consume_sell_now_request() noexcept {
    return sell_now_requested_.exchange(false, std::memory_order_acq_rel);
}

bool OverlayMenu::is_hotkey_capture_active(uint64_t now_ms) const noexcept {
    if (capturing_hotkey_.load(std::memory_order_acquire)) {
        return true;
    }
    const uint64_t until_ms = capture_cooldown_until_ms_.load(std::memory_order_acquire);
    return until_ms != 0 && now_ms < until_ms;
}

void OverlayMenu::cancel_hotkey_capture(HWND hwnd) {
    if (capturing_hotkey_idx_ >= 0 || capturing_hotkey_.load(std::memory_order_acquire)) {
        capturing_hotkey_idx_ = -1;
        capture_cooldown_until_ms_.store(GetTickCount64() + 250u, std::memory_order_release);
        capturing_hotkey_.store(false, std::memory_order_release);
        if (hwnd && GetCapture() == hwnd) {
            ReleaseCapture();
        }
        if (hwnd) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
}

void OverlayMenu::finish_hotkey_capture(HWND hwnd, uint32_t new_vk) {
    const int idx = capturing_hotkey_idx_;
    if (idx < 0 || idx >= 6) {
        cancel_hotkey_capture(hwnd);
        return;
    }
    // Never allow unbinding the menu hotkey so a player cannot lock themselves out of the UI.
    if (idx == 0 && new_vk == 0u) {
        cancel_hotkey_capture(hwnd);
        return;
    }
    if (new_vk != 0u && !is_bindable_hotkey_vk(new_vk)) {
        return;
    }

    bool changed = false;
    AutoLootConfig snapshot{};
    std::wstring path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // Never allow binding an action key to the same key as the menu toggle.
        if (idx != 0 && new_vk != 0u && new_vk == cfg_.hotkey_menu) {
            changed = false;
        } else {
            uint32_t* target = hotkey_field_ptr(cfg_, idx);
            if (target && *target != new_vk) {
                if (new_vk != 0u) {
                    // Clear any non-menu action sharing this key so one press never fires two actions.
                    for (int j = 1; j < 6; ++j) {
                        if (j == idx) continue;
                        uint32_t* other = hotkey_field_ptr(cfg_, j);
                        if (other && *other == new_vk) {
                            *other = 0u;
                        }
                    }
                }
                *target = new_vk;
                save_in_flight_.store(true, std::memory_order_release);
                clamp_config(cfg_);
                snapshot = cfg_;
                path_copy = ini_path_;
                changed = true;
            }
        }
    }

    // Keep capturing_hotkey_ active across disk flush so the simulation thread never polls stale hotkeys mid-save.
    capturing_hotkey_idx_ = -1;
    if (hwnd && GetCapture() == hwnd) {
        ReleaseCapture();
    }
    if (changed) {
        commit_config_change_from_snapshot(snapshot, path_copy, true);
    }
    capture_cooldown_until_ms_.store(GetTickCount64() + 350u, std::memory_order_release);
    capturing_hotkey_.store(false, std::memory_order_release);
    if (!changed && hwnd) {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

DWORD WINAPI OverlayMenu::ui_thread_proc(LPVOID param) {
    auto* self = reinterpret_cast<OverlayMenu*>(param);
    if (self) {
        self->run_ui_loop();
    }
    return 0;
}

void OverlayMenu::run_ui_loop() {
    const HINSTANCE hinst = GetModuleHandleW(nullptr);
    static constexpr wchar_t kClassName[] = L"NaxCrimsonAutoLootOverlayWnd";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    font_title_ = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    font_section_ = CreateFontW(-12, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    font_body_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    font_small_ = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    HWND created = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kClassName,
        L"Nax-AutoLoot",
        WS_POPUP,
        80, 80, kWinWidth, kWinHeight,
        nullptr, nullptr, hinst, this);

    hwnd_.store(created, std::memory_order_seq_cst);

    if (created) {
        SetLayeredWindowAttributes(created, 0, 244, LWA_ALPHA);
        apply_dwm_dark_and_rounded(created);

        // Check stop_requested_ with seq_cst AFTER publishing hwnd_ so shutdown() can never miss WM_CLOSE.
        if (!stop_requested_.load(std::memory_order_seq_cst)) {
            MSG msg{};
            while (!stop_requested_.load(std::memory_order_acquire) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        if (IsWindow(created)) {
            DestroyWindow(created);
        }
        hwnd_.store(nullptr, std::memory_order_seq_cst);
    }

    if (font_title_) DeleteObject(font_title_);
    if (font_section_) DeleteObject(font_section_);
    if (font_body_) DeleteObject(font_body_);
    if (font_small_) DeleteObject(font_small_);
    font_title_ = font_section_ = font_body_ = font_small_ = nullptr;
    UnregisterClassW(kClassName, hinst);
}

bool OverlayMenu::is_current_position_on_screen() const noexcept {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) {
        return false;
    }
    RECT wr{};
    if (!GetWindowRect(h, &wr)) {
        return false;
    }
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        return false;
    }
    return wr.right > vx + 64 && wr.left < vx + vw - 64 &&
           wr.bottom > vy + 64 && wr.top < vy + vh - 64;
}

void OverlayMenu::position_near_game_window() {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) {
        return;
    }
    HWND game = find_own_game_hwnd(h);
    if (game) {
        RECT gr{};
        if (GetWindowRect(game, &gr)) {
            const int x = gr.left + 48;
            const int y = gr.top + std::max<int>(48, static_cast<int>((gr.bottom - gr.top - kWinHeight) / 2));
            SetWindowPos(h, HWND_TOPMOST, x, y, kWinWidth, kWinHeight, SWP_NOACTIVATE);
            return;
        }
    }
    SetWindowPos(h, HWND_TOPMOST, 64, 64, kWinWidth, kWinHeight, SWP_NOACTIVATE);
}

void OverlayMenu::reload_language_catalog_on_ui_thread() {
    std::wstring ini_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ini_copy = ini_path_;
    }
    const std::wstring lang_dir = derive_language_dir_from_ini_path(ini_copy);
    lang_catalog_.load_from_directory(lang_dir);
}

void OverlayMenu::set_visible_on_ui_thread(bool show) {
    HWND h = hwnd_.load(std::memory_order_acquire);
    if (!h) {
        return;
    }
    if (show) {
        reload_language_catalog_on_ui_thread();
        HWND fg = GetForegroundWindow();
        if (fg && fg != h) {
            return_hwnd_ = fg;
        } else {
            return_hwnd_ = find_own_game_hwnd(h);
        }
        if (!has_custom_position_ || !is_current_position_on_screen()) {
            position_near_game_window();
            has_custom_position_ = false;
        }
        ClipCursor(nullptr);
        ShowWindow(h, SW_SHOW);
        SetWindowPos(h, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetForegroundWindow(h);
        SetFocus(h);
        SetTimer(h, kTimerRefreshId, 250, nullptr);
        visible_.store(true, std::memory_order_release);
        InvalidateRect(h, nullptr, FALSE);
    } else {
        KillTimer(h, kTimerRefreshId);
        cancel_hotkey_capture(nullptr);
        end_active_drag(true);
        ShowWindow(h, SW_HIDE);
        visible_.store(false, std::memory_order_release);
        if (return_hwnd_ && IsWindow(return_hwnd_)) {
            SetForegroundWindow(return_hwnd_);
        }
    }
}

void OverlayMenu::flush_pending_disk_save() {
    if (!pending_disk_save_) {
        return;
    }
    pending_disk_save_ = false;
    AutoLootConfig snapshot{};
    std::wstring path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        save_in_flight_.store(true, std::memory_order_release);
        clamp_config(cfg_);
        snapshot = cfg_;
        path_copy = ini_path_;
    }
    commit_config_change_from_snapshot(snapshot, path_copy, true);
}

void OverlayMenu::end_active_drag(bool flush_slider_save) {
    const bool had_drag = dragging_slider_ || dragging_window_;
    dragging_slider_ = false;
    dragging_window_ = false;
    if (had_drag && GetCapture() == hwnd_.load(std::memory_order_acquire)) {
        ReleaseCapture();
    }
    if (flush_slider_save && pending_disk_save_) {
        flush_pending_disk_save();
    }
}

void OverlayMenu::commit_config_change_from_snapshot(const AutoLootConfig& snapshot, const std::wstring& path_copy,
    bool persist_to_disk) {
    if (persist_to_disk && !path_copy.empty()) {
        // save_in_flight_ was already set under mutex_ by caller before releasing lock,
        // preventing external hotkey/hot-reload sync from clobbering cfg_ during disk I/O.
        FILETIME saved_ft{};
        const bool ok = save_config_file(path_copy, snapshot);
        if (ok) {
            read_file_mtime(path_copy, saved_ft);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (ok) {
                last_saved_mtime_ = saved_ft;
            }
            menu_config_version_.fetch_add(1, std::memory_order_release);
        }
        save_in_flight_.store(false, std::memory_order_release);
        pending_disk_save_ = false;
    } else {
        pending_disk_save_ = true;
        menu_config_version_.fetch_add(1, std::memory_order_release);
        save_in_flight_.store(false, std::memory_order_release);
    }

    HWND h = hwnd_.load(std::memory_order_acquire);
    if (h) {
        InvalidateRect(h, nullptr, FALSE);
    }
}

void OverlayMenu::apply_range_from_x(int x, bool persist_to_disk) {
    const LayoutRects l = compute_layout();
    const int track_w = std::max<int>(1, static_cast<int>(l.slider_bar.right - l.slider_bar.left));
    const float t = std::clamp(static_cast<float>(x - l.slider_bar.left) / static_cast<float>(track_w), 0.0f, 1.0f);
    const float new_range = std::round(1.0f + t * 99.0f);
    bool changed = false;
    AutoLootConfig snapshot{};
    std::wstring path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (std::fabs(cfg_.range_meters - new_range) >= 0.5f) {
            save_in_flight_.store(true, std::memory_order_release);
            cfg_.range_meters = new_range;
            clamp_config(cfg_);
            snapshot = cfg_;
            path_copy = ini_path_;
            changed = true;
        }
    }
    if (changed) {
        commit_config_change_from_snapshot(snapshot, path_copy, persist_to_disk);
    }
}

void OverlayMenu::handle_click(HWND hwnd, int x, int y, bool is_drag) {
    const LayoutRects l = compute_layout();
    if (is_drag) {
        if (dragging_slider_) {
            apply_range_from_x(x, false);
        }
        return;
    }

    const int id = hit_test(l, active_tab_, x, y);
    if (capturing_hotkey_idx_ >= 0) {
        const int prev_cap = capturing_hotkey_idx_;
        const int clicked_hk = (id >= kIdHotkeyRowBase && id < kIdHotkeyRowBase + 6) ? (id - kIdHotkeyRowBase) : -1;
        if (clicked_hk == prev_cap || clicked_hk == -1) {
            cancel_hotkey_capture(hwnd);
            if (clicked_hk == prev_cap) {
                return;
            }
        }
    }
    if (id == -1) {
        if (pt_in_rect(l.header, x, y)) {
            RECT wr{};
            GetWindowRect(hwnd, &wr);
            POINT pt{x, y};
            ClientToScreen(hwnd, &pt);
            drag_offset_.x = pt.x - wr.left;
            drag_offset_.y = pt.y - wr.top;
            dragging_window_ = true;
            SetCapture(hwnd);
        }
        return;
    }

    if (id == kIdTabLoot || id == kIdTabSell || id == kIdTabGifts || id == kIdTabHotkeys) {
        const int next_tab = (id == kIdTabLoot) ? 0 : (id == kIdTabSell ? 1 : (id == kIdTabGifts ? 2 : 3));
        if (active_tab_ != next_tab) {
            cancel_hotkey_capture(hwnd);
            end_active_drag(true);
            active_tab_ = next_tab;
            focus_row_ = 0;
            hover_id_ = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return;
    }

    if (id >= kIdHotkeyRowBase && id < kIdHotkeyRowBase + 6) {
        const int row_idx = id - kIdHotkeyRowBase;
        focus_row_ = row_idx;
        capturing_hotkey_idx_ = row_idx;
        capturing_hotkey_.store(true, std::memory_order_release);
        SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (id == kIdSlider) {
        dragging_slider_ = true;
        SetCapture(hwnd);
        apply_range_from_x(x, false);
        return;
    }

    if (id == kIdBtnSellNow) {
        sell_now_requested_.store(true, std::memory_order_release);
        return;
    }
    if (id == kIdBtnSweep) {
        sweep_requested_.store(true, std::memory_order_release);
        return;
    }
    if (id == kIdBtnDump) {
        dump_requested_.store(true, std::memory_order_release);
        return;
    }
    if (id == kIdBtnClose) {
        set_visible_on_ui_thread(false);
        return;
    }

    bool changed = false;
    AutoLootConfig snapshot{};
    std::wstring path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (id == kIdBtnLang) {
            if (lang_catalog_.has_external_packs()) {
                cfg_.ui_language_code = lang_catalog_.step_code(cfg_.ui_language_code, 1);
                cfg_.ui_language = (cfg_.ui_language_code == "de") ? UiLanguage::German : UiLanguage::English;
            } else {
                const int mid_x = (l.btn_lang.left + l.btn_lang.right) / 2;
                const UiLanguage clicked = (x < mid_x) ? UiLanguage::English : UiLanguage::German;
                cfg_.ui_language = (cfg_.ui_language == clicked)
                    ? (cfg_.ui_language == UiLanguage::English ? UiLanguage::German : UiLanguage::English)
                    : clicked;
                cfg_.ui_language_code = language_code(cfg_.ui_language);
            }
            changed = true;
        } else if (id == kIdRangeMinus || id == kIdRangePlus) {
            cfg_.range_meters = std::clamp(cfg_.range_meters + (id == kIdRangePlus ? 5.0f : -5.0f), 1.0f, 200.0f);
            changed = true;
        } else if (id >= kIdPreset0 && id < kIdPreset0 + 5) {
            cfg_.range_meters = kRangePresets[id - kIdPreset0];
            changed = true;
        } else if (id >= kIdToggleEnabled && id <= kIdToggleSteal) {
            switch (id) {
                case kIdToggleEnabled: cfg_.enabled = !cfg_.enabled; break;
                case kIdToggleDead: cfg_.loot_dead_bodies = !cfg_.loot_dead_bodies; break;
                case kIdToggleGround: cfg_.loot_ground_items = !cfg_.loot_ground_items; break;
                case kIdToggleFurniture: cfg_.loot_furniture = !cfg_.loot_furniture; break;
                case kIdToggleHerbs: cfg_.loot_herbs = !cfg_.loot_herbs; break;
                case kIdToggleOresWood: cfg_.loot_ores_and_wood = !cfg_.loot_ores_and_wood; break;
                case kIdToggleGather: cfg_.loot_gatherables = !cfg_.loot_gatherables; break;
                case kIdToggleCritters: cfg_.loot_critters = !cfg_.loot_critters; break;
                case kIdToggleBirds: cfg_.loot_birds = !cfg_.loot_birds; break;
                case kIdToggleFish: cfg_.loot_fish = !cfg_.loot_fish; break;
                case kIdToggleInvFull: cfg_.stop_when_inventory_full = !cfg_.stop_when_inventory_full; break;
                case kIdToggleAutoButcherBirds: cfg_.auto_butcher_birds = !cfg_.auto_butcher_birds; break;
                case kIdToggleAutoOpenBags: cfg_.auto_open_loot_bags = !cfg_.auto_open_loot_bags; break;
                case kIdToggleDroppedOnly: cfg_.loot_dropped_items_only = !cfg_.loot_dropped_items_only; break;
                case kIdToggleUnminedOre: cfg_.loot_unmined_ore_veins = !cfg_.loot_unmined_ore_veins; break;
                case kIdToggleSteal: cfg_.allow_stealing = !cfg_.allow_stealing; break;
                default: break;
            }
            changed = true;
        } else if (id == kIdToggleInsects) {
            cfg_.loot_insects = !cfg_.loot_insects;
            changed = true;
        } else if (id == kIdToggleProtectReleased) {
            cfg_.protect_released_creatures = !cfg_.protect_released_creatures;
            changed = true;
        } else if (id == kIdTogglePauseHousing) {
            cfg_.pause_near_player_housing = !cfg_.pause_near_player_housing;
            changed = true;
        } else if (id == kIdToggleSuppressNotif) {
            cfg_.suppress_loot_notifications = !cfg_.suppress_loot_notifications;
            changed = true;
        } else if (id == kIdInvReserveMinus) {
            if (cfg_.inventory_free_slot_reserve > 0u) {
                --cfg_.inventory_free_slot_reserve;
                changed = true;
            }
        } else if (id == kIdInvReservePlus) {
            if (cfg_.inventory_free_slot_reserve < 20u) {
                ++cfg_.inventory_free_slot_reserve;
                changed = true;
            }
        } else if (id >= kIdRarity0 && id <= kIdRarity0 + 5) {
            cfg_.min_rarity = static_cast<uint8_t>(id - kIdRarity0);
            changed = true;
        } else if (id == kIdToggleAutoSell) {
            cfg_.auto_sell_enabled = !cfg_.auto_sell_enabled;
            changed = true;
        } else if (id == kIdToggleProtectTools) {
            cfg_.protect_tools_and_utility = !cfg_.protect_tools_and_utility;
            changed = true;
        } else if (id == kIdToggleProtectQuest) {
            cfg_.protect_active_quest_items = !cfg_.protect_active_quest_items;
            changed = true;
        } else if (id == kIdToggleProtectCamp) {
            cfg_.protect_camp_donation_items = !cfg_.protect_camp_donation_items;
            changed = true;
        } else if (id == kIdToggleProtectRomanceGifts) {
            cfg_.protect_romance_gift_items = !cfg_.protect_romance_gift_items;
            changed = true;
        } else if (id == kIdToggleKeepBestEquip) {
            cfg_.keep_best_equipment_per_type = !cfg_.keep_best_equipment_per_type;
            changed = true;
        } else if (id == kIdSellEquipRefPrev) {
            if (cfg_.sell_equipment_below_refinement > 0u) {
                --cfg_.sell_equipment_below_refinement;
                changed = true;
            }
        } else if (id == kIdSellEquipRefNext) {
            if (cfg_.sell_equipment_below_refinement < 20u) {
                ++cfg_.sell_equipment_below_refinement;
                changed = true;
            }
        } else if (id == kIdToggleAutoReadDocuments) {
            cfg_.auto_read_documents = !cfg_.auto_read_documents;
            changed = true;
        } else if (id == kIdToggleSellLearnedPapers) {
            cfg_.sell_learned_papers = !cfg_.sell_learned_papers;
            changed = true;
        } else if (id == kIdSellDefaultPrev || id == kIdSellDefaultNext || id == kIdSellDefaultRow) {
            const int delta = (id == kIdSellDefaultPrev) ? -1 : 1;
            cfg_.sell_default_below_rarity = step_default_sell_rule(cfg_.sell_default_below_rarity, delta);
            changed = true;
        } else if (id >= kIdSellCatPrevBase && id < kIdSellCatPrevBase + 9) {
            uint8_t* ptr = category_rule_ptr(cfg_, id - kIdSellCatPrevBase);
            if (ptr) {
                *ptr = step_category_sell_rule(*ptr, -1);
                changed = true;
            }
        } else if ((id >= kIdSellCatNextBase && id < kIdSellCatNextBase + 9) ||
                   (id >= kIdSellCatRowBase && id < kIdSellCatRowBase + 9)) {
            const int idx = (id >= kIdSellCatRowBase) ? (id - kIdSellCatRowBase) : (id - kIdSellCatNextBase);
            uint8_t* ptr = category_rule_ptr(cfg_, idx);
            if (ptr) {
                *ptr = step_category_sell_rule(*ptr, 1);
                changed = true;
            }
        } else if (id >= kIdSellCatDonateBase && id < kIdSellCatDonateBase + 9) {
            bool* ptr = category_donate_ptr(cfg_, id - kIdSellCatDonateBase);
            if (ptr) {
                *ptr = !(*ptr);
                changed = true;
            }
        } else if (id == kIdBtnResetSell) {
            cfg_.auto_sell_enabled = false;
            cfg_.protect_tools_and_utility = true;
            cfg_.protect_active_quest_items = true;
            cfg_.protect_camp_donation_items = false;
            cfg_.protect_romance_gift_items = true;
            cfg_.keep_best_equipment_per_type = true;
            cfg_.auto_read_documents = false;
            cfg_.sell_learned_papers = false;
            cfg_.sell_default_below_rarity = kSellBelowOff;
            cfg_.sell_equipment_below_rarity = kSellRuleUseDefault;
            cfg_.sell_equipment_below_refinement = 0u;
            cfg_.sell_edibles_below_rarity = kSellRuleUseDefault;
            cfg_.sell_materials_below_rarity = kSellRuleUseDefault;
            cfg_.sell_critters_below_rarity = kSellRuleUseDefault;
            cfg_.sell_fish_below_rarity = kSellRuleUseDefault;
            cfg_.sell_tools_below_rarity = kSellRuleUseDefault;
            cfg_.sell_sockets_below_rarity = kSellBelowOff;
            cfg_.sell_housing_below_rarity = kSellBelowOff;
            cfg_.sell_junk_below_rarity = kSellRuleUseDefault;
            cfg_.donate_equipment_to_camp = false;
            cfg_.donate_edibles_to_camp = false;
            cfg_.donate_materials_to_camp = false;
            cfg_.donate_critters_to_camp = false;
            cfg_.donate_fish_to_camp = false;
            cfg_.donate_tools_to_camp = false;
            cfg_.donate_sockets_to_camp = false;
            cfg_.donate_housing_to_camp = false;
            cfg_.donate_junk_to_camp = false;
            changed = true;
        } else if (id == kIdToggleAudioFeedback) {
            focus_row_ = 6;
            cfg_.audio_feedback = !cfg_.audio_feedback;
            changed = true;
        } else if (id == kIdBtnResetHotkeys) {
            cfg_.hotkey_menu = 0x2Du;
            cfg_.hotkey_toggle = 0x76u;
            cfg_.hotkey_instant_sweep = 0x77u;
            cfg_.hotkey_cycle_range = 0x78u;
            cfg_.hotkey_dump_nearby = 0x79u;
            cfg_.hotkey_sell_now = 0x7Au;
            changed = true;
        } else if (id == kIdBtnUnbindHotkey) {
            if (focus_row_ >= 1 && focus_row_ < 6) {
                uint32_t* ptr = hotkey_field_ptr(cfg_, focus_row_);
                if (ptr && *ptr != 0u) {
                    *ptr = 0u;
                    changed = true;
                }
            }
        }
        if (changed) {
            save_in_flight_.store(true, std::memory_order_release);
            clamp_config(cfg_);
            snapshot = cfg_;
            path_copy = ini_path_;
        }
    }

    if (changed) {
        commit_config_change_from_snapshot(snapshot, path_copy, true);
    }
}

void OverlayMenu::handle_keydown(HWND hwnd, WPARAM vk) {
    if (capturing_hotkey_idx_ >= 0) {
        const uint32_t code = static_cast<uint32_t>(vk & 0xFFu);
        if (nax::hk::is_modifier_vk(code)) {
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if (code == VK_ESCAPE) {
            cancel_hotkey_capture(hwnd);
            return;
        }
        const uint32_t mods = nax::hk::current_sync_modifiers();
        if (mods == 0u && (code == VK_DELETE || code == VK_BACK)) {
            finish_hotkey_capture(hwnd, 0u);
            return;
        }
        const uint32_t chord = nax::hk::make_chord(code, mods);
        if (is_bindable_hotkey_vk(chord)) {
            finish_hotkey_capture(hwnd, chord);
        }
        return;
    }

    uint32_t menu_vk = 0x2D;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        menu_vk = cfg_.hotkey_menu;
    }
    // HotkeyMenu (default Insert) is owned exclusively by poll_hotkeys_and_overlay() to avoid double-toggle races.
    if (vk == VK_ESCAPE && menu_vk != VK_ESCAPE) {
        set_visible_on_ui_thread(false);
        return;
    }
    if (vk == VK_TAB) {
        end_active_drag(true);
        active_tab_ = (active_tab_ + 1) % 4;
        focus_row_ = 0;
        hover_id_ = -1;
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    const int num_rows = (active_tab_ == 0) ? 23 : (active_tab_ == 1 ? 18 : (active_tab_ == 2 ? 1 : 7));
    if (vk == VK_UP) {
        focus_row_ = (focus_row_ + num_rows - 1) % num_rows;
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }
    if (vk == VK_DOWN) {
        focus_row_ = (focus_row_ + 1) % num_rows;
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (active_tab_ == 3) {
        if ((vk == VK_RETURN || vk == VK_SPACE) && focus_row_ >= 0 && focus_row_ < 6) {
            capturing_hotkey_idx_ = focus_row_;
            capturing_hotkey_.store(true, std::memory_order_release);
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return;
        }
        if ((vk == VK_DELETE || vk == VK_BACK) && focus_row_ >= 1 && focus_row_ < 6) {
            capturing_hotkey_idx_ = focus_row_;
            finish_hotkey_capture(hwnd, 0u);
            return;
        }
        if ((vk == VK_RETURN || vk == VK_SPACE) && focus_row_ == 6) {
            AutoLootConfig snapshot{};
            std::wstring path_copy;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                cfg_.audio_feedback = !cfg_.audio_feedback;
                save_in_flight_.store(true, std::memory_order_release);
                clamp_config(cfg_);
                snapshot = cfg_;
                path_copy = ini_path_;
            }
            commit_config_change_from_snapshot(snapshot, path_copy, true);
            return;
        }
        return;
    }

    bool changed = false;
    AutoLootConfig snapshot{};
    std::wstring path_copy;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_tab_ == 0) {
            if (focus_row_ == 0 && (vk == VK_LEFT || vk == VK_RIGHT)) {
                cfg_.range_meters = std::clamp(cfg_.range_meters + (vk == VK_RIGHT ? 5.0f : -5.0f), 1.0f, 200.0f);
                changed = true;
            } else if (focus_row_ == 13 && (vk == VK_LEFT || vk == VK_RIGHT)) {
                if (vk == VK_LEFT && cfg_.inventory_free_slot_reserve > 0u) {
                    --cfg_.inventory_free_slot_reserve;
                    changed = true;
                } else if (vk == VK_RIGHT && cfg_.inventory_free_slot_reserve < 20u) {
                    ++cfg_.inventory_free_slot_reserve;
                    changed = true;
                }
            } else if (focus_row_ == 22 && (vk == VK_LEFT || vk == VK_RIGHT)) {
                if (vk == VK_LEFT && cfg_.min_rarity > 0) {
                    --cfg_.min_rarity;
                    changed = true;
                } else if (vk == VK_RIGHT && cfg_.min_rarity < kMaxRarityValue) {
                    ++cfg_.min_rarity;
                    changed = true;
                }
            } else if (focus_row_ >= 1 && focus_row_ <= 21 && focus_row_ != 13 && (vk == VK_SPACE || vk == VK_RETURN)) {
                switch (focus_row_) {
                    case 1: cfg_.enabled = !cfg_.enabled; break;
                    case 2: cfg_.loot_dead_bodies = !cfg_.loot_dead_bodies; break;
                    case 3: cfg_.loot_ground_items = !cfg_.loot_ground_items; break;
                    case 4: cfg_.loot_furniture = !cfg_.loot_furniture; break;
                    case 5: cfg_.loot_herbs = !cfg_.loot_herbs; break;
                    case 6: cfg_.loot_ores_and_wood = !cfg_.loot_ores_and_wood; break;
                    case 7: cfg_.loot_gatherables = !cfg_.loot_gatherables; break;
                    case 8: cfg_.loot_insects = !cfg_.loot_insects; break;
                    case 9: cfg_.loot_critters = !cfg_.loot_critters; break;
                    case 10: cfg_.loot_birds = !cfg_.loot_birds; break;
                    case 11: cfg_.loot_fish = !cfg_.loot_fish; break;
                    case 12: cfg_.stop_when_inventory_full = !cfg_.stop_when_inventory_full; break;
                    case 14: cfg_.auto_butcher_birds = !cfg_.auto_butcher_birds; break;
                    case 15: cfg_.auto_open_loot_bags = !cfg_.auto_open_loot_bags; break;
                    case 16: cfg_.protect_released_creatures = !cfg_.protect_released_creatures; break;
                    case 17: cfg_.pause_near_player_housing = !cfg_.pause_near_player_housing; break;
                    case 18: cfg_.suppress_loot_notifications = !cfg_.suppress_loot_notifications; break;
                    case 19: cfg_.loot_dropped_items_only = !cfg_.loot_dropped_items_only; break;
                    case 20: cfg_.loot_unmined_ore_veins = !cfg_.loot_unmined_ore_veins; break;
                    case 21: cfg_.allow_stealing = !cfg_.allow_stealing; break;
                    default: break;
                }
                changed = true;
            }
        } else if (active_tab_ == 2) {
            if (focus_row_ == 0 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.protect_romance_gift_items = !cfg_.protect_romance_gift_items;
                changed = true;
            }
        } else {
            // Auto-Sell rows: 0=Enable, 1=Tools, 2=Active Quest Items, 3=Camp Donations, 4=Romance Gifts, 5=Keep Best Gear, 6=Auto-Read Docs, 7=Sell Learned Papers, 8=Default Rule, 9..17=Categories
            if (focus_row_ == 0 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.auto_sell_enabled = !cfg_.auto_sell_enabled;
                changed = true;
            } else if (focus_row_ == 1 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.protect_tools_and_utility = !cfg_.protect_tools_and_utility;
                changed = true;
            } else if (focus_row_ == 2 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.protect_active_quest_items = !cfg_.protect_active_quest_items;
                changed = true;
            } else if (focus_row_ == 3 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.protect_camp_donation_items = !cfg_.protect_camp_donation_items;
                changed = true;
            } else if (focus_row_ == 4 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.protect_romance_gift_items = !cfg_.protect_romance_gift_items;
                changed = true;
            } else if (focus_row_ == 5 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.keep_best_equipment_per_type = !cfg_.keep_best_equipment_per_type;
                changed = true;
            } else if (focus_row_ == 6 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.auto_read_documents = !cfg_.auto_read_documents;
                changed = true;
            } else if (focus_row_ == 7 && (vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.sell_learned_papers = !cfg_.sell_learned_papers;
                changed = true;
            } else if (focus_row_ == 8 && (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_SPACE || vk == VK_RETURN)) {
                cfg_.sell_default_below_rarity =
                    step_default_sell_rule(cfg_.sell_default_below_rarity, vk == VK_LEFT ? -1 : 1);
                changed = true;
            } else if (focus_row_ >= 9 && focus_row_ <= 17 &&
                       (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_SPACE || vk == VK_RETURN)) {
                uint8_t* ptr = category_rule_ptr(cfg_, focus_row_ - 9);
                if (ptr) {
                    *ptr = step_category_sell_rule(*ptr, vk == VK_LEFT ? -1 : 1);
                    changed = true;
                }
            }
        }
        if (changed) {
            save_in_flight_.store(true, std::memory_order_release);
            clamp_config(cfg_);
            snapshot = cfg_;
            path_copy = ini_path_;
        }
    }

    if (changed) {
        commit_config_change_from_snapshot(snapshot, path_copy, true);
    }
}

void OverlayMenu::paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    HDC mem_dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, kWinWidth, kWinHeight);
    HGDIOBJ old_bmp = SelectObject(mem_dc, bmp);

    AutoLootConfig cfg{};
    OverlayRuntimeStatus st{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cfg = cfg_;
        st = status_;
    }

    const LayoutRects l = compute_layout();
    const LanguagePack& lang_pack = lang_catalog_.resolve(cfg.ui_language_code);
    const UiStrings& tr = lang_pack.strings;
    SetBkMode(mem_dc, TRANSPARENT);

    RECT full{0, 0, kWinWidth, kWinHeight};
    HBRUSH bg_br = CreateSolidBrush(kColBg);
    FillRect(mem_dc, &full, bg_br);
    DeleteObject(bg_br);

    // Header
    HBRUSH hdr_br = CreateSolidBrush(kColHeader);
    FillRect(mem_dc, &l.header, hdr_br);
    DeleteObject(hdr_br);
    HPEN sep_pen = CreatePen(PS_SOLID, 1, kColBorder);
    HGDIOBJ old_pen = SelectObject(mem_dc, sep_pen);
    MoveToEx(mem_dc, 0, kHeaderHeight - 1, nullptr);
    LineTo(mem_dc, kWinWidth, kHeaderHeight - 1);
    SelectObject(mem_dc, old_pen);
    DeleteObject(sep_pen);

    SelectObject(mem_dc, font_title_);
    SetTextColor(mem_dc, kColAccent);
    RECT title_rc{kPadX, 10, l.btn_lang.left - 8, 32};
    const std::wstring title_txt = std::wstring(L"NAX-AUTOLOOT ") + kAutoLootVersionW;
    DrawTextW(mem_dc, title_txt.c_str(), -1, &title_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    SelectObject(mem_dc, font_small_);
    SetTextColor(mem_dc, kColMuted);
    RECT sub_rc{kPadX, 31, l.btn_lang.left - 6, 47};
    const std::wstring menu_key_lbl = hotkey_wide_name(cfg.hotkey_menu, cfg.ui_language);
    const std::wstring sub_txt = format_ui_template(tr.header_hint, {{L"key", menu_key_lbl}});
    DrawTextW(mem_dc, sub_txt.c_str(), -1, &sub_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    // Language selector pill: segmented EN | DE when only built-ins exist, compact cycling pill when extra packs exist.
    if (!lang_catalog_.has_external_packs()) {
        const bool is_de = (lang_pack.code == "de");
        draw_round_box(mem_dc, l.btn_lang, hover_id_ == kIdBtnLang ? kColCardHover : kColCard,
            hover_id_ == kIdBtnLang ? kColAccentHover : kColBorder, 7);
        const int lang_mid = (l.btn_lang.left + l.btn_lang.right) / 2;
        RECT en_rc{l.btn_lang.left + 2, l.btn_lang.top + 2, lang_mid, l.btn_lang.bottom - 2};
        RECT de_rc{lang_mid, l.btn_lang.top + 2, l.btn_lang.right - 2, l.btn_lang.bottom - 2};
        draw_round_box(mem_dc, is_de ? de_rc : en_rc, kColAccent, kColAccentHover, 5);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, is_de ? kColMuted : kColText);
        DrawTextW(mem_dc, L"EN", -1, &en_rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SetTextColor(mem_dc, is_de ? kColText : kColMuted);
        DrawTextW(mem_dc, L"DE", -1, &de_rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    } else {
        draw_round_box(mem_dc, l.btn_lang, hover_id_ == kIdBtnLang ? kColAccentHover : kColAccent,
            hover_id_ == kIdBtnLang ? kColAccentHover : kColBorder, 7);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColText);
        RECT badge_lbl_rc{l.btn_lang.left + 3, l.btn_lang.top, l.btn_lang.right - 3, l.btn_lang.bottom};
        DrawTextW(mem_dc, lang_pack.badge.c_str(), -1, &badge_lbl_rc,
            DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    std::wstring inv_txt;
    COLORREF inv_col = kColMuted;
    if (st.world_ready && st.inventory.valid) {
        const std::wstring used_w = std::to_wstring(st.inventory.used_slots);
        const std::wstring max_w = std::to_wstring(st.inventory.max_slots);
        const uint32_t eff_reserve = cfg.stop_when_inventory_full ? cfg.inventory_free_slot_reserve : 0u;
        if (st.paused_near_housing && cfg.pause_near_player_housing) {
            inv_txt = tr.bag_housing;
            inv_col = kColGold;
        } else if (st.inventory.is_full(eff_reserve)) {
            inv_txt = format_ui_template(tr.bag_full_fmt, {{L"used", used_w}, {L"max", max_w}});
            inv_col = kColAccent;
        } else {
            inv_txt = format_ui_template(tr.bag_fmt, {{L"used", used_w}, {L"max", max_w}});
            inv_col = kColGreen;
        }
    } else {
        inv_txt = tr.world_idle;
    }
    RECT badge_rc{kWinWidth - kPadX - 122, 13, kWinWidth - kPadX, 39};
    draw_round_box(mem_dc, badge_rc, kColCard, inv_col, 8);
    SelectObject(mem_dc, font_section_);
    SetTextColor(mem_dc, inv_col);
    DrawTextW(mem_dc, inv_txt.c_str(), -1, &badge_rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    // Tab bar
    SelectObject(mem_dc, font_section_);
    const bool loot_tab_active = (active_tab_ == 0);
    draw_round_box(mem_dc, l.tab_loot,
        loot_tab_active ? kColAccent : (hover_id_ == kIdTabLoot ? kColCardHover : kColCard),
        loot_tab_active ? kColAccentHover : kColBorder, 6);
    SetTextColor(mem_dc, loot_tab_active ? kColText : kColMuted);
    DrawTextW(mem_dc, (cfg.enabled ? tr.tab_loot_on : tr.tab_loot_off).c_str(), -1,
        const_cast<RECT*>(&l.tab_loot), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    const bool sell_tab_active = (active_tab_ == 1);
    draw_round_box(mem_dc, l.tab_sell,
        sell_tab_active ? kColAccent : (hover_id_ == kIdTabSell ? kColCardHover : kColCard),
        sell_tab_active ? kColAccentHover : kColBorder, 6);
    SetTextColor(mem_dc, sell_tab_active ? kColText : (cfg.auto_sell_enabled ? kColGold : kColMuted));
    DrawTextW(mem_dc, (cfg.auto_sell_enabled ? tr.tab_sell_on : tr.tab_sell_off).c_str(), -1,
        const_cast<RECT*>(&l.tab_sell), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    const bool gifts_tab_active = (active_tab_ == 2);
    draw_round_box(mem_dc, l.tab_gifts,
        gifts_tab_active ? kColAccent : (hover_id_ == kIdTabGifts ? kColCardHover : kColCard),
        gifts_tab_active ? kColAccentHover : (st.nearby_gift_guide.found ? kColGreen : kColBorder), 6);
    SetTextColor(mem_dc, gifts_tab_active ? kColText : (st.nearby_gift_guide.found ? kColGreen : kColMuted));
    DrawTextW(mem_dc, tr.tab_gifts.c_str(), -1,
        const_cast<RECT*>(&l.tab_gifts), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    const bool hk_tab_active = (active_tab_ == 3);
    draw_round_box(mem_dc, l.tab_hotkeys,
        hk_tab_active ? kColAccent : (hover_id_ == kIdTabHotkeys ? kColCardHover : kColCard),
        hk_tab_active ? kColAccentHover : kColBorder, 6);
    SetTextColor(mem_dc, hk_tab_active ? kColText : kColMuted);
    DrawTextW(mem_dc, tr.tab_hotkeys.c_str(), -1,
        const_cast<RECT*>(&l.tab_hotkeys), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

    if (active_tab_ == 0) {
        // --- AUTO-LOOT TAB ---
        const int y = kHeaderHeight + kTabBarHeight + 12;
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, focus_row_ == 0 ? kColAccent : kColMuted);
        const std::wstring range_val = std::to_wstring(static_cast<long long>(std::llround(cfg.range_meters)));
        const std::wstring range_lbl = format_ui_template(tr.range_fmt, {{L"range", range_val}});
        RECT rng_rc{kPadX, y, kWinWidth - kPadX - 80, y + 22};
        DrawTextW(mem_dc, range_lbl.c_str(), -1, &rng_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        draw_round_box(mem_dc, l.range_minus, hover_id_ == kIdRangeMinus ? kColCardHover : kColCard, kColBorder, 6);
        draw_round_box(mem_dc, l.range_plus, hover_id_ == kIdRangePlus ? kColCardHover : kColCard, kColBorder, 6);
        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, kColText);
        DrawTextW(mem_dc, L"-", -1, const_cast<RECT*>(&l.range_minus), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        DrawTextW(mem_dc, L"+", -1, const_cast<RECT*>(&l.range_plus), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        const int cy = (l.slider_bar.top + l.slider_bar.bottom) / 2;
        RECT track{l.slider_bar.left, cy - 4, l.slider_bar.right, cy + 4};
        draw_round_box(mem_dc, track, kColTrack, kColTrack, 6);
        const float t = std::clamp((cfg.range_meters - 1.0f) / 99.0f, 0.0f, 1.0f);
        const int thumb_x = l.slider_bar.left + static_cast<int>(t * static_cast<float>(l.slider_bar.right - l.slider_bar.left));
        RECT fill_rc{track.left, track.top, std::max<int>(static_cast<int>(track.left) + 4, thumb_x), track.bottom};
        draw_round_box(mem_dc, fill_rc, kColAccent, kColAccent, 6);
        RECT thumb{thumb_x - 7, cy - 8, thumb_x + 7, cy + 8};
        draw_round_box(mem_dc, thumb, kColText, kColAccent, 8);

        SelectObject(mem_dc, font_small_);
        for (int i = 0; i < 5; ++i) {
            const bool active = std::fabs(cfg.range_meters - kRangePresets[i]) < 0.5f;
            const bool hov = (hover_id_ == kIdPreset0 + i);
            draw_round_box(mem_dc, l.presets[i], active ? kColAccent : (hov ? kColCardHover : kColCard),
                active ? kColAccentHover : kColBorder, 6);
            SetTextColor(mem_dc, active ? kColText : kColMuted);
            DrawTextW(mem_dc, kRangePresetLabels[i], -1, const_cast<RECT*>(&l.presets[i]), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, kColMuted);
        RECT type_hdr{kPadX, l.toggles[0].top - 18, kWinWidth - kPadX, l.toggles[0].top - 2};
        DrawTextW(mem_dc, tr.sec_loot_types.c_str(), -1, &type_hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        struct ToggleRow {
            const wchar_t* label;
            bool on;
            bool warn_when_on;
        };
        const std::wstring toggle_lbl0 = format_label_with_hotkey(tr.toggle_labels[0], cfg.hotkey_toggle, cfg.ui_language);
        const ToggleRow rows[16] = {
            {toggle_lbl0.c_str(), cfg.enabled, false},
            {tr.toggle_labels[1].c_str(), cfg.loot_dead_bodies, false},
            {tr.toggle_labels[2].c_str(), cfg.loot_ground_items, false},
            {tr.toggle_labels[3].c_str(), cfg.loot_furniture, false},
            {tr.toggle_labels[4].c_str(), cfg.loot_herbs, false},
            {tr.toggle_labels[5].c_str(), cfg.loot_ores_and_wood, false},
            {tr.toggle_labels[6].c_str(), cfg.loot_gatherables, false},
            {tr.toggle_labels[7].c_str(), cfg.loot_critters, false},
            {tr.toggle_labels[8].c_str(), cfg.loot_birds, false},
            {tr.toggle_labels[9].c_str(), cfg.loot_fish, false},
            {tr.toggle_labels[10].c_str(), cfg.stop_when_inventory_full, false},
            {tr.toggle_labels[11].c_str(), cfg.auto_butcher_birds, false},
            {tr.toggle_labels[12].c_str(), cfg.auto_open_loot_bags, false},
            {tr.toggle_labels[13].c_str(), cfg.loot_dropped_items_only, false},
            {tr.toggle_labels[14].c_str(), cfg.loot_unmined_ore_veins, false},
            {tr.toggle_labels[15].c_str(), cfg.allow_stealing, true},
        };

        static constexpr int kToggleFocusIdx[16] = {
            1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 14, 15, 19, 20, 21
        };
        auto draw_toggle_card = [&](const RECT& rc, const wchar_t* label, bool on, bool warn_when_on,
                                    bool compact, int ctrl_id, int foc_idx) {
            const bool hov = (hover_id_ == ctrl_id);
            const bool foc = (focus_row_ == foc_idx);
            draw_round_box(mem_dc, rc, hov ? kColCardHover : kColCard, foc ? kColAccent : kColBorder, 6);
            SelectObject(mem_dc, compact ? font_small_ : font_body_);
            RECT lbl_rc = rc;
            lbl_rc.left += compact ? 9 : 12;
            lbl_rc.right -= compact ? 44 : 64;
            SetTextColor(mem_dc, warn_when_on && on ? kColWarn : kColText);
            DrawTextW(mem_dc, label, -1, &lbl_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            const int pill_w = compact ? 34 : 42;
            const int pill_pad_r = compact ? 7 : 10;
            const int pill_pad_y = 4;
            RECT pill{rc.right - pill_w - pill_pad_r, rc.top + pill_pad_y,
                      rc.right - pill_pad_r, rc.bottom - pill_pad_y};
            const COLORREF on_col = warn_when_on ? kColWarn : kColGreen;
            draw_round_box(mem_dc, pill, on ? on_col : kColTrack, on ? on_col : kColBorder, 10);
            const int knob_w = compact ? 12 : 15;
            const int kx = on ? (pill.right - knob_w - 2) : (pill.left + 2);
            RECT knob{kx, pill.top + 2, kx + knob_w, pill.bottom - 2};
            draw_round_box(mem_dc, knob, kColText, kColText, 8);
        };

        for (int i = 0; i < 16; ++i) {
            const bool compact = (i >= 1 && i <= 12);
            draw_toggle_card(l.toggles[i], rows[i].label, rows[i].on, rows[i].warn_when_on,
                compact, kIdToggleEnabled + i, kToggleFocusIdx[i]);
        }
        draw_toggle_card(l.toggle_insects, tr.toggle_insects.c_str(), cfg.loot_insects, false, true, kIdToggleInsects, 8);
        draw_toggle_card(l.toggle_protect_released, tr.toggle_protect_released.c_str(), cfg.protect_released_creatures, false, true, kIdToggleProtectReleased, 16);
        draw_toggle_card(l.toggle_pause_housing, tr.toggle_pause_housing.c_str(), cfg.pause_near_player_housing, false, true, kIdTogglePauseHousing, 17);
        draw_toggle_card(l.toggle_suppress_notif, tr.toggle_suppress_loot_notif.c_str(), cfg.suppress_loot_notifications, false, false, kIdToggleSuppressNotif, 18);

        // Row 6 Right: Free-Slot Reserve stepper (0..20)
        {
            const bool foc = (focus_row_ == 13);
            draw_round_box(mem_dc, l.inv_reserve_row, kColCard, foc ? kColAccent : kColBorder, 6);
            SelectObject(mem_dc, font_small_);
            const std::wstring slots_w = std::to_wstring(cfg.inventory_free_slot_reserve);
            const std::wstring res_lbl = format_ui_template(tr.inv_reserve_fmt, {{L"slots", slots_w}});
            RECT lbl_rc = l.inv_reserve_row;
            lbl_rc.left += 9;
            lbl_rc.right = l.inv_reserve_minus.left - 4;
            SetTextColor(mem_dc, cfg.stop_when_inventory_full ? kColText : kColMuted);
            DrawTextW(mem_dc, res_lbl.c_str(), -1, &lbl_rc,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            draw_round_box(mem_dc, l.inv_reserve_minus,
                hover_id_ == kIdInvReserveMinus ? kColCardHover : kColTrack, kColBorder, 4);
            draw_round_box(mem_dc, l.inv_reserve_plus,
                hover_id_ == kIdInvReservePlus ? kColCardHover : kColTrack, kColBorder, 4);
            SetTextColor(mem_dc, kColText);
            DrawTextW(mem_dc, L"-", -1, const_cast<RECT*>(&l.inv_reserve_minus), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            DrawTextW(mem_dc, L"+", -1, const_cast<RECT*>(&l.inv_reserve_plus), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, focus_row_ == 22 ? kColAccent : kColMuted);
        RECT rar_hdr{kPadX, l.rarities[0].top - 19, kWinWidth - kPadX, l.rarities[0].top - 3};
        DrawTextW(mem_dc, tr.sec_min_rarity.c_str(), -1, &rar_hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        SelectObject(mem_dc, font_small_);
        for (int i = 0; i < 6; ++i) {
            const bool sel = (cfg.min_rarity == static_cast<uint8_t>(i));
            const bool hov = (hover_id_ == kIdRarity0 + i);
            const COLORREF rc_col = kRarityColors[i];
            draw_round_box(mem_dc, l.rarities[i], sel ? RGB(42, 46, 62) : (hov ? kColCardHover : kColCard),
                sel ? rc_col : kColBorder, 6);
            SetTextColor(mem_dc, sel ? rc_col : kColMuted);
            DrawTextW(mem_dc, tr.rarity_names[i].c_str(), -1, const_cast<RECT*>(&l.rarities[i]), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        }

        RECT hint_rc{kPadX, l.rarities[5].bottom + 4, kWinWidth - kPadX, l.rarities[5].bottom + 19};
        SetTextColor(mem_dc, kColMuted);
        DrawTextW(mem_dc, tr.rarity_hint.c_str(), -1, &hint_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        const std::wstring sweep_lbl = format_label_with_hotkey(tr.btn_sweep, cfg.hotkey_instant_sweep, cfg.ui_language);
        draw_round_box(mem_dc, l.btn_left, hover_id_ == kIdBtnSweep ? kColAccentHover : kColAccent, kColAccentHover, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, sweep_lbl, l.btn_left);

        const std::wstring dump_lbl = format_label_with_hotkey(tr.btn_dump, cfg.hotkey_dump_nearby, cfg.ui_language);
        draw_round_box(mem_dc, l.btn_mid, hover_id_ == kIdBtnDump ? kColCardHover : kColCard, kColBorder, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, dump_lbl, l.btn_mid);
    } else if (active_tab_ == 1) {
        // --- AUTO-SELL TAB ---
        const bool en_hov = (hover_id_ == kIdToggleAutoSell);
        draw_round_box(mem_dc, l.sell_enable_toggle, en_hov ? kColCardHover : kColCard,
            focus_row_ == 0 ? kColAccent : (cfg.auto_sell_enabled ? kColGold : kColBorder), 6);

        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, cfg.auto_sell_enabled ? kColGold : kColText);
        RECT en_t{l.sell_enable_toggle.left + 12, l.sell_enable_toggle.top + 3, l.sell_enable_toggle.right - 64, l.sell_enable_toggle.top + 20};
        DrawTextW(mem_dc, tr.sell_enable_title.c_str(), -1, &en_t, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColMuted);
        RECT en_s{l.sell_enable_toggle.left + 12, l.sell_enable_toggle.top + 19, l.sell_enable_toggle.right - 64, l.sell_enable_toggle.bottom - 2};
        DrawTextW(mem_dc, (st.auto_sell_supported ? tr.sell_enable_sub_ok : tr.sell_enable_sub_unavail).c_str(),
            -1, &en_s, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        RECT en_pill{l.sell_enable_toggle.right - 52, l.sell_enable_toggle.top + 8,
                     l.sell_enable_toggle.right - 10, l.sell_enable_toggle.bottom - 8};
        draw_round_box(mem_dc, en_pill, cfg.auto_sell_enabled ? kColGold : kColTrack,
            cfg.auto_sell_enabled ? kColGold : kColBorder, 10);
        const int ekx = cfg.auto_sell_enabled ? (en_pill.right - 17) : (en_pill.left + 2);
        RECT eknob{ekx, en_pill.top + 2, ekx + 15, en_pill.bottom - 2};
        draw_round_box(mem_dc, eknob, kColText, kColText, 8);

        // Guardrail toggles: Tools & Utility, Active Quest Items, Keep Best Gear per Type, Sell Learned Papers
        struct SellGuardRow {
            RECT rc;
            int id;
            int row_idx;
            const wchar_t* label;
            bool on;
            bool warn_when_off;
        };
        const SellGuardRow guard_rows[7] = {
            {l.sell_protect_tools_toggle, kIdToggleProtectTools, 1, tr.sell_protect_tools.c_str(), cfg.protect_tools_and_utility, true},
            {l.sell_protect_quest_toggle, kIdToggleProtectQuest, 2, tr.sell_protect_quest.c_str(),
                cfg.protect_active_quest_items && st.quest_guard_supported, true},
            {l.sell_protect_camp_toggle, kIdToggleProtectCamp, 3, tr.sell_protect_camp.c_str(), cfg.protect_camp_donation_items, false},
            {l.sell_protect_romance_toggle, kIdToggleProtectRomanceGifts, 4, tr.sell_protect_romance_gifts.c_str(), cfg.protect_romance_gift_items, true},
            {l.sell_keep_best_equip_toggle, kIdToggleKeepBestEquip, 5, tr.sell_keep_best_equip.c_str(), cfg.keep_best_equipment_per_type, true},
            {l.sell_auto_read_docs_toggle, kIdToggleAutoReadDocuments, 6, tr.sell_auto_read_documents.c_str(), cfg.auto_read_documents, false},
            {l.sell_learned_papers_toggle, kIdToggleSellLearnedPapers, 7, tr.sell_learned_papers.c_str(), cfg.sell_learned_papers, false},
        };
        SelectObject(mem_dc, font_small_);
        for (const auto& gr : guard_rows) {
            const bool hov = (hover_id_ == gr.id);
            const bool compact_pair = (gr.id == kIdToggleKeepBestEquip || gr.id == kIdToggleAutoReadDocuments || gr.id == kIdToggleSellLearnedPapers);
            const bool quest_unavail = (gr.id == kIdToggleProtectQuest && cfg.protect_active_quest_items && !st.quest_guard_supported);
            draw_round_box(mem_dc, gr.rc, hov ? kColCardHover : kColCard,
                focus_row_ == gr.row_idx ? kColAccent : (quest_unavail ? kColWarn : (gr.on ? kColGreen : kColBorder)), 6);
            SetTextColor(mem_dc, (gr.on && !quest_unavail) ? kColText : (gr.warn_when_off ? kColWarn : kColMuted));
            RECT glbl{gr.rc.left + (compact_pair ? 9 : 12), gr.rc.top, gr.rc.right - (compact_pair ? 44 : 64), gr.rc.bottom};
            DrawTextW(mem_dc, gr.label, -1, &glbl, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            const bool pill_on = (gr.id == kIdToggleProtectQuest) ? cfg.protect_active_quest_items : gr.on;
            const COLORREF pill_col = quest_unavail ? kColWarn : (pill_on ? kColGreen : kColTrack);
            if (compact_pair) {
                RECT gpill{gr.rc.right - 39, gr.rc.top + 4, gr.rc.right - 7, gr.rc.bottom - 4};
                draw_round_box(mem_dc, gpill, pill_col, pill_on ? pill_col : kColBorder, 8);
                const int gkx = pill_on ? (gpill.right - 14) : (gpill.left + 2);
                RECT gknob{gkx, gpill.top + 2, gkx + 12, gpill.bottom - 2};
                draw_round_box(mem_dc, gknob, kColText, kColText, 6);
            } else {
                RECT gpill{gr.rc.right - 52, gr.rc.top + 4, gr.rc.right - 10, gr.rc.bottom - 4};
                draw_round_box(mem_dc, gpill, pill_col, pill_on ? pill_col : kColBorder, 10);
                const int gkx = pill_on ? (gpill.right - 17) : (gpill.left + 2);
                RECT gknob{gkx, gpill.top + 2, gkx + 15, gpill.bottom - 2};
                draw_round_box(mem_dc, gknob, kColText, kColText, 8);
            }
        }

        // Equipment Refinement filter stepper (0 = Any, 1..20 = sell only < +N; keep +N and up)
        {
            const bool active_ref = (cfg.sell_equipment_below_refinement > 0u);
            draw_round_box(mem_dc, l.sell_equip_ref_row, kColCard, active_ref ? kColGreen : kColBorder, 6);
            SelectObject(mem_dc, font_small_);
            const std::wstring ref_lbl = active_ref
                ? format_ui_template(tr.sell_equip_ref_fmt, {{L"level", std::to_wstring(cfg.sell_equipment_below_refinement)}})
                : tr.sell_equip_ref_any;
            RECT lbl_rc = l.sell_equip_ref_row;
            lbl_rc.left += 9;
            lbl_rc.right = l.sell_equip_ref_prev.left - 4;
            SetTextColor(mem_dc, active_ref ? kColText : kColMuted);
            DrawTextW(mem_dc, ref_lbl.c_str(), -1, &lbl_rc,
                DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            draw_round_box(mem_dc, l.sell_equip_ref_prev,
                hover_id_ == kIdSellEquipRefPrev ? kColCardHover : kColTrack, kColBorder, 4);
            draw_round_box(mem_dc, l.sell_equip_ref_next,
                hover_id_ == kIdSellEquipRefNext ? kColCardHover : kColTrack, kColBorder, 4);
            SetTextColor(mem_dc, kColText);
            DrawTextW(mem_dc, L"-", -1, const_cast<RECT*>(&l.sell_equip_ref_prev), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            DrawTextW(mem_dc, L"+", -1, const_cast<RECT*>(&l.sell_equip_ref_next), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }

        // Default rule row
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, kColMuted);
        RECT def_hdr{kPadX, l.sell_default_row.top - 16, kWinWidth - kPadX, l.sell_default_row.top - 2};
        DrawTextW(mem_dc, tr.sec_default_sell.c_str(), -1, &def_hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        const bool def_hov = (hover_id_ == kIdSellDefaultRow);
        draw_round_box(mem_dc, l.sell_default_row, def_hov ? kColCardHover : kColCard,
            focus_row_ == 8 ? kColAccent : kColBorder, 6);
        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, kColText);
        RECT def_lbl{l.sell_default_row.left + 12, l.sell_default_row.top, l.sell_default_prev.left - 8, l.sell_default_row.bottom};
        DrawTextW(mem_dc, tr.default_sell_label.c_str(), -1, &def_lbl, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        draw_round_box(mem_dc, l.sell_default_prev, hover_id_ == kIdSellDefaultPrev ? kColCardHover : kColBg, kColBorder, 5);
        draw_round_box(mem_dc, l.sell_default_next, hover_id_ == kIdSellDefaultNext ? kColCardHover : kColBg, kColBorder, 5);
        SetTextColor(mem_dc, kColText);
        DrawTextW(mem_dc, L"<", -1, const_cast<RECT*>(&l.sell_default_prev), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        DrawTextW(mem_dc, L">", -1, const_cast<RECT*>(&l.sell_default_next), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

        RECT def_val{l.sell_default_prev.right + 4, l.sell_default_row.top + 4, l.sell_default_next.left - 4, l.sell_default_row.bottom - 4};
        const COLORREF def_col = sell_rule_color(cfg.sell_default_below_rarity);
        draw_round_box(mem_dc, def_val, RGB(32, 36, 48), def_col, 5);
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, def_col);
        DrawTextW(mem_dc, sell_rule_wide_short(cfg.sell_default_below_rarity, tr).c_str(), -1, &def_val, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        // Per-category override rows
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, kColMuted);
        RECT cat_hdr{kPadX, l.sell_cat_row[0].top - 16, kWinWidth - kPadX, l.sell_cat_row[0].top - 2};
        DrawTextW(mem_dc, tr.sec_cat_overrides.c_str(), -1, &cat_hdr, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        for (int i = 0; i < 9; ++i) {
            const uint8_t raw_rule = category_rule_val(cfg, i);
            const bool is_inherit = (raw_rule == kSellRuleUseDefault);
            const uint8_t eff_rule = is_inherit ? cfg.sell_default_below_rarity : raw_rule;
            const COLORREF rc_col = sell_rule_color(eff_rule);
            const bool rhov = (hover_id_ == kIdSellCatRowBase + i);

            draw_round_box(mem_dc, l.sell_cat_row[i], rhov ? kColCardHover : kColCard,
                focus_row_ == (i + 9) ? kColAccent : kColBorder, 6);

            SelectObject(mem_dc, font_body_);
            SetTextColor(mem_dc, kColText);
            RECT ct{l.sell_cat_row[i].left + 10, l.sell_cat_row[i].top + 1, l.sell_cat_donate[i].left - 6, l.sell_cat_row[i].top + 17};
            DrawTextW(mem_dc, tr.cat_titles[i].c_str(), -1, &ct, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, kColMuted);
            RECT cs{l.sell_cat_row[i].left + 10, l.sell_cat_row[i].top + 16, l.sell_cat_donate[i].left - 6, l.sell_cat_row[i].bottom - 1};
            DrawTextW(mem_dc, tr.cat_subtitles[i].c_str(), -1, &cs, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            const bool is_camp = category_donate_val(cfg, i);
            const bool dhov = (hover_id_ == kIdSellCatDonateBase + i);
            draw_round_box(mem_dc, l.sell_cat_donate[i],
                is_camp ? RGB(24, 52, 36) : (dhov ? kColCardHover : RGB(30, 34, 46)),
                is_camp ? kColGreen : (dhov ? kColAccent : RGB(86, 94, 114)), 5);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, is_camp ? kColGreen : kColText);
            DrawTextW(mem_dc, (is_camp ? tr.sell_mode_camp : tr.sell_mode_sell).c_str(), -1,
                const_cast<RECT*>(&l.sell_cat_donate[i]), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

            draw_round_box(mem_dc, l.sell_cat_prev[i], hover_id_ == kIdSellCatPrevBase + i ? kColCardHover : kColBg, kColBorder, 5);
            draw_round_box(mem_dc, l.sell_cat_next[i], hover_id_ == kIdSellCatNextBase + i ? kColCardHover : kColBg, kColBorder, 5);
            SelectObject(mem_dc, font_body_);
            SetTextColor(mem_dc, kColText);
            DrawTextW(mem_dc, L"<", -1, const_cast<RECT*>(&l.sell_cat_prev[i]), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            DrawTextW(mem_dc, L">", -1, const_cast<RECT*>(&l.sell_cat_next[i]), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

            RECT val_rc{l.sell_cat_prev[i].right + 4, l.sell_cat_row[i].top + 5,
                        l.sell_cat_next[i].left - 4, l.sell_cat_row[i].bottom - 5};
            draw_round_box(mem_dc, val_rc, is_inherit ? kColBg : RGB(32, 36, 48), is_inherit ? kColBorder : rc_col, 5);

            const std::wstring& eff_lbl = sell_rule_wide_short(eff_rule, tr);
            const std::wstring val_txt = is_inherit
                ? format_ui_template(tr.sell_def_fmt, {{L"rule", eff_lbl}})
                : eff_lbl;
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, is_inherit ? kColMuted : rc_col);
            DrawTextW(mem_dc, val_txt.c_str(), -1, &val_rc, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        }

        // Protected safety box
        draw_round_box(mem_dc, l.sell_safety_box, RGB(22, 26, 34), kColBorder, 6);
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, kColGreen);
        RECT saf_t{l.sell_safety_box.left + 12, l.sell_safety_box.top + 6, l.sell_safety_box.right - 12, l.sell_safety_box.top + 22};
        DrawTextW(mem_dc, tr.sec_protected.c_str(), -1, &saf_t, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColMuted);
        RECT saf_b{l.sell_safety_box.left + 12, l.sell_safety_box.top + 22, l.sell_safety_box.right - 12, l.sell_safety_box.bottom - 5};
        DrawTextW(mem_dc, tr.protected_body.c_str(), -1, &saf_b, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);

        // Live session sold stats
        draw_round_box(mem_dc, l.sell_stats_box, kColCard, kColBorder, 6);
        const double rep_pct = static_cast<double>(st.last_rep_rate) / 10000.0;
        const std::wstring sold_w = std::to_wstring(st.session_sold_items);
        const std::wstring silver_w = std::to_wstring(st.session_sold_silver);
        const std::wstring rate_w = std::to_wstring(static_cast<long long>(std::llround(rep_pct)));
        const std::wstring stat_txt = format_ui_template(
            tr.stats_fmt, {{L"sold", sold_w}, {L"silver", silver_w}, {L"rate", rate_w}});
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, st.session_sold_silver > 0 ? kColGold : kColMuted);
        DrawTextW(mem_dc, stat_txt.c_str(), -1, const_cast<RECT*>(&l.sell_stats_box), DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        // Auto-Sell Footer
        const std::wstring sell_lbl = format_label_with_hotkey(tr.btn_sell_now, cfg.hotkey_sell_now, cfg.ui_language);
        draw_round_box(mem_dc, l.btn_left, hover_id_ == kIdBtnSellNow ? kColAccentHover : kColAccent, kColAccentHover, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, sell_lbl, l.btn_left);

        draw_round_box(mem_dc, l.btn_mid, hover_id_ == kIdBtnResetSell ? kColCardHover : kColCard, kColBorder, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, tr.btn_reset_sell, l.btn_mid);
    } else if (active_tab_ == 2) {
        // --- GIFTS TAB (Contextual Love-Interest Gifting Guide) ---
        const auto& g = st.nearby_gift_guide;
        draw_round_box(mem_dc, l.gifts_banner, RGB(22, 26, 34), g.found ? kColGreen : kColBorder, 6);
        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, g.found ? kColGreen : kColText);
        std::wstring gtitle;
        if (g.found) {
            wchar_t dist_buf[32] = {};
            std::swprintf(dist_buf, 32, L"%.1f", static_cast<double>(g.distance_meters));
            gtitle = format_ui_template(tr.gifts_banner_near_fmt, {
                {L"name", utf8_to_wide_ui(g.npc_name)},
                {L"dist", dist_buf},
            });
        } else {
            gtitle = tr.gifts_banner_none;
        }
        RECT gbt{l.gifts_banner.left + 12, l.gifts_banner.top + 4, l.gifts_banner.right - 12, l.gifts_banner.top + 24};
        DrawTextW(mem_dc, gtitle.c_str(), -1, &gbt, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColMuted);
        RECT gbs{l.gifts_banner.left + 12, l.gifts_banner.top + 24, l.gifts_banner.right - 12, l.gifts_banner.bottom - 4};
        DrawTextW(mem_dc, (g.found ? tr.gifts_banner_sub_near : tr.gifts_banner_sub_none).c_str(),
            -1, &gbs, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        // Quick Protect Romance Gifts toggle
        const bool p_hov = (hover_id_ == kIdToggleProtectRomanceGifts);
        draw_round_box(mem_dc, l.gifts_protect_toggle, p_hov ? kColCardHover : kColCard,
            focus_row_ == 0 ? kColAccent : (cfg.protect_romance_gift_items ? kColGreen : kColBorder), 6);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, cfg.protect_romance_gift_items ? kColText : kColWarn);
        const std::wstring pt_lbl = format_ui_template(tr.gifts_protect_toggle_fmt,
            {{L"count", std::to_wstring(st.protected_romance_gift_count)}});
        RECT ptl{l.gifts_protect_toggle.left + 12, l.gifts_protect_toggle.top, l.gifts_protect_toggle.right - 64, l.gifts_protect_toggle.bottom};
        DrawTextW(mem_dc, pt_lbl.c_str(), -1, &ptl, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        RECT ppill{l.gifts_protect_toggle.right - 52, l.gifts_protect_toggle.top + 6,
                   l.gifts_protect_toggle.right - 10, l.gifts_protect_toggle.bottom - 6};
        draw_round_box(mem_dc, ppill, cfg.protect_romance_gift_items ? kColGreen : kColTrack,
            cfg.protect_romance_gift_items ? kColGreen : kColBorder, 10);
        const int pkx = cfg.protect_romance_gift_items ? (ppill.right - 17) : (ppill.left + 2);
        RECT pknob{pkx, ppill.top + 2, pkx + 15, ppill.bottom - 2};
        draw_round_box(mem_dc, pknob, kColText, kColText, 8);

        if (g.found && !g.gifts.empty()) {
            SelectObject(mem_dc, font_section_);
            SetTextColor(mem_dc, kColMuted);
            RECT sec_rc{kPadX, l.gifts_table_hdr.top - 16, kWinWidth - kPadX, l.gifts_table_hdr.top - 2};
            DrawTextW(mem_dc, tr.gifts_sec_list.c_str(), -1, &sec_rc, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            RECT h_item{l.gifts_table_hdr.left + 10, l.gifts_table_hdr.top, l.gifts_table_hdr.right - 170, l.gifts_table_hdr.bottom};
            RECT h_bonus{l.gifts_table_hdr.right - 166, l.gifts_table_hdr.top, l.gifts_table_hdr.right - 78, l.gifts_table_hdr.bottom};
            RECT h_bag{l.gifts_table_hdr.right - 74, l.gifts_table_hdr.top, l.gifts_table_hdr.right - 8, l.gifts_table_hdr.bottom};
            SelectObject(mem_dc, font_small_);
            DrawTextW(mem_dc, tr.gifts_col_item.c_str(), -1, &h_item, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            DrawTextW(mem_dc, tr.gifts_col_bonus.c_str(), -1, &h_bonus, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            DrawTextW(mem_dc, tr.gifts_col_bag.c_str(), -1, &h_bag, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

            const size_t n_rows = std::min<size_t>(g.gifts.size(), 10u);
            for (size_t i = 0; i < n_rows; ++i) {
                const auto& item = g.gifts[i];
                const bool have = (item.owned_count > 0u);
                const RECT& r = l.gifts_rows[i];
                draw_round_box(mem_dc, r, have ? RGB(22, 42, 30) : kColCard, have ? kColGreen : kColBorder, 6);

                SelectObject(mem_dc, font_body_);
                SetTextColor(mem_dc, have ? kColText : kColMuted);
                std::wstring nm = utf8_to_wide_ui(item.item_name);
                if (nm.empty()) nm = L"Item #" + std::to_wstring(item.item_idx);
                RECT c_item{r.left + 10, r.top, r.right - 170, r.bottom};
                DrawTextW(mem_dc, nm.c_str(), -1, &c_item, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

                SelectObject(mem_dc, font_small_);
                SetTextColor(mem_dc, item.reward_affinity > 0 ? kColGold : kColText);
                const std::wstring bonus_w = format_gift_bonus_w(item.reward_affinity, item.reward_friendly);
                RECT c_bonus{r.right - 166, r.top, r.right - 78, r.bottom};
                DrawTextW(mem_dc, bonus_w.c_str(), -1, &c_bonus, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

                RECT c_bag{r.right - 74, r.top + 5, r.right - 8, r.bottom - 5};
                draw_round_box(mem_dc, c_bag, have ? RGB(26, 68, 42) : kColBg, have ? kColGreen : kColBorder, 5);
                SetTextColor(mem_dc, have ? kColGreen : kColMuted);
                const std::wstring bag_w = have
                    ? format_ui_template(tr.gifts_in_bag_fmt, {{L"count", std::to_wstring(item.owned_count)}})
                    : tr.gifts_missing;
                DrawTextW(mem_dc, bag_w.c_str(), -1, &c_bag, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        } else {
            draw_round_box(mem_dc, l.gifts_empty_box, RGB(22, 26, 34), kColBorder, 6);
            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, kColMuted);
            RECT eb{l.gifts_empty_box.left + 14, l.gifts_empty_box.top + 14, l.gifts_empty_box.right - 14, l.gifts_empty_box.bottom - 14};
            DrawTextW(mem_dc, tr.gifts_empty_body.c_str(), -1, &eb, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        }

        // Gifts Tab Footer: Dump Log on left
        const std::wstring dump_lbl = format_label_with_hotkey(tr.btn_dump, cfg.hotkey_dump_nearby, cfg.ui_language);
        draw_round_box(mem_dc, l.btn_left, hover_id_ == kIdBtnDump ? kColCardHover : kColCard, kColBorder, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, dump_lbl, l.btn_left);
    } else {
        // --- HOTKEYS TAB ---
        draw_round_box(mem_dc, l.hk_banner, RGB(22, 26, 34), kColBorder, 6);
        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, kColText);
        RECT bt{l.hk_banner.left + 12, l.hk_banner.top + 4, l.hk_banner.right - 12, l.hk_banner.top + 23};
        DrawTextW(mem_dc, tr.hk_banner_title.c_str(), -1, &bt, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColGold);
        RECT bs{l.hk_banner.left + 12, l.hk_banner.top + 23, l.hk_banner.right - 12, l.hk_banner.bottom - 4};
        DrawTextW(mem_dc, tr.hk_banner_sub.c_str(), -1, &bs, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

        for (int i = 0; i < 6; ++i) {
            const bool is_cap = (capturing_hotkey_idx_ == i);
            const bool hov = (hover_id_ == kIdHotkeyRowBase + i);
            const bool foc = (focus_row_ == i);
            const COLORREF border_col = is_cap ? kColGold : (foc ? kColAccent : kColBorder);
            draw_round_box(mem_dc, l.hk_rows[i], hov ? kColCardHover : kColCard, border_col, 6);

            RECT badge{l.hk_rows[i].right - 114, l.hk_rows[i].top + 7, l.hk_rows[i].right - 10, l.hk_rows[i].bottom - 7};

            SelectObject(mem_dc, font_body_);
            SetTextColor(mem_dc, is_cap ? kColGold : kColText);
            RECT rt{l.hk_rows[i].left + 12, l.hk_rows[i].top + 4, badge.left - 8, l.hk_rows[i].top + 23};
            DrawTextW(mem_dc, tr.hk_titles[i].c_str(), -1, &rt, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            SelectObject(mem_dc, font_small_);
            SetTextColor(mem_dc, kColMuted);
            RECT rs{l.hk_rows[i].left + 12, l.hk_rows[i].top + 24, badge.left - 8, l.hk_rows[i].bottom - 4};
            DrawTextW(mem_dc, tr.hk_subtitles[i].c_str(), -1, &rs, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

            const uint32_t vk = hotkey_field_val(cfg, i);
            const COLORREF b_fill = is_cap ? RGB(48, 38, 22) : (vk != 0u ? RGB(32, 36, 48) : kColBg);
            const COLORREF b_edge = is_cap ? kColGold : (vk != 0u ? kColAccent : kColBorder);
            draw_round_box(mem_dc, badge, b_fill, b_edge, 6);
            SetTextColor(mem_dc, is_cap ? kColGold : (vk != 0u ? kColText : kColMuted));
            const uint32_t live_mods = is_cap ? nax::hk::current_sync_modifiers() : 0u;
            const std::wstring key_lbl = is_cap
                ? (live_mods != 0u
                    ? (nax::hk::format_modifier_prefix_w(live_mods) + L"...")
                    : tr.hk_press_key)
                : hotkey_wide_name(vk, cfg.ui_language);
            draw_fitted_button_text(mem_dc, font_section_, font_small_, key_lbl, badge);
        }

        const bool audio_hov = (hover_id_ == kIdToggleAudioFeedback);
        const bool audio_foc = (focus_row_ == 6);
        draw_round_box(mem_dc, l.hk_audio_toggle, audio_hov ? kColCardHover : kColCard,
            audio_foc ? kColAccent : (cfg.audio_feedback ? kColGreen : kColBorder), 6);
        SelectObject(mem_dc, font_body_);
        SetTextColor(mem_dc, cfg.audio_feedback ? kColText : kColMuted);
        RECT at{l.hk_audio_toggle.left + 12, l.hk_audio_toggle.top + 3, l.hk_audio_toggle.right - 64, l.hk_audio_toggle.top + 20};
        DrawTextW(mem_dc, tr.hk_audio_title.c_str(), -1, &at, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, kColMuted);
        RECT as{l.hk_audio_toggle.left + 12, l.hk_audio_toggle.top + 19, l.hk_audio_toggle.right - 64, l.hk_audio_toggle.bottom - 2};
        DrawTextW(mem_dc, tr.hk_audio_sub.c_str(), -1, &as, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        RECT apill{l.hk_audio_toggle.right - 52, l.hk_audio_toggle.top + 8,
                   l.hk_audio_toggle.right - 10, l.hk_audio_toggle.bottom - 8};
        draw_round_box(mem_dc, apill, cfg.audio_feedback ? kColGreen : kColTrack,
            cfg.audio_feedback ? kColGreen : kColBorder, 10);
        const int akx = cfg.audio_feedback ? (apill.right - 17) : (apill.left + 2);
        RECT aknob{akx, apill.top + 2, akx + 15, apill.bottom - 2};
        draw_round_box(mem_dc, aknob, kColText, kColText, 8);

        const bool any_cap = (capturing_hotkey_idx_ >= 0);
        draw_round_box(mem_dc, l.hk_info_box, any_cap ? RGB(34, 28, 18) : RGB(22, 26, 34),
            any_cap ? kColGold : kColBorder, 6);
        SelectObject(mem_dc, font_section_);
        SetTextColor(mem_dc, any_cap ? kColGold : kColGreen);
        RECT it{l.hk_info_box.left + 12, l.hk_info_box.top + 8, l.hk_info_box.right - 12, l.hk_info_box.top + 24};
        DrawTextW(mem_dc, (any_cap ? tr.hk_capture_title : tr.hk_idle_title).c_str(), -1, &it, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        SelectObject(mem_dc, font_small_);
        SetTextColor(mem_dc, any_cap ? kColText : kColMuted);
        RECT ib{l.hk_info_box.left + 12, l.hk_info_box.top + 26, l.hk_info_box.right - 12, l.hk_info_box.bottom - 6};
        DrawTextW(mem_dc, (any_cap ? tr.hk_capture_body : tr.hk_idle_body).c_str(), -1, &ib, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);

        // Hotkeys Footer
        draw_round_box(mem_dc, l.btn_left, hover_id_ == kIdBtnResetHotkeys ? kColCardHover : kColCard, kColBorder, 6);
        SetTextColor(mem_dc, kColText);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, tr.btn_reset_hotkeys, l.btn_left);

        const bool can_unbind = (focus_row_ >= 1 && focus_row_ < 6);
        draw_round_box(mem_dc, l.btn_mid,
            (can_unbind && hover_id_ == kIdBtnUnbindHotkey) ? kColCardHover : kColCard, kColBorder, 6);
        SetTextColor(mem_dc, can_unbind ? kColWarn : kColMuted);
        draw_fitted_button_text(mem_dc, font_section_, font_small_, tr.btn_unbind_hotkey, l.btn_mid);
    }

    const std::wstring close_lbl = format_label_with_hotkey(tr.btn_close, cfg.hotkey_menu, cfg.ui_language);
    draw_round_box(mem_dc, l.btn_close, hover_id_ == kIdBtnClose ? kColCardHover : kColCard, kColBorder, 6);
    SetTextColor(mem_dc, kColMuted);
    draw_fitted_button_text(mem_dc, font_section_, font_small_, close_lbl, l.btn_close);

    HPEN frame_pen = CreatePen(PS_SOLID, 1, kColBorder);
    HGDIOBJ old_fp = SelectObject(mem_dc, frame_pen);
    HGDIOBJ old_fb = SelectObject(mem_dc, GetStockObject(NULL_BRUSH));
    Rectangle(mem_dc, 0, 0, kWinWidth, kWinHeight);
    SelectObject(mem_dc, old_fp);
    SelectObject(mem_dc, old_fb);
    DeleteObject(frame_pen);

    BitBlt(hdc, 0, 0, kWinWidth, kWinHeight, mem_dc, 0, 0, SRCCOPY);
    SelectObject(mem_dc, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem_dc);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK OverlayMenu::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    OverlayMenu* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<OverlayMenu*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<OverlayMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        return self->handle_message(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT OverlayMenu::handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case kMsgToggleOverlay:
            set_visible_on_ui_thread(!visible_.load(std::memory_order_acquire));
            return 0;
        case kMsgSyncConfig:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_TIMER:
            if (wp == kTimerRefreshId && visible_.load(std::memory_order_acquire)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_PAINT:
            paint(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN:
            handle_click(hwnd, static_cast<int>(static_cast<short>(LOWORD(lp))),
                static_cast<int>(static_cast<short>(HIWORD(lp))), false);
            return 0;
        case WM_MBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                finish_hotkey_capture(hwnd, nax::hk::make_chord(VK_MBUTTON, nax::hk::current_sync_modifiers()));
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_XBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                const WORD xb = GET_XBUTTON_WPARAM(wp);
                finish_hotkey_capture(
                    hwnd,
                    nax::hk::make_chord((xb == XBUTTON1) ? VK_XBUTTON1 : VK_XBUTTON2, nax::hk::current_sync_modifiers()));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_RBUTTONDOWN:
            if (capturing_hotkey_idx_ >= 0) {
                cancel_hotkey_capture(hwnd);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_KILLFOCUS:
            cancel_hotkey_capture(hwnd);
            return 0;
        case WM_MOUSEMOVE: {
            const int x = static_cast<int>(static_cast<short>(LOWORD(lp)));
            const int y = static_cast<int>(static_cast<short>(HIWORD(lp)));
            if (dragging_window_) {
                POINT pt{x, y};
                ClientToScreen(hwnd, &pt);
                SetWindowPos(hwnd, HWND_TOPMOST, pt.x - drag_offset_.x, pt.y - drag_offset_.y, 0, 0,
                    SWP_NOSIZE | SWP_NOACTIVATE);
                has_custom_position_ = true;
                return 0;
            }
            if (dragging_slider_) {
                handle_click(hwnd, x, y, true);
                return 0;
            }
            const int new_hover = hit_test(compute_layout(), active_tab_, x, y);
            if (new_hover != hover_id_) {
                hover_id_ = new_hover;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP:
            end_active_drag(true);
            return 0;
        case WM_CAPTURECHANGED:
            end_active_drag(true);
            if (capturing_hotkey_idx_ >= 0 && reinterpret_cast<HWND>(lp) != hwnd) {
                cancel_hotkey_capture(hwnd);
            }
            return 0;
        case WM_CANCELMODE:
            end_active_drag(true);
            cancel_hotkey_capture(hwnd);
            return 0;
        case WM_KEYDOWN:
            // Ignore key auto-repeat while capturing so holding Enter/Space to enter capture cannot immediately bind itself.
            if (capturing_hotkey_idx_ >= 0 && (lp & 0x40000000) != 0) {
                return 0;
            }
            handle_keydown(hwnd, wp);
            return 0;
        case WM_SYSKEYDOWN:
            // Capture Alt+<key> combos (such as Alt+F2) and bare F10 while rebinding without triggering system menu/beep.
            if (capturing_hotkey_idx_ >= 0) {
                if ((lp & 0x40000000) == 0) {
                    handle_keydown(hwnd, wp);
                }
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (capturing_hotkey_idx_ >= 0 && nax::hk::is_modifier_vk(static_cast<uint32_t>(wp & 0xFFu))) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CLOSE:
            set_visible_on_ui_thread(false);
            if (stop_requested_.load(std::memory_order_acquire)) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace nax
