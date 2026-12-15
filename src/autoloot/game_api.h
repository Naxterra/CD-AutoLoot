#pragma once

#include "config.h"
#include "loot_engine.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nax {

struct ResolvedSymbols {
    uintptr_t module_base = 0;
    uint32_t image_size = 0;
    uintptr_t code_base = 0;
    size_t code_size = 0;

    // Global pointers (pointer-to-pointer or pointer-to-value inside CrimsonDesert.exe)
    void** g_game_client = nullptr;
    float* g_default_search_radius = nullptr;
    void** g_client_net = nullptr;
    void** g_server_net = nullptr;
    void*** g_server_actor_manager = nullptr;
    uintptr_t g_actor_ref_dtor_vtable = 0;
    uint32_t* g_troc_handler_table_ver = nullptr;
    void** g_empty_item_data = nullptr;
    void** g_gimmick_static_info_mgr = nullptr;
    void** g_default_gimmick_static_info = nullptr;
    void** g_character_static_info_mgr = nullptr;
    void** g_default_character_static_info = nullptr;
    void** g_item_static_info_mgr = nullptr;
    void** g_default_item_static_info = nullptr;
    void** g_interaction_info_mgr = nullptr;
    void** g_default_interaction_info = nullptr;
    void** g_store_static_info_mgr = nullptr;
    void** g_default_store_static_info = nullptr;
    void** g_mission_static_info_mgr = nullptr;
    void** g_condition_static_info_mgr = nullptr;
    const char* const* g_condition_type_names = nullptr;
    uint32_t condition_type_name_count = 0;
    void** g_dropset_static_info_mgr = nullptr;
    void** g_multichange_static_info_mgr = nullptr;
    void** g_item_group_info_mgr = nullptr;
    void** g_tribe_info_mgr = nullptr;
    void** g_item_use_info_mgr = nullptr;

    // Native game functions
    uintptr_t fn_send_dead_body_loot = 0;
    uintptr_t fn_get_troc_handler_mgr = 0;
    uintptr_t fn_find_troc_handler = 0;
    uintptr_t fn_alloc_server_timer_task = 0;
    uintptr_t fn_post_server_timer_packet = 0;
    uintptr_t fn_server_find_actor_by_key = 0;
    uintptr_t fn_release_actor_ref = 0;
    uintptr_t fn_server_gimmick_pickup = 0;
    uintptr_t fn_server_loot_dead_body = 0;
    uintptr_t fn_server_push_char_timer = 0;
    uintptr_t fn_actor_read_lock = 0;
    uintptr_t fn_has_lootable_drop = 0;
    uintptr_t fn_lookup_gimmick_static_info = 0;
    uintptr_t fn_lookup_character_static_info = 0;
    uintptr_t fn_lookup_item_static_info = 0;
    uintptr_t fn_gimmick_get_drop_list1 = 0;
    uintptr_t fn_gimmick_get_drop_list2 = 0;
    uintptr_t fn_gimmick_get_interactions = 0;
    uintptr_t fn_lookup_interaction_info = 0;

    // Native Auto-Sell functions (merchant pricing + reputation + atomic server inventory exchange)
    uintptr_t fn_lookup_store_static_info = 0;
    uintptr_t fn_get_actor_region_key = 0;
    uintptr_t fn_calc_reputation_rate = 0;
    uintptr_t fn_item_base_sell_price = 0;
    uintptr_t fn_apply_sell_rate = 0;
    uintptr_t fn_get_item_sell_currency = 0;
    uintptr_t fn_get_inv_comp = 0;
    uintptr_t fn_tls_tx_begin = 0;
    uintptr_t fn_create_item = 0;
    uintptr_t fn_destroy_item = 0;
    uintptr_t fn_reset_add_entry = 0;
    uintptr_t fn_embed_item_add_entry = 0;
    uintptr_t fn_server_inv_exchange = 0;
    // ServerCampActorComponent::addCampDonationItemCount (0x3067880): increments CampDonatedItemCount,
    // syncs TrocTrAddDonationItemCountToCampListAck, and fires mission event 0x48 for camp donation quests.
    uintptr_t fn_server_camp_add_donation = 0;

    // Native Auto-Use (RandomBox / Bird Butchering / Satchel & Bag Opening)
    uintptr_t fn_lookup_item_use_info = 0;
    uintptr_t fn_server_use_random_box = 0;

    // Native Auto-Read Documents (ClientKnowledgeActorComponent::requestLearnKnowledgeList, 0x00B75D80)
    uintptr_t fn_client_request_learn_knowledge = 0;

