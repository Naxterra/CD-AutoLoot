#pragma once

#include <array>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nax {

struct UiStrings {
    std::wstring header_hint;
    std::wstring bag_full_fmt;
    std::wstring bag_fmt;
    std::wstring bag_housing;
    std::wstring world_idle;
    std::wstring tab_loot_on;
    std::wstring tab_loot_off;
    std::wstring tab_sell_on;
    std::wstring tab_sell_off;
    std::wstring tab_gifts;
    std::wstring tab_hotkeys;

    // Auto-Loot tab
    std::wstring range_fmt;
    std::wstring sec_loot_types;
    std::array<std::wstring, 16> toggle_labels;
    std::wstring toggle_insects;
    std::wstring toggle_protect_released;
    std::wstring toggle_pause_housing;
    std::wstring toggle_suppress_loot_notif;
    std::wstring inv_reserve_fmt;
    std::wstring sec_min_rarity;
    std::array<std::wstring, 6> rarity_names;
    std::wstring rarity_hint;
    std::wstring btn_sweep;
    std::wstring btn_dump;

    // Auto-Sell tab
    std::wstring sell_enable_title;
    std::wstring sell_enable_sub_ok;
    std::wstring sell_enable_sub_unavail;
    std::wstring sell_protect_tools;
    std::wstring sell_protect_quest;
    std::wstring sell_protect_camp;
    std::wstring sell_protect_romance_gifts;
    std::wstring sell_keep_best_equip;
    std::wstring sell_equip_ref_any;
    std::wstring sell_equip_ref_fmt;
    std::wstring sell_auto_read_documents;
    std::wstring sell_learned_papers;
    std::wstring sec_default_sell;
    std::wstring default_sell_label;
    std::wstring sec_cat_overrides;
    std::array<std::wstring, 9> cat_titles;
    std::array<std::wstring, 9> cat_subtitles;
    std::array<std::wstring, 7> sell_rules;
    std::wstring sell_def_fmt;
    std::wstring sell_mode_sell;
    std::wstring sell_mode_camp;
    std::wstring sec_protected;
    std::wstring protected_body;
    std::wstring stats_fmt;
    std::wstring btn_sell_now;
    std::wstring btn_reset_sell;

    // Gifts tab (Contextual Love-Interest Gifting Guide)
    std::wstring gifts_banner_near_fmt;
    std::wstring gifts_banner_none;
    std::wstring gifts_banner_sub_near;
    std::wstring gifts_banner_sub_none;
    std::wstring gifts_protect_toggle_fmt;
    std::wstring gifts_sec_list;
    std::wstring gifts_col_item;
    std::wstring gifts_col_bonus;
    std::wstring gifts_col_bag;
    std::wstring gifts_in_bag_fmt;
    std::wstring gifts_missing;
    std::wstring gifts_empty_body;

    // Hotkeys tab
    std::wstring hk_banner_title;
    std::wstring hk_banner_sub;
    std::array<std::wstring, 6> hk_titles;
    std::array<std::wstring, 6> hk_subtitles;
    std::wstring hk_audio_title;
    std::wstring hk_audio_sub;
    std::wstring hk_press_key;
    std::wstring hk_capture_title;
    std::wstring hk_capture_body;
    std::wstring hk_idle_title;
    std::wstring hk_idle_body;
    std::wstring btn_reset_hotkeys;
    std::wstring btn_unbind_hotkey;

    // Shared footer
    std::wstring btn_close;
};

struct LanguagePack {
    std::string code;     // Normalized lowercase code (e.g. "en", "de", "pt-br").
    std::wstring badge;   // Short uppercase pill label (1..5 chars, e.g. L"EN", L"DE", L"PT-BR").
    std::wstring name;    // Human-readable display name (e.g. L"English", L"Português (Brasil)").
    bool builtin = false;
    UiStrings strings{};
};

// Return true if code is a safe single-segment language identifier ([a-z0-9][a-z0-9_-]{0,31}).
bool is_valid_language_code(std::string_view code) noexcept;

// Normalize an arbitrary language string to lowercase [a-z0-9_-], or empty string if invalid.
std::string normalize_language_code(std::string_view raw);

// Build built-in English or German language packs.
LanguagePack make_builtin_english_pack();
LanguagePack make_builtin_german_pack();

// Parse UTF-8 INI translation text on top of a base LanguagePack (missing or empty keys preserve base).
LanguagePack parse_language_pack_text(std::string_view code, std::string_view utf8_text, const LanguagePack& base);

// Safe single-pass named placeholder formatter (replaces {name} tokens without printf format strings).
std::wstring format_ui_template(
    std::wstring_view tmpl,
    std::initializer_list<std::pair<std::wstring_view, std::wstring_view>> replacements);

// Generate a cleanly commented UTF-8 English translation template (NaxAutoLoot_lang\en.ini.template).
std::string build_language_template_ini();

// Derive the companion NaxAutoLoot_lang directory path from the NaxAutoLoot.ini path.
std::wstring derive_language_dir_from_ini_path(const std::wstring& ini_path);

class LanguageCatalog {
public:
    LanguageCatalog();

    // Reset to built-in EN/DE and load all valid UTF-8 *.ini packs from lang_dir.
    void load_from_directory(const std::wstring& lang_dir);

    const std::vector<LanguagePack>& packs() const noexcept { return packs_; }
    bool has_external_packs() const noexcept { return packs_.size() > 2; }

    // Find pack index by language code (case-insensitive); returns 0 (English) if not found.
    size_t find_index(std::string_view code) const noexcept;

    // Return the active pack for code (falls back to built-in English if code is not loaded).
    const LanguagePack& resolve(std::string_view code) const noexcept;

    // Cycle forward (+1) or backward (-1) from current_code through all loaded packs.
    std::string step_code(std::string_view current_code, int delta = 1) const;

private:
    std::vector<LanguagePack> packs_;
};

} // namespace nax
