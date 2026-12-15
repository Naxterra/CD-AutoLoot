#include "config.h"
#include "game_api.h"
#include "hotkey_chord.h"
#include "logger.h"
#include "loot_engine.h"
#include "overlay_menu.h"
#include "ui_sound.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cwctype>
#include <string>
#include <vector>

namespace {

HMODULE g_self_module = nullptr;
std::atomic<bool> g_stop_requested{false};
std::atomic<nax::SimulationTickFn> g_orig_tick_fn{nullptr};

std::wstring g_ini_path;
FILETIME g_ini_mtime{};
nax::AutoLootConfig g_cfg{};
nax::GameBridge g_bridge{};
nax::LootScheduler g_scheduler{};
nax::SellScheduler g_sell_scheduler{};
nax::OverlayMenu g_overlay{};
uint64_t g_last_sweep_ms = 0;
uint64_t g_last_sell_sweep_ms = 0;
uint64_t g_last_reload_check_ms = 0;
uint64_t g_last_prune_ms = 0;
uint32_t g_session_looted = 0;
uint32_t g_session_sold_items = 0;
int64_t g_session_sold_silver = 0;
int64_t g_last_rep_rate = 1000000;
nax::UseBoxScheduler g_use_box_scheduler;
uint64_t g_last_use_box_sweep_ms = 0;
uint32_t g_session_butchered_birds = 0;
uint32_t g_session_opened_bags = 0;
nax::ReadDocScheduler g_read_doc_scheduler;
uint64_t g_last_read_doc_sweep_ms = 0;
uint32_t g_session_read_knowledge = 0;
bool g_in_sweep = false;

// Rising-edge key latch states for Insert + F7..F11 hotkeys
bool g_prev_menu_down = false;
bool g_prev_toggle_down = false;
bool g_prev_sweep_down = false;
bool g_prev_range_down = false;
bool g_prev_dump_down = false;
bool g_prev_sell_now_down = false;

std::wstring to_lower_w(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

std::wstring get_module_path(HMODULE mod) {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD len = GetModuleFileNameW(mod, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) {
            return {};
        }
        if (len < buf.size() - 1) {
            return std::wstring(buf.data(), len);
        }
        if (buf.size() >= 32768) {
            return {};
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring get_module_dir(HMODULE mod) {
    const std::wstring path = get_module_path(mod);
    if (path.empty()) {
        return L".";
    }
    const size_t slash = path.find_last_of(L"\\/");
    return (slash != std::wstring::npos) ? path.substr(0, slash) : L".";
}

bool is_game_host_process() {
    const std::wstring exe = to_lower_w(get_module_path(nullptr));
    const size_t slash = exe.find_last_of(L"\\/");
    const std::wstring base = (slash != std::wstring::npos) ? exe.substr(slash + 1) : exe;
    return base == L"crimsondesert.exe";
}

bool get_file_mtime(const std::wstring& path, FILETIME& out_ft) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    out_ft = fad.ftLastWriteTime;
    return true;
}

void play_feedback_sound(nax::UiSoundKind kind) {
    if (!g_cfg.audio_feedback) return;
    nax::play_ui_sound_async(kind);
}

void maybe_hot_reload_config(uint64_t now_ms) {
    if (g_overlay.has_pending_config_activity()) {
        return;
    }
    if (now_ms >= g_last_reload_check_ms && (now_ms - g_last_reload_check_ms) < 500) {
        return;
    }
    g_last_reload_check_ms = now_ms;

    FILETIME ft{};
    if (!get_file_mtime(g_ini_path, ft)) {
        return;
    }
    if (ft.dwLowDateTime == g_ini_mtime.dwLowDateTime && ft.dwHighDateTime == g_ini_mtime.dwHighDateTime) {
        return;
    }

    nax::AutoLootConfig reloaded = g_cfg;
    if (!nax::reload_config_file(g_ini_path, reloaded)) {
        return;
    }

    g_ini_mtime = ft;
    g_cfg = reloaded;
    g_overlay.try_sync_external_config(g_cfg);
    nax::Logger::instance().info(
        "Hot-reloaded NaxAutoLoot.ini: enabled=%d range=%.1fm dead=%d ground=%d furn=%d herbs=%d oreWood=%d gather=%d crit=%d birds=%d fish=%d butcherBirds=%d openBags=%d rarity=%s invGuard=%d steal=%d autoSell=%d(toolsSafe=%d questSafe=%d campSafe=%d giftSafe=%d bestEq=%d learnedPapers=%d excl=%zu def=%s eq=%s ed=%s mat=%s crit=%s fish=%s tools=%s sock=%s house=%s junk=%s)",
        g_cfg.enabled ? 1 : 0, g_cfg.range_meters,
        g_cfg.loot_dead_bodies ? 1 : 0, g_cfg.loot_ground_items ? 1 : 0,
        g_cfg.loot_furniture ? 1 : 0, g_cfg.loot_herbs ? 1 : 0, g_cfg.loot_ores_and_wood ? 1 : 0,
        g_cfg.loot_gatherables ? 1 : 0,
        g_cfg.loot_critters ? 1 : 0, g_cfg.loot_birds ? 1 : 0, g_cfg.loot_fish ? 1 : 0,
        g_cfg.auto_butcher_birds ? 1 : 0, g_cfg.auto_open_loot_bags ? 1 : 0,
        nax::rarity_label(g_cfg.min_rarity),
        g_cfg.stop_when_inventory_full ? 1 : 0, g_cfg.allow_stealing ? 1 : 0,
        g_cfg.auto_sell_enabled ? 1 : 0,
        g_cfg.protect_tools_and_utility ? 1 : 0,
        g_cfg.protect_active_quest_items ? 1 : 0,
        g_cfg.protect_camp_donation_items ? 1 : 0,
        g_cfg.protect_romance_gift_items ? 1 : 0,
        g_cfg.keep_best_equipment_per_type ? 1 : 0,
        g_cfg.sell_learned_papers ? 1 : 0,
        g_cfg.sell_exclude_item_keys.size(),
        nax::sell_rule_label(g_cfg.sell_default_below_rarity),
        nax::sell_rule_label(g_cfg.sell_equipment_below_rarity),
        nax::sell_rule_label(g_cfg.sell_edibles_below_rarity),
        nax::sell_rule_label(g_cfg.sell_materials_below_rarity),
        nax::sell_rule_label(g_cfg.sell_critters_below_rarity),
        nax::sell_rule_label(g_cfg.sell_fish_below_rarity),
        nax::sell_rule_label(g_cfg.sell_tools_below_rarity),
        nax::sell_rule_label(g_cfg.sell_sockets_below_rarity),
        nax::sell_rule_label(g_cfg.sell_housing_below_rarity),
        nax::sell_rule_label(g_cfg.sell_junk_below_rarity));
}

struct ReentrancyGuard {
    bool& flag;
    explicit ReentrancyGuard(bool& f) : flag(f) { flag = true; }
    ~ReentrancyGuard() { flag = false; }
};

void publish_overlay_status(bool world_ready, bool paused_inv_full, const nax::InventoryCapacity& inv,
    bool paused_near_housing = false) {
    nax::OverlayRuntimeStatus st{};
    st.world_ready = world_ready;
    st.paused_inventory_full = paused_inv_full;
    st.paused_near_housing = paused_near_housing;
    st.auto_sell_supported = g_bridge.symbols().can_auto_sell();
    st.quest_guard_supported = g_bridge.symbols().can_protect_quest_items();
    st.inventory = inv;
    st.session_looted = g_session_looted;
    st.session_sold_items = g_session_sold_items;
    st.session_sold_silver = g_session_sold_silver;
    st.last_rep_rate = g_last_rep_rate;
    if (world_ready && g_overlay.is_visible()) {
        g_bridge.probe_nearby_love_interest_guide(g_cfg, st.nearby_gift_guide, st.protected_romance_gift_count, 25.0f);
    }
    g_overlay.try_publish_status(st);
}

void record_confirmed_sell_feedback(const nax::SellSweepSummary& sell) {
    if (sell.confirmed_sells == 0 && sell.confirmed_donations == 0) {
        return;
    }
    if (sell.confirmed_sells > 0) {
        g_session_sold_items += sell.confirmed_sells;
        g_session_sold_silver += sell.confirmed_silver;
        g_last_rep_rate = sell.last_rep_rate;
        nax::Logger::instance().info(
            "Auto-Sold %u stack(s) for +%lld Silver (repRate=%.2f%% store=%u session=%u/%lld).",
            sell.confirmed_sells,
            static_cast<long long>(sell.confirmed_silver),
            static_cast<double>(sell.last_rep_rate) / 10000.0,
            static_cast<unsigned>(sell.general_store_key),
            g_session_sold_items,
            static_cast<long long>(g_session_sold_silver));
    }
    if (sell.confirmed_donations > 0) {
        nax::Logger::instance().info(
            "Auto-Donated %u stack(s) to Greymane Camp via Store_Camp_Storage.",
            sell.confirmed_donations);
    }
    bool wr = false;
    nax::InventoryCapacity inv{};
    g_bridge.probe_world_and_inventory(wr, inv);
    publish_overlay_status(wr, g_cfg.stop_when_inventory_full && inv.is_full(g_cfg.inventory_free_slot_reserve), inv);
}

void perform_sell_sweep(bool forced_manual, uint64_t now_ms) {
    if (g_in_sweep || g_stop_requested.load(std::memory_order_acquire)) {
        return;
    }
    ReentrancyGuard guard(g_in_sweep);

    const nax::SellSweepSummary sell = g_bridge.run_sell_sweep(g_cfg, g_sell_scheduler, now_ms, forced_manual);
    record_confirmed_sell_feedback(sell);
    if (forced_manual) {
        nax::Logger::instance().info(
            "Manual sell pass: dispatched=%u confirmed=%u silver=+%lld (worldReady=%d scannedSlots=%u autoSellCap=%d)",
            sell.dispatched_sells, sell.confirmed_sells, static_cast<long long>(sell.confirmed_silver),
            sell.world_ready ? 1 : 0, sell.scanned_slots, g_bridge.symbols().can_auto_sell() ? 1 : 0);
        nax::Logger::instance().flush();
    }
}

void perform_use_box_sweep(uint64_t now_ms) {
    if (g_in_sweep || g_stop_requested.load(std::memory_order_acquire)) {
        return;
    }
    ReentrancyGuard guard(g_in_sweep);

    const nax::UseBoxSweepSummary res = g_bridge.run_use_box_sweep(g_cfg, g_use_box_scheduler, now_ms);
    if (res.confirmed_birds > 0 || res.confirmed_bags > 0) {
        g_session_butchered_birds += res.confirmed_birds;
        g_session_opened_bags += res.confirmed_bags;
        nax::Logger::instance().info(
            "Auto-Processed inventory: butcheredBirds=%u openedBags=%u (session birds=%u bags=%u).",
            res.confirmed_birds, res.confirmed_bags, g_session_butchered_birds, g_session_opened_bags);
        bool wr = false;
        nax::InventoryCapacity inv{};
        g_bridge.probe_world_and_inventory(wr, inv);
        publish_overlay_status(wr, g_cfg.stop_when_inventory_full && inv.is_full(g_cfg.inventory_free_slot_reserve), inv);
    }
}

void perform_read_doc_sweep(uint64_t now_ms) {
    if (g_in_sweep || g_stop_requested.load(std::memory_order_acquire)) {
        return;
    }
    ReentrancyGuard guard(g_in_sweep);

    const nax::ReadDocSweepSummary res = g_bridge.run_read_doc_sweep(g_cfg, g_read_doc_scheduler, now_ms);
    if (res.confirmed_knowledge > 0) {
        g_session_read_knowledge += res.confirmed_knowledge;
        nax::Logger::instance().info(
            "Auto-Read learned %u knowledge entry/entries (session total=%u).",
            res.confirmed_knowledge, g_session_read_knowledge);
    }
}

void perform_sweep(bool forced_manual, uint64_t now_ms) {
    if (g_in_sweep || g_stop_requested.load(std::memory_order_acquire)) {
        return;
    }
    ReentrancyGuard guard(g_in_sweep);

    if (!forced_manual && !g_cfg.enabled) {
        bool wr = false;
        nax::InventoryCapacity inv{};
        // Always update world readiness timer and reset in-flight state across loading screens even when Auto-Loot is off.
        g_bridge.update_world_readiness(now_ms, wr, inv);
        if (g_overlay.is_visible()) {
            publish_overlay_status(wr, g_cfg.stop_when_inventory_full && inv.is_full(g_cfg.inventory_free_slot_reserve), inv);
        }
        return;
    }

    const nax::SweepSummary summary = g_bridge.run_loot_sweep(g_cfg, g_scheduler, now_ms);
    if (summary.total_confirmed() > 0) {
        g_session_looted += summary.total_confirmed();
        nax::Logger::instance().info(
            "Looted %u item(s) [dead=%u ground=%u gather=%u critter=%u] within %.1fm (scanned=%u inv=%u/%u)",
            summary.total_confirmed(),
            summary.confirmed_dead_bodies,
            summary.confirmed_ground_items,
            summary.confirmed_gatherables,
            summary.confirmed_critters,
            g_cfg.range_meters,
            summary.scanned_actors,
            static_cast<unsigned>(summary.inventory.used_slots),
            static_cast<unsigned>(summary.inventory.max_slots));
    }

    publish_overlay_status(summary.world_ready, summary.paused_inventory_full, summary.inventory,
        summary.paused_near_housing);

    if (forced_manual) {
        nax::Logger::instance().info(
            "Manual sweep: dispatched=%u [dead=%u ground=%u gather=%u critter=%u] confirmed=%u in %.1fm (worldReady=%d inv=%u/%u invPaused=%d scanned=%u)",
            summary.total_dispatched(),
            summary.dispatched_dead_bodies,
            summary.dispatched_ground_items,
            summary.dispatched_gatherables,
            summary.dispatched_critters,
            summary.total_confirmed(),
            g_cfg.range_meters, summary.world_ready ? 1 : 0,
            static_cast<unsigned>(summary.inventory.used_slots),
            static_cast<unsigned>(summary.inventory.max_slots),
            summary.paused_inventory_full ? 1 : 0,
            summary.scanned_actors);
        nax::Logger::instance().flush();
    }
}

bool key_rising_edge(uint32_t chord, bool& prev_down) noexcept {
    return nax::hk::consume_chord_rising_edge_async(chord, prev_down);
}

void poll_hotkeys_and_overlay(uint64_t now_ms) {
    // Apply any settings edited inside the in-game menu without blocking.
    nax::AutoLootConfig menu_cfg{};
    FILETIME saved_mtime{};
    if (g_overlay.try_consume_config_update(menu_cfg, saved_mtime)) {
        const bool hotkeys_changed =
            (g_cfg.hotkey_menu != menu_cfg.hotkey_menu) ||
            (g_cfg.hotkey_toggle != menu_cfg.hotkey_toggle) ||
            (g_cfg.hotkey_instant_sweep != menu_cfg.hotkey_instant_sweep) ||
            (g_cfg.hotkey_cycle_range != menu_cfg.hotkey_cycle_range) ||
            (g_cfg.hotkey_dump_nearby != menu_cfg.hotkey_dump_nearby) ||
            (g_cfg.hotkey_sell_now != menu_cfg.hotkey_sell_now);
        g_cfg = menu_cfg;
        if (hotkeys_changed) {
            g_prev_menu_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_menu);
            g_prev_toggle_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_toggle);
            g_prev_sweep_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_instant_sweep);
            g_prev_range_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_cycle_range);
            g_prev_dump_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_dump_nearby);
            g_prev_sell_now_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_sell_now);
        }
        if (saved_mtime.dwLowDateTime != 0 || saved_mtime.dwHighDateTime != 0) {
            g_ini_mtime = saved_mtime;
        }
        nax::Logger::instance().info(
            "Menu updated settings: enabled=%d range=%.1fm dead=%d ground=%d furn=%d herbs=%d oreWood=%d gather=%d crit=%d birds=%d fish=%d butcherBirds=%d openBags=%d rarity=%s invGuard=%d steal=%d autoSell=%d(toolsSafe=%d questSafe=%d campSafe=%d giftSafe=%d bestEq=%d learnedPapers=%d excl=%zu def=%s eq=%s ed=%s mat=%s crit=%s fish=%s tools=%s sock=%s house=%s junk=%s)",
            g_cfg.enabled ? 1 : 0, g_cfg.range_meters,
            g_cfg.loot_dead_bodies ? 1 : 0, g_cfg.loot_ground_items ? 1 : 0,
            g_cfg.loot_furniture ? 1 : 0, g_cfg.loot_herbs ? 1 : 0, g_cfg.loot_ores_and_wood ? 1 : 0,
            g_cfg.loot_gatherables ? 1 : 0,
            g_cfg.loot_critters ? 1 : 0, g_cfg.loot_birds ? 1 : 0, g_cfg.loot_fish ? 1 : 0,
            g_cfg.auto_butcher_birds ? 1 : 0, g_cfg.auto_open_loot_bags ? 1 : 0,
            nax::rarity_label(g_cfg.min_rarity),
            g_cfg.stop_when_inventory_full ? 1 : 0, g_cfg.allow_stealing ? 1 : 0,
            g_cfg.auto_sell_enabled ? 1 : 0,
            g_cfg.protect_tools_and_utility ? 1 : 0,
            g_cfg.protect_active_quest_items ? 1 : 0,
            g_cfg.protect_camp_donation_items ? 1 : 0,
            g_cfg.protect_romance_gift_items ? 1 : 0,
            g_cfg.keep_best_equipment_per_type ? 1 : 0,
            g_cfg.sell_learned_papers ? 1 : 0,
            g_cfg.sell_exclude_item_keys.size(),
            nax::sell_rule_label(g_cfg.sell_default_below_rarity),
            nax::sell_rule_label(g_cfg.sell_equipment_below_rarity),
            nax::sell_rule_label(g_cfg.sell_edibles_below_rarity),
            nax::sell_rule_label(g_cfg.sell_materials_below_rarity),
            nax::sell_rule_label(g_cfg.sell_critters_below_rarity),
            nax::sell_rule_label(g_cfg.sell_fish_below_rarity),
            nax::sell_rule_label(g_cfg.sell_tools_below_rarity),
            nax::sell_rule_label(g_cfg.sell_sockets_below_rarity),
            nax::sell_rule_label(g_cfg.sell_housing_below_rarity),
            nax::sell_rule_label(g_cfg.sell_junk_below_rarity));
    }

    if (g_overlay.consume_sweep_request()) {
        g_bridge.flush_server_feedback(g_scheduler, now_ms);
        g_scheduler.clear();
        perform_sweep(true, now_ms);
        play_feedback_sound(nax::UiSoundKind::ActionSweep);
    }
    if (g_overlay.consume_dump_request()) {
        g_bridge.dump_nearby_actors(g_cfg);
        play_feedback_sound(nax::UiSoundKind::ActionDump);
    }
    if (g_overlay.consume_sell_now_request()) {
        nax::SellSweepSummary prior{};
        g_bridge.drain_sell_feedback(g_sell_scheduler, now_ms, prior);
        record_confirmed_sell_feedback(prior);
        g_sell_scheduler.clear();
        perform_sell_sweep(true, now_ms);
        play_feedback_sound(nax::UiSoundKind::ActionSell);
    }

    // Only process hotkeys when CrimsonDesert.exe (or our own overlay window in the same process) is foreground.
    HWND fg = GetForegroundWindow();
    if (fg) {
        DWORD fg_pid = 0;
        if (GetWindowThreadProcessId(fg, &fg_pid) != 0 && fg_pid != 0 && fg_pid != GetCurrentProcessId()) {
            g_prev_menu_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_menu);
            g_prev_toggle_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_toggle);
            g_prev_sweep_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_instant_sweep);
            g_prev_range_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_cycle_range);
            g_prev_dump_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_dump_nearby);
            g_prev_sell_now_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_sell_now);
            return;
        }
    }

    // While the overlay is capturing a new hotkey (plus a brief post-capture cooldown), keep edge trackers synced
    // without triggering any action so pressing Insert/F8/G or Alt+F2 to bind never fires the action on the same keypress.
    if (g_overlay.is_hotkey_capture_active(now_ms)) {
        g_prev_menu_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_menu);
        g_prev_toggle_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_toggle);
        g_prev_sweep_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_instant_sweep);
        g_prev_range_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_cycle_range);
        g_prev_dump_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_dump_nearby);
        g_prev_sell_now_down = nax::hk::is_chord_vk_down_async(g_cfg.hotkey_sell_now);
        return;
    }

    if (key_rising_edge(g_cfg.hotkey_menu, g_prev_menu_down)) {
        const bool was_visible = g_overlay.is_visible();
        g_overlay.toggle_visibility();
        play_feedback_sound(was_visible ? nax::UiSoundKind::MenuClose : nax::UiSoundKind::MenuOpen);
    }
    if (key_rising_edge(g_cfg.hotkey_toggle, g_prev_toggle_down)) {
        g_cfg.enabled = !g_cfg.enabled;
        g_overlay.try_sync_external_config(g_cfg);
        nax::Logger::instance().info("Auto-Loot toggled %s (hotkey %s).", g_cfg.enabled ? "ON" : "OFF", nax::hotkey_name(g_cfg.hotkey_toggle).c_str());
        play_feedback_sound(g_cfg.enabled ? nax::UiSoundKind::ToggleOn : nax::UiSoundKind::ToggleOff);
    }
    if (key_rising_edge(g_cfg.hotkey_instant_sweep, g_prev_sweep_down)) {
        nax::Logger::instance().info("Manual loot sweep triggered (hotkey %s).", nax::hotkey_name(g_cfg.hotkey_instant_sweep).c_str());
        g_bridge.flush_server_feedback(g_scheduler, now_ms);
        g_scheduler.clear();
        perform_sweep(true, now_ms);
        play_feedback_sound(nax::UiSoundKind::ActionSweep);
    }
    if (key_rising_edge(g_cfg.hotkey_cycle_range, g_prev_range_down)) {
        g_cfg.range_meters = nax::next_range_preset(g_cfg.range_meters);
        g_overlay.try_sync_external_config(g_cfg);
        nax::Logger::instance().info("Loot range cycled to %.1fm (hotkey %s).", g_cfg.range_meters, nax::hotkey_name(g_cfg.hotkey_cycle_range).c_str());
        play_feedback_sound(nax::UiSoundKind::ActionRange);
    }
    if (key_rising_edge(g_cfg.hotkey_dump_nearby, g_prev_dump_down)) {
        g_bridge.dump_nearby_actors(g_cfg);
        play_feedback_sound(nax::UiSoundKind::ActionDump);
    }
    if (key_rising_edge(g_cfg.hotkey_sell_now, g_prev_sell_now_down)) {
        nax::Logger::instance().info("Manual sell sweep triggered (hotkey %s).", nax::hotkey_name(g_cfg.hotkey_sell_now).c_str());
        nax::SellSweepSummary prior{};
        g_bridge.drain_sell_feedback(g_sell_scheduler, now_ms, prior);
        record_confirmed_sell_feedback(prior);
        g_sell_scheduler.clear();
        perform_sell_sweep(true, now_ms);
        play_feedback_sound(nax::UiSoundKind::ActionSell);
    }
}