    // StageInfoManager (0x73F3E88) for resolving world coordinates of nearby untaken quests
    void** g_stage_info_mgr = nullptr;
    // LocalizationManager (0x730A0E8) for resolving localized UI display names of NPCs and gift items
    void** g_l10n_mgr = nullptr;

    // UIGamePlayControlRootItemLog (ItemLogView) notification queue suppression (opt-in SuppressLootNotifications=1)
    void** g_ui_event_root = nullptr;
    uintptr_t fn_item_log_clear_thunk = 0;
    uintptr_t item_log_vtable = 0;

    bool can_scan_world() const noexcept {
        return g_game_client != nullptr && g_client_net != nullptr;
    }

    bool can_post_server_tasks() const noexcept {
        return can_scan_world() &&
               g_server_net != nullptr &&
               g_troc_handler_table_ver != nullptr &&
               fn_get_troc_handler_mgr != 0 &&
               fn_find_troc_handler != 0 &&
               fn_alloc_server_timer_task != 0 &&
               fn_post_server_timer_packet != 0;
    }

    bool can_resolve_server_actors() const noexcept {
        return g_server_actor_manager != nullptr &&
               g_actor_ref_dtor_vtable != 0 &&
               fn_server_find_actor_by_key != 0 &&
               fn_release_actor_ref != 0;
    }

    bool can_loot_dead_bodies_direct() const noexcept {
        return can_post_server_tasks() && can_resolve_server_actors() && fn_server_loot_dead_body != 0;
    }

    bool can_loot_gimmicks_direct() const noexcept {
        return can_post_server_tasks() && can_resolve_server_actors() && fn_server_gimmick_pickup != 0;
    }

    bool can_loot_critters() const noexcept {
        return can_post_server_tasks() &&
               can_resolve_server_actors() &&
               fn_server_push_char_timer != 0 &&
               g_character_static_info_mgr != nullptr &&
               fn_lookup_character_static_info != 0;
    }

    bool can_filter_rarity() const noexcept {
        return g_item_static_info_mgr != nullptr && fn_lookup_item_static_info != 0;
    }

    bool can_loot_dead_bodies() const noexcept {
        return can_loot_dead_bodies_direct() || (can_scan_world() && fn_send_dead_body_loot != 0);
    }

    bool can_check_lootable_drop() const noexcept {
        return fn_actor_read_lock != 0 && fn_has_lootable_drop != 0;
    }

    bool can_verify_steal() const noexcept {
        return g_gimmick_static_info_mgr != nullptr &&
               fn_lookup_gimmick_static_info != 0 &&
               fn_gimmick_get_interactions != 0 &&
               g_interaction_info_mgr != nullptr &&
               fn_lookup_interaction_info != 0;
    }

    // Every gimmick pickup requires a verified GimmickStaticInfo interaction list, so gimmick looting is
    // unavailable (and reported as such) whenever interaction verification symbols fail to resolve.
    bool can_loot_gimmicks() const noexcept {
        return can_loot_gimmicks_direct() && can_verify_steal();
    }

    bool can_protect_quest_items() const noexcept {
        return can_scan_world() &&
               g_mission_static_info_mgr != nullptr &&
               g_condition_static_info_mgr != nullptr &&
               g_condition_type_names != nullptr &&
               condition_type_name_count > 0u &&
               g_dropset_static_info_mgr != nullptr &&
               g_multichange_static_info_mgr != nullptr &&
               g_item_group_info_mgr != nullptr &&
               g_item_static_info_mgr != nullptr;
    }

    bool can_auto_sell() const noexcept {
        return can_post_server_tasks() &&
               can_filter_rarity() &&
               g_store_static_info_mgr != nullptr &&
               fn_lookup_store_static_info != 0 &&
               fn_get_actor_region_key != 0 &&
               fn_calc_reputation_rate != 0 &&
               fn_item_base_sell_price != 0 &&
               fn_apply_sell_rate != 0 &&
               fn_get_item_sell_currency != 0 &&
               fn_get_inv_comp != 0 &&
               fn_tls_tx_begin != 0 &&
               fn_create_item != 0 &&
               fn_destroy_item != 0 &&
               fn_reset_add_entry != 0 &&
               fn_embed_item_add_entry != 0 &&
               fn_server_inv_exchange != 0;
    }

    bool can_use_random_box() const noexcept {
        return can_post_server_tasks() &&
               can_filter_rarity() &&
               g_item_use_info_mgr != nullptr &&
               fn_lookup_item_use_info != 0 &&
               fn_get_inv_comp != 0 &&
               fn_server_use_random_box != 0;
    }

