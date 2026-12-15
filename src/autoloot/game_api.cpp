#include "game_api.h"

#include "aob_scanner.h"
#include "logger.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <limits>
#include <mutex>

namespace nax {

namespace {

// Verified engine constants for Crimson Desert (BlackSpace Engine)
constexpr uint16_t kOpcodePushCharOnceTimer = 0x0804;
constexpr uint16_t kOpcodePickUpItemOnceTimer = 0x080E;
constexpr uint16_t kBagTypeMainInventory = 1;
constexpr uint32_t kMaxInventoryBags = 64;
constexpr uint16_t kMaxSaneInventorySlots = 2000;
constexpr uint8_t kActorTypeCritter = 6;
constexpr uint8_t kActorTypeGimmick = 7;
constexpr uint8_t kInteractionTypeStealItem = 8;
constexpr uint8_t kInteractionTypePickUpItem = 11;
// Verified from eOwnershipState table at RVA 0x5EDA4D8: 0=Possesion, 1=Shop, 2=Wild, 3=Discard, 4=Inherit.
constexpr uint8_t kOwnershipWild = 2;
constexpr uint8_t kOwnershipDiscard = 3;
constexpr uint8_t kOwnershipInherit = 4;
constexpr uint8_t kGimmickFlagActive = 0x01;
constexpr uint8_t kGimmickFlagBlockedMask = 0x02 | 0x04 | 0x20 | 0x80;
constexpr uint32_t kMaxDropArrayCount = 1024;
constexpr uint32_t kMaxInteractionArrayCount = 64;
constexpr uint32_t kServerFailBackoffMs = 15000;
constexpr uint32_t kSellFailBackoffMs = 30000;
constexpr size_t kMaxGimmickStaticCacheSize = 8192;
constexpr size_t kMaxCharacterStaticCacheSize = 8192;
constexpr size_t kMaxItemStaticCacheSize = 8192;
constexpr size_t kMaxServerHandlerSize = 0x40;
constexpr size_t kServerHandlerVtableSlots = 8;
constexpr size_t kItemStructSize = 0xC8;
constexpr size_t kAddEntryStructSize = 0x38;
constexpr int64_t kRepRateScale = 1000000LL; // 0xF4240 = 100.0%
constexpr uint32_t kUnresolvedGeneralStore = 0xFFFFFFFFu;

bool is_unowned_gimmick(uint8_t effective_ownership) noexcept {
    return effective_ownership == kOwnershipWild || effective_ownership == kOwnershipDiscard;
}

// ClientActorManager + 0x118 per-frame tick helper vtable slot (+0x188 / 8 = 49).
// Called every frame inside ClientActorManager::update right while ClientField proximity list is populated.
constexpr size_t kTickObjOffset = 0x118;
constexpr size_t kTickVtableSlot = 0x188 / sizeof(uintptr_t); // 49
constexpr size_t kMinVtableSlots = kTickVtableSlot + 1;
constexpr size_t kMaxVtableSlots = 512;

struct ServerActorRef {
    uintptr_t vtable = 0;
    void* actor = nullptr;
    uint8_t valid = 0;
    uint8_t locked = 0;
    uint8_t pad[6] = {};
    void* extra = nullptr;
};
static_assert(sizeof(ServerActorRef) == 0x20, "ServerActorRef must match engine 32-byte layout");

// Native function pointer types (all x64 __fastcall)
using FnSendDeadBodyLoot = void(__fastcall*)(void* self_player_actor, uint32_t unused,
    const uint32_t* target_actor_key, const uint8_t* flag1, const uint8_t* flag2);
using FnGetTrocHandlerMgr = void*(__fastcall*)();
using FnFindTrocHandler = void*(__fastcall*)(void* mgr_unused, uint16_t opcode, uint32_t table_ver);
using FnAllocServerTimerTask = void*(__fastcall*)(void* unused, uint32_t payload_size);
using FnPostServerTimerPacket = void(__fastcall*)(void* server_net, void* task, void* handler, uint8_t force_queue);
using FnServerFindActorByKey = ServerActorRef*(__fastcall*)(void* server_actor_mgr, ServerActorRef* out_ref, uint32_t actor_key);
using FnReleaseActorRef = void(__fastcall*)(ServerActorRef* ref);
using FnServerGimmickPickUp = void(__fastcall*)(void* server_gimmick_comp, uint32_t* out_err,
    void* server_player, uint8_t mode, uint8_t flag5);
using FnServerLootDeadBody = void(__fastcall*)(void* server_loot_comp, uint32_t* out_err,
    void* server_player, uint8_t flag1, uint8_t flag2);
using FnActorReadLock = void*(__fastcall*)(void** out_lock, void* actor_lock);
using FnActorUnlock = void(__fastcall*)(void* lock_obj, uint8_t is_read_lock);
using FnHasLootableDrop = uint8_t(__fastcall*)(void* loot_comp, uint8_t mode, const void* filter_12);
using FnServerTimerInvoke = uint32_t*(__fastcall*)(void* handler, uint32_t* out_err, const void* ctx);
using FnLookupByU16 = void*(__fastcall*)(void* mgr, uint16_t key);
using FnLookupByU32 = void*(__fastcall*)(void* mgr, uint32_t key);
using FnGetArrayPtr = void*(__fastcall*)(void* info);
using FnServerUseRandomBox = uint32_t*(__fastcall*)(
    void* server_inv_comp,
    uint32_t* out_err,
    uint16_t item_key,
    uint32_t item_use_idx,
    uint16_t bag_type,
    uint64_t item_uid,
    uint16_t slot_no,
    int64_t use_count);

// Auto-Sell native engine function signatures (all verified in CrimsonDesert.exe)
using FnGetActorRegionKey = void(__fastcall*)(void* transform_comp, uint16_t* out_region_key);
using FnCalcReputationRate = int64_t(__fastcall*)(void* store_comp, uint16_t region_key,
    uint16_t store_key, uint16_t item_key, uint8_t is_buy);
using FnItemBaseSellPrice = uint8_t(__fastcall*)(const void* item_ptr, uint16_t store_key, int64_t* out_unit_price);
using FnServerCampAddDonation = void(__fastcall*)(void* camp_comp, uint16_t currency_key, int64_t count);
using FnApplySellRate = int64_t(__fastcall*)(int64_t base_price, int64_t rate_millionths);
using FnGetItemSellCurrency = uint8_t(__fastcall*)(const void* item_static_info, uint16_t store_key, uint16_t* out_currency_key);
using FnGetInvComp = void*(__fastcall*)(void* actor);
using FnTlsTxBegin = void*(__fastcall*)(void* tx_pool, void* out_tx_scope);
using FnCreateItem = void*(__fastcall*)(void* out_item_buf, const uint16_t* item_key, int64_t count);
using FnDestroyItem = void(__fastcall*)(void* item_buf);
using FnResetAddEntry = void(__fastcall*)(void* add_entry_tail_30);
using FnEmbedItemAddEntry = void(__fastcall*)(void* add_entry_buf, const void* item_buf);
using FnServerInvExchange = uint32_t*(__fastcall*)(
    void* tx_ctx,
    uint32_t* out_err,
    void* self_player,
    const void* remove_span,
    const void* add_span,
    uint8_t flag_28,
    uint64_t server_time_sec,
    uint64_t game_time_ticks,
    uint16_t reason,
    uint8_t flag_48,
    uint64_t unused_50,
    uint16_t param_58,
    uint8_t flag_60,
    uint8_t flag_68);

struct ServerTxScope {
    void* vec_ptr = nullptr;
    uint32_t* depth_ptr = nullptr;
    void* tx_ctx = nullptr;
    uint32_t saved_depth = 0;
    uint32_t pad[8] = {};
};

struct ServerRemoveItemEntry {
    uint16_t item_key = 0xFFFFu;
    uint16_t pad02 = 0;
    uint32_t pad04 = 0;
    uint64_t item_uid = 0xFFFFFFFFFFFFFFFFULL;
    uint16_t bag_type = kBagTypeMainInventory;
    uint16_t slot_no = 0xFFFFu;
    uint32_t pad14 = 0;
    int64_t count = 0;
    uint16_t zero20 = 0;
    uint16_t bag_category = 0;
    uint16_t ffff24 = 0xFFFFu;
    uint16_t pad26 = 0;
};
static_assert(sizeof(ServerRemoveItemEntry) == 0x28, "ServerRemoveItemEntry must be 40 bytes");

struct ServerSpanHeader {
    void* data = nullptr;
    uint32_t count = 0;
    uint32_t capacity = 0;
};

struct RawArrayHeader {
    void* data;
    uint32_t count;
};

struct RawProximityEntry {
    void* actor;
    float dist_sq;
    uint8_t flag1;
    uint8_t flag2;
};

struct RawWorldSnapshot {
    bool ready = false;
    void* self_player_actor = nullptr; // actor_mgr + 0x50 (ClientChildOnlyInGameActor, key 0xA0100001)
    void* self_user_actor = nullptr;   // actor_mgr + 0x58 (ClientUserActor, key 0x90100000)
    uint32_t self_actor_key = 0;
    uint32_t self_user_key = 0;
    uint32_t self_session_id = 0;
    float self_x = 0.0f;
    float self_y = 0.0f;
    float self_z = 0.0f;
    float engine_default_radius = 0.0f;
    uint8_t ui_phase = kUiPhaseNormalGameplay;
    InventoryCapacity inventory{};
    const uint8_t* prox_entries_base = nullptr;
    uint32_t prox_count = 0;
};

struct RawGimmickDynamic {
    bool active = false;
    bool has_direct_item = false;
    bool is_owned_by_others = false;
    bool is_attached_to_player = false;
    uint32_t holder_actor_key = 0;
    uint32_t owner_actor_key = 0;
    uint32_t hier_parent_key = 0;
    uint32_t hier_root_key = 0;
    uint16_t gimmick_key = 0;
    uint16_t direct_item_key = 0xFFFFu;
    uint8_t flags = 0;
    uint8_t ownership_state = 0;
};

struct RawGimmickStatic {
    bool resolved = false;
    bool used_fallback = false;
    bool has_gather_drops = false;
    bool has_pickup_interaction = false;
    bool has_steal_interaction = false;
    // Thief-flagged pickup/collect variants (Gimmick_PickUp_Thief, Gimmick_Collect_Thief, Gimmick_Collect_Mon).
    // Most ordinary ground items list these next to their non-thief Gimmick_PickUp entry, so this flag must never
    // be treated as a theft marker by itself; it only authorizes pickup when AllowStealing=1.
    bool has_thief_pickup_interaction = false;
    bool steal_check_completed = false;
    bool is_housing_gimmick = false;
    GatherableSubKind gather_sub_kind = GatherableSubKind::Other;
    bool has_known_gather_sub_kind = false;
    bool is_unmined_ore_vein = false;
    bool is_drop_pouch_gimmick = false;
};

struct ServerLootOutcome {
    uint32_t actor_key = 0;
    uint16_t gimmick_key = 0;
    LootActionKind kind = LootActionKind::None;
    uint32_t error_code = 0;
    bool executed = false;
    bool actor_found = false;
};

struct ServerSellOutcome {
    uint16_t slot_no = 0xFFFFu;
    uint16_t item_key = 0xFFFFu;
    uint16_t bag_type = kBagTypeMainInventory;
    uint16_t store_key = 0xFFFFu;
    uint16_t region_key = 0xFFFFu;
    int64_t count = 0;
    int64_t silver_earned = 0;
    int64_t rep_rate = kRepRateScale;
    uint32_t error_code = 0;
    bool is_camp_donation = false;
    bool executed = false;
};

struct ServerUseBoxOutcome {
    uint16_t slot_no = 0xFFFFu;
    uint16_t item_key = 0xFFFFu;
    uint32_t item_use_idx = kInvalidItemUseIdx;
    int64_t count = 0;
    UseBoxKind kind = UseBoxKind::None;
    uint32_t error_code = 0;
    bool executed = false;
};

constexpr size_t kMaxServerFeedbackFailures = 256;

struct ServerFeedbackState {
    std::mutex mutex;
    uint32_t ok_dead = 0;
    uint32_t ok_ground = 0;
    uint32_t ok_gather = 0;
    uint32_t ok_critter = 0;
    ServerLootOutcome failures[kMaxServerFeedbackFailures] = {};
    size_t failure_count = 0;

    uint32_t ok_sold_items = 0;
    uint32_t ok_donated_items = 0;
    int64_t ok_sold_silver = 0;
    int64_t last_sell_rep_rate = kRepRateScale;
    uint16_t last_sell_store_key = 0xFFFFu;
    ServerSellOutcome sell_failures[kMaxServerFeedbackFailures] = {};
    size_t sell_failure_count = 0;

    uint32_t ok_butchered_birds = 0;
    uint32_t ok_opened_bags = 0;
    ServerUseBoxOutcome use_box_failures[kMaxServerFeedbackFailures] = {};
    size_t use_box_failure_count = 0;
};

ResolvedSymbols g_server_syms{};
std::atomic<bool> g_server_syms_ready{false};
std::atomic<bool> g_server_shutdown{false};
std::atomic<uint32_t> g_general_store_key{kUnresolvedGeneralStore};
std::atomic<uint32_t> g_camp_store_key{kUnresolvedGeneralStore};

alignas(16) uint8_t g_nax_handler_storage[kMaxServerHandlerSize] = {};
// Slot [0] holds the MSVC RTTI CompleteObjectLocator (real_vt[-1]); slots [1..] hold vtable entries.
uintptr_t g_nax_handler_vtable_storage[kServerHandlerVtableSlots + 1] = {};
std::atomic<bool> g_nax_handler_ready{false};
std::atomic<void*> g_push_char_timer_handler{nullptr};
std::atomic<uintptr_t> g_push_char_timer_fn{0};
std::atomic<uint8_t> g_server_sell_equip_below_refinement{0};

ServerFeedbackState& server_feedback() {
    static ServerFeedbackState state;
    return state;
}

constexpr uintptr_t kVtableChainMagic = 0x4E4158565443484BULL; // "NAXVTCHK"
constexpr size_t kMaxVtableChainEntries = 8;

struct TickObjProbe {
    void* tick_obj = nullptr;
    uintptr_t* orig_vtable = nullptr;
    uintptr_t orig_rtti_col = 0;
    uintptr_t orig_fn_va = 0;
    size_t slot_count = 0;
    bool chained_from_other_asi = false;
    size_t prior_chain_count = 0;
    uintptr_t prior_chain[kMaxVtableChainEntries] = {};
};

bool is_in_module(uintptr_t va, uintptr_t module_base, uint32_t image_size) noexcept {
    if (!va || !module_base || image_size == 0) {
        return false;
    }
    return va >= module_base && (va - module_base) < static_cast<uintptr_t>(image_size);
}

bool is_in_range(uintptr_t va, uintptr_t base, size_t size) noexcept {
    if (!va || !base || size == 0) {
        return false;
    }
    return va >= base && (va - base) < size;
}

bool is_in_span(uintptr_t va, const SectionSpan& span) noexcept {
    return is_in_range(va, span.base_va, span.size);
}

bool is_executable_code_ptr(uintptr_t va) noexcept {
    if (va < 0x10000) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(va), &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const DWORD prot = mbi.Protect & 0xFFu;
    return prot == PAGE_EXECUTE || prot == PAGE_EXECUTE_READ ||
           prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY;
}

bool seh_resolve_rip_checked(const uint8_t* instr_ptr, uintptr_t instr_va,
    const uint8_t* expected_prefix, size_t prefix_len, size_t disp_offset, size_t instr_len,
    uintptr_t& out_target) noexcept {
    out_target = 0;
    __try {
        if (!instr_ptr) {
            return false;
        }
        if (expected_prefix && prefix_len > 0 && std::memcmp(instr_ptr, expected_prefix, prefix_len) != 0) {
            return false;
        }
        out_target = resolve_rip_relative(instr_ptr, instr_va, disp_offset, instr_len);
        return out_target != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_target = 0;
        return false;
    }
}

// Walk backwards inclusively down to min_off from an instruction inside a function to locate its prologue.
uintptr_t find_prologue_backwards(const SectionSpan& span, size_t from_offset, size_t max_back,
    const uint8_t* prologue_bytes, size_t prologue_len) noexcept {
    if (!span.data || from_offset >= span.size || prologue_len == 0) {
        return 0;
    }
    const size_t min_off = (from_offset > max_back) ? (from_offset - max_back) : 0;
    __try {
        for (size_t off = from_offset; ; --off) {
            if (off + prologue_len <= span.size &&
                std::memcmp(span.data + off, prologue_bytes, prologue_len) == 0) {
                return span.base_va + off;
            }
            if (off == min_off) {
                break;
            }
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool is_readable_memory_range(uintptr_t va, size_t size) noexcept {
    if (va == 0 || size == 0) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(va), &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const DWORD base_prot = mbi.Protect & 0xFFu;
    const bool readable =
        (base_prot == PAGE_READONLY || base_prot == PAGE_READWRITE || base_prot == PAGE_WRITECOPY ||
         base_prot == PAGE_EXECUTE_READ || base_prot == PAGE_EXECUTE_READWRITE || base_prot == PAGE_EXECUTE_WRITECOPY);
    if (!readable) {
        return false;
    }
    const uintptr_t region_end = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return va + size >= va && (va + size) <= region_end;
}

// Resolve enclosing function entry VA via Win64 .pdata (RtlLookupFunctionEntry), immune to third-party
// inline detours (E9 / FF 25) patched onto the first bytes of a function prologue by other ASI mods.
uintptr_t find_function_entry_pdata(uintptr_t inside_va, uintptr_t module_base, const SectionSpan& code) noexcept {
    if (inside_va == 0 || module_base == 0 || !code.data || code.size == 0) {
        return 0;
    }
    DWORD64 image_base = 0;
    PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(static_cast<DWORD64>(inside_va), &image_base, nullptr);
    if (!rf || static_cast<uintptr_t>(image_base) != module_base || rf->BeginAddress == 0u) {
        return 0;
    }
    const uintptr_t entry_va = module_base + static_cast<uintptr_t>(rf->BeginAddress);
    if (!is_in_span(entry_va, code) || entry_va > inside_va) {
        return 0;
    }
    return entry_va;
}

// Probes actor_mgr+0x118 symmetrically with sibling ASI plugins (such as NaxQuestHelper.asi).
// If we already hooked this exact tick_obj and its vtable has not reverted to vanilla .srdata,
// we are still active in the chain (even if a sibling ASI chained after us) and must NOT re-hook.
bool seh_probe_tick_obj(const ResolvedSymbols& syms, void* already_hooked_obj,
    uintptr_t* already_hooked_vt, SimulationTickFn self_hook_fn,
    TickObjProbe& out, bool& out_already_hooked) noexcept {
    out = TickObjProbe{};
    out_already_hooked = false;
    __try {
        if (!syms.g_game_client || !syms.code_base || syms.code_size == 0) {
            return false;
        }
        auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) {
            return false;
        }
        auto* actor_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x30);
        if (!actor_mgr) {
            return false;
        }
        void* tick_obj = *reinterpret_cast<void* const*>(actor_mgr + kTickObjOffset);
        if (!tick_obj) {
            return false;
        }
        auto* cur_vt = *reinterpret_cast<uintptr_t* const*>(tick_obj);
        if (!cur_vt) {
            return false;
        }
        const uintptr_t vt_va = reinterpret_cast<uintptr_t>(cur_vt);
        const bool vt_in_exe = is_in_module(vt_va, syms.module_base, syms.image_size);
        const uintptr_t self_va = reinterpret_cast<uintptr_t>(self_hook_fn);

        if (tick_obj == already_hooked_obj && (cur_vt == already_hooked_vt || cur_vt[kTickVtableSlot] == self_va)) {
            out_already_hooked = true;
            return true;
        }

        // Verify slots 0..48 are contiguous .srdata code pointers.
        for (size_t i = 0; i < kTickVtableSlot; ++i) {
            if (!is_in_range(cur_vt[i], syms.code_base, syms.code_size)) {
                return false;
            }
        }

        const uintptr_t fn_va = cur_vt[kTickVtableSlot];
        bool chained = false;
        if (vt_in_exe) {
            // Verify slot +0x188 matches: mov byte ptr [rcx + 0x1d6], dl; ret (88 91 D6 01 00 00 C3).
            static constexpr uint8_t kExpectedStub[7] = {0x88, 0x91, 0xD6, 0x01, 0x00, 0x00, 0xC3};
            if (!is_in_range(fn_va, syms.code_base, syms.code_size) ||
                fn_va + sizeof(kExpectedStub) > syms.code_base + syms.code_size ||
                std::memcmp(reinterpret_cast<const void*>(fn_va), kExpectedStub, sizeof(kExpectedStub)) != 0) {
                return false;
            }
        } else {
            if (fn_va == self_va || !is_executable_code_ptr(fn_va)) {
                return false;
            }
            if (!is_in_module(cur_vt[-1], syms.module_base, syms.image_size)) {
                return false;
            }
            chained = true;
        }

        // Count remaining contiguous .srdata code pointers (stops cleanly at the 0 sentinel on cloned vtables).
        size_t count = kTickVtableSlot + 1;
        for (size_t i = kTickVtableSlot + 1; i < kMaxVtableSlots; ++i) {
            const uintptr_t entry = cur_vt[i];
            if (!is_in_range(entry, syms.code_base, syms.code_size)) {
                break;
            }
            ++count;
        }
        if (count < kMinVtableSlots) {
            return false;
        }

        // Inspect optional chain-membership footer written after the trailing 0 sentinel by Nax ASI plugins.
        // This distinguishes "we are still active beneath a sibling ASI" from "tick_obj was reconstructed at
        // the same address and only the sibling ASI has re-hooked it so far".
        size_t prior_count = 0;
        if (!vt_in_exe && cur_vt[count] == 0 && cur_vt[count + 1] == kVtableChainMagic) {
            const size_t footer_cnt = static_cast<size_t>(cur_vt[count + 2]);
            if (footer_cnt <= kMaxVtableChainEntries) {
                for (size_t i = 0; i < footer_cnt; ++i) {
                    const uintptr_t member = cur_vt[count + 3 + i];
                    if (member == self_va) {
                        out_already_hooked = true;
                        return true;
                    }
                    out.prior_chain[prior_count++] = member;
                }
            }
        }
        out.prior_chain_count = prior_count;

        out.tick_obj = tick_obj;
        out.orig_vtable = cur_vt;
        out.orig_rtti_col = cur_vt[-1];
        out.orig_fn_va = fn_va;
        out.slot_count = count;
        out.chained_from_other_asi = chained;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = TickObjProbe{};
        out_already_hooked = false;
        return false;
    }
}

bool seh_copy_and_cas_vtable(const TickObjProbe& probe, uintptr_t* dest_storage, uintptr_t hook_fn_va) noexcept {
    __try {
        dest_storage[0] = probe.orig_rtti_col;
        std::memcpy(dest_storage + 1, probe.orig_vtable, probe.slot_count * sizeof(uintptr_t));
        dest_storage[1 + kTickVtableSlot] = hook_fn_va;
        dest_storage[1 + probe.slot_count] = 0; // Trailing sentinel for sibling scanners.
        dest_storage[2 + probe.slot_count] = kVtableChainMagic;
        size_t out_chain_cnt = 0;
        for (size_t i = 0; i < probe.prior_chain_count && out_chain_cnt + 1 < kMaxVtableChainEntries; ++i) {
            dest_storage[4 + probe.slot_count + out_chain_cnt++] = probe.prior_chain[i];
        }
        dest_storage[4 + probe.slot_count + out_chain_cnt++] = hook_fn_va;
        dest_storage[3 + probe.slot_count] = out_chain_cnt;
        void* prev = InterlockedCompareExchangePointer(
            reinterpret_cast<PVOID*>(probe.tick_obj),
            reinterpret_cast<PVOID>(dest_storage + 1),
            reinterpret_cast<PVOID>(probe.orig_vtable));
        return prev == reinterpret_cast<PVOID>(probe.orig_vtable);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool has_valid_engine_tls() noexcept {
    __try {
        auto** tls_array = reinterpret_cast<void**>(__readgsqword(0x58));
        if (!tls_array) return false;
        return tls_array[0] != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// Read Main Inventory bag (bagType == 1) slot usage from ClientInventoryActorComponent (self_player->comps[+0xB8]).
// Verified live and at 0x243D423 / 0x2759D5C: bag+0x10 = bagType (1), bag+0x12 = used_slots, bag+0x14 = max_slots.
bool seh_read_main_inventory_capacity(const uint8_t* self_comps, InventoryCapacity& out) noexcept {
    out = InventoryCapacity{};
    __try {
        if (!self_comps) {
            return false;
        }
        const auto* inv_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0xB8);
        if (!inv_comp) {
            return false;
        }
        const auto* bags = *reinterpret_cast<const uint8_t* const* const*>(inv_comp + 0x18);
        const uint32_t bag_count = *reinterpret_cast<const uint32_t*>(inv_comp + 0x20);
        if (!bags || bag_count == 0 || bag_count > kMaxInventoryBags) {
            return false;
        }
        for (uint32_t i = 0; i < bag_count; ++i) {
            const uint8_t* bag = bags[i];
            if (!bag) {
                continue;
            }
            const uint16_t bag_type = *reinterpret_cast<const uint16_t*>(bag + 0x10);
            if (bag_type == kBagTypeMainInventory) {
                const uint16_t used = *reinterpret_cast<const uint16_t*>(bag + 0x12);
                const uint16_t max_slots = *reinterpret_cast<const uint16_t*>(bag + 0x14);
                if (max_slots > 0 && max_slots <= kMaxSaneInventorySlots && used <= kMaxSaneInventorySlots) {
                    out.valid = true;
                    out.used_slots = used;
                    out.max_slots = max_slots;
                    return true;
                }
                return false;
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = InventoryCapacity{};
        return false;
    }
}

// Read occupied Main Inventory (bagType == 1) slots into caller-supplied buffer.
// Equipped items live in a separate bag type and are never scanned here.
bool seh_read_inventory_bag_slots(const void* self_player_actor, uint16_t target_bag_type,
    uint16_t* out_slots, uint16_t* out_keys,
    int64_t* out_counts, bool* out_locked, size_t max_out, size_t& out_count, uint32_t& out_scanned_slots,
    uint16_t* out_refinements = nullptr) noexcept {
    out_count = 0;
    out_scanned_slots = 0;
    __try {
        if (!self_player_actor || !out_slots || !out_keys || !out_counts || !out_locked || max_out == 0) {
            return false;
        }
        const auto* self_bytes = reinterpret_cast<const uint8_t*>(self_player_actor);
        const auto* self_comps = *reinterpret_cast<const uint8_t* const*>(self_bytes + 0x68);
        if (!self_comps) {
            return false;
        }
        const auto* inv_comp = *reinterpret_cast<const uint8_t* const*>(self_comps + 0xB8);
        if (!inv_comp) {
            return false;
        }
        const auto* bags = *reinterpret_cast<const uint8_t* const* const*>(inv_comp + 0x18);
        const uint32_t bag_count = *reinterpret_cast<const uint32_t*>(inv_comp + 0x20);
        if (!bags || bag_count == 0 || bag_count > kMaxInventoryBags) {
            return false;
        }
        for (uint32_t i = 0; i < bag_count; ++i) {
            const uint8_t* bag = bags[i];
            if (!bag) {
                continue;
            }
            const uint16_t bag_type = *reinterpret_cast<const uint16_t*>(bag + 0x10);
            if (bag_type != target_bag_type) {
                continue;
            }
            const auto* items = *reinterpret_cast<const uint8_t* const*>(bag + 0x00);
            const uint32_t array_count = *reinterpret_cast<const uint32_t*>(bag + 0x08);
            if (!items || array_count == 0 || array_count > kMaxSaneInventorySlots) {
                return false;
            }
            out_scanned_slots = array_count;
            for (uint32_t slot = 0; slot < array_count && out_count < max_out; ++slot) {
                const uint8_t* item = items + static_cast<size_t>(slot) * kItemStructSize;
                const uint16_t item_key = *reinterpret_cast<const uint16_t*>(item + 0x08);
                const int64_t count = *reinterpret_cast<const int64_t*>(item + 0x10);
                if (item_key == 0xFFFFu || count <= 0) {
                    continue;
                }
                const size_t idx = out_count++;
                out_slots[idx] = static_cast<uint16_t>(slot);
                out_keys[idx] = item_key;
                out_counts[idx] = count;
                // Verified at 0x251988D (cmp byte ptr [rdi+0x99], 0 where rdi=item+8): item+0xA1 is the locked flag.
                out_locked[idx] = (item[0xA1] != 0);
                // Verified at 0x277DE71 / 0x277DE94 (fn_item_base_sell_price): item+0x0A (u16) is _enchantLevel (refinement level).
                if (out_refinements) {
                    out_refinements[idx] = *reinterpret_cast<const uint16_t*>(item + 0x0A);
                }
            }
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        out_scanned_slots = 0;
        return false;
    }
}

bool seh_read_main_inventory_slots(const void* self_player_actor, uint16_t* out_slots, uint16_t* out_keys,
    int64_t* out_counts, bool* out_locked, size_t max_out, size_t& out_count, uint32_t& out_scanned_slots,
    uint16_t* out_refinements = nullptr) noexcept {
    return seh_read_inventory_bag_slots(self_player_actor, kBagTypeMainInventory,
        out_slots, out_keys, out_counts, out_locked, max_out, out_count, out_scanned_slots, out_refinements);
}

// Verified live in CrimsonDesert.exe v1.0.0.3840:
// 1. ClientEquipSlotActorComponent (self_comps + 0x38) holds a 28-slot array at +0x58 (cnt at +0x60, stride 0x110)
//    where each slot's embedded ItemStruct starts at +0x08 (uid=+0x08, item_key=+0x10, count=+0x18).
// 2. Equipped weapons/shields/bows/spears/lanterns are also live held gimmick actors in ClientActorContainer
//    (actor_mgr + 0x08 -> +0x58 / +0x60) attached to self_actor_key with ItemStruct at gcomp + 0xC0.
bool seh_collect_equipped_item_keys(const ResolvedSymbols& syms, const void* self_player_actor,
    uint32_t self_actor_key, uint16_t* out_keys, size_t max_out, size_t& out_count) noexcept {
    out_count = 0;
    __try {
        if (!self_player_actor || !out_keys || max_out == 0) {
            return false;
        }
        const auto* sp = reinterpret_cast<const uint8_t*>(self_player_actor);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) {
            return false;
        }

        // Source 1: ClientEquipSlotActorComponent + 0x58 (28 x 0x110 slots).
        const auto* equip_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x38);
        if (equip_comp) {
            const auto* slots = *reinterpret_cast<const uint8_t* const*>(equip_comp + 0x58);
            const uint32_t slot_cnt = *reinterpret_cast<const uint32_t*>(equip_comp + 0x60);
            if (slots && slot_cnt > 0 && slot_cnt <= 64) {
                for (uint32_t s = 0; s < slot_cnt && out_count < max_out; ++s) {
                    const uint8_t* slot = slots + static_cast<size_t>(s) * 0x110u;
                    const uint64_t uid = *reinterpret_cast<const uint64_t*>(slot + 0x08);
                    const uint16_t item_key = *reinterpret_cast<const uint16_t*>(slot + 0x10);
                    const int64_t count = *reinterpret_cast<const int64_t*>(slot + 0x18);
                    if (uid != UINT64_MAX && item_key != 0xFFFFu && count > 0) {
                        out_keys[out_count++] = item_key;
                    }
                }
            }
        }

        // Source 2: Held / hierarchy-attached equipment gimmick actors in ClientActorContainer.
        if (syms.g_game_client && self_actor_key != 0) {
            const auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
            const auto* actor_mgr = game_client ? *reinterpret_cast<const uint8_t* const*>(game_client + 0x30) : nullptr;
            const auto* container = actor_mgr ? *reinterpret_cast<const uint8_t* const*>(actor_mgr + 0x08) : nullptr;
            if (container) {
                const auto* arr = *reinterpret_cast<const uint8_t* const* const*>(container + 0x58);
                const uint32_t cnt = *reinterpret_cast<const uint32_t*>(container + 0x60);
                const void* empty_item = syms.g_empty_item_data ? *syms.g_empty_item_data : nullptr;
                if (arr && cnt > 0 && cnt <= 8192) {
                    for (uint32_t i = 0; i < cnt && out_count < max_out; ++i) {
                        const uint8_t* a = arr[i];
                        if (!a) continue;
                        const auto* info = *reinterpret_cast<const uint8_t* const*>(a + 0x88);
                        if (!info || info[1] != kActorTypeGimmick) continue;
                        const auto* ac = *reinterpret_cast<const uint8_t* const*>(a + 0x68);
                        if (!ac) continue;
                        const auto* gc = *reinterpret_cast<const uint8_t* const*>(ac + 0x30);
                        if (!gc) continue;
                        const uint32_t holder = *reinterpret_cast<const uint32_t*>(gc + 0x2B8);
                        uint32_t hp = 0;
                        const auto* hc = *reinterpret_cast<const uint8_t* const*>(ac + 0x1B8);
                        if (hc) {
                            hp = *reinterpret_cast<const uint32_t*>(hc + 0x1C);
                        }
                        if (!is_equipped_gimmick_attached_to_player(holder, hp, self_actor_key)) {
                            continue;
                        }
                        const auto* item_data = *reinterpret_cast<const uint8_t* const*>(gc + 0xC0);
                        if (!item_data || item_data == empty_item) continue;
                        // Require a persistent inventory/equip item UID (non-zero, non-sentinel) plus full player
                        // holder + hierarchy attachment so temporary world weapon props never suppress bag protection.
                        const uint64_t item_uid = *reinterpret_cast<const uint64_t*>(item_data + 0x00);
                        const uint16_t item_key = *reinterpret_cast<const uint16_t*>(item_data + 0x08);
                        const int64_t count = *reinterpret_cast<const int64_t*>(item_data + 0x10);
                        if (item_uid != 0 && item_uid != UINT64_MAX && item_key != 0xFFFFu && count > 0) {
                            out_keys[out_count++] = item_key;
                        }
                    }
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return out_count > 0;
    }
}

struct MissionMgrView {
    const uint8_t* arr = nullptr;
    uint32_t count = 0;
};

constexpr uint16_t kMissionStateActive = 0x0102u;
constexpr uint16_t kMissionStateCompleted1 = 0x0105u;
constexpr uint16_t kMissionStateCompleted2 = 0x0205u;

// Lock-free 65,536-bit table of protected romance gift ItemInfo indices for O(1) zero-allocation server-shard checks.
constexpr size_t kRomanceGiftBitWordCount = 1024u; // 1024 * 64 = 65536
std::atomic<uint64_t> g_server_romance_gift_bits[kRomanceGiftBitWordCount]{};
std::atomic<bool> g_server_romance_gift_ready{false};

void clear_server_romance_gift_bits() noexcept {
    g_server_romance_gift_ready.store(false, std::memory_order_release);
    for (size_t i = 0; i < kRomanceGiftBitWordCount; ++i) {
        g_server_romance_gift_bits[i].store(0ull, std::memory_order_relaxed);
    }
}

void set_server_romance_gift_bit(uint16_t item_idx) noexcept {
    const size_t word = static_cast<size_t>(item_idx) >> 6;
    const uint64_t mask = 1ull << (item_idx & 63u);
    g_server_romance_gift_bits[word].fetch_or(mask, std::memory_order_relaxed);
}

bool is_server_romance_gift_item(uint16_t item_idx) noexcept {
    if (!g_server_romance_gift_ready.load(std::memory_order_acquire)) {
        return true; // Fail closed if ProtectRomanceGiftItems flag was set before table publication.
    }
    const size_t word = static_cast<size_t>(item_idx) >> 6;
    const uint64_t mask = 1ull << (item_idx & 63u);
    return (g_server_romance_gift_bits[word].load(std::memory_order_relaxed) & mask) != 0ull;
}

struct RawFriendlyItemEntry {
    uint16_t item_idx = 0xFFFFu;
    uint16_t group_idx = 0xFFFFu;
    int64_t reward_friendly = 0;
    int64_t reward_affinity = 0;
};

constexpr uint32_t kMaxSaneFriendlyItemEntries = 256u;

bool seh_read_info_entry_name(const MissionMgrView& view, uint32_t idx, char* buf, size_t buf_cap, size_t& out_len) noexcept {
    out_len = 0;
    if (!view.arr || idx >= view.count || !buf || buf_cap == 0) return false;
    buf[0] = '\0';
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* str_obj = *reinterpret_cast<const uint8_t* const*>(e + 0x08);
        if (!str_obj) return false;
        const char* p = *reinterpret_cast<const char* const*>(str_obj + 0x00);
        const uint32_t len = *reinterpret_cast<const uint32_t*>(str_obj + 0x08);
        if (!p || len == 0 || len > 4096u) return false;
        const size_t copy_len = (len < buf_cap - 1) ? len : (buf_cap - 1);
        std::memcpy(buf, p, copy_len);
        buf[copy_len] = '\0';
        out_len = copy_len;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        buf[0] = '\0';
        out_len = 0;
        return false;
    }
}

std::string read_info_entry_name_str(const MissionMgrView& view, uint32_t idx) {
    char buf[256];
    size_t len = 0;
    if (seh_read_info_entry_name(view, idx, buf, sizeof(buf), len)) {
        return std::string(buf, len);
    }
    return {};
}

struct L10nPoolView {
    const char* buf = nullptr;
    uint32_t size = 0;
};

bool seh_get_l10n_pool(void** g_l10n_mgr, L10nPoolView& out) noexcept {
    out = L10nPoolView{};
    __try {
        if (!g_l10n_mgr) return false;
        const auto* mgr = reinterpret_cast<const uint8_t*>(*g_l10n_mgr);
        if (!mgr) return false;
        const char* buf = *reinterpret_cast<const char* const*>(mgr + 0x58);
        const uint32_t sz = *reinterpret_cast<const uint32_t*>(mgr + 0x60);
        if (!buf || sz == 0 || sz > 64u * 1024u * 1024u) return false;
        out.buf = buf;
        out.size = sz;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = L10nPoolView{};
        return false;
    }
}

bool seh_read_loc_string(const L10nPoolView& pool, const uint8_t* loc_obj,
    char* out_buf, size_t cap, size_t& out_len) noexcept {
    out_len = 0;
    if (!out_buf || cap == 0) return false;
    out_buf[0] = '\0';
    if (!pool.buf || !loc_obj) return false;
    __try {
        const uint32_t off = *reinterpret_cast<const uint32_t*>(loc_obj + 0x18);
        if (off >= pool.size) return false;
        const char* src = pool.buf + off;
        const size_t max_scan = std::min<size_t>(cap - 1, static_cast<size_t>(pool.size - off));
        size_t n = 0;
        while (n < max_scan && src[n] != '\0') {
            out_buf[n] = src[n];
            ++n;
        }
        out_buf[n] = '\0';
        out_len = n;
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        out_len = 0;
        return false;
    }
}

bool seh_read_info_loc_ptr(const MissionMgrView& view, uint32_t idx, size_t loc_field_offset,
    const uint8_t*& out_loc_ptr) noexcept {
    out_loc_ptr = nullptr;
    if (!view.arr || idx >= view.count) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* info_ptr = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!info_ptr) return false;
        out_loc_ptr = *reinterpret_cast<const uint8_t* const*>(info_ptr + loc_field_offset);
        return out_loc_ptr != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_loc_ptr = nullptr;
        return false;
    }
}

std::string read_info_display_name_str(const L10nPoolView& l10n, const MissionMgrView& view,
    uint32_t idx, size_t loc_field_offset) {
    if (l10n.buf) {
        const uint8_t* loc_ptr = nullptr;
        if (seh_read_info_loc_ptr(view, idx, loc_field_offset, loc_ptr)) {
            char buf[512];
            size_t len = 0;
            if (seh_read_loc_string(l10n, loc_ptr, buf, sizeof(buf), len) && len > 0) {
                return std::string(buf, len);
            }
        }
    }
    return read_info_entry_name_str(view, idx);
}

// Verified in CharacterInfo deserializer (v1.0.0.3999 RVA 0x017FF2D6 -> 0x017FF2F1 -> 0x017FF300):
//   CharacterInfo + 0x20: uint8_t is_marriageable
//   CharacterInfo + 0x2E8: PA vector of 0x30-byte CharacterFriendlyItemData (_characterFriendlyItemDataList):
//     +0x00: uint16_t _itemInfoToDeliver, +0x02: uint16_t _itemGroupInfoToDeliver,
//     +0x20: int64_t _rewardFriendly, +0x28: int64_t _rewardAffinity.
bool seh_read_char_romance_gifts(const MissionMgrView& char_view, uint32_t char_idx,
    bool& out_is_marriageable, RawFriendlyItemEntry* out_entries, uint32_t max_entries, uint32_t& out_count) noexcept {
    out_is_marriageable = false;
    out_count = 0;
    if (!char_view.arr || char_idx >= char_view.count || !out_entries || max_entries == 0) return false;
    __try {
        const uint8_t* e = char_view.arr + static_cast<size_t>(char_idx) * 0x30u;
        const auto* ci = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ci) return true; // Sparse/unused CharacterStaticInfo slot.
        out_is_marriageable = (ci[0x20] != 0);
        if (!out_is_marriageable) {
            return true;
        }
        const auto* vec_data = *reinterpret_cast<const uint8_t* const*>(ci + 0x2E8);
        const uint32_t vec_cnt = *reinterpret_cast<const uint32_t*>(ci + 0x2F0);
        if (vec_cnt == 0) {
            return true;
        }
        if (!vec_data || vec_cnt > kMaxSaneFriendlyItemEntries) {
            return false;
        }
        const uint32_t limit = (vec_cnt < max_entries) ? vec_cnt : max_entries;
        for (uint32_t i = 0; i < limit; ++i) {
            const uint8_t* row = vec_data + static_cast<size_t>(i) * 0x30u;
            out_entries[i].item_idx = *reinterpret_cast<const uint16_t*>(row + 0x00);
            out_entries[i].group_idx = *reinterpret_cast<const uint16_t*>(row + 0x02);
            out_entries[i].reward_friendly = *reinterpret_cast<const int64_t*>(row + 0x20);
            out_entries[i].reward_affinity = *reinterpret_cast<const int64_t*>(row + 0x28);
        }
        out_count = limit;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_is_marriageable = false;
        out_count = 0;
        return false;
    }
}

bool seh_get_mission_mgr_view(void** g_mission_mgr, MissionMgrView& out) noexcept {
    out = MissionMgrView{};
    __try {
        if (!g_mission_mgr) return false;
        const auto* mgr = reinterpret_cast<const uint8_t*>(*g_mission_mgr);
        if (!mgr) return false;
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(mgr + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + 0x20);
        if (!arr || cnt == 0 || cnt > 65535u) return false;
        out.arr = arr;
        out.count = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = MissionMgrView{};
        return false;
    }
}

bool seh_read_mission_entry_key(const MissionMgrView& view, uint32_t idx, uint32_t& out_key) noexcept {
    out_key = 0;
    if (!view.arr || idx >= view.count) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        out_key = *reinterpret_cast<const uint32_t*>(e + 0x00);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_read_tribe_is_bird(void** g_tribe_mgr, uint16_t tribe_idx, bool& out_is_bird) noexcept {
    out_is_bird = false;
    __try {
        if (!g_tribe_mgr || tribe_idx == 0xFFFFu) return false;
        const auto* mgr = reinterpret_cast<const uint8_t*>(*g_tribe_mgr);
        if (!mgr) return false;
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(mgr + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(mgr + 0x20);
        if (!arr || tribe_idx >= cnt) return false;
        const uint8_t* e = arr + static_cast<size_t>(tribe_idx) * 0x30u;
        const auto* info = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!info) return false;
        out_is_bird = (info[0x15] != 0u);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_is_bird = false;
        return false;
    }
}

bool seh_read_char_push_item_and_tribe(const MissionMgrView& chars, uint32_t idx,
    uint16_t& out_push_item_key, uint16_t& out_tribe_idx) noexcept {
    out_push_item_key = 0xFFFFu;
    out_tribe_idx = 0xFFFFu;
    if (!chars.arr || idx >= chars.count) return false;
    __try {
        const uint8_t* e = chars.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* info = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!info) return false;
        out_push_item_key = *reinterpret_cast<const uint16_t*>(info + 0x70);
        out_tribe_idx = *reinterpret_cast<const uint16_t*>(info + 0x74);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_push_item_key = 0xFFFFu;
        out_tribe_idx = 0xFFFFu;
        return false;
    }
}

struct RawMissionCoordData {
    uint16_t parent_mission_idx = 0xFFFFu;
    float direct_x = 0.0f;
    float direct_y = 0.0f;
    float direct_z = 0.0f;
    float direct_radius = 0.0f;
    uint32_t stage_d8_idxs[8] = {};
    uint32_t stage_d8_count = 0;
    uint32_t stage_40_idxs[8] = {};
    uint32_t stage_40_count = 0;
};

bool seh_read_mission_coords_and_stages(const MissionMgrView& view, uint32_t idx,
    RawMissionCoordData& out) noexcept {
    out = RawMissionCoordData{};
    if (!view.arr || idx >= view.count) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        out.parent_mission_idx = *reinterpret_cast<const uint16_t*>(ip + 0x1A);
        out.direct_x = *reinterpret_cast<const float*>(ip + 0xFC);
        out.direct_y = *reinterpret_cast<const float*>(ip + 0x100);
        out.direct_z = *reinterpret_cast<const float*>(ip + 0x104);
        out.direct_radius = *reinterpret_cast<const float*>(ip + 0x108);

        const auto* d8_arr = *reinterpret_cast<const uint32_t* const*>(ip + 0xD8);
        const uint32_t d8_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xE0);
        if (d8_arr && d8_cnt > 0 && d8_cnt <= 128u) {
            const uint32_t n = (d8_cnt < 8u) ? d8_cnt : 8u;
            for (uint32_t i = 0; i < n; ++i) {
                out.stage_d8_idxs[i] = d8_arr[i];
            }
            out.stage_d8_count = n;
        }
        const auto* s40_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0x40);
        const uint32_t s40_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x48);
        if (s40_arr && s40_cnt > 0 && s40_cnt <= 128u) {
            const uint32_t n = (s40_cnt < 8u) ? s40_cnt : 8u;
            for (uint32_t i = 0; i < n; ++i) {
                out.stage_40_idxs[i] = *reinterpret_cast<const uint32_t*>(s40_arr + static_cast<size_t>(i) * 0x18u);
            }
            out.stage_40_count = n;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawMissionCoordData{};
        return false;
    }
}

bool seh_read_stage_coords(const MissionMgrView& stages, uint32_t stage_idx,
    float& out_x, float& out_y, float& out_z) noexcept {
    out_x = out_y = out_z = 0.0f;
    if (!stages.arr || stage_idx >= stages.count) return false;
    __try {
        const uint8_t* e = stages.arr + static_cast<size_t>(stage_idx) * 0x30u;
        const auto* sip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!sip) return false;
        out_x = *reinterpret_cast<const float*>(sip + 0x40);
        out_y = *reinterpret_cast<const float*>(sip + 0x44);
        out_z = *reinterpret_cast<const float*>(sip + 0x48);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_x = out_y = out_z = 0.0f;
        return false;
    }
}

bool is_world_coord_nonzero(float x, float y, float z) noexcept {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) {
        return false;
    }
    return std::fabs(x) > 0.01f || std::fabs(y) > 0.01f || std::fabs(z) > 0.01f;
}

bool seh_read_mission_subs(const MissionMgrView& view, uint32_t idx,
    uint16_t* out_subs, uint32_t max_subs, uint32_t& out_sub_count) noexcept {
    out_sub_count = 0;
    if (!view.arr || idx >= view.count || !out_subs || max_subs == 0) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        const auto* sub_arr = *reinterpret_cast<const uint16_t* const*>(ip + 0x30);
        const uint32_t sub_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x38);
        if (sub_cnt > 256u || (sub_cnt > 0 && !sub_arr)) {
            return false;
        }
        if (sub_arr && sub_cnt > 0) {
            const uint32_t n = (sub_cnt < max_subs) ? sub_cnt : max_subs;
            for (uint32_t i = 0; i < n; ++i) {
                out_subs[i] = sub_arr[i];
            }
            out_sub_count = n;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_sub_count = 0;
        return false;
    }
}

bool seh_read_mission_reqs(const MissionMgrView& view, uint32_t idx,
    uint16_t* out_req_items, uint32_t max_reqs, uint32_t& out_req_count) noexcept {
    out_req_count = 0;
    if (!view.arr || idx >= view.count || !out_req_items || max_reqs == 0) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        const auto* req_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0xB8);
        const uint32_t req_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xC0);
        if (req_cnt > 128u || (req_cnt > 0 && !req_arr)) {
            return false;
        }
        if (req_arr && req_cnt > 0) {
            for (uint32_t i = 0; i < req_cnt && out_req_count < max_reqs; ++i) {
                const uint8_t* re = req_arr + static_cast<size_t>(i) * 0x38u;
                const uint16_t dropset_idx = *reinterpret_cast<const uint16_t*>(re + 0x18);
                const uint16_t item_idx = *reinterpret_cast<const uint16_t*>(re + 0x1A);
                const uint32_t req_qty = *reinterpret_cast<const uint32_t*>(re + 0x1C);
                if (dropset_idx == 0xFFFFu && item_idx != 0xFFFFu && req_qty > 0 && req_qty <= 99999u) {
                    out_req_items[out_req_count++] = item_idx;
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_req_count = 0;
        return false;
    }
}

struct RawMissionCondRef {
    uint8_t event_type = 0;
    uint16_t cond_idx = 0xFFFFu;
};

bool seh_read_mission_cond_indices(const MissionMgrView& view, uint32_t idx,
    RawMissionCondRef* out_conds, uint32_t max_conds, uint32_t& out_cond_count) noexcept {
    out_cond_count = 0;
    if (!view.arr || idx >= view.count || !out_conds || max_conds == 0) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        // MissionStaticInfo + 0x1A8 / + 0x1B0: objective/trigger array (stride 0x50, verified live across 4,948 missions
        // and at 0x52BC99 movzx edx, word ptr [rbx + 6]), with uint8_t event_type at +0x00 (+0x01 is uninitialized padding)
        // and ConditionInfoManager indices at +0x02, +0x04, +0x06.
        const auto* cond_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0x1A8);
        const uint32_t cond_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x1B0);
        if (cond_cnt > 64u || (cond_cnt > 0 && !cond_arr)) {
            return false;
        }
        if (cond_arr && cond_cnt > 0) {
            static constexpr size_t kCondOffsets[3] = {0x02u, 0x04u, 0x06u};
            for (uint32_t i = 0; i < cond_cnt && out_cond_count < max_conds; ++i) {
                const uint8_t* ce = cond_arr + static_cast<size_t>(i) * 0x50u;
                const uint8_t ev_type = ce[0x00];
                for (size_t k = 0; k < 3 && out_cond_count < max_conds; ++k) {
                    const uint16_t cidx = *reinterpret_cast<const uint16_t*>(ce + kCondOffsets[k]);
                    if (cidx != 0xFFFFu) {
                        out_conds[out_cond_count++] = RawMissionCondRef{ev_type, cidx};
                    }
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_cond_count = 0;
        return false;
    }
}

struct RawMultiChangeRecipe {
    uint8_t recipe_kind = 0;
    uint16_t material_item_idxs[32] = {};
    uint32_t material_count = 0;
    uint16_t material_group_idxs[32] = {};
    uint32_t material_group_count = 0;
    uint16_t result_dropset_idxs[8] = {};
    uint32_t result_dropset_count = 0;
};

bool seh_read_multichange_entry(const MissionMgrView& mc_view, uint32_t idx, RawMultiChangeRecipe& out) noexcept {
    out = RawMultiChangeRecipe{};
    if (!mc_view.arr || idx >= mc_view.count) return false;
    __try {
        const uint8_t* e = mc_view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        // Verified at 0x79BBB9 (+0x15 kind: 1=Craft, 3=Refine), 0x5A7341 (+0x38/+0x40 materials stride 0x20),
        // 0x5A741A (+0x48/+0x50 material ItemGroup list stride 0x18), and 0x277E48F (+0xC8/+0xD0 result DropSets).
        out.recipe_kind = ip[0x15];
        if (out.recipe_kind != kMultiChangeKindCraft && out.recipe_kind != kMultiChangeKindRefine) {
            return true;
        }
        const auto* mat_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0x38);
        const uint32_t mat_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x40);
        if (mat_cnt > 32u || (mat_cnt > 0 && !mat_arr)) {
            return false;
        }
        if (mat_arr && mat_cnt > 0) {
            for (uint32_t i = 0; i < mat_cnt; ++i) {
                out.material_item_idxs[i] = *reinterpret_cast<const uint16_t*>(mat_arr + static_cast<size_t>(i) * 0x20u);
            }
            out.material_count = mat_cnt;
        }
        const auto* grp_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0x48);
        const uint32_t grp_cnt = *reinterpret_cast<const uint32_t*>(ip + 0x50);
        if (grp_cnt > 32u || (grp_cnt > 0 && !grp_arr)) {
            return false;
        }
        if (grp_arr && grp_cnt > 0) {
            for (uint32_t i = 0; i < grp_cnt; ++i) {
                out.material_group_idxs[i] = *reinterpret_cast<const uint16_t*>(grp_arr + static_cast<size_t>(i) * 0x18u);
            }
            out.material_group_count = grp_cnt;
        }
        if (out.recipe_kind == kMultiChangeKindCraft) {
            const auto* ds_arr = *reinterpret_cast<const uint16_t* const*>(ip + 0xC8);
            const uint32_t ds_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xD0);
            if (ds_cnt > 32u || (ds_cnt > 0 && !ds_arr)) {
                return false;
            }
            if (ds_arr && ds_cnt > 0) {
                const uint32_t n = (ds_cnt < 8u) ? ds_cnt : 8u;
                for (uint32_t i = 0; i < n; ++i) {
                    out.result_dropset_idxs[i] = ds_arr[i];
                }
                out.result_dropset_count = n;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawMultiChangeRecipe{};
        return false;
    }
}

bool seh_read_item_group_items(const MissionMgrView& group_view, uint16_t group_idx,
    uint16_t* out_items, uint32_t max_items, uint32_t& out_count) noexcept {
    out_count = 0;
    if (!group_view.arr || group_idx >= group_view.count || !out_items || max_items == 0) {
        return false;
    }
    __try {
        const uint8_t* e = group_view.arr + static_cast<size_t>(group_idx) * 0x30u;
        const auto* gp = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!gp) {
            return true;
        }
        const auto* item_arr = *reinterpret_cast<const uint16_t* const*>(gp + 0x48);
        const uint32_t item_cnt = *reinterpret_cast<const uint32_t*>(gp + 0x50);
        if (item_cnt > 512u || (item_cnt > 0 && !item_arr)) {
            return false;
        }
        if (item_arr && item_cnt > 0) {
            const uint32_t n = (item_cnt < max_items) ? item_cnt : max_items;
            for (uint32_t i = 0; i < n; ++i) {
                out_items[i] = item_arr[i];
            }
            out_count = n;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

bool seh_read_mission_dropsets(const MissionMgrView& view, uint32_t idx,
    uint16_t* out_ds_idxs, uint32_t max_ds, uint32_t& out_ds_count) noexcept {
    out_ds_count = 0;
    if (!view.arr || idx >= view.count || !out_ds_idxs || max_ds == 0) return false;
    __try {
        const uint8_t* e = view.arr + static_cast<size_t>(idx) * 0x30u;
        const auto* ip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!ip) return false;
        const auto* req_arr = *reinterpret_cast<const uint8_t* const*>(ip + 0xB8);
        const uint32_t req_cnt = *reinterpret_cast<const uint32_t*>(ip + 0xC0);
        if (req_cnt > 128u || (req_cnt > 0 && !req_arr)) {
            return false;
        }
        if (req_arr && req_cnt > 0) {
            for (uint32_t i = 0; i < req_cnt && out_ds_count < max_ds; ++i) {
                const uint8_t* re = req_arr + static_cast<size_t>(i) * 0x38u;
                const uint16_t ds_idx = *reinterpret_cast<const uint16_t*>(re + 0x18);
                if (ds_idx != 0xFFFFu) {
                    out_ds_idxs[out_ds_count++] = ds_idx;
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_ds_count = 0;
        return false;
    }
}

struct RawDropSetItemElem {
    uint8_t drop_kind = 0xFFu;
    uint16_t item_idx = 0xFFFFu;
    uint32_t item_key = 0;
};

bool seh_read_dropset_elements(const MissionMgrView& dropsets, uint16_t ds_idx,
    RawDropSetItemElem* out_elems, uint32_t max_elems, uint32_t& out_count) noexcept {
    out_count = 0;
    if (!dropsets.arr || ds_idx >= dropsets.count || !out_elems || max_elems == 0) return false;
    __try {
        const uint8_t* e = dropsets.arr + static_cast<size_t>(ds_idx) * 0x30u;
        const auto* dip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!dip) return false;
        // DropSetStaticInfo + 0x18 / + 0x20 (verified at 0x59F4CD add r8, 0x18): array of element pointers.
        const auto* ptrs = *reinterpret_cast<const uint8_t* const* const*>(dip + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(dip + 0x20);
        if (cnt > 64u || (cnt > 0 && !ptrs)) {
            return false;
        }
        if (ptrs && cnt > 0) {
            for (uint32_t i = 0; i < cnt && out_count < max_elems; ++i) {
                const uint8_t* elem = ptrs[i];
                if (!elem) continue;
                const uint8_t drop_kind = elem[0x78];
                if (drop_kind != 0u) {
                    continue;
                }
                RawDropSetItemElem item{};
                item.drop_kind = drop_kind;
                item.item_idx = *reinterpret_cast<const uint16_t*>(elem + 0x50);
                item.item_key = *reinterpret_cast<const uint32_t*>(elem + 0x80);
                out_elems[out_count++] = item;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

bool seh_read_condition_root(const uint8_t* cond_arr, uint32_t cond_count, uint16_t cond_idx,
    const uint8_t*& out_root) noexcept {
    out_root = nullptr;
    if (!cond_arr || cond_idx >= cond_count) return false;
    __try {
        const uint8_t* e = cond_arr + static_cast<size_t>(cond_idx) * 0x30u;
        const auto* cip = *reinterpret_cast<const uint8_t* const*>(e + 0x20);
        if (!cip) return false;
        out_root = *reinterpret_cast<const uint8_t* const*>(cip + 0x10);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_root = nullptr;
        return false;
    }
}

bool seh_read_cond_node_vtable(const uint8_t* node, uintptr_t& out_vt) noexcept {
    out_vt = 0;
    if (!node) return false;
    __try {
        out_vt = *reinterpret_cast<const uintptr_t*>(node);
        return out_vt != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_vt = 0;
        return false;
    }
}

bool seh_classify_cond_node_vtable(const ResolvedSymbols& syms, const uint8_t* node, uintptr_t vt_va,
    ConditionNodeKind& out_kind, bool& out_per_instance) noexcept {
    out_kind = ConditionNodeKind::Unknown;
    out_per_instance = false;
    __try {
        if (!node || !is_in_module(vt_va, syms.module_base, syms.image_size) ||
            !is_in_module(vt_va + 5u * sizeof(uintptr_t) - 1u, syms.module_base, syms.image_size)) {
            return false;
        }
        const auto* vt = reinterpret_cast<const uintptr_t*>(vt_va);
        const uintptr_t vt3 = vt[3];
        const uintptr_t vt4 = vt[4];
        if (!is_in_range(vt4, syms.code_base, syms.code_size) ||
            vt4 + 3u > syms.code_base + syms.code_size) {
            return false;
        }
        const auto* b4 = reinterpret_cast<const uint8_t*>(vt4);
        // ContentsLogicFunction::getLogicKind() at vt[4]:
        //   0=And (32 C0 C3), 1=Or (B0 01 C3), 2=Not (B0 02 C3),
        //   3=ConditionData (B0 03 C3), 4=BranchConditionData (B0 04 C3).
        if ((b4[0] == 0x32u && b4[1] == 0xC0u && b4[2] == 0xC3u) ||
            (b4[0] == 0xB0u && b4[1] == 0x01u && b4[2] == 0xC3u)) {
            out_kind = ConditionNodeKind::BinaryLogic;
            return true;
        }
        if (b4[0] == 0xB0u && b4[1] == 0x02u && b4[2] == 0xC3u) {
            out_kind = ConditionNodeKind::UnaryLogic;
            return true;
        }
        if (b4[0] == 0xB0u && b4[1] == 0x04u && b4[2] == 0xC3u) {
            // BranchConditionData::getBranchConditionType() at vt[15]: 6 = BranchConditionData_Item (B0 06 C3).
            if (!is_in_module(vt_va + 16u * sizeof(uintptr_t) - 1u, syms.module_base, syms.image_size)) {
                return false;
            }
            const uintptr_t vt15 = vt[15];
            if (!is_in_range(vt15, syms.code_base, syms.code_size) ||
                vt15 + 3u > syms.code_base + syms.code_size) {
                return false;
            }
            const auto* b15 = reinterpret_cast<const uint8_t*>(vt15);
            if (b15[0] == 0xB0u && b15[1] == 0x06u && b15[2] == 0xC3u) {
                out_kind = ConditionNodeKind::BranchItem;
            }
            return true;
        }
        if (b4[0] == 0xB0u && b4[1] == 0x03u && b4[2] == 0xC3u) {
            // ConditionData::getConditionType() at vt[3]: movzx eax, word ptr [rcx + 0x08]; ret (0F B7 41 08 C3).
            out_per_instance = true;
            if (!syms.g_condition_type_names || syms.condition_type_name_count == 0u ||
                !is_in_range(vt3, syms.code_base, syms.code_size) ||
                vt3 + 5u > syms.code_base + syms.code_size) {
                return false;
            }
            const auto* b3 = reinterpret_cast<const uint8_t*>(vt3);
            if (b3[0] != 0x0Fu || b3[1] != 0xB7u || b3[2] != 0x41u || b3[3] != 0x08u || b3[4] != 0xC3u) {
                return false;
            }
            const uint16_t type_id = *reinterpret_cast<const uint16_t*>(node + 0x08);
            if (type_id >= syms.condition_type_name_count) {
                return false;
            }
            const char* type_name = syms.g_condition_type_names[type_id];
            if (!is_in_module(reinterpret_cast<uintptr_t>(type_name), syms.module_base, syms.image_size)) {
                return false;
            }
            out_kind = classify_condition_type_name(type_name);
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_kind = ConditionNodeKind::Unknown;
        out_per_instance = false;
        return false;
    }
}

bool seh_read_msvc_rtti_name(const ResolvedSymbols& syms, uintptr_t vt_va, char* out_buf, size_t cap) noexcept {
    if (!out_buf || cap < 2) return false;
    out_buf[0] = '\0';
    __try {
        if (vt_va < sizeof(uintptr_t) ||
            !is_in_module(vt_va - sizeof(uintptr_t), syms.module_base, syms.image_size) ||
            !is_in_module(vt_va - 1u, syms.module_base, syms.image_size)) {
            return false;
        }
        const uintptr_t col_va = *reinterpret_cast<const uintptr_t*>(vt_va - sizeof(uintptr_t));
        if (!is_in_module(col_va, syms.module_base, syms.image_size) ||
            !is_in_module(col_va + 0x10u - 1u, syms.module_base, syms.image_size)) {
            return false;
        }
        const uint32_t td_rva = *reinterpret_cast<const uint32_t*>(col_va + 0x0Cu);
        if (td_rva == 0 || td_rva >= syms.image_size) {
            return false;
        }
        const uintptr_t name_va = syms.module_base + static_cast<uintptr_t>(td_rva) + 0x10u;
        if (!is_in_module(name_va, syms.module_base, syms.image_size)) {
            return false;
        }
        const size_t avail = static_cast<size_t>((syms.module_base + syms.image_size) - name_va);
        const size_t limit = (avail < cap - 1) ? avail : (cap - 1);
        const auto* src = reinterpret_cast<const char*>(name_va);
        size_t n = 0;
        while (n < limit && src[n] != '\0') {
            out_buf[n] = src[n];
            ++n;
        }
        out_buf[n] = '\0';
        return n > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_buf[0] = '\0';
        return false;
    }
}

struct RawCondNodeFields {
    const uint8_t* child0 = nullptr;
    const uint8_t* child1 = nullptr;
    uint16_t type_id = 0;
    uint16_t gep_param_kind = 0;
    uint32_t gep_item_key = 0;
    uint16_t raw_item_idx = 0xFFFFu;
};

bool seh_read_cond_node_fields(const uint8_t* node, ConditionNodeKind kind, RawCondNodeFields& out) noexcept {
    out = RawCondNodeFields{};
    if (!node) return false;
    __try {
        switch (kind) {
            case ConditionNodeKind::BinaryLogic:
                out.child0 = *reinterpret_cast<const uint8_t* const*>(node + 0x08);
                out.child1 = *reinterpret_cast<const uint8_t* const*>(node + 0x10);
                return true;
            case ConditionNodeKind::UnaryLogic:
                out.child0 = *reinterpret_cast<const uint8_t* const*>(node + 0x08);
                return true;
            case ConditionNodeKind::GameEventParam:
                out.type_id = *reinterpret_cast<const uint16_t*>(node + 0x08);
                out.gep_param_kind = *reinterpret_cast<const uint16_t*>(node + 0x10);
                out.gep_item_key = *reinterpret_cast<const uint32_t*>(node + 0x18);
                return true;
            case ConditionNodeKind::CheckHaveItem:
                out.type_id = *reinterpret_cast<const uint16_t*>(node + 0x08);
                out.raw_item_idx = *reinterpret_cast<const uint16_t*>(node + 0x22);
                return true;
            case ConditionNodeKind::CheckEquipItem:
                out.type_id = *reinterpret_cast<const uint16_t*>(node + 0x08);
                out.raw_item_idx = *reinterpret_cast<const uint16_t*>(node + 0x18);
                return true;
            case ConditionNodeKind::BranchItem:
                out.raw_item_idx = *reinterpret_cast<const uint16_t*>(node + 0x10);
                return true;
            case ConditionNodeKind::CampDonatedItem:
                out.type_id = *reinterpret_cast<const uint16_t*>(node + 0x08);
                out.raw_item_idx = *reinterpret_cast<const uint16_t*>(node + 0x18);
                return true;
            case ConditionNodeKind::Unknown:
            default:
                return false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawCondNodeFields{};
        return false;
    }
}

bool seh_read_quest_mission_table(const void* self_player_actor,
    const uint8_t* const*& out_entries, uint32_t& out_count) noexcept {
    out_entries = nullptr;
    out_count = 0;
    __try {
        if (!self_player_actor) return false;
        const auto* sp = reinterpret_cast<const uint8_t*>(self_player_actor);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(sp + 0x68);
        if (!comps) return false;
        const auto* quest_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x138);
        if (!quest_comp) return false;
        const auto* cqm = *reinterpret_cast<const uint8_t* const*>(quest_comp + 0x18);
        if (!cqm) return false;
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(cqm + 0x64);
        const auto* entries = *reinterpret_cast<const uint8_t* const* const*>(cqm + 0x78);
        if (cnt > 16384u || (cnt > 0 && !entries)) return false;
        out_entries = entries;
        out_count = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_entries = nullptr;
        out_count = 0;
        return false;
    }
}

bool seh_read_quest_mission_state(const uint8_t* const* entries, uint32_t idx,
    uint32_t& out_mission_key, uint16_t& out_state) noexcept {
    out_mission_key = 0;
    out_state = 0;
    __try {
        const uint8_t* ep = entries[idx];
        if (!ep) return false;
        const uint32_t mk = *reinterpret_cast<const uint32_t*>(ep + 0x30);
        if (mk == 0) return false;
        out_mission_key = mk;
        out_state = *reinterpret_cast<const uint16_t*>(ep + 0x34);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_hash_quest_mission_table(const uint8_t* const* entries, uint32_t entry_cnt,
    uint64_t& out_hash) noexcept {
    out_hash = 0;
    __try {
        uint64_t h = 14695981039346656037ull;
        h = (h ^ entry_cnt) * 1099511628211ull;
        for (uint32_t i = 0; i < entry_cnt; ++i) {
            const uint8_t* ep = entries[i];
            if (!ep) continue;
            const uint32_t mk = *reinterpret_cast<const uint32_t*>(ep + 0x30);
            if (mk == 0) continue;
            const uint16_t st = *reinterpret_cast<const uint16_t*>(ep + 0x34);
            h = (h ^ (static_cast<uint64_t>(mk) | (static_cast<uint64_t>(st) << 32))) * 1099511628211ull;
        }
        out_hash = h;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_hash = 0;
        return false;
    }
}

bool seh_capture_world_snapshot(const ResolvedSymbols& syms, RawWorldSnapshot& out) noexcept {
    out = RawWorldSnapshot{};
    __try {
        if (!syms.g_game_client || !syms.g_client_net) {
            return false;
        }
        auto* client_net = reinterpret_cast<const uint8_t*>(*syms.g_client_net);
        if (!client_net || client_net[0x112] == 0) {
            return false;
        }

        auto* game_client = reinterpret_cast<const uint8_t*>(*syms.g_game_client);
        if (!game_client) {
            return false;
        }

        // Verified via eErrNoPlayerMoveLoadingState (v1.0.0.3999): game_client + 0x60 -> +0x254 is in 1..24 during loading.
        auto* loading_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x60);
        if (loading_mgr) {
            const uint8_t load_state = loading_mgr[0x254];
            if (static_cast<uint8_t>(load_state - 1u) <= 0x17u) {
                return false;
            }
        }

        auto* actor_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x30);
        if (!actor_mgr) {
            return false;
        }

        // Verified via live RTTI:
        // actor_mgr + 0x50 = ClientChildOnlyInGameActor (in-world player Kliff, key 0xA0100001)
        // actor_mgr + 0x58 = ClientUserActor (account/user actor, key 0x90100000)
        void* self_player = *reinterpret_cast<void* const*>(actor_mgr + 0x50);
        void* self_user = *reinterpret_cast<void* const*>(actor_mgr + 0x58);
        if (!self_player) {
            return false;
        }

        const auto* self_bytes = reinterpret_cast<const uint8_t*>(self_player);
        // Verified via eErrNoPlayerMoveLoadingState (0x24C004B): self_player -> comps(+0x68) -> transform(+0x1A0) -> +0x3DC != 0 while loading.
        const auto* self_comps = *reinterpret_cast<const uint8_t* const*>(self_bytes + 0x68);
        if (!self_comps) {
            return false;
        }
        const auto* self_transform = *reinterpret_cast<const uint8_t* const*>(self_comps + 0x1A0);
        if (!self_transform || self_transform[0x3DC] != 0) {
            return false;
        }

        const uint32_t self_key = *reinterpret_cast<const uint32_t*>(self_bytes + 0x60);
        if (self_key == 0) {
            return false;
        }

        uint32_t user_key = 0;
        if (self_user) {
            user_key = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(self_user) + 0x60);
        }
        const uint32_t client_sess = *reinterpret_cast<const uint32_t*>(self_bytes + 0x58);
        const uint32_t self_session = (user_key != 0) ? user_key : client_sess;

        auto* prox_holder = *reinterpret_cast<const uint8_t* const*>(game_client + 0xC8);
        if (!prox_holder) {
            return false;
        }
        auto* prox_list = *reinterpret_cast<const uint8_t* const*>(prox_holder);
        if (!prox_list || prox_list[0x308] == 0) {
            return false;
        }

        const auto* entries = *reinterpret_cast<const uint8_t* const*>(prox_list + 0x2F8);
        const uint32_t count = *reinterpret_cast<const uint32_t*>(prox_list + 0x300);
        if (!entries || count == 0 || count > 16384) {
            return false;
        }

        out.ready = true;
        out.self_player_actor = self_player;
        out.self_user_actor = self_user;
        out.self_actor_key = self_key;
        out.self_user_key = user_key;
        out.self_session_id = self_session;
        float px = *reinterpret_cast<const float*>(self_transform + 0x29C);
        float py = *reinterpret_cast<const float*>(self_transform + 0x2A0);
        float pz = *reinterpret_cast<const float*>(self_transform + 0x2A4);
        if (!is_world_coord_nonzero(px, py, pz)) {
            px = *reinterpret_cast<const float*>(self_transform + 0x1BC);
            py = *reinterpret_cast<const float*>(self_transform + 0x1C0);
            pz = *reinterpret_cast<const float*>(self_transform + 0x1C4);
        }
        out.self_x = px;
        out.self_y = py;
        out.self_z = pz;
        out.prox_entries_base = entries;
        out.prox_count = count;
        // Verified at 0xB488B0 / 0xB4DF8A / 0xC542A8: game_client + 0x78 -> +0x32 holds active eUIPhase
        // (0x0D = normal gameplay, 0x08 = UIPhaseData_Inspect / Examine Paper; < 0x0D disables world interaction).
        auto* ui_phase_mgr = *reinterpret_cast<const uint8_t* const*>(game_client + 0x78);
        if (ui_phase_mgr) {
            out.ui_phase = ui_phase_mgr[0x32];
        }
        if (syms.g_default_search_radius) {
            out.engine_default_radius = *syms.g_default_search_radius;
        }
        seh_read_main_inventory_capacity(self_comps, out.inventory);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawWorldSnapshot{};
        return false;
    }
}

bool seh_read_prox_entry(const uint8_t* entry_ptr, RawProximityEntry& out) noexcept {
    __try {
        out.actor = *reinterpret_cast<void* const*>(entry_ptr + 0x08);
        out.dist_sq = *reinterpret_cast<const float*>(entry_ptr + 0x20);
        out.flag1 = entry_ptr[0x24];
        out.flag2 = entry_ptr[0x25];
        return out.actor != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawProximityEntry{};
        return false;
    }
}

bool seh_invoke_has_lootable_drop_locked(uintptr_t fn_has_lootable_drop, void* loot_comp, uint8_t& out_res) noexcept {
    out_res = 0;
    __try {
        alignas(8) uint8_t filter_12[16] = {};
        auto fn = reinterpret_cast<FnHasLootableDrop>(fn_has_lootable_drop);
        out_res = fn(loot_comp, 0u /*mode=0: DeadBody*/, filter_12);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_res = 0;
        return false;
    }
}

void seh_release_actor_read_lock(void* lock_holder) noexcept {
    __try {
        if (!lock_holder) {
            return;
        }
        auto* vt = *reinterpret_cast<uintptr_t* const*>(lock_holder);
        if (!vt) {
            return;
        }
        auto fn_unlock = reinterpret_cast<FnActorUnlock>(vt[0x20 / sizeof(uintptr_t)]);
        if (fn_unlock) {
            fn_unlock(lock_holder, 1u);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Mirrors the engine's exact dead-body lootability check on both client (0x00B6EC18..0x00B6EC55)
// and server (0x03090963..0x03090998): acquires actor read-lock via 0x3F0370, calls
// CommonLootDropActorComponent::hasLootableDrop (0x2458630, mode=0), and always releases the lock.
bool seh_check_lootable_drop_native(const ResolvedSymbols& syms, void* actor, void* loot_comp, bool& out_has_drop) noexcept {
    out_has_drop = false;
    if (!syms.can_check_lootable_drop() || !actor || !loot_comp) {
        return false;
    }
    void* lock_holder = nullptr;
    bool locked = false;
    __try {
        void* actor_lock = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(actor) + 0x08);
        if (!actor_lock) {
            return false;
        }
        // Pre-validate the lock object's vtable and read-lock (+0x18) / unlock (+0x20) slots before
        // entering 0x3F0370 so a corrupted lock pointer faults before any lock state is mutated.
        // Note: 0x3F0370 stores *out_lock before dereferencing actor_lock and may spin on vt[+0x38]
        // after vt[+0x18] acquires the read-lock; unlocking unconditionally inside __except is unsafe.
        const auto* lock_vt = *reinterpret_cast<const uintptr_t* const*>(actor_lock);
        if (!lock_vt || !lock_vt[0x18 / sizeof(uintptr_t)] || !lock_vt[0x20 / sizeof(uintptr_t)]) {
            return false;
        }
        auto fn_lock = reinterpret_cast<FnActorReadLock>(syms.fn_actor_read_lock);
        fn_lock(&lock_holder, actor_lock);
        locked = (lock_holder != nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (!locked) {
        return false;
    }
    uint8_t res = 0;
    const bool ok = seh_invoke_has_lootable_drop_locked(syms.fn_has_lootable_drop, loot_comp, res);
    seh_release_actor_read_lock(lock_holder);
    out_has_drop = (ok && res != 0u);
    return ok;
}

// Fallback direct-memory check when fn_has_lootable_drop is unavailable, plus raw stats for DumpNearby.
// Inspects both primary drop entries (+0x58/+0x60, stride 0x40) and LootDropSubItemData (+0x48/+0x50, stride 0x18).
bool seh_scan_loot_comp_raw(const uint8_t* loot_comp, bool& out_has_drop,
    uint8_t* out_is_rolled = nullptr, uint32_t* out_cnt58 = nullptr, uint32_t* out_cnt48 = nullptr) noexcept {
    out_has_drop = false;
    if (out_is_rolled) *out_is_rolled = 0;
    if (out_cnt58) *out_cnt58 = 0;
    if (out_cnt48) *out_cnt48 = 0;
    if (!loot_comp) {
        return false;
    }
    __try {
        const uint8_t is_rolled = loot_comp[0x6C];
        const auto* entries58 = *reinterpret_cast<const uint8_t* const*>(loot_comp + 0x58);
        const uint32_t count58 = *reinterpret_cast<const uint32_t*>(loot_comp + 0x60);
        const auto* entries48 = *reinterpret_cast<const uint8_t* const*>(loot_comp + 0x48);
        const uint32_t count48 = *reinterpret_cast<const uint32_t*>(loot_comp + 0x50);
        if (out_is_rolled) *out_is_rolled = is_rolled;
        if (out_cnt58) *out_cnt58 = count58;
        if (out_cnt48) *out_cnt48 = count48;

        uint32_t primary_flags[256] = {};
        uint32_t primary_n = 0;
        if (is_rolled != 0 && entries58 && count58 > 0 && count58 <= 256) {
            primary_n = count58;
            for (uint32_t i = 0; i < count58; ++i) {
                primary_flags[i] = *reinterpret_cast<const uint32_t*>(entries58 + static_cast<size_t>(i) * 0x40);
            }
        }
        RawDeadSubItemEntry sub_items[256] = {};
        uint32_t sub_n = 0;
        if (entries48 && count48 > 0 && count48 <= 256) {
            sub_n = count48;
            for (uint32_t i = 0; i < count48; ++i) {
                const uint8_t* ep = entries48 + static_cast<size_t>(i) * 0x18;
                sub_items[i].mode_flags = *reinterpret_cast<const uint32_t*>(ep + 0x00);
                sub_items[i].item_key = *reinterpret_cast<const uint16_t*>(ep + 0x08);
                sub_items[i].item_count = *reinterpret_cast<const int64_t*>(ep + 0x10);
            }
        }
        out_has_drop = has_raw_dead_body_drops(is_rolled, primary_flags, primary_n, sub_items, sub_n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_has_drop = false;
        return false;
    }
}

bool seh_inspect_actor_basic(const ResolvedSymbols& syms, void* actor, bool check_dead_drops,
    uint32_t& out_key, uint8_t& out_type, bool& out_is_dead,
    bool& out_has_unlooted_dead_drops, void*& out_loot_comp, void*& out_gimmick_comp,
    uint32_t& out_hier_parent_key, uint32_t& out_hier_root_key,
    uint16_t& out_char_key, bool& out_is_alive_critter,
    uint32_t* out_status_owner_key = nullptr) noexcept {
    out_key = 0;
    out_type = 0;
    out_is_dead = false;
    out_has_unlooted_dead_drops = false;
    out_loot_comp = nullptr;
    out_gimmick_comp = nullptr;
    out_hier_parent_key = 0;
    out_hier_root_key = 0;
    out_char_key = 0;
    out_is_alive_critter = false;
    if (out_status_owner_key) {
        *out_status_owner_key = 0u;
    }
    bool need_native_dead_check = false;
    __try {
        const auto* a = reinterpret_cast<const uint8_t*>(actor);
        out_key = *reinterpret_cast<const uint32_t*>(a + 0x60);
        if (out_key == 0) {
            return false;
        }

        const auto* info = *reinterpret_cast<const uint8_t* const*>(a + 0x88);
        if (!info) {
            return false;
        }
        out_type = info[1];

        const auto* comps = *reinterpret_cast<const uint8_t* const*>(a + 0x68);
        if (!comps) {
            return true;
        }

        if (out_type == kActorTypeGimmick) {
            out_gimmick_comp = *reinterpret_cast<void* const*>(comps + 0x30);
            // ClientHierarchyActorComponent at components + 0x1B8 (+0x1C parent_actor_key, +0x38 root_actor_key).
            const auto* hier_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x1B8);
            if (hier_comp) {
                out_hier_parent_key = *reinterpret_cast<const uint32_t*>(hier_comp + 0x1C);
                out_hier_root_key = *reinterpret_cast<const uint32_t*>(hier_comp + 0x38);
            }
            return true;
        }

        // Non-gimmick character/monster/animal/critter: inspect CommonStatusActorComponent at comps + 0x20.
        const auto* char_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x20);
        if (char_comp) {
            out_char_key = *reinterpret_cast<const uint16_t*>(char_comp + 0x30);
            const uint8_t is_dead = char_comp[0x293];
            out_is_dead = (is_dead != 0u);
            if (out_type == kActorTypeCritter && !out_is_dead) {
                // Verified from 0x2F8AE2C (+0x293 dead), 0x19C06ED / 0x253D435 (CommonStatusActorComponent + 0x260
                // replicated status bitmask, bit 1 = 0x02 hidden/caught pooled critter), and live caught insects
                // (ClientCharacterControlActorComponent at comps + 0x40 -> +0x98 bit 0x80000).
                const uint64_t status_flags = *reinterpret_cast<const uint64_t*>(char_comp + 0x260);
                const auto* ctrl_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x40);
                const uint32_t ctrl_flags = ctrl_comp ? *reinterpret_cast<const uint32_t*>(ctrl_comp + 0x98) : 0u;
                out_is_alive_critter = is_critter_alive_and_catchable(is_dead, status_flags, ctrl_flags);
                if (out_status_owner_key) {
                    *out_status_owner_key = *reinterpret_cast<const uint32_t*>(char_comp + 0x320);
                }
                const auto* hier_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x1B8);
                if (hier_comp) {
                    out_hier_parent_key = *reinterpret_cast<const uint32_t*>(hier_comp + 0x1C);
                    out_hier_root_key = *reinterpret_cast<const uint32_t*>(hier_comp + 0x38);
                }
            }
        }

        // Dead body & animal carcass lootability (comps + 0xC8 = ClientLootDropActorComponent).
        // Require both a dead-body-capable actor type (1,3,4,5,6,8,9) and confirmed dead state (+0x293 != 0)
        // matching ClientInteraction (0x00B6EA67) and ServerLootDropActorComponent::lootDrop (0x2FD2057).
        if (is_dead_body_actor_type(out_type)) {
            out_loot_comp = *reinterpret_cast<void* const*>(comps + 0xC8);
            if (check_dead_drops && out_is_dead && out_loot_comp) {
                need_native_dead_check = true;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }

    if (need_native_dead_check) {
        if (syms.can_check_lootable_drop()) {
            seh_check_lootable_drop_native(syms, actor, out_loot_comp, out_has_unlooted_dead_drops);
        } else {
            seh_scan_loot_comp_raw(reinterpret_cast<const uint8_t*>(out_loot_comp), out_has_unlooted_dead_drops);
        }
    }
    return true;
}

bool seh_lookup_character_push_item(const ResolvedSymbols& syms, uint16_t char_key,
    uint16_t& out_push_item_key, bool& out_is_bird, bool& out_tribe_resolved, bool& out_used_fallback) noexcept {
    out_push_item_key = 0xFFFFu;
    out_is_bird = false;
    out_tribe_resolved = false;
    out_used_fallback = false;
    __try {
        if (!syms.g_character_static_info_mgr || !syms.fn_lookup_character_static_info) {
            return false;
        }
        void* mgr = *syms.g_character_static_info_mgr;
        if (!mgr) {
            return false;
        }
        auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_character_static_info);
        const auto* info = reinterpret_cast<const uint8_t*>(lookup(mgr, char_key));
        if (!info && syms.g_default_character_static_info) {
            info = reinterpret_cast<const uint8_t*>(*syms.g_default_character_static_info);
            out_used_fallback = true;
        }
        if (!info) {
            return false;
        }
        // Verified from 0x2F8ACEC..0x2F8ACFC: CharacterStaticInfo + 0x70 holds pushToInventoryItemKey (0xFFFF = not catchable).
        out_push_item_key = *reinterpret_cast<const uint16_t*>(info + 0x70);
        // Verified on live v1.0.0.3850 across all 223 catchable critters and 383 TribeInfo rows:
        // CharacterStaticInfo + 0x74 = _tribeInfoWrapper index into TribeInfoManager (0x30-byte slots, ptr at +0x20),
        // TribeInfo + 0x15 = _isBird (10/10 catchable birds == 1, 213/213 non-bird critters == 0).
        const uint16_t tribe_idx = *reinterpret_cast<const uint16_t*>(info + 0x74);
        if (syms.g_tribe_info_mgr && tribe_idx != 0xFFFFu) {
            const auto* tribe_mgr = reinterpret_cast<const uint8_t*>(*syms.g_tribe_info_mgr);
            if (tribe_mgr) {
                const auto* arr = *reinterpret_cast<const uint8_t* const*>(tribe_mgr + 0x18);
                const uint32_t cnt = *reinterpret_cast<const uint32_t*>(tribe_mgr + 0x20);
                if (arr && tribe_idx < cnt && cnt <= 65536u) {
                    const uint8_t* entry = arr + static_cast<size_t>(tribe_idx) * 0x30u;
                    const auto* tribe_info = *reinterpret_cast<const uint8_t* const*>(entry + 0x20);
                    if (tribe_info) {
                        out_is_bird = (tribe_info[0x15] != 0u);
                        out_tribe_resolved = true;
                    }
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_push_item_key = 0xFFFFu;
        out_is_bird = false;
        out_tribe_resolved = false;
        out_used_fallback = false;
        return false;
    }
}

constexpr size_t kInspectDataEntryStride = 0x68u;
constexpr size_t kInspectDataKnowledgeOffset = 0x1Au;
constexpr uint32_t kMaxSaneInspectPages = 128u;

bool seh_item_static_has_camp_donation_currency(const uint8_t* item_static) noexcept {
    if (!item_static) {
        return false;
    }
    const auto* cur_arr = *reinterpret_cast<const uint8_t* const*>(item_static + 0x198);
    const uint32_t cur_cnt = *reinterpret_cast<const uint32_t*>(item_static + 0x1A0);
    if (!cur_arr || cur_cnt == 0u || cur_cnt > 32u) {
        return false;
    }
    for (uint32_t i = 0; i < cur_cnt; ++i) {
        const uint16_t currency_idx = *reinterpret_cast<const uint16_t*>(cur_arr + static_cast<size_t>(i) * 0x18u);
        if (is_camp_donation_currency_idx(currency_idx)) {
            return true;
        }
    }
    return false;
}

void seh_read_item_random_box_uses(const ResolvedSymbols& syms, const uint8_t* item_static,
    uint32_t& out_single_idx, uint32_t& out_all_idx) noexcept {
    out_single_idx = kInvalidItemUseIdx;
    out_all_idx = kInvalidItemUseIdx;
    if (!item_static || !syms.g_item_use_info_mgr || !syms.fn_lookup_item_use_info) {
        return;
    }
    void* uim = *syms.g_item_use_info_mgr;
    if (!uim) {
        return;
    }
    const auto* use_hdr = *reinterpret_cast<const uint8_t* const*>(item_static + 0x108);
    if (!use_hdr) {
        return;
    }
    const auto* use_arr = *reinterpret_cast<const uint32_t* const*>(use_hdr + 0x00);
    const uint32_t use_cnt = *reinterpret_cast<const uint32_t*>(use_hdr + 0x08);
    if (!use_arr || use_cnt == 0u || use_cnt > 32u) {
        return;
    }
    auto lookup_use = reinterpret_cast<FnLookupByU32>(syms.fn_lookup_item_use_info);
    for (uint32_t i = 0; i < use_cnt; ++i) {
        const uint32_t uidx = use_arr[i];
        const auto* uinfo = reinterpret_cast<const uint8_t*>(lookup_use(uim, uidx));
        if (!uinfo) {
            continue;
        }
        const auto* udata = *reinterpret_cast<const uint8_t* const*>(uinfo + 0x10);
        if (!udata || udata[0x18] != kItemUseDataTypeRandomBox) {
            continue;
        }
        if (udata[0x40] != 0u) {
            if (out_all_idx == kInvalidItemUseIdx) {
                out_all_idx = uidx;
            }
        } else {
            if (out_single_idx == kInvalidItemUseIdx) {
                out_single_idx = uidx;
            }
        }
    }
}

bool seh_lookup_item_static(const ResolvedSymbols& syms, uint16_t item_key,
    uint8_t& out_rarity, uint8_t& out_item_type, uint16_t& out_category_idx,
    uint16_t* out_knowledge_idxs, uint8_t max_knowledge_idxs, uint8_t& out_knowledge_count,
    bool& out_knowledge_overflow, bool& out_is_housing_only, bool& out_is_furniture,
    bool& out_unsellable, bool& out_has_sell_currency, bool& out_is_camp_donatable,
    uint32_t& out_rb_single_idx, uint32_t& out_rb_all_idx, bool& out_used_fallback) noexcept {
    out_rarity = kMinRarityAll;
    out_item_type = 0xFFu;
    out_category_idx = 0xFFFFu;
    out_knowledge_count = 0;
    out_knowledge_overflow = false;
    out_is_housing_only = false;
    out_is_furniture = false;
    out_unsellable = true;
    out_has_sell_currency = false;
    out_is_camp_donatable = false;
    out_rb_single_idx = kInvalidItemUseIdx;
    out_rb_all_idx = kInvalidItemUseIdx;
    out_used_fallback = false;
    __try {
        if (!syms.g_item_static_info_mgr || !syms.fn_lookup_item_static_info || item_key == 0xFFFFu) {
            return false;
        }
        void* mgr = *syms.g_item_static_info_mgr;
        if (!mgr) {
            return false;
        }
        auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
        const auto* info = reinterpret_cast<const uint8_t*>(lookup(mgr, item_key));
        if (!info && syms.g_default_item_static_info) {
            info = reinterpret_cast<const uint8_t*>(*syms.g_default_item_static_info);
            out_used_fallback = true;
        }
        if (!info) {
            return false;
        }
        // Verified across all 8,379 ItemStaticInfo entries, store_can_sell (0x297A1F0), and live _inspectDataList
        // (258/258 multi-page entries match stride 0x68, 453/453 Recipes and 90/102 Books carry knowledge at +0x1A):
        //   +0x1F = _isHousingOnly (510 housing-only items)
        //   +0x22 = unsellable flag (non-zero blocks merchant selling)
        //   +0x38 = eItemType (0..104)
        //   +0x3A = itemGrade (0..5)
        //   +0x52 = _gimmickInfo (uint16_t gimmick_key; GimmickStaticInfo + 0x2EC != 0xFFFF marks all 1,186 placeable furniture items)
        //   +0x5A = _categoryInfo (194=Ores/Stone/Wood, 197=Herbs/Plants/Crops)
        //   +0x5E = _knowledgeInfo (uint16_t knowledge_idx, 0xFFFF = none; item-discovery knowledge)
        //   +0x1A0 = sell currency list count (> 0 when item has a vendor currency)
        //   +0x1D0 = _inspectDataList header ptr ({ ptr data (+0x00), uint32_t count (+0x08) }, stride 0x68, +0x1A = knowledge_idx)
        const uint8_t grade = info[0x3A];
        out_rarity = (grade <= kMaxRarityValue) ? grade : kMaxRarityValue;
        out_item_type = info[0x38];
        out_category_idx = *reinterpret_cast<const uint16_t*>(info + 0x5A);
        const uint16_t direct_kn_idx = *reinterpret_cast<const uint16_t*>(info + 0x5E);
        append_unique_knowledge_index(direct_kn_idx, out_knowledge_idxs, out_knowledge_count,
            max_knowledge_idxs, out_knowledge_overflow);
        const auto* inspect_hdr = *reinterpret_cast<const uint8_t* const*>(info + 0x1D0);
        if (inspect_hdr) {
            const auto* inspect_arr = *reinterpret_cast<const uint8_t* const*>(inspect_hdr + 0x00);
            const uint32_t inspect_cnt = *reinterpret_cast<const uint32_t*>(inspect_hdr + 0x08);
            if (inspect_cnt > kMaxSaneInspectPages || (inspect_cnt > 0u && !inspect_arr)) {
                out_knowledge_overflow = true;
            } else {
                for (uint32_t page = 0; page < inspect_cnt; ++page) {
                    const uint16_t page_kn_idx = *reinterpret_cast<const uint16_t*>(
                        inspect_arr + static_cast<size_t>(page) * kInspectDataEntryStride + kInspectDataKnowledgeOffset);
                    append_unique_knowledge_index(page_kn_idx, out_knowledge_idxs, out_knowledge_count,
                        max_knowledge_idxs, out_knowledge_overflow);
                }
            }
        }
        out_is_housing_only = (info[0x1F] != 0u);
        uint16_t hobj_idx = 0xFFFFu;
        const uint16_t item_gkey = *reinterpret_cast<const uint16_t*>(info + 0x52);
        if (!out_is_housing_only && item_gkey != 0xFFFFu &&
            syms.g_gimmick_static_info_mgr && syms.fn_lookup_gimmick_static_info) {
            void* gmgr = *syms.g_gimmick_static_info_mgr;
            if (gmgr) {
                auto glookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_gimmick_static_info);
                const auto* ginfo = reinterpret_cast<const uint8_t*>(glookup(gmgr, item_gkey));
                if (ginfo) {
                    hobj_idx = *reinterpret_cast<const uint16_t*>(ginfo + 0x2EC);
                }
            }
        }
        out_is_furniture = is_furniture_item(out_is_housing_only, hobj_idx);
        out_unsellable = (info[0x22] != 0);
        const uint32_t currency_count = *reinterpret_cast<const uint32_t*>(info + 0x1A0);
        out_has_sell_currency = (currency_count > 0 && currency_count <= 32);
        out_is_camp_donatable = seh_item_static_has_camp_donation_currency(info);
        seh_read_item_random_box_uses(syms, info, out_rb_single_idx, out_rb_all_idx);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_rarity = kMinRarityAll;
        out_item_type = 0xFFu;
        out_category_idx = 0xFFFFu;
        out_knowledge_count = 0;
        out_knowledge_overflow = true;
        out_is_housing_only = false;
        out_is_furniture = false;
        out_unsellable = true;
        out_has_sell_currency = false;
        out_is_camp_donatable = false;
        out_rb_single_idx = kInvalidItemUseIdx;
        out_rb_all_idx = kInvalidItemUseIdx;
        out_used_fallback = false;
        return false;
    }
}

constexpr size_t kKnowledgeStateEntryStride = 0x18u;
constexpr uint32_t kMaxSaneKnowledgeCount = 200000u;

// Verified at 0x245157E (CommonKnowledgeActorComponent, shared by client and server at actor->comps[+0x150]).
bool seh_read_knowledge_state_array(const void* player_actor,
    const uint8_t*& out_arr, uint32_t& out_cnt) noexcept {
    out_arr = nullptr;
    out_cnt = 0;
    __try {
        if (!player_actor) {
            return false;
        }
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(
            reinterpret_cast<const uint8_t*>(player_actor) + 0x68);
        if (!comps) {
            return false;
        }
        const auto* kn_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x150);
        if (!kn_comp) {
            return false;
        }
        const auto* arr = *reinterpret_cast<const uint8_t* const*>(kn_comp + 0x18);
        const uint32_t cnt = *reinterpret_cast<const uint32_t*>(kn_comp + 0x20);
        if (!arr || cnt == 0u || cnt > kMaxSaneKnowledgeCount) {
            return false;
        }
        out_arr = arr;
        out_cnt = cnt;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_arr = nullptr;
        out_cnt = 0;
        return false;
    }
}

bool seh_is_knowledge_idx_learned(const uint8_t* kn_arr, uint32_t kn_cnt, uint16_t kn_idx) noexcept {
    if (!kn_arr || kn_idx == 0xFFFFu || kn_idx >= kn_cnt) {
        return false;
    }
    __try {
        const int32_t level = *reinterpret_cast<const int32_t*>(
            kn_arr + static_cast<size_t>(kn_idx) * kKnowledgeStateEntryStride);
        return level >= 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_inspect_gimmick_dynamic(const ResolvedSymbols& syms, void* gimmick_comp,
    uint32_t hier_parent_key, uint32_t hier_root_key, uint32_t self_actor_key, RawGimmickDynamic& out) noexcept {
    out = RawGimmickDynamic{};
    __try {
        if (!gimmick_comp) {
            return false;
        }
        const auto* gc = reinterpret_cast<const uint8_t*>(gimmick_comp);
        const uint8_t flags = gc[0x2BD];
        const uint32_t holder_key = *reinterpret_cast<const uint32_t*>(gc + 0x2B8);
        const uint32_t owner_key = *reinterpret_cast<const uint32_t*>(gc + 0x208);
        const uint8_t own60 = gc[0x60];
        const uint8_t own61 = gc[0x61];
        const uint8_t eff_own = (own61 == kOwnershipInherit) ? own60 : own61;
        const uint8_t steal_locked = gc[0x401];

        out.flags = flags;
        out.holder_actor_key = holder_key;
        out.owner_actor_key = owner_key;
        out.hier_parent_key = hier_parent_key;
        out.hier_root_key = hier_root_key;
        out.gimmick_key = *reinterpret_cast<const uint16_t*>(gc + 0x48);
        out.ownership_state = eff_own;
        // Only Wild (2) and Discard (3) are unowned; Possesion (0) and Shop (1) belong to NPCs/shops (stealing).
        out.is_owned_by_others = !is_unowned_gimmick(eff_own);
        // Direct ground item stored on GimmickActorComponent + 0xC0.
        const auto* item_data = *reinterpret_cast<const uint8_t* const*>(gc + 0xC0);
        const void* empty_item = syms.g_empty_item_data ? *syms.g_empty_item_data : nullptr;
        bool is_ammo_direct_item = false;
        if (item_data && item_data != empty_item) {
            const uint16_t item_key = *reinterpret_cast<const uint16_t*>(item_data + 8);
            const int64_t item_count = *reinterpret_cast<const int64_t*>(item_data + 0x10);
            if (item_key != 0xFFFF && item_count > 0) {
                out.has_direct_item = true;
                out.direct_item_key = item_key;
                if (holder_key == self_actor_key && hier_parent_key == 0u &&
                    hier_root_key != 0u && hier_root_key != self_actor_key &&
                    syms.g_item_static_info_mgr && syms.fn_lookup_item_static_info) {
                    void* item_mgr = *syms.g_item_static_info_mgr;
                    if (item_mgr) {
                        auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
                        const auto* item_info = reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, item_key));
                        if (item_info && item_info[0x38] == kItemTypeAmmo) {
                            is_ammo_direct_item = true;
                        }
                    }
                }
            }
        }
        // Skip gimmicks held by or attached to the player (holder == self or hier_parent/root == self)
        // or NPC-held props (holder != 0 && hier_parent != 0), while allowing free resource drops spawned by
        // chopped trees/logs (firewood_*, Collect_Wood_Branch_*), mined ore veins (ore_*_01), and detached fired
        // arrows (eItemType == 0x00) where +0x2B8 points to the parent gimmick or shooter and hier_parent (+0x1C) is 0.
        out.is_attached_to_player = is_gimmick_attached_to_actor(
            holder_key, owner_key, hier_parent_key, hier_root_key, self_actor_key, is_ammo_direct_item);
        out.active = !out.is_attached_to_player &&
                     (steal_locked == 0) &&
                     ((flags & kGimmickFlagActive) != 0) &&
                     ((flags & kGimmickFlagBlockedMask) == 0);
        if (!out.active) {
            out.has_direct_item = false;
            out.direct_item_key = 0xFFFFu;
            return true;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawGimmickDynamic{};
        return false;
    }
}

bool seh_lookup_gimmick_static(const ResolvedSymbols& syms, uint16_t gimmick_key, RawGimmickStatic& out) noexcept {
    out = RawGimmickStatic{};
    __try {
        if (!syms.g_gimmick_static_info_mgr || !syms.fn_lookup_gimmick_static_info) {
            return false;
        }
        void* mgr = *syms.g_gimmick_static_info_mgr;
        if (!mgr) {
            return false;
        }
        auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_gimmick_static_info);
        void* info = lookup(mgr, gimmick_key);
        if (!info && syms.g_default_gimmick_static_info) {
            info = *syms.g_default_gimmick_static_info;
            out.used_fallback = true;
        }
        if (!info) {
            return false;
        }

        const auto* info_bytes = reinterpret_cast<const uint8_t*>(info);
        const uint16_t hobj_idx = *reinterpret_cast<const uint16_t*>(info_bytes + 0x2EC);
        out.is_housing_gimmick = (hobj_idx != 0xFFFFu);

        const RawArrayHeader* arr1 = nullptr;
        const RawArrayHeader* arr2 = nullptr;
        if (syms.fn_gimmick_get_drop_list1) {
            auto get1 = reinterpret_cast<FnGetArrayPtr>(syms.fn_gimmick_get_drop_list1);
            arr1 = reinterpret_cast<const RawArrayHeader*>(get1(info));
            if (arr1 && arr1->data && arr1->count > 0 && arr1->count <= kMaxDropArrayCount) {
                out.has_gather_drops = true;
            }
        }
        if (syms.fn_gimmick_get_drop_list2) {
            auto get2 = reinterpret_cast<FnGetArrayPtr>(syms.fn_gimmick_get_drop_list2);
            arr2 = reinterpret_cast<const RawArrayHeader*>(get2(info));
            if (!out.has_gather_drops && arr2 && arr2->data && arr2->count > 0 && arr2->count <= kMaxDropArrayCount) {
                out.has_gather_drops = true;
            }
        }

        // Inspect interaction list on GimmickStaticInfo for PickUpItem (11) vs StealItem (8).
        bool zero_interactions_verified = false;
        if (syms.can_verify_steal()) {
            auto get_inter = reinterpret_cast<FnGetArrayPtr>(syms.fn_gimmick_get_interactions);
            const auto* inter_arr = reinterpret_cast<const RawArrayHeader*>(get_inter(info));
            void* inter_mgr = *syms.g_interaction_info_mgr;
            if (inter_arr && inter_mgr) {
                if (inter_arr->count == 0) {
                    out.steal_check_completed = true;
                    zero_interactions_verified = true;
                } else if (inter_arr->data && inter_arr->count <= kMaxInteractionArrayCount) {
                    auto lookup_inter = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_interaction_info);
                    const auto* ptrs = reinterpret_cast<const uint8_t* const*>(inter_arr->data);
                    bool all_resolved = true;
                    for (uint32_t i = 0; i < inter_arr->count; ++i) {
                        if (!ptrs[i]) {
                            continue;
                        }
                        const uint16_t inter_key = *reinterpret_cast<const uint16_t*>(ptrs[i]);
                        const auto* inter_info = reinterpret_cast<const uint8_t*>(lookup_inter(inter_mgr, inter_key));
                        if (!inter_info && syms.g_default_interaction_info) {
                            inter_info = reinterpret_cast<const uint8_t*>(*syms.g_default_interaction_info);
                        }
                        if (!inter_info) {
                            all_resolved = false;
                            continue;
                        }
                        const uint8_t inter_type = inter_info[0x1A];
                        if (inter_type == kInteractionTypeStealItem) {
                            out.has_steal_interaction = true;
                        }
                        if (is_pickup_or_collect_interaction(
                                inter_info[0x09], inter_info[0x0B], inter_info[0x0D], inter_info[0x12], inter_type)) {
                            out.has_pickup_interaction = true;
                        }
                        if (is_thief_pickup_or_collect_interaction(
                                inter_info[0x09], inter_info[0x0B], inter_info[0x0D], inter_info[0x12], inter_type)) {
                            out.has_thief_pickup_interaction = true;
                        }
                    }
                    out.steal_check_completed = all_resolved;
                }
            }
        }
        // Standing trees (gimmick_tree_*), breakable barrels (Gimmick_Catch), treasure chests (Chest_Open),
        // docking targets, and puzzle props expose drop lists without a Gimmick_PickUp / Gimmick_Collect
        // interaction. Fail closed on all non-pickupable gimmicks except verified opt-in unmined ore veins:
        //   - zero interactions verified (inter_arr->count == 0)
        //   - non-housing (hobj_idx == 0xFFFF)
        //   - prefab path (GimmickStaticInfo + 0x18 -> {ptr, len}) matches /object/cd_gimmick/00_common/collect/mine/gimmick_mine_*_place_*
        //   - arr1 empty and arr2 non-empty where EVERY drop2 entry is an item (elem[0x78]==0) with
        //     eItemType == 0x1F (Material), _categoryInfo == 194 (Ores & Wood), and _isHousingOnly == 0.
        // Verified across all 15,596 GimmickStaticInfo rows: matches only the 38 placed unmined ore veins
        // and 0 plain breakable/quest rocks (gimmick_mine_stone_01, gimmick_collect_her_rock_b_*), docking targets, attached veins, chests, barrels, or standing trees.
        // Inspect prefab path for drop-pouch/coin gimmicks (used by LootDroppedItemsOnly).
        if (!out.is_housing_gimmick) {
            std::string_view prefab_sv{};
            const auto* prefab_hdr = *reinterpret_cast<const uint8_t* const*>(info_bytes + 0x18);
            if (prefab_hdr) {
                const char* sp = *reinterpret_cast<const char* const*>(prefab_hdr + 0x00);
                const uint32_t slen = *reinterpret_cast<const uint32_t*>(prefab_hdr + 0x08);
                if (sp && slen > 0u && slen <= 256u) {
                    prefab_sv = std::string_view(sp, slen);
                }
            }
            out.is_drop_pouch_gimmick = is_dropped_gimmick_prefab_or_key(prefab_sv, gimmick_key);
        }

        if (!out.has_pickup_interaction) {
            bool matched_unmined_ore_vein = false;
            if (zero_interactions_verified && !out.is_housing_gimmick &&
                (!arr1 || arr1->count == 0u) &&
                arr2 && arr2->data && arr2->count > 0u && arr2->count <= kMaxDropArrayCount &&
                syms.g_item_static_info_mgr && syms.fn_lookup_item_static_info) {
                const auto* prefab_hdr = *reinterpret_cast<const uint8_t* const*>(info_bytes + 0x18);
                if (prefab_hdr) {
                    const char* sp = *reinterpret_cast<const char* const*>(prefab_hdr + 0x00);
                    const uint32_t slen = *reinterpret_cast<const uint32_t*>(prefab_hdr + 0x08);
                    if (sp && slen > 0u && slen <= 256u &&
                        is_unmined_ore_vein_prefab_path(std::string_view(sp, slen))) {
                        void* item_mgr = *syms.g_item_static_info_mgr;
                        auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
                        if (item_mgr) {
                            const auto* d2_ptrs = reinterpret_cast<const uint8_t* const*>(arr2->data);
                            bool all_pure_ore_materials = true;
                            uint32_t verified_ore_items = 0u;
                            for (uint32_t i = 0; i < arr2->count; ++i) {
                                const uint8_t* elem = d2_ptrs[i];
                                if (!elem) {
                                    // Unmined ore veins use sparse 3-slot drop2 arrays (e.g. [item, nullptr, item]).
                                    continue;
                                }
                                if (elem[0x78] != 0u) {
                                    all_pure_ore_materials = false;
                                    break;
                                }
                                const uint16_t item_idx = *reinterpret_cast<const uint16_t*>(elem + 0x50);
                                if (item_idx == 0xFFFFu) {
                                    all_pure_ore_materials = false;
                                    break;
                                }
                                const auto* iinfo = reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, item_idx));
                                if (!iinfo || iinfo[0x1F] != 0u || iinfo[0x38] != kItemTypeMaterial ||
                                    *reinterpret_cast<const uint16_t*>(iinfo + 0x5A) != kItemCategoryOresAndWood) {
                                    all_pure_ore_materials = false;
                                    break;
                                }
                                ++verified_ore_items;
                            }
                            matched_unmined_ore_vein = all_pure_ore_materials && (verified_ore_items > 0u);
                        }
                    }
                }
            }
            if (matched_unmined_ore_vein) {
                out.is_unmined_ore_vein = true;
                out.has_gather_drops = true;
                out.gather_sub_kind = GatherableSubKind::OreOrWood;
                out.has_known_gather_sub_kind = true;
            } else {
                out.has_gather_drops = false;
            }
        }

        // Classify pickupable gatherables once per gimmick_key using drop2 (DropInfoData +0x78==0, +0x50=item_idx)
        // and drop1 (DropSetInfoManager) -> ItemStaticInfo (+0x1F _isHousingOnly, +0x5A _categoryInfo).
        if (out.is_housing_gimmick) {
            out.gather_sub_kind = GatherableSubKind::Furniture;
            out.has_known_gather_sub_kind = true;
        } else if (out.has_gather_drops && syms.g_item_static_info_mgr && syms.fn_lookup_item_static_info) {
            void* item_mgr = *syms.g_item_static_info_mgr;
            auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
            if (item_mgr) {
                auto merge_sub_kind = [&](uint16_t item_idx) {
                    if (item_idx == 0xFFFFu) return;
                    const auto* iinfo = reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, item_idx));
                    if (!iinfo) return;
                    const bool ih = (iinfo[0x1F] != 0u);
                    uint16_t drop_hobj_idx = 0xFFFFu;
                    if (!ih) {
                        const uint16_t drop_gkey = *reinterpret_cast<const uint16_t*>(iinfo + 0x52);
                        if (drop_gkey != 0xFFFFu) {
                            const auto* dginfo = reinterpret_cast<const uint8_t*>(lookup(mgr, drop_gkey));
                            if (dginfo) {
                                drop_hobj_idx = *reinterpret_cast<const uint16_t*>(dginfo + 0x2EC);
                            }
                        }
                    }
                    const uint16_t icat = *reinterpret_cast<const uint16_t*>(iinfo + 0x5A);
                    const GatherableSubKind sub =
                        classify_gatherable_item_category(icat, item_idx, is_furniture_item(ih, drop_hobj_idx));
                    if (!out.has_known_gather_sub_kind) {
                        out.gather_sub_kind = sub;
                        out.has_known_gather_sub_kind = true;
                    } else if (sub == GatherableSubKind::Furniture) {
                        out.gather_sub_kind = GatherableSubKind::Furniture;
                    } else if (out.gather_sub_kind != GatherableSubKind::Furniture &&
                               sub == GatherableSubKind::Herb) {
                        out.gather_sub_kind = GatherableSubKind::Herb;
                    } else if (out.gather_sub_kind == GatherableSubKind::Other &&
                               sub == GatherableSubKind::OreOrWood) {
                        out.gather_sub_kind = GatherableSubKind::OreOrWood;
                    }
                };
                if (arr2 && arr2->data && arr2->count > 0 && arr2->count <= kMaxDropArrayCount) {
                    const auto* d2_ptrs = reinterpret_cast<const uint8_t* const*>(arr2->data);
                    const uint32_t d2_lim = (arr2->count < 16u) ? arr2->count : 16u;
                    for (uint32_t i = 0; i < d2_lim; ++i) {
                        const uint8_t* elem = d2_ptrs[i];
                        if (elem && elem[0x78] == 0u) {
                            merge_sub_kind(*reinterpret_cast<const uint16_t*>(elem + 0x50));
                        }
                    }
                }
                if (out.gather_sub_kind != GatherableSubKind::Furniture && arr1 && arr1->data && arr1->count > 0 &&
                    arr1->count <= kMaxDropArrayCount && syms.g_dropset_static_info_mgr) {
                    const auto* ds_mgr = reinterpret_cast<const uint8_t*>(*syms.g_dropset_static_info_mgr);
                    if (ds_mgr) {
                        const auto* ds_arr = *reinterpret_cast<const uint8_t* const*>(ds_mgr + 0x18);
                        const uint32_t ds_cnt = *reinterpret_cast<const uint32_t*>(ds_mgr + 0x20);
                        if (ds_arr && ds_cnt > 0 && ds_cnt <= 65536u) {
                            const auto* d1_ptrs = reinterpret_cast<const uint8_t* const*>(arr1->data);
                            const uint32_t d1_lim = (arr1->count < 8u) ? arr1->count : 8u;
                            for (uint32_t i = 0; i < d1_lim; ++i) {
                                if (!d1_ptrs[i]) continue;
                                const uint16_t ds_idx = *reinterpret_cast<const uint16_t*>(d1_ptrs[i]);
                                if (ds_idx >= ds_cnt) continue;
                                const auto* dip = *reinterpret_cast<const uint8_t* const*>(
                                    ds_arr + static_cast<size_t>(ds_idx) * 0x30u + 0x20u);
                                if (!dip) continue;
                                const auto* elems = *reinterpret_cast<const uint8_t* const* const*>(dip + 0x18);
                                const uint32_t ecnt = *reinterpret_cast<const uint32_t*>(dip + 0x20);
                                if (!elems || ecnt == 0 || ecnt > 64u) continue;
                                const uint32_t elim = (ecnt < 16u) ? ecnt : 16u;
                                for (uint32_t j = 0; j < elim; ++j) {
                                    const uint8_t* elem = elems[j];
                                    if (elem && elem[0x78] == 0u) {
                                        merge_sub_kind(*reinterpret_cast<const uint16_t*>(elem + 0x50));
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        out.resolved = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = RawGimmickStatic{};
        return false;
    }
}

bool seh_dispatch_dead_body_loot(const ResolvedSymbols& syms, void* self_player_actor, uint32_t target_actor_key) noexcept {
    __try {
        if (!syms.fn_send_dead_body_loot || !self_player_actor || target_actor_key == 0) {
            return false;
        }
        auto fn = reinterpret_cast<FnSendDeadBodyLoot>(syms.fn_send_dead_body_loot);
        // Must pass (0, 0) matching standard server callers (0x2F8AF2B / 0x3088159):
        // flag2=1 forces TrocTrUseRandomBoxAck (0x0B9E) which crashes UIGamePlayControl_Root_FullScreenGuide
        // at 0x421EA30 on normal corpses whose characterStaticInfo+0x70 randomBoxItemKey is 0xFFFF.
        const uint8_t flag1 = 0;
        const uint8_t flag2 = 0;
        fn(self_player_actor, 0, &target_actor_key, &flag1, &flag2);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void seh_invoke_server_loot_on_actor(const ResolvedSymbols& syms, void* target_actor, void* self_player,
    uint8_t payload_flags, uint32_t verified_parent_290, uint32_t& out_need_verify_parent_290,
    ServerLootOutcome& out) noexcept {
    out_need_verify_parent_290 = 0u;
    __try {
        const auto* actor_bytes = reinterpret_cast<const uint8_t*>(target_actor);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(actor_bytes + 0x68);
        if (!comps) {
            return;
        }
        // Oversized 16-byte zeroed error buffer guards against any callee writing more than 4 bytes.
        uint64_t err_buf[2] = {0, 0};
        auto* err_ptr = reinterpret_cast<uint32_t*>(&err_buf[0]);
        if (out.kind == LootActionKind::DeadBody) {
            const auto* actor_info = *reinterpret_cast<const uint8_t* const*>(actor_bytes + 0x88);
            const auto* status_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x20);
            void* loot_comp = *reinterpret_cast<void* const*>(comps + 0xC8);
            if (!actor_info || !is_dead_body_actor_type(actor_info[1]) ||
                !status_comp || status_comp[0x293] == 0u) {
                out.executed = false;
                out.error_code = 0xE0000015u;
                return;
            }
            if (loot_comp && syms.fn_server_loot_dead_body) {
                // Server-side defense in depth (matching 0x03090983): verify the dead body/carcass
                // still has lootable drops before calling lootDrop (0x2FD2010), which returns err=0 even when empty.
                bool srv_has_drop = false;
                if (syms.can_check_lootable_drop()) {
                    if (!seh_check_lootable_drop_native(syms, target_actor, loot_comp, srv_has_drop) || !srv_has_drop) {
                        out.executed = false;
                        out.error_code = 0xE0000014u;
                        return;
                    }
                } else {
                    if (!seh_scan_loot_comp_raw(reinterpret_cast<const uint8_t*>(loot_comp), srv_has_drop) || !srv_has_drop) {
                        out.executed = false;
                        out.error_code = 0xE0000014u;
                        return;
                    }
                }
                // Must pass flag1=0, flag2=0 matching standard server loot callers (0x2F8AF2B / 0x3088159):
                // flag1=0 sends the normal loot-drop-remove ACK (0x2E22BD0);
                // flag2=0 skips TrocTrUseRandomBoxAck (0x2FD242F) so normal bodies never hit the 0x421EA30 UI crash.
                auto fn_loot = reinterpret_cast<FnServerLootDeadBody>(syms.fn_server_loot_dead_body);
                fn_loot(loot_comp, err_ptr, self_player, 0, 0);
                out.executed = true;
                out.error_code = *err_ptr;
            }
        } else if (out.kind == LootActionKind::GroundItem || out.kind == LootActionKind::Gatherable) {
            const auto* actor_info = *reinterpret_cast<const uint8_t* const*>(actor_bytes + 0x88);
            if (!actor_info || actor_info[1] != kActorTypeGimmick) {
                out.executed = false;
                out.error_code = 0xE0000018u;
                return;
            }
            void* gimmick_comp = *reinterpret_cast<void* const*>(comps + 0x30);
            if (gimmick_comp && syms.fn_server_gimmick_pickup) {
                // Server-side defense in depth: refuse to call pickUpItem on any gimmick attached to a parent
                // sub-core (ServerGimmickActorComponent + 0x310 verified in v1.0.0.3999 at 0x2EFF935), held by self_player
                // (CommonGimmickActorComponent + 0x2B8), or hierarchy-attached (ServerHierarchyActorComponent
                // at comps + 0x1B8, size 0x38 verified at 0x2EB6F83 and pool stride 0x38 at 0x2F7D3B9, so only
                // +0x1C exists on the server side), while allowing free spawned world drops (Timber, Branches,
                // mined Ore chunks) whose +0x2B8 points to a despawned or Gimmick parent with +0x310==0 and +0x1C==0.
                const auto* sgc = reinterpret_cast<const uint8_t*>(gimmick_comp);
                const uint32_t server_parent_290 = *reinterpret_cast<const uint32_t*>(sgc + 0x2B8);
                const uint32_t server_attach_2cc = *reinterpret_cast<const uint32_t*>(sgc + 0x310);
                const uint32_t self_key = self_player
                    ? *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(self_player) + 0x60)
                    : 0u;
                if (self_key == 0u) {
                    out.executed = false;
                    out.error_code = 0xE0000010u;
                    return;
                }
                uint32_t srv_hier_parent = 0;
                const auto* srv_hier = *reinterpret_cast<const uint8_t* const*>(comps + 0x1B8);
                if (srv_hier) {
                    srv_hier_parent = *reinterpret_cast<const uint32_t*>(srv_hier + 0x1C);
                }
                const bool allow_steal = (payload_flags & kServerLootFlagAllowStealing) != 0u;
                const uint8_t effective_ownership = sgc[0x61] == kOwnershipInherit ? sgc[0x60] : sgc[0x61];
                if (!allow_steal && !is_unowned_gimmick(effective_ownership)) {
                    out.executed = false;
                    out.error_code = 0xE0000018u;
                    return;
                }
                // Server-side defense in depth against Abyss Floating Cores, Tokamak/Troll Lake puzzle parts,
                // housing benches, wagon docking parts, and live battle bombs:
                // 1) Inspect direct item at sgc + 0xC0 and block internal gimmick-attach direct items (eItemType == 0x66).
                const auto* srv_item_data = *reinterpret_cast<const uint8_t* const*>(sgc + 0xC0);
                const void* empty_item = syms.g_empty_item_data ? *syms.g_empty_item_data : nullptr;
                bool has_direct_item = false;
                uint8_t live_item_type = 0xFFu;
                if (srv_item_data && srv_item_data != empty_item) {
                    const uint16_t live_item_key = *reinterpret_cast<const uint16_t*>(srv_item_data + 0x08);
                    const int64_t live_item_count = *reinterpret_cast<const int64_t*>(srv_item_data + 0x10);
                    if (live_item_key != 0xFFFFu && live_item_count > 0) {
                        // Fail closed: without a resolved ItemStaticInfo table the item type cannot be verified.
                        if (!syms.can_filter_rarity()) {
                            out.executed = false;
                            out.error_code = 0xE0000017u;
                            return;
                        }
                        void* item_mgr = *syms.g_item_static_info_mgr;
                        auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
                        const auto* item_info = item_mgr
                            ? reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, live_item_key))
                            : nullptr;
                        if (!item_info || is_non_lootable_internal_item_type(item_info[0x38])) {
                            out.executed = false;
                            out.error_code = 0xE0000017u;
                            return;
                        }
                        live_item_type = item_info[0x38];
                        has_direct_item = true;
                    }
                }
                if (out.kind == LootActionKind::GroundItem && !has_direct_item) {
                    out.executed = false;
                    out.error_code = 0xE0000017u;
                    return;
                }
                // Fired arrows stuck in the ground (eItemType == 0x00, +0x310 == 0, srv_hier+0x1C == 0) retain
                // their shooter's actor key in +0x2B8 even while the shooter is still alive or is self_player.
                const bool is_detached_ammo =
                    (out.kind == LootActionKind::GroundItem && has_direct_item && live_item_type == kItemTypeAmmo);
                if (is_server_gimmick_attached_to_actor(
                        server_parent_290, server_attach_2cc, srv_hier_parent, self_key, is_detached_ammo)) {
                    out.executed = false;
                    out.error_code = 0xE0000010u;
                    return;
                }
                // 2) Re-verify live GimmickStaticInfo (sgc + 0x48, verified in pickUpItem) exposes a real
                //    non-thief pickup/collect interaction. Ground items may alternatively use StealItem or a
                //    thief-flagged pickup variant only when AllowStealing=1. Gatherables always require
                //    verified gather drops, which seh_lookup_gimmick_static only keeps with a non-thief
                //    pickup/collect interaction, matching classify_candidate on the client.
                const uint16_t live_gimmick_key = *reinterpret_cast<const uint16_t*>(sgc + 0x48);
                const bool allow_unmined_ore = (payload_flags & kServerLootFlagAllowUnminedOreVein) != 0u;
                RawGimmickStatic srv_static{};
                bool interaction_ok = false;
                if (seh_lookup_gimmick_static(syms, live_gimmick_key, srv_static) &&
                    srv_static.resolved && !srv_static.used_fallback &&
                    (allow_steal || (srv_static.steal_check_completed && !srv_static.has_steal_interaction))) {
                    if (out.kind == LootActionKind::Gatherable) {
                        interaction_ok = srv_static.has_gather_drops &&
                            (srv_static.has_pickup_interaction ||
                             (allow_unmined_ore && srv_static.is_unmined_ore_vein &&
                              !has_direct_item && server_parent_290 == 0u));
                    } else {
                        interaction_ok = is_gimmick_pickup_interaction_allowed(srv_static.has_pickup_interaction,
                            srv_static.has_steal_interaction || srv_static.has_thief_pickup_interaction, allow_steal);
                    }
                }
                if (!interaction_ok) {
                    out.executed = false;
                    out.error_code = 0xE0000018u;
                    return;
                }
                // If +0x2B8 is non-zero and not yet verified against ServerActorManager, ask caller to release
                // this target ref first, verify the source actor, and retry with all target checks repeated.
                // Detached fired ammo (eItemType == 0x00, +0x310 == 0, srv_hier+0x1C == 0) is exempt because
                // arrows stuck in the ground retain their living shooter's actor key in +0x2B8.
                if (server_parent_290 != 0u && server_parent_290 != verified_parent_290 && !is_detached_ammo) {
                    out_need_verify_parent_290 = server_parent_290;
                    return;
                }
                // mode=0 invokes ServerGimmickActorComponent::pickUpItem direct pickup (0x2EE4220),
                // matching ServerPickUpItemInteractionProcessor at 0x2F81E8E.
                auto fn_pickup = reinterpret_cast<FnServerGimmickPickUp>(syms.fn_server_gimmick_pickup);
                fn_pickup(gimmick_comp, err_ptr, self_player, 0, 0);
                out.executed = true;
                out.error_code = *err_ptr;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.executed = false;
        out.error_code = 0xE0000002u;
    }
}

void seh_invoke_server_catch_critter(const ResolvedSymbols& syms, const void* raw_ctx, void* self_player,
    uint32_t target_actor_key, ServerLootOutcome& out) noexcept {
    __try {
        void* timer_handler = g_push_char_timer_handler.load(std::memory_order_acquire);
        const uintptr_t timer_fn_va = g_push_char_timer_fn.load(std::memory_order_acquire);
        if (!timer_handler || !timer_fn_va || !self_player || target_actor_key == 0 ||
            !is_in_range(timer_fn_va, syms.code_base, syms.code_size)) {
            return;
        }
        const auto* player_bytes = reinterpret_cast<const uint8_t*>(self_player);
        const auto* info = *reinterpret_cast<const uint8_t* const*>(player_bytes + 0x88);
        if (!info || info[1] != 1 || player_bytes[0x96] == 0) {
            return;
        }

        // Verified from TrocTrPushCharacterToInventoryOnceTimer (0x308ABC0) and caller 0x2F8C360 / 0x2ECC48A:
        //   0x0804 8-byte payload: [0..1]=0x0804, [2]=0xFF, [3..6]=target_actor_key, [7]=add_reason(3)
        //   ctx layout: [+0x00]=self_player, [+0x08]=forwarded ctx+0x08, [+0x10]=payload_size(8), [+0x18]=&payload
        //   0x308ABC0 resolves target_actor, calls 0x2F8A9E0 (pushes critter item into main inventory and despawns it),
        //   destroys and frees its out_items vector, and releases ServerActorRef cleanly.
        const PushCharOnceTimerPayload payload = make_push_char_timer_payload(target_actor_key, 3);
        alignas(8) uint8_t ctx_buf[0x28] = {};
        const uint16_t payload_sz = static_cast<uint16_t>(sizeof(payload));
        const void* payload_ptr = &payload;
        std::memcpy(ctx_buf + 0x00, &self_player, sizeof(self_player));
        if (raw_ctx) {
            std::memcpy(ctx_buf + 0x08, reinterpret_cast<const uint8_t*>(raw_ctx) + 0x08, sizeof(void*));
        }
        std::memcpy(ctx_buf + 0x10, &payload_sz, sizeof(payload_sz));
        std::memcpy(ctx_buf + 0x18, &payload_ptr, sizeof(payload_ptr));

        uint64_t err_buf[2] = {0, 0};
        auto* err_ptr = reinterpret_cast<uint32_t*>(&err_buf[0]);
        auto fn_timer = reinterpret_cast<FnServerTimerInvoke>(timer_fn_va);
        uint32_t* ret_err = fn_timer(timer_handler, err_ptr, ctx_buf);

        out.actor_found = true;
        out.executed = true;
        out.error_code = ret_err ? *ret_err : *err_ptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.executed = false;
        out.error_code = 0xE0000003u;
    }
}

void seh_release_server_actor_ref(const ResolvedSymbols& syms, ServerActorRef& ref) noexcept {
    __try {
        auto release_ref = reinterpret_cast<FnReleaseActorRef>(syms.fn_release_actor_ref);
        ref.vtable = syms.g_actor_ref_dtor_vtable;
        release_ref(&ref);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

bool seh_parse_server_payload_header(const void* raw_ctx, void*& out_self_player,
    uint32_t& out_magic, uint8_t (&out_bytes)[13]) noexcept {
    out_self_player = nullptr;
    out_magic = 0;
    std::memset(out_bytes, 0, sizeof(out_bytes));
    __try {
        if (!raw_ctx) {
            return false;
        }
        // Verified from 0x2B38FC1..0x2B38FED: ctx is at [rbp - 0x19] (unaligned stack layout):
        //   +0x00: ServerActor* self_player
        //   +0x10: uint16_t payload_size
        //   +0x18: uint8_t* payload_buf
        const auto* ctx_bytes = reinterpret_cast<const uint8_t*>(raw_ctx);
        void* self_player = nullptr;
        uint16_t payload_size = 0;
        const uint8_t* payload_buf = nullptr;
        std::memcpy(&self_player, ctx_bytes + 0x00, sizeof(self_player));
        std::memcpy(&payload_size, ctx_bytes + 0x10, sizeof(payload_size));
        std::memcpy(&payload_buf, ctx_bytes + 0x18, sizeof(payload_buf));
        if (!self_player || !payload_buf || payload_size != 13) {
            return false;
        }
        std::memcpy(out_bytes, payload_buf, 13);
        std::memcpy(&out_magic, out_bytes, sizeof(out_magic));
        out_self_player = self_player;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_self_player = nullptr;
        out_magic = 0;
        return false;
    }
}

uint16_t seh_resolve_general_store_key(const ResolvedSymbols& syms) noexcept {
    const uint32_t cached = g_general_store_key.load(std::memory_order_acquire);
    if (cached != kUnresolvedGeneralStore) {
        return static_cast<uint16_t>(cached);
    }
    uint16_t tier1 = 0xFFFFu;
    uint16_t tier2 = 0xFFFFu;
    uint16_t tier3 = 0xFFFFu;
    bool scan_completed = false;
    __try {
        if (syms.g_store_static_info_mgr && syms.fn_lookup_store_static_info) {
            void* mgr = *syms.g_store_static_info_mgr;
            if (mgr) {
                const uint32_t table_count = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(mgr) + 0x20);
                const uint32_t limit = (table_count > 8192u) ? 8192u : table_count;
                if (limit > 0) {
                    auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_store_static_info);
                    for (uint32_t k = 0; k < limit; ++k) {
                        const auto* st = reinterpret_cast<const uint8_t*>(lookup(mgr, static_cast<uint16_t>(k)));
                        if (!st) {
                            continue;
                        }
                        // Verified from 0x297A257, 0x275E165, 0x251B6DC, 0x275DFF3, 0x275E03F, 0x2766FB5:
                        //   +0x0B == 1 (general buyer store), +0x0C == 0 (accepts damaged durability),
                        //   +0x0E == 1 (reputation-affected), +0x30 > 0 (currency list non-empty),
                        //   +0x38 <= 0 (standard global sell rate), +0x68 == 0 (no whitelist), +0x78 == 0 (no blacklist).
                        const uint8_t sell_mode = st[0x0B];
                        const uint8_t require_full_dur = st[0x0C];
                        const uint8_t rep_enabled = st[0x0E];
                        const uint32_t curr_cnt = *reinterpret_cast<const uint32_t*>(st + 0x30);
                        const int64_t rate_override = *reinterpret_cast<const int64_t*>(st + 0x38);
                        const uint32_t wl_cnt = *reinterpret_cast<const uint32_t*>(st + 0x68);
                        const uint32_t bl_cnt = *reinterpret_cast<const uint32_t*>(st + 0x78);
                        if (sell_mode == 1 && curr_cnt > 0 && wl_cnt == 0 && bl_cnt == 0 && rate_override <= 0) {
                            if (rep_enabled == 1 && require_full_dur == 0) {
                                tier1 = static_cast<uint16_t>(k);
                                break;
                            }
                            if (tier2 == 0xFFFFu && rep_enabled == 1) {
                                tier2 = static_cast<uint16_t>(k);
                            }
                            if (tier3 == 0xFFFFu && require_full_dur == 0) {
                                tier3 = static_cast<uint16_t>(k);
                            }
                        }
                    }
                    scan_completed = true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        scan_completed = false;
    }
    const uint16_t chosen = (tier1 != 0xFFFFu) ? tier1 : ((tier2 != 0xFFFFu) ? tier2 : tier3);
    // Cache only when a non-empty store table scanned cleanly without faults, so transient failures retry later.
    if (scan_completed && chosen != 0xFFFFu) {
        g_general_store_key.store(static_cast<uint32_t>(chosen), std::memory_order_release);
    }
    return chosen;
}

uint16_t seh_resolve_camp_store_key(const ResolvedSymbols& syms) noexcept {
    const uint32_t cached = g_camp_store_key.load(std::memory_order_acquire);
    if (cached != kUnresolvedGeneralStore) {
        return static_cast<uint16_t>(cached);
    }
    uint16_t best_key = 0xFFFFu;
    uint32_t best_camp_hits = 0;
    bool scan_completed = false;
    __try {
        if (syms.g_store_static_info_mgr && syms.fn_lookup_store_static_info) {
            void* mgr = *syms.g_store_static_info_mgr;
            if (mgr) {
                const uint32_t table_count = *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(mgr) + 0x20);
                const uint32_t limit = (table_count > 8192u) ? 8192u : table_count;
                if (limit > 0) {
                    auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_store_static_info);
                    for (uint32_t k = 0; k < limit; ++k) {
                        const auto* st = reinterpret_cast<const uint8_t*>(lookup(mgr, static_cast<uint16_t>(k)));
                        if (!st) continue;
                        const auto* curr_arr = *reinterpret_cast<const uint16_t* const*>(st + 0x28);
                        const uint32_t curr_cnt = *reinterpret_cast<const uint32_t*>(st + 0x30);
                        if (!curr_arr || curr_cnt == 0u || curr_cnt > 32u) continue;
                        uint32_t camp_hits = 0;
                        for (uint32_t c = 0; c < curr_cnt; ++c) {
                            if (is_camp_donation_currency_idx(curr_arr[c])) {
                                ++camp_hits;
                            }
                        }
                        if (camp_hits >= 3u && camp_hits > best_camp_hits) {
                            best_camp_hits = camp_hits;
                            best_key = static_cast<uint16_t>(k);
                            if (camp_hits >= 5u) {
                                break;
                            }
                        }
                    }
                    scan_completed = true;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        scan_completed = false;
    }
    if (scan_completed && best_key != 0xFFFFu) {
        g_camp_store_key.store(static_cast<uint32_t>(best_key), std::memory_order_release);
    }
    return best_key;
}

bool seh_begin_server_tx(const ResolvedSymbols& syms, ServerTxScope& out_scope) noexcept {
    out_scope = ServerTxScope{};
    __try {
        if (!syms.fn_tls_tx_begin) {
            return false;
        }
        auto** tls_arr = reinterpret_cast<void**>(__readgsqword(0x58));
        if (!tls_arr || !tls_arr[0]) {
            return false;
        }
        auto* tls0 = reinterpret_cast<uint8_t*>(tls_arr[0]);
        void* tx_pool = *reinterpret_cast<void**>(tls0 + 0x260);
        if (!tx_pool) {
            return false;
        }
        auto fn_begin = reinterpret_cast<FnTlsTxBegin>(syms.fn_tls_tx_begin);
        fn_begin(tx_pool, &out_scope);
        return out_scope.tx_ctx != nullptr && out_scope.depth_ptr != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_scope = ServerTxScope{};
        return false;
    }
}

void seh_end_server_tx(const ServerTxScope& scope) noexcept {
    __try {
        if (scope.depth_ptr && *scope.depth_ptr > 0) {
            --(*scope.depth_ptr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

struct PreparedSellPricing {
    bool valid = false;
    bool is_camp_donation = false;
    uint16_t currency_key = 0xFFFFu;
    uint16_t store_key = 0xFFFFu;
    uint16_t region_key = 0xFFFFu;
    int64_t count = 0;
    int64_t rep_rate = kRepRateScale;
    int64_t total_payout = 0;
    uint32_t fail_code = 0;
};

bool seh_prepare_server_sell(const ResolvedSymbols& syms, void* self_player,
    const NaxServerSellPayload& req, PreparedSellPricing& out) noexcept {
    out = PreparedSellPricing{};
    __try {
        if (!syms.can_auto_sell() || !self_player || req.slot_no == 0xFFFFu || req.item_key == 0xFFFFu) {
            out.fail_code = 0xE0000101u;
            return false;
        }
        const auto* player_bytes = reinterpret_cast<const uint8_t*>(self_player);
        const auto* actor_info = *reinterpret_cast<const uint8_t* const*>(player_bytes + 0x88);
        if (!actor_info || actor_info[1] != 1 || player_bytes[0x96] == 0) {
            out.fail_code = 0xE0000102u;
            return false;
        }
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(player_bytes + 0x68);
        if (!comps) {
            out.fail_code = 0xE0000103u;
            return false;
        }
        void* store_comp = *reinterpret_cast<void* const*>(comps + 0xD0);
        void* transform_comp = *reinterpret_cast<void* const*>(comps + 0x1A0);
        if (!store_comp || !transform_comp) {
            out.fail_code = 0xE0000104u;
            return false;
        }

        auto fn_get_inv = reinterpret_cast<FnGetInvComp>(syms.fn_get_inv_comp);
        const auto* inv_comp = reinterpret_cast<const uint8_t*>(fn_get_inv(self_player));
        if (!inv_comp) {
            out.fail_code = 0xE0000105u;
            return false;
        }
        const auto* bags = *reinterpret_cast<const uint8_t* const* const*>(inv_comp + 0x18);
        const uint32_t bag_count = *reinterpret_cast<const uint32_t*>(inv_comp + 0x20);
        if (!bags || bag_count == 0 || bag_count > kMaxInventoryBags) {
            out.fail_code = 0xE0000106u;
            return false;
        }

        const bool is_key_items_bag = (req.flags & kServerSellFlagKeyItemsBag) != 0;
        const uint16_t target_bag_type = is_key_items_bag ? kSellBagTypeKeyItems : kBagTypeMainInventory;
        const uint8_t* main_bag_items = nullptr;
        uint32_t main_bag_count = 0;
        const uint8_t* item_ptr = nullptr;
        for (uint32_t i = 0; i < bag_count; ++i) {
            const uint8_t* bag = bags[i];
            if (!bag) continue;
            if (*reinterpret_cast<const uint16_t*>(bag + 0x10) != target_bag_type) continue;
            const auto* items = *reinterpret_cast<const uint8_t* const*>(bag + 0x00);
            const uint32_t array_count = *reinterpret_cast<const uint32_t*>(bag + 0x08);
            if (!items || req.slot_no >= array_count || array_count > kMaxSaneInventorySlots) {
                out.fail_code = 0xE0000107u;
                return false;
            }
            main_bag_items = items;
            main_bag_count = array_count;
            item_ptr = items + static_cast<size_t>(req.slot_no) * kItemStructSize;
            break;
        }
        if (!item_ptr) {
            out.fail_code = 0xE0000108u;
            return false;
        }

        const uint16_t live_key = *reinterpret_cast<const uint16_t*>(item_ptr + 0x08);
        const uint16_t live_refinement = *reinterpret_cast<const uint16_t*>(item_ptr + 0x0A);
        const int64_t live_count = *reinterpret_cast<const int64_t*>(item_ptr + 0x10);
        const uint8_t live_locked = item_ptr[0xA1];
        if (live_key != req.item_key || live_count <= 0 || live_locked != 0) {
            out.fail_code = 0xE0000109u;
            return false;
        }
        if (req.expected_count_low != 0 &&
            static_cast<uint32_t>(live_count & 0xFFFFFFFFULL) != req.expected_count_low) {
            out.fail_code = 0xE000010Au;
            return false;
        }

        // Re-verify ItemStaticInfo on the server shard (defense in depth: never sell protected/unsellable items,
        // never sell stackable utility consumables, and never sell the last Main Inventory copy of a reusable tool).
        void* item_mgr = *syms.g_item_static_info_mgr;
        if (!item_mgr) {
            out.fail_code = 0xE000010Bu;
            return false;
        }
        auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
        const auto* item_static = reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, live_key));
        const bool protect_tools = (req.flags & kServerSellFlagProtectTools) != 0;
        const bool sell_learned_papers = (req.flags & kServerSellFlagSellLearnedPapers) != 0;
        const bool protect_camp_donation = (req.flags & kServerSellFlagProtectCampDonation) != 0;
        const bool protect_loot_bags = (req.flags & kServerSellFlagProtectLootBags) != 0;
        const bool want_camp_donate = (req.flags & kServerSellFlagDonateToCamp) != 0;
        const bool protect_romance_gifts = (req.flags & kServerSellFlagProtectRomanceGifts) != 0;
        const uint8_t equip_below_ref = g_server_sell_equip_below_refinement.load(std::memory_order_acquire);
        if (item_static && equip_below_ref > 0u) {
            const uint8_t live_type_ref = item_static[0x38];
            const uint16_t live_cat_ref = *reinterpret_cast<const uint16_t*>(item_static + 0x18);
            const bool live_furn_ref = (item_static[0x1F] != 0);
            if (classify_item_sell_category(live_type_ref, live_cat_ref, live_furn_ref) == AutoSellCategory::Equipment &&
                live_refinement >= static_cast<uint16_t>(equip_below_ref)) {
                out.fail_code = 0xE000010Au;
                return false;
            }
        }
        bool has_other_tool_copy = false;
        if (item_static && protect_tools && is_deduplicable_tool_item(item_static[0x38], live_key) &&
            main_bag_items && main_bag_count > 0) {
            for (uint32_t s = 0; s < main_bag_count; ++s) {
                if (s == req.slot_no) continue;
                const uint8_t* other = main_bag_items + static_cast<size_t>(s) * kItemStructSize;
                if (*reinterpret_cast<const uint16_t*>(other + 0x08) == live_key &&
                    *reinterpret_cast<const int64_t*>(other + 0x10) > 0) {
                    has_other_tool_copy = true;
                    break;
                }
            }
        }
        bool live_has_kn_link = false;
        bool live_kn_learned = false;
        const uint16_t live_category_idx = item_static ? *reinterpret_cast<const uint16_t*>(item_static + 0x5A) : 0xFFFFu;
        if (item_static && sell_learned_papers && is_readable_knowledge_item_type(item_static[0x38], live_category_idx)) {
            const auto* kn_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x150);
            if (kn_comp) {
                const auto* kn_arr = *reinterpret_cast<const uint8_t* const*>(kn_comp + 0x18);
                const uint32_t kn_cnt = *reinterpret_cast<const uint32_t*>(kn_comp + 0x20);
                if (kn_arr && kn_cnt > 0u && kn_cnt <= kMaxSaneKnowledgeCount) {
                    bool all_learned = true;
                    const uint16_t direct_kn = *reinterpret_cast<const uint16_t*>(item_static + 0x5E);
                    if (direct_kn != 0xFFFFu) {
                        live_has_kn_link = true;
                        if (direct_kn >= kn_cnt ||
                            *reinterpret_cast<const int32_t*>(
                                kn_arr + static_cast<size_t>(direct_kn) * kKnowledgeStateEntryStride) < 1) {
                            all_learned = false;
                        }
                    }
                    const auto* inspect_hdr = *reinterpret_cast<const uint8_t* const*>(item_static + 0x1D0);
                    if (all_learned && inspect_hdr) {
                        const auto* inspect_arr = *reinterpret_cast<const uint8_t* const*>(inspect_hdr + 0x00);
                        const uint32_t inspect_cnt = *reinterpret_cast<const uint32_t*>(inspect_hdr + 0x08);
                        if (inspect_cnt > kMaxSaneInspectPages || (inspect_cnt > 0u && !inspect_arr)) {
                            all_learned = false;
                        } else {
                            for (uint32_t page = 0; page < inspect_cnt; ++page) {
                                const uint16_t page_kn = *reinterpret_cast<const uint16_t*>(
                                    inspect_arr + static_cast<size_t>(page) * kInspectDataEntryStride + kInspectDataKnowledgeOffset);
                                if (page_kn == 0xFFFFu) {
                                    continue;
                                }
                                live_has_kn_link = true;
                                if (page_kn >= kn_cnt ||
                                    *reinterpret_cast<const int32_t*>(
                                        kn_arr + static_cast<size_t>(page_kn) * kKnowledgeStateEntryStride) < 1) {
                                    all_learned = false;
                                    break;
                                }
                            }
                        }
                    }
                    live_kn_learned = live_has_kn_link && all_learned;
                }
            }
        }
        bool live_is_loot_bag = false;
        if (item_static && protect_loot_bags) {
            uint32_t rb_single = kInvalidItemUseIdx;
            uint32_t rb_all = kInvalidItemUseIdx;
            seh_read_item_random_box_uses(syms, item_static, rb_single, rb_all);
            live_is_loot_bag = is_auto_open_loot_bag_item(
                item_static[0x38], live_category_idx,
                rb_single != kInvalidItemUseIdx, rb_all != kInvalidItemUseIdx);
        }
        const bool is_dup_tool_allowed = protect_tools && item_static &&
            is_deduplicable_tool_item(item_static[0x38], live_key) && has_other_tool_copy;
        const bool romance_gift_protected = protect_romance_gifts && is_server_romance_gift_item(live_key) && !is_dup_tool_allowed;
        const int64_t sell_count = romance_gift_protected ? (live_count - kRomanceGiftReserveCount) : live_count;
        if (!item_static || item_static[0x22] != 0 ||
            *reinterpret_cast<const uint32_t*>(item_static + 0x1A0) == 0 ||
            (is_key_items_bag && (!sell_learned_papers ||
                !is_readable_knowledge_item_type(item_static[0x38], live_category_idx) ||
                !live_has_kn_link || !live_kn_learned)) ||
            (!want_camp_donate && protect_camp_donation && seh_item_static_has_camp_donation_currency(item_static)) ||
            sell_count <= 0 ||
            live_is_loot_bag ||
            !is_server_sell_category_allowed(item_static[0x38], live_category_idx, live_has_kn_link, sell_learned_papers, live_kn_learned) ||
            !is_server_tool_sell_allowed(item_static[0x38], live_key, protect_tools, has_other_tool_copy)) {
            out.fail_code = 0xE000010Cu;
            return false;
        }

        auto fn_get_curr = reinterpret_cast<FnGetItemSellCurrency>(syms.fn_get_item_sell_currency);
        uint16_t store_key = 0xFFFFu;
        uint16_t currency_key = 0xFFFFu;
        bool is_camp_donation = false;
        if (want_camp_donate) {
            const uint16_t camp_store = seh_resolve_camp_store_key(syms);
            if (camp_store != 0xFFFFu) {
                uint16_t camp_curr = 0xFFFFu;
                if (fn_get_curr(item_static, camp_store, &camp_curr) &&
                    is_camp_donation_currency_idx(camp_curr)) {
                    store_key = camp_store;
                    currency_key = camp_curr;
                    is_camp_donation = true;
                }
            }
        }
        if (!is_camp_donation) {
            store_key = seh_resolve_general_store_key(syms);
            if (!fn_get_curr(item_static, store_key, &currency_key) || currency_key == 0xFFFFu) {
                if (store_key != 0xFFFFu) {
                    store_key = 0xFFFFu;
                    currency_key = 0xFFFFu;
                    if (!fn_get_curr(item_static, store_key, &currency_key) || currency_key == 0xFFFFu) {
                        out.fail_code = 0xE000010Du;
                        return false;
                    }
                } else {
                    out.fail_code = 0xE000010Du;
                    return false;
                }
            }
        }

        // Authentic base merchant sell price (includes enhancement level, durability, and socketed jewels).
        int64_t base_unit_price = 0;
        auto fn_base_price = reinterpret_cast<FnItemBaseSellPrice>(syms.fn_item_base_sell_price);
        if (!fn_base_price(item_ptr, store_key, &base_unit_price) || base_unit_price <= 0) {
            out.fail_code = 0xE000010Eu;
            return false;
        }

        // Authentic territory/region reputation + player trade/barter sell price rate.
        uint16_t region_key = 0xFFFFu;
        auto fn_region = reinterpret_cast<FnGetActorRegionKey>(syms.fn_get_actor_region_key);
        fn_region(transform_comp, &region_key);

        auto fn_rep_rate = reinterpret_cast<FnCalcReputationRate>(syms.fn_calc_reputation_rate);
        int64_t rate = fn_rep_rate(store_comp, region_key, store_key, live_key, 0 /*is_buy=false*/);
        if (rate <= 0 || rate > 100000000LL) {
            rate = kRepRateScale;
        }

        int64_t unit_price = base_unit_price;
        if (rate != kRepRateScale) {
            auto fn_apply = reinterpret_cast<FnApplySellRate>(syms.fn_apply_sell_rate);
            unit_price = fn_apply(base_unit_price, rate);
        }
        if (unit_price <= 0 || sell_count > (std::numeric_limits<int64_t>::max() / unit_price)) {
            out.fail_code = 0xE000010Fu;
            return false;
        }

        out.valid = true;
        out.is_camp_donation = is_camp_donation;
        out.currency_key = currency_key;
        out.store_key = store_key;
        out.region_key = region_key;
        out.count = sell_count;
        out.rep_rate = rate;
        out.total_payout = unit_price * sell_count;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out = PreparedSellPricing{};
        out.fail_code = 0xE0000110u;
        return false;
    }
}

void seh_do_server_sell_exchange(const ResolvedSymbols& syms, void* self_player, const ServerTxScope& tx_scope,
    const NaxServerSellPayload& req, const PreparedSellPricing& pricing, ServerSellOutcome& out) noexcept {
    alignas(16) uint8_t silver_item[kItemStructSize] = {};
    alignas(16) uint8_t add_entry[kAddEntryStructSize] = {};
    bool silver_item_initialized = false;
    bool add_entry_initialized = false;
    __try {
        // Match ServerStoreActorComponent::sellItemToItemStore (0x305BCFD): 1 = normal store sell.
        reinterpret_cast<uint8_t*>(tx_scope.tx_ctx)[0x1AB] = 1;

        auto fn_create = reinterpret_cast<FnCreateItem>(syms.fn_create_item);
        auto fn_destroy = reinterpret_cast<FnDestroyItem>(syms.fn_destroy_item);
        auto fn_reset_add = reinterpret_cast<FnResetAddEntry>(syms.fn_reset_add_entry);
        auto fn_embed = reinterpret_cast<FnEmbedItemAddEntry>(syms.fn_embed_item_add_entry);
        auto fn_exchange = reinterpret_cast<FnServerInvExchange>(syms.fn_server_inv_exchange);

        const uint16_t curr_key = pricing.currency_key;
        fn_create(silver_item, &curr_key, pricing.total_payout);
        silver_item_initialized = true;

        add_entry[0] = 0x12;
        *reinterpret_cast<uint64_t*>(add_entry + 0x30) = 0;
        fn_reset_add(add_entry + 0x30);
        add_entry_initialized = true;
        fn_embed(add_entry, silver_item);
        silver_item_initialized = false;
        fn_destroy(silver_item);

        ServerRemoveItemEntry rem{};
        rem.item_key = req.item_key;
        rem.item_uid = 0xFFFFFFFFFFFFFFFFULL;
        rem.bag_type = ((req.flags & kServerSellFlagKeyItemsBag) != 0) ? kSellBagTypeKeyItems : kBagTypeMainInventory;
        rem.slot_no = req.slot_no;
        rem.count = pricing.count;
        rem.bag_category = 0;
        rem.ffff24 = 0xFFFFu;

        ServerSpanHeader rem_span{&rem, 1u, 1u};
        ServerSpanHeader add_span{add_entry, 1u, 1u};

        uint64_t err_buf[2] = {0, 0};
        auto* err_ptr = reinterpret_cast<uint32_t*>(&err_buf[0]);
        const uint64_t server_time = static_cast<uint64_t>(_time64(nullptr));
        uint32_t* ret_err = fn_exchange(
            tx_scope.tx_ctx,
            err_ptr,
            self_player,
            &rem_span,
            &add_span,
            1,           // notify client
            server_time, // epoch seconds
            0,           // game time ticks (currency has no expiry)
            2,           // reason = 2 (Store Sell, verified at 0x305C582)
            0,
            0,
            0xFFFFu,
            1,
            1);

        out.executed = true;
        out.error_code = ret_err ? *ret_err : *err_ptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.executed = false;
        out.error_code = 0xE0000111u;
    }

    if (silver_item_initialized) {
        __try {
            auto fn_destroy = reinterpret_cast<FnDestroyItem>(syms.fn_destroy_item);
            fn_destroy(silver_item);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    if (add_entry_initialized) {
        __try {
            auto fn_reset_add = reinterpret_cast<FnResetAddEntry>(syms.fn_reset_add_entry);
            fn_reset_add(add_entry + 0x30);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
}

void seh_credit_camp_donation_quests(const ResolvedSymbols& syms, void* self_player,
    uint16_t currency_key, int64_t total_payout) noexcept {
    if (!self_player || syms.fn_server_camp_add_donation == 0 ||
        !is_camp_donation_currency_idx(currency_key) || total_payout <= 0) {
        return;
    }
    __try {
        const auto* self_bytes = reinterpret_cast<const uint8_t*>(self_player);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(self_bytes + 0x68);
        if (!comps) {
            return;
        }
        void* camp_comp = *reinterpret_cast<void* const*>(comps + 0x28);
        if (!camp_comp) {
            return;
        }
        auto fn_add_donation = reinterpret_cast<FnServerCampAddDonation>(syms.fn_server_camp_add_donation);
        fn_add_donation(camp_comp, currency_key, total_payout);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void execute_server_sell_task(const ResolvedSymbols& syms, void* self_player,
    const NaxServerSellPayload& req, ServerSellOutcome& out) noexcept {
    out = ServerSellOutcome{};
    out.slot_no = req.slot_no;
    out.item_key = req.item_key;
    out.bag_type = ((req.flags & kServerSellFlagKeyItemsBag) != 0) ? kSellBagTypeKeyItems : kBagTypeMainInventory;

    PreparedSellPricing pricing{};
    if (!seh_prepare_server_sell(syms, self_player, req, pricing) || !pricing.valid) {
        out.executed = false;
        out.error_code = pricing.fail_code;
        return;
    }

    out.store_key = pricing.store_key;
    out.region_key = pricing.region_key;
    out.count = pricing.count;
    out.rep_rate = pricing.rep_rate;
    out.is_camp_donation = pricing.is_camp_donation;
    out.silver_earned = pricing.is_camp_donation ? 0 : pricing.total_payout;

    ServerTxScope tx_scope{};
    if (!seh_begin_server_tx(syms, tx_scope)) {
        out.executed = false;
        out.error_code = 0xE0000112u;
        return;
    }

    seh_do_server_sell_exchange(syms, self_player, tx_scope, req, pricing, out);
    seh_end_server_tx(tx_scope);

    // Credit Greymane Camp donation quest counters (CampDonatedItemCount / TrocTrAddDonationItemCountToCampListAck
    // / mission event 0x48, matching sellItem at 0x305CC7B..0x305CCB0) so faction quests such as
    // "For a Better Tomorrow" advance alongside the camp resource pools.
    if (out.executed && out.error_code == 0 && pricing.is_camp_donation && pricing.total_payout > 0) {
        seh_credit_camp_donation_quests(syms, self_player, pricing.currency_key, pricing.total_payout);
    }
}

// Invokes ServerInventoryActorComponent::useRandomBox (0x2F954C0) silently in the background.
// Verified in CrimsonDesert.exe at 0x2F95C06 -> 0x2F962D9 -> 0x2E2D880:
// useRandomBox checks ItemUseData_RandomBox + 0x42 != 0xFFFF to set arg9 (send modal
// TrocTrUseRandomBoxAck popup) on its inner commit helper (0x2F95F90). Temporarily
// setting that heap-resident uint16_t to 0xFFFF for the duration of the server-thread
// call skips 0x2E2D880 while still committing the full stack removal and drop additions,
// and restores the original value unconditionally in __finally so manual UI usage is untouched.
uint32_t* seh_invoke_use_random_box_silent(
    FnServerUseRandomBox fn_use_rb,
    void* inv_comp_ptr,
    uint32_t* err_ptr,
    uint16_t item_key,
    uint32_t item_use_idx,
    uint16_t bag_type,
    uint64_t item_uid,
    uint16_t slot_no,
    int64_t use_count,
    uint16_t* popup_id_ptr) noexcept {
    bool suppressed = false;
    uint16_t saved_popup_id = 0xFFFFu;
    if (popup_id_ptr != nullptr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(popup_id_ptr, &mbi, sizeof(mbi)) == sizeof(mbi) &&
            mbi.State == MEM_COMMIT &&
            (mbi.Protect == PAGE_READWRITE || mbi.Protect == PAGE_WRITECOPY ||
             mbi.Protect == PAGE_EXECUTE_READWRITE)) {
            saved_popup_id = *popup_id_ptr;
            if (saved_popup_id != 0xFFFFu) {
                *popup_id_ptr = 0xFFFFu;
                suppressed = true;
            }
        }
    }
    uint32_t* ret_err = nullptr;
    __try {
        ret_err = fn_use_rb(
            inv_comp_ptr,
            err_ptr,
            item_key,
            item_use_idx,
            bag_type,
            item_uid,
            slot_no,
            use_count);
    } __finally {
        if (suppressed && popup_id_ptr != nullptr) {
            *popup_id_ptr = saved_popup_id;
        }
    }
    return ret_err;
}

void seh_execute_server_use_box(const ResolvedSymbols& syms, void* self_player,
    const NaxServerUseBoxPayload& req, ServerUseBoxOutcome& out) noexcept {
    out = ServerUseBoxOutcome{};
    out.slot_no = req.slot_no;
    out.item_key = req.item_key;
    out.item_use_idx = req.item_use_idx;
    if ((req.flags & kServerUseBoxFlagIsBird) != 0u) {
        out.kind = UseBoxKind::Bird;
    } else if ((req.flags & kServerUseBoxFlagIsLootBag) != 0u) {
        out.kind = UseBoxKind::LootBag;
    }

    __try {
        if (!syms.can_use_random_box() || !self_player ||
            req.slot_no == 0xFFFFu || req.item_key == 0xFFFFu || req.item_use_idx == kInvalidItemUseIdx) {
            out.error_code = 0xE0000201u;
            return;
        }
        auto fn_get_inv = reinterpret_cast<FnGetInvComp>(syms.fn_get_inv_comp);
        void* inv_comp_ptr = fn_get_inv(self_player);
        const auto* inv_comp = reinterpret_cast<const uint8_t*>(inv_comp_ptr);
        if (!inv_comp) {
            out.error_code = 0xE0000202u;
            return;
        }
        const auto* bags = *reinterpret_cast<const uint8_t* const* const*>(inv_comp + 0x18);
        const uint32_t bag_count = *reinterpret_cast<const uint32_t*>(inv_comp + 0x20);
        if (!bags || bag_count == 0u || bag_count > kMaxInventoryBags) {
            out.error_code = 0xE0000203u;
            return;
        }
        const uint8_t* item_ptr = nullptr;
        for (uint32_t i = 0; i < bag_count; ++i) {
            const uint8_t* bag = bags[i];
            if (!bag) continue;
            if (*reinterpret_cast<const uint16_t*>(bag + 0x10) != kBagTypeMainInventory) continue;
            const auto* items = *reinterpret_cast<const uint8_t* const*>(bag + 0x00);
            const uint32_t array_count = *reinterpret_cast<const uint32_t*>(bag + 0x08);
            if (!items || req.slot_no >= array_count || array_count > kMaxSaneInventorySlots) {
                out.error_code = 0xE0000204u;
                return;
            }
            item_ptr = items + static_cast<size_t>(req.slot_no) * kItemStructSize;
            break;
        }
        if (!item_ptr) {
            out.error_code = 0xE0000205u;
            return;
        }

        const uint64_t live_uid = *reinterpret_cast<const uint64_t*>(item_ptr + 0x00);
        const uint16_t live_key = *reinterpret_cast<const uint16_t*>(item_ptr + 0x08);
        const int64_t live_count = *reinterpret_cast<const int64_t*>(item_ptr + 0x10);
        const uint8_t live_locked = item_ptr[0xA1];
        if (live_key != req.item_key || live_count <= 0 || live_locked != 0u) {
            out.error_code = 0xE0000206u;
            return;
        }

        // Re-verify ItemStaticInfo and RandomBox ItemUseInfo on the server shard (defense in depth).
        void* item_mgr = *syms.g_item_static_info_mgr;
        void* uim = *syms.g_item_use_info_mgr;
        if (!item_mgr || !uim) {
            out.error_code = 0xE0000207u;
            return;
        }
        auto lookup_item = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
        const auto* item_static = reinterpret_cast<const uint8_t*>(lookup_item(item_mgr, live_key));
        if (!item_static) {
            out.error_code = 0xE0000208u;
            return;
        }
        const uint8_t live_type = item_static[0x38];
        const uint16_t live_cat = *reinterpret_cast<const uint16_t*>(item_static + 0x5A);
        uint32_t live_single_idx = kInvalidItemUseIdx;
        uint32_t live_all_idx = kInvalidItemUseIdx;
        seh_read_item_random_box_uses(syms, item_static, live_single_idx, live_all_idx);
        const bool has_single = (live_single_idx != kInvalidItemUseIdx);
        const bool has_all = (live_all_idx != kInvalidItemUseIdx);

        if (out.kind == UseBoxKind::Bird) {
            if (live_type != kItemTypeAnimal || (!has_single && !has_all)) {
                out.error_code = 0xE0000209u;
                return;
            }
        } else if (out.kind == UseBoxKind::LootBag) {
            if (!is_auto_open_loot_bag_item(live_type, live_cat, has_single, has_all)) {
                out.error_code = 0xE0000209u;
                return;
            }
        } else {
            out.error_code = 0xE0000209u;
            return;
        }

        if (req.item_use_idx != live_single_idx && req.item_use_idx != live_all_idx) {
            out.error_code = 0xE000020Au;
            return;
        }
        // ServerInventoryActorComponent::useRandomBox (0x2F954C0) and its drop roller (0x2B41390)
        // process arg8 (use_count) directly regardless of ItemUseData_RandomBox::_isOpenAll (+0x40),
        // so mass-butchering birds and mass-opening bags works in one atomic server call even when
        // an item only defines a single-use RandomBox entry.
        const bool use_open_all = (req.flags & kServerUseBoxFlagOpenAll) != 0u;
        const int64_t capped_count = (live_count > 999LL) ? 999LL : live_count;
        const int64_t use_count = use_open_all ? capped_count : 1LL;
        out.count = use_count;

        uint16_t* popup_id_ptr = nullptr;
        auto lookup_use = reinterpret_cast<FnLookupByU32>(syms.fn_lookup_item_use_info);
        if (lookup_use) {
            const auto* uinfo = reinterpret_cast<const uint8_t*>(lookup_use(uim, req.item_use_idx));
            if (uinfo) {
                auto* udata = *reinterpret_cast<uint8_t* const*>(uinfo + 0x10);
                if (udata && udata[0x18] == kItemUseDataTypeRandomBox) {
                    popup_id_ptr = reinterpret_cast<uint16_t*>(udata + 0x42);
                }
            }
        }

        uint64_t err_buf[2] = {0, 0};
        auto* err_ptr = reinterpret_cast<uint32_t*>(&err_buf[0]);
        auto fn_use_rb = reinterpret_cast<FnServerUseRandomBox>(syms.fn_server_use_random_box);
        uint32_t* ret_err = seh_invoke_use_random_box_silent(
            fn_use_rb,
            inv_comp_ptr,
            err_ptr,
            live_key,
            req.item_use_idx,
            kBagTypeMainInventory,
            live_uid,
            req.slot_no,
            use_count,
            popup_id_ptr);
        out.executed = true;
        out.error_code = ret_err ? *ret_err : *err_ptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.executed = false;
        out.error_code = 0xE000020Bu;
    }
}

bool seh_lookup_server_actor_ref(const ResolvedSymbols& syms, uint32_t target_actor_key,
    ServerActorRef& out_ref, bool& out_ref_acquired, ServerLootOutcome& out) noexcept {
    out_ref = ServerActorRef{};
    out_ref_acquired = false;
    __try {
        if (!syms.can_resolve_server_actors() || target_actor_key == 0) {
            return false;
        }
        void** am_slot = *syms.g_server_actor_manager;
        if (!am_slot) {
            return false;
        }
        void* actor_mgr = *am_slot;
        if (!actor_mgr) {
            return false;
        }

        auto find_actor = reinterpret_cast<FnServerFindActorByKey>(syms.fn_server_find_actor_by_key);
        find_actor(actor_mgr, &out_ref, target_actor_key);
        out_ref_acquired = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out.executed = false;
        out.error_code = 0xE0000001u;
        return false;
    }
}

bool seh_is_server_critter_alive_and_catchable(void* target_actor, uint32_t target_actor_key,
    void* self_player, bool allow_stealing, bool protect_released_creatures,
    bool& out_catchable, bool& out_owned_blocked) noexcept {
    out_catchable = false;
    out_owned_blocked = false;
    __try {
        if (!target_actor) {
            return false;
        }
        const uint32_t self_actor_key = self_player
            ? *reinterpret_cast<const uint32_t*>(reinterpret_cast<const uint8_t*>(self_player) + 0x60)
            : 0u;
        const auto* a = reinterpret_cast<const uint8_t*>(target_actor);
        const auto* info = *reinterpret_cast<const uint8_t* const*>(a + 0x88);
        if (!info || info[1] != kActorTypeCritter) {
            return true;
        }
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(a + 0x68);
        if (!comps) {
            return true;
        }
        const auto* status_comp = *reinterpret_cast<const uint8_t* const*>(comps + 0x20);
        if (!status_comp) {
            return true;
        }
        // ServerStatusActorComponent shares CommonStatusActorComponent +0x293 (0x19BD3D0) and +0x260 (0x19C06ED, 0x253D435).
        const uint8_t is_dead = status_comp[0x293];
        const uint64_t status_flags = *reinterpret_cast<const uint64_t*>(status_comp + 0x260);
        if (!is_critter_alive_and_catchable(is_dead, status_flags, 0u)) {
            return true;
        }
        // Ownership / Theft guard matching WantedActorComponent::canTriggerCrime (0x298AB53..0x298AB7A) + 0x19BDB10:
        // CommonStatusActorComponent + 0x308 holds the ownership block:
        //   +0x318 (u32) = owning faction count, +0x320 (u32) = owner actor key, +0x324 (u8) = owned flag.
        // Catches NPC-hooked fish (on Fishing Hooks) and NPC/faction-owned critters before 0x0804 triggers Crime: Theft.
        const uint32_t owner_key = *reinterpret_cast<const uint32_t*>(status_comp + 0x320);
        uint32_t srv_hier_parent = 0u;
        const auto* srv_hier = *reinterpret_cast<const uint8_t* const*>(comps + 0x1B8);
        if (srv_hier) {
            srv_hier_parent = *reinterpret_cast<const uint32_t*>(srv_hier + 0x1C);
        }
        if (protect_released_creatures && is_critter_owned_by_player(owner_key, srv_hier_parent, 0u, self_actor_key)) {
            out_owned_blocked = true;
            return true;
        }
        if (!allow_stealing) {
            const uint32_t faction_cnt = *reinterpret_cast<const uint32_t*>(status_comp + 0x318);
            const uint8_t owned_flag = status_comp[0x324];
            if (is_critter_owned_by_others(owner_key, owned_flag, faction_cnt, target_actor_key, self_actor_key)) {
                out_owned_blocked = true;
                return true;
            }
        }
        out_catchable = true;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_catchable = false;
        out_owned_blocked = false;
        return false;
    }
}

bool seh_inspect_server_gimmick_parent(void* actor, LootActionKind kind,
    uint8_t& out_type, bool& out_confirmed_dead) noexcept {
    out_type = 0u;
    out_confirmed_dead = false;
    __try {
        if (!actor) {
            return false;
        }
        const auto* actor_bytes = reinterpret_cast<const uint8_t*>(actor);
        const auto* info = *reinterpret_cast<const uint8_t* const*>(actor_bytes + 0x88);
        if (!info) {
            return false;
        }
        out_type = info[1];
        if (kind == LootActionKind::GroundItem && is_dead_body_actor_type(out_type)) {
            const auto* comps = *reinterpret_cast<const uint8_t* const*>(actor_bytes + 0x68);
            const auto* status_comp = comps ? *reinterpret_cast<const uint8_t* const*>(comps + 0x20) : nullptr;
            out_confirmed_dead = status_comp && status_comp[0x293] != 0u;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void execute_server_loot_task(const ResolvedSymbols& syms, const void* raw_ctx, void* self_player,
    const NaxServerLootPayload& payload, ServerLootOutcome& out) noexcept {
    out = ServerLootOutcome{};
    if (payload.target_actor_key == 0) {
        return;
    }
    out.actor_key = payload.target_actor_key;
    out.gimmick_key = payload.gimmick_key;
    out.kind = static_cast<LootActionKind>(payload.action_kind);

    // Live catchable critters (insects, butterflies, small wildlife) use official 0x0804
    // TrocTrPushCharacterToInventoryOnceTimer (0x308ABC0 -> 0x2F8A9E0), which acquires and releases
    // its own ServerActorRef and out_items vector cleanly.
    // Defense in depth: verify on the server actor that it is still alive and NOT in the hidden/caught
    // respawn-wait state (CommonStatusActorComponent + 0x260 bit 1 = 0x02) before invoking 0x308ABC0,
    // releasing our temporary ServerActorRef beforehand so 0x308ABC0 runs with clean refcounts.
    if (out.kind == LootActionKind::Critter) {
        ServerActorRef ref{};
        bool ref_acquired = false;
        bool catchable = false;
        bool owned_blocked = false;
        const bool allow_steal = (payload.flags & kServerLootFlagAllowStealing) != 0u;
        const bool protect_released = (payload.flags & kServerLootFlagProtectReleasedCreatures) != 0u;
        const bool looked_up = seh_lookup_server_actor_ref(syms, out.actor_key, ref, ref_acquired, out);
        if (looked_up && ref.valid != 0 && ref.actor != nullptr) {
            out.actor_found = true;
            if (!seh_is_server_critter_alive_and_catchable(ref.actor, out.actor_key, self_player, allow_steal,
                    protect_released, catchable, owned_blocked)) {
                out.executed = false;
                out.error_code = 0xE0000012u;
                catchable = false;
            } else if (owned_blocked) {
                out.executed = false;
                out.error_code = 0xE0000018u;
            } else if (!catchable) {
                out.executed = false;
                out.error_code = 0xE0000011u;
            }
        } else {
            out.executed = false;
            if (out.error_code == 0) {
                out.error_code = 0xE0000013u;
            }
        }
        if (ref_acquired) {
            seh_release_server_actor_ref(syms, ref);
        }
        if (catchable) {
            seh_invoke_server_catch_critter(syms, raw_ctx, self_player, out.actor_key, out);
        }
        return;
    }

    ServerActorRef ref{};
    bool ref_acquired = false;
    uint32_t need_verify_parent = 0u;
    const bool looked_up = seh_lookup_server_actor_ref(syms, out.actor_key, ref, ref_acquired, out);
    if (looked_up && ref.valid != 0 && ref.actor != nullptr) {
        out.actor_found = true;
        seh_invoke_server_loot_on_actor(syms, ref.actor, self_player, payload.flags, 0u, need_verify_parent, out);
    }
    if (ref_acquired) {
        seh_release_server_actor_ref(syms, ref);
    }

    // TOCTOU defense in depth for non-zero +0x290 parent keys on gimmicks: verify outside target ref
    // (zero nested ServerActorRefs), then re-acquire the target and repeat its checks. Detached direct
    // ground items may retain a reference to their dead source character via +0x290.
    if (need_verify_parent != 0u) {
        ServerActorRef parent_ref{};
        bool parent_ref_acquired = false;
        ServerLootOutcome parent_lookup_out{};
        const bool parent_looked_up = seh_lookup_server_actor_ref(
            syms, need_verify_parent, parent_ref, parent_ref_acquired, parent_lookup_out);
        bool parent_safe = false;
        if (parent_looked_up) {
            if (parent_ref.valid == 0 || parent_ref.actor == nullptr) {
                parent_safe = is_server_parent_actor_safe_for_gimmick_drop(false, 0u, false, out.kind);
            } else {
                uint8_t parent_type = 0u;
                bool parent_confirmed_dead = false;
                if (seh_inspect_server_gimmick_parent(parent_ref.actor, out.kind, parent_type, parent_confirmed_dead)) {
                    parent_safe = is_server_parent_actor_safe_for_gimmick_drop(true, parent_type, parent_confirmed_dead, out.kind);
                }
            }
        }
        if (parent_ref_acquired) {
            seh_release_server_actor_ref(syms, parent_ref);
        }
        if (!parent_safe) {
            out.executed = false;
            out.error_code = 0xE0000016u;
            return;
        }

        ServerActorRef retry_ref{};
        bool retry_acquired = false;
        uint32_t retry_need_verify = 0u;
        const bool retry_looked_up = seh_lookup_server_actor_ref(syms, out.actor_key, retry_ref, retry_acquired, out);
        if (retry_looked_up && retry_ref.valid != 0 && retry_ref.actor != nullptr) {
            out.actor_found = true;
            seh_invoke_server_loot_on_actor(
                syms, retry_ref.actor, self_player, payload.flags, need_verify_parent, retry_need_verify, out);
            if (!out.executed && retry_need_verify != 0u && out.error_code == 0u) {
                out.error_code = 0xE0000016u;
            }
        }
        if (retry_acquired) {
            seh_release_server_actor_ref(syms, retry_ref);
        }
    }
}

// Executed on the player's BlackSpace Server worker shard via 0x2B38D20 -> 0x2B39120 -> vtable[+0x10].
// Must write *out_err = 0 and return out_err (0x2B39144 dereferences rax).
uint32_t* __fastcall nax_server_loot_callback(void* /*handler*/, uint32_t* out_err, const void* raw_ctx) noexcept {
    if (out_err) {
        *out_err = 0;
    }
    if (g_server_shutdown.load(std::memory_order_acquire) ||
        !g_server_syms_ready.load(std::memory_order_acquire) ||
        !raw_ctx) {
        return out_err;
    }

    void* self_player = nullptr;
    uint32_t magic = 0;
    uint8_t payload_bytes[13] = {};
    if (!seh_parse_server_payload_header(raw_ctx, self_player, magic, payload_bytes)) {
        return out_err;
    }

    if (magic == kNaxServerLootMagic) {
        NaxServerLootPayload payload{};
        std::memcpy(&payload, payload_bytes, sizeof(payload));
        ServerLootOutcome outcome{};
        execute_server_loot_task(g_server_syms, raw_ctx, self_player, payload, outcome);

        if (outcome.actor_key != 0) {
            try {
                auto& fb = server_feedback();
                std::lock_guard<std::mutex> lock(fb.mutex);
                if (outcome.executed && outcome.error_code == 0) {
                    switch (outcome.kind) {
                        case LootActionKind::DeadBody: ++fb.ok_dead; break;
                        case LootActionKind::GroundItem: ++fb.ok_ground; break;
                        case LootActionKind::Gatherable: ++fb.ok_gather; break;
                        case LootActionKind::Critter: ++fb.ok_critter; break;
                        case LootActionKind::None: break;
                    }
                } else if ((!outcome.executed || outcome.error_code != 0) &&
                           fb.failure_count < kMaxServerFeedbackFailures) {
                    fb.failures[fb.failure_count++] = outcome;
                }
            } catch (...) {
            }
        }
    } else if (magic == kNaxServerSellMagic) {
        NaxServerSellPayload req{};
        std::memcpy(&req, payload_bytes, sizeof(req));
        ServerSellOutcome sell_out{};
        execute_server_sell_task(g_server_syms, self_player, req, sell_out);

        if (sell_out.item_key != 0xFFFFu) {
            try {
                auto& fb = server_feedback();
                std::lock_guard<std::mutex> lock(fb.mutex);
                if (sell_out.executed && sell_out.error_code == 0) {
                    if (sell_out.is_camp_donation) {
                        ++fb.ok_donated_items;
                    } else {
                        ++fb.ok_sold_items;
                        fb.ok_sold_silver += sell_out.silver_earned;
                        fb.last_sell_rep_rate = sell_out.rep_rate;
                        fb.last_sell_store_key = sell_out.store_key;
                    }
                } else if (fb.sell_failure_count < kMaxServerFeedbackFailures) {
                    fb.sell_failures[fb.sell_failure_count++] = sell_out;
                }
            } catch (...) {
            }
        }
    } else if (magic == kNaxServerUseBoxMagic) {
        NaxServerUseBoxPayload req{};
        std::memcpy(&req, payload_bytes, sizeof(req));
        ServerUseBoxOutcome use_out{};
        seh_execute_server_use_box(g_server_syms, self_player, req, use_out);

        if (use_out.item_key != 0xFFFFu) {
            try {
                auto& fb = server_feedback();
                std::lock_guard<std::mutex> lock(fb.mutex);
                if (use_out.executed && use_out.error_code == 0) {
                    const uint32_t processed =
                        (use_out.count > 0 && use_out.count <= 999LL)
                            ? static_cast<uint32_t>(use_out.count)
                            : 1u;
                    if (use_out.kind == UseBoxKind::Bird) {
                        fb.ok_butchered_birds += processed;
                    } else if (use_out.kind == UseBoxKind::LootBag) {
                        fb.ok_opened_bags += processed;
                    }
                } else if (fb.use_box_failure_count < kMaxServerFeedbackFailures) {
                    fb.use_box_failures[fb.use_box_failure_count++] = use_out;
                }
            } catch (...) {
            }
        }
    }

    return out_err;
}

bool seh_init_nax_server_handler(const ResolvedSymbols& syms) noexcept {
    if (g_nax_handler_ready.load(std::memory_order_acquire)) {
        return true;
    }
    __try {
        auto get_mgr = reinterpret_cast<FnGetTrocHandlerMgr>(syms.fn_get_troc_handler_mgr);
        auto find_handler = reinterpret_cast<FnFindTrocHandler>(syms.fn_find_troc_handler);
        void* mgr = get_mgr();
        const uint32_t table_ver = *syms.g_troc_handler_table_ver;
        void* real_handler = find_handler(mgr, kOpcodePickUpItemOnceTimer, table_ver);
        if (!real_handler) {
            return false;
        }

        const auto* real_vt = *reinterpret_cast<const uintptr_t* const*>(real_handler);
        const uintptr_t real_vt_va = reinterpret_cast<uintptr_t>(real_vt);
        if (!real_vt || !is_readable_memory_range(real_vt_va, kServerHandlerVtableSlots * sizeof(uintptr_t))) {
            return false;
        }
        uintptr_t real_rtti = 0;
        if (real_vt_va >= sizeof(uintptr_t) &&
            is_readable_memory_range(real_vt_va - sizeof(uintptr_t), sizeof(uintptr_t))) {
            real_rtti = real_vt[-1];
        }
        if (!is_valid_server_timer_handler_vtable(
                real_vt_va, real_rtti, real_vt[2], kServerHandlerVtableSlots,
                syms.module_base, syms.image_size, real_vt[0], real_vt[1], syms.code_base, syms.code_size)) {
            return false;
        }

        // Also resolve official 0x0804 (TrocTrPushCharacterToInventoryOnceTimer) handler.
        // Third-party ASI mods (such as AbyssFortune) may overwrite push_vt[2] or swap push_handler's
        // vtable pointer to a heap-cloned vtable; verify via in-module OR code-section slot0/slot1 check
        // and invoke the AOB/.pdata-verified engine function directly.
        if (syms.fn_server_push_char_timer != 0 &&
            is_in_range(syms.fn_server_push_char_timer, syms.code_base, syms.code_size)) {
            void* push_handler = find_handler(mgr, kOpcodePushCharOnceTimer, table_ver);
            if (push_handler) {
                const auto* push_vt = *reinterpret_cast<const uintptr_t* const*>(push_handler);
                const uintptr_t push_vt_va = reinterpret_cast<uintptr_t>(push_vt);
                if (push_vt && is_readable_memory_range(push_vt_va, 3u * sizeof(uintptr_t))) {
                    uintptr_t push_rtti = 0;
                    if (push_vt_va >= sizeof(uintptr_t) &&
                        is_readable_memory_range(push_vt_va - sizeof(uintptr_t), sizeof(uintptr_t))) {
                        push_rtti = push_vt[-1];
                    }
                    if (is_valid_server_timer_handler_vtable(
                            push_vt_va, push_rtti, push_vt[2], 3u,
                            syms.module_base, syms.image_size, push_vt[0], push_vt[1], syms.code_base, syms.code_size)) {
                        g_push_char_timer_fn.store(syms.fn_server_push_char_timer, std::memory_order_release);
                        g_push_char_timer_handler.store(push_handler, std::memory_order_release);
                    }
                }
            }
        }

        // Preserve MSVC RTTI CompleteObjectLocator at vtable[-1] only when it points inside CrimsonDesert.exe.
        g_nax_handler_vtable_storage[0] =
            is_in_module(real_rtti, syms.module_base, syms.image_size) ? real_rtti : 0u;
        std::memcpy(g_nax_handler_vtable_storage + 1, real_vt, kServerHandlerVtableSlots * sizeof(uintptr_t));
        g_nax_handler_vtable_storage[1 + 2] = reinterpret_cast<uintptr_t>(&nax_server_loot_callback); // slot +0x10

        std::memcpy(g_nax_handler_storage, real_handler, sizeof(g_nax_handler_storage));
        const uintptr_t custom_vt_va = reinterpret_cast<uintptr_t>(g_nax_handler_vtable_storage + 1);
        std::memcpy(g_nax_handler_storage, &custom_vt_va, sizeof(custom_vt_va));

        g_nax_handler_ready.store(true, std::memory_order_release);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_dispatch_server_direct_loot(const ResolvedSymbols& syms, uint32_t self_actor_key,
    uint32_t self_session_id, uint32_t target_actor_key, LootActionKind kind, uint16_t gimmick_key,
    uint8_t flags = 0u) noexcept {
    __try {
        const bool can_kind = (kind == LootActionKind::Critter)
            ? syms.can_loot_critters()
            : (syms.can_post_server_tasks() && syms.can_resolve_server_actors());
        if (!can_kind || self_actor_key == 0 || self_session_id == 0 || target_actor_key == 0) {
            return false;
        }
        if (!seh_init_nax_server_handler(syms)) {
            return false;
        }
        if (kind == LootActionKind::Critter && g_push_char_timer_handler.load(std::memory_order_acquire) == nullptr) {
            return false;
        }
        void* server_net = *syms.g_server_net;
        if (!server_net) {
            return false;
        }

        auto alloc_task = reinterpret_cast<FnAllocServerTimerTask>(syms.fn_alloc_server_timer_task);
        auto post_pkt = reinterpret_cast<FnPostServerTimerPacket>(syms.fn_post_server_timer_packet);

        const NaxServerLootPayload payload = make_server_loot_payload(target_actor_key, kind, gimmick_key, flags);
        void* task = alloc_task(nullptr, sizeof(payload));
        if (!task) {
            return false;
        }

        auto* t = reinterpret_cast<uint8_t*>(task);
        void* payload_buf = *reinterpret_cast<void**>(t + 0x70);
        if (!payload_buf) {
            return false;
        }

        void* custom_handler = g_nax_handler_storage;
        *reinterpret_cast<uint32_t*>(t + 0x30) = 1;
        *reinterpret_cast<uint32_t*>(t + 0x40) = 0;
        *reinterpret_cast<uint64_t*>(t + 0x48) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x50) = self_actor_key;
        *reinterpret_cast<uint32_t*>(t + 0x54) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x58) = self_session_id;
        *reinterpret_cast<void**>(t + 0x60) = custom_handler;
        *reinterpret_cast<uint16_t*>(t + 0x68) = static_cast<uint16_t>(sizeof(payload));
        t[0x78] = 1;

        std::memcpy(payload_buf, &payload, sizeof(payload));

        // Force-queue (arg4 = 1) so Server::postTimerPacket enqueues onto the player's server shard (0x90100000).
        post_pkt(server_net, task, custom_handler, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_dispatch_server_sell(const ResolvedSymbols& syms, uint32_t self_actor_key,
    uint32_t self_session_id, uint16_t slot_no, uint16_t item_key, int64_t expected_count, uint8_t flags) noexcept {
    __try {
        if (!syms.can_auto_sell() || self_actor_key == 0 || self_session_id == 0 ||
            slot_no == 0xFFFFu || item_key == 0xFFFFu || expected_count <= 0) {
            return false;
        }
        if (!seh_init_nax_server_handler(syms)) {
            return false;
        }
        void* server_net = *syms.g_server_net;
        if (!server_net) {
            return false;
        }

        auto alloc_task = reinterpret_cast<FnAllocServerTimerTask>(syms.fn_alloc_server_timer_task);
        auto post_pkt = reinterpret_cast<FnPostServerTimerPacket>(syms.fn_post_server_timer_packet);

        const uint32_t count_low = static_cast<uint32_t>(expected_count & 0xFFFFFFFFULL);
        const NaxServerSellPayload payload = make_server_sell_payload(slot_no, item_key, count_low, flags);
        void* task = alloc_task(nullptr, sizeof(payload));
        if (!task) {
            return false;
        }

        auto* t = reinterpret_cast<uint8_t*>(task);
        void* payload_buf = *reinterpret_cast<void**>(t + 0x70);
        if (!payload_buf) {
            return false;
        }

        void* custom_handler = g_nax_handler_storage;
        *reinterpret_cast<uint32_t*>(t + 0x30) = 1;
        *reinterpret_cast<uint32_t*>(t + 0x40) = 0;
        *reinterpret_cast<uint64_t*>(t + 0x48) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x50) = self_actor_key;
        *reinterpret_cast<uint32_t*>(t + 0x54) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x58) = self_session_id;
        *reinterpret_cast<void**>(t + 0x60) = custom_handler;
        *reinterpret_cast<uint16_t*>(t + 0x68) = static_cast<uint16_t>(sizeof(payload));
        t[0x78] = 1;

        std::memcpy(payload_buf, &payload, sizeof(payload));
        post_pkt(server_net, task, custom_handler, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_dispatch_server_use_box(const ResolvedSymbols& syms, uint32_t self_actor_key, uint32_t self_session_id,
    uint16_t slot_no, uint16_t item_key, uint32_t item_use_idx, uint8_t flags) noexcept {
    if (!seh_init_nax_server_handler(syms)) {
        return false;
    }
    __try {
        if (!syms.can_use_random_box() || self_actor_key == 0 || slot_no == 0xFFFFu ||
            item_key == 0xFFFFu || item_use_idx == kInvalidItemUseIdx) {
            return false;
        }
        void* server_net = *syms.g_server_net;
        if (!server_net) {
            return false;
        }
        auto alloc_task = reinterpret_cast<FnAllocServerTimerTask>(syms.fn_alloc_server_timer_task);
        auto post_pkt = reinterpret_cast<FnPostServerTimerPacket>(syms.fn_post_server_timer_packet);
        void* custom_handler = g_nax_handler_storage;
        const NaxServerUseBoxPayload payload = make_server_use_box_payload(slot_no, item_key, item_use_idx, flags);

        void* task = alloc_task(nullptr, static_cast<uint32_t>(sizeof(payload)));
        if (!task) {
            return false;
        }
        auto* t = reinterpret_cast<uint8_t*>(task);
        void* payload_buf = *reinterpret_cast<void**>(t + 0x70);
        if (!payload_buf) {
            return false;
        }
        *reinterpret_cast<uint32_t*>(t + 0x50) = self_actor_key;
        *reinterpret_cast<uint32_t*>(t + 0x54) = 0;
        *reinterpret_cast<uint32_t*>(t + 0x58) = self_session_id;
        *reinterpret_cast<void**>(t + 0x60) = custom_handler;
        *reinterpret_cast<uint16_t*>(t + 0x68) = static_cast<uint16_t>(sizeof(payload));
        t[0x78] = 1;

        std::memcpy(payload_buf, &payload, sizeof(payload));
        post_pkt(server_net, task, custom_handler, 1);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool GameBridge::initialize(uintptr_t module_base) {
    syms_ = ResolvedSymbols{};
    syms_.module_base = module_base;

    SectionSpan code{};
    if (!find_loaded_pe_primary_code_section(module_base, code)) {
        Logger::instance().error("Failed to locate primary executable code section in CrimsonDesert.exe.");
        return false;
    }
    syms_.image_size = code.image_size;
    syms_.code_base = code.base_va;
    syms_.code_size = code.size;
    Logger::instance().info("Scanning primary code section '%s': base=0x%llX rva=0x%X size=0x%zX imageSize=0x%X",
        code.name, static_cast<unsigned long long>(code.base_va), code.rva, code.size, code.image_size);

    auto valid_data = [&](uintptr_t va) noexcept -> bool {
        return is_in_module(va, module_base, code.image_size);
    };
    auto valid_fn = [&](uintptr_t va) noexcept -> bool {
        return is_in_span(va, code);
    };

    size_t off = 0;

    // 1. GameClient & default search radius (from ClientInteractionActorComponent::findManualTarget)
    const auto pat_game_client = parse_aob(
        "48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00 48 8B 01 48 8D 4D 80 48 89 4C 24 70 C7 44 24 78 00 00 00 00");
    if (find_aob_unique_readable(code.data, code.size, pat_game_client, off)) {
        uintptr_t va = 0;
        const uint8_t op_mov_rax[] = {0x48, 0x8B, 0x05};
        if (seh_resolve_rip_checked(code.data + off, code.base_va + off, op_mov_rax, sizeof(op_mov_rax), 3, 7, va) &&
            valid_data(va)) {
            syms_.g_game_client = reinterpret_cast<void**>(va);
            Logger::instance().info("Resolved g_game_client RVA=0x%llX", static_cast<unsigned long long>(va - module_base));
        } else {
            Logger::instance().error("Rejected invalid or out-of-module g_game_client VA=0x%llX", static_cast<unsigned long long>(va));
        }

        // Search forward up to 80 bytes for vmovss xmm0, [rip+disp32] (C5 FA 10 05)
        const auto pat_radius = parse_aob("C5 FA 10 05 ?? ?? ?? ??");
        size_t roff = 0;
        if (off + 80 <= code.size && find_aob_unique_readable(code.data + off, 80, pat_radius, roff)) {
            uintptr_t rva = 0;
            const uint8_t op_vmovss[] = {0xC5, 0xFA, 0x10, 0x05};
            if (seh_resolve_rip_checked(code.data + off + roff, code.base_va + off + roff, op_vmovss, sizeof(op_vmovss), 4, 8, rva) &&
                valid_data(rva)) {
                syms_.g_default_search_radius = reinterpret_cast<float*>(rva);
                Logger::instance().info("Resolved g_default_search_radius RVA=0x%llX",
                    static_cast<unsigned long long>(rva - module_base));
            }
        }
    } else {
        Logger::instance().error("AOB failed: g_game_client (findManualTarget).");
    }

    // 2. sendLootingDropFromDeadBodyReq (opcode 0x0B8C in v1.0.0.3999) & g_client_net
    const auto pat_dead_loot = parse_aob("B9 8C 0B 00 00 66 89 4D 90 88 45 92");
    if (find_aob_unique_readable(code.data, code.size, pat_dead_loot, off)) {
        const uint8_t prologue[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x18, 0x89, 0x54, 0x24, 0x10};
        uintptr_t fn_va = find_prologue_backwards(code, off, 0x200, prologue, sizeof(prologue));
        if (!valid_fn(fn_va)) {
            fn_va = find_function_entry_pdata(code.base_va + off, module_base, code);
        }
        if (valid_fn(fn_va)) {
            syms_.fn_send_dead_body_loot = fn_va;
            Logger::instance().info("Resolved fn_send_dead_body_loot RVA=0x%llX",
                static_cast<unsigned long long>(fn_va - module_base));
        }
        // g_client_net is at +0x14 (48 8B 0D disp32)
        const uint8_t mov_rcx_rip[] = {0x48, 0x8B, 0x0D};
        uintptr_t net_va = 0;
        if (off + 0x1B <= code.size &&
            seh_resolve_rip_checked(code.data + off + 0x14, code.base_va + off + 0x14, mov_rcx_rip, sizeof(mov_rcx_rip), 3, 7, net_va) &&
            valid_data(net_va)) {
            syms_.g_client_net = reinterpret_cast<void**>(net_va);
            Logger::instance().info("Resolved g_client_net RVA=0x%llX",
                static_cast<unsigned long long>(net_va - module_base));
        }
    } else {
        Logger::instance().warn("AOB failed: sendLootingDropFromDeadBodyReq.");
    }

    // 3. ServerGimmickActorComponent::pickUpItem (0x080E timer block + gimmick static info lookups)
    const auto pat_pickup_0x80e = parse_aob(
        "41 BC 0E 08 00 00 66 44 89 65 AF C6 45 B1 FF 44 88 7D B2 48 8B 43 08 8B 48 60 89 4D B3 66 C7 45 B7 01 01 C6 45 B9 00");
    if (find_aob_unique_readable(code.data, code.size, pat_pickup_0x80e, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_call[] = {0xE8};
        const uint8_t op_mov_r8d[] = {0x44, 0x8B, 0x05};
        const uint8_t op_mov_rax[] = {0x48, 0x8B, 0x05};
        uintptr_t fn_get = 0, tbl_ver = 0, fn_find = 0, srv_net = 0, fn_alloc = 0;
        if (off + 0x60 <= code.size &&
            seh_resolve_rip_checked(p + 0x30, va + 0x30, op_call, sizeof(op_call), 1, 5, fn_get) &&
            seh_resolve_rip_checked(p + 0x38, va + 0x38, op_mov_r8d, sizeof(op_mov_r8d), 3, 7, tbl_ver) &&
            seh_resolve_rip_checked(p + 0x3F, va + 0x3F, op_call, sizeof(op_call), 1, 5, fn_find) &&
            seh_resolve_rip_checked(p + 0x47, va + 0x47, op_mov_rax, sizeof(op_mov_rax), 3, 7, srv_net) &&
            seh_resolve_rip_checked(p + 0x5B, va + 0x5B, op_call, sizeof(op_call), 1, 5, fn_alloc)) {
            if (valid_fn(fn_get) && valid_data(tbl_ver) && valid_fn(fn_find) && valid_data(srv_net) && valid_fn(fn_alloc)) {
                syms_.fn_get_troc_handler_mgr = fn_get;
                syms_.g_troc_handler_table_ver = reinterpret_cast<uint32_t*>(tbl_ver);
                syms_.fn_find_troc_handler = fn_find;
                syms_.g_server_net = reinterpret_cast<void**>(srv_net);
                syms_.fn_alloc_server_timer_task = fn_alloc;
                Logger::instance().info("Resolved 0x080E timer helpers: getMgr=0x%llX find=0x%llX alloc=0x%llX serverNet=0x%llX",
                    static_cast<unsigned long long>(fn_get - module_base),
                    static_cast<unsigned long long>(fn_find - module_base),
                    static_cast<unsigned long long>(fn_alloc - module_base),
                    static_cast<unsigned long long>(srv_net - module_base));
            } else {
                Logger::instance().error("Rejected out-of-bounds 0x080E timer helper targets.");
            }
        } else {
            Logger::instance().warn("Opcode verification failed for 0x080E timer helpers.");
        }

        // Walk back to ServerGimmickActorComponent::pickUpItem prologue (0x2EE0B20)
        const uint8_t pickup_prologue[] = {
            0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18,
            0x48, 0x89, 0x7C, 0x24, 0x20, 0x55, 0x41, 0x54, 0x41, 0x55,
            0x41, 0x56, 0x41, 0x57, 0x48, 0x8D, 0x6C, 0x24, 0xD1
        };
        uintptr_t pickup_fn_va = find_prologue_backwards(code, off, 0x240, pickup_prologue, sizeof(pickup_prologue));
        bool pickup_used_pdata = false;
        if (!valid_fn(pickup_fn_va)) {
            pickup_fn_va = find_function_entry_pdata(code.base_va + off, module_base, code);
            pickup_used_pdata = valid_fn(pickup_fn_va);
        }
        if (valid_fn(pickup_fn_va)) {
            syms_.fn_server_gimmick_pickup = pickup_fn_va;
            Logger::instance().info("Resolved fn_server_gimmick_pickup RVA=0x%llX%s",
                static_cast<unsigned long long>(pickup_fn_va - module_base),
                pickup_used_pdata ? " (via .pdata; prologue hooked by another mod)" : "");
        } else {
            Logger::instance().warn("Failed to locate fn_server_gimmick_pickup prologue.");
        }

        // Walk back to gimmick itemData/staticInfo check inside the same function (0x2EE0B72)
        const uint8_t check_hdr[] = {0x48, 0x8B, 0x83, 0xC0, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x74};
        const uintptr_t check_va = find_prologue_backwards(code, off, 0x240, check_hdr, sizeof(check_hdr));
        if (check_va) {
            const size_t coff = static_cast<size_t>(check_va - code.base_va);
            const uint8_t* cp = code.data + coff;
            const uint8_t op_cmp_rax[] = {0x48, 0x39, 0x05};
            const uint8_t op_mov_rcx[] = {0x48, 0x8B, 0x0D};
            uintptr_t empty_item = 0, gimmick_mgr = 0, fn_lookup = 0, def_gimmick = 0, fn_drop1 = 0, fn_drop2 = 0;
            if (coff + 0x72 <= code.size &&
                seh_resolve_rip_checked(cp + 0x0C, check_va + 0x0C, op_cmp_rax, sizeof(op_cmp_rax), 3, 7, empty_item) &&
                seh_resolve_rip_checked(cp + 0x2A, check_va + 0x2A, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, gimmick_mgr) &&
                seh_resolve_rip_checked(cp + 0x31, check_va + 0x31, op_call, sizeof(op_call), 1, 5, fn_lookup) &&
                seh_resolve_rip_checked(cp + 0x36, check_va + 0x36, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, def_gimmick) &&
                seh_resolve_rip_checked(cp + 0x44, check_va + 0x44, op_call, sizeof(op_call), 1, 5, fn_drop1) &&
                seh_resolve_rip_checked(cp + 0x6D, check_va + 0x6D, op_call, sizeof(op_call), 1, 5, fn_drop2)) {
                if (valid_data(empty_item) && valid_data(gimmick_mgr) && valid_fn(fn_lookup) &&
                    valid_data(def_gimmick) && valid_fn(fn_drop1) && valid_fn(fn_drop2)) {
                    syms_.g_empty_item_data = reinterpret_cast<void**>(empty_item);
                    syms_.g_gimmick_static_info_mgr = reinterpret_cast<void**>(gimmick_mgr);
                    syms_.fn_lookup_gimmick_static_info = fn_lookup;
                    syms_.g_default_gimmick_static_info = reinterpret_cast<void**>(def_gimmick);
                    syms_.fn_gimmick_get_drop_list1 = fn_drop1;
                    syms_.fn_gimmick_get_drop_list2 = fn_drop2;
                    Logger::instance().info("Resolved GimmickStaticInfo helpers: mgr=0x%llX lookup=0x%llX drop1=0x%llX drop2=0x%llX",
                        static_cast<unsigned long long>(gimmick_mgr - module_base),
                        static_cast<unsigned long long>(fn_lookup - module_base),
                        static_cast<unsigned long long>(fn_drop1 - module_base),
                        static_cast<unsigned long long>(fn_drop2 - module_base));
                } else {
                    Logger::instance().error("Rejected out-of-bounds GimmickStaticInfo helper targets.");
                }
            } else {
                Logger::instance().warn("Opcode verification failed for GimmickStaticInfo helpers.");
            }
        }
    } else {
        Logger::instance().warn("AOB failed: ServerGimmick_pickUpItem (0x080E).");
    }

    // 4. Server::postTimerPacket
    const auto pat_post_timer = parse_aob(
        "48 89 5C 24 08 48 89 74 24 20 57 48 83 EC 20 48 8B 7A 38 65 48 8B 04 25 58 00 00 00 48 8B 30 45 8B 50 1C");
    if (find_aob_unique_readable(code.data, code.size, pat_post_timer, off)) {
        const uintptr_t fn_post = code.base_va + off;
        if (valid_fn(fn_post)) {
            syms_.fn_post_server_timer_packet = fn_post;
            Logger::instance().info("Resolved fn_post_server_timer_packet RVA=0x%llX",
                static_cast<unsigned long long>(fn_post - module_base));
        }
    } else {
        Logger::instance().warn("AOB failed: Server_postTimerPacket.");
    }

    // 5. InteractionInfoManager + lookupInteractionInfo (for steal protection & PickUpItem filtering)
    const auto pat_inter_info = parse_aob(
        "41 0F B7 54 24 10 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B6 41 1A 3C 03");
    if (find_aob_unique_readable(code.data, code.size, pat_inter_info, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_mov_rcx[] = {0x48, 0x8B, 0x0D};
        const uint8_t op_call[] = {0xE8};
        uintptr_t inter_mgr = 0, fn_lookup = 0, def_inter = 0;
        if (seh_resolve_rip_checked(p + 0x06, va + 0x06, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, inter_mgr) &&
            seh_resolve_rip_checked(p + 0x0D, va + 0x0D, op_call, sizeof(op_call), 1, 5, fn_lookup) &&
            seh_resolve_rip_checked(p + 0x12, va + 0x12, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, def_inter) &&
            valid_data(inter_mgr) && valid_fn(fn_lookup) && valid_data(def_inter)) {
            syms_.g_interaction_info_mgr = reinterpret_cast<void**>(inter_mgr);
            syms_.fn_lookup_interaction_info = fn_lookup;
            syms_.g_default_interaction_info = reinterpret_cast<void**>(def_inter);
            Logger::instance().info("Resolved InteractionInfo helpers: mgr=0x%llX lookup=0x%llX",
                static_cast<unsigned long long>(inter_mgr - module_base),
                static_cast<unsigned long long>(fn_lookup - module_base));
        } else {
            Logger::instance().error("Rejected invalid or out-of-bounds InteractionInfo helper targets.");
        }
    } else {
        Logger::instance().warn("AOB failed: InteractionInfoManager.");
    }

    // 6. GimmickStaticInfo::getInteractions
    const auto pat_gimmick_inter = parse_aob(
        "0F B7 53 48 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 E8 ?? ?? ?? ?? 48 8B 18 8B 40 08 48 8D 3C C3");
    if (find_aob_unique_readable(code.data, code.size, pat_gimmick_inter, off)) {
        const uint8_t op_call[] = {0xE8};
        uintptr_t fn_get_inter = 0;
        if (seh_resolve_rip_checked(code.data + off + 0x1E, code.base_va + off + 0x1E, op_call, sizeof(op_call), 1, 5, fn_get_inter) &&
            valid_fn(fn_get_inter)) {
            syms_.fn_gimmick_get_interactions = fn_get_inter;
            Logger::instance().info("Resolved fn_gimmick_get_interactions RVA=0x%llX",
                static_cast<unsigned long long>(fn_get_inter - module_base));
        }
    } else {
        Logger::instance().warn("AOB failed: fn_gimmick_get_interactions.");
    }

    // 7. ServerActorManager + ServerActorManager::findActorByKey + ServerLootDropActorComponent::lootDrop + ActorRef::release
    const auto pat_srv_am = parse_aob(
        "44 8B 45 80 48 8D 55 D8 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ?? 90 80 7D E8 00");
    if (find_aob_unique_readable(code.data, code.size, pat_srv_am, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_mov_rcx[] = {0x48, 0x8B, 0x0D};
        const uint8_t op_call[] = {0xE8};
        const uint8_t op_lea_rax[] = {0x48, 0x8D, 0x05};
        uintptr_t srv_am = 0, fn_find_actor = 0, fn_loot_dead = 0, ref_vt = 0, fn_release = 0;
        if (off + 0xFE <= code.size &&
            seh_resolve_rip_checked(p + 0x08, va + 0x08, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, srv_am) &&
            seh_resolve_rip_checked(p + 0x12, va + 0x12, op_call, sizeof(op_call), 1, 5, fn_find_actor) &&
            seh_resolve_rip_checked(p + 0x46, va + 0x46, op_call, sizeof(op_call), 1, 5, fn_loot_dead) &&
            seh_resolve_rip_checked(p + 0xEA, va + 0xEA, op_lea_rax, sizeof(op_lea_rax), 3, 7, ref_vt) &&
            seh_resolve_rip_checked(p + 0xF9, va + 0xF9, op_call, sizeof(op_call), 1, 5, fn_release)) {
            if (valid_data(srv_am) && valid_fn(fn_find_actor) && valid_fn(fn_loot_dead) &&
                valid_data(ref_vt) && valid_fn(fn_release)) {
                syms_.g_server_actor_manager = reinterpret_cast<void***>(srv_am);
                syms_.fn_server_find_actor_by_key = fn_find_actor;
                syms_.fn_server_loot_dead_body = fn_loot_dead;
                syms_.g_actor_ref_dtor_vtable = ref_vt;
                syms_.fn_release_actor_ref = fn_release;
                Logger::instance().info(
                    "Resolved server-direct helpers: actorMgr=0x%llX findActor=0x%llX lootDead=0x%llX refVt=0x%llX releaseRef=0x%llX",
                    static_cast<unsigned long long>(srv_am - module_base),
                    static_cast<unsigned long long>(fn_find_actor - module_base),
                    static_cast<unsigned long long>(fn_loot_dead - module_base),
                    static_cast<unsigned long long>(ref_vt - module_base),
                    static_cast<unsigned long long>(fn_release - module_base));
            } else {
                Logger::instance().error("Rejected out-of-bounds server-direct helper targets.");
            }
        } else {
            Logger::instance().warn("Opcode verification failed for server-direct helpers.");
        }
    } else {
        Logger::instance().warn("AOB failed: ServerActorManager / 0x0BB6 handler.");
    }

    // 8. TrocTrPushCharacterToInventoryOnceTimer (0x0804 at 0x308ABC0) for live insects/butterflies
    const auto pat_push_timer = parse_aob(
        "4C 8B F2 49 8B 78 18 49 8B 18 44 8B 47 03 48 8D 54 24 50 48 8B 0D ?? ?? ?? ?? 48 8B 09 E8 ?? ?? ?? ??");
    if (find_aob_unique_readable(code.data, code.size, pat_push_timer, off)) {
        const uint8_t timer_prologue[] = {
            0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10,
            0x48, 0x89, 0x7C, 0x24, 0x20, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x70
        };
        uintptr_t fn_timer_va = find_prologue_backwards(code, off, 0x30, timer_prologue, sizeof(timer_prologue));
        bool timer_used_pdata = false;
        if (!valid_fn(fn_timer_va)) {
            fn_timer_va = find_function_entry_pdata(code.base_va + off, module_base, code);
            timer_used_pdata = valid_fn(fn_timer_va);
        }
        if (valid_fn(fn_timer_va)) {
            syms_.fn_server_push_char_timer = fn_timer_va;
            Logger::instance().info("Resolved fn_server_push_char_timer (0x0804) RVA=0x%llX%s",
                static_cast<unsigned long long>(fn_timer_va - module_base),
                timer_used_pdata ? " (via .pdata; prologue hooked by another mod)" : "");
        } else {
            Logger::instance().warn("Failed to locate 0x0804 TrocTrPushCharacterToInventoryOnceTimer prologue.");
        }
    } else {
        Logger::instance().warn("AOB failed: TrocTrPushCharacterToInventoryOnceTimer (0x0804).");
    }

    // 9. CharacterStaticInfoManager + lookupCharacterStaticInfo (+0x70 pushToInventoryItemKey for insects/butterflies)
    const auto pat_char_static = parse_aob(
        "8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 0F B7 41 70 66 89 85 D0 01 00 00 B9 FF FF 00 00");
    if (find_aob_unique_readable(code.data, code.size, pat_char_static, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_mov_rcx[] = {0x48, 0x8B, 0x0D};
        const uint8_t op_call[] = {0xE8};
        uintptr_t char_mgr = 0, fn_lookup_char = 0, def_char = 0;
        if (off + 0x16 <= code.size &&
            seh_resolve_rip_checked(p + 0x02, va + 0x02, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, char_mgr) &&
            seh_resolve_rip_checked(p + 0x09, va + 0x09, op_call, sizeof(op_call), 1, 5, fn_lookup_char) &&
            seh_resolve_rip_checked(p + 0x0E, va + 0x0E, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, def_char) &&
            valid_data(char_mgr) && valid_fn(fn_lookup_char) && valid_data(def_char)) {
            syms_.g_character_static_info_mgr = reinterpret_cast<void**>(char_mgr);
            syms_.fn_lookup_character_static_info = fn_lookup_char;
            syms_.g_default_character_static_info = reinterpret_cast<void**>(def_char);
            Logger::instance().info("Resolved CharacterStaticInfo helpers: mgr=0x%llX lookup=0x%llX",
                static_cast<unsigned long long>(char_mgr - module_base),
                static_cast<unsigned long long>(fn_lookup_char - module_base));
        } else {
            Logger::instance().warn("Opcode/bounds verification failed for CharacterStaticInfo helpers.");
        }
    } else {
        Logger::instance().warn("AOB failed: CharacterStaticInfoManager.");
    }

    // 10. ItemStaticInfoManager + lookupItemStaticInfo (+0x3A item rarity grade 0..5)
    const auto pat_item_static = parse_aob(
        "0F B7 51 08 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15 ?? ?? ?? ?? 48 85 C0 48 0F 45 D0 39 5A 7C");
    if (find_aob_unique_readable(code.data, code.size, pat_item_static, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_mov_rcx[] = {0x48, 0x8B, 0x0D};
        const uint8_t op_mov_rdx[] = {0x48, 0x8B, 0x15};
        const uint8_t op_call[] = {0xE8};
        uintptr_t item_mgr = 0, fn_lookup_item = 0, def_item = 0;
        if (off + 0x18 <= code.size &&
            seh_resolve_rip_checked(p + 0x04, va + 0x04, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, item_mgr) &&
            seh_resolve_rip_checked(p + 0x0B, va + 0x0B, op_call, sizeof(op_call), 1, 5, fn_lookup_item) &&
            seh_resolve_rip_checked(p + 0x10, va + 0x10, op_mov_rdx, sizeof(op_mov_rdx), 3, 7, def_item) &&
            valid_data(item_mgr) && valid_fn(fn_lookup_item) && valid_data(def_item)) {
            syms_.g_item_static_info_mgr = reinterpret_cast<void**>(item_mgr);
            syms_.fn_lookup_item_static_info = fn_lookup_item;
            syms_.g_default_item_static_info = reinterpret_cast<void**>(def_item);
            Logger::instance().info("Resolved ItemStaticInfo helpers: mgr=0x%llX lookup=0x%llX",
                static_cast<unsigned long long>(item_mgr - module_base),
                static_cast<unsigned long long>(fn_lookup_item - module_base));
        } else {
            Logger::instance().warn("Opcode/bounds verification failed for ItemStaticInfo helpers.");
        }
    } else {
        Logger::instance().warn("AOB failed: ItemStaticInfoManager.");
    }

    // 11. Auto-Sell pricing, reputation, store lookup, region key, and atomic inventory exchange helpers
    const uint8_t op_call_sell[] = {0xE8};
    const uint8_t op_mov_rcx_sell[] = {0x48, 0x8B, 0x0D};
    const uint8_t op_mov_rdx_sell[] = {0x48, 0x8B, 0x15};

    // 11a. StoreStaticInfoManager + lookupStoreStaticInfo + calcReputationRate (0x251B6A0)
    const auto pat_rep_rate = parse_aob(
        "48 89 5C 24 08 48 89 6C 24 10 56 57 41 56 48 83 EC 70 41 0F B7 D9 0F B7 FA 4C 8B F1 33 F6 41 0F B7 D0 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 15");
    if (find_aob_unique_readable(code.data, code.size, pat_rep_rate, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        uintptr_t store_mgr = 0, fn_lookup_store = 0, def_store = 0;
        if (off + 0x35 <= code.size &&
            valid_fn(va) &&
            seh_resolve_rip_checked(p + 0x22, va + 0x22, op_mov_rcx_sell, sizeof(op_mov_rcx_sell), 3, 7, store_mgr) &&
            seh_resolve_rip_checked(p + 0x29, va + 0x29, op_call_sell, sizeof(op_call_sell), 1, 5, fn_lookup_store) &&
            seh_resolve_rip_checked(p + 0x2E, va + 0x2E, op_mov_rdx_sell, sizeof(op_mov_rdx_sell), 3, 7, def_store) &&
            valid_data(store_mgr) && valid_fn(fn_lookup_store) && valid_data(def_store)) {
            syms_.fn_calc_reputation_rate = va;
            syms_.g_store_static_info_mgr = reinterpret_cast<void**>(store_mgr);
            syms_.fn_lookup_store_static_info = fn_lookup_store;
            syms_.g_default_store_static_info = reinterpret_cast<void**>(def_store);
        }
    }

    // 11b. Item base sell price (0x275DF60) + apply reputation rate (0x2516320)
    const auto pat_base_price = parse_aob(
        "0F B7 57 08 4C 8B C3 48 8B CE E8 ?? ?? ?? ?? 84 C0 74 1B 48 81 FD 40 42 0F 00 74 0E 48 8B 0B 48 8B D5 E8");
    if (find_aob_unique_readable(code.data, code.size, pat_base_price, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        uintptr_t fn_base = 0, fn_apply = 0;
        if (off + 0x27 <= code.size &&
            seh_resolve_rip_checked(p + 0x0A, va + 0x0A, op_call_sell, sizeof(op_call_sell), 1, 5, fn_base) &&
            seh_resolve_rip_checked(p + 0x22, va + 0x22, op_call_sell, sizeof(op_call_sell), 1, 5, fn_apply) &&
            valid_fn(fn_base) && valid_fn(fn_apply)) {
            syms_.fn_item_base_sell_price = fn_base;
            syms_.fn_apply_sell_rate = fn_apply;
        }
    }

    // 11c. Current actor region key (0x24C0F60) & item sell currency (0x2767DF0) & getInventoryComponent (0x2437980)
    const auto pat_region_key = parse_aob(
        "48 89 5C 24 10 48 89 74 24 18 57 48 83 EC 70 48 8B F2 48 8B D9 4C 8B 41 08 49 8B 80 88 00 00 00 80 78 01 01 75 48");
    if (find_aob_unique_readable(code.data, code.size, pat_region_key, off) && valid_fn(code.base_va + off)) {
        syms_.fn_get_actor_region_key = code.base_va + off;
    }

    const auto pat_sell_curr = parse_aob(
        "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 41 56 48 83 EC 20 48 8B 99 98 01 00 00 4D 8B F0 8B 81 A0 01 00 00 48 8D 0C 40 48 8D 3C CB 48 3B DF 74 54 0F B7 F2");
    if (find_aob_unique_readable(code.data, code.size, pat_sell_curr, off) && valid_fn(code.base_va + off)) {
        syms_.fn_get_item_sell_currency = code.base_va + off;
    }

    const auto pat_inv_comp = parse_aob("49 8B CF E8 ?? ?? ?? ?? 48 89 45 B8 48 85 C0 0F 85 ?? 00 00 00 8B 05");
    if (find_aob_unique_readable(code.data, code.size, pat_inv_comp, off)) {
        uintptr_t fn_inv = 0;
        if (off + 8 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 3, code.base_va + off + 3, op_call_sell, sizeof(op_call_sell), 1, 5, fn_inv) &&
            valid_fn(fn_inv)) {
            syms_.fn_get_inv_comp = fn_inv;
        }
    }

    // 11d. TLS transaction pool begin (0x300E450), Item ctor/dtor (0x275BDB0 / 0x275D510), AddEntry (0x5AD4A0 / 0x2601DF0),
    //      and atomic ServerInventoryExchange (0x2B46420)
    const auto pat_tx_begin = parse_aob(
        "41 BE 60 02 00 00 48 8D 94 24 60 01 00 00 49 8B 0C 1E E8 ?? ?? ?? ?? 90 49 8B 0C 1E 44 89 A9 70 02 00 00");
    if (find_aob_unique_readable(code.data, code.size, pat_tx_begin, off)) {
        uintptr_t fn_tx = 0;
        if (off + 0x17 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 0x12, code.base_va + off + 0x12, op_call_sell, sizeof(op_call_sell), 1, 5, fn_tx) &&
            valid_fn(fn_tx)) {
            syms_.fn_tls_tx_begin = fn_tx;
        }
    }

    const auto pat_create_item = parse_aob(
        "4C 8B 84 24 30 01 00 00 48 8D 94 24 30 05 00 00 48 8D 8C 24 30 02 00 00 E8 ?? ?? ?? ?? 90 48 8B D0 48 8B BC 24 80 01 00 00 48 8B CF E8 ?? ?? ?? ?? 90 48 8D 8C 24 30 02 00 00 E8");
    if (find_aob_unique_readable(code.data, code.size, pat_create_item, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        uintptr_t fn_ctor = 0, fn_dtor = 0;
        if (off + 0x3F <= code.size &&
            seh_resolve_rip_checked(p + 0x18, va + 0x18, op_call_sell, sizeof(op_call_sell), 1, 5, fn_ctor) &&
            seh_resolve_rip_checked(p + 0x3A, va + 0x3A, op_call_sell, sizeof(op_call_sell), 1, 5, fn_dtor) &&
            valid_fn(fn_ctor) && valid_fn(fn_dtor)) {
            syms_.fn_create_item = fn_ctor;
            syms_.fn_destroy_item = fn_dtor;
        }
    }

    const auto pat_add_entry = parse_aob(
        "C6 84 24 B0 01 00 00 12 48 8D 8C 24 E0 01 00 00 E8 ?? ?? ?? ?? 90 48 8B D3 48 8D 8C 24 B0 01 00 00 E8");
    if (find_aob_unique_readable(code.data, code.size, pat_add_entry, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        uintptr_t fn_rst = 0, fn_emb = 0;
        if (off + 0x26 <= code.size &&
            seh_resolve_rip_checked(p + 0x10, va + 0x10, op_call_sell, sizeof(op_call_sell), 1, 5, fn_rst) &&
            seh_resolve_rip_checked(p + 0x21, va + 0x21, op_call_sell, sizeof(op_call_sell), 1, 5, fn_emb) &&
            valid_fn(fn_rst) && valid_fn(fn_emb)) {
            syms_.fn_reset_add_entry = fn_rst;
            syms_.fn_embed_item_add_entry = fn_emb;
        }
    }

    const auto pat_inv_exchange = parse_aob(
        "48 8D 94 24 00 03 00 00 48 8B 8C 24 B0 00 00 00 E8 ?? ?? ?? ?? 48 8B C8 E8 ?? ?? ?? ?? C6 44 24 68 01 C6 44 24 60 01 66 C7 44 24 58 FF FF C6 44 24 48 00 66 C7 44 24 40 02 00");
    if (find_aob_unique_readable(code.data, code.size, pat_inv_exchange, off)) {
        uintptr_t fn_ex = 0;
        if (off + 0x81 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 0x7C, code.base_va + off + 0x7C, op_call_sell, sizeof(op_call_sell), 1, 5, fn_ex) &&
            valid_fn(fn_ex)) {
            syms_.fn_server_inv_exchange = fn_ex;
        }
    }

    if (syms_.can_auto_sell()) {
        Logger::instance().info(
            "Resolved Auto-Sell helpers: storeMgr=0x%llX repRate=0x%llX basePrice=0x%llX applyRate=0x%llX invExch=0x%llX",
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(syms_.g_store_static_info_mgr) - module_base),
            static_cast<unsigned long long>(syms_.fn_calc_reputation_rate - module_base),
            static_cast<unsigned long long>(syms_.fn_item_base_sell_price - module_base),
            static_cast<unsigned long long>(syms_.fn_apply_sell_rate - module_base),
            static_cast<unsigned long long>(syms_.fn_server_inv_exchange - module_base));
    } else {
        Logger::instance().warn("One or more Auto-Sell AOBs did not resolve; Auto-Sell remains disabled.");
    }

    // 12. MissionStaticInfo manager (0x73F3BF0) for active quest required item protection during Auto-Sell.
    const auto pat_mission_mgr = parse_aob(
        "8B A9 E8 02 00 00 8B D3 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F");
    if (find_aob_unique_readable(code.data, code.size, pat_mission_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_mis[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 15 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 8, code.base_va + off + 8, op_mov_rcx_mis, sizeof(op_mov_rcx_mis), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_mission_static_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved MissionStaticInfo mgr RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_mission_static_info_mgr) {
        Logger::instance().warn("MissionStaticInfo AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 13. CommonLootDropActorComponent::hasLootableDrop (0x2458630) + actor read-lock helper (0x3F0370)
    // Verified at ClientInteraction 0x00B6EC08 (and identical server call at 0x0309096B): handles primary
    // drops (+0x58/+0x60), sub-item drops (+0x48/+0x50), lazy-rolled carcasses (+0x6C == 0), and loot rights (+0x18).
    const auto pat_has_lootable = parse_aob(
        "49 8B 45 68 48 8B 98 C8 00 00 00 48 85 DB 74 ?? 49 8B 55 08 48 8D 8D ?? ?? 00 00 E8 ?? ?? ?? ?? 90 4C 89 7C 24 58 44 89 7C 24 60 4C 8D 44 24 58 33 D2 48 8B CB E8");
    if (find_aob_unique_readable(code.data, code.size, pat_has_lootable, off)) {
        const uint8_t* p = code.data + off;
        const uintptr_t va = code.base_va + off;
        const uint8_t op_call_hl[] = {0xE8};
        uintptr_t fn_lock = 0, fn_has = 0;
        if (off + 0x3A <= code.size &&
            seh_resolve_rip_checked(p + 0x1B, va + 0x1B, op_call_hl, sizeof(op_call_hl), 1, 5, fn_lock) &&
            seh_resolve_rip_checked(p + 0x35, va + 0x35, op_call_hl, sizeof(op_call_hl), 1, 5, fn_has) &&
            valid_fn(fn_lock) && valid_fn(fn_has)) {
            syms_.fn_actor_read_lock = fn_lock;
            syms_.fn_has_lootable_drop = fn_has;
            Logger::instance().info("Resolved dead-body loot check helpers: readLock=0x%llX hasLootableDrop=0x%llX",
                static_cast<unsigned long long>(fn_lock - module_base),
                static_cast<unsigned long long>(fn_has - module_base));
        } else {
            Logger::instance().warn("Opcode/bounds verification failed for hasLootableDrop helpers; using raw fallback.");
        }
    } else {
        Logger::instance().warn("AOB failed: hasLootableDrop; falling back to raw primary + sub-item drop scan.");
    }

    // 14. ConditionInfoManager (0x73F2898) for MissionStaticInfo +0x1A8 objective item requirements
    // (e.g. Turnuli_4 "Refine the Bekker Shield" -> ConditionData_GameEventParam ItemKey(Old_Wood_OneHandShield)).
    const auto pat_cond_mgr = parse_aob(
        "80 3B 37 0F 85 ?? ?? ?? ?? 0F B7 53 06 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 66 89 7C 24 20 48 83 C1 10");
    if (find_aob_unique_readable(code.data, code.size, pat_cond_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_cond[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 20 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 13, code.base_va + off + 13, op_mov_rcx_cond, sizeof(op_mov_rcx_cond), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_condition_static_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved ConditionInfoManager RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_condition_static_info_mgr) {
        Logger::instance().warn("ConditionInfoManager AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 15. DropSetInfoManager (0x73F6468) for items granted by earlier steps of a still-active accepted quest
    // (e.g. Turnuli_2 granting Bekker Shield + Wood x10 needed to complete Turnuli_4).
    const auto pat_dropset_mgr = parse_aob(
        "8B 41 58 48 8D 34 47 48 3B FE 74 ?? 0F B7 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 4C 8B 05 ?? ?? ?? ?? 48 85 C0 4C 0F 45 C0 49 83 C0 18");
    if (find_aob_unique_readable(code.data, code.size, pat_dropset_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_ds[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 22 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 15, code.base_va + off + 15, op_mov_rcx_ds, sizeof(op_mov_rcx_ds), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_dropset_static_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved DropSetInfoManager RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_dropset_static_info_mgr) {
        Logger::instance().warn("DropSetInfoManager AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 16. MultiChangeInfoManager (0x73F63F0) for crafting/cooking (uint8 ev=0x06) and base-refining (uint8 ev=0x5D) ingredients
    // required by active in-journal quests (e.g. Clear Soup ingredients, Turnuli_4 Bekker Shield, NobleCure).
    const auto pat_mc_mgr = parse_aob(
        "48 8B 0D ?? ?? ?? ?? C5 F8 77 E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 51 38 44 8B 41 40 49 C1 E0 05 4C 03 C2");
    if (find_aob_unique_readable(code.data, code.size, pat_mc_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_mc[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 7 <= code.size &&
            seh_resolve_rip_checked(code.data + off, code.base_va + off, op_mov_rcx_mc, sizeof(op_mov_rcx_mc), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_multichange_static_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved MultiChangeInfoManager RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_multichange_static_info_mgr) {
        Logger::instance().warn("MultiChangeInfoManager AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 16b. ItemGroupInfoManager (0x73F2150) for expanding MultiChangeInfo +0x48/_materialGroupList (stride 0x18)
    // category/group cooking and crafting ingredients (e.g. Clear Soup groups 99 and 125 -> 15 reagents).
    const auto pat_item_group_mgr = parse_aob(
        "48 8B 45 48 41 0F B7 14 07 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 71 48 8B 41 50");
    if (find_aob_unique_readable(code.data, code.size, pat_item_group_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_ig[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 16 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 9, code.base_va + off + 9, op_mov_rcx_ig, sizeof(op_mov_rcx_ig), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_item_group_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved ItemGroupInfoManager RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_item_group_info_mgr) {
        Logger::instance().warn("ItemGroupInfoManager AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 17. TribeInfoManager (0x73F2198) for distinguishing live catchable birds (TribeInfo + 0x15 _isBird != 0)
    // from insects and other land critters. Resolved uniquely from CharacterInfo::_tribeInfoWrapper deserializer.
    const auto pat_tribe_mgr = parse_aob(
        "48 8D 57 72 48 8B CB E8 ?? ?? ?? ?? 84 C0 75 0C 48 8D 0D ?? ?? ?? ?? E9 ?? ?? ?? ?? 48 8D 57 74 48 8B CB E8");
    if (find_aob_unique_readable(code.data, code.size, pat_tribe_mgr, off)) {
        static constexpr uint8_t op_call_tribe[1] = {0xE8};
        static constexpr uint8_t op_mov_r9_tribe[3] = {0x4C, 0x8B, 0x0D};
        uintptr_t fn_va = 0;
        if (off + 40 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 35, code.base_va + off + 35, op_call_tribe, 1, 1, 5, fn_va) &&
            is_in_span(fn_va, code)) {
            const size_t fn_off = static_cast<size_t>(fn_va - code.base_va);
            uintptr_t mgr_va = 0;
            if (fn_off + 0x48 <= code.size &&
                seh_resolve_rip_checked(code.data + fn_off + 0x41, code.base_va + fn_off + 0x41,
                    op_mov_r9_tribe, sizeof(op_mov_r9_tribe), 3, 7, mgr_va) &&
                is_in_module(mgr_va, module_base, syms_.image_size)) {
                syms_.g_tribe_info_mgr = reinterpret_cast<void**>(mgr_va);
                Logger::instance().info("Resolved TribeInfoManager RVA=0x%llX",
                    static_cast<unsigned long long>(mgr_va - module_base));
            }
        }
    }
    if (!syms_.g_tribe_info_mgr) {
        Logger::instance().warn("TribeInfoManager AOB did not resolve; critter catching will fail closed when LootBirds=0.");
    }

    // 18. StageInfoManager (0x73F3E88) for resolving world coordinates of nearby untaken quests
    // when MissionStaticInfo +0xFC direct coordinates are zero.
    const auto pat_stage_mgr = parse_aob(
        "C4 00 00 00 41 8B 56 50 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F");
    if (find_aob_unique_readable(code.data, code.size, pat_stage_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_stage[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 15 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 8, code.base_va + off + 8, op_mov_rcx_stage, sizeof(op_mov_rcx_stage), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_stage_info_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved StageInfoManager RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_stage_info_mgr) {
        Logger::instance().warn("StageInfoManager AOB did not resolve; nearby untaken quest guard will use direct MissionStaticInfo coordinates only.");
    }

    // 19. ItemUseInfoManager (0x73F7A10) + lookupItemUseInfo (0x737380) for resolving ItemUseData_RandomBox
    // entries used by Auto-Butcher Birds and Auto-Open Satchels/Bags.
    const auto pat_use_mgr = parse_aob(
        "41 8B 17 48 8B 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 48 8B 0D ?? ?? ?? ?? 48 85 C0 48 0F 45 C8 48 8B 41 10 0F B6 48 18 83 F9 14");
    if (find_aob_unique_readable(code.data, code.size, pat_use_mgr, off)) {
        static constexpr uint8_t op_mov_rcx_um[3] = {0x48, 0x8B, 0x0D};
        static constexpr uint8_t op_call_um[1] = {0xE8};
        uintptr_t mgr_va = 0;
        uintptr_t fn_va = 0;
        if (off + 15 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 3, code.base_va + off + 3, op_mov_rcx_um, sizeof(op_mov_rcx_um), 3, 7, mgr_va) &&
            seh_resolve_rip_checked(code.data + off + 10, code.base_va + off + 10, op_call_um, sizeof(op_call_um), 1, 5, fn_va) &&
            valid_data(mgr_va) && valid_fn(fn_va)) {
            syms_.g_item_use_info_mgr = reinterpret_cast<void**>(mgr_va);
            syms_.fn_lookup_item_use_info = fn_va;
            Logger::instance().info("Resolved ItemUseInfoManager RVA=0x%llX lookup=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base),
                static_cast<unsigned long long>(fn_va - module_base));
        }
    }
    if (!syms_.g_item_use_info_mgr || syms_.fn_lookup_item_use_info == 0) {
        Logger::instance().warn("ItemUseInfoManager AOB did not resolve; Auto-Butcher Birds and Auto-Open Loot Bags will remain disabled.");
    }

    // 20. ServerInventoryActorComponent::useRandomBox (0x2F954C0) called from useItem switch case 2 (ItemUseData_RandomBox).
    const auto pat_use_rb = parse_aob(
        "48 8B 85 B8 01 00 00 48 89 44 24 38 66 89 5C 24 30 48 8B 85 98 01 00 00 48 8B 00 48 89 44 24 28 66 89 74 24 20 45 8B 0F 44 0F B7 C7 48 8D 95 E4 00 00 00 49 8B CD E8");
    if (find_aob_unique_readable(code.data, code.size, pat_use_rb, off)) {
        static constexpr uint8_t op_call_rb[1] = {0xE8};
        uintptr_t fn_va = 0;
        if (off + 59 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 54, code.base_va + off + 54, op_call_rb, sizeof(op_call_rb), 1, 5, fn_va) &&
            valid_fn(fn_va)) {
            syms_.fn_server_use_random_box = fn_va;
            Logger::instance().info("Resolved fn_server_use_random_box RVA=0x%llX",
                static_cast<unsigned long long>(fn_va - module_base));
        }
    }
    if (syms_.fn_server_use_random_box == 0) {
        Logger::instance().warn("ServerInventoryActorComponent::useRandomBox AOB did not resolve; Auto-Butcher Birds and Auto-Open Loot Bags will remain disabled.");
    }

    // 21. ServerCampActorComponent::addCampDonationItemCount (0x3067880) called from sellItem at 0x305CCB0.
    const auto pat_camp_donate = parse_aob(
        "48 8B 84 24 80 01 00 00 48 8B 18 8B 40 08 48 69 F8 C8 00 00 00 48 03 FB 48 3B DF 74 29 0F 1F 84 00 00 00 00 00 49 8B 4D 68 4C 8B 43 10 0F B7 53 08 48 8B 49 28 E8 ?? ?? ?? ??");
    if (find_aob_unique_readable(code.data, code.size, pat_camp_donate, off)) {
        static constexpr uint8_t op_call_cd[1] = {0xE8};
        uintptr_t fn_va = 0;
        if (off + 0x3A <= code.size &&
            seh_resolve_rip_checked(code.data + off + 0x35, code.base_va + off + 0x35, op_call_cd, sizeof(op_call_cd), 1, 5, fn_va) &&
            is_in_span(fn_va, code)) {
            syms_.fn_server_camp_add_donation = fn_va;
            Logger::instance().info("Resolved ServerCampActorComponent::addCampDonationItemCount RVA=0x%llX",
                static_cast<unsigned long long>(fn_va - module_base));
        }
    }
    if (syms_.fn_server_camp_add_donation == 0) {
        Logger::instance().warn("ServerCampActorComponent::addCampDonationItemCount AOB did not resolve; camp donations will still credit resources but not quest counters.");
    }

    // 22. LocalizationManager (0x730A0E8) for localized NPC and item display names in the Gifts guide.
    const auto pat_l10n_mgr = parse_aob(
        "8B 41 18 48 8B 0D ?? ?? ?? ?? 3B 41 60 72 08 48 8D 05 ?? ?? ?? ?? C3");
    if (find_aob_unique_readable(code.data, code.size, pat_l10n_mgr, off)) {
        static constexpr uint8_t op_mov_rcx[3] = {0x48, 0x8B, 0x0D};
        uintptr_t mgr_va = 0;
        if (off + 10 <= code.size &&
            seh_resolve_rip_checked(code.data + off + 3, code.base_va + off + 3, op_mov_rcx, sizeof(op_mov_rcx), 3, 7, mgr_va) &&
            is_in_module(mgr_va, module_base, syms_.image_size)) {
            syms_.g_l10n_mgr = reinterpret_cast<void**>(mgr_va);
            Logger::instance().info("Resolved g_l10n_mgr RVA=0x%llX",
                static_cast<unsigned long long>(mgr_va - module_base));
        }
    }
    if (!syms_.g_l10n_mgr) {
        Logger::instance().warn("g_l10n_mgr AOB did not resolve; Gifts guide will fall back to internal item/NPC names.");
    }

    // 23. ConditionData enum name table (g_condition_type_names, e.g. 0x5F14010) for RTTI-free ConditionInfo walking.
    const auto pat_cond_type_names = parse_aob(
        "66 3B C8 73 0F 0F B7 C1 48 8D 0D ?? ?? ?? ?? 48 8B 04 C1 C3 48 8D 05 ?? ?? ?? ?? C3");
    if (find_aob_unique_readable(code.data, code.size, pat_cond_type_names, off)) {
        static constexpr uint8_t op_lea_rcx[3] = {0x48, 0x8D, 0x0D};
        uintptr_t tbl_va = 0;
        uint32_t tbl_cnt = 0;
        if (off >= 5 && code.data[off - 5] == 0xB8u) {
            std::memcpy(&tbl_cnt, code.data + off - 4, sizeof(tbl_cnt));
        }
        if (off + 15 <= code.size && tbl_cnt >= 64u && tbl_cnt <= 4096u &&
            seh_resolve_rip_checked(code.data + off + 8, code.base_va + off + 8, op_lea_rcx, sizeof(op_lea_rcx), 3, 7, tbl_va) &&
            is_in_module(tbl_va, module_base, syms_.image_size) &&
            is_in_module(tbl_va + static_cast<uintptr_t>(tbl_cnt) * sizeof(const char*) - 1u, module_base, syms_.image_size)) {
            syms_.g_condition_type_names = reinterpret_cast<const char* const*>(tbl_va);
            syms_.condition_type_name_count = tbl_cnt;
            Logger::instance().info("Resolved g_condition_type_names RVA=0x%llX count=%u",
                static_cast<unsigned long long>(tbl_va - module_base), tbl_cnt);
        }
    }
    if (!syms_.g_condition_type_names) {
        Logger::instance().warn("g_condition_type_names AOB did not resolve; Auto-Sell will fail closed while ProtectActiveQuestItems=1.");
    }

    // 24. ClientKnowledgeActorComponent::requestLearnKnowledgeList (0x00B75D80) for Auto-Read Documents.
    const auto pat_req_learn_kn = parse_aob(
        "44 88 4C 24 20 48 89 54 24 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8B EC 48 83 EC 68 49 8B D8 48 8B F2 4C 8B E9 4C 8B 71 08");
    if (find_aob_unique_readable(code.data, code.size, pat_req_learn_kn, off)) {
        const uintptr_t fn_va = code.base_va + off;
        if (valid_fn(fn_va)) {
            syms_.fn_client_request_learn_knowledge = fn_va;
            Logger::instance().info("Resolved ClientKnowledgeActorComponent::requestLearnKnowledgeList RVA=0x%llX",
                static_cast<unsigned long long>(fn_va - module_base));
        }
    }
    if (syms_.fn_client_request_learn_knowledge == 0) {
        Logger::instance().warn("ClientKnowledgeActorComponent::requestLearnKnowledgeList AOB did not resolve; Auto-Read Books & Papers will remain disabled.");
    }

    // 25. UIGamePlayControlRootItemLog (ItemLogView) constructor registration for opt-in SuppressLootNotifications=1.
    const auto pat_item_log_reg = parse_aob(
        "48 8B 05 ?? ?? ?? ?? 48 8B 98 B0 00 00 00 48 8B 8B 00 02 00 00 48 83 C1 40 48 89 7C 24 20 48 8D 05 ?? ?? ?? ?? 48 89 44 24 28");
    if (find_aob_unique_readable(code.data, code.size, pat_item_log_reg, off)) {
        static constexpr uint8_t op_mov_rax[3] = {0x48, 0x8B, 0x05};
        static constexpr uint8_t op_lea_rax[3] = {0x48, 0x8D, 0x05};
        uintptr_t ui_root_va = 0;
        uintptr_t clear_thunk_va = 0;
        uintptr_t vtable_va = 0;
        if (off >= 0x84u && off + 42u <= code.size &&
            seh_resolve_rip_checked(code.data + off, code.base_va + off, op_mov_rax, sizeof(op_mov_rax), 3, 7, ui_root_va) &&
            seh_resolve_rip_checked(code.data + off + 30u, code.base_va + off + 30u, op_lea_rax, sizeof(op_lea_rax), 3, 7, clear_thunk_va) &&
            seh_resolve_rip_checked(code.data + off - 0x84u, code.base_va + off - 0x84u, op_lea_rax, sizeof(op_lea_rax), 3, 7, vtable_va) &&
            code.data[off - 0x84u + 7u] == 0x48u && code.data[off - 0x84u + 8u] == 0x89u && code.data[off - 0x84u + 9u] == 0x07u &&
            is_in_module(ui_root_va, module_base, syms_.image_size) &&
            valid_fn(clear_thunk_va) &&
            is_in_module(vtable_va, module_base, syms_.image_size) &&
            is_in_module(vtable_va + 18u * sizeof(uintptr_t) - 1u, module_base, syms_.image_size)) {
            syms_.g_ui_event_root = reinterpret_cast<void**>(ui_root_va);
            syms_.fn_item_log_clear_thunk = clear_thunk_va;
            syms_.item_log_vtable = vtable_va;
            Logger::instance().info("Resolved UIGamePlayControlRootItemLog uiRoot=0x%llX clearThunk=0x%llX vtable=0x%llX",
                static_cast<unsigned long long>(ui_root_va - module_base),
                static_cast<unsigned long long>(clear_thunk_va - module_base),
                static_cast<unsigned long long>(vtable_va - module_base));
        }
    }
    if (!syms_.can_suppress_loot_notifications()) {
        Logger::instance().warn("UIGamePlayControlRootItemLog AOB did not resolve; SuppressLootNotifications will remain disabled.");
    }

    g_server_syms = syms_;
    g_general_store_key.store(kUnresolvedGeneralStore, std::memory_order_release);
    g_camp_store_key.store(kUnresolvedGeneralStore, std::memory_order_release);
    g_server_shutdown.store(false, std::memory_order_release);
    g_server_syms_ready.store(true, std::memory_order_release);

    Logger::instance().info("Capabilities: scan=%d deadBodies=%d(direct=%d,lootCheck=%d) gimmicks=%d critters=%d rarity=%d stealCheck=%d autoSell=%d questGuard=%d useBox=%d readDocs=%d",
        syms_.can_scan_world() ? 1 : 0,
        syms_.can_loot_dead_bodies() ? 1 : 0,
        syms_.can_loot_dead_bodies_direct() ? 1 : 0,
        syms_.can_check_lootable_drop() ? 1 : 0,
        syms_.can_loot_gimmicks() ? 1 : 0,
        syms_.can_loot_critters() ? 1 : 0,
        syms_.can_filter_rarity() ? 1 : 0,
        syms_.can_verify_steal() ? 1 : 0,
        syms_.can_auto_sell() ? 1 : 0,
        syms_.can_protect_quest_items() ? 1 : 0,
        syms_.can_use_random_box() ? 1 : 0,
        syms_.can_auto_read_documents() ? 1 : 0);
    return syms_.can_scan_world() && (syms_.can_loot_dead_bodies() || syms_.can_loot_gimmicks() || syms_.can_loot_critters());
}

void GameBridge::notify_shutdown() noexcept {
    g_server_shutdown.store(true, std::memory_order_release);
}

bool GameBridge::lookup_gimmick_static_cached(uint16_t gimmick_key, GimmickStaticCacheEntry& out) {
    const auto it = gimmick_static_cache_.find(gimmick_key);
    if (it != gimmick_static_cache_.end()) {
        out = it->second;
        return true;
    }

    RawGimmickStatic raw{};
    if (!seh_lookup_gimmick_static(syms_, gimmick_key, raw) || !raw.resolved) {
        out = GimmickStaticCacheEntry{};
        return false;
    }

    GimmickStaticCacheEntry entry{};
    entry.has_gather_drops = raw.has_gather_drops;
    entry.has_pickup_interaction = raw.has_pickup_interaction;
    entry.has_steal_interaction = raw.has_steal_interaction;
    entry.has_thief_pickup_interaction = raw.has_thief_pickup_interaction;
    entry.steal_check_completed = raw.steal_check_completed;
    entry.is_housing_gimmick = raw.is_housing_gimmick;
    entry.gather_sub_kind = raw.gather_sub_kind;
    entry.has_known_gather_sub_kind = raw.has_known_gather_sub_kind;
    entry.is_unmined_ore_vein = raw.is_unmined_ore_vein;
    entry.is_drop_pouch_gimmick = raw.is_drop_pouch_gimmick;

    // Cache only real non-fallback GimmickStaticInfo hits whose steal check completed cleanly.
    const bool cacheable = !raw.used_fallback && (!syms_.can_verify_steal() || raw.steal_check_completed);
    if (cacheable) {
        if (gimmick_static_cache_.size() >= kMaxGimmickStaticCacheSize) {
            gimmick_static_cache_.clear();
        }
        gimmick_static_cache_.emplace(gimmick_key, entry);
    }
    out = entry;
    return true;
}

bool GameBridge::lookup_character_push_item_cached(uint16_t char_key, CharacterCritterCacheEntry& out) {
    const auto it = character_push_item_cache_.find(char_key);
    if (it != character_push_item_cache_.end()) {
        out = it->second;
        return true;
    }

    uint16_t push_item_key = 0xFFFFu;
    bool is_bird = false;
    bool tribe_resolved = false;
    bool used_fallback = false;
    if (!seh_lookup_character_push_item(syms_, char_key, push_item_key, is_bird, tribe_resolved, used_fallback)) {
        out = CharacterCritterCacheEntry{};
        return false;
    }

    CharacterCritterCacheEntry entry{};
    entry.push_item_key = push_item_key;
    entry.is_bird = is_bird;
    entry.tribe_resolved = tribe_resolved;

    if (!used_fallback) {
        if (character_push_item_cache_.size() >= kMaxCharacterStaticCacheSize) {
            character_push_item_cache_.clear();
        }
        character_push_item_cache_.emplace(char_key, entry);
    }
    out = entry;
    return true;
}

bool GameBridge::lookup_item_static_cached(uint16_t item_key, ItemStaticCacheEntry& out) {
    out = ItemStaticCacheEntry{};
    if (item_key == 0xFFFFu || !syms_.can_filter_rarity()) {
        return false;
    }
    const auto it = item_static_cache_.find(item_key);
    if (it != item_static_cache_.end()) {
        out = it->second;
        return true;
    }

    ItemStaticCacheEntry entry{};
    bool used_fallback = false;
    if (!seh_lookup_item_static(syms_, item_key, entry.rarity, entry.item_type, entry.category_idx,
            entry.knowledge_idxs, kMaxCachedKnowledgeIndices, entry.knowledge_count,
            entry.knowledge_overflow, entry.is_housing_only, entry.is_furniture, entry.unsellable,
            entry.has_sell_currency, entry.is_camp_donatable, entry.rb_use_single_idx, entry.rb_use_all_idx,
            used_fallback)) {
        return false;
    }

    if (!used_fallback) {
        if (item_static_cache_.size() >= kMaxItemStaticCacheSize) {
            item_static_cache_.clear();
        }
        item_static_cache_.emplace(item_key, entry);
    }
    out = entry;
    return !used_fallback;
}

bool GameBridge::build_bird_item_cache_once() {
    if (bird_item_cache_built_) {
        return true;
    }
    const uint64_t now_ms = GetTickCount64();
    if (last_bird_cache_build_fail_ms_ != 0 && now_ms >= last_bird_cache_build_fail_ms_ &&
        (now_ms - last_bird_cache_build_fail_ms_) < 15000u) {
        return false;
    }
    if (!syms_.g_character_static_info_mgr || !syms_.g_tribe_info_mgr) {
        last_bird_cache_build_fail_ms_ = now_ms;
        return false;
    }
    MissionMgrView chars{};
    MissionMgrView tribes{};
    if (!seh_get_mission_mgr_view(syms_.g_character_static_info_mgr, chars) ||
        !seh_get_mission_mgr_view(syms_.g_tribe_info_mgr, tribes)) {
        return false;
    }
    std::unordered_set<uint16_t> bird_tribes;
    for (uint32_t ti = 0; ti < tribes.count; ++ti) {
        bool is_bird = false;
        if (seh_read_tribe_is_bird(syms_.g_tribe_info_mgr, static_cast<uint16_t>(ti), is_bird) && is_bird) {
            bird_tribes.insert(static_cast<uint16_t>(ti));
        }
    }
    if (bird_tribes.empty()) {
        return false;
    }
    bird_item_keys_.clear();
    for (uint32_t ci = 0; ci < chars.count; ++ci) {
        uint16_t push_item = 0xFFFFu;
        uint16_t tribe_idx = 0xFFFFu;
        if (seh_read_char_push_item_and_tribe(chars, ci, push_item, tribe_idx) &&
            push_item != 0xFFFFu &&
            bird_tribes.find(tribe_idx) != bird_tribes.end()) {
            bird_item_keys_.insert(push_item);
        }
    }
    bird_item_cache_built_ = !bird_item_keys_.empty();
    if (bird_item_cache_built_) {
        Logger::instance().info("Indexed %zu collected bird item(s) from CharacterStaticInfo + TribeInfo::_isBird.",
            bird_item_keys_.size());
    }
    return bird_item_cache_built_;
}

bool GameBridge::build_romance_gift_cache_once() {
    if (romance_gift_cache_built_) {
        return true;
    }
    const uint64_t now_ms = GetTickCount64();
    if (last_romance_gift_build_fail_ms_ != 0 && now_ms >= last_romance_gift_build_fail_ms_ &&
        (now_ms - last_romance_gift_build_fail_ms_) < 15000u) {
        return false;
    }
    MissionMgrView chars{};
    MissionMgrView items{};
    MissionMgrView item_groups{};
    if (!seh_get_mission_mgr_view(syms_.g_character_static_info_mgr, chars) ||
        !seh_get_mission_mgr_view(syms_.g_item_static_info_mgr, items) ||
        !seh_get_mission_mgr_view(syms_.g_item_group_info_mgr, item_groups)) {
        last_romance_gift_build_fail_ms_ = now_ms;
        return false;
    }

    romance_gift_item_keys_.clear();
    romance_npc_gifts_.clear();
    romance_gift_group_members_.clear();
    clear_server_romance_gift_bits();

    L10nPoolView l10n{};
    seh_get_l10n_pool(syms_.g_l10n_mgr, l10n);

    std::vector<RawFriendlyItemEntry> raw_entries(kMaxSaneFriendlyItemEntries);
    std::vector<uint16_t> grp_items(512u);

    bool had_read_error = false;
    const uint32_t char_limit = std::min<uint32_t>(chars.count, 0xFFFEu);
    for (uint32_t ci = 0; ci < char_limit && !had_read_error; ++ci) {
        bool is_marriageable = false;
        uint32_t entry_cnt = 0;
        if (!seh_read_char_romance_gifts(chars, ci, is_marriageable,
                raw_entries.data(), kMaxSaneFriendlyItemEntries, entry_cnt)) {
            had_read_error = true;
            break;
        }
        if (!is_marriageable || entry_cnt == 0) {
            continue;
        }

        std::vector<NearbyLoveInterestGift> npc_gifts;
        for (uint32_t ei = 0; ei < entry_cnt; ++ei) {
            const auto& re = raw_entries[ei];
            if (re.reward_affinity <= 0 && re.reward_friendly <= 0) {
                continue;
            }
            if (re.item_idx != 0xFFFFu && re.item_idx < items.count) {
                NearbyLoveInterestGift g{};
                g.item_idx = re.item_idx;
                g.is_group = false;
                g.reward_affinity = re.reward_affinity;
                g.reward_friendly = re.reward_friendly;
                // Verified in ItemStaticInfo (+0x90 -> LocalizedString*).
                g.item_name = read_info_display_name_str(l10n, items, re.item_idx, 0x90u);
                npc_gifts.push_back(std::move(g));
                if (re.reward_affinity > 0) {
                    romance_gift_item_keys_.insert(re.item_idx);
                    set_server_romance_gift_bit(re.item_idx);
                }
            }
            if (re.group_idx != 0xFFFFu) {
                uint32_t gcnt = 0;
                if (re.group_idx >= item_groups.count ||
                    !seh_read_item_group_items(item_groups, re.group_idx, grp_items.data(),
                        static_cast<uint32_t>(grp_items.size()), gcnt)) {
                    had_read_error = true;
                    break;
                }
                std::vector<uint16_t> valid_members;
                valid_members.reserve(gcnt);
                for (uint32_t gi = 0; gi < gcnt; ++gi) {
                    const uint16_t member_idx = grp_items[gi];
                    if (member_idx == 0xFFFFu || member_idx >= items.count) continue;
                    valid_members.push_back(member_idx);
                }
                if (valid_members.size() == 1u) {
                    const uint16_t only_idx = valid_members[0];
                    NearbyLoveInterestGift g{};
                    g.item_idx = only_idx;
                    g.is_group = false;
                    g.reward_affinity = re.reward_affinity;
                    g.reward_friendly = re.reward_friendly;
                    g.item_name = read_info_display_name_str(l10n, items, only_idx, 0x90u);
                    npc_gifts.push_back(std::move(g));
                    if (re.reward_affinity > 0) {
                        romance_gift_item_keys_.insert(only_idx);
                        set_server_romance_gift_bit(only_idx);
                    }
                } else if (valid_members.size() > 1u) {
                    // Collapse broad ItemGroupInfo categories (e.g. all flowerpots/foods) into one UI row
                    // and do not lock hundreds of generic category items in the Auto-Sell protection bitset.
                    if (romance_gift_group_members_.find(re.group_idx) == romance_gift_group_members_.end()) {
                        std::sort(valid_members.begin(), valid_members.end());
                        valid_members.erase(std::unique(valid_members.begin(), valid_members.end()), valid_members.end());
                        romance_gift_group_members_.emplace(re.group_idx, std::move(valid_members));
                    }
                    const auto& cached_members = romance_gift_group_members_.at(re.group_idx);
                    NearbyLoveInterestGift g{};
                    g.group_idx = re.group_idx;
                    g.is_group = true;
                    g.reward_affinity = re.reward_affinity;
                    g.reward_friendly = re.reward_friendly;
                    g.item_name = format_gift_group_label(
                        read_info_entry_name_str(item_groups, re.group_idx),
                        static_cast<uint32_t>(cached_members.size()));
                    npc_gifts.push_back(std::move(g));
                }
            }
        }

        if (!had_read_error && !npc_gifts.empty()) {
            sort_and_dedup_love_interest_gifts(npc_gifts, 16u);
            RomanceNpcEntry rec{};
            // Verified in UIGamePlayControlCharacterTooltip (CharacterInfo + 0x110 -> LocalizedString*).
            rec.npc_name = read_info_display_name_str(l10n, chars, ci, 0x110u);
            if (rec.npc_name.empty()) {
                rec.npc_name = "NPC #" + std::to_string(ci);
            }
            rec.gifts = std::move(npc_gifts);
            romance_npc_gifts_.emplace(static_cast<uint16_t>(ci), std::move(rec));
        }
    }

    if (had_read_error || romance_gift_item_keys_.empty()) {
        romance_gift_item_keys_.clear();
        romance_npc_gifts_.clear();
        romance_gift_group_members_.clear();
        clear_server_romance_gift_bits();
        last_romance_gift_build_fail_ms_ = now_ms;
        return false;
    }

    last_romance_gift_build_fail_ms_ = 0;
    g_server_romance_gift_ready.store(true, std::memory_order_release);
    romance_gift_cache_built_ = true;
    Logger::instance().info(
        "Romance gift catalog built: %zu NPCs with gift tables, %zu direct signature romance gift items protected (l10n=%d).",
        romance_npc_gifts_.size(), romance_gift_item_keys_.size(), l10n.buf ? 1 : 0);
    return true;
}

bool GameBridge::probe_nearby_love_interest_guide(const AutoLootConfig& cfg, NearbyLoveInterestGuide& out_guide,
    uint32_t& out_protected_gift_item_count, float max_distance_m) {
    out_guide = NearbyLoveInterestGuide{};
    out_protected_gift_item_count = static_cast<uint32_t>(romance_gift_item_keys_.size());
    if (!has_valid_engine_tls() || !syms_.can_scan_world()) {
        return false;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        return false;
    }
    if (!build_romance_gift_cache_once()) {
        return false;
    }
    out_protected_gift_item_count = static_cast<uint32_t>(romance_gift_item_keys_.size());

    const float upm = resolve_units_per_meter(cfg, world.engine_default_radius);
    const float max_dist_units = max_distance_m * upm;
    const float max_dist_sq = max_dist_units * max_dist_units;

    uint16_t found_char_idx = 0xFFFFu;
    float found_dist_m = 0.0f;
    for (uint32_t i = 0; i < world.prox_count; ++i) {
        RawProximityEntry entry{};
        if (!seh_read_prox_entry(world.prox_entries_base + static_cast<size_t>(i) * 0x28, entry)) {
            continue;
        }
        if (!std::isfinite(entry.dist_sq) || entry.dist_sq < 0.0f) continue;
        if (entry.dist_sq > max_dist_sq) break;

        uint32_t key = 0;
        uint8_t type = 0;
        bool is_dead = false;
        bool dead_drops = false;
        void* lcomp = nullptr;
        void* gcomp = nullptr;
        uint32_t hier_parent = 0;
        uint32_t hier_root = 0;
        uint16_t char_key = 0;
        bool is_alive_critter = false;
        if (!seh_inspect_actor_basic(syms_, entry.actor, false, key, type, is_dead, dead_drops, lcomp, gcomp,
                hier_parent, hier_root, char_key, is_alive_critter)) {
            continue;
        }
        if (key == world.self_actor_key || type == kActorTypeGimmick || is_dead) {
            continue;
        }
        if (romance_npc_gifts_.find(char_key) != romance_npc_gifts_.end()) {
            found_char_idx = char_key;
            found_dist_m = (entry.dist_sq > 0.0f) ? (std::sqrt(entry.dist_sq) / upm) : 0.0f;
            break;
        }
    }

    if (found_char_idx == 0xFFFFu) {
        return true;
    }

    // Count owned copies of items in Main Inventory (bagType == 1).
    std::unordered_map<uint16_t, uint32_t> owned_counts;
    if (sell_scan_slots_.size() < kMaxSaneInventorySlots) {
        sell_scan_slots_.resize(kMaxSaneInventorySlots);
        sell_scan_keys_.resize(kMaxSaneInventorySlots);
        sell_scan_counts_.resize(kMaxSaneInventorySlots);
        sell_scan_locked_.resize(kMaxSaneInventorySlots);
    }
    size_t occupied_count = 0;
    uint32_t scanned_slots = 0;
    if (seh_read_main_inventory_slots(world.self_player_actor, sell_scan_slots_.data(), sell_scan_keys_.data(),
            sell_scan_counts_.data(), reinterpret_cast<bool*>(sell_scan_locked_.data()), kMaxSaneInventorySlots,
            occupied_count, scanned_slots)) {
        for (size_t i = 0; i < occupied_count; ++i) {
            if (sell_scan_counts_[i] > 0) {
                const uint64_t add = static_cast<uint64_t>(sell_scan_counts_[i]);
                auto& cur = owned_counts[sell_scan_keys_[i]];
                cur = (add > 0xFFFFFFFFull - cur) ? 0xFFFFFFFFu : static_cast<uint32_t>(cur + add);
            }
        }
    }

    const auto& rec = romance_npc_gifts_.at(found_char_idx);
    out_guide.found = true;
    out_guide.char_idx = found_char_idx;
    out_guide.distance_meters = found_dist_m;
    out_guide.npc_name = rec.npc_name;
    out_guide.gifts.reserve(std::min<size_t>(rec.gifts.size(), 10u));
    for (size_t i = 0; i < rec.gifts.size() && i < 10u; ++i) {
        NearbyLoveInterestGift g = rec.gifts[i];
        if (!g.is_group) {
            const auto oit = owned_counts.find(g.item_idx);
            g.owned_count = (oit != owned_counts.end()) ? oit->second : 0u;
        } else {
            uint64_t total = 0;
            const auto git = romance_gift_group_members_.find(g.group_idx);
            if (git != romance_gift_group_members_.end()) {
                for (uint16_t member_idx : git->second) {
                    const auto oit = owned_counts.find(member_idx);
                    if (oit != owned_counts.end()) {
                        total += oit->second;
                    }
                }
            }
            g.owned_count = (total > 0xFFFFFFFFull) ? 0xFFFFFFFFu : static_cast<uint32_t>(total);
        }
        out_guide.gifts.push_back(std::move(g));
    }
    return true;
}

bool GameBridge::build_mission_index_cache_once() {
    if (mission_cache_built_) {
        return true;
    }
    const uint64_t now_ms = GetTickCount64();
    if (last_mission_cache_build_fail_ms_ != 0 && now_ms >= last_mission_cache_build_fail_ms_ &&
        (now_ms - last_mission_cache_build_fail_ms_) < 15000u) {
        return false;
    }
    MissionMgrView view{};
    if (!seh_get_mission_mgr_view(syms_.g_mission_static_info_mgr, view)) {
        last_mission_cache_build_fail_ms_ = now_ms;
        return false;
    }
    MissionMgrView items{};
    if (!seh_get_mission_mgr_view(syms_.g_item_static_info_mgr, items)) {
        return false;
    }
    MissionMgrView dropsets{};
    MissionMgrView multichanges{};
    MissionMgrView item_groups{};
    MissionMgrView conds{};
    if (!seh_get_mission_mgr_view(syms_.g_dropset_static_info_mgr, dropsets) ||
        !seh_get_mission_mgr_view(syms_.g_multichange_static_info_mgr, multichanges) ||
        !seh_get_mission_mgr_view(syms_.g_item_group_info_mgr, item_groups) ||
        !seh_get_mission_mgr_view(syms_.g_condition_static_info_mgr, conds)) {
        return false;
    }
    mission_key_to_idx_.clear();
    mission_key_to_idx_.reserve(view.count);
    for (uint32_t i = 0; i < view.count; ++i) {
        uint32_t mk = 0;
        if (seh_read_mission_entry_key(view, i, mk)) {
            mission_key_to_idx_[mk] = static_cast<uint16_t>(i);
        }
    }
    item_key_to_idx_.clear();
    item_key_to_idx_.reserve(items.count);
    for (uint32_t i = 0; i < items.count; ++i) {
        uint32_t ik = 0;
        if (seh_read_mission_entry_key(items, i, ik)) {
            item_key_to_idx_[ik] = static_cast<uint16_t>(i);
        }
    }
    cached_item_static_count_ = items.count;

    // Build one-time crafting/cooking (kind=1) and base-refining (kind=3) recipe material maps
    // from MultiChangeInfoManager, including +0x48 ItemGroup ingredients expanded via ItemGroupInfoManager.
    craft_mats_by_result_.clear();
    refine_mats_by_target_.clear();
    std::vector<uint16_t> combined_mats;
    std::vector<uint16_t> grp_items(512u);
    for (uint32_t i = 0; i < multichanges.count; ++i) {
        RawMultiChangeRecipe rec{};
        if (!seh_read_multichange_entry(multichanges, i, rec)) {
            return false;
        }
        if (rec.recipe_kind == kMultiChangeKindRefine && rec.material_count == 0) {
            continue;
        }
        if (rec.material_count == 0 && rec.material_group_count == 0) {
            continue;
        }
        combined_mats.clear();
        for (uint32_t m = 0; m < rec.material_count; ++m) {
            combined_mats.push_back(rec.material_item_idxs[m]);
        }
        for (uint32_t g = 0; g < rec.material_group_count; ++g) {
            const uint16_t gidx = rec.material_group_idxs[g];
            if (gidx == 0xFFFFu || gidx >= item_groups.count) {
                continue;
            }
            uint32_t grp_cnt = 0;
            if (!seh_read_item_group_items(item_groups, gidx, grp_items.data(),
                    static_cast<uint32_t>(grp_items.size()), grp_cnt)) {
                return false;
            }
            for (uint32_t k = 0; k < grp_cnt; ++k) {
                combined_mats.push_back(grp_items[k]);
            }
        }
        if (combined_mats.empty()) {
            continue;
        }
        uint16_t result_items[64] = {};
        uint32_t result_item_cnt = 0;
        if (rec.recipe_kind == kMultiChangeKindCraft) {
            for (uint32_t d = 0; d < rec.result_dropset_count && result_item_cnt < 64u; ++d) {
                RawDropSetItemElem elems[64] = {};
                uint32_t elem_cnt = 0;
                if (!seh_read_dropset_elements(dropsets, rec.result_dropset_idxs[d], elems, 64u, elem_cnt)) {
                    return false;
                }
                for (uint32_t e = 0; e < elem_cnt && result_item_cnt < 64u; ++e) {
                    uint16_t item_idx = 0xFFFFu;
                    if (extract_dropset_item_idx(elems[e].drop_kind, elems[e].item_idx, elems[e].item_key,
                            cached_item_static_count_, item_key_to_idx_, item_idx)) {
                        result_items[result_item_cnt++] = item_idx;
                    }
                }
            }
        }
        record_multichange_recipe_materials(
            rec.recipe_kind,
            result_items,
            result_item_cnt,
            combined_mats.data(),
            static_cast<uint32_t>(combined_mats.size()),
            cached_item_static_count_,
            craft_mats_by_result_,
            refine_mats_by_target_);
    }

    // Build one-time proximity anchor cache for untaken quests: each entry binds a mission's required items
    // (including crafting/cooking/refining ingredients) to its verified world coordinate (MissionStaticInfo +0xFC,
    // falling back to StageInfo +0x40 or its parent mission's coordinate). At runtime, only uncompleted untaken
    // quests within [50m, 150m] of the player's live world position protect their items.
    MissionMgrView stages{};
    const bool have_stages =
        syms_.g_stage_info_mgr != nullptr && seh_get_mission_mgr_view(syms_.g_stage_info_mgr, stages);

    struct ResolvedCoord {
        bool valid = false;
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float radius_m = 0.0f;
        uint16_t parent_idx = 0xFFFFu;
    };
    std::vector<uint32_t> mission_keys_by_idx(view.count, 0u);
    std::vector<uint32_t> parent_key_by_idx(view.count, 0u);
    std::vector<ResolvedCoord> coords_by_idx(view.count);
    for (uint32_t i = 0; i < view.count; ++i) {
        uint32_t mk = 0;
        if (!seh_read_mission_entry_key(view, i, mk) || mk == 0u) {
            continue;
        }
        mission_keys_by_idx[i] = mk;
        uint16_t subs[64] = {};
        uint32_t sub_cnt = 0;
        if (seh_read_mission_subs(view, i, subs, 64u, sub_cnt)) {
            for (uint32_t s = 0; s < sub_cnt; ++s) {
                if (subs[s] < view.count && parent_key_by_idx[subs[s]] == 0u) {
                    parent_key_by_idx[subs[s]] = mk;
                }
            }
        }
        RawMissionCoordData mc{};
        if (!seh_read_mission_coords_and_stages(view, i, mc)) {
            continue;
        }
        ResolvedCoord rc{};
        rc.parent_idx = mc.parent_mission_idx;
        if (is_world_coord_nonzero(mc.direct_x, mc.direct_y, mc.direct_z)) {
            rc.valid = true;
            rc.x = mc.direct_x;
            rc.y = mc.direct_y;
            rc.z = mc.direct_z;
            rc.radius_m = (std::isfinite(mc.direct_radius) && mc.direct_radius > 0.0f) ? mc.direct_radius : 50.0f;
        } else if (have_stages) {
            for (uint32_t k = 0; k < mc.stage_d8_count && !rc.valid; ++k) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                if (seh_read_stage_coords(stages, mc.stage_d8_idxs[k], sx, sy, sz) &&
                    is_world_coord_nonzero(sx, sy, sz)) {
                    rc.valid = true;
                    rc.x = sx;
                    rc.y = sy;
                    rc.z = sz;
                    rc.radius_m = 50.0f;
                }
            }
            for (uint32_t k = 0; k < mc.stage_40_count && !rc.valid; ++k) {
                float sx = 0.0f, sy = 0.0f, sz = 0.0f;
                if (seh_read_stage_coords(stages, mc.stage_40_idxs[k], sx, sy, sz) &&
                    is_world_coord_nonzero(sx, sy, sz)) {
                    rc.valid = true;
                    rc.x = sx;
                    rc.y = sy;
                    rc.z = sz;
                    rc.radius_m = 50.0f;
                }
            }
        }
        coords_by_idx[i] = rc;
    }

    proximity_quest_anchors_.clear();
    for (uint32_t i = 0; i < view.count; ++i) {
        const uint32_t mk = mission_keys_by_idx[i];
        if (mk == 0u) {
            continue;
        }
        ResolvedCoord rc = coords_by_idx[i];
        if (!rc.valid && rc.parent_idx < view.count && coords_by_idx[rc.parent_idx].valid) {
            rc = coords_by_idx[rc.parent_idx];
        }
        if (!rc.valid) {
            continue;
        }
        std::unordered_set<uint16_t> req_set;
        uint16_t reqs[16] = {};
        uint32_t req_cnt = 0;
        if (!seh_read_mission_reqs(view, i, reqs, 16u, req_cnt)) {
            return false;
        }
        for (uint32_t r = 0; r < req_cnt; ++r) {
            req_set.insert(reqs[r]);
        }
        RawMissionCondRef cond_refs[192] = {};
        uint32_t cond_cnt = 0;
        if (!seh_read_mission_cond_indices(view, i, cond_refs, 192u, cond_cnt)) {
            return false;
        }
        for (uint32_t c = 0; c < cond_cnt; ++c) {
            std::unordered_set<uint16_t> cond_items;
            if (!collect_condition_item_keys(conds.arr, conds.count, cond_refs[c].cond_idx,
                    cached_item_static_count_, cond_items)) {
                return false;
            }
            for (uint16_t item_idx : cond_items) {
                req_set.insert(item_idx);
                if (cond_refs[c].event_type == kMissionEventCraftResult) {
                    const auto mit = craft_mats_by_result_.find(item_idx);
                    if (mit != craft_mats_by_result_.end()) {
                        req_set.insert(mit->second.begin(), mit->second.end());
                    }
                } else if (cond_refs[c].event_type == kMissionEventRefineItem) {
                    const auto mit = refine_mats_by_target_.find(item_idx);
                    if (mit != refine_mats_by_target_.end()) {
                        req_set.insert(mit->second.begin(), mit->second.end());
                    }
                }
            }
        }
        if (!req_set.empty()) {
            ProximityQuestAnchor anchor{};
            anchor.mission_key = mk;
            anchor.parent_key = parent_key_by_idx[i];
            if (anchor.parent_key == 0u && coords_by_idx[i].parent_idx < view.count) {
                anchor.parent_key = mission_keys_by_idx[coords_by_idx[i].parent_idx];
            }
            anchor.x = rc.x;
            anchor.y = rc.y;
            anchor.z = rc.z;
            anchor.radius_m = rc.radius_m;
            anchor.required_items.assign(req_set.begin(), req_set.end());
            proximity_quest_anchors_.push_back(std::move(anchor));
        }
    }

    mission_cache_built_ = !mission_key_to_idx_.empty() &&
                           !item_key_to_idx_.empty() &&
                           (!craft_mats_by_result_.empty() || !refine_mats_by_target_.empty());
    return mission_cache_built_;
}

bool GameBridge::collect_condition_item_keys(const uint8_t* cond_arr, uint32_t cond_count, uint16_t cond_idx,
    uint32_t item_count, std::unordered_set<uint16_t>& out_keys) {
    const auto cit = cond_item_keys_cache_.find(cond_idx);
    if (cit != cond_item_keys_cache_.end()) {
        for (uint16_t k : cit->second) {
            out_keys.insert(k);
        }
        return true;
    }
    const uint8_t* root = nullptr;
    if (!seh_read_condition_root(cond_arr, cond_count, cond_idx, root)) {
        return false;
    }
    if (!root) {
        if (cond_item_keys_cache_.size() < 16384u) {
            cond_item_keys_cache_.emplace(cond_idx, std::vector<uint16_t>{});
        }
        return true;
    }
    std::vector<uint16_t> extracted;
    const uint8_t* stack[64] = {};
    uint32_t sp = 0;
    stack[sp++] = root;
    uint32_t visited = 0;
    while (sp > 0 && visited < 128u) {
        const uint8_t* node = stack[--sp];
        ++visited;
        uintptr_t vt_va = 0;
        if (!seh_read_cond_node_vtable(node, vt_va)) {
            return false;
        }
        ConditionNodeKind kind = ConditionNodeKind::Unknown;
        const auto vit = cond_vtable_kind_cache_.find(vt_va);
        if (vit != cond_vtable_kind_cache_.end()) {
            kind = vit->second;
        } else {
            bool is_per_instance = false;
            if (!seh_classify_cond_node_vtable(syms_, node, vt_va, kind, is_per_instance) &&
                !syms_.g_condition_type_names) {
                char rtti_name[128] = {};
                if (seh_read_msvc_rtti_name(syms_, vt_va, rtti_name, sizeof(rtti_name))) {
                    kind = classify_condition_rtti_name(rtti_name);
                }
            }
            if (!is_per_instance && cond_vtable_kind_cache_.size() < 4096u) {
                cond_vtable_kind_cache_.emplace(vt_va, kind);
            }
        }
        if (kind == ConditionNodeKind::Unknown) {
            continue;
        }
        RawCondNodeFields fields{};
        if (!seh_read_cond_node_fields(node, kind, fields)) {
            return false;
        }
        if (kind == ConditionNodeKind::BinaryLogic) {
            if (fields.child0 && sp < 64u) stack[sp++] = fields.child0;
            if (fields.child1 && sp < 64u) stack[sp++] = fields.child1;
            continue;
        }
        if (kind == ConditionNodeKind::UnaryLogic) {
            if (fields.child0 && sp < 64u) stack[sp++] = fields.child0;
            continue;
        }
        uint16_t resolved_idx = 0xFFFFu;
        if (extract_condition_leaf_item_idx(kind, fields.type_id, fields.gep_param_kind, fields.gep_item_key,
                fields.raw_item_idx, item_count, item_key_to_idx_, resolved_idx)) {
            extracted.push_back(resolved_idx);
            out_keys.insert(resolved_idx);
        }
    }
    if (cond_item_keys_cache_.size() < 16384u) {
        cond_item_keys_cache_.emplace(cond_idx, std::move(extracted));
    }
    return true;
}

bool GameBridge::collect_active_quest_item_keys(const void* self_player_actor,
    float player_x, float player_y, float player_z,
    std::unordered_set<uint16_t>& out_keys) {
    out_keys.clear();
    if (!syms_.can_protect_quest_items() || !build_mission_index_cache_once()) {
        return false;
    }
    MissionMgrView missions{};
    MissionMgrView conds{};
    MissionMgrView dropsets{};
    if (!seh_get_mission_mgr_view(syms_.g_mission_static_info_mgr, missions) ||
        !seh_get_mission_mgr_view(syms_.g_condition_static_info_mgr, conds) ||
        !seh_get_mission_mgr_view(syms_.g_dropset_static_info_mgr, dropsets)) {
        return false;
    }
    const uint8_t* const* entries = nullptr;
    uint32_t entry_cnt = 0;
    if (!seh_read_quest_mission_table(self_player_actor, entries, entry_cnt)) {
        cached_quest_keys_valid_ = false;
        return false;
    }

    uint64_t quest_table_hash = 0;
    const bool have_quest_hash = seh_hash_quest_mission_table(entries, entry_cnt, quest_table_hash);
    if (have_quest_hash && cached_quest_keys_valid_ && quest_table_hash == cached_quest_table_hash_) {
        const float dx = player_x - cached_quest_px_;
        const float dy = player_y - cached_quest_py_;
        const float dz = player_z - cached_quest_pz_;
        if ((dx * dx + dy * dy + dz * dz) < (15.0f * 15.0f)) {
            out_keys = cached_active_quest_item_keys_;
            return true;
        }
    }

    auto collect_mission_reqs_and_conds = [&](uint16_t mission_idx, bool expand_recipe_ingredients) -> bool {
        uint16_t reqs[16] = {};
        uint32_t req_cnt = 0;
        if (!seh_read_mission_reqs(missions, mission_idx, reqs, 16u, req_cnt)) {
            return false;
        }
        for (uint32_t r = 0; r < req_cnt; ++r) {
            out_keys.insert(reqs[r]);
        }
        RawMissionCondRef cond_refs[192] = {};
        uint32_t cond_cnt = 0;
        if (!seh_read_mission_cond_indices(missions, mission_idx, cond_refs, 192u, cond_cnt)) {
            return false;
        }
        for (uint32_t c = 0; c < cond_cnt; ++c) {
            std::unordered_set<uint16_t> cond_items;
            if (!collect_condition_item_keys(conds.arr, conds.count, cond_refs[c].cond_idx,
                    cached_item_static_count_, cond_items)) {
                return false;
            }
            for (uint16_t item_idx : cond_items) {
                out_keys.insert(item_idx);
                if (!expand_recipe_ingredients) {
                    continue;
                }
                if (cond_refs[c].event_type == kMissionEventCraftResult) {
                    const auto mit = craft_mats_by_result_.find(item_idx);
                    if (mit != craft_mats_by_result_.end()) {
                        for (uint16_t mat_idx : mit->second) {
                            out_keys.insert(mat_idx);
                        }
                    }
                } else if (cond_refs[c].event_type == kMissionEventRefineItem) {
                    const auto mit = refine_mats_by_target_.find(item_idx);
                    if (mit != refine_mats_by_target_.end()) {
                        for (uint16_t mat_idx : mit->second) {
                            out_keys.insert(mat_idx);
                        }
                    }
                }
            }
        }
        return true;
    };

    auto collect_mission_dropset_items = [&](uint16_t mission_idx) -> bool {
        uint16_t ds_idxs[128] = {};
        uint32_t ds_cnt = 0;
        if (!seh_read_mission_dropsets(missions, mission_idx, ds_idxs, 128u, ds_cnt)) {
            return false;
        }
        for (uint32_t d = 0; d < ds_cnt; ++d) {
            RawDropSetItemElem elems[64] = {};
            uint32_t elem_cnt = 0;
            if (!seh_read_dropset_elements(dropsets, ds_idxs[d], elems, 64u, elem_cnt)) {
                return false;
            }
            for (uint32_t e = 0; e < elem_cnt; ++e) {
                uint16_t item_idx = 0xFFFFu;
                if (extract_dropset_item_idx(elems[e].drop_kind, elems[e].item_idx, elems[e].item_key,
                        cached_item_static_count_, item_key_to_idx_, item_idx)) {
                    out_keys.insert(item_idx);
                }
            }
        }
        return true;
    };

    std::unordered_map<uint32_t, uint16_t> state_by_key;
    state_by_key.reserve(static_cast<size_t>(entry_cnt) * 2u);
    std::vector<uint32_t> active_keys;
    active_keys.reserve(entry_cnt);
    for (uint32_t i = 0; i < entry_cnt; ++i) {
        uint32_t mk = 0;
        uint16_t st = 0;
        if (seh_read_quest_mission_state(entries, i, mk, st)) {
            state_by_key[mk] = st;
            if (st == kMissionStateActive) {
                active_keys.push_back(mk);
            }
        }
    }

    for (uint32_t mk : active_keys) {
        const auto it = mission_key_to_idx_.find(mk);
        if (it == mission_key_to_idx_.end()) {
            continue;
        }
        uint16_t subs[64] = {};
        uint32_t sub_cnt = 0;
        if (!seh_read_mission_subs(missions, it->second, subs, 64u, sub_cnt)) {
            return false;
        }
        if (sub_cnt == 0) {
            // Active leaf sub-mission or standalone mission: collect direct +0xB8 requirements and +0x1A8 conditions.
            if (!collect_mission_reqs_and_conds(it->second, true)) {
                return false;
            }
            continue;
        }
        // Only walk sub-missions for accepted in-journal quests (parent with >=1 sub-mission in 0x0102/0x0105,
        // matching QuestHelper and excluding 0x02xx unaccepted world-encounter trigger containers).
        bool is_accepted_journal_quest = false;
        for (uint32_t s = 0; s < sub_cnt; ++s) {
            uint32_t smk = 0;
            if (!seh_read_mission_entry_key(missions, subs[s], smk)) {
                return false;
            }
            const auto sit = state_by_key.find(smk);
            if (sit != state_by_key.end() &&
                (sit->second == kMissionStateActive || sit->second == kMissionStateCompleted1)) {
                is_accepted_journal_quest = true;
                break;
            }
        }
        if (!is_accepted_journal_quest) {
            continue;
        }
        if (!collect_mission_reqs_and_conds(it->second, true)) {
            return false;
        }
        for (uint32_t s = 0; s < sub_cnt; ++s) {
            uint32_t smk = 0;
            if (!seh_read_mission_entry_key(missions, subs[s], smk)) {
                return false;
            }
            const auto sit = state_by_key.find(smk);
            if (sit != state_by_key.end() && ((sit->second & 0xFFu) == 0x05u)) {
                // Completed earlier step of a STILL-ACTIVE quest: protect both DropSet items handed out by this step
                // (e.g. Turnuli_2 granting Bekker Shield + Wood x10 for Turnuli_4) AND direct objective/crafted items
                // (e.g. cooked Clear Soup in step 6535 turned in during step 6536, across 192 multi-step quests)
                // until the entire parent quest finishes, without re-expanding raw craft ingredients.
                if (!collect_mission_dropset_items(subs[s]) ||
                    !collect_mission_reqs_and_conds(subs[s], false)) {
                    return false;
                }
                continue;
            }
            if (!collect_mission_reqs_and_conds(subs[s], true)) {
                return false;
            }
        }
    }

    // Proximity untaken-quest safeguard: while standing inside an uncompleted quest's immediate area
    // ([50m, 150m] around its MissionStaticInfo/StageInfo coordinate), protect its required items and
    // ingredients so items looted from a table or ground right before accepting the quest are never sold.
    // Leaving the area without accepting the quest automatically drops the safeguard.
    auto is_mission_completed = [&](uint32_t key) noexcept -> bool {
        if (key == 0u) {
            return false;
        }
        const auto sit = state_by_key.find(key);
        return sit != state_by_key.end() && ((sit->second & 0xFFu) == 0x05u);
    };
    size_t nearby_untaken_quests = 0;
    if (is_world_coord_nonzero(player_x, player_y, player_z)) {
        for (const auto& anchor : proximity_quest_anchors_) {
            if (is_mission_completed(anchor.mission_key) || is_mission_completed(anchor.parent_key)) {
                continue;
            }
            if (!is_within_proximity_quest_area(player_x, player_y, player_z,
                    anchor.x, anchor.y, anchor.z, anchor.radius_m)) {
                continue;
            }
            ++nearby_untaken_quests;
            for (uint16_t item_idx : anchor.required_items) {
                out_keys.insert(item_idx);
            }
        }
    }

    std::vector<uint16_t> sorted_keys(out_keys.begin(), out_keys.end());
    std::sort(sorted_keys.begin(), sorted_keys.end());
    if (sorted_keys != last_logged_quest_guard_keys_) {
        last_logged_quest_guard_keys_ = sorted_keys;
        if (sorted_keys.empty()) {
            Logger::instance().info("Auto-Sell active quest item guard: 0 required items currently tracked.");
        } else {
            std::string list;
            for (size_t i = 0; i < sorted_keys.size() && i < 16; ++i) {
                if (i > 0) list += ",";
                list += std::to_string(static_cast<unsigned>(sorted_keys[i]));
            }
            if (sorted_keys.size() > 16) {
                list += ",...";
            }
            Logger::instance().info("Auto-Sell active quest item guard protecting %zu item key(s) (nearbyUntaken=%zu): [%s]",
                sorted_keys.size(), nearby_untaken_quests, list.c_str());
        }
    }
    if (have_quest_hash) {
        cached_active_quest_item_keys_ = out_keys;
        cached_quest_table_hash_ = quest_table_hash;
        cached_quest_px_ = player_x;
        cached_quest_py_ = player_y;
        cached_quest_pz_ = player_z;
        cached_quest_keys_valid_ = true;
    }
    return true;
}

void GameBridge::collect_equipped_best_rarity(const void* self_player_actor, uint32_t self_actor_key,
    std::unordered_map<uint8_t, uint8_t>& out_best_rarity_by_type) {
    out_best_rarity_by_type.clear();
    uint16_t eq_keys[128] = {};
    size_t eq_cnt = 0;
    if (!seh_collect_equipped_item_keys(syms_, self_player_actor, self_actor_key, eq_keys, 128u, eq_cnt)) {
        return;
    }
    for (size_t i = 0; i < eq_cnt; ++i) {
        ItemStaticCacheEntry st{};
        if (!lookup_item_static_cached(eq_keys[i], st)) {
            continue;
        }
        if (classify_item_sell_category(st.item_type) != AutoSellCategory::Equipment) {
            continue;
        }
        auto it = out_best_rarity_by_type.find(st.item_type);
        if (it == out_best_rarity_by_type.end() || st.rarity > it->second) {
            out_best_rarity_by_type[st.item_type] = st.rarity;
        }
    }
}

void GameBridge::drain_sell_feedback(SellScheduler& sell_scheduler, uint64_t now_ms, SellSweepSummary& summary) {
    uint32_t ok_items = 0;
    uint32_t ok_donations = 0;
    int64_t ok_silver = 0;
    int64_t last_rate = kRepRateScale;
    uint16_t last_store = 0xFFFFu;
    ServerSellOutcome failures[kMaxServerFeedbackFailures] = {};
    size_t failure_count = 0;

    {
        auto& fb = server_feedback();
        std::lock_guard<std::mutex> lock(fb.mutex);
        ok_items = fb.ok_sold_items;
        ok_donations = fb.ok_donated_items;
        ok_silver = fb.ok_sold_silver;
        last_rate = fb.last_sell_rep_rate;
        last_store = fb.last_sell_store_key;
        fb.ok_sold_items = 0;
        fb.ok_donated_items = 0;
        fb.ok_sold_silver = 0;
        failure_count = fb.sell_failure_count;
        if (failure_count > 0) {
            std::memcpy(failures, fb.sell_failures, failure_count * sizeof(ServerSellOutcome));
            fb.sell_failure_count = 0;
        }
    }

    summary.confirmed_sells += ok_items;
    summary.confirmed_donations += ok_donations;
    summary.confirmed_silver += ok_silver;
    summary.last_rep_rate = last_rate;
    summary.general_store_key = last_store;

    if (ok_items > 0 && !logged_general_store_ && last_store != 0xFFFFu) {
        logged_general_store_ = true;
        Logger::instance().info(
            "Auto-Sell active via general storeKey=%u (reputation rate=%.2f%%).",
            static_cast<unsigned>(last_store),
            static_cast<double>(last_rate) / 10000.0);
    }

    for (size_t i = 0; i < failure_count; ++i) {
        const auto& f = failures[i];
        sell_scheduler.record_backoff(f.slot_no, f.item_key, now_ms, kSellFailBackoffMs, f.bag_type);
        const uint64_t sig = (static_cast<uint64_t>(f.item_key) << 32) | static_cast<uint64_t>(f.error_code);
        if (logged_sell_errors_.size() < 512 && logged_sell_errors_.insert(sig).second) {
            Logger::instance().info(
                "Auto-Sell skipped item (backing off %ums): slot=%u itemKey=%u store=%u exec=%d err=0x%X(%u)",
                kSellFailBackoffMs,
                static_cast<unsigned>(f.slot_no),
                static_cast<unsigned>(f.item_key),
                static_cast<unsigned>(f.store_key),
                f.executed ? 1 : 0,
                f.error_code,
                f.error_code);
        }
    }
}

bool GameBridge::update_world_readiness(uint64_t now_ms, bool& out_world_ready, InventoryCapacity& out_inv) noexcept {
    out_world_ready = false;
    out_inv = InventoryCapacity{};
    if (!has_valid_engine_tls()) {
        mark_world_not_ready();
        return false;
    }
    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        mark_world_not_ready();
        return false;
    }
    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
    }
    out_world_ready = true;
    out_inv = world.inventory;
    return true;
}

SellSweepSummary GameBridge::run_sell_sweep(const AutoLootConfig& cfg, SellScheduler& sell_scheduler,
    uint64_t now_ms, bool forced_manual) {
    SellSweepSummary summary{};
    drain_sell_feedback(sell_scheduler, now_ms, summary);

    if (!syms_.can_auto_sell() || !has_valid_engine_tls()) {
        return summary;
    }
    if (!forced_manual && !cfg.auto_sell_enabled) {
        return summary;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        mark_world_not_ready();
        return summary;
    }
    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
        return summary;
    }
    if ((now_ms - world_ready_since_ms_) < 2000ULL) {
        return summary;
    }
    if (!forced_manual && should_pause_loot_for_ui_phase(world.ui_phase)) {
        return summary;
    }

    summary.world_ready = true;

    if (sell_scan_slots_.size() < kMaxSaneInventorySlots) {
        sell_scan_slots_.resize(kMaxSaneInventorySlots);
        sell_scan_keys_.resize(kMaxSaneInventorySlots);
        sell_scan_counts_.resize(kMaxSaneInventorySlots);
        sell_scan_locked_.resize(kMaxSaneInventorySlots);
        sell_scan_refinements_.resize(kMaxSaneInventorySlots);
    }
    g_server_sell_equip_below_refinement.store(cfg.sell_equipment_below_refinement, std::memory_order_release);
    size_t occupied_count = 0;
    uint32_t scanned_slots = 0;
    bool* locked_ptr = reinterpret_cast<bool*>(sell_scan_locked_.data());
    static_assert(sizeof(bool) == sizeof(uint8_t), "bool must be 1 byte");
    if (!seh_read_main_inventory_slots(world.self_player_actor, sell_scan_slots_.data(), sell_scan_keys_.data(),
            sell_scan_counts_.data(), locked_ptr, kMaxSaneInventorySlots, occupied_count, scanned_slots,
            sell_scan_refinements_.data())) {
        return summary;
    }
    summary.scanned_slots = scanned_slots;

    // Compute a fast FNV-1a fingerprint over main inventory slots and Auto-Sell rules so we skip
    // redundant quest-table walks and candidate evaluation while nothing in the bag changed.
    auto fnv_mix = [](uint64_t h, uint64_t v) noexcept -> uint64_t {
        h ^= v;
        return h * 1099511628211ull;
    };
    uint64_t sell_fp = 14695981039346656037ull;
    sell_fp = fnv_mix(sell_fp, occupied_count);
    for (size_t i = 0; i < occupied_count; ++i) {
        sell_fp = fnv_mix(sell_fp, sell_scan_slots_[i]);
        sell_fp = fnv_mix(sell_fp, sell_scan_keys_[i]);
        sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(sell_scan_counts_[i]));
        sell_fp = fnv_mix(sell_fp, sell_scan_locked_[i]);
        sell_fp = fnv_mix(sell_fp, sell_scan_refinements_[i]);
    }
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.protect_tools_and_utility) |
        (static_cast<uint64_t>(cfg.protect_active_quest_items) << 1) |
        (static_cast<uint64_t>(cfg.protect_camp_donation_items) << 2) |
        (static_cast<uint64_t>(cfg.protect_romance_gift_items) << 3) |
        (static_cast<uint64_t>(cfg.keep_best_equipment_per_type) << 4) |
        (static_cast<uint64_t>(cfg.sell_learned_papers) << 5) |
        (static_cast<uint64_t>(cfg.auto_open_loot_bags) << 6));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_default_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_equipment_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_equipment_below_refinement));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_edibles_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_materials_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_critters_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_fish_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_tools_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_sockets_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_housing_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_junk_below_rarity));
    sell_fp = fnv_mix(sell_fp, static_cast<uint64_t>(cfg.sell_exclude_item_keys.size()));

    if (!forced_manual && has_idle_sell_fingerprint_ &&
        sell_fp == last_idle_sell_fingerprint_ &&
        now_ms >= last_idle_sell_eval_ms_ &&
        (now_ms - last_idle_sell_eval_ms_) < 5000u) {
        return summary;
    }

    // Fail closed when ProtectActiveQuestItems is enabled and quest metadata cannot be verified,
    // so Auto-Sell can never liquidate active quest materials after a game update or transient read fault.
    std::unordered_set<uint16_t> active_quest_item_keys;
    bool quest_guard_verified = false;
    if (cfg.protect_active_quest_items || cfg.sell_learned_papers) {
        if (!collect_active_quest_item_keys(world.self_player_actor, world.self_x, world.self_y, world.self_z, active_quest_item_keys)) {
            if (cfg.protect_active_quest_items) {
                if (!logged_quest_guard_unavailable_) {
                    logged_quest_guard_unavailable_ = true;
                    Logger::instance().warn(
                        "Auto-Sell paused (fail-closed): ProtectActiveQuestItems=1 but active quest metadata could not be verified.");
                }
                return summary;
            }
        } else {
            quest_guard_verified = true;
            logged_quest_guard_unavailable_ = false;
        }
    }

    if (cfg.protect_romance_gift_items) {
        if (!build_romance_gift_cache_once()) {
            if (!logged_romance_gift_guard_unavailable_) {
                logged_romance_gift_guard_unavailable_ = true;
                Logger::instance().warn(
                    "Auto-Sell paused (fail-closed): ProtectRomanceGiftItems=1 but love-interest gift tables could not be verified.");
            }
            return summary; // Fail closed: never auto-sell before the romance gift table is resolved.
        }
        logged_romance_gift_guard_unavailable_ = false;
    }

    const uint8_t* kn_state_arr = nullptr;
    uint32_t kn_state_cnt = 0;
    const bool have_kn_state =
        cfg.sell_learned_papers && seh_read_knowledge_state_array(world.self_player_actor, kn_state_arr, kn_state_cnt);

    std::vector<SellCandidate> candidates;
    candidates.reserve(occupied_count);
    for (size_t i = 0; i < occupied_count; ++i) {
        SellCandidate cand{};
        cand.slot_no = sell_scan_slots_[i];
        cand.item_key = sell_scan_keys_[i];
        cand.count = sell_scan_counts_[i];
        cand.refinement_level = sell_scan_refinements_[i];
        cand.locked = (sell_scan_locked_[i] != 0);
        cand.needed_by_active_quest =
            quest_guard_verified &&
            (active_quest_item_keys.find(cand.item_key) != active_quest_item_keys.end());
        cand.is_romance_gift =
            romance_gift_cache_built_ &&
            (romance_gift_item_keys_.find(cand.item_key) != romance_gift_item_keys_.end());

        ItemStaticCacheEntry st{};
        if (lookup_item_static_cached(cand.item_key, st)) {
            cand.item_rarity = st.rarity;
            cand.item_type = st.item_type;
            cand.category_idx = st.category_idx;
            cand.unsellable = st.unsellable;
            cand.has_sell_currency = st.has_sell_currency;
            cand.is_camp_donatable = st.is_camp_donatable;
            cand.is_furniture = st.is_furniture;
            cand.is_auto_open_loot_bag = is_auto_open_loot_bag_item(
                st.item_type, st.category_idx,
                st.rb_use_single_idx != kInvalidItemUseIdx, st.rb_use_all_idx != kInvalidItemUseIdx);
            cand.static_info_resolved = true;
            if (is_quest_typed_readable_item_type(st.item_type) && !quest_guard_verified) {
                cand.needed_by_active_quest = true;
            }
            if (have_kn_state && is_readable_knowledge_item_type(st.item_type, st.category_idx) &&
                !st.knowledge_overflow && st.knowledge_count > 0u) {
                bool all_learned = true;
                for (uint8_t k = 0; k < st.knowledge_count; ++k) {
                    if (!seh_is_knowledge_idx_learned(kn_state_arr, kn_state_cnt, st.knowledge_idxs[k])) {
                        all_learned = false;
                        break;
                    }
                }
                cand.knowledge_learned = all_learned;
            }
        }
        candidates.push_back(cand);
    }

    // Also scan Key Items bag (bag_type == 4) strictly for verified-learned readable books/papers/recipes when SellLearnedPapers=1.
    if (cfg.sell_learned_papers && have_kn_state) {
        size_t key_occ = 0;
        uint32_t key_scanned = 0;
        if (seh_read_inventory_bag_slots(world.self_player_actor, kSellBagTypeKeyItems,
                sell_scan_slots_.data(), sell_scan_keys_.data(), sell_scan_counts_.data(), locked_ptr,
                kMaxSaneInventorySlots, key_occ, key_scanned)) {
            for (size_t i = 0; i < key_occ; ++i) {
                const uint16_t item_key = sell_scan_keys_[i];
                const int64_t count = sell_scan_counts_[i];
                if (item_key == 0xFFFFu || count <= 0) {
                    continue;
                }
                ItemStaticCacheEntry st{};
                if (!lookup_item_static_cached(item_key, st) ||
                    !is_readable_knowledge_item_type(st.item_type, st.category_idx) ||
                    st.unsellable || !st.has_sell_currency ||
                    st.knowledge_overflow || st.knowledge_count == 0u) {
                    continue;
                }
                bool all_learned = true;
                for (uint8_t k = 0; k < st.knowledge_count; ++k) {
                    if (!seh_is_knowledge_idx_learned(kn_state_arr, kn_state_cnt, st.knowledge_idxs[k])) {
                        all_learned = false;
                        break;
                    }
                }
                if (!all_learned) {
                    continue;
                }
                SellCandidate cand{};
                cand.bag_type = kSellBagTypeKeyItems;
                cand.slot_no = sell_scan_slots_[i];
                cand.item_key = item_key;
                cand.count = count;
                cand.locked = (sell_scan_locked_[i] != 0);
                cand.needed_by_active_quest =
                    quest_guard_verified &&
                    (active_quest_item_keys.find(cand.item_key) != active_quest_item_keys.end());
                cand.is_romance_gift =
                    romance_gift_cache_built_ &&
                    (romance_gift_item_keys_.find(cand.item_key) != romance_gift_item_keys_.end());
                cand.item_rarity = st.rarity;
                cand.item_type = st.item_type;
                cand.category_idx = st.category_idx;
                cand.unsellable = st.unsellable;
                cand.has_sell_currency = st.has_sell_currency;
                cand.is_camp_donatable = st.is_camp_donatable;
                cand.is_furniture = st.is_furniture;
                cand.static_info_resolved = true;
                if (is_quest_typed_readable_item_type(st.item_type) && !quest_guard_verified) {
                    cand.needed_by_active_quest = true;
                }
                cand.knowledge_learned = true;
                candidates.push_back(cand);
            }
        }
    }

    if (cfg.protect_tools_and_utility) {
        mark_duplicate_tools_sellable(candidates);
    }

    if (cfg.keep_best_equipment_per_type) {
        std::unordered_map<uint8_t, uint8_t> equipped_best_rarity;
        collect_equipped_best_rarity(world.self_player_actor, world.self_actor_key, equipped_best_rarity);
        mark_best_equipment_per_type_protected(candidates, equipped_best_rarity);
    }

    AutoLootConfig eff_cfg = cfg;
    if (forced_manual && eff_cfg.max_sells_per_tick < 16u) {
        eff_cfg.max_sells_per_tick = 16u;
    }
    const auto planned = sell_scheduler.select_sells(candidates, eff_cfg, now_ms, forced_manual ? 500u : 2000u);
    const uint8_t sell_flags =
        (eff_cfg.protect_tools_and_utility ? kServerSellFlagProtectTools : 0u) |
        (eff_cfg.sell_learned_papers ? kServerSellFlagSellLearnedPapers : 0u) |
        (eff_cfg.protect_camp_donation_items ? kServerSellFlagProtectCampDonation : 0u) |
        (eff_cfg.protect_romance_gift_items ? kServerSellFlagProtectRomanceGifts : 0u) |
        (eff_cfg.auto_open_loot_bags ? kServerSellFlagProtectLootBags : 0u);
    for (const auto& act : planned) {
        const uint8_t item_flags = sell_flags |
            (act.donate_to_camp ? kServerSellFlagDonateToCamp : 0u) |
            (act.bag_type == kSellBagTypeKeyItems ? kServerSellFlagKeyItemsBag : 0u);
        if (seh_dispatch_server_sell(syms_, world.self_actor_key, world.self_session_id,
                act.slot_no, act.item_key, act.count, item_flags)) {
            sell_scheduler.record_dispatched(act.slot_no, act.item_key, now_ms, act.bag_type);
            if (act.category == AutoSellCategory::Critters || act.category == AutoSellCategory::Fish) {
                released_tracker_.note_mod_removed_item(act.item_key, act.count, now_ms);
            }
            ++summary.dispatched_sells;
        }
    }

    if (summary.dispatched_sells == 0) {
        last_idle_sell_fingerprint_ = sell_fp;
        last_idle_sell_eval_ms_ = now_ms;
        has_idle_sell_fingerprint_ = true;
    } else {
        has_idle_sell_fingerprint_ = false;
    }

    return summary;
}

void GameBridge::drain_use_box_feedback(UseBoxScheduler& use_scheduler, uint64_t now_ms, UseBoxSweepSummary& summary) {
    uint32_t ok_birds = 0;
    uint32_t ok_bags = 0;
    ServerUseBoxOutcome failures[kMaxServerFeedbackFailures] = {};
    size_t failure_count = 0;

    {
        auto& fb = server_feedback();
        std::lock_guard<std::mutex> lock(fb.mutex);
        ok_birds = fb.ok_butchered_birds;
        ok_bags = fb.ok_opened_bags;
        fb.ok_butchered_birds = 0;
        fb.ok_opened_bags = 0;
        failure_count = fb.use_box_failure_count;
        if (failure_count > 0) {
            std::memcpy(failures, fb.use_box_failures, failure_count * sizeof(ServerUseBoxOutcome));
            fb.use_box_failure_count = 0;
        }
    }

    summary.confirmed_birds += ok_birds;
    summary.confirmed_bags += ok_bags;

    for (size_t i = 0; i < failure_count; ++i) {
        const auto& f = failures[i];
        use_scheduler.record_backoff(f.slot_no, f.item_key, now_ms, kSellFailBackoffMs);
        const uint64_t sig = (static_cast<uint64_t>(f.item_key) << 32) | static_cast<uint64_t>(f.error_code);
        if (logged_use_box_errors_.size() < 512 && logged_use_box_errors_.insert(sig).second) {
            Logger::instance().info(
                "Auto-Use skipped/failed (backing off %ums): kind=%u slot=%u itemKey=%u useIdx=%u exec=%d err=0x%X(%u)",
                kSellFailBackoffMs,
                static_cast<unsigned>(f.kind),
                static_cast<unsigned>(f.slot_no),
                static_cast<unsigned>(f.item_key),
                f.item_use_idx,
                f.executed ? 1 : 0,
                f.error_code,
                f.error_code);
        }
    }
}

UseBoxSweepSummary GameBridge::run_use_box_sweep(const AutoLootConfig& cfg, UseBoxScheduler& use_scheduler, uint64_t now_ms) {
    UseBoxSweepSummary summary{};
    drain_use_box_feedback(use_scheduler, now_ms, summary);

    if ((!cfg.auto_butcher_birds && !cfg.auto_open_loot_bags) || !syms_.can_use_random_box() || !has_valid_engine_tls()) {
        return summary;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        mark_world_not_ready();
        return summary;
    }
    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
        return summary;
    }
    if ((now_ms - world_ready_since_ms_) < 2000ULL) {
        return summary;
    }
    if (should_pause_loot_for_ui_phase(world.ui_phase)) {
        return summary;
    }
    if (cfg.stop_when_inventory_full && world.inventory.is_full(cfg.inventory_free_slot_reserve)) {
        return summary;
    }

    summary.world_ready = true;

    if (cfg.auto_butcher_birds) {
        build_bird_item_cache_once();
    }

    if (sell_scan_slots_.size() < kMaxSaneInventorySlots) {
        sell_scan_slots_.resize(kMaxSaneInventorySlots);
        sell_scan_keys_.resize(kMaxSaneInventorySlots);
        sell_scan_counts_.resize(kMaxSaneInventorySlots);
        sell_scan_locked_.resize(kMaxSaneInventorySlots);
    }
    size_t occupied_count = 0;
    uint32_t scanned_slots = 0;
    bool* locked_ptr = reinterpret_cast<bool*>(sell_scan_locked_.data());
    if (!seh_read_main_inventory_slots(world.self_player_actor, sell_scan_slots_.data(), sell_scan_keys_.data(),
            sell_scan_counts_.data(), locked_ptr, kMaxSaneInventorySlots, occupied_count, scanned_slots)) {
        return summary;
    }
    summary.scanned_slots = scanned_slots;

    std::unordered_set<uint16_t> active_quest_item_keys;
    bool quest_guard_verified = false;
    if (cfg.protect_active_quest_items) {
        quest_guard_verified = collect_active_quest_item_keys(
            world.self_player_actor, world.self_x, world.self_y, world.self_z, active_quest_item_keys);
        if (!quest_guard_verified) {
            return summary;
        }
    }

    std::vector<UseBoxCandidate> candidates;
    candidates.reserve(occupied_count);
    for (size_t i = 0; i < occupied_count; ++i) {
        UseBoxCandidate cand{};
        cand.slot_no = sell_scan_slots_[i];
        cand.item_key = sell_scan_keys_[i];
        cand.count = sell_scan_counts_[i];
        cand.locked = (sell_scan_locked_[i] != 0);
        cand.needed_by_active_quest =
            quest_guard_verified &&
            (active_quest_item_keys.find(cand.item_key) != active_quest_item_keys.end());
        cand.is_bird_item =
            bird_item_cache_built_ &&
            (bird_item_keys_.find(cand.item_key) != bird_item_keys_.end());

        ItemStaticCacheEntry st{};
        if (lookup_item_static_cached(cand.item_key, st)) {
            cand.item_type = st.item_type;
            cand.category_idx = st.category_idx;
            cand.rb_use_single_idx = st.rb_use_single_idx;
            cand.rb_use_all_idx = st.rb_use_all_idx;
            cand.static_info_resolved = true;
        }
        candidates.push_back(cand);
    }

    uint32_t max_uses_per_tick = 4u;
    if (cfg.stop_when_inventory_full && world.inventory.valid && world.inventory.max_slots > 0u) {
        const uint32_t free_slots = world.inventory.free_slots();
        const uint32_t usable_free = (free_slots > cfg.inventory_free_slot_reserve)
            ? (free_slots - cfg.inventory_free_slot_reserve)
            : 0u;
        if (usable_free == 0u) {
            return summary;
        }
        if (usable_free < max_uses_per_tick) {
            max_uses_per_tick = usable_free;
        }
    }

    const auto planned = use_scheduler.select_uses(candidates, cfg, now_ms, max_uses_per_tick, 2000u);
    for (const auto& act : planned) {
        const uint8_t flags =
            (act.open_all ? kServerUseBoxFlagOpenAll : 0u) |
            (act.kind == UseBoxKind::Bird ? kServerUseBoxFlagIsBird : 0u) |
            (act.kind == UseBoxKind::LootBag ? kServerUseBoxFlagIsLootBag : 0u);
        if (seh_dispatch_server_use_box(syms_, world.self_actor_key, world.self_session_id,
                act.slot_no, act.item_key, act.item_use_idx, flags)) {
            use_scheduler.record_dispatched(act.slot_no, act.item_key, now_ms);
            if (act.kind == UseBoxKind::Bird) {
                released_tracker_.note_mod_removed_item(act.item_key, act.count, now_ms);
                ++summary.dispatched_birds;
            } else if (act.kind == UseBoxKind::LootBag) {
                ++summary.dispatched_bags;
            }
        }
    }

    return summary;
}

namespace {

struct KnowledgeLearnReqEntry {
    uint32_t source_actor_or_zero = 0;
    uint16_t knowledge_idx = 0xFFFFu;
    uint16_t pad = 0;
    int32_t level = 1;
};
static_assert(sizeof(KnowledgeLearnReqEntry) == 12u, "KnowledgeLearnReqEntry must match 12-byte engine stride");

struct KnowledgeLearnReqSpan {
    const KnowledgeLearnReqEntry* data = nullptr;
    uint32_t count = 0;
};

using FnClientRequestLearnKnowledgeList = uint32_t*(__fastcall*)(
    void* client_kn_comp,
    uint32_t* out_err,
    const KnowledgeLearnReqSpan* span,
    uint8_t from_type);

bool seh_read_item_all_knowledge_idxs(
    const ResolvedSymbols& syms,
    uint16_t item_key,
    uint16_t* out_idxs,
    size_t max_out,
    size_t& out_count) noexcept {
    out_count = 0;
    if (!syms.g_item_static_info_mgr || !syms.fn_lookup_item_static_info || !out_idxs || max_out == 0u) {
        return false;
    }
    __try {
        void* mgr = *syms.g_item_static_info_mgr;
        if (!mgr) {
            return false;
        }
        auto lookup = reinterpret_cast<FnLookupByU16>(syms.fn_lookup_item_static_info);
        const auto* info = reinterpret_cast<const uint8_t*>(lookup(mgr, item_key));
        if (!info) {
            return false;
        }
        auto push_unique = [&](uint16_t kn_idx) noexcept {
            if (kn_idx == 0xFFFFu) {
                return;
            }
            for (size_t i = 0; i < out_count; ++i) {
                if (out_idxs[i] == kn_idx) {
                    return;
                }
            }
            if (out_count < max_out) {
                out_idxs[out_count++] = kn_idx;
            }
        };
        push_unique(*reinterpret_cast<const uint16_t*>(info + 0x5E));
        const auto* inspect_hdr = *reinterpret_cast<const uint8_t* const*>(info + 0x1D0);
        if (inspect_hdr) {
            const auto* inspect_arr = *reinterpret_cast<const uint8_t* const*>(inspect_hdr + 0x00);
            const uint32_t inspect_cnt = *reinterpret_cast<const uint32_t*>(inspect_hdr + 0x08);
            if (inspect_arr && inspect_cnt > 0u && inspect_cnt <= kMaxSaneInspectPages) {
                for (uint32_t page = 0; page < inspect_cnt; ++page) {
                    const uint16_t page_kn = *reinterpret_cast<const uint16_t*>(
                        inspect_arr + static_cast<size_t>(page) * kInspectDataEntryStride + kInspectDataKnowledgeOffset);
                    push_unique(page_kn);
                }
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_count = 0;
        return false;
    }
}

bool seh_invoke_request_learn_knowledge(
    uintptr_t fn_va,
    void* self_player_actor,
    const uint16_t* kn_idxs,
    uint32_t kn_count,
    uint8_t from_type,
    uint32_t& out_err) noexcept {
    out_err = 0xE0000300u;
    if (fn_va == 0 || !self_player_actor || !kn_idxs || kn_count == 0u || kn_count > 16u) {
        return false;
    }
    __try {
        const auto* actor = reinterpret_cast<const uint8_t*>(self_player_actor);
        const auto* comps = *reinterpret_cast<const uint8_t* const*>(actor + 0x68);
        if (!comps) {
            out_err = 0xE0000301u;
            return false;
        }
        void* kn_comp = *reinterpret_cast<void* const*>(comps + 0x150);
        if (!kn_comp) {
            out_err = 0xE0000302u;
            return false;
        }
        KnowledgeLearnReqEntry entries[16]{};
        for (uint32_t i = 0; i < kn_count; ++i) {
            entries[i].source_actor_or_zero = 0u;
            entries[i].knowledge_idx = kn_idxs[i];
            entries[i].pad = 0u;
            entries[i].level = 1;
        }
        KnowledgeLearnReqSpan span{entries, kn_count};
        uint32_t err = 0;
        auto fn = reinterpret_cast<FnClientRequestLearnKnowledgeList>(fn_va);
        fn(kn_comp, &err, &span, from_type);
        out_err = err;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_err = 0xE0000303u;
        return false;
    }
}

using FnItemLogClearThunk = void(__fastcall*)(void* item_log, void* unused_event, uint8_t do_clear);
using FnItemLogUpdateVis = void(__fastcall*)(void* item_log);

bool seh_clear_item_log_notifications(const ResolvedSymbols& syms) noexcept {
    __try {
        if (!syms.can_suppress_loot_notifications()) {
            return false;
        }
        const auto* ui_root = reinterpret_cast<const uint8_t*>(*syms.g_ui_event_root);
        if (!ui_root) {
            return false;
        }
        const auto* evt_mgr = *reinterpret_cast<const uint8_t* const*>(ui_root + 0xB0);
        if (!evt_mgr) {
            return false;
        }
        const auto* evt_entry = *reinterpret_cast<const uint8_t* const*>(evt_mgr + 0x200);
        if (!evt_entry) {
            return false;
        }
        const uint8_t* arr = evt_entry + 0x40;
        const auto* data = *reinterpret_cast<const uint8_t* const*>(arr + 0x00);
        const uint32_t count = *reinterpret_cast<const uint32_t*>(arr + 0x08);
        if (!data || count == 0u || count > 128u) {
            return false;
        }
        for (uint32_t i = 0; i < count; ++i) {
            const uint8_t* slot = data + static_cast<size_t>(i) * 0x20u;
            void* inst = *reinterpret_cast<void* const*>(slot + 0x00);
            const uintptr_t cb = *reinterpret_cast<const uintptr_t*>(slot + 0x08);
            if (cb != syms.fn_item_log_clear_thunk || !inst) {
                continue;
            }
            const uintptr_t vt = *reinterpret_cast<const uintptr_t*>(inst);
            if (vt != syms.item_log_vtable) {
                continue;
            }
            const auto* log_bytes = reinterpret_cast<const uint8_t*>(inst);
            const uint32_t queued = *reinterpret_cast<const uint32_t*>(log_bytes + 0x160);
            const uint8_t showing = log_bytes[0x1D0];
            if (queued > 0u || showing != 0u) {
                auto fn_clear = reinterpret_cast<FnItemLogClearThunk>(syms.fn_item_log_clear_thunk);
                fn_clear(inst, nullptr, 1u);
                const uintptr_t update_vis_va = *reinterpret_cast<const uintptr_t*>(vt + 17u * sizeof(uintptr_t));
                if (is_in_range(update_vis_va, syms.code_base, syms.code_size)) {
                    reinterpret_cast<FnItemLogUpdateVis>(update_vis_va)(inst);
                }
                return true;
            }
            return false;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

bool GameBridge::suppress_loot_notifications_tick() noexcept {
    if (!syms_.can_suppress_loot_notifications() || !has_valid_engine_tls()) {
        return false;
    }
    return seh_clear_item_log_notifications(syms_);
}

ReadDocSweepSummary GameBridge::run_read_doc_sweep(const AutoLootConfig& cfg, ReadDocScheduler& read_scheduler, uint64_t now_ms) {
    ReadDocSweepSummary summary{};
    if (!cfg.auto_read_documents) {
        read_scheduler.clear();
        read_doc_epoch_ = world_epoch_;
        return summary;
    }
    if (!syms_.can_auto_read_documents() || !has_valid_engine_tls()) {
        return summary;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        mark_world_not_ready();
        read_scheduler.clear();
        read_doc_epoch_ = world_epoch_;
        return summary;
    }
    if (read_doc_epoch_ != world_epoch_) {
        read_scheduler.clear();
        read_doc_epoch_ = world_epoch_;
    }
    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
        return summary;
    }
    if ((now_ms - world_ready_since_ms_) < 2000ULL) {
        return summary;
    }
    if (should_pause_loot_for_ui_phase(world.ui_phase)) {
        return summary;
    }

    summary.world_ready = true;

    const uint8_t* kn_arr = nullptr;
    uint32_t kn_cnt = 0;
    if (!seh_read_knowledge_state_array(world.self_player_actor, kn_arr, kn_cnt)) {
        return summary;
    }

    if (sell_scan_slots_.size() < kMaxSaneInventorySlots) {
        sell_scan_slots_.resize(kMaxSaneInventorySlots);
        sell_scan_keys_.resize(kMaxSaneInventorySlots);
        sell_scan_counts_.resize(kMaxSaneInventorySlots);
        sell_scan_locked_.resize(kMaxSaneInventorySlots);
    }
    std::vector<ReadDocCandidate> docs;
    uint16_t overflow_kn_buf[kMaxSaneInspectPages + 1u]{};

    auto scan_bag_for_unread_docs = [&](uint16_t bag_type) {
        size_t occupied_count = 0;
        uint32_t scanned_slots = 0;
        bool* locked_ptr = reinterpret_cast<bool*>(sell_scan_locked_.data());
        if (!seh_read_inventory_bag_slots(world.self_player_actor, bag_type,
                sell_scan_slots_.data(), sell_scan_keys_.data(),
                sell_scan_counts_.data(), locked_ptr, kMaxSaneInventorySlots, occupied_count, scanned_slots)) {
            return;
        }
        summary.scanned_slots += scanned_slots;
        for (size_t i = 0; i < occupied_count; ++i) {
            const uint16_t item_key = sell_scan_keys_[i];
            const int64_t count = sell_scan_counts_[i];
            if (item_key == 0xFFFFu || count <= 0) {
                continue;
            }
            ItemStaticCacheEntry st{};
            if (!lookup_item_static_cached(item_key, st)) {
                continue;
            }
            if (!is_readable_knowledge_item_type(st.item_type, st.category_idx)) {
                continue;
            }
            if (st.knowledge_count == 0u && !st.knowledge_overflow) {
                continue;
            }

            const uint16_t* src_idxs = st.knowledge_idxs;
            size_t src_cnt = st.knowledge_count;
            if (st.knowledge_overflow) {
                size_t full_cnt = 0;
                if (seh_read_item_all_knowledge_idxs(syms_, item_key, overflow_kn_buf, kMaxSaneInspectPages + 1u, full_cnt)) {
                    src_idxs = overflow_kn_buf;
                    src_cnt = full_cnt;
                }
            }

            ReadDocCandidate cand{};
            cand.slot_no = sell_scan_slots_[i];
            cand.item_key = item_key;
            cand.count = count;
            cand.item_type = st.item_type;
            cand.category_idx = st.category_idx;

            for (size_t k = 0; k < src_cnt; ++k) {
                const uint16_t kn_idx = src_idxs[k];
                if (kn_idx == 0xFFFFu || kn_idx >= kn_cnt) {
                    continue;
                }
                if (!seh_is_knowledge_idx_learned(kn_arr, kn_cnt, kn_idx)) {
                    cand.unlearned_knowledge_idxs.push_back(kn_idx);
                }
            }
            if (!cand.unlearned_knowledge_idxs.empty()) {
                docs.push_back(std::move(cand));
            }
        }
    };

    scan_bag_for_unread_docs(kBagTypeMainInventory);
    scan_bag_for_unread_docs(kSellBagTypeKeyItems);

    summary.confirmed_knowledge = read_scheduler.reconcile_confirmed_if(
        [&](uint16_t kn_idx) noexcept { return seh_is_knowledge_idx_learned(kn_arr, kn_cnt, kn_idx); });
    if (summary.confirmed_knowledge > 0u) {
        has_idle_sell_fingerprint_ = false;
    }

    const auto batches = read_scheduler.select_batches(docs, cfg, now_ms, 8u, 1500u);
    for (const auto& batch : batches) {
        if (batch.knowledge_idxs.empty()) {
            continue;
        }
        const uint32_t batch_cnt = static_cast<uint32_t>(std::min<size_t>(batch.knowledge_idxs.size(), 16u));
        uint32_t err = 0;
        if (seh_invoke_request_learn_knowledge(
                syms_.fn_client_request_learn_knowledge,
                world.self_player_actor,
                batch.knowledge_idxs.data(),
                batch_cnt,
                batch.from_type,
                err)) {
            read_scheduler.record_dispatched(batch, now_ms);
            summary.dispatched_knowledge += batch_cnt;
            if (cfg.debug_logging) {
                Logger::instance().info(
                    "Auto-Read dispatch: count=%u fromType=0x%02X err=0x%X firstKn=%u",
                    batch_cnt,
                    static_cast<unsigned>(batch.from_type),
                    err,
                    static_cast<unsigned>(batch.knowledge_idxs[0]));
            }
        }
    }

    return summary;
}

void GameBridge::flush_server_feedback(LootScheduler& scheduler, uint64_t now_ms) {
    SweepSummary ignored{};
    drain_server_feedback(scheduler, now_ms, ignored);
}

void GameBridge::drain_server_feedback(LootScheduler& scheduler, uint64_t now_ms, SweepSummary& summary) {
    uint32_t ok_dead = 0;
    uint32_t ok_ground = 0;
    uint32_t ok_gather = 0;
    uint32_t ok_critter = 0;
    ServerLootOutcome failures[kMaxServerFeedbackFailures] = {};
    size_t failure_count = 0;

    {
        auto& fb = server_feedback();
        std::lock_guard<std::mutex> lock(fb.mutex);
        ok_dead = fb.ok_dead;
        ok_ground = fb.ok_ground;
        ok_gather = fb.ok_gather;
        ok_critter = fb.ok_critter;
        fb.ok_dead = 0;
        fb.ok_ground = 0;
        fb.ok_gather = 0;
        fb.ok_critter = 0;
        failure_count = fb.failure_count;
        if (failure_count > 0) {
            std::memcpy(failures, fb.failures, failure_count * sizeof(ServerLootOutcome));
            fb.failure_count = 0;
        }
    }

    summary.confirmed_dead_bodies += ok_dead;
    summary.confirmed_ground_items += ok_ground;
    summary.confirmed_gatherables += ok_gather;
    summary.confirmed_critters += ok_critter;

    const uint32_t drained_total = ok_dead + ok_ground + ok_gather + ok_critter + static_cast<uint32_t>(failure_count);
    if (drained_total >= in_flight_dispatches_) {
        in_flight_dispatches_ = 0;
    } else {
        in_flight_dispatches_ -= drained_total;
    }

    for (size_t i = 0; i < failure_count; ++i) {
        const auto& f = failures[i];
        scheduler.record_backoff(f.actor_key, now_ms, kServerFailBackoffMs);
        const uint64_t sig = (static_cast<uint64_t>(f.kind) << 56) |
                             (static_cast<uint64_t>(f.actor_found ? 1u : 0u) << 55) |
                             (static_cast<uint64_t>(f.executed ? 1u : 0u) << 54) |
                             (static_cast<uint64_t>(f.gimmick_key) << 32) |
                             static_cast<uint64_t>(f.error_code);
        if (logged_server_errors_.size() < 512 && logged_server_errors_.insert(sig).second) {
            Logger::instance().info(
                "Server loot skipped/failed (backing off %ums): kind=%u actorKey=0x%X gKey=%u found=%d exec=%d err=0x%X(%u)",
                kServerFailBackoffMs,
                static_cast<unsigned>(f.kind),
                f.actor_key,
                f.gimmick_key,
                f.actor_found ? 1 : 0,
                f.executed ? 1 : 0,
                f.error_code,
                f.error_code);
        }
    }
}

bool GameBridge::ensure_tick_vtable_hook(SimulationTickFn hook_fn, std::atomic<SimulationTickFn>& out_orig_fn) {
    if (!hook_fn || !syms_.can_scan_world()) {
        return false;
    }

    TickObjProbe probe{};
    bool already_hooked = false;
    if (!seh_probe_tick_obj(syms_, hooked_tick_obj_, hooked_vtable_ptr_, hook_fn, probe, already_hooked)) {
        return false;
    }
    if (already_hooked) {
        return true;
    }

    // Reserve [0]=RTTI COL, [1..slot_count]=vtable slots, [1+slot_count]=0 sentinel,
    // [2+slot_count]=chain magic, [3+slot_count]=chain count, [4+slot_count..]=chain entries.
    auto storage = std::make_unique<uintptr_t[]>(probe.slot_count + 4 + kMaxVtableChainEntries);
    if (!storage) {
        return false;
    }

    // Publish the original function pointer BEFORE atomically swapping the vtable pointer on the live heap object.
    const SimulationTickFn prev_orig = out_orig_fn.load(std::memory_order_acquire);
    out_orig_fn.store(reinterpret_cast<SimulationTickFn>(probe.orig_fn_va), std::memory_order_release);

    if (!seh_copy_and_cas_vtable(probe, storage.get(), reinterpret_cast<uintptr_t>(hook_fn))) {
        out_orig_fn.store(prev_orig, std::memory_order_release);
        return false;
    }

    hooked_tick_obj_ = probe.tick_obj;
    hooked_vtable_ptr_ = storage.get() + 1;
    retired_vtables_.push_back(std::move(storage));

    Logger::instance().info(
        "Installed zero-code-patch simulation tick vtable hook: obj=0x%p origVt=0x%p slots=%zu origFn=0x%p chained=%d",
        probe.tick_obj,
        reinterpret_cast<void*>(probe.orig_vtable),
        probe.slot_count,
        reinterpret_cast<void*>(probe.orig_fn_va),
        probe.chained_from_other_asi ? 1 : 0);
    return true;
}

bool GameBridge::probe_world_and_inventory(bool& out_world_ready, InventoryCapacity& out_inv) noexcept {
    out_world_ready = false;
    out_inv = InventoryCapacity{};
    if (!has_valid_engine_tls()) {
        return false;
    }
    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        return false;
    }
    out_world_ready = true;
    out_inv = world.inventory;
    return true;
}

SweepSummary GameBridge::run_loot_sweep(const AutoLootConfig& cfg, LootScheduler& scheduler, uint64_t now_ms) {
    SweepSummary summary{};
    if (!has_valid_engine_tls()) {
        return summary;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        // Reset post-load settle timer and in-flight tracking whenever entering a loading screen or menu.
        mark_world_not_ready();
        return summary;
    }

    if (world_ready_since_ms_ == 0 || now_ms < world_ready_since_ms_) {
        world_ready_since_ms_ = now_ms;
        return summary;
    }
    // Allow 2.0 seconds after loading clears so UI/HUD panels and nearby actors finish initializing cleanly.
    if ((now_ms - world_ready_since_ms_) < 2000ULL) {
        return summary;
    }

    // Drain any server-side outcomes from previous sweeps first so confirmed loots are counted
    // and failed actors receive backoff cooldown before selecting new targets.
    drain_server_feedback(scheduler, now_ms, summary);

    // Expire stale in-flight counter after 2s so a dropped server task can never wedge looting.
    if (in_flight_dispatches_ > 0 && (now_ms < last_dispatch_ms_ || (now_ms - last_dispatch_ms_) >= 2000ULL)) {
        in_flight_dispatches_ = 0;
    }

    summary.world_ready = true;
    summary.inventory = world.inventory;
    const float units_per_meter = resolve_units_per_meter(cfg, world.engine_default_radius);
    summary.effective_units_per_meter = units_per_meter;
    if (!logged_unit_scale_) {
        logged_unit_scale_ = true;
        Logger::instance().info(
            "World active! selfKey=0x%X userKey=0x%X sessionId=0x%X engineRadius=%.2f -> unitsPerMeter=%.1f (proxCount=%u inv=%u/%u)",
            world.self_actor_key, world.self_user_key, world.self_session_id,
            world.engine_default_radius, units_per_meter, world.prox_count,
            static_cast<unsigned>(world.inventory.used_slots),
            static_cast<unsigned>(world.inventory.max_slots));
        Logger::instance().flush();
    }

    // Pause world auto-looting during modal UI phases (such as Examine/Inspect Paper, phase 8, or Photo Mode)
    // matching Crimson Desert's own interaction gate at 0xB488BB (ui_phase < 0x0D).
    if (should_pause_loot_for_ui_phase(world.ui_phase)) {
        return summary;
    }

    // Enforce StopWhenInventoryFull (plus InventoryFreeSlotReserve) and clamp per-tick dispatches to usable free slots minus in-flight tasks.
    const uint32_t loot_budget = compute_effective_loot_budget(cfg, world.inventory, in_flight_dispatches_);
    if (loot_budget == 0u) {
        const bool inv_paused = cfg.stop_when_inventory_full && world.inventory.is_full(cfg.inventory_free_slot_reserve);
        summary.paused_inventory_full = inv_paused;
        if (inv_paused && !logged_inventory_full_) {
            logged_inventory_full_ = true;
            if (cfg.inventory_free_slot_reserve > 0u) {
                Logger::instance().info(
                    "Inventory at free-slot reserve (%u/%u slots, keeping %u free); auto-looting paused until inventory space is available.",
                    static_cast<unsigned>(world.inventory.used_slots),
                    static_cast<unsigned>(world.inventory.max_slots),
                    cfg.inventory_free_slot_reserve);
            } else {
                Logger::instance().info(
                    "Inventory full (%u/%u slots); auto-looting paused until inventory space is available.",
                    static_cast<unsigned>(world.inventory.used_slots),
                    static_cast<unsigned>(world.inventory.max_slots));
            }
        }
        return summary;
    }
    if (logged_inventory_full_) {
        logged_inventory_full_ = false;
        Logger::instance().info(
            "Inventory space available (%u/%u slots); auto-looting resumed.",
            static_cast<unsigned>(world.inventory.used_slots),
            static_cast<unsigned>(world.inventory.max_slots));
    }

    // Filter effective config by resolved runtime capabilities so unavailable categories never starve the tick cap.
    AutoLootConfig effective_cfg = cfg;
    effective_cfg.max_loots_per_tick = loot_budget;
    if (!syms_.can_loot_dead_bodies()) {
        effective_cfg.loot_dead_bodies = false;
    }
    const bool gimmicks_safe = syms_.can_loot_gimmicks();
    if (!gimmicks_safe) {
        effective_cfg.loot_ground_items = false;
        effective_cfg.loot_furniture = false;
        effective_cfg.loot_herbs = false;
        effective_cfg.loot_ores_and_wood = false;
        effective_cfg.loot_unmined_ore_veins = false;
        effective_cfg.loot_gatherables = false;
    }
    const bool critters_available = syms_.can_loot_critters();
    if (!critters_available) {
        effective_cfg.loot_insects = false;
        effective_cfg.loot_critters = false;
        effective_cfg.loot_birds = false;
        effective_cfg.loot_fish = false;
    }
    const bool any_gimmick_category_enabled =
        effective_cfg.loot_ground_items || effective_cfg.loot_furniture ||
        effective_cfg.loot_herbs || effective_cfg.loot_ores_and_wood || effective_cfg.loot_gatherables;
    const bool any_critter_category_enabled =
        effective_cfg.loot_insects || effective_cfg.loot_critters || effective_cfg.loot_birds || effective_cfg.loot_fish;

    if (released_tracker_epoch_ != world_epoch_) {
        released_tracker_.clear();
        logged_near_housing_ = false;
        released_tracker_epoch_ = world_epoch_;
    }
    if (effective_cfg.protect_released_creatures && any_critter_category_enabled && syms_.can_filter_rarity()) {
        if (sell_scan_slots_.size() < kMaxSaneInventorySlots) {
            sell_scan_slots_.resize(kMaxSaneInventorySlots);
            sell_scan_keys_.resize(kMaxSaneInventorySlots);
            sell_scan_counts_.resize(kMaxSaneInventorySlots);
            sell_scan_locked_.resize(kMaxSaneInventorySlots);
        }
        size_t occupied_count = 0;
        uint32_t scanned_slots = 0;
        bool* locked_ptr = reinterpret_cast<bool*>(sell_scan_locked_.data());
        if (seh_read_main_inventory_slots(world.self_player_actor, sell_scan_slots_.data(), sell_scan_keys_.data(),
                sell_scan_counts_.data(), locked_ptr, kMaxSaneInventorySlots, occupied_count, scanned_slots)) {
            std::unordered_map<uint16_t, int64_t> bag_creature_counts;
            for (size_t si = 0; si < occupied_count; ++si) {
                const uint16_t ik = sell_scan_keys_[si];
                const int64_t cnt = sell_scan_counts_[si];
                if (ik == 0xFFFFu || cnt <= 0) {
                    continue;
                }
                ItemStaticCacheEntry item_st{};
                if (lookup_item_static_cached(ik, item_st) && is_catchable_creature_item_type(item_st.item_type)) {
                    bag_creature_counts[ik] += cnt;
                }
            }
            released_tracker_.observe_inventory(bag_creature_counts, now_ms);
            released_tracker_.prune(now_ms);
        }
    }

    const float max_dist_units = effective_cfg.range_meters * units_per_meter;
    const float max_dist_sq = max_dist_units * max_dist_units;
    constexpr float kHousingScanRadiusMeters = 35.0f;
    const float housing_dist_units = kHousingScanRadiusMeters * units_per_meter;
    const float housing_dist_sq = housing_dist_units * housing_dist_units;
    const float scan_limit_sq = effective_cfg.pause_near_player_housing
        ? ((housing_dist_sq > max_dist_sq) ? housing_dist_sq : max_dist_sq)
        : max_dist_sq;

    std::vector<LootCandidate> candidates;
    candidates.reserve(64);
    // Track live critters/fish linked to owned NPC gimmicks (e.g. NPC fishermen's Fishing Hooks gKey=6906,
    // whose +0x1E0 points to the hooked Tench/Bass actor key) so they are never stolen when AllowStealing=0.
    std::unordered_set<uint32_t> owned_critter_keys;
    std::unordered_set<uint32_t> housing_gimmick_actor_keys;
    std::unordered_set<uint32_t> intact_world_actor_keys;
    bool near_player_housing = false;
    struct PendingCritterMeta {
        size_t cand_index = 0;
        uint32_t status_owner_key = 0;
        uint32_t hier_parent_key = 0;
        uint32_t hier_root_key = 0;
    };
    std::vector<PendingCritterMeta> pending_critter_checks;
    struct PendingDropMeta {
        size_t cand_index = 0;
        uint32_t holder_actor_key = 0;
        uint32_t hier_parent_key = 0;
        bool is_drop_pouch_gimmick = false;
        bool is_ammo_direct_item = false;
    };
    std::vector<PendingDropMeta> pending_drop_checks;

    for (uint32_t i = 0; i < world.prox_count; ++i) {
        RawProximityEntry entry{};
        if (!seh_read_prox_entry(world.prox_entries_base + static_cast<size_t>(i) * 0x28, entry)) {
            continue;
        }
        // Skip invalid or negative entries without aborting the scan; break only once past scan_limit_sq.
        if (!std::isfinite(entry.dist_sq) || entry.dist_sq < 0.0f) {
            continue;
        }
        if (entry.dist_sq > scan_limit_sq) {
            break;
        }
        // Do NOT filter on entry.flag2 (camera/LOS cone flag); loot everything within 360 degrees of range.
        if (entry.flag1 != 0) {
            continue;
        }
        const bool within_loot_range = (entry.dist_sq <= max_dist_sq);
        if (within_loot_range) {
            ++summary.scanned_actors;
        }

        uint32_t actor_key = 0;
        uint8_t actor_type = 0;
        bool is_dead = false;
        bool has_dead_drops = false;
        void* loot_comp = nullptr;
        void* gimmick_comp = nullptr;
        uint32_t hier_parent_key = 0;
        uint32_t hier_root_key = 0;
        uint16_t char_key = 0;
        bool is_alive_critter = false;
        uint32_t status_owner_key = 0;
        if (!seh_inspect_actor_basic(syms_, entry.actor, within_loot_range && effective_cfg.loot_dead_bodies,
                actor_key, actor_type, is_dead, has_dead_drops, loot_comp, gimmick_comp,
                hier_parent_key, hier_root_key, char_key, is_alive_critter, &status_owner_key)) {
            continue;
        }

        LootCandidate cand{};
        cand.actor_key = actor_key;
        cand.actor_type = actor_type;
        cand.distance_units = (entry.dist_sq > 0.0f) ? std::sqrt(entry.dist_sq) : 0.0f;
        cand.is_self = (entry.actor == world.self_player_actor ||
                        entry.actor == world.self_user_actor ||
                        actor_key == world.self_actor_key ||
                        (world.self_user_key != 0 && actor_key == world.self_user_key));
        cand.has_unlooted_dead_drops = has_dead_drops;
        if (actor_key != 0u && actor_type != kActorTypeGimmick && !is_dead) {
            intact_world_actor_keys.insert(actor_key);
        }

        if (within_loot_range && !cand.is_self && actor_type == kActorTypeCritter && is_alive_critter && critters_available &&
            any_critter_category_enabled) {
            CharacterCritterCacheEntry crit_st{};
            if (lookup_character_push_item_cached(char_key, crit_st) && crit_st.push_item_key != 0xFFFFu) {
                cand.gimmick_key = char_key;
                cand.has_catchable_critter = true;
                cand.is_bird_critter = crit_st.is_bird;
                cand.has_known_bird_type = crit_st.tribe_resolved;
                ItemStaticCacheEntry item_st{};
                if (lookup_item_static_cached(crit_st.push_item_key, item_st)) {
                    cand.item_rarity = item_st.rarity;
                    cand.has_known_rarity = true;
                    cand.is_fish_critter = is_fish_item_type(item_st.item_type);
                    cand.is_insect_critter = is_insect_item_type(item_st.item_type);
                    cand.has_known_critter_type = true;
                }
                if (effective_cfg.protect_released_creatures) {
                    const float dist_m = (units_per_meter > 0.0f) ? (cand.distance_units / units_per_meter) : cand.distance_units;
                    const bool owned_by_player = is_critter_owned_by_player(
                        status_owner_key, hier_parent_key, hier_root_key, world.self_actor_key);
                    const bool tracked_released = released_tracker_.observe_and_check_critter(
                        actor_key, crit_st.push_item_key, dist_m, now_ms);
                    cand.is_player_placed_or_released_critter = owned_by_player || tracked_released;
                    pending_critter_checks.push_back(PendingCritterMeta{
                        candidates.size(), status_owner_key, hier_parent_key, hier_root_key});
                }
            }
        } else if (!cand.is_self && actor_type == kActorTypeGimmick && gimmick_comp &&
                   ((within_loot_range && gimmicks_safe && any_gimmick_category_enabled) ||
                    (within_loot_range && !effective_cfg.allow_stealing && critters_available && any_critter_category_enabled) ||
                    effective_cfg.pause_near_player_housing || effective_cfg.protect_released_creatures)) {
            RawGimmickDynamic dyn{};
            if (seh_inspect_gimmick_dynamic(syms_, gimmick_comp, hier_parent_key, hier_root_key,
                    world.self_actor_key, dyn)) {
                if (dyn.active && actor_key != 0u) {
                    intact_world_actor_keys.insert(actor_key);
                }
                if ((dyn.is_owned_by_others || (dyn.holder_actor_key != 0u && dyn.holder_actor_key != world.self_actor_key)) &&
                    dyn.owner_actor_key != 0u && dyn.owner_actor_key != world.self_actor_key) {
                    owned_critter_keys.insert(dyn.owner_actor_key);
                }
                bool gimmick_is_housing = false;
                bool is_ammo_direct_item = false;
                if (dyn.has_direct_item && dyn.direct_item_key != 0xFFFFu) {
                    ItemStaticCacheEntry item_st{};
                    if (lookup_item_static_cached(dyn.direct_item_key, item_st)) {
                        gimmick_is_housing = item_st.is_furniture;
                        if (dyn.active) {
                            cand.item_rarity = item_st.rarity;
                            cand.has_known_rarity = true;
                            cand.is_non_lootable_internal_item = is_non_lootable_internal_item_type(item_st.item_type);
                            cand.is_furniture_item = item_st.is_furniture;
                            is_ammo_direct_item = (item_st.item_type == kItemTypeAmmo);
                        }
                    } else if (dyn.active && within_loot_range) {
                        // Fail closed whenever the direct item type cannot be verified (lookup miss, fallback row,
                        // or unresolved ItemStaticInfo symbols after a game update).
                        cand.is_non_lootable_internal_item = true;
                    }
                }
                if (dyn.gimmick_key != 0xFFFFu) {
                    GimmickStaticCacheEntry st{};
                    if (lookup_gimmick_static_cached(dyn.gimmick_key, st)) {
                        gimmick_is_housing = gimmick_is_housing || st.is_housing_gimmick;
                        if (dyn.active && within_loot_range && gimmicks_safe && any_gimmick_category_enabled) {
                            cand.has_gather_drops = st.has_gather_drops;
                            cand.has_pickup_interaction = st.has_pickup_interaction;
                            cand.has_steal_interaction = st.has_steal_interaction;
                            cand.has_thief_pickup_interaction = st.has_thief_pickup_interaction;
                            cand.steal_check_completed = st.steal_check_completed;
                            cand.is_furniture_item = cand.is_furniture_item || st.is_housing_gimmick;
                            cand.gather_sub_kind = st.gather_sub_kind;
                            cand.has_known_gather_sub_kind = st.has_known_gather_sub_kind;
                            cand.is_unmined_ore_vein = st.is_unmined_ore_vein;
                            pending_drop_checks.push_back(PendingDropMeta{
                                candidates.size(), dyn.holder_actor_key, hier_parent_key,
                                st.is_drop_pouch_gimmick, is_ammo_direct_item});
                        }
                    }
                }
                if (gimmick_is_housing) {
                    if (actor_key != 0u) {
                        housing_gimmick_actor_keys.insert(actor_key);
                    }
                    if (effective_cfg.pause_near_player_housing && entry.dist_sq <= housing_dist_sq &&
                        is_player_owned_housing_gimmick(true, dyn.owner_actor_key, world.self_actor_key)) {
                        near_player_housing = true;
                    }
                }
                if (!within_loot_range || !gimmicks_safe || !any_gimmick_category_enabled) {
                    continue;
                }
                cand.gimmick_key = dyn.gimmick_key;
                cand.gimmick_active = dyn.active;
                cand.has_direct_item = dyn.has_direct_item;
                cand.is_owned_by_others = dyn.is_owned_by_others;
                cand.is_attached_to_player = dyn.is_attached_to_player;
            }
        }

        if (within_loot_range) {
            candidates.push_back(cand);
        }
    }

    if (effective_cfg.pause_near_player_housing && near_player_housing) {
        summary.paused_near_housing = true;
        if (!logged_near_housing_) {
            logged_near_housing_ = true;
            Logger::instance().info("Player-owned housing detected nearby; auto-looting paused.");
        }
        return summary;
    }
    if (logged_near_housing_) {
        logged_near_housing_ = false;
        Logger::instance().info("Left player-owned housing area; auto-looting resumed.");
    }

    if (!owned_critter_keys.empty()) {
        for (auto& c : candidates) {
            if (c.actor_type == kActorTypeCritter && owned_critter_keys.count(c.actor_key) != 0u) {
                c.is_owned_by_others = true;
            }
        }
    }
    if (!housing_gimmick_actor_keys.empty() && !pending_critter_checks.empty()) {
        for (const auto& cm : pending_critter_checks) {
            if (cm.cand_index < candidates.size()) {
                if ((cm.status_owner_key != 0u && housing_gimmick_actor_keys.count(cm.status_owner_key) != 0u) ||
                    (cm.hier_parent_key != 0u && housing_gimmick_actor_keys.count(cm.hier_parent_key) != 0u) ||
                    (cm.hier_root_key != 0u && housing_gimmick_actor_keys.count(cm.hier_root_key) != 0u)) {
                    candidates[cm.cand_index].is_player_placed_or_released_critter = true;
                }
            }
        }
    }
    for (const auto& meta : pending_drop_checks) {
        if (meta.cand_index < candidates.size()) {
            auto& c = candidates[meta.cand_index];
            const bool holder_is_intact = (meta.holder_actor_key != 0u) &&
                (intact_world_actor_keys.count(meta.holder_actor_key) != 0u);
            c.is_dropped_item = is_dropped_ground_item(
                meta.holder_actor_key, meta.hier_parent_key, world.self_actor_key,
                holder_is_intact, c.is_furniture_item, meta.is_drop_pouch_gimmick,
                meta.is_ammo_direct_item);
        }
    }

    const auto actions = scheduler.select_actions(candidates, effective_cfg, max_dist_units, now_ms);
    for (const auto& act : actions) {
        bool ok = false;
        switch (act.kind) {
            case LootActionKind::DeadBody:
                if (syms_.can_loot_dead_bodies_direct()) {
                    ok = seh_dispatch_server_direct_loot(syms_, world.self_actor_key, world.self_session_id,
                        act.actor_key, LootActionKind::DeadBody, 0);
                    if (ok) ++summary.dispatched_dead_bodies;
                } else if (syms_.can_loot_dead_bodies()) {
                    ok = seh_dispatch_dead_body_loot(syms_, world.self_player_actor, act.actor_key);
                    if (ok) {
                        ++summary.dispatched_dead_bodies;
                    }
                }
                break;
            case LootActionKind::GroundItem:
                if (gimmicks_safe) {
                    const uint8_t loot_flags = effective_cfg.allow_stealing ? kServerLootFlagAllowStealing : 0u;
                    ok = seh_dispatch_server_direct_loot(syms_, world.self_actor_key, world.self_session_id,
                        act.actor_key, LootActionKind::GroundItem, act.gimmick_key, loot_flags);
                    if (ok) ++summary.dispatched_ground_items;
                }
                break;
            case LootActionKind::Gatherable:
                if (gimmicks_safe) {
                    uint8_t loot_flags = effective_cfg.allow_stealing ? kServerLootFlagAllowStealing : 0u;
                    if (effective_cfg.loot_unmined_ore_veins && effective_cfg.loot_ores_and_wood) {
                        loot_flags |= kServerLootFlagAllowUnminedOreVein;
                    }
                    ok = seh_dispatch_server_direct_loot(syms_, world.self_actor_key, world.self_session_id,
                        act.actor_key, LootActionKind::Gatherable, act.gimmick_key, loot_flags);
                    if (ok) ++summary.dispatched_gatherables;
                }
                break;
            case LootActionKind::Critter:
                if (critters_available) {
                    uint8_t loot_flags = effective_cfg.allow_stealing ? kServerLootFlagAllowStealing : 0u;
                    if (effective_cfg.protect_released_creatures) {
                        loot_flags |= kServerLootFlagProtectReleasedCreatures;
                    }
                    ok = seh_dispatch_server_direct_loot(syms_, world.self_actor_key, world.self_session_id,
                        act.actor_key, LootActionKind::Critter, act.gimmick_key, loot_flags);
                    if (ok) {
                        ++summary.dispatched_critters;
                        scheduler.record_critter_caught(act.actor_key, now_ms);
                    }
                }
                break;
            case LootActionKind::None:
                break;
        }
        if (ok) {
            scheduler.record_dispatched(act.actor_key, now_ms);
            ++in_flight_dispatches_;
            last_dispatch_ms_ = now_ms;
        }
    }

    return summary;
}

void GameBridge::dump_nearby_actors(const AutoLootConfig& cfg) {
    if (!has_valid_engine_tls()) {
        Logger::instance().warn("DumpNearby: no engine TLS on calling thread.");
        return;
    }

    RawWorldSnapshot world{};
    if (!seh_capture_world_snapshot(syms_, world) || !world.ready) {
        Logger::instance().info("DumpNearby: world not ready (in menu or loading).");
        return;
    }

    const float upm = resolve_units_per_meter(cfg, world.engine_default_radius);
    const float max_dist_units = cfg.range_meters * upm;
    const float max_dist_sq = max_dist_units * max_dist_units;

    Logger::instance().info(
        "--- DumpNearby (range=%.1fm, upm=%.1f, minRarity=%u, uiPhase=0x%02X, inv=%u/%u(valid=%d), totalProx=%u, selfKey=0x%X) ---",
        cfg.range_meters, upm, static_cast<unsigned>(cfg.min_rarity),
        static_cast<unsigned>(world.ui_phase),
        static_cast<unsigned>(world.inventory.used_slots),
        static_cast<unsigned>(world.inventory.max_slots),
        world.inventory.valid ? 1 : 0,
        world.prox_count, world.self_actor_key);

    uint32_t listed = 0;
    for (uint32_t i = 0; i < world.prox_count && listed < 40; ++i) {
        RawProximityEntry entry{};
        if (!seh_read_prox_entry(world.prox_entries_base + static_cast<size_t>(i) * 0x28, entry)) {
            continue;
        }
        if (!std::isfinite(entry.dist_sq) || entry.dist_sq < 0.0f) {
            continue;
        }
        if (entry.dist_sq > max_dist_sq) {
            break;
        }

        uint32_t key = 0;
        uint8_t type = 0;
        bool is_dead = false;
        bool dead_drops = false;
        void* lcomp = nullptr;
        void* gcomp = nullptr;
        uint32_t hier_parent = 0;
        uint32_t hier_root = 0;
        uint16_t char_key = 0;
        bool is_alive_critter = false;
        if (!seh_inspect_actor_basic(syms_, entry.actor, true, key, type, is_dead, dead_drops, lcomp, gcomp,
                hier_parent, hier_root, char_key, is_alive_critter)) {
            continue;
        }

        const float dist_m = (entry.dist_sq > 0.0f) ? (std::sqrt(entry.dist_sq) / upm) : 0.0f;
        if (type == kActorTypeGimmick && gcomp) {
            RawGimmickDynamic dyn{};
            GimmickStaticCacheEntry st{};
            seh_inspect_gimmick_dynamic(syms_, gcomp, hier_parent, hier_root, world.self_actor_key, dyn);
            if (dyn.active) {
                lookup_gimmick_static_cached(dyn.gimmick_key, st);
            }
            ItemStaticCacheEntry item_st{};
            const bool has_item_st = dyn.has_direct_item && lookup_item_static_cached(dyn.direct_item_key, item_st);
            Logger::instance().info(
                "  [%02u] key=0x%X type=%u dist=%.2fm flags=0x%02X holder=0x%X owner=0x%X hierP=0x%X hierR=0x%X own=%u owned=%d gKey=%u active=%d item=%d(iKey=%u,rar=%d,iType=0x%02X,cat=%u,furn=%d,int=%d) gather=%d(sub=%u,known=%d) pickup=%d steal=%d",
                listed, key, static_cast<unsigned>(type), dist_m,
                static_cast<unsigned>(dyn.flags), dyn.holder_actor_key, dyn.owner_actor_key,
                dyn.hier_parent_key, dyn.hier_root_key,
                static_cast<unsigned>(dyn.ownership_state), dyn.is_owned_by_others ? 1 : 0,
                static_cast<unsigned>(dyn.gimmick_key), dyn.active ? 1 : 0,
                dyn.has_direct_item ? 1 : 0, static_cast<unsigned>(dyn.direct_item_key),
                has_item_st ? static_cast<int>(item_st.rarity) : -1,
                has_item_st ? static_cast<unsigned>(item_st.item_type) : 0xFFu,
                has_item_st ? static_cast<unsigned>(item_st.category_idx) : 0xFFFFu,
                ((has_item_st && item_st.is_furniture) || st.is_housing_gimmick) ? 1 : 0,
                (has_item_st && is_non_lootable_internal_item_type(item_st.item_type)) ? 1 : 0,
                st.has_gather_drops ? 1 : 0, static_cast<unsigned>(st.gather_sub_kind),
                st.has_known_gather_sub_kind ? 1 : 0,
                st.has_pickup_interaction ? 1 : 0, st.has_steal_interaction ? 1 : 0);
        } else if (type == kActorTypeCritter) {
            CharacterCritterCacheEntry crit_st{};
            const bool has_push = is_alive_critter && lookup_character_push_item_cached(char_key, crit_st) &&
                crit_st.push_item_key != 0xFFFFu;
            ItemStaticCacheEntry item_st{};
            const bool has_item = has_push && lookup_item_static_cached(crit_st.push_item_key, item_st);
            bool raw_dead = false;
            uint8_t rolled = 0;
            uint32_t cnt58 = 0, cnt48 = 0;
            seh_scan_loot_comp_raw(reinterpret_cast<const uint8_t*>(lcomp), raw_dead, &rolled, &cnt58, &cnt48);
            Logger::instance().info(
                "  [%02u] key=0x%X type=%u dist=%.2fm charKey=%u dead=%d alive=%d catchable=%d(iKey=%u,rar=%d,type=0x%02X,fish=%d,bird=%d) deadDrops=%d(raw=%d,roll=%u,c58=%u,c48=%u)",
                listed, key, static_cast<unsigned>(type), dist_m,
                static_cast<unsigned>(char_key), is_dead ? 1 : 0, is_alive_critter ? 1 : 0,
                has_push ? 1 : 0, static_cast<unsigned>(crit_st.push_item_key),
                has_item ? static_cast<int>(item_st.rarity) : -1,
                has_item ? static_cast<unsigned>(item_st.item_type) : 0xFFu,
                (has_item && is_fish_item_type(item_st.item_type)) ? 1 : 0,
                (has_push && crit_st.is_bird) ? 1 : 0,
                dead_drops ? 1 : 0, raw_dead ? 1 : 0, static_cast<unsigned>(rolled), cnt58, cnt48);
        } else {
            bool raw_dead = false;
            uint8_t rolled = 0;
            uint32_t cnt58 = 0, cnt48 = 0;
            seh_scan_loot_comp_raw(reinterpret_cast<const uint8_t*>(lcomp), raw_dead, &rolled, &cnt58, &cnt48);
            Logger::instance().info(
                "  [%02u] key=0x%X type=%u dist=%.2fm charKey=%u dead=%d deadDrops=%d(raw=%d,roll=%u,c58=%u,c48=%u)",
                listed, key, static_cast<unsigned>(type), dist_m,
                static_cast<unsigned>(char_key), is_dead ? 1 : 0,
                dead_drops ? 1 : 0, raw_dead ? 1 : 0, static_cast<unsigned>(rolled), cnt58, cnt48);
        }
        ++listed;
    }
    NearbyLoveInterestGuide guide{};
    uint32_t prot_gifts = 0;
    if (probe_nearby_love_interest_guide(cfg, guide, prot_gifts, 25.0f) && guide.found) {
        Logger::instance().info(
            "--- Nearby Love Interest Gifting Guide: '%s' (charIdx=%u dist=%.1fm, %u total protected gift items) ---",
            guide.npc_name.c_str(), static_cast<unsigned>(guide.char_idx), guide.distance_meters, prot_gifts);
        for (const auto& g : guide.gifts) {
            Logger::instance().info(
                "  Gift: %s=%u name='%s' +Aff=%lld +Fr=%lld inBag=%u",
                g.is_group ? "groupIdx" : "itemIdx",
                static_cast<unsigned>(g.is_group ? g.group_idx : g.item_idx),
                g.item_name.c_str(),
                static_cast<long long>(g.reward_affinity),
                static_cast<long long>(g.reward_friendly),
                g.owned_count);
        }
    }
    Logger::instance().info("--- End DumpNearby (%u actors listed) ---", listed);
    Logger::instance().flush();
}

} // namespace nax