// Runs directly on the BlackSpace simulation thread every frame while ClientField proximity list is populated.
void __fastcall nax_simulation_tick_hook(void* self, uint8_t active) {
    const auto orig = g_orig_tick_fn.load(std::memory_order_acquire);
    if (orig) {
        orig(self, active);
    }
    if (g_stop_requested.load(std::memory_order_acquire)) {
        return;
    }

    const uint64_t now_ms = GetTickCount64();
    // Consume menu config updates and hotkeys BEFORE hot-reload checks so menu edits are never overwritten by stale mtimes.
    poll_hotkeys_and_overlay(now_ms);
    maybe_hot_reload_config(now_ms);

    if (active != 0 && g_cfg.suppress_loot_notifications) {
        g_bridge.suppress_loot_notifications_tick();
    }

    if (active != 0 && (now_ms < g_last_sweep_ms || (now_ms - g_last_sweep_ms) >= g_cfg.scan_interval_ms)) {
        g_last_sweep_ms = now_ms;
        perform_sweep(false, now_ms);
    }
    if (active != 0 && (now_ms < g_last_read_doc_sweep_ms || (now_ms - g_last_read_doc_sweep_ms) >= 1000u)) {
        g_last_read_doc_sweep_ms = now_ms;
        perform_read_doc_sweep(now_ms);
    }
    if (active != 0 && (now_ms < g_last_sell_sweep_ms || (now_ms - g_last_sell_sweep_ms) >= g_cfg.sell_interval_ms)) {
        g_last_sell_sweep_ms = now_ms;
        perform_sell_sweep(false, now_ms);
    }
    if (active != 0 && (now_ms < g_last_use_box_sweep_ms || (now_ms - g_last_use_box_sweep_ms) >= 1000u)) {
        g_last_use_box_sweep_ms = now_ms;
        perform_use_box_sweep(now_ms);
    }
    if (now_ms >= g_last_prune_ms && (now_ms - g_last_prune_ms) >= 5000) {
        g_last_prune_ms = now_ms;
        g_scheduler.prune_expired(now_ms, g_cfg.actor_cooldown_ms);
        g_sell_scheduler.prune_expired(now_ms, 2000u);
        g_use_box_scheduler.prune_expired(now_ms, 2000u);
    }
}