    bool can_auto_read_documents() const noexcept {
        return can_scan_world() &&
               can_filter_rarity() &&
               fn_client_request_learn_knowledge != 0;
    }

    bool can_suppress_loot_notifications() const noexcept {
        return g_ui_event_root != nullptr &&
               fn_item_log_clear_thunk != 0 &&
               item_log_vtable != 0;
    }
};

struct ReadDocSweepSummary {
    uint32_t scanned_slots = 0;
    uint32_t dispatched_knowledge = 0;
    uint32_t confirmed_knowledge = 0;
    bool world_ready = false;
};

struct UseBoxSweepSummary {
    uint32_t scanned_slots = 0;
    uint32_t dispatched_birds = 0;
    uint32_t dispatched_bags = 0;
    uint32_t confirmed_birds = 0;
    uint32_t confirmed_bags = 0;
    bool world_ready = false;
};

struct SellSweepSummary {
    uint32_t scanned_slots = 0;
    uint32_t dispatched_sells = 0;
    uint32_t confirmed_sells = 0;
    uint32_t confirmed_donations = 0;
    int64_t confirmed_silver = 0;
    int64_t last_rep_rate = 1000000;
    uint16_t general_store_key = 0xFFFFu;
    bool world_ready = false;
};

struct SweepSummary {
    uint32_t scanned_actors = 0;
    uint32_t dispatched_dead_bodies = 0;
    uint32_t dispatched_ground_items = 0;
    uint32_t dispatched_gatherables = 0;
    uint32_t dispatched_critters = 0;
    uint32_t confirmed_dead_bodies = 0;
    uint32_t confirmed_ground_items = 0;
    uint32_t confirmed_gatherables = 0;
    uint32_t confirmed_critters = 0;
    float effective_units_per_meter = 100.0f;
    InventoryCapacity inventory{};
    bool paused_inventory_full = false;
    bool paused_near_housing = false;
    bool world_ready = false;

    uint32_t total_dispatched() const noexcept {
        return dispatched_dead_bodies + dispatched_ground_items + dispatched_gatherables + dispatched_critters;
    }

    uint32_t total_confirmed() const noexcept {
        return confirmed_dead_bodies + confirmed_ground_items + confirmed_gatherables + confirmed_critters;
    }
};

using SimulationTickFn = void(__fastcall*)(void* self, uint8_t active);

class GameBridge {
public:
    bool initialize(uintptr_t module_base);
    void notify_shutdown() noexcept;
    const ResolvedSymbols& symbols() const noexcept { return syms_; }

    // Install or refresh a zero-code-patch heap vtable hook on actor_mgr+0x118 slot +0x188.
    // Returns true if the active object is currently hooked.
    bool ensure_tick_vtable_hook(SimulationTickFn hook_fn, std::atomic<SimulationTickFn>& out_orig_fn);

    // Must be called on the BlackSpace simulation thread while ClientField proximity list is populated.
    SweepSummary run_loot_sweep(const AutoLootConfig& cfg, LootScheduler& scheduler, uint64_t now_ms);

    // Scan Main Inventory (bagType == 1) on the simulation thread and dispatch matching Auto-Sell tasks.
    SellSweepSummary run_sell_sweep(const AutoLootConfig& cfg, SellScheduler& sell_scheduler, uint64_t now_ms, bool forced_manual);

    // Drain queued Auto-Sell server feedback (confirmed items/silver and failed slot backoffs).
    void drain_sell_feedback(SellScheduler& sell_scheduler, uint64_t now_ms, SellSweepSummary& summary);

    // Scan Main Inventory (bagType == 1) on the simulation thread and dispatch matching Bird Butcher / Loot Bag tasks.
    UseBoxSweepSummary run_use_box_sweep(const AutoLootConfig& cfg, UseBoxScheduler& use_scheduler, uint64_t now_ms);

    // Drain queued Auto-Use (Bird Butcher / Loot Bag) server feedback.
    void drain_use_box_feedback(UseBoxScheduler& use_scheduler, uint64_t now_ms, UseBoxSweepSummary& summary);

    // Scan Main Inventory (bagType == 1) on the simulation thread and learn unread knowledge from books, papers, notes, and recipes.
    ReadDocSweepSummary run_read_doc_sweep(const AutoLootConfig& cfg, ReadDocScheduler& read_scheduler, uint64_t now_ms);

    // Clear and hide Crimson Desert's in-game ItemLog loot popup queue when SuppressLootNotifications=1.
    bool suppress_loot_notifications_tick() noexcept;

    // Update post-load world readiness timer (and reset in-flight state on loading screens) regardless of toggles.
    bool update_world_readiness(uint64_t now_ms, bool& out_world_ready, InventoryCapacity& out_inv) noexcept;

