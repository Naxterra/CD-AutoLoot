#pragma once

#include "config.h"
#include "localization.h"
#include "loot_engine.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace nax {

struct OverlayRuntimeStatus {
    bool world_ready = false;
    bool paused_inventory_full = false;
    bool paused_near_housing = false;
    bool auto_sell_supported = false;
    bool quest_guard_supported = false;
    InventoryCapacity inventory{};
    uint32_t session_looted = 0;
    uint32_t session_sold_items = 0;
    int64_t session_sold_silver = 0;
    int64_t last_rep_rate = 1000000;
    uint32_t protected_romance_gift_count = 0;
    NearbyLoveInterestGuide nearby_gift_guide{};
};

class OverlayMenu {
public:
    OverlayMenu() = default;
    ~OverlayMenu();

    OverlayMenu(const OverlayMenu&) = delete;
    OverlayMenu& operator=(const OverlayMenu&) = delete;

    // Start the dedicated Win32 UI thread with initial config and INI path for atomic saving.
    void start(const std::wstring& ini_path, const AutoLootConfig& initial_cfg);

    // Stop the UI thread cleanly (safe to call even if never started).
    void shutdown();

    // Toggle visibility of the in-game menu overlay (thread-safe, non-blocking).
    void toggle_visibility();

    // Non-blocking push of config changes made outside the menu (F7/F9 hotkeys or external INI reload).
    // Refuses to overwrite unconsumed menu edits.
    void try_sync_external_config(const AutoLootConfig& cfg) noexcept;

    // Publish live world & inventory status from the simulation thread without blocking a frame.
    void try_publish_status(const OverlayRuntimeStatus& status) noexcept;

    // Non-blocking poll from the simulation thread for menu-initiated config edits or button actions.
    bool try_consume_config_update(AutoLootConfig& out_cfg, FILETIME& out_saved_mtime) noexcept;
    bool has_pending_config_activity() const noexcept;
    bool consume_sweep_request() noexcept;
    bool consume_dump_request() noexcept;
    bool consume_sell_now_request() noexcept;

    bool is_visible() const noexcept { return visible_.load(std::memory_order_acquire); }
    bool is_hotkey_capture_active(uint64_t now_ms) const noexcept;

private:
    static DWORD WINAPI ui_thread_proc(LPVOID param);
    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    void run_ui_loop();
    LRESULT handle_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void paint(HWND hwnd);
    void handle_click(HWND hwnd, int x, int y, bool is_drag);
    void handle_keydown(HWND hwnd, WPARAM vk);
    void cancel_hotkey_capture(HWND hwnd);
    void finish_hotkey_capture(HWND hwnd, uint32_t new_vk);
    void apply_range_from_x(int x, bool persist_to_disk);
    void commit_config_change_from_snapshot(const AutoLootConfig& snapshot, const std::wstring& path_copy, bool persist_to_disk);
    void flush_pending_disk_save();
    void end_active_drag(bool flush_slider_save);
    void set_visible_on_ui_thread(bool show);
    void reload_language_catalog_on_ui_thread();
    void position_near_game_window();
    bool is_current_position_on_screen() const noexcept;

    std::wstring ini_path_;
    HANDLE thread_handle_ = nullptr;
    std::atomic<HWND> hwnd_{nullptr};
    HWND return_hwnd_ = nullptr;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> visible_{false};
    std::atomic<bool> save_in_flight_{false};
    std::atomic<bool> sweep_requested_{false};
    std::atomic<bool> dump_requested_{false};
    std::atomic<bool> sell_now_requested_{false};
    std::atomic<uint64_t> menu_config_version_{0};
    std::atomic<uint64_t> last_consumed_version_{0};
    std::atomic<bool> capturing_hotkey_{false};
    std::atomic<uint64_t> capture_cooldown_until_ms_{0};

    mutable std::mutex mutex_;
    AutoLootConfig cfg_{};
    OverlayRuntimeStatus status_{};
    FILETIME last_saved_mtime_{};

    // UI-thread-only interaction state
    LanguageCatalog lang_catalog_{};
    int active_tab_ = 0; // 0 = Auto-Loot, 1 = Auto-Sell, 2 = Gifts, 3 = Hotkeys
    int capturing_hotkey_idx_ = -1; // -1 = none, 0..5 = hotkey row being rebound
    bool dragging_slider_ = false;
    bool dragging_window_ = false;
    bool pending_disk_save_ = false;
    bool has_custom_position_ = false;
    POINT drag_offset_{};
    int hover_id_ = -1;
    int focus_row_ = 0;
    HFONT font_title_ = nullptr;
    HFONT font_section_ = nullptr;
    HFONT font_body_ = nullptr;
    HFONT font_small_ = nullptr;
};

} // namespace nax