DWORD WINAPI bootstrap_thread(LPVOID param) {
    HMODULE thread_ref = reinterpret_cast<HMODULE>(param);

    // Do nothing if hosted in a helper process such as crashpad_handler.exe or a test runner.
    if (!is_game_host_process()) {
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    const std::wstring dir = get_module_dir(g_self_module);
    g_ini_path = dir + L"\\NaxAutoLoot.ini";
    const std::wstring log_path = dir + L"\\NaxAutoLoot.log";

    nax::Logger::instance().init(log_path);
    nax::Logger::instance().info("Nax-AutoLoot %s initializing inside CrimsonDesert.exe (PID=%lu)...",
        nax::kAutoLootVersionA,
        GetCurrentProcessId());

    const nax::ConfigLoadStatus cfg_status = nax::load_or_create_config_file(g_ini_path, g_cfg);
    if (cfg_status == nax::ConfigLoadStatus::Loaded || cfg_status == nax::ConfigLoadStatus::Created) {
        get_file_mtime(g_ini_path, g_ini_mtime);
    }
    const char* status_str = (cfg_status == nax::ConfigLoadStatus::Loaded)
        ? "loaded"
        : (cfg_status == nax::ConfigLoadStatus::Created ? "created with defaults" : "unavailable (using defaults; will retry)");
    nax::Logger::instance().info(
        "Config %s: enabled=%d range=%.1fm interval=%ums dead=%d ground=%d furn=%d herbs=%d oreWood=%d gather=%d crit=%d birds=%d fish=%d rarity=%s invGuard=%d steal=%d",
        status_str,
        g_cfg.enabled ? 1 : 0, g_cfg.range_meters, g_cfg.scan_interval_ms,
        g_cfg.loot_dead_bodies ? 1 : 0, g_cfg.loot_ground_items ? 1 : 0,
        g_cfg.loot_furniture ? 1 : 0, g_cfg.loot_herbs ? 1 : 0, g_cfg.loot_ores_and_wood ? 1 : 0,
        g_cfg.loot_gatherables ? 1 : 0,
        g_cfg.loot_critters ? 1 : 0, g_cfg.loot_birds ? 1 : 0, g_cfg.loot_fish ? 1 : 0,
        nax::rarity_label(g_cfg.min_rarity), g_cfg.stop_when_inventory_full ? 1 : 0,
        g_cfg.allow_stealing ? 1 : 0);

    // Brief grace delay so DRM startup & engine bootstrap settle before scanning .srdata read-only.
    for (int i = 0; i < 20 && !g_stop_requested.load(std::memory_order_acquire); ++i) {
        Sleep(100);
    }
    if (g_stop_requested.load(std::memory_order_acquire)) {
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    const uintptr_t exe_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!g_bridge.initialize(exe_base)) {
        nax::Logger::instance().error("Symbol resolution failed; Nax-AutoLoot remains idle.");
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    // Pin module before hooking the simulation vtable or starting the overlay thread so no external unload can unmap code.
    HMODULE pinned_mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&nax_simulation_tick_hook),
            &pinned_mod)) {
        nax::Logger::instance().error("Failed to pin NaxAutoLoot.asi before hooking simulation tick (err=%lu).", GetLastError());
        nax::Logger::instance().shutdown();
        if (thread_ref) {
            FreeLibraryAndExitThread(thread_ref, 0);
        }
        return 0;
    }

    g_overlay.start(g_ini_path, g_cfg);
    publish_overlay_status(false, false, nax::InventoryCapacity{});

    // Wait for GameClient -> ClientActorManager -> tick_obj to initialize, then monitor across save/menu reloads.
    bool logged_ready = false;
    while (!g_stop_requested.load(std::memory_order_acquire)) {
        if (g_bridge.ensure_tick_vtable_hook(&nax_simulation_tick_hook, g_orig_tick_fn)) {
            if (!logged_ready) {
                logged_ready = true;
                nax::Logger::instance().info(
                    "Simulation tick hook active (zero code patches). Ready! Hotkeys: %s=Menu %s=Toggle %s=Sweep %s=Range %s=Dump %s=SellNow.",
                    nax::hotkey_name(g_cfg.hotkey_menu).c_str(),
                    nax::hotkey_name(g_cfg.hotkey_toggle).c_str(),
                    nax::hotkey_name(g_cfg.hotkey_instant_sweep).c_str(),
                    nax::hotkey_name(g_cfg.hotkey_cycle_range).c_str(),
                    nax::hotkey_name(g_cfg.hotkey_dump_nearby).c_str(),
                    nax::hotkey_name(g_cfg.hotkey_sell_now).c_str());
                nax::Logger::instance().flush();
            }
            nax::Logger::instance().flush_if_dirty();
            Sleep(1000);
        } else {
            nax::Logger::instance().flush_if_dirty();
            Sleep(250);
        }
    }

    g_overlay.shutdown();
    nax::Logger::instance().shutdown();
    if (thread_ref) {
        FreeLibraryAndExitThread(thread_ref, 0);
    }
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID lpv_reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = mod;
        DisableThreadLibraryCalls(mod);

        // Hold an extra module reference for bootstrap_thread so FreeLibrary can never unmap code while it runs.
        HMODULE thread_ref = nullptr;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&DllMain),
                &thread_ref)) {
            HANDLE h = CreateThread(nullptr, 0, bootstrap_thread, thread_ref, 0, nullptr);
            if (h) {
                CloseHandle(h);
            }
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop_requested.store(true, std::memory_order_release);
        g_bridge.notify_shutdown();
        if (lpv_reserved != nullptr) {
            return TRUE;
        }
    }
    return TRUE;
}