    // Lightweight world & main-inventory probe for keeping the overlay badge live when Auto-Loot is paused/disabled.
    bool probe_world_and_inventory(bool& out_world_ready, InventoryCapacity& out_inv) noexcept;

    // Contextual Gifting Guide: finds the nearest marriageable NPC within max_distance_m (default 25m),
    // resolves her top preferred gifts from CharacterInfo + 0x2E8 (_characterFriendlyItemDataList), and counts
    // how many of each gift are currently in Main Inventory.
    bool probe_nearby_love_interest_guide(const AutoLootConfig& cfg, NearbyLoveInterestGuide& out_guide,
        uint32_t& out_protected_gift_item_count, float max_distance_m = 25.0f);

    // Drain queued server feedback before clearing scheduler cooldowns on manual sweep (F8).
    void flush_server_feedback(LootScheduler& scheduler, uint64_t now_ms);

    // Dump diagnostic details of nearby actors to NaxAutoLoot.log (F10 hotkey).
    void dump_nearby_actors(const AutoLootConfig& cfg);

private:
    struct GimmickStaticCacheEntry {
        bool has_gather_drops = false;
        bool has_pickup_interaction = false;
        bool has_steal_interaction = false;
        bool has_thief_pickup_interaction = false;
        bool steal_check_completed = false;
        bool is_housing_gimmick = false;
        GatherableSubKind gather_sub_kind = GatherableSubKind::Other;
        bool has_known_gather_sub_kind = false;
        bool is_unmined_ore_vein = false;
        bool is_drop_pouch_gimmick = false;
    };

    struct CharacterCritterCacheEntry {
        uint16_t push_item_key = 0xFFFFu;
        bool is_bird = false;
        bool tribe_resolved = false;
    };

    static constexpr uint8_t kMaxCachedKnowledgeIndices = 16u;

    struct ItemStaticCacheEntry {
        uint8_t rarity = kMinRarityAll;
        uint8_t item_type = 0xFFu;
        uint16_t category_idx = 0xFFFFu;
        uint16_t knowledge_idxs[kMaxCachedKnowledgeIndices] = {};
        uint8_t knowledge_count = 0;
        bool knowledge_overflow = false;
        bool is_housing_only = false;
        bool is_furniture = false;
        bool unsellable = true;
        bool has_sell_currency = false;
        bool is_camp_donatable = false;
        uint32_t rb_use_single_idx = kInvalidItemUseIdx;
        uint32_t rb_use_all_idx = kInvalidItemUseIdx;
    };

    bool lookup_gimmick_static_cached(uint16_t gimmick_key, GimmickStaticCacheEntry& out);
    bool lookup_character_push_item_cached(uint16_t char_key, CharacterCritterCacheEntry& out);
    bool lookup_item_static_cached(uint16_t item_key, ItemStaticCacheEntry& out);
    bool build_bird_item_cache_once();
    bool build_romance_gift_cache_once();
    bool build_mission_index_cache_once();
    bool collect_condition_item_keys(const uint8_t* cond_arr, uint32_t cond_count, uint16_t cond_idx,
        uint32_t item_count, std::unordered_set<uint16_t>& out_keys);
    bool collect_active_quest_item_keys(const void* self_player_actor,
        float player_x, float player_y, float player_z,
        std::unordered_set<uint16_t>& out_keys);
    void collect_equipped_best_rarity(const void* self_player_actor, uint32_t self_actor_key,
        std::unordered_map<uint8_t, uint8_t>& out_best_rarity_by_type);
    void drain_server_feedback(LootScheduler& scheduler, uint64_t now_ms, SweepSummary& summary);

    ResolvedSymbols syms_{};
    bool logged_unit_scale_ = false;
    bool logged_inventory_full_ = false;
    bool logged_near_housing_ = false;
    bool logged_general_store_ = false;
    bool logged_quest_guard_unavailable_ = false;
    bool logged_romance_gift_guard_unavailable_ = false;
    uint64_t world_ready_since_ms_ = 0;
    uint64_t world_epoch_ = 0;
    uint64_t read_doc_epoch_ = 0;
    uint64_t released_tracker_epoch_ = 0;
    ReleasedCreatureTracker released_tracker_;
    void mark_world_not_ready() noexcept {
        if (world_ready_since_ms_ != 0) {
            world_ready_since_ms_ = 0;
            ++world_epoch_;
        }
        in_flight_dispatches_ = 0;
    }
    uint32_t in_flight_dispatches_ = 0;
    uint64_t last_dispatch_ms_ = 0;
    void* hooked_tick_obj_ = nullptr;
    uintptr_t* hooked_vtable_ptr_ = nullptr;
    // Retained for process lifetime so concurrent readers never touch freed vtable memory.
    std::vector<std::unique_ptr<uintptr_t[]>> retired_vtables_;
    // Reusable heap scratch buffers for main-bag slot scans (avoids large stack frames and per-tick allocations).
    std::vector<uint16_t> sell_scan_slots_;
    std::vector<uint16_t> sell_scan_keys_;
    std::vector<int64_t> sell_scan_counts_;
    std::vector<uint8_t> sell_scan_locked_;
    std::vector<uint16_t> sell_scan_refinements_;
    void ensure_sell_scan_buffers() {
        constexpr size_t kCap = 2048u;
        if (sell_scan_slots_.size() < kCap) sell_scan_slots_.resize(kCap);
        if (sell_scan_keys_.size() < kCap) sell_scan_keys_.resize(kCap);
        if (sell_scan_counts_.size() < kCap) sell_scan_counts_.resize(kCap);
        if (sell_scan_locked_.size() < kCap) sell_scan_locked_.resize(kCap);
        if (sell_scan_refinements_.size() < kCap) sell_scan_refinements_.resize(kCap);
    }
    // Static read-only GimmickStaticInfo cache keyed by gimmick_key to eliminate per-tick engine hash lookups.
    std::unordered_map<uint16_t, GimmickStaticCacheEntry> gimmick_static_cache_;
    // Static read-only CharacterStaticInfo critter cache keyed by character_key (+0x70 pushItemKey, +0x74 TribeInfo::_isBird).
    std::unordered_map<uint16_t, CharacterCritterCacheEntry> character_push_item_cache_;
    // Static read-only ItemStaticInfo cache keyed by item_key (+0x3A grade, +0x38 eItemType, +0x22 unsellable, +0x1A0 currencies).
    std::unordered_map<uint16_t, ItemStaticCacheEntry> item_static_cache_;
    // Static read-only MissionStaticInfo, ItemStaticInfo, ConditionData vtable, and MultiChange recipe caches
    // for active in-journal quest item and crafting/refining material protection.
    bool mission_cache_built_ = false;
    std::unordered_map<uint32_t, uint16_t> mission_key_to_idx_;
    uint32_t cached_item_static_count_ = 0;
    std::unordered_map<uint32_t, uint16_t> item_key_to_idx_;
    std::unordered_map<uintptr_t, ConditionNodeKind> cond_vtable_kind_cache_;
    std::unordered_map<uint16_t, std::vector<uint16_t>> cond_item_keys_cache_;
    std::unordered_map<uint16_t, std::vector<uint16_t>> craft_mats_by_result_;
    std::unordered_map<uint16_t, std::vector<uint16_t>> refine_mats_by_target_;
    std::vector<ProximityQuestAnchor> proximity_quest_anchors_;
    std::vector<uint16_t> last_logged_quest_guard_keys_;
    // Dedupes server-side error diagnostics to one log line per unique (kind, gimmick_key, error_code).
    std::unordered_set<uint64_t> logged_server_errors_;
    std::unordered_set<uint64_t> logged_sell_errors_;
    std::unordered_set<uint64_t> logged_use_box_errors_;
    bool bird_item_cache_built_ = false;
    std::unordered_set<uint16_t> bird_item_keys_;

    struct RomanceNpcEntry {
        std::string npc_name;
        std::vector<NearbyLoveInterestGift> gifts;
    };
    bool romance_gift_cache_built_ = false;
    uint64_t last_romance_gift_build_fail_ms_ = 0;
    uint64_t last_mission_cache_build_fail_ms_ = 0;
    uint64_t last_bird_cache_build_fail_ms_ = 0;
    uint64_t last_idle_sell_fingerprint_ = 0;
    uint64_t last_idle_sell_eval_ms_ = 0;
    bool has_idle_sell_fingerprint_ = false;
    bool cached_quest_keys_valid_ = false;
    uint64_t cached_quest_table_hash_ = 0;
    float cached_quest_px_ = 0.0f;
    float cached_quest_py_ = 0.0f;
    float cached_quest_pz_ = 0.0f;
    std::unordered_set<uint16_t> cached_active_quest_item_keys_;
    std::unordered_set<uint16_t> romance_gift_item_keys_;
    std::unordered_map<uint16_t, RomanceNpcEntry> romance_npc_gifts_;
    std::unordered_map<uint16_t, std::vector<uint16_t>> romance_gift_group_members_;
};

} // namespace nax
