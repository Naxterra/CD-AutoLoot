#include "aob_scanner.h"
#include "config.h"
#include "localization.h"
#include "logger.h"
#include "loot_engine.h"
#include "ui_sound.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <locale>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

struct TestFailure {
    const char* name;
    const char* expr;
    int line;
};

std::vector<TestFailure> g_failures;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            g_failures.push_back({current_test_name, #cond, __LINE__});          \
            return false;                                                        \
        }                                                                        \
    } while (0)

bool run_test(const char* name, bool (*fn)(const char*)) {
    const bool ok = fn(name);
    if (ok) {
        ++g_passed;
        std::printf("[PASS] tests/test_main.cpp::%s\n", name);
    } else {
        ++g_failed;
        std::printf("[FAIL] tests/test_main.cpp::%s\n", name);
    }
    return ok;
}

bool aob_pattern_matches_unique_sequence_with_wildcards(const char* current_test_name) {
    const uint8_t buf[] = {
        0x90, 0x48, 0x8B, 0x05, 0x11, 0x22, 0x33, 0x44, 0x48, 0x8B, 0x88, 0xC8, 0x00, 0x00, 0x00, 0xC3
    };
    const auto pat = nax::parse_aob("48 8B 05 ?? ?? ?? ?? 48 8B 88 C8 00 00 00");
    CHECK(pat.valid());
    size_t offset = 999;
    CHECK(nax::find_aob_unique(buf, sizeof(buf), pat, offset));
    CHECK(offset == 1);
    return true;
}

bool aob_pattern_rejects_ambiguous_multiple_hits(const char* current_test_name) {
    const uint8_t buf[] = {
        0x48, 0x8B, 0x05, 0x01, 0x02, 0x03, 0x04,
        0x90,
        0x48, 0x8B, 0x05, 0x05, 0x06, 0x07, 0x08
    };
    const auto pat = nax::parse_aob("48 8B 05 ?? ?? ?? ??");
    CHECK(pat.valid());
    size_t offset = 0;
    CHECK(!nax::find_aob_unique(buf, sizeof(buf), pat, offset));
    CHECK(nax::find_aob_all(buf, sizeof(buf), pat).size() == 2);
    return true;
}

bool aob_parser_rejects_malformed_hex_and_all_wildcards(const char* current_test_name) {
    CHECK(!nax::parse_aob("48 8B 0Z").valid());
    CHECK(!nax::parse_aob("48 8").valid());
    const uint8_t buf[] = {0x10, 0x20, 0x30};
    const auto all_wild = nax::parse_aob("?? ??");
    size_t off = 0;
    CHECK(!nax::find_aob_unique(buf, sizeof(buf), all_wild, off));
    return true;
}

bool aob_readable_scanner_skips_noaccess_pages_and_finds_unique_hit(const char* current_test_name) {
    // Allocate 3 pages: [RW][NOACCESS][RW], put a unique pattern in page 3, verify scan succeeds without faulting.
    constexpr size_t kPage = 4096;
    auto* mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kPage * 3, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    CHECK(mem != nullptr);
    const uint8_t needle[] = {0x48, 0x8B, 0x05, 0xDE, 0xAD, 0xBE, 0xEF, 0x90};
    std::memcpy(mem + kPage * 2 + 123, needle, sizeof(needle));

    DWORD old_prot = 0;
    CHECK(VirtualProtect(mem + kPage, kPage, PAGE_NOACCESS, &old_prot) != 0);

    const auto pat = nax::parse_aob("48 8B 05 ?? ?? ?? ?? 90");
    size_t off = 0;
    const bool found = nax::find_aob_unique_readable(mem, kPage * 3, pat, off);

    VirtualFree(mem, 0, MEM_RELEASE);
    CHECK(found);
    CHECK(off == kPage * 2 + 123);
    return true;
}

bool pe_section_finder_validates_loaded_self_and_rejects_invalid_headers(const char* current_test_name) {
    const uintptr_t self_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    nax::SectionSpan text{};
    CHECK(nax::find_loaded_pe_section(self_base, ".text", text));
    CHECK(text.data != nullptr && text.size > 0 && text.image_size > text.rva);

    nax::SectionSpan primary{};
    CHECK(nax::find_loaded_pe_primary_code_section(self_base, primary));
    CHECK(primary.data == text.data && primary.size == text.size && primary.rva == text.rva);

    nax::SectionSpan bad{};
    CHECK(!nax::find_loaded_pe_section(0, ".text", bad));
    CHECK(!nax::find_loaded_pe_primary_code_section(0, bad));
    const uint8_t junk[64] = {'B', 'A', 'D', 0};
    CHECK(!nax::find_loaded_pe_section(reinterpret_cast<uintptr_t>(junk), ".text", bad));
    CHECK(!nax::find_loaded_pe_primary_code_section(reinterpret_cast<uintptr_t>(junk), bad));
    return true;
}

bool rip_relative_resolver_handles_positive_negative_and_null(const char* current_test_name) {
    // 48 8B 05 10 00 00 00 at VA 0x140001000 -> target = 0x140001007 + 0x10 = 0x140001017
    const uint8_t pos_ins[] = {0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00};
    CHECK(nax::resolve_rip_relative(pos_ins, 0x140001000ULL, 3, 7) == 0x140001017ULL);

    // E8 F0 FF FF FF at VA 0x140002000 -> target = 0x140002005 - 0x10 = 0x140001FF5
    const uint8_t neg_ins[] = {0xE8, 0xF0, 0xFF, 0xFF, 0xFF};
    CHECK(nax::resolve_rip_relative(neg_ins, 0x140002000ULL, 1, 5) == 0x140001FF5ULL);

    CHECK(nax::resolve_rip_relative(nullptr, 0x140002000ULL, 1, 5) == 0ULL);
    return true;
}

bool config_parser_clamps_out_of_range_and_rejects_negative_and_overflow_u32(const char* current_test_name) {
    const std::string ini =
        "\xEF\xBB\xBF"
        "[General]\n"
        "Enabled=false\n"
        "RangeMeters=9999.0\n"
        "ScanIntervalMs=-1\n"
        "ActorCooldownMs=999999999999999\n"
        "MaxLootsPerTick=0\n"
        "UnitsPerMeter=-50\n"
        "[Categories]\n"
        "LootDeadBodies=0\n"
        "LootGroundItems=yes\n"
        "LootGatherables=invalid_bool\n"
        "[Safety]\n"
        "AllowStealing=1\n"
        "[Hotkeys]\n"
        "HotkeyToggle=0x75\n"
        "HotkeyInstantSweep=0x1FF\n"
        "HotkeyCycleRange=-5\n";

    const nax::AutoLootConfig cfg = nax::parse_config_text(ini);
    CHECK(!cfg.enabled);
    CHECK(std::fabs(cfg.range_meters - 200.0f) < 0.001f);
    CHECK(cfg.scan_interval_ms == 250u);      // -1 rejected, keeps default 250
    CHECK(cfg.actor_cooldown_ms == 1500u);    // overflow rejected, keeps default 1500
    CHECK(cfg.max_loots_per_tick == 1u);
    CHECK(std::fabs(cfg.units_per_meter - 0.0f) < 0.001f);
    CHECK(!cfg.loot_dead_bodies);
    CHECK(cfg.loot_ground_items);
    CHECK(cfg.loot_gatherables);              // invalid bool keeps default (true)
    CHECK(cfg.allow_stealing);
    CHECK(cfg.hotkey_toggle == 0x75u);
    CHECK(cfg.hotkey_instant_sweep == 0x77u); // > 0xFE rejected, keeps default F8
    CHECK(cfg.hotkey_cycle_range == 0x78u);   // negative rejected, keeps default F9
    return true;
}

bool config_serializer_round_trips_custom_hotkeys_and_ignores_process_locale(const char* current_test_name) {
    nax::AutoLootConfig custom{};
    custom.range_meters = 42.5f;
    custom.hotkey_toggle = 0x70;        // VK_F1
    custom.hotkey_instant_sweep = 0;    // disabled
    custom.hotkey_cycle_range = 0x71;   // VK_F2
    custom.hotkey_dump_nearby = 0x72;   // VK_F3

    const std::string text = nax::build_default_config_ini(custom);
    const nax::AutoLootConfig parsed = nax::parse_config_text(text);
    CHECK(std::fabs(parsed.range_meters - 42.5f) < 0.001f);
    CHECK(parsed.hotkey_toggle == 0x70u);
    CHECK(parsed.hotkey_instant_sweep == 0u);
    CHECK(parsed.hotkey_cycle_range == 0x71u);
    CHECK(parsed.hotkey_dump_nearby == 0x72u);
    return true;
}

bool reload_config_file_preserves_existing_config_when_missing_or_empty(const char* current_test_name) {
    wchar_t temp_dir[MAX_PATH] = {};
    CHECK(GetTempPathW(MAX_PATH, temp_dir) > 0);
    const std::wstring test_file = std::wstring(temp_dir) + L"nax_autoloot_empty_reload_test.ini";
    const std::wstring create_file = std::wstring(temp_dir) + L"nax_autoloot_create_status_test.ini";
    DeleteFileW(create_file.c_str());

    // Missing file creates defaults and reports Created; subsequent load reports Loaded.
    nax::AutoLootConfig fresh{};
    CHECK(nax::load_or_create_config_file(create_file, fresh) == nax::ConfigLoadStatus::Created);
    CHECK(nax::load_or_create_config_file(create_file, fresh) == nax::ConfigLoadStatus::Loaded);
    DeleteFileW(create_file.c_str());

    // Create an empty file simulating a mid-save editor truncation.
    HANDLE h = CreateFileW(test_file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE);
    CloseHandle(h);

    nax::AutoLootConfig cfg{};
    cfg.range_meters = 77.0f;
    cfg.allow_stealing = true;

    const bool ok = nax::reload_config_file(test_file, cfg);
    const nax::ConfigLoadStatus st = nax::load_or_create_config_file(test_file, cfg);
    DeleteFileW(test_file.c_str());

    CHECK(!ok);
    CHECK(st == nax::ConfigLoadStatus::Failed);
    CHECK(std::fabs(cfg.range_meters - 77.0f) < 0.001f);
    CHECK(cfg.allow_stealing);
    return true;
}

bool stealable_or_unverified_gimmick_skipped_by_default_and_allowed_when_opted_in(const char* current_test_name) {
    nax::AutoLootConfig cfg{};

    // Case 1: Verified StealItem interaction must be skipped unless AllowStealing=1.
    nax::LootCandidate steal_cand{};
    steal_cand.actor_key = 0x1001;
    steal_cand.actor_type = 7;
    steal_cand.distance_units = 250.0f;
    steal_cand.gimmick_active = true;
    steal_cand.has_direct_item = true;
    steal_cand.has_steal_interaction = true;
    steal_cand.steal_check_completed = true;

    CHECK(nax::classify_candidate(steal_cand, cfg, 2500.0f) == nax::LootActionKind::None);

    // Case 2: Fail-closed when steal check did not complete (e.g., partial interaction lookup failure).
    nax::LootCandidate unverified_cand{};
    unverified_cand.actor_key = 0x1002;
    unverified_cand.actor_type = 7;
    unverified_cand.distance_units = 250.0f;
    unverified_cand.gimmick_active = true;
    unverified_cand.has_direct_item = true;
    unverified_cand.has_pickup_interaction = true;
    unverified_cand.has_steal_interaction = false;
    unverified_cand.steal_check_completed = false;

    CHECK(nax::classify_candidate(unverified_cand, cfg, 2500.0f) == nax::LootActionKind::None);

    // Case 3: Instance-owned gimmick (eOwnershipState Possesion/Shop) must be skipped even without StealItem interaction.
    nax::LootCandidate owned_cand{};
    owned_cand.actor_key = 0x1003;
    owned_cand.actor_type = 7;
    owned_cand.distance_units = 250.0f;
    owned_cand.gimmick_active = true;
    owned_cand.has_direct_item = true;
    owned_cand.has_pickup_interaction = true;
    owned_cand.has_steal_interaction = false;
    owned_cand.is_owned_by_others = true;
    owned_cand.steal_check_completed = true;

    CHECK(nax::classify_candidate(owned_cand, cfg, 2500.0f) == nax::LootActionKind::None);

    // Opting in to AllowStealing permits all three.
    cfg.allow_stealing = true;
    CHECK(nax::classify_candidate(steal_cand, cfg, 2500.0f) == nax::LootActionKind::GroundItem);
    CHECK(nax::classify_candidate(unverified_cand, cfg, 2500.0f) == nax::LootActionKind::GroundItem);
    CHECK(nax::classify_candidate(owned_cand, cfg, 2500.0f) == nax::LootActionKind::GroundItem);
    return true;
}

bool catchable_insects_and_butterflies_are_scheduled_and_respect_config(const char* current_test_name) {
    nax::AutoLootConfig cfg{};

    nax::LootCandidate butterfly{};
    butterfly.actor_key = 0xB010034F;
    butterfly.gimmick_key = 3895;
    butterfly.actor_type = 6;
    butterfly.distance_units = 3.9f;
    butterfly.has_catchable_critter = true;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::Critter);

    // Non-catchable type=6 creature (e.g., CharacterStaticInfo+0x70 == 0xFFFF) must be skipped.
    nax::LootCandidate non_catchable = butterfly;
    non_catchable.has_catchable_critter = false;
    CHECK(nax::classify_candidate(non_catchable, cfg, 25.0f) == nax::LootActionKind::None);

    // Disabling LootCritters skips even catchable critters.
    cfg.loot_critters = false;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::None);

    // Config parser round-trips LootCritters=0 cleanly.
    const auto parsed = nax::parse_config_text("[Categories]\nLootCritters=0\n");
    CHECK(!parsed.loot_critters);
    return true;
}

bool self_actor_living_npcs_and_inactive_gimmicks_are_never_looted(const char* current_test_name) {
    const nax::AutoLootConfig cfg{};

    nax::LootCandidate self_cand{};
    self_cand.actor_key = 0x10;
    self_cand.actor_type = 1;
    self_cand.is_self = true;
    self_cand.has_unlooted_dead_drops = true;
    CHECK(nax::classify_candidate(self_cand, cfg, 2500.0f) == nax::LootActionKind::None);

    nax::LootCandidate living_npc{};
    living_npc.actor_key = 0x20;
    living_npc.actor_type = 5;
    living_npc.distance_units = 100.0f;
    living_npc.has_unlooted_dead_drops = false;
    CHECK(nax::classify_candidate(living_npc, cfg, 2500.0f) == nax::LootActionKind::None);

    nax::LootCandidate door_gimmick{};
    door_gimmick.actor_key = 0x30;
    door_gimmick.actor_type = 7;
    door_gimmick.distance_units = 100.0f;
    door_gimmick.gimmick_active = true;
    door_gimmick.has_direct_item = false;
    door_gimmick.has_gather_drops = false;
    door_gimmick.steal_check_completed = true;
    CHECK(nax::classify_candidate(door_gimmick, cfg, 2500.0f) == nax::LootActionKind::None);

    nax::LootCandidate depleted_herb{};
    depleted_herb.actor_key = 0x31;
    depleted_herb.actor_type = 7;
    depleted_herb.distance_units = 100.0f;
    depleted_herb.gimmick_active = false;
    depleted_herb.has_gather_drops = true;
    depleted_herb.steal_check_completed = true;
    CHECK(nax::classify_candidate(depleted_herb, cfg, 2500.0f) == nax::LootActionKind::None);

    nax::LootCandidate nan_dist{};
    nan_dist.actor_key = 0x32;
    nan_dist.actor_type = 5;
    nan_dist.distance_units = std::numeric_limits<float>::quiet_NaN();
    nan_dist.has_unlooted_dead_drops = true;
    CHECK(nax::classify_candidate(nan_dist, cfg, 2500.0f) == nax::LootActionKind::None);

    return true;
}

bool scheduler_enforces_range_dedup_cooldown_nonmonotonic_time_and_per_tick_cap(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.max_loots_per_tick = 2;
    cfg.actor_cooldown_ms = 1000;

    std::vector<nax::LootCandidate> cands;
    // Duplicate actor_key 0x500 twice in the same snapshot to verify per-tick deduplication.
    for (int dup = 0; dup < 2; ++dup) {
        nax::LootCandidate d{};
        d.actor_key = 0x500;
        d.actor_type = 7;
        d.distance_units = 200.0f;
        d.gimmick_active = true;
        d.has_gather_drops = true;
        d.has_pickup_interaction = true;
        d.steal_check_completed = true;
        cands.push_back(d);
    }
    for (uint32_t i = 1; i < 4; ++i) {
        nax::LootCandidate c{};
        c.actor_key = 0x500 + i;
        c.actor_type = 7;
        c.distance_units = (i == 3) ? 5000.0f : 300.0f; // 4th actor is out of range
        c.gimmick_active = true;
        c.has_gather_drops = true;
        c.has_pickup_interaction = true;
        c.steal_check_completed = true;
        cands.push_back(c);
    }

    nax::LootScheduler sched;
    auto first = sched.select_actions(cands, cfg, 2500.0f, 10000);
    CHECK(first.size() == 2);
    CHECK(first[0].actor_key == 0x500);
    CHECK(first[1].actor_key == 0x501);
    for (const auto& a : first) {
        sched.record_dispatched(a.actor_key, 10000);
    }

    // Non-monotonic timestamp (now_ms < last_attempt) must not underflow and bypass cooldown.
    auto backwards = sched.select_actions(cands, cfg, 2500.0f, 9500);
    CHECK(backwards.size() == 1);
    CHECK(backwards[0].actor_key == 0x502);

    // Within cooldown window, only the 3rd in-range actor (0x502) should be picked; 0x503 is out of range.
    auto second = sched.select_actions(cands, cfg, 2500.0f, 10500);
    CHECK(second.size() == 1);
    CHECK(second[0].actor_key == 0x502);

    // After cooldown expires, 0x500 and 0x501 become eligible again.
    auto third = sched.select_actions(cands, cfg, 2500.0f, 11500);
    CHECK(third.size() == 2);
    CHECK(third[0].actor_key == 0x500);
    return true;
}

bool pickup_timer_payload_matches_verified_13_byte_wire_layout(const char* current_test_name) {
    const auto p = nax::make_pickup_timer_payload(0x12345678u, 1);
    uint8_t raw[13] = {};
    std::memcpy(raw, &p, sizeof(raw));
    CHECK(raw[0] == 0x0E && raw[1] == 0x08); // opcode 0x080E LE
    CHECK(raw[2] == 0xFF);                   // channel
    CHECK(raw[3] == 0x01);                   // mode
    CHECK(raw[4] == 0x78 && raw[5] == 0x56 && raw[6] == 0x34 && raw[7] == 0x12); // actorKey LE
    CHECK(raw[8] == 0x01 && raw[9] == 0x01); // flags 0x0101
    CHECK(raw[10] == 0x00);                  // pad
    CHECK(raw[11] == 0xFF && raw[12] == 0x00); // extra 0x00FF
    return true;
}

bool server_loot_payload_and_failure_backoff_behave_as_specified(const char* current_test_name) {
    const auto p = nax::make_server_loot_payload(0x11223344u, nax::LootActionKind::Gatherable, 8515u);
    CHECK(sizeof(p) == 13);
    CHECK(p.magic == nax::kNaxServerLootMagic);
    CHECK(p.target_actor_key == 0x11223344u);
    CHECK(p.gimmick_key == 8515u);
    CHECK(p.action_kind == static_cast<uint8_t>(nax::LootActionKind::Gatherable));

    nax::AutoLootConfig cfg{};
    cfg.actor_cooldown_ms = 1000;
    cfg.max_loots_per_tick = 4;

    nax::LootCandidate cand{};
    cand.actor_key = 0x900;
    cand.gimmick_key = 8515;
    cand.actor_type = 7;
    cand.distance_units = 200.0f;
    cand.gimmick_active = true;
    cand.has_gather_drops = true;
    cand.has_pickup_interaction = true;
    cand.steal_check_completed = true;

    nax::LootScheduler sched;
    sched.record_backoff(0x900, 10000, 15000);
    // Still blocked well past normal 1s cooldown, and must survive prune_expired(15000, 1000).
    sched.prune_expired(15000, cfg.actor_cooldown_ms);
    CHECK(sched.select_actions({cand}, cfg, 2500.0f, 20000).empty());
    // Eligible once the 15s failure backoff window expires.
    const auto after = sched.select_actions({cand}, cfg, 2500.0f, 25001);
    CHECK(after.size() == 1);
    CHECK(after[0].actor_key == 0x900);
    CHECK(after[0].gimmick_key == 8515);
    return true;
}

bool units_per_meter_autodetects_centimeters_defaults_safe_on_zero_and_respects_override(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    CHECK(std::fabs(nax::resolve_units_per_meter(cfg, 350.0f) - 100.0f) < 0.001f);
    CHECK(std::fabs(nax::resolve_units_per_meter(cfg, 0.0f) - 100.0f) < 0.001f);
    CHECK(std::fabs(nax::resolve_units_per_meter(cfg, -5.0f) - 100.0f) < 0.001f);
    CHECK(std::fabs(nax::resolve_units_per_meter(cfg, 4.5f) - 1.0f) < 0.001f);
    cfg.units_per_meter = 50.0f;
    CHECK(std::fabs(nax::resolve_units_per_meter(cfg, 350.0f) - 50.0f) < 0.001f);
    return true;
}

bool logger_buffers_info_and_flushes_on_dirty_or_warn(const char* current_test_name) {
    wchar_t temp_dir[MAX_PATH] = {};
    CHECK(GetTempPathW(MAX_PATH, temp_dir) > 0);
    const std::wstring log_file = std::wstring(temp_dir) + L"nax_autoloot_logger_flush_test.log";
    DeleteFileW(log_file.c_str());

    auto read_all = [&]() -> std::string {
        std::ifstream ifs(log_file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    };

    nax::Logger::instance().init(log_file);
    nax::Logger::instance().info("buffered-info-line");
    nax::Logger::instance().flush_if_dirty();
    const std::string after_dirty_flush = read_all();
    CHECK(after_dirty_flush.find("buffered-info-line") != std::string::npos);

    nax::Logger::instance().warn("immediate-warn-line");
    const std::string after_warn = read_all();
    CHECK(after_warn.find("immediate-warn-line") != std::string::npos);

    nax::Logger::instance().shutdown();
    DeleteFileW(log_file.c_str());
    return true;
}

bool range_preset_cycle_wraps_cleanly(const char* current_test_name) {
    CHECK(std::fabs(nax::next_range_preset(10.0f) - 20.0f) < 0.001f);
    CHECK(std::fabs(nax::next_range_preset(25.0f) - 35.0f) < 0.001f);
    CHECK(std::fabs(nax::next_range_preset(50.0f) - 100.0f) < 0.001f);
    CHECK(std::fabs(nax::next_range_preset(100.0f) - 10.0f) < 0.001f);
    return true;
}

bool push_char_once_timer_payload_matches_verified_8_byte_wire_layout(const char* current_test_name) {
    const auto p = nax::make_push_char_timer_payload(0xB0100188u, 3);
    uint8_t raw[8] = {};
    std::memcpy(raw, &p, sizeof(raw));
    CHECK(raw[0] == 0x04 && raw[1] == 0x08); // opcode 0x0804 LE
    CHECK(raw[2] == 0xFF);                   // channel
    CHECK(raw[3] == 0x88 && raw[4] == 0x01 && raw[5] == 0x10 && raw[6] == 0xB0); // target_actor_key LE
    CHECK(raw[7] == 0x03);                   // add_reason
    return true;
}

bool inventory_full_guard_pauses_when_full_and_clamps_budget_to_free_slots(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.max_loots_per_tick = 8;
    cfg.stop_when_inventory_full = true;
    cfg.inventory_free_slot_reserve = 0u;

    // Full or over-full main inventory returns 0 budget (auto-loot paused).
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 56, 56}) == 0u);
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 63, 56}) == 0u);

    // Near-full inventory clamps per-tick dispatch budget to remaining free slots minus in-flight tasks.
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 54, 56}) == 2u);
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 54, 56}, 1u) == 1u);
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 54, 56}, 2u) == 0u);
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 40, 56}) == 8u);

    // Unknown/unavailable inventory capacity falls back to configured per-tick cap.
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{false, 56, 56}) == 8u);

    // Disabling StopWhenInventoryFull restores full configured budget even when full.
    cfg.stop_when_inventory_full = false;
    CHECK(nax::compute_effective_loot_budget(cfg, nax::InventoryCapacity{true, 56, 56}) == 8u);
    return true;
}

bool inventory_free_slot_reserve_and_suppress_notifications_clamp_and_round_trip(const char* current_test_name) {
    // Default config keeps 2 free slots open for quest rewards and defaults SuppressLootNotifications to OFF.
    const nax::AutoLootConfig def{};
    CHECK(def.stop_when_inventory_full);
    CHECK(def.inventory_free_slot_reserve == 2u);
    CHECK(!def.suppress_loot_notifications);

    // Reserve of 2 pauses when 2 or fewer free slots remain and clamps budget to (free_slots - reserve - in_flight).
    const nax::InventoryCapacity inv_two_free{true, 54, 56};
    const nax::InventoryCapacity inv_four_free{true, 52, 56};
    CHECK(inv_two_free.is_full(2u));
    CHECK(!inv_four_free.is_full(2u));
    CHECK(nax::compute_effective_loot_budget(def, inv_two_free) == 0u);
    CHECK(nax::compute_effective_loot_budget(def, inv_four_free) == 2u);
    CHECK(nax::compute_effective_loot_budget(def, inv_four_free, 1u) == 1u);
    CHECK(nax::compute_effective_loot_budget(def, inv_four_free, 2u) == 0u);

    // Out-of-range reserve clamps to 20, and both keys round-trip cleanly through INI serialization.
    const nax::AutoLootConfig clamped = nax::parse_config_text(
        "[Safety]\nInventoryFreeSlotReserve=99\nSuppressLootNotifications=1\n");
    CHECK(clamped.inventory_free_slot_reserve == 20u);
    CHECK(clamped.suppress_loot_notifications);

    nax::AutoLootConfig custom{};
    custom.inventory_free_slot_reserve = 5u;
    custom.suppress_loot_notifications = true;
    const std::string ini = nax::build_default_config_ini(custom);
    const nax::AutoLootConfig reloaded = nax::parse_config_text(ini);
    CHECK(reloaded.inventory_free_slot_reserve == 5u);
    CHECK(reloaded.suppress_loot_notifications);
    return true;
}

bool insects_split_released_creatures_and_player_housing_guards_behave_as_specified(const char* current_test_name) {
    // 1. Insects (0x1A) toggle independently from small land critters (0x01/0x02), birds, and fish.
    nax::AutoLootConfig cfg{};
    CHECK(cfg.loot_insects);
    CHECK(cfg.loot_critters);
    CHECK(cfg.protect_released_creatures);
    CHECK(cfg.pause_near_player_housing);

    nax::LootCandidate butterfly{};
    butterfly.actor_key = 0x9001u;
    butterfly.actor_type = 6u;
    butterfly.distance_units = 5.0f;
    butterfly.has_catchable_critter = true;
    butterfly.has_known_critter_type = true;
    butterfly.has_known_bird_type = true;
    butterfly.is_insect_critter = true;

    nax::LootCandidate frog{};
    frog.actor_key = 0x9002u;
    frog.actor_type = 6u;
    frog.distance_units = 5.0f;
    frog.has_catchable_critter = true;
    frog.has_known_critter_type = true;
    frog.has_known_bird_type = true;
    frog.is_insect_critter = false;

    // Insects ON, Small Animals OFF -> catches butterfly, skips frog.
    cfg.loot_insects = true;
    cfg.loot_critters = false;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::Critter);
    CHECK(nax::classify_candidate(frog, cfg, 25.0f) == nax::LootActionKind::None);

    // Insects OFF, Small Animals ON -> skips butterfly, catches frog.
    cfg.loot_insects = false;
    cfg.loot_critters = true;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(frog, cfg, 25.0f) == nax::LootActionKind::Critter);

    // Fail-safe: unknown critter item type is skipped when LootInsects=0.
    nax::LootCandidate unknown_critter = frog;
    unknown_critter.has_known_critter_type = false;
    CHECK(nax::classify_candidate(unknown_critter, cfg, 25.0f) == nax::LootActionKind::None);

    // 2. Player-placed / released creature guard blocks when ProtectReleasedCreatures=1.
    cfg.loot_insects = true;
    butterfly.is_player_placed_or_released_critter = true;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::None);
    cfg.protect_released_creatures = false;
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::Critter);

    // 3. Ownership and player-housing gimmick helpers.
    constexpr uint32_t kSelfKey = 0xA0100001u;
    constexpr uint32_t kNpcKey = 0xB0200002u;
    CHECK(nax::is_critter_owned_by_player(kSelfKey, 0u, 0u, kSelfKey));
    CHECK(nax::is_critter_owned_by_player(0u, kSelfKey, 0u, kSelfKey));
    CHECK(nax::is_critter_owned_by_player(0u, 0u, kSelfKey, kSelfKey));
    CHECK(!nax::is_critter_owned_by_player(0u, 0u, 0u, kSelfKey));
    CHECK(!nax::is_critter_owned_by_player(kNpcKey, 0u, 0u, kSelfKey));

    CHECK(nax::is_player_owned_housing_gimmick(true, kSelfKey, kSelfKey));
    CHECK(!nax::is_player_owned_housing_gimmick(false, kSelfKey, kSelfKey));
    CHECK(!nax::is_player_owned_housing_gimmick(true, 0u, kSelfKey));
    CHECK(!nax::is_player_owned_housing_gimmick(true, kNpcKey, kSelfKey));

    // 4. ReleasedCreatureTracker: manual bag decrease protects newly spawned creature, mod removals do not.
    nax::ReleasedCreatureTracker tracker;
    constexpr uint16_t kFrogItem = 5100u;
    constexpr uint16_t kButterflyItem = 5200u;
    tracker.observe_inventory({{kFrogItem, 3}, {kButterflyItem, 2}}, 1000ULL);
    // Pre-existing wild butterfly seen before any release is not protected.
    CHECK(!tracker.observe_and_check_critter(0x1111u, kButterflyItem, 6.0f, 1500ULL));

    // Mod-driven removal (Auto-Sell / Auto-Butcher) must NOT open a release window.
    tracker.note_mod_removed_item(kButterflyItem, 1, 1800ULL);
    tracker.observe_inventory({{kFrogItem, 3}, {kButterflyItem, 1}}, 2000ULL);
    CHECK(!tracker.observe_and_check_critter(0x2222u, kButterflyItem, 3.0f, 2500ULL));

    // Expired mod-removal credit (e.g. failed sell > 10s ago) must NOT cancel a later manual release.
    tracker.note_mod_removed_item(kButterflyItem, 1, 3000ULL);
    tracker.prune(15000ULL);
    tracker.observe_inventory({{kFrogItem, 3}, {kButterflyItem, 0}}, 15100ULL);
    CHECK(tracker.observe_and_check_critter(0x2223u, kButterflyItem, 4.0f, 15200ULL));

    // Player manually releases 1 frog from inventory -> newly spawned frog nearby is permanently protected.
    tracker.observe_inventory({{kFrogItem, 2}, {kButterflyItem, 0}}, 16000ULL);
    CHECK(tracker.observe_and_check_critter(0x3333u, kFrogItem, 4.0f, 16500ULL));
    // Even after the 12s release window expires, the released frog actor remains protected while alive.
    tracker.prune(35000ULL);
    CHECK(tracker.observe_and_check_critter(0x3333u, kFrogItem, 10.0f, 35000ULL));
    // A different wild frog spawning later (after window expired) is not protected.
    CHECK(!tracker.observe_and_check_critter(0x4444u, kFrogItem, 5.0f, 35500ULL));

    // 5. Legacy INI inheritance (missing LootInsects inherits LootCritters) and round-trip.
    const nax::AutoLootConfig legacy = nax::parse_config_text("[Categories]\nLootCritters=0\n");
    CHECK(!legacy.loot_critters);
    CHECK(!legacy.loot_insects);

    nax::AutoLootConfig custom{};
    custom.loot_insects = true;
    custom.loot_critters = false;
    custom.protect_released_creatures = false;
    custom.pause_near_player_housing = false;
    const nax::AutoLootConfig rt = nax::parse_config_text(nax::build_default_config_ini(custom));
    CHECK(rt.loot_insects);
    CHECK(!rt.loot_critters);
    CHECK(!rt.protect_released_creatures);
    CHECK(!rt.pause_near_player_housing);
    return true;
}

bool auto_sell_equipment_refinement_filter_protects_refined_gear_and_round_trips(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.auto_sell_enabled = true;
    cfg.keep_best_equipment_per_type = false;
    cfg.sell_default_below_rarity = nax::kSellBelowAll; // Sell All rarities
    CHECK(cfg.sell_equipment_below_refinement == 0u);

    auto make_sword = [](uint16_t slot, uint16_t refinement, uint8_t rarity) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = static_cast<uint16_t>(3000u + slot);
        c.count = 1;
        c.item_type = 0x03u; // Armor/Equipment
        c.item_rarity = rarity;
        c.refinement_level = refinement;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        return c;
    };

    const auto gear_plus0 = make_sword(1, 0, 0);
    const auto gear_plus2 = make_sword(2, 2, 0);
    const auto gear_plus5 = make_sword(3, 5, 0);

    // 0 (Any / Off): sells all unrefined and refined equipment matching the rarity rule.
    CHECK(nax::should_auto_sell_item(gear_plus0, cfg));
    CHECK(nax::should_auto_sell_item(gear_plus2, cfg));
    CHECK(nax::should_auto_sell_item(gear_plus5, cfg));

    // 1 (< +1): sells only unrefined (+0) equipment, protects +1 and up.
    cfg.sell_equipment_below_refinement = 1u;
    CHECK(nax::should_auto_sell_item(gear_plus0, cfg));
    CHECK(!nax::should_auto_sell_item(gear_plus2, cfg));
    CHECK(!nax::should_auto_sell_item(gear_plus5, cfg));

    // 5 (< +5): sells +0 and +2, protects +5 and up.
    cfg.sell_equipment_below_refinement = 5u;
    CHECK(nax::should_auto_sell_item(gear_plus0, cfg));
    CHECK(nax::should_auto_sell_item(gear_plus2, cfg));
    CHECK(!nax::should_auto_sell_item(gear_plus5, cfg));

    // Non-equipment categories are unaffected by SellEquipmentBelowRefinement.
    nax::SellCandidate mat{};
    mat.slot_no = 10;
    mat.item_key = 4010;
    mat.count = 5;
    mat.item_type = 0x1Fu; // Material
    mat.item_rarity = 0;
    mat.refinement_level = 9;
    mat.has_sell_currency = true;
    mat.static_info_resolved = true;
    CHECK(nax::should_auto_sell_item(mat, cfg));

    // Clamping (>20 clamps to 20) and INI round-trip.
    const nax::AutoLootConfig clamped = nax::parse_config_text("[AutoSell]\nSellEquipmentBelowRefinement=99\n");
    CHECK(clamped.sell_equipment_below_refinement == 20u);

    const nax::AutoLootConfig rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
    CHECK(rt.sell_equipment_below_refinement == 5u);
    return true;
}

bool rarity_filter_skips_lower_rarity_known_items_and_passes_unknown_drop_tables(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.min_rarity = nax::kMinRarityRare; // Rare+ (grade >= 2)

    // Common ground item (grade 0) must be skipped when MinRarity=Rare+.
    nax::LootCandidate common_ground{};
    common_ground.actor_key = 0x2001;
    common_ground.actor_type = 7;
    common_ground.distance_units = 5.0f;
    common_ground.gimmick_active = true;
    common_ground.has_direct_item = true;
    common_ground.has_pickup_interaction = true;
    common_ground.steal_check_completed = true;
    common_ground.has_known_rarity = true;
    common_ground.item_rarity = nax::kMinRarityAll;
    CHECK(nax::classify_candidate(common_ground, cfg, 25.0f) == nax::LootActionKind::None);

    // Rare ground item (grade 2) and Epic critter (grade 3) must pass.
    nax::LootCandidate rare_ground = common_ground;
    rare_ground.item_rarity = nax::kMinRarityRare;
    CHECK(nax::classify_candidate(rare_ground, cfg, 25.0f) == nax::LootActionKind::GroundItem);

    nax::LootCandidate common_bug{};
    common_bug.actor_key = 0x2002;
    common_bug.actor_type = 6;
    common_bug.distance_units = 3.0f;
    common_bug.has_catchable_critter = true;
    common_bug.has_known_rarity = true;
    common_bug.item_rarity = nax::kMinRarityUncommon;
    CHECK(nax::classify_candidate(common_bug, cfg, 25.0f) == nax::LootActionKind::None);

    nax::LootCandidate epic_bug = common_bug;
    epic_bug.item_rarity = nax::kMinRarityEpic;
    CHECK(nax::classify_candidate(epic_bug, cfg, 25.0f) == nax::LootActionKind::Critter);

    // Dead body whose drop table rolls on loot (has_known_rarity=false) must still follow LootDeadBodies.
    nax::LootCandidate corpse{};
    corpse.actor_key = 0x2003;
    corpse.actor_type = 5;
    corpse.distance_units = 5.0f;
    corpse.has_unlooted_dead_drops = true;
    corpse.has_known_rarity = false;
    CHECK(nax::classify_candidate(corpse, cfg, 25.0f) == nax::LootActionKind::DeadBody);
    return true;
}

bool config_save_and_reload_round_trips_rarity_inventory_guard_and_menu_hotkey(const char* current_test_name) {
    // Named rarity values parse cleanly in addition to numeric values.
    CHECK(nax::parse_config_text("[Filters]\nMinRarity=Legendary\n").min_rarity == nax::kMinRarityLegendary);
    CHECK(nax::parse_config_text("[Filters]\nMinRarity=99\n").min_rarity == nax::kMinRarityAll);

    wchar_t temp_dir[MAX_PATH] = {};
    CHECK(GetTempPathW(MAX_PATH, temp_dir) > 0);
    const std::wstring save_file = std::wstring(temp_dir) + L"nax_autoloot_atomic_save_test.ini";
    DeleteFileW(save_file.c_str());

    nax::AutoLootConfig custom{};
    custom.range_meters = 37.0f;
    custom.min_rarity = nax::kMinRarityEpic;
    custom.stop_when_inventory_full = false;
    custom.hotkey_menu = 0x75; // VK_F6

    CHECK(nax::save_config_file(save_file, custom));
    nax::AutoLootConfig reloaded{};
    CHECK(nax::reload_config_file(save_file, reloaded));
    DeleteFileW(save_file.c_str());

    CHECK(std::fabs(reloaded.range_meters - 37.0f) < 0.001f);
    CHECK(reloaded.min_rarity == nax::kMinRarityEpic);
    CHECK(!reloaded.stop_when_inventory_full);
    CHECK(reloaded.hotkey_menu == 0x75u);
    return true;
}

bool auto_sell_enforces_default_and_per_type_rarity_overrides_for_owner_scenario(const char* current_test_name) {
    // Owner's scenario: sell all sellable items lower than Legendary (< 4),
    // but keep all Edibles higher than Uncommon (i.e. sell Edibles < Rare / < 2).
    nax::AutoLootConfig cfg{};
    cfg.auto_sell_enabled = true;
    cfg.sell_default_below_rarity = nax::kSellBelowLegendary; // sells Common(0)..Epic(3), keeps Legendary(4)+
    cfg.sell_edibles_below_rarity = nax::kSellBelowRare;      // sells Common(0)..Uncommon(1), keeps Rare(2)+

    auto make_item = [](uint16_t slot, uint8_t type, uint8_t rarity) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = static_cast<uint16_t>(100 + slot);
        c.count = 1;
        c.item_type = type;
        c.item_rarity = rarity;
        c.locked = false;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        return c;
    };

    // Equipment (SwordLong=0x38): Epic(3) sold, Legendary(4) and Mythic(5) kept.
    CHECK(nax::should_auto_sell_item(make_item(0, 0x38, 3), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(1, 0x38, 4), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(2, 0x38, 5), cfg));

    // Edibles (Food=0x13, Potion=0x29): Common(0) and Uncommon(1) sold; Rare(2), Epic(3), Legendary(4) kept!
    CHECK(nax::should_auto_sell_item(make_item(3, 0x13, 0), cfg));
    CHECK(nax::should_auto_sell_item(make_item(4, 0x13, 1), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(5, 0x13, 2), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(6, 0x29, 3), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(7, 0x29, 4), cfg));

    // Materials (Material=0x1F) and Junk (Junk=0x4B) inherit Default (< Legendary).
    CHECK(nax::should_auto_sell_item(make_item(8, 0x1F, 3), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(9, 0x1F, 4), cfg));
    CHECK(nax::should_auto_sell_item(make_item(10, 0x4B, 2), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(11, 0x4B, 4), cfg));

    // Explicit Keep All override on Materials overrides Default.
    cfg.sell_materials_below_rarity = nax::kSellBelowOff;
    CHECK(!nax::should_auto_sell_item(make_item(8, 0x1F, 0), cfg));
    return true;
}

bool auto_sell_never_sells_protected_locked_unsellable_or_unresolved_items(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.auto_sell_enabled = true;
    cfg.sell_default_below_rarity = nax::kSellBelowAll; // even under Sell All!

    auto make_base = [](uint8_t type) {
        nax::SellCandidate c{};
        c.slot_no = 5;
        c.item_key = 555;
        c.count = 10;
        c.item_type = type;
        c.item_rarity = 0;
        c.locked = false;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        return c;
    };

    // Protected item types must NEVER be sold even with Sell All.
    const uint8_t protected_types[] = {
        0x20, // Money
        0x1B, // Key
        0x2A, // Quest
        0x2B, // QuestBook
        0x2C, // QuestKey
        0x2D, // QuestPaper
        0x2E, // QuestScroll
        0x30, // Recipe
        0x25, // Permit
        0x3F, // TreasureMap
        0x08, // Book
        0x3D, // Trade
        0x3E, // Trade_Resource
        0x23, // Package
        0x69, // Unknown out-of-range type (fail closed)
        0xFF, // Uninitialized type (fail closed)
    };
    for (uint8_t pt : protected_types) {
        CHECK(nax::classify_item_sell_category(pt) == nax::AutoSellCategory::Protected);
        CHECK(!nax::should_auto_sell_item(make_base(pt), cfg));
    }

    // Locked, unsellable, no-currency, unresolved, zero-count, or invalid-slot Junk must NEVER be sold.
    auto locked_junk = make_base(0x4B);
    locked_junk.locked = true;
    CHECK(!nax::should_auto_sell_item(locked_junk, cfg));

    auto unsellable_junk = make_base(0x4B);
    unsellable_junk.unsellable = true;
    CHECK(!nax::should_auto_sell_item(unsellable_junk, cfg));

    auto no_curr_junk = make_base(0x4B);
    no_curr_junk.has_sell_currency = false;
    CHECK(!nax::should_auto_sell_item(no_curr_junk, cfg));

    auto unresolved_junk = make_base(0x4B);
    unresolved_junk.static_info_resolved = false;
    CHECK(!nax::should_auto_sell_item(unresolved_junk, cfg));

    auto zero_count = make_base(0x4B);
    zero_count.count = 0;
    CHECK(!nax::should_auto_sell_item(zero_count, cfg));

    auto bad_slot = make_base(0x4B);
    bad_slot.slot_no = 0xFFFFu;
    CHECK(!nax::should_auto_sell_item(bad_slot, cfg));
    return true;
}

bool sell_payload_scheduler_backoff_and_config_round_trip_behave_as_specified(const char* current_test_name) {
    const auto p = nax::make_server_sell_payload(12u, 1495u, 7u);
    CHECK(sizeof(p) == 13);
    CHECK(p.magic == nax::kNaxServerSellMagic);
    CHECK(p.slot_no == 12u);
    CHECK(p.item_key == 1495u);
    CHECK(p.expected_count_low == 7u);

    nax::AutoLootConfig cfg{};
    cfg.auto_sell_enabled = true;
    cfg.max_sells_per_tick = 2;
    cfg.sell_default_below_rarity = nax::kSellBelowLegendary;
    cfg.sell_edibles_below_rarity = nax::kSellBelowRare;

    std::vector<nax::SellCandidate> bag;
    for (uint16_t s = 0; s < 4; ++s) {
        nax::SellCandidate c{};
        c.slot_no = (s == 1) ? 0u : s; // duplicate slot 0 to verify slot dedup
        c.item_key = static_cast<uint16_t>(200 + s);
        c.count = 3;
        c.item_type = 0x4B; // Junk
        c.item_rarity = 1;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        bag.push_back(c);
    }

    nax::SellScheduler sched;
    const auto first = sched.select_sells(bag, cfg, 10000, 2000);
    CHECK(first.size() == 2);
    CHECK(first[0].slot_no == 0u);
    CHECK(first[1].slot_no == 2u);
    sched.record_dispatched(first[0].slot_no, first[0].item_key, 10000);
    sched.record_backoff(first[1].slot_no, first[1].item_key, 10000, 30000);

    // Backed-off slot survives prune_expired at 20000 and stays skipped at 35000.
    sched.prune_expired(20000, 2000);
    const auto mid = sched.select_sells(bag, cfg, 35000, 2000);
    bool found_slot2 = false;
    for (const auto& m : mid) {
        if (m.slot_no == 2u) found_slot2 = true;
    }
    CHECK(!found_slot2);

    // Config INI round-trip for [AutoSell] rules + named tokens (both spaceless and spaced UI labels) + HotkeySellNow.
    const auto named = nax::parse_config_text(
        "[AutoSell]\nAutoSellEnabled=1\nSellDefaultBelowRarity=< Legendary\nSellEdiblesBelowRarity=< Rare\nSellMaterialsBelowRarity=Keep All\nSellJunkBelowRarity=Default\n[Hotkeys]\nHotkeySellNow=0x7B\n");
    CHECK(named.auto_sell_enabled);
    CHECK(named.sell_default_below_rarity == nax::kSellBelowLegendary);
    CHECK(named.sell_edibles_below_rarity == nax::kSellBelowRare);
    CHECK(named.sell_materials_below_rarity == nax::kSellBelowOff);
    CHECK(named.sell_junk_below_rarity == nax::kSellRuleUseDefault);
    CHECK(named.hotkey_sell_now == 0x7Bu);

    const std::string serialized = nax::build_default_config_ini(named);
    const auto reparsed = nax::parse_config_text(serialized);
    CHECK(reparsed.auto_sell_enabled == named.auto_sell_enabled);
    CHECK(reparsed.sell_default_below_rarity == named.sell_default_below_rarity);
    CHECK(reparsed.sell_edibles_below_rarity == named.sell_edibles_below_rarity);
    CHECK(reparsed.sell_materials_below_rarity == named.sell_materials_below_rarity);
    CHECK(reparsed.sell_junk_below_rarity == named.sell_junk_below_rarity);
    CHECK(reparsed.hotkey_sell_now == named.hotkey_sell_now);
    return true;
}

bool auto_sell_protects_tools_utility_and_custom_excluded_item_keys(const char* current_test_name) {
    auto make_item = [](uint16_t slot, uint16_t key, uint8_t type, uint8_t rarity) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = key;
        c.count = 1;
        c.item_type = type;
        c.item_rarity = rarity;
        c.locked = false;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        return c;
    };

    nax::AutoLootConfig cfg{};
    CHECK(cfg.protect_tools_and_utility == true);
    cfg.sell_default_below_rarity = nax::kSellBelowAll; // Even Sell All must respect ProtectToolsAndUtility.

    // Verified Crimson Desert low-rarity (Common=0) mandatory/utility tools & consumables:
    CHECK(!nax::should_auto_sell_item(make_item(0, 32499, 0x3A /*Tool: Equip_Shovel*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(1, 32500, 0x3A /*Tool: Equip_Pickaxe*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(2, 32498, 0x3A /*Tool: Equip_Felling_Axe*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(3, 3406, 0x3B /*Torch*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(4, 11001, 0x11 /*FishingRod*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(5, 10026, 0x39 /*Throw: Lantern*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(6, 50001, 0x00 /*Ammo: Arrow*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(7, 17763, 0x1C /*Lure: Bomb_Smoke*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(8, 18765, 0x17 /*HandBomb: Fire_Bomb*/, 0), cfg));
    CHECK(!nax::should_auto_sell_item(make_item(9, 20877, 0x1F /*Material: Tool_Binoculars*/, 0), cfg));

    // Normal crafting material is still sellable when ProtectToolsAndUtility=1.
    CHECK(nax::should_auto_sell_item(make_item(10, 52006, 0x1F /*Material: Goblin_Pot*/, 0), cfg));

    // Custom SellExcludeItemKeys protects arbitrary low-rarity items (e.g. a specific Material or Food).
    cfg.sell_exclude_item_keys = {52006u};
    CHECK(!nax::should_auto_sell_item(make_item(10, 52006, 0x1F, 0), cfg));

    // Disabling ProtectToolsAndUtility allows selling tools unless explicitly listed in SellExcludeItemKeys.
    cfg.protect_tools_and_utility = false;
    CHECK(nax::should_auto_sell_item(make_item(0, 32499, 0x3A /*Equip_Shovel*/, 0), cfg));
    cfg.sell_exclude_item_keys.push_back(32499u);
    CHECK(!nax::should_auto_sell_item(make_item(0, 32499, 0x3A /*Equip_Shovel*/, 0), cfg));

    // Server payload flag bit propagates ProtectToolsAndUtility cleanly without changing the 13-byte ABI.
    const auto p_safe = nax::make_server_sell_payload(0, 32499, 1, nax::kServerSellFlagProtectTools);
    CHECK(sizeof(p_safe) == 13);
    CHECK((p_safe.flags & nax::kServerSellFlagProtectTools) != 0);

    // Config parse, sort/dedup/clamp, and INI round-trip for ProtectToolsAndUtility and SellExcludeItemKeys.
    const auto parsed = nax::parse_config_text(
        "[AutoSell]\nProtectToolsAndUtility=0\nSellExcludeItemKeys=32500, 32499, 32499, bad, 70000, 65535, 20877\n");
    CHECK(!parsed.protect_tools_and_utility);
    CHECK(parsed.sell_exclude_item_keys.size() == 3u);
    CHECK(parsed.sell_exclude_item_keys[0] == 20877u);
    CHECK(parsed.sell_exclude_item_keys[1] == 32499u);
    CHECK(parsed.sell_exclude_item_keys[2] == 32500u);

    const auto roundtrip = nax::parse_config_text(nax::build_default_config_ini(parsed));
    CHECK(roundtrip.protect_tools_and_utility == parsed.protect_tools_and_utility);
    CHECK(roundtrip.sell_exclude_item_keys == parsed.sell_exclude_item_keys);
    return true;
}

bool ui_sound_synthesizer_produces_valid_soft_pcm_wav_without_clipping(const char* current_test_name) {
    const nax::UiSoundKind kinds[] = {
        nax::UiSoundKind::MenuOpen,
        nax::UiSoundKind::MenuClose,
        nax::UiSoundKind::ToggleOn,
        nax::UiSoundKind::ToggleOff,
        nax::UiSoundKind::ActionSweep,
        nax::UiSoundKind::ActionRange,
        nax::UiSoundKind::ActionDump,
        nax::UiSoundKind::ActionSell,
    };
    for (nax::UiSoundKind k : kinds) {
        const auto wav = nax::build_ui_sound_wav(k);
        CHECK(wav.size() > 44u);
        CHECK(std::memcmp(wav.data() + 0, "RIFF", 4) == 0);
        CHECK(std::memcmp(wav.data() + 8, "WAVE", 4) == 0);
        CHECK(std::memcmp(wav.data() + 12, "fmt ", 4) == 0);
        CHECK(std::memcmp(wav.data() + 36, "data", 4) == 0);

        uint32_t data_bytes = 0;
        std::memcpy(&data_bytes, wav.data() + 40, sizeof(data_bytes));
        CHECK(data_bytes == wav.size() - 44u);
        CHECK((data_bytes % 2u) == 0u);

        const size_t n_samples = data_bytes / 2u;
        int16_t first_sample = 0;
        int16_t last_sample = 0;
        std::memcpy(&first_sample, wav.data() + 44u, sizeof(first_sample));
        std::memcpy(&last_sample, wav.data() + 44u + (n_samples - 1u) * 2u, sizeof(last_sample));
        // Soft raised-cosine fade-in and fade-out must start and end smoothly near zero (no clicks/pops).
        CHECK(std::abs(static_cast<int>(first_sample)) <= 4);
        CHECK(std::abs(static_cast<int>(last_sample)) <= 16);

        int max_abs = 0;
        for (size_t i = 0; i < n_samples; ++i) {
            int16_t s = 0;
            std::memcpy(&s, wav.data() + 44u + i * 2u, sizeof(s));
            const int a = std::abs(static_cast<int>(s));
            if (a > max_abs) max_abs = a;
        }
        // Audible soft chime (not silent) and well below clipping (< 40% full scale).
        CHECK(max_abs >= 1500);
        CHECK(max_abs <= 13000);
    }
    return true;
}

bool examine_inspect_ui_phase_and_attached_gimmick_props_are_never_looted(const char* current_test_name) {
    // UIPhase 0x08 (UIPhaseData_Inspect / Examine Paper) and any modal UI phase < 0x0D must pause looting;
    // normal gameplay (0x0D) allows looting.
    CHECK(nax::should_pause_loot_for_ui_phase(nax::kUiPhaseInspect));
    CHECK(nax::should_pause_loot_for_ui_phase(0x00));
    CHECK(nax::should_pause_loot_for_ui_phase(0x0C));
    CHECK(!nax::should_pause_loot_for_ui_phase(nax::kUiPhaseNormalGameplay));
    CHECK(!nax::should_pause_loot_for_ui_phase(0x0E));

    constexpr uint32_t kSelfKey = 0xA0100001u;
    constexpr uint32_t kTableKey = 0xB01004A0u;
    constexpr uint32_t kSpawnerKey = 0xB0101742u;

    // Held (+0x290 / +0x2CC) or hierarchy-parented/rooted to Kliff must be treated as attached.
    CHECK(nax::is_gimmick_attached_to_actor(kSelfKey, 0, 0, 0, kSelfKey));
    CHECK(nax::is_gimmick_attached_to_actor(0, 0, kSelfKey, 0, kSelfKey));
    CHECK(nax::is_gimmick_attached_to_actor(0, 0, 0, kSelfKey, kSelfKey));
    // Auto-spawned wild herbs (e.g. weed_sophora_01) carry a spawner/trigger key at gc + 0x1E0
    // (either the autospawn gimmick or self_actor_key) while holder=0 and hierP=0; they MUST remain lootable.
    CHECK(!nax::is_gimmick_attached_to_actor(0, kSpawnerKey, 0, 0xB0101741u, kSelfKey));
    CHECK(!nax::is_gimmick_attached_to_actor(0, kSelfKey, 0, 0xB010177Fu, kSelfKey));
    // A wild ground drop sitting on a world table (hier_parent=table, holder=0) is NOT attached to the player.
    CHECK(!nax::is_gimmick_attached_to_actor(0, 0, kTableKey, kTableKey, kSelfKey));
    CHECK(!nax::is_gimmick_attached_to_actor(0, 0, 0, 0xB0100999u, kSelfKey));

    // Even if gimmick_active were somehow true, is_attached_to_player forces classify_candidate to skip it.
    nax::AutoLootConfig cfg{};
    nax::LootCandidate paper{};
    paper.actor_key = 0xB0101234u;
    paper.gimmick_key = 8957u; // item_paper
    paper.actor_type = 7;
    paper.distance_units = 0.2f;
    paper.gimmick_active = true;
    paper.has_direct_item = true;
    paper.has_pickup_interaction = true;
    paper.steal_check_completed = true;
    paper.is_attached_to_player = true;
    CHECK(nax::classify_candidate(paper, cfg, 25.0f) == nax::LootActionKind::None);

    paper.is_attached_to_player = false;
    CHECK(nax::classify_candidate(paper, cfg, 25.0f) == nax::LootActionKind::GroundItem);
    return true;
}

bool config_language_parses_english_and_german_aliases_and_round_trips(const char* current_test_name) {
    const nax::AutoLootConfig def{};
    CHECK(def.ui_language == nax::UiLanguage::English);
    CHECK(std::strcmp(nax::language_code(def.ui_language), "en") == 0);

    const auto de1 = nax::parse_config_text("[General]\nLanguage=de\n");
    CHECK(de1.ui_language == nax::UiLanguage::German);
    CHECK(std::strcmp(nax::language_code(de1.ui_language), "de") == 0);

    const auto de2 = nax::parse_config_text("[General]\nLanguage=Deutsch\n");
    CHECK(de2.ui_language == nax::UiLanguage::German);

    const auto de3 = nax::parse_config_text("[General]\nLanguage=de-DE\n");
    CHECK(de3.ui_language == nax::UiLanguage::German);

    const auto en = nax::parse_config_text("[General]\nLanguage=English\n");
    CHECK(en.ui_language == nax::UiLanguage::English);

    // Invalid tokens and out-of-range enum bytes safely fall back to English.
    auto bad = nax::parse_config_text("[General]\nLanguage=klingon\n");
    CHECK(bad.ui_language == nax::UiLanguage::English);
    bad.ui_language = static_cast<nax::UiLanguage>(99);
    nax::clamp_config(bad);
    CHECK(bad.ui_language == nax::UiLanguage::English);

    const std::string serialized = nax::build_default_config_ini(de1);
    CHECK(serialized.find("Language=de\n") != std::string::npos);
    const auto reparsed = nax::parse_config_text(serialized);
    CHECK(reparsed.ui_language == nax::UiLanguage::German);
    return true;
}

bool hotkey_names_parse_serialize_and_reject_unsafe_binds(const char* current_test_name) {
    // Named keys (letters, digits, function keys, numpad, mouse side buttons, German aliases, None) parse cleanly.
    CHECK(nax::parse_hotkey_name("G", 0u) == static_cast<uint32_t>('G'));
    CHECK(nax::parse_hotkey_name("v", 0u) == static_cast<uint32_t>('V'));
    CHECK(nax::parse_hotkey_name("D5", 0u) == static_cast<uint32_t>('5'));
    CHECK(nax::parse_hotkey_name("F8", 0u) == VK_F8);
    CHECK(nax::parse_hotkey_name("Mouse4", 0u) == VK_XBUTTON1);
    CHECK(nax::parse_hotkey_name("Maus5", 0u) == VK_XBUTTON2);
    CHECK(nax::parse_hotkey_name("MiddleMouse", 0u) == VK_MBUTTON);
    CHECK(nax::parse_hotkey_name("Einfg", 0u) == VK_INSERT);
    CHECK(nax::parse_hotkey_name("Numpad7", 0u) == VK_NUMPAD7);
    CHECK(nax::parse_hotkey_name("None", 0x77u) == 0u);
    CHECK(nax::parse_hotkey_name("0", 0x77u) == 0u);
    // Legacy hex/decimal codes remain fully supported, while unsafe numeric codes (LMB/RMB/Esc/modifiers) are rejected.
    CHECK(nax::parse_hotkey_name("0x47", 0u) == static_cast<uint32_t>('G'));
    CHECK(nax::parse_hotkey_name("119", 0u) == VK_F8);
    CHECK(nax::parse_hotkey_name("1", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("0x01", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("0x02", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("0x1B", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("0x10", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("0x1FF", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("not_a_key", 0x77u) == 0x77u);
    // Modifier chords (Alt+F2, Ctrl+Shift+Mouse4, Strg+Einfg) parse and format canonically while rejecting Alt+F4 and Ctrl+Alt+Delete.
    const uint32_t alt_f8 = nax::parse_hotkey_name("Alt+F8", 0u);
    CHECK(alt_f8 == (static_cast<uint32_t>(VK_F8) | 0x00020000u));
    CHECK(nax::hotkey_name(alt_f8) == "Alt+F8");
    const uint32_t ctrl_ins = nax::parse_hotkey_name("Strg+Einfg", 0u);
    CHECK(ctrl_ins == (static_cast<uint32_t>(VK_INSERT) | 0x00010000u));
    CHECK(nax::hotkey_name(ctrl_ins) == "Ctrl+Insert");
    CHECK(nax::parse_hotkey_name("Alt+F4", 0x77u) == 0x77u);
    CHECK(nax::parse_hotkey_name("Ctrl+Alt+Delete", 0x77u) == 0x77u);

    // HotkeyMenu can never be unbound to 0/None or an unsafe VK, and duplicate INI hotkeys deduplicate by priority.
    const auto guarded = nax::parse_config_text(
        "[Hotkeys]\nHotkeyMenu=None\nHotkeyToggle=F8\nHotkeyInstantSweep=F8\nHotkeySellNow=1\n");
    CHECK(guarded.hotkey_menu == VK_INSERT);
    CHECK(guarded.hotkey_toggle == VK_F8);
    CHECK(guarded.hotkey_instant_sweep == 0u);
    CHECK(guarded.hotkey_sell_now == VK_F11);

    const auto menu_prio = nax::parse_config_text(
        "[Hotkeys]\nHotkeyMenu=F8\nHotkeyInstantSweep=F8\n");
    CHECK(menu_prio.hotkey_menu == VK_F8);
    CHECK(menu_prio.hotkey_instant_sweep == 0u);

    // Unsafe keys (LMB, RMB, Esc, bare modifiers, 0, >0xFE) are never bindable from capture UI.
    CHECK(!nax::is_bindable_hotkey_vk(0u));
    CHECK(!nax::is_bindable_hotkey_vk(VK_LBUTTON));
    CHECK(!nax::is_bindable_hotkey_vk(VK_RBUTTON));
    CHECK(!nax::is_bindable_hotkey_vk(VK_ESCAPE));
    CHECK(!nax::is_bindable_hotkey_vk(VK_SHIFT));
    CHECK(!nax::is_bindable_hotkey_vk(VK_CONTROL));
    CHECK(!nax::is_bindable_hotkey_vk(VK_MENU));
    CHECK(nax::is_bindable_hotkey_vk('G'));
    CHECK(nax::is_bindable_hotkey_vk(VK_XBUTTON1));
    CHECK(nax::is_bindable_hotkey_vk(VK_F10));

    // Canonical serialization produces human-readable names and round-trips through INI cleanly.
    nax::AutoLootConfig cfg{};
    cfg.hotkey_menu = VK_HOME;
    cfg.hotkey_toggle = 'V';
    cfg.hotkey_instant_sweep = VK_XBUTTON1;
    cfg.hotkey_cycle_range = VK_NUMPAD0;
    cfg.hotkey_dump_nearby = 0u;
    cfg.hotkey_sell_now = 'G';
    const std::string ini = nax::build_default_config_ini(cfg);
    CHECK(ini.find("HotkeyMenu=Home\n") != std::string::npos);
    CHECK(ini.find("HotkeyToggle=V\n") != std::string::npos);
    CHECK(ini.find("HotkeyInstantSweep=Mouse4\n") != std::string::npos);
    CHECK(ini.find("HotkeyCycleRange=Num0\n") != std::string::npos);
    CHECK(ini.find("HotkeyDumpNearby=None\n") != std::string::npos);
    CHECK(ini.find("HotkeySellNow=G\n") != std::string::npos);

    const auto reparsed = nax::parse_config_text(ini);
    CHECK(reparsed.hotkey_menu == VK_HOME);
    CHECK(reparsed.hotkey_toggle == static_cast<uint32_t>('V'));
    CHECK(reparsed.hotkey_instant_sweep == VK_XBUTTON1);
    CHECK(reparsed.hotkey_cycle_range == VK_NUMPAD0);
    CHECK(reparsed.hotkey_dump_nearby == 0u);
    CHECK(reparsed.hotkey_sell_now == static_cast<uint32_t>('G'));

    // Localized display names reflect English and German conventions.
    CHECK(nax::hotkey_wide_name(VK_INSERT, nax::UiLanguage::English) == L"Insert");
    CHECK(nax::hotkey_wide_name(VK_INSERT, nax::UiLanguage::German) == L"Einfg");
    CHECK(nax::hotkey_wide_name(VK_XBUTTON1, nax::UiLanguage::German) == L"Maus4");
    CHECK(nax::hotkey_wide_name(0u, nax::UiLanguage::German) == L"Keine");
    return true;
}

bool live_fish_and_land_critters_are_independently_toggled_and_fail_safe(const char* current_test_name) {
    // Verified eItemType mapping across all 223 catchable CharacterStaticInfo entries:
    // 0x10 (Fish) identifies all 96 live fish/aquatic fishing targets; Insect(0x1A), Amphibians(0x01),
    // Animal(0x02), and firefly cluster(0x36) stay under LootCritters.
    CHECK(nax::is_fish_item_type(nax::kItemTypeFish));
    CHECK(!nax::is_fish_item_type(0x1Au));
    CHECK(!nax::is_fish_item_type(0x01u));
    CHECK(!nax::is_fish_item_type(0x02u));
    CHECK(!nax::is_fish_item_type(0x36u));

    nax::LootCandidate fish{};
    fish.actor_key = 0xB0104041u;
    fish.gimmick_key = 4041; // Animal_Normal_Crucian_Carp_Wild_1
    fish.actor_type = 6;
    fish.distance_units = 6.5f;
    fish.has_catchable_critter = true;
    fish.is_fish_critter = true;
    fish.has_known_critter_type = true;

    nax::LootCandidate butterfly{};
    butterfly.actor_key = 0xB0103905u;
    butterfly.gimmick_key = 3905; // Animal_Insect_Butterfly
    butterfly.actor_type = 6;
    butterfly.distance_units = 4.0f;
    butterfly.has_catchable_critter = true;
    butterfly.is_fish_critter = false;
    butterfly.has_known_critter_type = true;

    nax::LootCandidate unknown_critter = butterfly;
    unknown_critter.actor_key = 0xB0109999u;
    unknown_critter.has_known_critter_type = false;

    // Default config enables both LootCritters and LootFish.
    nax::AutoLootConfig cfg{};
    CHECK(cfg.loot_critters && cfg.loot_fish);
    CHECK(nax::classify_candidate(fish, cfg, 25.0f) == nax::LootActionKind::Critter);
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::Critter);
    CHECK(nax::classify_candidate(unknown_critter, cfg, 25.0f) == nax::LootActionKind::Critter);

    // Disabling LootFish skips swimming fish (so players can use their fishing rod) and unknown-type critters,
    // while continuing to catch butterflies/insects.
    cfg.loot_fish = false;
    CHECK(nax::classify_candidate(fish, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(unknown_critter, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::Critter);

    // Disabling LootCritters while keeping LootFish enabled catches fish and skips land insects.
    cfg.loot_fish = true;
    cfg.loot_critters = false;
    CHECK(nax::classify_candidate(fish, cfg, 25.0f) == nax::LootActionKind::Critter);
    CHECK(nax::classify_candidate(butterfly, cfg, 25.0f) == nax::LootActionKind::None);

    // INI parser and serializer round-trip LootFish=0 cleanly alongside LootCritters=1.
    const auto parsed = nax::parse_config_text("[Categories]\nLootCritters=1\nLootFish=0\n");
    CHECK(parsed.loot_critters);
    CHECK(!parsed.loot_fish);
    const std::string ini = nax::build_default_config_ini(parsed);
    CHECK(ini.find("LootFish=0\n") != std::string::npos);
    const auto reparsed = nax::parse_config_text(ini);
    CHECK(reparsed.loot_critters);
    CHECK(!reparsed.loot_fish);

    // Legacy INI upgrade safety: omitting LootFish inherits LootCritters=0, while explicit LootFish=1 overrides it.
    const auto legacy_off = nax::parse_config_text("[Categories]\nLootCritters=0\n");
    CHECK(!legacy_off.loot_critters);
    CHECK(!legacy_off.loot_fish);
    const auto explicit_fish_on = nax::parse_config_text("[Categories]\nLootCritters=0\nLootFish=1\n");
    CHECK(!explicit_fish_on.loot_critters);
    CHECK(explicit_fish_on.loot_fish);
    return true;
}

bool auto_sell_protects_active_quest_items_and_keeps_best_equipment_per_type(const char* current_test_name) {
    auto make_item = [](uint16_t slot, uint16_t key, uint8_t type, uint8_t rarity,
                        bool locked = false, bool unsellable = false, bool quest_needed = false) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = key;
        c.count = 3;
        c.item_type = type;
        c.item_rarity = rarity;
        c.locked = locked;
        c.unsellable = unsellable;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        c.needed_by_active_quest = quest_needed;
        return c;
    };

    nax::AutoLootConfig cfg{};
    CHECK(cfg.protect_active_quest_items == true);
    CHECK(cfg.keep_best_equipment_per_type == true);
    cfg.auto_sell_enabled = true;
    cfg.sell_default_below_rarity = nax::kSellBelowAll; // Even Sell All must respect both guardrails!

    // 1. Active quest required materials (e.g. IronStone=1323, Fine_Wood=1339) are protected when enabled.
    auto iron_stone = make_item(0, 1323, 0x1F, 0, false, false, true);
    auto fine_wood = make_item(1, 1339, 0x1F, 0, false, false, true);
    auto regular_stone = make_item(2, 1319, 0x1F, 0, false, false, false);
    CHECK(!nax::should_auto_sell_item(iron_stone, cfg));
    CHECK(!nax::should_auto_sell_item(fine_wood, cfg));
    CHECK(nax::should_auto_sell_item(regular_stone, cfg));

    cfg.protect_active_quest_items = false;
    CHECK(nax::should_auto_sell_item(iron_stone, cfg));
    cfg.protect_active_quest_items = true;

    // 2. KeepBestEquipmentPerType:
    //    - Spears (0x46): NONE equipped; bag has Common(slot 10), Rare(slot 11), Uncommon(slot 12) -> keep Rare(11), sell 10 & 12.
    //    - Bows (0x0A): Uncommon(1) equipped; bag has Common(slot 20), Uncommon(slot 21) -> sell BOTH (equal/better already equipped).
    //    - Swords (0x38): Uncommon(1) equipped; bag has Common(slot 30), Epic(slot 31) -> keep Epic(31) upgrade, sell Common(30).
    //    - Axes (0x05): NONE equipped; bag has locked Uncommon(slot 40) + unlocked Uncommon(slot 41) -> locked(40) satisfies guardrail, sell duplicate 41.
    std::vector<nax::SellCandidate> bag = {
        make_item(10, 6090, 0x46 /*TwoHandedSpear*/, 0),
        make_item(11, 6093, 0x46 /*TwoHandedSpear*/, 2),
        make_item(12, 6091, 0x46 /*TwoHandedSpear*/, 1),
        make_item(20, 6780, 0x0A /*Bow*/, 0),
        make_item(21, 6786, 0x0A /*Bow*/, 1),
        make_item(30, 6740, 0x38 /*SwordLong*/, 0),
        make_item(31, 6749, 0x38 /*SwordLong*/, 3),
        make_item(40, 6500, 0x05 /*Ax*/, 1, true /*locked*/),
        make_item(41, 6501, 0x05 /*Ax*/, 1, false),
    };
    const std::unordered_map<uint8_t, uint8_t> equipped = {
        {static_cast<uint8_t>(0x0Au), static_cast<uint8_t>(1u)}, // Uncommon Bow equipped
        {static_cast<uint8_t>(0x38u), static_cast<uint8_t>(1u)}, // Uncommon Sword equipped
    };
    nax::mark_best_equipment_per_type_protected(bag, equipped);

    // Spears: keep Rare (slot 11), sell Common (10) and Uncommon (12).
    CHECK(nax::should_auto_sell_item(bag[0], cfg));
    CHECK(!nax::should_auto_sell_item(bag[1], cfg));
    CHECK(nax::should_auto_sell_item(bag[2], cfg));
    // Bows: sell both (Uncommon Bow already equipped).
    CHECK(nax::should_auto_sell_item(bag[3], cfg));
    CHECK(nax::should_auto_sell_item(bag[4], cfg));
    // Swords: sell Common (30), keep Epic upgrade (31).
    CHECK(nax::should_auto_sell_item(bag[5], cfg));
    CHECK(!nax::should_auto_sell_item(bag[6], cfg));
    // Axes: locked slot 40 kept, unlocked duplicate slot 41 sold.
    CHECK(!nax::should_auto_sell_item(bag[7], cfg));
    CHECK(nax::should_auto_sell_item(bag[8], cfg));

    // Disabling KeepBestEquipmentPerType allows selling unequipped Rare Spear and Epic Sword upgrade.
    cfg.keep_best_equipment_per_type = false;
    CHECK(nax::should_auto_sell_item(bag[1], cfg));
    CHECK(nax::should_auto_sell_item(bag[6], cfg));

    // INI parser & serializer round-trip ProtectActiveQuestItems and KeepBestEquipmentPerType cleanly.
    const auto parsed = nax::parse_config_text(
        "[AutoSell]\nProtectActiveQuestItems=0\nKeepBestEquipmentPerType=0\n");
    CHECK(!parsed.protect_active_quest_items);
    CHECK(!parsed.keep_best_equipment_per_type);
    const std::string ini = nax::build_default_config_ini(parsed);
    CHECK(ini.find("ProtectActiveQuestItems=0\n") != std::string::npos);
    CHECK(ini.find("KeepBestEquipmentPerType=0\n") != std::string::npos);
    const auto reparsed = nax::parse_config_text(ini);
    CHECK(!reparsed.protect_active_quest_items);
    CHECK(!reparsed.keep_best_equipment_per_type);
    return true;
}

bool caught_or_hidden_pooled_critters_are_never_recaught(const char* current_test_name) {
    // Alive, visible wild critter (dead=0, status_flags=0, char_ctrl_flags=0x101) is catchable.
    CHECK(nax::is_critter_alive_and_catchable(0u, 0ULL, 0x00000101u));
    // Unrelated status bit (e.g., bit 2 = 0x04) without hidden bit 1 (0x02) remains catchable.
    CHECK(nax::is_critter_alive_and_catchable(0u, 0x04ULL, 0x00000009u));
    // Combat-dead critter (+0x293 != 0) is not a live catchable critter.
    CHECK(!nax::is_critter_alive_and_catchable(1u, 0ULL, 0x00000101u));
    // Pooled caught insect (CommonStatusActorComponent + 0x260 bit 1 = 0x02, dead=+0x293 still 0) is skipped.
    CHECK(!nax::is_critter_alive_and_catchable(0u, nax::kStatusFlagHiddenOrDespawned, 0x00000101u));
    // Client-side hidden/caught character control flag (+0x98 bit 0x80000) is also skipped even if status bit is cleared.
    CHECK(!nax::is_critter_alive_and_catchable(0u, 0ULL, nax::kCharCtrlFlagHiddenOrCaught | 0x1u));
    // Exact live values observed on looping Animal_Insect_Malachite / Animal_Insect_Gnat are rejected.
    CHECK(!nax::is_critter_alive_and_catchable(0u, 2ULL, 0x00080001u));
    return true;
}

bool dead_body_actor_types_and_raw_sub_item_drops_follow_engine_rules(const char* current_test_name) {
    // Verified jump table at 0x2FD2057..0x2FD207C: accepts 1, 3, 4, 5, 6, 8, 9; rejects 0, 2, 7 (Gimmick), >=10.
    CHECK(!nax::is_dead_body_actor_type(0));
    CHECK(nax::is_dead_body_actor_type(1));
    CHECK(!nax::is_dead_body_actor_type(2));
    CHECK(nax::is_dead_body_actor_type(3));
    CHECK(nax::is_dead_body_actor_type(4));
    CHECK(nax::is_dead_body_actor_type(5));
    CHECK(nax::is_dead_body_actor_type(6));
    CHECK(!nax::is_dead_body_actor_type(7));
    CHECK(nax::is_dead_body_actor_type(8));
    CHECK(nax::is_dead_body_actor_type(9));
    CHECK(!nax::is_dead_body_actor_type(10));

    // Primary drops (+0x58/+0x60) require is_rolled != 0 and bit 0 (mode=0) set; pickpocket bit 3 (0x08) alone is ignored.
    const uint32_t primary_mode0[1] = {0x01u};
    const uint32_t primary_pickpocket_only[1] = {0x08u};
    CHECK(nax::has_raw_dead_body_drops(1u, primary_mode0, 1u, nullptr, 0u));
    CHECK(!nax::has_raw_dead_body_drops(0u, primary_mode0, 1u, nullptr, 0u));
    CHECK(!nax::has_raw_dead_body_drops(1u, primary_pickpocket_only, 1u, nullptr, 0u));

    // Sub-item drops (+0x48/+0x50 LootDropSubItemData) are valid even when is_rolled == 0 (TrocTrVaryLootDropSubItemCountAck),
    // provided bit 0 is set, item_key != 0xFFFF, and item_count > 0.
    const nax::RawDeadSubItemEntry sub_valid[1] = {{0x01u, 1500u, 2}};
    const nax::RawDeadSubItemEntry sub_zero_cnt[1] = {{0x01u, 1500u, 0}};
    const nax::RawDeadSubItemEntry sub_invalid_key[1] = {{0x01u, 0xFFFFu, 2}};
    const nax::RawDeadSubItemEntry sub_pickpocket[1] = {{0x08u, 1500u, 2}};
    CHECK(nax::has_raw_dead_body_drops(0u, nullptr, 0u, sub_valid, 1u));
    CHECK(nax::has_raw_dead_body_drops(1u, primary_pickpocket_only, 1u, sub_valid, 1u));
    CHECK(!nax::has_raw_dead_body_drops(0u, nullptr, 0u, sub_zero_cnt, 1u));
    CHECK(!nax::has_raw_dead_body_drops(0u, nullptr, 0u, sub_invalid_key, 1u));
    CHECK(!nax::has_raw_dead_body_drops(1u, nullptr, 0u, sub_pickpocket, 1u));

    // Pure classifier defense in depth: a gimmick (actor_type == 7) or ineligible actor_type with
    // has_unlooted_dead_drops set must still be rejected as DeadBody.
    nax::AutoLootConfig cfg{};
    nax::LootCandidate bad_gimmick_dead{};
    bad_gimmick_dead.actor_key = 0xB0105099u;
    bad_gimmick_dead.actor_type = 7;
    bad_gimmick_dead.distance_units = 3.0f;
    bad_gimmick_dead.has_unlooted_dead_drops = true;
    CHECK(nax::classify_candidate(bad_gimmick_dead, cfg, 25.0f) == nax::LootActionKind::None);
    bad_gimmick_dead.actor_type = 2;
    CHECK(nax::classify_candidate(bad_gimmick_dead, cfg, 25.0f) == nax::LootActionKind::None);
    bad_gimmick_dead.actor_type = 6;
    CHECK(nax::classify_candidate(bad_gimmick_dead, cfg, 25.0f) == nax::LootActionKind::DeadBody);
    return true;
}

bool all_five_category_toggles_isolate_and_round_trip_independently(const char* current_test_name) {
    nax::LootCandidate carcass{};
    carcass.actor_key = 0xB0105001u;
    carcass.actor_type = 6; // Dead animal carcass
    carcass.distance_units = 5.0f;
    carcass.has_unlooted_dead_drops = true;
    carcass.has_catchable_critter = false;

    nax::LootCandidate ground{};
    ground.actor_key = 0xB0105002u;
    ground.actor_type = 7;
    ground.distance_units = 5.0f;
    ground.gimmick_active = true;
    ground.has_direct_item = true;
    ground.has_gather_drops = true; // Direct ground item must NOT fall through to Gatherable when LootGroundItems=0.
    ground.has_pickup_interaction = true;
    ground.steal_check_completed = true;

    nax::LootCandidate gather{};
    gather.actor_key = 0xB0105003u;
    gather.actor_type = 7;
    gather.distance_units = 5.0f;
    gather.gimmick_active = true;
    gather.has_direct_item = false;
    gather.has_gather_drops = true;
    gather.has_pickup_interaction = true;
    gather.steal_check_completed = true;

    nax::LootCandidate insect{};
    insect.actor_key = 0xB0105004u;
    insect.actor_type = 6;
    insect.distance_units = 5.0f;
    insect.has_catchable_critter = true;
    insect.is_fish_critter = false;
    insect.has_known_critter_type = true;

    nax::LootCandidate fish{};
    fish.actor_key = 0xB0105005u;
    fish.actor_type = 6;
    fish.distance_units = 5.0f;
    fish.has_catchable_critter = true;
    fish.is_fish_critter = true;
    fish.has_known_critter_type = true;

    // Enable exactly ONE category toggle at a time and verify only that exact candidate is looted.
    for (int active = 0; active < 5; ++active) {
        nax::AutoLootConfig cfg{};
        cfg.loot_dead_bodies = (active == 0);
        cfg.loot_ground_items = (active == 1);
        cfg.loot_gatherables = (active == 2);
        cfg.loot_critters = (active == 3);
        cfg.loot_fish = (active == 4);

        const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
        CHECK(rt.loot_dead_bodies == cfg.loot_dead_bodies);
        CHECK(rt.loot_ground_items == cfg.loot_ground_items);
        CHECK(rt.loot_gatherables == cfg.loot_gatherables);
        CHECK(rt.loot_critters == cfg.loot_critters);
        CHECK(rt.loot_fish == cfg.loot_fish);

        CHECK((nax::classify_candidate(carcass, rt, 25.0f) == nax::LootActionKind::DeadBody) == (active == 0));
        CHECK((nax::classify_candidate(ground, rt, 25.0f) == nax::LootActionKind::GroundItem) == (active == 1));
        CHECK((nax::classify_candidate(gather, rt, 25.0f) == nax::LootActionKind::Gatherable) == (active == 2));
        CHECK((nax::classify_candidate(insect, rt, 25.0f) == nax::LootActionKind::Critter) == (active == 3));
        CHECK((nax::classify_candidate(fish, rt, 25.0f) == nax::LootActionKind::Critter) == (active == 4));
    }
    return true;
}

bool quest_condition_and_dropset_item_extraction_protects_bekker_shield_and_mounted_equip(const char* current_test_name) {
    // Verify exact MSVC RTTI classification rejects lookalike classes (CheckEquipItemGroup / CheckHaveItemGroupPrice).
    CHECK(nax::classify_condition_rtti_name(".?AVAndContentsLogicFunction@pa@@") == nax::ConditionNodeKind::BinaryLogic);
    CHECK(nax::classify_condition_rtti_name(".?AVOrContentsLogicFunction@pa@@") == nax::ConditionNodeKind::BinaryLogic);
    CHECK(nax::classify_condition_rtti_name(".?AVNotContentsLogicFunction@pa@@") == nax::ConditionNodeKind::UnaryLogic);
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_GameEventParam@pa@@") == nax::ConditionNodeKind::GameEventParam);
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_CheckHaveItem@pa@@") == nax::ConditionNodeKind::CheckHaveItem);
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_CheckEquipItem@pa@@") == nax::ConditionNodeKind::CheckEquipItem);
    CHECK(nax::classify_condition_rtti_name(".?AVBranchConditionData_Item@pa@@") == nax::ConditionNodeKind::BranchItem);
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_CheckEquipItemGroup@pa@@") == nax::ConditionNodeKind::Unknown);
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_CheckHaveItemGroupPrice@pa@@") == nax::ConditionNodeKind::Unknown);
    CHECK(nax::classify_condition_rtti_name(nullptr) == nax::ConditionNodeKind::Unknown);
    CHECK(nax::classify_condition_type_name("GameEventParam") == nax::ConditionNodeKind::GameEventParam);
    CHECK(nax::classify_condition_type_name("CheckHaveItem") == nax::ConditionNodeKind::CheckHaveItem);
    CHECK(nax::classify_condition_type_name("CheckEquipItem") == nax::ConditionNodeKind::CheckEquipItem);
    CHECK(nax::classify_condition_type_name("GetCampDonatedItemCount") == nax::ConditionNodeKind::CampDonatedItem);
    CHECK(nax::classify_condition_type_name("CheckHaveItemGroup") == nax::ConditionNodeKind::Unknown);
    CHECK(nax::classify_condition_type_name(nullptr) == nax::ConditionNodeKind::Unknown);

    const std::unordered_map<uint32_t, uint16_t> item_key_to_idx = {
        {1163043u, static_cast<uint16_t>(6642u)}, // Old_Wood_OneHandShield (Bekker Shield)
        {710001u, static_cast<uint16_t>(1338u)},  // Wood (Timber)
        {1001615u, static_cast<uint16_t>(1819u)}, // Collection_Prop_Dyewater_0001
    };
    const uint32_t kItemCount = 8379u;

    // Mission_HernandCastle_Turnuli_4 ("Refine the Bekker Shield") Condition[0x1324]: GameEventParam ItemKey(Old_Wood_OneHandShield).
    uint16_t out_idx = 0xFFFFu;
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::GameEventParam, nax::kCondTypeGameEventParam, nax::kGepParamItemKey,
        1163043u, 0xFFFFu, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 6642u);

    // ResultItemKey (0x064D) extracts crafting/dyeing result item; unrelated param_kind (0x0605 EquipTypeKey) is ignored.
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::GameEventParam, nax::kCondTypeGameEventParam, nax::kGepParamResultItemKey,
        1001615u, 0xFFFFu, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 1819u);
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::GameEventParam, nax::kCondTypeGameEventParam, 0x0605u,
        1163043u, 0xFFFFu, kItemCount, item_key_to_idx, out_idx));

    // CheckHaveItem (0x0027), CheckEquipItem (0x000B), and BranchConditionData_Item validate typeId and item_count bounds.
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CheckHaveItem, nax::kCondTypeCheckHaveItem, 0u, 0u, 2370u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 2370u);
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CheckHaveItem, 0x006Fu, 0u, 0u, 2370u, kItemCount, item_key_to_idx, out_idx));
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CheckEquipItem, nax::kCondTypeCheckEquipItem, 0u, 0u, 3856u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 3856u);
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CheckEquipItem, 0x00A8u, 0u, 0u, 3856u, kItemCount, item_key_to_idx, out_idx));
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::BranchItem, 0u, 0u, 0u, 2236u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 2236u);
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::BranchItem, 0u, 0u, 0u, 9000u, kItemCount, item_key_to_idx, out_idx));
    CHECK(nax::classify_condition_rtti_name(".?AVConditionData_GetCampDonatedItemCount@pa@@") ==
          nax::ConditionNodeKind::CampDonatedItem);
    CHECK(nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CampDonatedItem, nax::kCondTypeCampDonatedItem, 0u, 0u, 2086u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 2086u);
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CampDonatedItem, 0x0170u, 0u, 0u, 2086u, kItemCount, item_key_to_idx, out_idx));
    CHECK(!nax::extract_condition_leaf_item_idx(
        nax::ConditionNodeKind::CampDonatedItem, nax::kCondTypeCampDonatedItem, 0u, 0u, 9000u, kItemCount, item_key_to_idx, out_idx));

    // DropSetInfoManager (Turnuli_2): kind==0 with matching item_idx/item_key protects Bekker Shield & Wood;
    // non-item drops (kind==4 Knowledge, kind==6 SubLevelExp) and mismatched item_key are rejected.
    CHECK(nax::extract_dropset_item_idx(0u, 6642u, 1163043u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 6642u);
    CHECK(nax::extract_dropset_item_idx(0u, 1338u, 710001u, kItemCount, item_key_to_idx, out_idx));
    CHECK(out_idx == 1338u);
    CHECK(!nax::extract_dropset_item_idx(4u, 6642u, 1163043u, kItemCount, item_key_to_idx, out_idx));
    CHECK(!nax::extract_dropset_item_idx(6u, 1338u, 710001u, kItemCount, item_key_to_idx, out_idx));
    CHECK(!nax::extract_dropset_item_idx(0u, 6642u, 710001u, kItemCount, item_key_to_idx, out_idx));

    // MultiChangeInfoManager crafting & base-refining ingredient extraction:
    // Craft (kind=1) maps result item (e.g. Songyi_Mushroom_Tea) to direct ingredients;
    // Refine (kind=3) maps target gear (Old_Wood_OneHandShield) ONLY to the lowest-tier (+0->+1) recipe
    // so Wood (10x Timber) is protected without hoarding late-game +5..+10 boss materials.
    std::unordered_map<uint16_t, std::vector<uint16_t>> craft_mats;
    std::unordered_map<uint16_t, std::vector<uint16_t>> refine_mats;
    const uint16_t tea_res[1] = {3500u};
    const uint16_t tea_mats[2] = {1425u, 1432u}; // Songyi_Mushroom, Water
    nax::record_multichange_recipe_materials(nax::kMultiChangeKindCraft, tea_res, 1u, tea_mats, 2u, kItemCount, craft_mats, refine_mats);
    CHECK(craft_mats.count(3500u) == 1u);
    CHECK(craft_mats[3500u].size() == 2u);
    CHECK(craft_mats[3500u][0] == 1425u);
    CHECK(craft_mats[3500u][1] == 1432u);

    // Verify uint8_t mission event constants (0x06 CraftResult, 0x5D RefineItem; +0x01 is uninitialized padding)
    // and ensure multi-group cooking recipes (e.g. Clear Soup: 1 fixed + 7 + 8 = 16 items, plus >16 items)
    // are not truncated by an undersized per-result cap.
    CHECK(nax::kMissionEventCraftResult == 0x06u);
    CHECK(nax::kMissionEventRefineItem == 0x5Du);
    const uint16_t soup_res[1] = {1596u};
    uint16_t soup_mats[20] = {};
    soup_mats[0] = 1432u;
    for (uint16_t i = 0; i < 7u; ++i) soup_mats[1u + i] = static_cast<uint16_t>(1362u + i);
    for (uint16_t i = 0; i < 8u; ++i) soup_mats[8u + i] = static_cast<uint16_t>(1369u + i);
    for (uint16_t i = 0; i < 4u; ++i) soup_mats[16u + i] = static_cast<uint16_t>(1400u + i);
    nax::record_multichange_recipe_materials(nax::kMultiChangeKindCraft, soup_res, 1u, soup_mats, 20u, kItemCount, craft_mats, refine_mats);
    CHECK(craft_mats.count(1596u) == 1u);
    CHECK(craft_mats[1596u].size() == 20u);
    CHECK(craft_mats[1596u][0] == 1432u);
    CHECK(craft_mats[1596u][15] == 1376u);
    CHECK(craft_mats[1596u][19] == 1403u);

    // Insert high-tier +5 refine first, then +1 refine: must converge to the lowest-tier (+1) 2-material recipe.
    const uint16_t shield_ref_t5[4] = {6642u, 1338u, 1339u, 1357u};
    const uint16_t shield_ref_t1[2] = {6642u, 1338u};
    nax::record_multichange_recipe_materials(nax::kMultiChangeKindRefine, nullptr, 0u, shield_ref_t5, 4u, kItemCount, craft_mats, refine_mats);
    CHECK(refine_mats[6642u].size() == 4u);
    nax::record_multichange_recipe_materials(nax::kMultiChangeKindRefine, nullptr, 0u, shield_ref_t1, 2u, kItemCount, craft_mats, refine_mats);
    CHECK(refine_mats[6642u].size() == 2u);
    CHECK(refine_mats[6642u][0] == 6642u);
    CHECK(refine_mats[6642u][1] == 1338u);
    // High-tier recipe seen afterwards must NOT overwrite the base-tier +1 recipe.
    nax::record_multichange_recipe_materials(nax::kMultiChangeKindRefine, nullptr, 0u, shield_ref_t5, 4u, kItemCount, craft_mats, refine_mats);
    CHECK(refine_mats[6642u].size() == 2u);

    // Mounted-player equipped gimmick detection: holder == self && hier_parent == self succeeds even when hier_root is a mount.
    CHECK(nax::is_equipped_gimmick_attached_to_player(0xA0100002u, 0xA0100002u, 0xA0100002u));
    CHECK(!nax::is_equipped_gimmick_attached_to_player(0xA0100002u, 0xB0102610u, 0xA0100002u));
    CHECK(!nax::is_equipped_gimmick_attached_to_player(0u, 0xA0100002u, 0xA0100002u));
    CHECK(!nax::is_equipped_gimmick_attached_to_player(0u, 0u, 0u));
    return true;
}

bool chopped_tree_and_mined_ore_drops_lootable_while_held_props_and_unharvested_nodes_blocked(const char* current_test_name) {
    constexpr uint32_t kSelfKey = 0xA0100001u;
    constexpr uint32_t kNpcKey = 0xB0101B6Bu;
    constexpr uint32_t kLogKey = 0xB010197Bu;
    constexpr uint32_t kTreeKey = 0xB01018BAu;
    constexpr uint32_t kOreVeinKey = 0xB0101A2Bu;
    constexpr uint32_t kRockKey = 0xB010105Au;
    constexpr uint32_t kTableKey = 0xB01004A0u;

    // 1. Free spawned resource drops: +0x290 points to parent log/tree/ore vein, hier_parent == 0, hier_root == self drop.
    CHECK(!nax::is_gimmick_attached_to_actor(kLogKey, kSelfKey, 0u, 0xB0101A1Bu, kSelfKey));   // Timber (firewood_0002_index02)
    CHECK(!nax::is_gimmick_attached_to_actor(kLogKey, kSelfKey, 0u, 0xB0101A1Cu, kSelfKey));   // Fine Timber
    CHECK(!nax::is_gimmick_attached_to_actor(kTreeKey, 0u, 0u, 0xB01018BBu, kSelfKey));        // Fallen Branch
    CHECK(!nax::is_gimmick_attached_to_actor(kOreVeinKey, kSelfKey, 0u, 0xB0101F01u, kSelfKey)); // Mined Ore chunk

    // 2. Player-equipped / Examine-Paper props, NPC-held props, missing hierarchy, and zero self_actor_key MUST fail closed on client.
    CHECK(nax::is_gimmick_attached_to_actor(kSelfKey, 0u, kSelfKey, kSelfKey, kSelfKey));      // Equipped sword/lantern
    CHECK(nax::is_gimmick_attached_to_actor(kSelfKey, 0u, kSelfKey, 0xB0102610u, kSelfKey));   // Equipped while mounted
    CHECK(nax::is_gimmick_attached_to_actor(kNpcKey, 0u, kNpcKey, kNpcKey, kSelfKey));         // NPC-held basket/needle/backpack
    CHECK(nax::is_gimmick_attached_to_actor(kNpcKey, 0u, 0u, 0u, kSelfKey));                   // Missing ClientHierarchyActorComponent
    CHECK(nax::is_gimmick_attached_to_actor(kLogKey, 0u, 0u, 0xB0101A1Bu, 0u));                // Unresolved self_actor_key fails closed
    CHECK(!nax::is_gimmick_attached_to_actor(0u, 0u, 0u, 0u, 0u));                             // All zero keys stays unattached

    // 3. Server-side attachment guard: allows spawned Timber/Branches/Mined Ore (+0x290=parent gimmick, +0x2CC=0, srv_hier=0)
    //    and table drops (+0x290=0, +0x2CC=0, srv_hier=table), while blocking Kliff's equipped props (+0x290=self even when
    //    +0x2CC=0 and srv_hier=0!), attached rock/boss cores (+0x2CC != 0), NPC-attached props, and zero self_actor_key.
    CHECK(!nax::is_server_gimmick_attached_to_actor(kLogKey, 0u, 0u, kSelfKey));
    CHECK(!nax::is_server_gimmick_attached_to_actor(kTreeKey, 0u, 0u, kSelfKey));
    CHECK(!nax::is_server_gimmick_attached_to_actor(kOreVeinKey, 0u, 0u, kSelfKey));
    CHECK(!nax::is_server_gimmick_attached_to_actor(0u, 0u, kTableKey, kSelfKey));
    CHECK(nax::is_server_gimmick_attached_to_actor(kSelfKey, 0u, 0u, kSelfKey));               // Kliff's equipped sword/lantern
    CHECK(nax::is_server_gimmick_attached_to_actor(0u, kRockKey, kRockKey, kSelfKey));         // Rock dissolve core
    CHECK(nax::is_server_gimmick_attached_to_actor(0u, kRockKey, 0u, kSelfKey));               // Any +0x2CC attachment
    CHECK(nax::is_server_gimmick_attached_to_actor(kNpcKey, 0u, kNpcKey, kSelfKey));           // NPC-held server prop
    CHECK(nax::is_server_gimmick_attached_to_actor(kSelfKey, 0u, 0u, 0u));                     // Unresolved self_actor_key fails closed

    // 4. A detached direct ground item may retain its dead source actor until that actor despawns.
    using nax::LootActionKind;
    CHECK(nax::is_server_parent_actor_safe_for_gimmick_drop(false, 0u, false, LootActionKind::GroundItem));
    CHECK(nax::is_server_parent_actor_safe_for_gimmick_drop(true, 7u, false, LootActionKind::GroundItem));
    CHECK(nax::is_server_parent_actor_safe_for_gimmick_drop(true, 7u, false, LootActionKind::Gatherable));
    CHECK(nax::is_server_parent_actor_safe_for_gimmick_drop(true, 3u, true, LootActionKind::GroundItem));
    CHECK(nax::is_server_parent_actor_safe_for_gimmick_drop(true, 5u, true, LootActionKind::GroundItem));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 3u, true, LootActionKind::Gatherable));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 0u, true, LootActionKind::GroundItem));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 1u, false, LootActionKind::GroundItem));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 3u, false, LootActionKind::GroundItem));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 5u, false, LootActionKind::GroundItem));
    CHECK(!nax::is_server_parent_actor_safe_for_gimmick_drop(true, 6u, false, LootActionKind::GroundItem));

    // 5. InteractionInfo pickup/collect classifier verified across all 532 Crimson Desert interactions.
    CHECK(nax::is_pickup_or_collect_interaction(0u, 1u, 1u, 1u, 0u));    // Gimmick_PickUp (38) / Gimmick_Collect (52)
    CHECK(nax::is_pickup_or_collect_interaction(0u, 1u, 1u, 1u, 11u));   // Gimmick_PickUp_NoAction (39)
    CHECK(nax::is_pickup_or_collect_interaction(0u, 0u, 0u, 0u, 11u));   // Ship_PickUp (194)
    CHECK(!nax::is_pickup_or_collect_interaction(1u, 1u, 1u, 1u, 11u));  // Thief-flagged interaction rejected even with type 11
    CHECK(!nax::is_pickup_or_collect_interaction(1u, 1u, 1u, 1u, 0u));   // Gimmick_PickUp_Thief (43) / Gimmick_Collect_Mon (53)
    CHECK(!nax::is_pickup_or_collect_interaction(0u, 1u, 0u, 1u, 0u));   // Gimmick_Catch (69) carryable barrel
    CHECK(!nax::is_pickup_or_collect_interaction(0u, 0u, 1u, 0u, 0u));   // Chest_Open (343) treasure chest
    CHECK(!nax::is_pickup_or_collect_interaction(0u, 0u, 0u, 0u, 8u));   // Npc_Pickpocket (265)
    return true;
}

bool duplicate_tools_keep_one_copy_and_protect_ammo_while_server_guard_blocks_last_copy(const char* current_test_name) {
    auto make_cand = [](uint16_t slot, uint16_t key, uint8_t type, int64_t count = 1, bool locked = false) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = key;
        c.count = count;
        c.item_type = type;
        c.item_rarity = 0; // Common
        c.locked = locked;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.static_info_resolved = true;
        return c;
    };

    nax::AutoLootConfig cfg{};
    cfg.protect_tools_and_utility = true;
    cfg.sell_default_below_rarity = nax::kSellBelowEpic;

    // 1. Live scenario: 2x Equip_Shovel (6425), 2x Equip_Large_Agricultural_Sickle (6434),
    //    3x Equip_Pickaxe (6426, middle copy locked), 1x Equip_Felling_Axe (6422), 2x Tool_Binoculars (7790),
    //    and 2 stacks of Arrows (0x00 Ammo).
    std::vector<nax::SellCandidate> bag = {
        make_cand(23, 6425, 0x3A, 1, false), // Shovel #1 (keeper)
        make_cand(35, 6425, 0x3A, 1, false), // Shovel #2 (duplicate -> sell)
        make_cand(45, 6434, 0x3A, 1, false), // Sickle #1 (keeper)
        make_cand(47, 6434, 0x3A, 1, false), // Sickle #2 (duplicate -> sell)
        make_cand(10, 6426, 0x3A, 1, false), // Pickaxe #1 (duplicate -> sell because slot 12 is locked)
        make_cand(12, 6426, 0x3A, 1, true),  // Pickaxe #2 (locked keeper)
        make_cand(30, 6426, 0x3A, 1, false), // Pickaxe #3 (duplicate -> sell)
        make_cand(31, 6422, 0x3A, 1, false), // Felling Axe (only copy -> keep)
        make_cand(40, 7790, 0x1F, 1, false), // Tool_Binoculars #1 (keeper)
        make_cand(41, 7790, 0x1F, 1, false), // Tool_Binoculars #2 (duplicate -> sell)
        make_cand(15, 1, 0x00, 226, false),  // Arrows stack #1 (always protected)
        make_cand(16, 1, 0x00, 50, false),   // Arrows stack #2 (always protected)
    };

    nax::mark_duplicate_tools_sellable(bag);

    CHECK(!nax::should_auto_sell_item(bag[0], cfg));  // Shovel #1 kept
    CHECK(nax::should_auto_sell_item(bag[1], cfg));   // Shovel #2 sold
    CHECK(!nax::should_auto_sell_item(bag[2], cfg));  // Sickle #1 kept
    CHECK(nax::should_auto_sell_item(bag[3], cfg));   // Sickle #2 sold
    CHECK(nax::should_auto_sell_item(bag[4], cfg));   // Pickaxe #1 sold
    CHECK(!nax::should_auto_sell_item(bag[5], cfg));  // Pickaxe #2 kept (locked)
    CHECK(nax::should_auto_sell_item(bag[6], cfg));   // Pickaxe #3 sold
    CHECK(!nax::should_auto_sell_item(bag[7], cfg));  // Only Felling Axe kept
    CHECK(!nax::should_auto_sell_item(bag[8], cfg));  // Tool_Binoculars #1 kept
    CHECK(nax::should_auto_sell_item(bag[9], cfg));   // Tool_Binoculars #2 sold
    CHECK(!nax::should_auto_sell_item(bag[10], cfg)); // Arrows #1 kept
    CHECK(!nax::should_auto_sell_item(bag[11], cfg)); // Arrows #2 kept

    // 2. Active quest requirement on a reusable tool keeps the single keeper copy while allowing extra duplicates to sell.
    bag[0].needed_by_active_quest = true;
    bag[1].needed_by_active_quest = true;
    CHECK(!nax::should_auto_sell_item(bag[0], cfg));
    CHECK(nax::should_auto_sell_item(bag[1], cfg));
    bag[0].needed_by_active_quest = false;
    bag[1].needed_by_active_quest = false;

    // 3. Server-side defense-in-depth helper: blocks last copy of any tool, allows duplicate, always blocks ammo/bombs.
    CHECK(!nax::is_server_tool_sell_allowed(0x3A, 6425, true, false)); // Last shovel blocked on server
    CHECK(nax::is_server_tool_sell_allowed(0x3A, 6425, true, true));   // Duplicate shovel allowed on server
    CHECK(!nax::is_server_tool_sell_allowed(0x1F, 7790, true, false)); // Last binoculars blocked on server
    CHECK(nax::is_server_tool_sell_allowed(0x1F, 7790, true, true));   // Duplicate binoculars allowed on server
    CHECK(!nax::is_server_tool_sell_allowed(0x00, 1, true, true));     // Ammo ALWAYS blocked even with 2 stacks
    CHECK(!nax::is_server_tool_sell_allowed(0x17, 500, true, true));   // HandBomb ALWAYS blocked
    CHECK(nax::is_server_tool_sell_allowed(0x3A, 6425, false, false)); // ProtectTools=0 allows selling

    // 4. AudioFeedback INI round-trip (off & on).
    const auto muted = nax::parse_config_text("[General]\nAudioFeedback=0\n");
    CHECK(!muted.audio_feedback);
    const auto muted_rt = nax::parse_config_text(nax::build_default_config_ini(muted));
    CHECK(!muted_rt.audio_feedback);
    return true;
}

bool abyss_floating_cores_and_non_pickup_gimmicks_are_never_looted(const char* current_test_name) {
    // 1. Verify internal gimmick-attach item type guard (eItemType 0x66 = 115 Abyss cores, Tokamak parts, Troll Lake pillars).
    CHECK(nax::is_non_lootable_internal_item_type(nax::kItemTypeInternalGimmickAttach));
    CHECK(!nax::is_non_lootable_internal_item_type(0x04)); // Abyss_Artifact (real lootable artifact)
    CHECK(!nax::is_non_lootable_internal_item_type(0x1F)); // Material
    CHECK(!nax::is_non_lootable_internal_item_type(0x38)); // SwordLong

    // 2. Verify pickup interaction helper blocks non-pickupable gimmicks even when AllowStealing=1.
    CHECK(!nax::is_gimmick_pickup_interaction_allowed(false, false, false));
    CHECK(!nax::is_gimmick_pickup_interaction_allowed(false, false, true));
    CHECK(nax::is_gimmick_pickup_interaction_allowed(true, false, false));
    CHECK(!nax::is_gimmick_pickup_interaction_allowed(false, true, false));
    CHECK(nax::is_gimmick_pickup_interaction_allowed(false, true, true));

    nax::AutoLootConfig cfg{};

    // 3. Abyss Floating Core (gimmick_abysscore_0002, gKey=7527, Item_gimmick_abysscore_0002 type=0x66, inters=[]):
    //    must never be looted even with AllowStealing=1.
    nax::LootCandidate abyss_core{};
    abyss_core.actor_key = 0xB01018C1u;
    abyss_core.gimmick_key = 7527u;
    abyss_core.actor_type = 7;
    abyss_core.distance_units = 4.0f;
    abyss_core.gimmick_active = true;
    abyss_core.has_direct_item = true;
    abyss_core.has_pickup_interaction = false;
    abyss_core.is_non_lootable_internal_item = true;
    abyss_core.steal_check_completed = true;
    CHECK(nax::classify_candidate(abyss_core, cfg, 25.0f) == nax::LootActionKind::None);

    nax::AutoLootConfig steal_cfg = cfg;
    steal_cfg.allow_stealing = true;
    CHECK(nax::classify_candidate(abyss_core, steal_cfg, 25.0f) == nax::LootActionKind::None);

    // 4. Non-pickupable world gimmicks carrying a normal-type direct item (housing ovens, wagon docking parts,
    //    live battle bombs, catch-only oil barrels) must also never be looted even with AllowStealing=1.
    nax::LootCandidate housing_oven = abyss_core;
    housing_oven.actor_key = 0xB01018C2u;
    housing_oven.gimmick_key = 13110u; // gimmick_craft_cook_oven_03_housing
    housing_oven.is_non_lootable_internal_item = false;
    housing_oven.has_pickup_interaction = false;
    CHECK(nax::classify_candidate(housing_oven, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(housing_oven, steal_cfg, 25.0f) == nax::LootActionKind::None);

    // 5. Internal 0x66 item remains blocked even if a gimmick hypothetically exposed Gimmick_PickUp.
    nax::LootCandidate core_with_pu = abyss_core;
    core_with_pu.actor_key = 0xB01018C3u;
    core_with_pu.has_pickup_interaction = true;
    core_with_pu.is_non_lootable_internal_item = true;
    CHECK(nax::classify_candidate(core_with_pu, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(core_with_pu, steal_cfg, 25.0f) == nax::LootActionKind::None);

    // 6. Real pickupable Abyss Artifact (abyss_artifact_0001, gKey=8913, Gimmick_PickUp, type=0x04) still loots.
    nax::LootCandidate real_artifact = abyss_core;
    real_artifact.actor_key = 0xB01018C4u;
    real_artifact.gimmick_key = 8913u;
    real_artifact.has_pickup_interaction = true;
    real_artifact.is_non_lootable_internal_item = false;
    CHECK(nax::classify_candidate(real_artifact, cfg, 25.0f) == nax::LootActionKind::GroundItem);

    // 7. Server loot payload preserves the AllowStealing flag cleanly for server-shard re-verification.
    const auto p0 = nax::make_server_loot_payload(0xB01018C4u, nax::LootActionKind::GroundItem, 8913u);
    CHECK(p0.flags == 0u);
    const auto p1 = nax::make_server_loot_payload(
        0xB01018C4u, nax::LootActionKind::GroundItem, 8913u, nax::kServerLootFlagAllowStealing);
    CHECK(p1.flags == nax::kServerLootFlagAllowStealing);

    // 8. Thief-flagged pickup variants (verified live: Gimmick_PickUp_Thief 43 and Gimmick_Collect_Mon 53 have
    //    +0x09=1, +0x0B=1, +0x0D=1, +0x12=1, +0x1A=0) are recognized separately from non-thief pickups.
    CHECK(nax::is_thief_pickup_or_collect_interaction(1, 1, 1, 1, 0));
    CHECK(!nax::is_pickup_or_collect_interaction(1, 1, 1, 1, 0));
    CHECK(!nax::is_thief_pickup_or_collect_interaction(0, 1, 1, 1, 0));  // Plain Gimmick_PickUp
    CHECK(!nax::is_thief_pickup_or_collect_interaction(1, 0, 0, 0, 0));  // Gimmick_Attach (thief flag, no pickup shape)
    CHECK(nax::is_thief_pickup_or_collect_interaction(1, 0, 0, 0, 11));  // Thief NoAction pickup

    // 9. A ground item that only exposes Gimmick_PickUp_Thief is skipped by default and looted with AllowStealing=1.
    nax::LootCandidate thief_only = real_artifact;
    thief_only.actor_key = 0xB01018C5u;
    thief_only.has_pickup_interaction = false;
    thief_only.has_thief_pickup_interaction = true;
    CHECK(nax::classify_candidate(thief_only, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(thief_only, steal_cfg, 25.0f) == nax::LootActionKind::GroundItem);

    // 10. A normal Wild ground item that lists both Gimmick_PickUp and Gimmick_PickUp_Thief (the standard set on
    //     abyss_artifact_0001 and most loose loot) still loots with AllowStealing=0; the thief variant is not a theft marker.
    nax::LootCandidate both = real_artifact;
    both.actor_key = 0xB01018C6u;
    both.has_thief_pickup_interaction = true;
    CHECK(nax::classify_candidate(both, cfg, 25.0f) == nax::LootActionKind::GroundItem);

    // 11. Gatherables require a non-thief pickup/collect interaction even with AllowStealing=1 and
    //     RequirePickUpInteractionForGatherables=0 (standing trees, ore veins, puzzle props never gathered).
    nax::LootCandidate gather_no_pu{};
    gather_no_pu.actor_key = 0xB01018C7u;
    gather_no_pu.actor_type = 7;
    gather_no_pu.distance_units = 4.0f;
    gather_no_pu.gimmick_active = true;
    gather_no_pu.has_gather_drops = true;
    gather_no_pu.has_pickup_interaction = false;
    gather_no_pu.has_steal_interaction = true;
    gather_no_pu.has_thief_pickup_interaction = true;
    gather_no_pu.steal_check_completed = true;
    steal_cfg.require_pickup_interaction_for_gatherables = false;
    CHECK(nax::classify_candidate(gather_no_pu, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(gather_no_pu, steal_cfg, 25.0f) == nax::LootActionKind::None);
    nax::LootCandidate gather_pu = gather_no_pu;
    gather_pu.has_pickup_interaction = true;
    gather_pu.has_steal_interaction = false;
    CHECK(nax::classify_candidate(gather_pu, cfg, 25.0f) == nax::LootActionKind::Gatherable);

    // 12. Internal 0x66 direct item stays blocked when combined with StealItem, gather drops, and AllowStealing=1.
    nax::LootCandidate core_combo = abyss_core;
    core_combo.actor_key = 0xB01018C8u;
    core_combo.has_pickup_interaction = true;
    core_combo.has_steal_interaction = true;
    core_combo.has_thief_pickup_interaction = true;
    core_combo.has_gather_drops = true;
    CHECK(nax::classify_candidate(core_combo, cfg, 25.0f) == nax::LootActionKind::None);
    CHECK(nax::classify_candidate(core_combo, steal_cfg, 25.0f) == nax::LootActionKind::None);
    return true;
}

bool new_loot_subcategories_and_socket_sell_protection_work_and_fail_safe(const char* current_test_name) {
    // 1. Gatherable sub-classification helper: Furniture > Herb (197) > Ore/Wood (194 + branches 1341..1345) > Other.
    CHECK(nax::is_furniture_item(true, 0xFFFFu));
    CHECK(nax::is_furniture_item(false, 105u));
    CHECK(!nax::is_furniture_item(false, 0xFFFFu));
    CHECK(nax::classify_gatherable_item_category(197u, 1385u, false) == nax::GatherableSubKind::Herb);
    CHECK(nax::classify_gatherable_item_category(194u, 1338u, false) == nax::GatherableSubKind::OreOrWood);
    CHECK(nax::classify_gatherable_item_category(203u, 1341u, false) == nax::GatherableSubKind::OreOrWood);
    CHECK(nax::classify_gatherable_item_category(203u, 1345u, false) == nax::GatherableSubKind::OreOrWood);
    CHECK(nax::classify_gatherable_item_category(192u, 522u, true) == nax::GatherableSubKind::Furniture);
    CHECK(nax::classify_gatherable_item_category(257u, 1671u, false) == nax::GatherableSubKind::Other);

    // 2. All 9 loot categories isolate independently and round-trip through INI serialization.
    auto make_gimmick = [](uint32_t key, bool direct, bool furn, nax::GatherableSubKind sub) {
        nax::LootCandidate c{};
        c.actor_key = key;
        c.actor_type = 7;
        c.distance_units = 5.0f;
        c.gimmick_active = true;
        c.has_direct_item = direct;
        c.has_gather_drops = !direct;
        c.has_pickup_interaction = true;
        c.steal_check_completed = true;
        c.is_furniture_item = furn;
        c.gather_sub_kind = sub;
        c.has_known_gather_sub_kind = !direct;
        return c;
    };
    auto make_critter = [](uint32_t key, bool fish, bool bird) {
        nax::LootCandidate c{};
        c.actor_key = key;
        c.actor_type = 6;
        c.distance_units = 5.0f;
        c.has_catchable_critter = true;
        c.is_fish_critter = fish;
        c.has_known_critter_type = true;
        c.is_bird_critter = bird;
        c.has_known_bird_type = true;
        return c;
    };

    nax::LootCandidate carcass{};
    carcass.actor_key = 0xB0109001u;
    carcass.actor_type = 6;
    carcass.distance_units = 5.0f;
    carcass.has_unlooted_dead_drops = true;

    const nax::LootCandidate ground = make_gimmick(0xB0109002u, true, false, nax::GatherableSubKind::Other);
    const nax::LootCandidate furn = make_gimmick(0xB0109003u, true, true, nax::GatherableSubKind::Furniture);
    const nax::LootCandidate herb = make_gimmick(0xB0109004u, false, false, nax::GatherableSubKind::Herb);
    const nax::LootCandidate ore_wood = make_gimmick(0xB0109005u, false, false, nax::GatherableSubKind::OreOrWood);
    const nax::LootCandidate other_gath = make_gimmick(0xB0109006u, false, false, nax::GatherableSubKind::Other);
    const nax::LootCandidate insect = make_critter(0xB0109007u, false, false);
    const nax::LootCandidate bird = make_critter(0xB0109008u, false, true);
    const nax::LootCandidate fish = make_critter(0xB0109009u, true, false);

    for (int active = 0; active < 9; ++active) {
        nax::AutoLootConfig cfg{};
        cfg.loot_dead_bodies = (active == 0);
        cfg.loot_ground_items = (active == 1);
        cfg.loot_furniture = (active == 2);
        cfg.loot_herbs = (active == 3);
        cfg.loot_ores_and_wood = (active == 4);
        cfg.loot_gatherables = (active == 5);
        cfg.loot_critters = (active == 6);
        cfg.loot_birds = (active == 7);
        cfg.loot_fish = (active == 8);

        const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
        CHECK((nax::classify_candidate(carcass, rt, 25.0f) == nax::LootActionKind::DeadBody) == (active == 0));
        CHECK((nax::classify_candidate(ground, rt, 25.0f) == nax::LootActionKind::GroundItem) == (active == 1));
        CHECK((nax::classify_candidate(furn, rt, 25.0f) == nax::LootActionKind::GroundItem) == (active == 2));
        CHECK((nax::classify_candidate(herb, rt, 25.0f) == nax::LootActionKind::Gatherable) == (active == 3));
        CHECK((nax::classify_candidate(ore_wood, rt, 25.0f) == nax::LootActionKind::Gatherable) == (active == 4));
        CHECK((nax::classify_candidate(other_gath, rt, 25.0f) == nax::LootActionKind::Gatherable) == (active == 5));
        CHECK((nax::classify_candidate(insect, rt, 25.0f) == nax::LootActionKind::Critter) == (active == 6));
        CHECK((nax::classify_candidate(bird, rt, 25.0f) == nax::LootActionKind::Critter) == (active == 7));
        CHECK((nax::classify_candidate(fish, rt, 25.0f) == nax::LootActionKind::Critter) == (active == 8));
    }

    // 3. Fail-safe on unresolved bird tribe or gatherable sub-kind when a sub-toggle is off.
    nax::AutoLootConfig no_birds{};
    no_birds.loot_birds = false;
    nax::LootCandidate unk_critter = insect;
    unk_critter.has_known_bird_type = false;
    CHECK(nax::classify_candidate(unk_critter, no_birds, 25.0f) == nax::LootActionKind::None);

    nax::AutoLootConfig no_herbs{};
    no_herbs.loot_herbs = false;
    nax::LootCandidate unk_gather = herb;
    unk_gather.has_known_gather_sub_kind = false;
    CHECK(nax::classify_candidate(unk_gather, no_herbs, 25.0f) == nax::LootActionKind::None);

    // 4. Legacy INI upgrade inheritance: missing new keys inherit parent toggles cleanly.
    const auto legacy = nax::parse_config_text(
        "[Categories]\nLootGroundItems=0\nLootGatherables=0\nLootCritters=0\n");
    CHECK(!legacy.loot_furniture);
    CHECK(!legacy.loot_herbs);
    CHECK(!legacy.loot_ores_and_wood);
    CHECK(!legacy.loot_birds);
    CHECK(!legacy.loot_fish);

    // 5. Auto-Sell Sockets (0x4A Jewel): protected by default even when Default or Junk is set to Sell All.
    CHECK(nax::classify_item_sell_category(0x4Au) == nax::AutoSellCategory::Sockets);
    CHECK(nax::classify_item_sell_category(0x4Bu) == nax::AutoSellCategory::JunkValuables);
    nax::AutoLootConfig sell_cfg{};
    sell_cfg.auto_sell_enabled = true;
    sell_cfg.sell_default_below_rarity = nax::kSellBelowLegendary;
    sell_cfg.sell_junk_below_rarity = nax::kSellBelowAll;

    nax::SellCandidate socket_jewel{};
    socket_jewel.slot_no = 5;
    socket_jewel.item_key = 3358; // Destruction I (0x4A Jewel, rarity 0)
    socket_jewel.count = 1;
    socket_jewel.item_type = 0x4Au;
    socket_jewel.item_rarity = 0;
    socket_jewel.has_sell_currency = true;
    socket_jewel.static_info_resolved = true;

    nax::SellCandidate vendor_junk = socket_jewel;
    vendor_junk.slot_no = 6;
    vendor_junk.item_key = 4000;
    vendor_junk.item_type = 0x4Bu;

    CHECK(!nax::should_auto_sell_item(socket_jewel, sell_cfg));
    CHECK(nax::should_auto_sell_item(vendor_junk, sell_cfg));

    sell_cfg.sell_sockets_below_rarity = nax::kSellBelowUncommon;
    CHECK(nax::should_auto_sell_item(socket_jewel, sell_cfg));
    const auto sell_rt = nax::parse_config_text(nax::build_default_config_ini(sell_cfg));
    CHECK(sell_rt.sell_sockets_below_rarity == nax::kSellBelowUncommon);

    // Out-of-range programmatic sell_sockets_below_rarity clamps fail-safe to Keep All (0).
    sell_cfg.sell_sockets_below_rarity = 99u;
    nax::clamp_config(sell_cfg);
    CHECK(sell_cfg.sell_sockets_below_rarity == nax::kSellBelowOff);

    // 6. Owned/hooked live critters & fish (CommonStatusActorComponent +0x318/+0x320/+0x324) are never stolen when AllowStealing=0.
    constexpr uint32_t kSelfKey = 0xA0100001u;
    constexpr uint32_t kFishKey = 0xB010216Au;
    constexpr uint32_t kNpcFishermanKey = 0xB0102104u;
    CHECK(!nax::is_critter_owned_by_others(0u, 0u, 0u, kFishKey, kSelfKey));
    CHECK(!nax::is_critter_owned_by_others(kFishKey, 0u, 0u, kFishKey, kSelfKey));
    CHECK(!nax::is_critter_owned_by_others(kSelfKey, 0u, 0u, kFishKey, kSelfKey));
    CHECK(nax::is_critter_owned_by_others(kNpcFishermanKey, 0u, 0u, kFishKey, kSelfKey));
    CHECK(nax::is_critter_owned_by_others(0u, 1u, 0u, kFishKey, kSelfKey));
    CHECK(nax::is_critter_owned_by_others(0u, 0u, 1u, kFishKey, kSelfKey));

    nax::LootCandidate hooked_fish = fish;
    hooked_fish.is_owned_by_others = true;
    nax::AutoLootConfig default_cfg{};
    CHECK(nax::classify_candidate(hooked_fish, default_cfg, 25.0f) == nax::LootActionKind::None);
    default_cfg.allow_stealing = true;
    CHECK(nax::classify_candidate(hooked_fish, default_cfg, 25.0f) == nax::LootActionKind::Critter);
    return true;
}

bool sell_learned_papers_only_sells_verified_learned_non_quest_readables(const char* current_test_name) {
    auto make_readable = [](uint8_t item_type, bool learned, uint16_t category_idx = nax::kItemCategoryDocument) {
        nax::SellCandidate c{};
        c.slot_no = 12;
        c.item_key = 4200;
        c.count = 1;
        c.item_type = item_type;
        c.category_idx = category_idx;
        c.item_rarity = nax::kMinRarityRare;
        c.static_info_resolved = true;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.knowledge_learned = learned;
        return c;
    };

    // 1. Default config keeps SellLearnedPapers=0 and never sells Books, Papers, Recipes, or Quest documents.
    nax::AutoLootConfig cfg{};
    CHECK(!cfg.sell_learned_papers);
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypePaper, true), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeBook, true), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeRecipe, true), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestBook, true), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestPaper, true), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuest, true, nax::kItemCategoryDocument), cfg));

    // 2. When opted in (even with Default=Keep All), learned sellable Paper/Book/Recipe/QuestBook/QuestPaper
    //    and Document-category Quest (cat=202) sell when not required by an active quest.
    cfg.sell_learned_papers = true;
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypePaper, true), cfg));
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypeBook, true), cfg));
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypeRecipe, true), cfg));
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestBook, true), cfg));
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestPaper, true), cfg));
    CHECK(nax::should_auto_sell_item(make_readable(nax::kItemTypeQuest, true, nax::kItemCategoryDocument), cfg));
    // Non-Document Quest items (cat != 202) are NEVER sold even if knowledge_learned == true.
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuest, true, 199u), cfg));
    CHECK(!nax::is_readable_knowledge_item_type(nax::kItemTypeQuest, 199u));
    CHECK(!nax::is_server_sell_category_allowed(nax::kItemTypeQuest, 199u, true, true, true));

    // Unread / unlinked items (knowledge_learned == false) are never sold.
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypePaper, false), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeBook, false), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeRecipe, false), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestBook, false), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuestPaper, false), cfg));
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypeQuest, false, nax::kItemCategoryDocument), cfg));

    // Unsellable, no-currency, locked, active-quest, and excluded learned documents are never sold.
    auto unsellable_paper = make_readable(nax::kItemTypePaper, true);
    unsellable_paper.unsellable = true;
    CHECK(!nax::should_auto_sell_item(unsellable_paper, cfg));

    auto no_curr_paper = make_readable(nax::kItemTypePaper, true);
    no_curr_paper.has_sell_currency = false;
    CHECK(!nax::should_auto_sell_item(no_curr_paper, cfg));

    auto locked_paper = make_readable(nax::kItemTypePaper, true);
    locked_paper.locked = true;
    CHECK(!nax::should_auto_sell_item(locked_paper, cfg));

    auto quest_req_paper = make_readable(nax::kItemTypePaper, true);
    quest_req_paper.needed_by_active_quest = true;
    CHECK(!nax::should_auto_sell_item(quest_req_paper, cfg));

    // Quest-typed documents needed by an active quest are blocked even if ProtectActiveQuestItems=0.
    cfg.protect_active_quest_items = false;
    auto active_qbook = make_readable(nax::kItemTypeQuestBook, true);
    active_qbook.needed_by_active_quest = true;
    CHECK(!nax::should_auto_sell_item(active_qbook, cfg));
    cfg.protect_active_quest_items = true;

    cfg.sell_exclude_item_keys = {4200};
    CHECK(!nax::should_auto_sell_item(make_readable(nax::kItemTypePaper, true), cfg));
    cfg.sell_exclude_item_keys.clear();

    // 3. QuestKey, QuestScroll, Permit, and TreasureMap are NEVER sold even if knowledge_learned == true.
    constexpr uint8_t kBlockedTypes[] = {0x25u /*Permit*/, 0x2Cu /*QuestKey*/, 0x2Eu /*QuestScroll*/, 0x3Fu /*TreasureMap*/};
    for (uint8_t t : kBlockedTypes) {
        CHECK(!nax::is_readable_knowledge_item_type(t, nax::kItemCategoryDocument));
        CHECK(!nax::should_auto_sell_item(make_readable(t, true), cfg));
        CHECK(!nax::is_server_sell_category_allowed(t, nax::kItemCategoryDocument, true, true, true));
    }

    // 4. Server-shard guard matches client rules and fails closed on missing knowledge link or unlearned state.
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypePaper, nax::kItemCategoryDocument, true, true, true));
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypeBook, nax::kItemCategoryDocument, true, true, true));
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypeRecipe, 215u, true, true, true));
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypeQuestBook, nax::kItemCategoryDocument, true, true, true));
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypeQuestPaper, nax::kItemCategoryDocument, true, true, true));
    CHECK(nax::is_server_sell_category_allowed(nax::kItemTypeQuest, nax::kItemCategoryDocument, true, true, true));
    CHECK(!nax::is_server_sell_category_allowed(nax::kItemTypePaper, nax::kItemCategoryDocument, true, false, true));
    CHECK(!nax::is_server_sell_category_allowed(nax::kItemTypePaper, nax::kItemCategoryDocument, false, true, true));
    CHECK(!nax::is_server_sell_category_allowed(nax::kItemTypePaper, nax::kItemCategoryDocument, true, true, false));
    CHECK(nax::is_server_sell_category_allowed(0x4Bu /*Junk*/, 0xFFFFu, false, false, false));

    // 5. Multi-page _inspectDataList unique knowledge aggregation deduplicates repeated indices and fails closed on overflow.
    uint16_t kn_buf[2] = {};
    uint8_t kn_cnt = 0;
    bool kn_overflow = false;
    CHECK(nax::append_unique_knowledge_index(0xFFFFu, kn_buf, kn_cnt, 2u, kn_overflow));
    CHECK(kn_cnt == 0u && !kn_overflow);
    CHECK(nax::append_unique_knowledge_index(3177u, kn_buf, kn_cnt, 2u, kn_overflow));
    CHECK(nax::append_unique_knowledge_index(3177u, kn_buf, kn_cnt, 2u, kn_overflow));
    CHECK(nax::append_unique_knowledge_index(3178u, kn_buf, kn_cnt, 2u, kn_overflow));
    CHECK(kn_cnt == 2u && !kn_overflow && kn_buf[0] == 3177u && kn_buf[1] == 3178u);
    CHECK(!nax::append_unique_knowledge_index(3179u, kn_buf, kn_cnt, 2u, kn_overflow));
    CHECK(kn_overflow);

    // 6. INI config round-trip preserves SellLearnedPapers.
    const std::string ini_on = nax::build_default_config_ini(cfg);
    CHECK(ini_on.find("SellLearnedPapers=1") != std::string::npos);
    const nax::AutoLootConfig parsed_on = nax::parse_config_text(ini_on);
    CHECK(parsed_on.sell_learned_papers);

    cfg.sell_learned_papers = false;
    const std::string ini_off = nax::build_default_config_ini(cfg);
    CHECK(ini_off.find("SellLearnedPapers=0") != std::string::npos);
    const nax::AutoLootConfig parsed_off = nax::parse_config_text(ini_off);
    CHECK(!parsed_off.sell_learned_papers);
    return true;
}

bool unmined_ore_veins_opt_in_whitelist_excludes_non_mine_nodes_and_round_trips(const char* current_test_name) {
    // 1. Prefab path whitelist matches only placed ore veins (/object/cd_gimmick/00_common/collect/mine/gimmick_mine_*_place_*)
    //    (case-insensitive) and rejects plain breakable/quest rocks (gimmick_mine_stone_01, gimmick_collect_her_rock_b_*),
    //    docking targets, attached veins, standing trees, and market stalls.
    CHECK(nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/collect/mine/gimmick_mine_ironstone_place_01.prefab"));
    CHECK(nax::is_unmined_ore_vein_prefab_path("/OBJECT/CD_GIMMICK/00_COMMON/COLLECT/MINE/GIMMICK_MINE_QUARTZ_PLACE_0001_CAVE.PREFAB"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/collect/mine/gimmick_mine_stone_01.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/OBJECT/CD_GIMMICK/00_COMMON/COLLECT/MINE/gimmick_collect_her_rock_b_0005.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/collect/mine/gimmick_collect_ore_iron_01.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/collect/mine/"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/attach/gimmick_attach_mine_diamond_place_01.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/effect_gimmick/gimmick_docking_target_01.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/01_nature/rock/gimmick_rock_02.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/logging/gimmick_tree_bamboo_03.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path("/object/cd_gimmick/00_common/item/gimmick_item_common_cerealstall_0001.prefab"));
    CHECK(!nax::is_unmined_ore_vein_prefab_path(""));

    // 2. Default config has LootUnminedOreVeins OFF; unmined ore veins are skipped until explicitly opted in.
    nax::AutoLootConfig cfg{};
    CHECK(!cfg.loot_unmined_ore_veins);

    nax::LootCandidate vein{};
    vein.actor_key = 0xB0109901u;
    vein.actor_type = 7;
    vein.gimmick_key = 8790u; // mine_iron
    vein.distance_units = 6.0f;
    vein.gimmick_active = true;
    vein.has_gather_drops = true;
    vein.has_pickup_interaction = false;
    vein.steal_check_completed = true;
    vein.gather_sub_kind = nax::GatherableSubKind::OreOrWood;
    vein.has_known_gather_sub_kind = true;
    vein.is_unmined_ore_vein = true;

    CHECK(nax::classify_candidate(vein, cfg, 25.0f) == nax::LootActionKind::None);

    // 3. Opting in allows verified unmined ore veins only while LootOresAndWood is also ON.
    nax::AutoLootConfig opt_in = cfg;
    opt_in.loot_unmined_ore_veins = true;
    CHECK(nax::classify_candidate(vein, opt_in, 25.0f) == nax::LootActionKind::Gatherable);

    nax::AutoLootConfig ores_off = opt_in;
    ores_off.loot_ores_and_wood = false;
    CHECK(nax::classify_candidate(vein, ores_off, 25.0f) == nax::LootActionKind::None);

    // 4. Non-whitelisted zero-interaction gimmicks (standing trees, docking targets, barrels) stay blocked even when opted in.
    nax::LootCandidate non_vein = vein;
    non_vein.is_unmined_ore_vein = false;
    CHECK(nax::classify_candidate(non_vein, opt_in, 25.0f) == nax::LootActionKind::None);

    // 5. Housing, owned, attached, or direct-item flags still block even if is_unmined_ore_vein is set.
    nax::LootCandidate furn = vein;
    furn.is_furniture_item = true;
    CHECK(nax::classify_candidate(furn, opt_in, 25.0f) == nax::LootActionKind::None);

    nax::LootCandidate owned = vein;
    owned.is_owned_by_others = true;
    CHECK(nax::classify_candidate(owned, opt_in, 25.0f) == nax::LootActionKind::None);

    nax::LootCandidate attached = vein;
    attached.is_attached_to_player = true;
    CHECK(nax::classify_candidate(attached, opt_in, 25.0f) == nax::LootActionKind::None);

    // 6. Server payload carries kServerLootFlagAllowUnminedOreVein cleanly without colliding with AllowStealing.
    const auto p_vein = nax::make_server_loot_payload(
        vein.actor_key, nax::LootActionKind::Gatherable, vein.gimmick_key, nax::kServerLootFlagAllowUnminedOreVein);
    CHECK(p_vein.flags == nax::kServerLootFlagAllowUnminedOreVein);
    CHECK((p_vein.flags & nax::kServerLootFlagAllowStealing) == 0u);

    // 7. INI serialization and parsing round-trip LootUnminedOreVeins and default missing keys to false.
    const std::string ini_on = nax::build_default_config_ini(opt_in);
    CHECK(ini_on.find("LootUnminedOreVeins=1") != std::string::npos);
    CHECK(nax::parse_config_text(ini_on).loot_unmined_ore_veins);
    CHECK(!nax::parse_config_text("[Categories]\nLootOresAndWood=1\n").loot_unmined_ore_veins);
    return true;
}

bool external_language_packs_parse_utf8_fallback_missing_keys_and_format_placeholders_safely(const char* current_test_name) {
    const nax::LanguagePack en = nax::make_builtin_english_pack();

    // 1. UTF-8 BOM, Portuguese accents, badge sanitization, empty-value fallback, and unknown-key tolerance.
    const std::string pt_ini =
        "\xEF\xBB\xBF"
        "; Portuguese (Brazil) translation\n"
        "[Meta]\n"
        "Name=Portugu\xC3\xAAs (Brasil)\n"
        "Badge=pt-br-extra\n"
        "[Header]\n"
        "HeaderHint=Arrastar | {key}/Esc: fechar | %s%n\n"
        "BagFmt=BOLSA {max}/{used}\n"
        "[AutoLoot]\n"
        "ToggleEnabled=Saque Autom\xC3\xA1tico\n"
        "ToggleDeadBodies=\n"
        "UnknownFutureKey=IgnoredValue\n"
        "[Footer]\n"
        "BtnClose=Fechar\n";

    const nax::LanguagePack pt = nax::parse_language_pack_text("pt-BR", pt_ini, en);
    CHECK(pt.code == "pt-br");
    CHECK(!pt.builtin);
    CHECK(pt.badge == L"PT-BR"); // Clamped to 5 uppercase chars.
    CHECK(pt.name == L"Portugu\u00EAs (Brasil)");
    CHECK(pt.strings.toggle_labels[0] == L"Saque Autom\u00E1tico");
    CHECK(pt.strings.toggle_labels[1] == en.strings.toggle_labels[1]); // Empty value keeps English fallback.
    CHECK(pt.strings.btn_sweep == en.strings.btn_sweep); // Missing key keeps English fallback.
    CHECK(pt.strings.btn_close == L"Fechar");

    // 2. Named placeholder formatter handles reordered placeholders and literal printf characters safely.
    const std::wstring hint = nax::format_ui_template(pt.strings.header_hint, {{L"key", L"Insert"}});
    CHECK(hint == L"Arrastar | Insert/Esc: fechar | %s%n");
    const std::wstring bag = nax::format_ui_template(pt.strings.bag_fmt, {{L"used", L"12"}, {L"max", L"64"}});
    CHECK(bag == L"BOLSA 64/12");

    // 3. Generated English template round-trips every single English string cleanly.
    const std::string tmpl = nax::build_language_template_ini();
    CHECK(tmpl.find("NaxAutoLoot_lang") != std::string::npos);
    CHECK(tmpl.find("ToggleEnabled=Auto-Loot Enabled\n") != std::string::npos);
    CHECK(tmpl.find("BtnClose=Close\n") != std::string::npos);
    const nax::LanguagePack de_base = nax::make_builtin_german_pack();
    const nax::LanguagePack roundtripped = nax::parse_language_pack_text("en", tmpl, de_base);
    CHECK(roundtripped.strings.header_hint == en.strings.header_hint);
    CHECK(roundtripped.strings.toggle_labels[0] == en.strings.toggle_labels[0]);
    CHECK(roundtripped.strings.stats_fmt == en.strings.stats_fmt);
    CHECK(roundtripped.strings.btn_close == en.strings.btn_close);

    // 4. Config preserves valid custom language codes and rejects path-traversal strings.
    const auto cfg_pt = nax::parse_config_text("[General]\nLanguage=pt-BR\n");
    CHECK(cfg_pt.ui_language == nax::UiLanguage::English);
    CHECK(cfg_pt.ui_language_code == "pt-br");
    const std::string pt_serialized = nax::build_default_config_ini(cfg_pt);
    CHECK(pt_serialized.find("Language=pt-br\n") != std::string::npos);
    CHECK(nax::parse_config_text(pt_serialized).ui_language_code == "pt-br");

    const auto cfg_bad = nax::parse_config_text("[General]\nLanguage=../../Windows/System32\n");
    CHECK(cfg_bad.ui_language_code == "en");
    CHECK(cfg_bad.ui_language == nax::UiLanguage::English);
    return true;
}

bool language_catalog_scans_directory_sorts_cycles_and_ignores_invalid_files(const char* current_test_name) {
    wchar_t temp_root[MAX_PATH] = {};
    const DWORD n = GetTempPathW(MAX_PATH, temp_root);
    CHECK(n > 0 && n < MAX_PATH);

    const std::wstring test_dir =
        std::wstring(temp_root) + L"NaxAutoLoot_lang_test_" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(test_dir.c_str(), nullptr);

    const std::wstring pt_path = test_dir + L"\\pt-BR.ini";
    const std::wstring es_path = test_dir + L"\\es.ini";
    const std::wstring tmpl_path = test_dir + L"\\en.ini.template";
    const std::wstring bad_path = test_dir + L"\\bad.extra.ini";
    const std::wstring sub_dir = test_dir + L"\\subdir.ini";
    CreateDirectoryW(sub_dir.c_str(), nullptr);

    auto write_file = [](const std::wstring& p, const std::string& data) {
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    };
    write_file(pt_path, "[Meta]\nName=Portugu\xC3\xAAs\nBadge=PT\n[Footer]\nBtnClose=Fechar\n");
    write_file(es_path, "[Meta]\nName=Espa\xC3\xB1ol\n[Footer]\nBtnClose=Cerrar\n");
    write_file(tmpl_path, "[Footer]\nBtnClose=TemplateShouldBeIgnored\n");
    write_file(bad_path, "[Footer]\nBtnClose=BadNameShouldBeIgnored\n");

    nax::LanguageCatalog catalog;
    CHECK(!catalog.has_external_packs());
    CHECK(catalog.packs().size() == 2u);

    catalog.load_from_directory(test_dir);
    CHECK(catalog.has_external_packs());
    CHECK(catalog.packs().size() == 4u);
    CHECK(catalog.packs()[0].code == "en");
    CHECK(catalog.packs()[1].code == "de");
    CHECK(catalog.packs()[2].code == "es");
    CHECK(catalog.packs()[3].code == "pt-br");
    CHECK(catalog.packs()[3].badge == L"PT");
    CHECK(catalog.resolve("PT-BR").strings.btn_close == L"Fechar");
    CHECK(catalog.resolve("es").strings.btn_close == L"Cerrar");
    CHECK(catalog.resolve("missing").code == "en");

    CHECK(catalog.step_code("en", 1) == "de");
    CHECK(catalog.step_code("de", 1) == "es");
    CHECK(catalog.step_code("es", 1) == "pt-br");
    CHECK(catalog.step_code("pt-br", 1) == "en");

    CHECK(nax::derive_language_dir_from_ini_path(L"E:\\Game\\bin64\\NaxAutoLoot.ini") ==
          L"E:\\Game\\bin64\\NaxAutoLoot_lang");

    DeleteFileW(pt_path.c_str());
    DeleteFileW(es_path.c_str());
    DeleteFileW(tmpl_path.c_str());
    DeleteFileW(bad_path.c_str());
    RemoveDirectoryW(sub_dir.c_str());
    RemoveDirectoryW(test_dir.c_str());
    return true;
}

bool proximity_untaken_quest_guard_protects_only_within_clamped_area_and_drops_outside(const char* current_test_name) {
    // 1. Inside minimum 50m floor around a small-radius (10m) quest anchor -> protected.
    CHECK(nax::is_within_proximity_quest_area(1030.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 10.0f));
    CHECK(nax::is_within_proximity_quest_area(1049.9f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 0.0f));
    // Stepping outside 50m without accepting the quest -> protection drops immediately.
    CHECK(!nax::is_within_proximity_quest_area(1055.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 10.0f));

    // 2. Medium quest radius (90m) is respected up to 90m and drops beyond it.
    CHECK(nax::is_within_proximity_quest_area(1085.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 90.0f));
    CHECK(!nax::is_within_proximity_quest_area(1095.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 90.0f));

    // 3. Huge region-wide trigger volumes (e.g. 1000m) are clamped to 150m so they never act as a global lock.
    CHECK(nax::is_within_proximity_quest_area(1145.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 1000.0f));
    CHECK(!nax::is_within_proximity_quest_area(1160.0f, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 1000.0f));

    // 4. Zeroed or non-finite coordinates fail safe (never match).
    CHECK(!nax::is_within_proximity_quest_area(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 50.0f));
    CHECK(!nax::is_within_proximity_quest_area(1000.0f, 50.0f, 2000.0f, 0.0f, 0.0f, 0.0f, 50.0f));
    const float qnan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!nax::is_within_proximity_quest_area(qnan, 50.0f, 2000.0f, 1000.0f, 50.0f, 2000.0f, 50.0f));
    return true;
}

bool server_timer_handler_vtable_accepts_third_party_slot2_hooks_and_rejects_invalid_pointers(const char* current_test_name) {
    constexpr uintptr_t kModBase = 0x140000000ULL;
    constexpr uint32_t kImgSize = 0x142F3000u;
    constexpr uintptr_t kVtableVa = kModBase + 0x05D01000ULL;
    constexpr uintptr_t kRttiColVa = kModBase + 0x06102000ULL;
    constexpr uintptr_t kVanillaSlot2Va = kModBase + 0x02EE0A30ULL;
    constexpr uintptr_t kThirdPartyAsiSlot2Va = 0x7FF912345678ULL;

    // 1. Vanilla in-module vtable and slot 2 pass for both 0x080E (8 slots) and 0x0804 (3 slots).
    CHECK(nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kVanillaSlot2Va, 8u, kModBase, kImgSize));
    CHECK(nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kVanillaSlot2Va, 3u, kModBase, kImgSize));

    // 2. Third-party ASI hook on vtable[2] (e.g. AbyssFortuneProbe.asi outside CrimsonDesert.exe) still passes.
    CHECK(nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kThirdPartyAsiSlot2Va, 8u, kModBase, kImgSize));
    CHECK(nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kThirdPartyAsiSlot2Va, 3u, kModBase, kImgSize));
    // /GR- in-module vtable with null RTTI locator still passes.
    CHECK(nax::is_valid_server_timer_handler_vtable(kVtableVa, 0ULL, kThirdPartyAsiSlot2Va, 8u, kModBase, kImgSize));
    // Heap-cloned external vtable from a third-party ASI mod passes when slot0 or slot1 still points into game code.
    constexpr uintptr_t kCodeBase = kModBase + 0x1000ULL;
    constexpr uint32_t kCodeSize = 0x057F5000u;
    constexpr uintptr_t kHeapVtableVa = 0x000001A012345000ULL;
    constexpr uintptr_t kInCodeSlot0 = kModBase + 0x02F01230ULL;
    CHECK(nax::is_valid_server_timer_handler_vtable(
        kHeapVtableVa, 0ULL, kThirdPartyAsiSlot2Va, 8u, kModBase, kImgSize, kInCodeSlot0, 0ULL, kCodeBase, kCodeSize));
    // /GR- in-module vtable where vtable[-1] is the adjacent handler's slot2 hooked by AbyssFortuneProbe.asi still passes!
    CHECK(nax::is_valid_server_timer_handler_vtable(
        kVtableVa, kThirdPartyAsiSlot2Va, kThirdPartyAsiSlot2Va, 8u, kModBase, kImgSize, kInCodeSlot0, 0ULL, kCodeBase, kCodeSize));
    // External vtable with neither slot0 nor slot1 in game code is rejected.
    CHECK(!nax::is_valid_server_timer_handler_vtable(
        kHeapVtableVa, 0ULL, kThirdPartyAsiSlot2Va, 8u, kModBase, kImgSize, kThirdPartyAsiSlot2Va, 0ULL, kCodeBase, kCodeSize));

    // 3. Null slot 2, out-of-module vtable (without in-code slot0/1), boundary vtable, or zero slots are rejected.
    CHECK(!nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, 0ULL, 8u, kModBase, kImgSize));
    CHECK(!nax::is_valid_server_timer_handler_vtable(kThirdPartyAsiSlot2Va, kRttiColVa, kVanillaSlot2Va, 8u, kModBase, kImgSize));
    CHECK(!nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kVanillaSlot2Va, 8u, kModBase, kImgSize, kThirdPartyAsiSlot2Va, 0ULL, kCodeBase, kCodeSize));
    CHECK(!nax::is_valid_server_timer_handler_vtable(kModBase, kRttiColVa, kVanillaSlot2Va, 8u, kModBase, kImgSize));
    CHECK(!nax::is_valid_server_timer_handler_vtable(kModBase + kImgSize - 8u, kRttiColVa, kVanillaSlot2Va, 8u, kModBase, kImgSize));
    CHECK(!nax::is_valid_server_timer_handler_vtable(kVtableVa, kRttiColVa, kVanillaSlot2Va, 0u, kModBase, kImgSize));
    return true;
}

bool split_auto_sell_categories_and_camp_donation_guard_isolate_and_round_trip(const char* current_test_name) {
    // 1. Verify Materials, Critters, Fish, and ToolsUtility are now distinct AutoSellCategory buckets.
    CHECK(nax::classify_item_sell_category(0x1F) == nax::AutoSellCategory::Materials);
    CHECK(nax::classify_item_sell_category(0x01) == nax::AutoSellCategory::Critters);
    CHECK(nax::classify_item_sell_category(0x02) == nax::AutoSellCategory::Critters);
    CHECK(nax::classify_item_sell_category(0x1A) == nax::AutoSellCategory::Critters);
    CHECK(nax::classify_item_sell_category(0x10) == nax::AutoSellCategory::Fish);
    CHECK(nax::classify_item_sell_category(0x00) == nax::AutoSellCategory::ToolsUtility);
    CHECK(nax::classify_item_sell_category(0x3A) == nax::AutoSellCategory::ToolsUtility);
    CHECK(nax::classify_item_sell_category(0x11) == nax::AutoSellCategory::ToolsUtility);
    CHECK(nax::classify_item_sell_category(0x39) == nax::AutoSellCategory::ToolsUtility);

    // 2. Verify all 5 Camp Donation currency IDs (2086..2090) are recognized and normal copper/coins are not.
    CHECK(nax::is_camp_donation_currency_idx(nax::kCurrencyCampMoney));
    CHECK(nax::is_camp_donation_currency_idx(nax::kCurrencyCampFood));
    CHECK(nax::is_camp_donation_currency_idx(nax::kCurrencyCampWood));
    CHECK(nax::is_camp_donation_currency_idx(nax::kCurrencyCampStone));
    CHECK(nax::is_camp_donation_currency_idx(nax::kCurrencyCampWeapon));
    CHECK(!nax::is_camp_donation_currency_idx(2075u)); // Money_Copper
    CHECK(!nax::is_camp_donation_currency_idx(2084u)); // GoldBar
    CHECK(!nax::is_camp_donation_currency_idx(0xFFFFu));

    // 3. Independent category sell rules: keep Critters and Fish, sell Crafting Materials and extra Tools.
    nax::AutoLootConfig cfg{};
    cfg.protect_tools_and_utility = false;
    cfg.sell_default_below_rarity = nax::kSellBelowOff;
    cfg.sell_materials_below_rarity = nax::kSellBelowRare;
    cfg.sell_critters_below_rarity = nax::kSellBelowOff;
    cfg.sell_fish_below_rarity = nax::kSellBelowOff;
    cfg.sell_tools_below_rarity = nax::kSellBelowUncommon;

    auto make_item = [](uint16_t slot, uint16_t key, uint8_t type, uint8_t rarity, bool camp) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = key;
        c.count = 1;
        c.item_type = type;
        c.item_rarity = rarity;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.is_camp_donatable = camp;
        c.static_info_resolved = true;
        return c;
    };

    const auto mat = make_item(1, 1338, 0x1F, 0, true);     // Wood (CampWood)
    const auto crit = make_item(2, 1170, 0x02, 0, true);    // Rat (CampFood+CampMoney)
    const auto fish = make_item(3, 1434, 0x10, 0, true);    // Ricefish (CampFood)
    const auto tool = make_item(4, 6425, 0x3A, 0, false);   // Shovel (non-camp)

    CHECK(nax::should_auto_sell_item(mat, cfg));
    CHECK(!nax::should_auto_sell_item(crit, cfg));
    CHECK(!nax::should_auto_sell_item(fish, cfg));
    CHECK(nax::should_auto_sell_item(tool, cfg));

    // 4. ProtectCampDonationItems=1 blocks camp-donatable items while non-camp items still follow category rules.
    cfg.protect_camp_donation_items = true;
    CHECK(!nax::should_auto_sell_item(mat, cfg));
    CHECK(nax::should_auto_sell_item(tool, cfg));

    // 5. Legacy INI upgrade safety: setting only SellMaterialsBelowRarity=0 inherits to Critters/Fish/Tools.
    const auto legacy = nax::parse_config_text("[AutoSell]\nSellMaterialsBelowRarity=0\n");
    CHECK(legacy.sell_materials_below_rarity == nax::kSellBelowOff);
    CHECK(legacy.sell_critters_below_rarity == nax::kSellBelowOff);
    CHECK(legacy.sell_fish_below_rarity == nax::kSellBelowOff);
    CHECK(legacy.sell_tools_below_rarity == nax::kSellBelowOff);

    // 6. Full INI round-trip preserves split category rules and ProtectCampDonationItems.
    const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
    CHECK(rt.protect_camp_donation_items == true);
    CHECK(rt.sell_materials_below_rarity == nax::kSellBelowRare);
    CHECK(rt.sell_critters_below_rarity == nax::kSellBelowOff);
    CHECK(rt.sell_fish_below_rarity == nax::kSellBelowOff);
    CHECK(rt.sell_tools_below_rarity == nax::kSellBelowUncommon);
    return true;
}

bool auto_butcher_birds_and_auto_open_loot_bags_enforce_whitelist_and_safety_guards(const char* current_test_name) {
    // 1. Verify 13-byte NaxServerUseBoxPayload wire contract.
    const auto p = nax::make_server_use_box_payload(7u, 1188u, 675u,
        nax::kServerUseBoxFlagOpenAll | nax::kServerUseBoxFlagIsBird);
    CHECK(sizeof(p) == 13u);
    CHECK(p.magic == nax::kNaxServerUseBoxMagic);
    CHECK(p.slot_no == 7u);
    CHECK(p.item_key == 1188u);
    CHECK(p.item_use_idx == 675u);

    // 2. Verify loot-bag whitelist: accepts Package coin/ammo packs and paired Material cat=192 chests/satchels,
    //    and rejects Dyewaters (single-use), Wood Branches (cat=203), Quest boxes, Fish, Food, and Special boxes.
    CHECK(nax::is_auto_open_loot_bag_item(nax::kItemTypePackage, nax::kItemCategoryConsumables, true, true));
    CHECK(nax::is_auto_open_loot_bag_item(nax::kItemTypePackage, nax::kItemCategoryArrows, true, false));
    CHECK(nax::is_auto_open_loot_bag_item(nax::kItemTypeMaterial, nax::kItemCategoryMaterials, true, true));
    CHECK(!nax::is_auto_open_loot_bag_item(nax::kItemTypeMaterial, nax::kItemCategoryMaterials, true, false)); // Dyewater
    CHECK(!nax::is_auto_open_loot_bag_item(nax::kItemTypeMaterial, 203u, true, true)); // Inventory_Expansion_Sellable
    CHECK(!nax::is_auto_open_loot_bag_item(0x36u, 257u, true, true)); // Special gear/recipe box
    CHECK(!nax::is_auto_open_loot_bag_item(0x2Au, 202u, true, true)); // Quest box
    CHECK(!nax::is_auto_open_loot_bag_item(nax::kItemTypeFish, 197u, true, true)); // Fish

    // 3. Opt-in defaults are OFF.
    nax::AutoLootConfig cfg{};
    CHECK(!cfg.auto_butcher_birds);
    CHECK(!cfg.auto_open_loot_bags);

    nax::UseBoxCandidate bird{};
    bird.slot_no = 3;
    bird.item_key = 1188;
    bird.count = 5;
    bird.item_type = nax::kItemTypeAnimal;
    bird.category_idx = 212;
    bird.static_info_resolved = true;
    bird.is_bird_item = true;
    bird.rb_use_single_idx = 674u;
    bird.rb_use_all_idx = 675u;

    nax::UseBoxCandidate rat = bird;
    rat.slot_no = 4;
    rat.item_key = 1170;
    rat.is_bird_item = false;

    nax::UseBoxCandidate satchel{};
    satchel.slot_no = 5;
    satchel.item_key = 668;
    satchel.count = 3;
    satchel.item_type = nax::kItemTypeMaterial;
    satchel.category_idx = nax::kItemCategoryMaterials;
    satchel.static_info_resolved = true;
    satchel.rb_use_single_idx = 563u;
    satchel.rb_use_all_idx = 564u;

    uint32_t uidx = nax::kInvalidItemUseIdx;
    bool open_all = false;
    CHECK(nax::classify_use_box_candidate(bird, cfg, uidx, open_all) == nax::UseBoxKind::None);
    CHECK(nax::classify_use_box_candidate(satchel, cfg, uidx, open_all) == nax::UseBoxKind::None);

    // 4. Enable both: bird prefers OpenAll (675), single-use-only bird still requests mass open_all on single idx,
    //    rat is skipped, satchel prefers OpenAll (564).
    cfg.auto_butcher_birds = true;
    cfg.auto_open_loot_bags = true;
    CHECK(nax::classify_use_box_candidate(bird, cfg, uidx, open_all) == nax::UseBoxKind::Bird);
    CHECK(uidx == 675u && open_all);
    nax::UseBoxCandidate single_only_bird = bird;
    single_only_bird.rb_use_all_idx = nax::kInvalidItemUseIdx;
    CHECK(nax::classify_use_box_candidate(single_only_bird, cfg, uidx, open_all) == nax::UseBoxKind::Bird);
    CHECK(uidx == 674u && open_all);
    CHECK(nax::classify_use_box_candidate(rat, cfg, uidx, open_all) == nax::UseBoxKind::None);
    CHECK(nax::classify_use_box_candidate(satchel, cfg, uidx, open_all) == nax::UseBoxKind::LootBag);
    CHECK(uidx == 564u && open_all);

    // 5. Locked slots and active-quest-required items are never butchered or opened.
    bird.locked = true;
    CHECK(nax::classify_use_box_candidate(bird, cfg, uidx, open_all) == nax::UseBoxKind::None);
    bird.locked = false;
    bird.needed_by_active_quest = true;
    CHECK(nax::classify_use_box_candidate(bird, cfg, uidx, open_all) == nax::UseBoxKind::None);
    bird.needed_by_active_quest = false;

    // 6. Scheduler deduplication, cooldown, and backoff work cleanly.
    nax::UseBoxScheduler sched;
    const auto batch1 = sched.select_uses({bird, rat, satchel}, cfg, 10000ULL, 4u, 2000u);
    CHECK(batch1.size() == 2u);
    CHECK(batch1[0].kind == nax::UseBoxKind::Bird && batch1[1].kind == nax::UseBoxKind::LootBag);
    sched.record_dispatched(bird.slot_no, bird.item_key, 10000ULL);
    sched.record_backoff(satchel.slot_no, satchel.item_key, 10000ULL, 30000u);
    const auto batch2 = sched.select_uses({bird, satchel}, cfg, 11000ULL, 4u, 2000u);
    CHECK(batch2.empty());
    const auto batch3 = sched.select_uses({bird, satchel}, cfg, 12500ULL, 4u, 2000u);
    CHECK(batch3.size() == 1u && batch3[0].item_key == bird.item_key);

    // 7. INI round-trip preserves AutoButcherBirds and AutoOpenLootBags.
    const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
    CHECK(rt.auto_butcher_birds == true);
    CHECK(rt.auto_open_loot_bags == true);
    return true;
}

bool gold_bars_and_unopened_loot_bags_are_never_auto_sold(const char* current_test_name) {
    // 1. Category_GoldBar (338: GoldBar 2084, GoldBar_Fake 2085, Item_Natural_Pearl 7792) under eItemType::Material (0x1F)
    //    must always classify as Protected on both client and server regardless of SellMaterialsBelowRarity / SellDefaultBelowRarity.
    CHECK(nax::classify_item_sell_category(nax::kItemTypeMaterial, nax::kItemCategoryGoldBar) == nax::AutoSellCategory::Protected);
    CHECK(!nax::is_server_sell_category_allowed(nax::kItemTypeMaterial, nax::kItemCategoryGoldBar, false, true, true));

    nax::AutoLootConfig cfg{};
    cfg.sell_default_below_rarity = nax::kSellBelowAll;
    cfg.sell_materials_below_rarity = nax::kSellBelowAll;
    cfg.protect_camp_donation_items = false;

    nax::SellCandidate gold_bar{};
    gold_bar.slot_no = 1;
    gold_bar.item_key = 2084;
    gold_bar.count = 2;
    gold_bar.item_type = nax::kItemTypeMaterial;
    gold_bar.category_idx = nax::kItemCategoryGoldBar;
    gold_bar.item_rarity = 0;
    gold_bar.unsellable = false;
    gold_bar.has_sell_currency = true;
    gold_bar.static_info_resolved = true;
    CHECK(!nax::should_auto_sell_item(gold_bar, cfg));

    // 2. Unopened lootable satchels/chests (e.g. Collection_Prop_Chest_0001 under Material cat=192)
    //    must not be auto-sold while AutoOpenLootBags=1 so Auto-Sell never races Auto-Open.
    nax::SellCandidate satchel = gold_bar;
    satchel.slot_no = 2;
    satchel.item_key = 672;
    satchel.category_idx = nax::kItemCategoryMaterials;
    satchel.is_auto_open_loot_bag = true;
    cfg.auto_open_loot_bags = true;
    CHECK(!nax::should_auto_sell_item(satchel, cfg));
    cfg.auto_open_loot_bags = false;
    CHECK(nax::should_auto_sell_item(satchel, cfg));
    return true;
}

bool per_category_camp_donation_routing_overrides_camp_guard_and_round_trips(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.sell_default_below_rarity = nax::kSellBelowLegendary;
    cfg.protect_camp_donation_items = true;
    cfg.donate_materials_to_camp = true;
    cfg.donate_critters_to_camp = true;
    cfg.donate_fish_to_camp = false;

    CHECK(nax::should_donate_category_to_camp(nax::AutoSellCategory::Materials, cfg));
    CHECK(nax::should_donate_category_to_camp(nax::AutoSellCategory::Critters, cfg));
    CHECK(!nax::should_donate_category_to_camp(nax::AutoSellCategory::Fish, cfg));
    CHECK(!nax::should_donate_category_to_camp(nax::AutoSellCategory::Protected, cfg));

    auto make_item = [](uint16_t slot, uint16_t key, uint8_t type, bool camp) {
        nax::SellCandidate c{};
        c.slot_no = slot;
        c.item_key = key;
        c.count = 5;
        c.item_type = type;
        c.item_rarity = 0;
        c.unsellable = false;
        c.has_sell_currency = true;
        c.is_camp_donatable = camp;
        c.static_info_resolved = true;
        return c;
    };

    const auto wood = make_item(1, 1338, 0x1F, true);        // Materials -> CAMP (bypasses ProtectCampDonationItems)
    const auto non_camp_mat = make_item(2, 1300, 0x1F, false); // Materials without camp currency -> falls back to Silver
    const auto fish = make_item(3, 1434, 0x10, true);        // Fish -> SELL, blocked by ProtectCampDonationItems=1

    nax::SellScheduler sched;
    const auto planned = sched.select_sells({wood, non_camp_mat, fish}, cfg, 10000ULL, 2000u);
    CHECK(planned.size() == 2u);
    CHECK(planned[0].item_key == 1338 && planned[0].donate_to_camp);
    CHECK(planned[1].item_key == 1300 && !planned[1].donate_to_camp);

    // INI round-trip preserves all 8 per-category camp donation flags.
    cfg.donate_equipment_to_camp = true;
    cfg.donate_edibles_to_camp = true;
    cfg.donate_tools_to_camp = true;
    cfg.donate_sockets_to_camp = true;
    cfg.donate_junk_to_camp = true;
    const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
    CHECK(rt.donate_equipment_to_camp);
    CHECK(rt.donate_edibles_to_camp);
    CHECK(rt.donate_materials_to_camp);
    CHECK(rt.donate_critters_to_camp);
    CHECK(!rt.donate_fish_to_camp);
    CHECK(rt.donate_tools_to_camp);
    CHECK(rt.donate_sockets_to_camp);
    CHECK(rt.donate_junk_to_camp);
    return true;
}

bool dropped_items_only_mode_loots_corpses_and_dynamic_drops_while_skipping_static_camp_and_world_items(const char* current_test_name) {
    constexpr uint32_t kSelfKey = 0xA0100001u;
    constexpr uint32_t kDeadEnemyKey = 0xB01013FEu;

    // 1. Dynamic drop classification helper matches only verified enemy/broken-object pouches (8916, 8948),
    //    dropped Silver (8924), and strict drop prefabs — rejecting static world arrows (8942), table coins, and camp props.
    CHECK(nax::is_dropped_gimmick_prefab_or_key("", 8916u));
    CHECK(nax::is_dropped_gimmick_prefab_or_key("", 8924u));
    CHECK(nax::is_dropped_gimmick_prefab_or_key("", 8948u));
    CHECK(!nax::is_dropped_gimmick_prefab_or_key("", 8942u));
    CHECK(nax::is_dropped_gimmick_prefab_or_key("/object/cd_gimmick/loot_drop_pouch_01.prefab", 1234u));
    CHECK(!nax::is_dropped_gimmick_prefab_or_key("/object/cd_gimmick/camp/table_coin_stack.prefab", 1234u));
    CHECK(!nax::is_dropped_gimmick_prefab_or_key("/object/cd_gimmick/00_common/collect/mine/gimmick_mine_iron_place_01.prefab", 1234u));
    CHECK(!nax::is_dropped_gimmick_prefab_or_key("/object/cd_gimmick/camp/camp_table_apple.prefab", 4541u));

    // Detached drop with dead enemy or destroyed crate holder (holder_is_intact=false) -> dropped.
    CHECK(nax::is_dropped_ground_item(kDeadEnemyKey, 0u, kSelfKey, false, false, false));
    // Verified drop pouch / Silver drop with holder=0 -> dropped.
    CHECK(nax::is_dropped_ground_item(0u, 0u, kSelfKey, false, false, true));
    // Item attached to an intact world prop (hanged wanted poster on board, carrots in basket, pansy in bucket, sword on rack) -> NOT dropped.
    CHECK(!nax::is_dropped_ground_item(0xB0102000u, 0u, kSelfKey, true, false, false));
    CHECK(!nax::is_dropped_ground_item(0xB0102000u, 0u, kSelfKey, true, false, true));
    // Still parented in hierarchy -> NOT dropped.
    CHECK(!nax::is_dropped_ground_item(kDeadEnemyKey, kDeadEnemyKey, kSelfKey, false, false, false));
    // Static camp furniture or loose static world item (holder=0, non-drop-pouch) -> NOT dropped.
    CHECK(!nax::is_dropped_ground_item(0u, 0u, kSelfKey, false, true, false));
    CHECK(!nax::is_dropped_ground_item(0u, 0u, kSelfKey, false, false, false));
    CHECK(!nax::is_dropped_ground_item(kDeadEnemyKey, 0u, kSelfKey, false, true, true));

    // 2. classify_candidate behavior when LootDroppedItemsOnly=1.
    nax::AutoLootConfig cfg{};
    cfg.loot_dropped_items_only = true;
    cfg.loot_dead_bodies = true;
    cfg.loot_ground_items = true;
    cfg.loot_furniture = true;
    cfg.loot_herbs = true;
    cfg.loot_ores_and_wood = true;
    cfg.loot_unmined_ore_veins = true;
    cfg.loot_gatherables = true;
    cfg.loot_critters = true;
    cfg.loot_birds = true;
    cfg.loot_fish = true;

    // Dead enemy corpse -> still looted.
    nax::LootCandidate corpse{};
    corpse.actor_key = kDeadEnemyKey;
    corpse.actor_type = 3;
    corpse.has_unlooted_dead_drops = true;
    CHECK(nax::classify_candidate(corpse, cfg, 25.0f) == nax::LootActionKind::DeadBody);

    // Enemy/broken-object dropped ground item -> looted.
    nax::LootCandidate drop_pouch{};
    drop_pouch.actor_key = 0xB01014AAu;
    drop_pouch.actor_type = 7;
    drop_pouch.gimmick_active = true;
    drop_pouch.has_direct_item = true;
    drop_pouch.has_pickup_interaction = true;
    drop_pouch.steal_check_completed = true;
    drop_pouch.is_dropped_item = true;
    CHECK(nax::classify_candidate(drop_pouch, cfg, 25.0f) == nax::LootActionKind::GroundItem);

    // Static world-placed ground item (camp apple/potion, is_dropped_item=false) -> skipped.
    nax::LootCandidate static_ground = drop_pouch;
    static_ground.is_dropped_item = false;
    CHECK(nax::classify_candidate(static_ground, cfg, 25.0f) == nax::LootActionKind::None);

    // Static camp furniture -> skipped.
    nax::LootCandidate camp_furn = drop_pouch;
    camp_furn.is_furniture_item = true;
    camp_furn.is_dropped_item = false;
    CHECK(nax::classify_candidate(camp_furn, cfg, 25.0f) == nax::LootActionKind::None);

    // Wild herb gatherable -> skipped.
    nax::LootCandidate herb{};
    herb.actor_key = 0xB01014CAu;
    herb.actor_type = 7;
    herb.gimmick_active = true;
    herb.has_gather_drops = true;
    herb.has_pickup_interaction = true;
    herb.steal_check_completed = true;
    herb.gather_sub_kind = nax::GatherableSubKind::Herb;
    herb.has_known_gather_sub_kind = true;
    CHECK(nax::classify_candidate(herb, cfg, 25.0f) == nax::LootActionKind::None);

    // Detached gatherable wood drop from a felled tree (is_dropped_item=true, pickup=1, OreOrWood) -> looted.
    nax::LootCandidate felled_wood = herb;
    felled_wood.actor_key = 0xB01006ADu;
    felled_wood.gather_sub_kind = nax::GatherableSubKind::OreOrWood;
    felled_wood.is_dropped_item = true;
    CHECK(nax::classify_candidate(felled_wood, cfg, 25.0f) == nax::LootActionKind::Gatherable);
    // Respects LootOresAndWood=0 even when is_dropped_item=true.
    cfg.loot_ores_and_wood = false;
    CHECK(nax::classify_candidate(felled_wood, cfg, 25.0f) == nax::LootActionKind::None);
    cfg.loot_ores_and_wood = true;
    // Detached gatherable furniture is still skipped under LootDroppedItemsOnly=1.
    nax::LootCandidate dropped_furn_gather = felled_wood;
    dropped_furn_gather.gather_sub_kind = nax::GatherableSubKind::Furniture;
    CHECK(nax::classify_candidate(dropped_furn_gather, cfg, 25.0f) == nax::LootActionKind::None);

    // Unmined ore vein -> skipped.
    nax::LootCandidate vein{};
    vein.actor_key = 0xB01014CBu;
    vein.actor_type = 7;
    vein.gimmick_active = true;
    vein.has_gather_drops = true;
    vein.has_pickup_interaction = false;
    vein.steal_check_completed = true;
    vein.is_unmined_ore_vein = true;
    CHECK(nax::classify_candidate(vein, cfg, 25.0f) == nax::LootActionKind::None);

    // Live critter -> skipped.
    nax::LootCandidate critter{};
    critter.actor_key = 0xB01014CCu;
    critter.actor_type = 6;
    critter.has_catchable_critter = true;
    critter.has_known_critter_type = true;
    critter.has_known_bird_type = true;
    CHECK(nax::classify_candidate(critter, cfg, 25.0f) == nax::LootActionKind::None);

    // 3. Config serialization/parsing round-trip.
    const std::string ini = nax::build_default_config_ini(cfg);
    CHECK(ini.find("LootDroppedItemsOnly=1") != std::string::npos);
    const nax::AutoLootConfig rt = nax::parse_config_text(ini);
    CHECK(rt.loot_dropped_items_only);
    return true;
}

bool caught_critter_never_recaught_while_continuously_alive_and_resets_after_absence(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    cfg.loot_critters = true;
    cfg.loot_birds = true;
    cfg.actor_cooldown_ms = 1500;

    nax::LootCandidate bird{};
    bird.actor_key = 0xB010AA01u;
    bird.actor_type = 6;
    bird.gimmick_key = 1188;
    bird.distance_units = 8.0f;
    bird.has_catchable_critter = true;
    bird.has_known_critter_type = true;
    bird.is_bird_critter = true;
    bird.has_known_bird_type = true;

    nax::LootScheduler sched;
    const auto first = sched.select_actions({bird}, cfg, 25.0f, 10000ULL);
    CHECK(first.size() == 1u && first[0].kind == nax::LootActionKind::Critter);
    sched.record_dispatched(bird.actor_key, 10000ULL);
    sched.record_critter_caught(bird.actor_key, 10000ULL);

    // Even long after actor_cooldown_ms (1.5s) expires, the same bird staying continuously alive
    // in proximity must never be re-caught.
    CHECK(sched.select_actions({bird}, cfg, 25.0f, 12000ULL).empty());
    CHECK(sched.select_actions({bird}, cfg, 25.0f, 20000ULL).empty());
    CHECK(sched.select_actions({bird}, cfg, 25.0f, 35000ULL).empty());
    sched.prune_expired(40000ULL, cfg.actor_cooldown_ms);
    CHECK(sched.select_actions({bird}, cfg, 25.0f, 45000ULL).empty());

    // After the critter is absent/hidden for longer than the 15s respawn grace window,
    // a genuine respawn is catchable again.
    CHECK(sched.select_actions({}, cfg, 25.0f, 61000ULL).empty());
    const auto respawned = sched.select_actions({bird}, cfg, 25.0f, 62000ULL);
    CHECK(respawned.size() == 1u && respawned[0].actor_key == bird.actor_key);
    return true;
}

bool housing_items_classify_independently_default_keep_all_and_support_sell_or_camp_donate(const char* current_test_name) {
    // Housing/furniture items (510 is_housing_only items in live ItemStaticInfo) are stored under
    // eItemType::Material (0x1F) with unsellable == 0, so they must classify as Housing rather than Materials.
    CHECK(nax::classify_item_sell_category(nax::kItemTypeMaterial, 203u, true) == nax::AutoSellCategory::Housing);
    CHECK(nax::classify_item_sell_category(nax::kItemTypeMaterial, 192u, true) == nax::AutoSellCategory::Housing);
    // GoldBar (338) still takes priority as Protected even if is_furniture were ever set.
    CHECK(nax::classify_item_sell_category(nax::kItemTypeMaterial, nax::kItemCategoryGoldBar, true) == nax::AutoSellCategory::Protected);

    nax::AutoLootConfig cfg{};
    cfg.auto_sell_enabled = true;
    cfg.sell_default_below_rarity = nax::kSellBelowLegendary;
    cfg.sell_materials_below_rarity = nax::kSellBelowLegendary;
    CHECK(cfg.sell_housing_below_rarity == nax::kSellBelowOff);
    CHECK(!cfg.donate_housing_to_camp);

    nax::SellCandidate chair{};
    chair.slot_no = 12;
    chair.item_key = 5500;
    chair.count = 1;
    chair.item_type = nax::kItemTypeMaterial;
    chair.category_idx = 203u;
    chair.item_rarity = 0;
    chair.has_sell_currency = true;
    chair.is_camp_donatable = true;
    chair.is_furniture = true;
    chair.static_info_resolved = true;

    // Default Keep All protects housing items even when Default and Materials sell < Legendary.
    CHECK(!nax::should_auto_sell_item(chair, cfg));

    // Enabling Housing sell rule allows selling or donating to Camp independently.
    cfg.sell_housing_below_rarity = nax::kSellBelowRare;
    CHECK(nax::should_auto_sell_item(chair, cfg));
    cfg.protect_camp_donation_items = true;
    CHECK(!nax::should_auto_sell_item(chair, cfg));
    cfg.donate_housing_to_camp = true;
    CHECK(nax::should_auto_sell_item(chair, cfg));

    nax::SellScheduler sched;
    const auto planned = sched.select_sells({chair}, cfg, 10000ULL);
    CHECK(planned.size() == 1u);
    CHECK(planned[0].category == nax::AutoSellCategory::Housing);
    CHECK(planned[0].donate_to_camp);

    const auto rt = nax::parse_config_text(nax::build_default_config_ini(cfg));
    CHECK(rt.sell_housing_below_rarity == nax::kSellBelowRare);
    CHECK(rt.donate_housing_to_camp);
    return true;
}

bool romance_gift_protection_blocks_auto_sell_and_camp_donate_and_round_trips(const char* current_test_name) {
    nax::AutoLootConfig cfg{};
    CHECK(cfg.protect_romance_gift_items); // Default ON so Witch/love-interest gifts are never accidentally sold.

    cfg.auto_sell_enabled = true;
    cfg.sell_default_below_rarity = nax::kSellBelowAll;
    cfg.donate_materials_to_camp = true;

    nax::SellCandidate gift{};
    gift.slot_no = 7;
    gift.item_key = 4321;
    gift.count = 3;
    gift.item_type = nax::kItemTypeMaterial;
    gift.category_idx = nax::kItemCategoryMaterials;
    gift.item_rarity = 0;
    gift.has_sell_currency = true;
    gift.is_camp_donatable = true;
    gift.is_romance_gift = true;
    gift.static_info_resolved = true;

    // Protected from BOTH Silver auto-sell and Camp auto-donate while ProtectRomanceGiftItems=1.
    CHECK(!nax::should_auto_sell_item(gift, cfg));

    // Disabling ProtectRomanceGiftItems allows selling/donating normally.
    cfg.protect_romance_gift_items = false;
    CHECK(nax::should_auto_sell_item(gift, cfg));

    // Round-trip through INI serialization/parsing.
    const std::string ini = nax::build_default_config_ini(cfg);
    CHECK(ini.find("ProtectRomanceGiftItems=0") != std::string::npos);
    const auto parsed = nax::parse_config_text(ini);
    CHECK(!parsed.protect_romance_gift_items);

    const auto parsed_on = nax::parse_config_text("[AutoSell]\nProtectRomanceGiftItems=1\n");
    CHECK(parsed_on.protect_romance_gift_items);
    return true;
}

bool love_interest_gift_guide_sorts_deduplicates_and_localizes_cleanly(const char* current_test_name) {
    std::vector<nax::NearbyLoveInterestGift> gifts = {
        {101u, 0xFFFFu, false, 10, 50, 1, "LowAff"},
        {102u, 0xFFFFu, false, 100, 20, 2, "BestAff"},
        {101u, 0xFFFFu, false, 80, 10, 1, "HigherAffSameItem"},
        {0xFFFFu, 0xFFFFu, false, 999, 999, 0, "InvalidDirect"},
        {0xFFFFu, 7u, true, 6, 20, 3, "Any FlowerPot (42)"},
        {0xFFFFu, 7u, true, 4, 10, 3, "DupGroupLower"},
        {0xFFFFu, 0xFFFFu, true, 500, 500, 0, "InvalidGroup"},
        {103u, 0xFFFFu, false, 0, 60, 0, "FriendlyOnly"},
    };
    nax::sort_and_dedup_love_interest_gifts(gifts, 4u);
    CHECK(gifts.size() == 4u);
    CHECK(!gifts[0].is_group && gifts[0].item_idx == 102u && gifts[0].reward_affinity == 100);
    CHECK(!gifts[1].is_group && gifts[1].item_idx == 101u && gifts[1].reward_affinity == 80);
    CHECK(gifts[2].is_group && gifts[2].group_idx == 7u && gifts[2].reward_affinity == 6);
    CHECK(!gifts[3].is_group && gifts[3].item_idx == 103u && gifts[3].reward_friendly == 60);

    CHECK(nax::format_gift_group_label("ItemGroup_Friendly_Flower_Pot", 42u) == "Any Flower Pot (42)");
    CHECK(nax::format_gift_group_label("", 12u) == "Any Gift Group (12)");

    const auto en = nax::make_builtin_english_pack();
    const auto de = nax::make_builtin_german_pack();
    CHECK(!en.strings.tab_gifts.empty());
    CHECK(!de.strings.tab_gifts.empty());
    CHECK(!en.strings.sell_protect_romance_gifts.empty());
    CHECK(!de.strings.sell_protect_romance_gifts.empty());
    const std::string tmpl = nax::build_language_template_ini();
    CHECK(tmpl.find("SellProtectRomanceGifts=") != std::string::npos);
    CHECK(tmpl.find("[Gifts]") != std::string::npos);
    CHECK(tmpl.find("GiftsBannerNearFmt=") != std::string::npos);
    return true;
}

bool auto_read_documents_filters_batches_retries_and_round_trips(const char* current_test_name) {
    // 1. Default config has AutoReadDocuments=0 and round-trips cleanly.
    nax::AutoLootConfig def{};
    CHECK(!def.auto_read_documents);
    const std::string def_ini = nax::build_default_config_ini(def);
    CHECK(def_ini.find("AutoReadDocuments=0") != std::string::npos);
    CHECK(!nax::parse_config_text(def_ini).auto_read_documents);

    nax::AutoLootConfig on{};
    on.auto_read_documents = true;
    on.sell_learned_papers = true;
    const auto rt = nax::parse_config_text(nax::build_default_config_ini(on));
    CHECK(rt.auto_read_documents);
    CHECK(rt.sell_learned_papers);

    // 2. Non-readable items, empty knowledge lists, and disabled config are rejected.
    nax::ReadDocCandidate book{};
    book.slot_no = 5;
    book.item_key = 500;
    book.count = 1;
    book.item_type = nax::kItemTypeBook;
    book.category_idx = nax::kItemCategoryDocument;
    book.unlearned_knowledge_idxs = {101u, 102u};
    CHECK(!nax::should_auto_read_document(book, def));
    CHECK(nax::should_auto_read_document(book, on));

    nax::ReadDocCandidate sword = book;
    sword.item_type = 0x10u; // Weapon
    sword.category_idx = 10u;
    CHECK(!nax::should_auto_read_document(sword, on));

    nax::ReadDocCandidate empty_poster = book;
    empty_poster.item_type = nax::kItemTypeQuestPaper;
    empty_poster.unlearned_knowledge_idxs.clear();
    CHECK(!nax::should_auto_read_document(empty_poster, on));

    nax::ReadDocCandidate recipe = book;
    recipe.slot_no = 6;
    recipe.item_key = 501;
    recipe.item_type = nax::kItemTypeRecipe;
    recipe.unlearned_knowledge_idxs = {102u, 103u}; // 102 overlaps with book -> must deduplicate

    // 3. Scheduler batches unique unlearned knowledge indices, respects retry cadence,
    // steps through verified eKnowledgeFromType fallbacks, confirms learned entries, and stops after exhaustion.
    nax::ReadDocScheduler sched;
    const std::vector<nax::ReadDocCandidate> docs{book, sword, empty_poster, recipe};

    auto b0 = sched.select_batches(docs, on, 10000ULL, 8u, 1500u);
    CHECK(b0.size() == 1u);
    CHECK(b0[0].from_type == nax::kKnowledgeLearnFromTypes[0]);
    CHECK(b0[0].knowledge_idxs.size() == 3u);
    CHECK(b0[0].knowledge_idxs[0] == 101u);
    CHECK(b0[0].knowledge_idxs[1] == 102u);
    CHECK(b0[0].knowledge_idxs[2] == 103u);
    sched.record_dispatched(b0[0], 10000ULL);

    // Within min_retry_ms (1500ms): nothing re-dispatched.
    CHECK(sched.select_batches(docs, on, 11000ULL, 8u, 1500u).empty());

    // Unread item leaving inventory while still level 0 must NOT be counted as confirmed learned.
    const uint32_t false_confirmed = sched.reconcile_confirmed_if([](uint16_t) { return false; });
    CHECK(false_confirmed == 0u);

    // Simulate 101 and 102 verified learned (level >= 1) on server; 103 still unlearned.
    const uint32_t confirmed = sched.reconcile_confirmed_if([](uint16_t kn) { return kn == 101u || kn == 102u; });
    CHECK(confirmed == 2u);

    // After min_retry_ms, only 103 is retried using the next verified from_type.
    nax::ReadDocCandidate remaining = recipe;
    remaining.unlearned_knowledge_idxs = {103u};
    uint64_t t = 12000ULL;
    for (size_t step = 1; step < nax::kKnowledgeLearnFromTypeCount; ++step) {
        auto bn = sched.select_batches({remaining}, on, t, 8u, 1500u);
        CHECK(bn.size() == 1u);
        CHECK(bn[0].from_type == nax::kKnowledgeLearnFromTypes[step]);
        CHECK(bn[0].knowledge_idxs.size() == 1u && bn[0].knowledge_idxs[0] == 103u);
        sched.record_dispatched(bn[0], t);
        t += 2000ULL;
    }

    // After all fallback from_types are exhausted, 103 is never spammed again until clear().
    CHECK(sched.select_batches({remaining}, on, t + 10000ULL, 8u, 1500u).empty());
    sched.clear();
    auto after_clear = sched.select_batches({remaining}, on, t + 10000ULL, 8u, 1500u);
    CHECK(after_clear.size() == 1u && after_clear[0].from_type == nax::kKnowledgeLearnFromTypes[0]);

    // 4. Localization template includes SellAutoReadDocuments.
    const auto en = nax::make_builtin_english_pack();
    const auto de = nax::make_builtin_german_pack();
    CHECK(!en.strings.sell_auto_read_documents.empty());
    CHECK(!de.strings.sell_auto_read_documents.empty());
    const std::string tmpl = nax::build_language_template_ini();
    CHECK(tmpl.find("SellAutoReadDocuments=") != std::string::npos);

    // 5. Key Items bag (bag_type == 4) only sells verified-learned non-active-quest readables when SellLearnedPapers=1.
    nax::AutoLootConfig sell_cfg{};
    sell_cfg.auto_sell_enabled = true;
    sell_cfg.sell_learned_papers = true;
    sell_cfg.protect_active_quest_items = true;
    sell_cfg.protect_romance_gift_items = true;
    sell_cfg.protect_tools_and_utility = true;
    sell_cfg.sell_default_below_rarity = nax::kSellBelowLegendary;

    nax::SellCandidate key_book{};
    key_book.bag_type = nax::kSellBagTypeKeyItems;
    key_book.slot_no = 47;
    key_book.item_key = 439;
    key_book.count = 1;
    key_book.item_type = nax::kItemTypeQuestBook;
    key_book.category_idx = nax::kItemCategoryDocument;
    key_book.static_info_resolved = true;
    key_book.has_sell_currency = true;
    key_book.knowledge_learned = false;
    CHECK(!nax::should_auto_sell_item(key_book, sell_cfg)); // unread: never sell
    key_book.knowledge_learned = true;
    CHECK(nax::should_auto_sell_item(key_book, sell_cfg)); // learned: sellable!
    key_book.needed_by_active_quest = true;
    CHECK(!nax::should_auto_sell_item(key_book, sell_cfg)); // active quest: protected!

    nax::SellCandidate key_non_doc = key_book;
    key_non_doc.needed_by_active_quest = false;
    key_non_doc.item_type = 0x2Cu; // QuestKey
    CHECK(!nax::should_auto_sell_item(key_non_doc, sell_cfg)); // non-readable key item: never sell

    // 6. Duplicate reusable tools (e.g. Equip_Shovel 6425) sell extras even when flagged as a romance gift, keeping 1 copy.
    nax::SellCandidate s1{};
    s1.slot_no = 37;
    s1.item_key = 6425;
    s1.count = 1;
    s1.item_type = 0x3Au;
    s1.category_idx = 87;
    s1.static_info_resolved = true;
    s1.has_sell_currency = true;
    s1.is_romance_gift = true;
    nax::SellCandidate s2 = s1;
    s2.slot_no = 60;
    std::vector<nax::SellCandidate> shovels{s1, s2};
    nax::mark_duplicate_tools_sellable(shovels);
    CHECK(!nax::should_auto_sell_item(shovels[0], sell_cfg)); // keeper copy protected
    CHECK(nax::should_auto_sell_item(shovels[1], sell_cfg));  // duplicate copy sellable

    // 7. Stackable romance gifts (e.g. Feather 1354) stay protected up to 100 and sell overflow above 100.
    nax::SellCandidate feather{};
    feather.slot_no = 23;
    feather.item_key = 1354;
    feather.count = 100;
    feather.item_type = nax::kItemTypeMaterial;
    feather.category_idx = nax::kItemCategoryOresAndWood;
    feather.static_info_resolved = true;
    feather.has_sell_currency = true;
    feather.is_romance_gift = true;
    CHECK(!nax::should_auto_sell_item(feather, sell_cfg)); // <= 100: protected
    feather.count = 567;
    CHECK(nax::should_auto_sell_item(feather, sell_cfg));  // > 100: overflow (467) sellable
    return true;
}

bool detached_fired_ammo_arrows_lootable_from_living_archers_and_self_while_equipped_quiver_blocked(const char* current_test_name) {
    constexpr uint32_t kSelf = 0xA0100001u;
    constexpr uint32_t kArcher = 0xB02020DCu;
    constexpr uint32_t kArrow = 0xB020237Eu;

    // 1. Detached enemy-fired arrow (gKey=8928, iKey=1, eItemType=0x00) with living archer in holder (+0x2B8):
    //    allowed on client, server, and Dropped Items Only mode.
    CHECK(!nax::is_gimmick_attached_to_actor(kArcher, 0u, 0u, kArrow, kSelf, true));
    CHECK(!nax::is_server_gimmick_attached_to_actor(kArcher, 0u, 0u, kSelf, true));
    CHECK(nax::is_dropped_ground_item(kArcher, 0u, kSelf, true, false, false, true));

    // 2. Detached player-fired arrow (holder == self, hierP == 0, hierR == arrow):
    //    allowed on client, server, and Dropped Items Only mode.
    CHECK(!nax::is_gimmick_attached_to_actor(kSelf, 0u, 0u, kArrow, kSelf, true));
    CHECK(!nax::is_server_gimmick_attached_to_actor(kSelf, 0u, 0u, kSelf, true));
    CHECK(nax::is_dropped_ground_item(kSelf, 0u, kSelf, true, false, false, true));

    // 3. Player-equipped quiver or held arrow (hierP == self, hierR == self, or server_attach != 0):
    //    always blocked even when is_ammo_direct_item == true.
    CHECK(nax::is_gimmick_attached_to_actor(kSelf, 0u, kSelf, kSelf, kSelf, true));
    CHECK(nax::is_gimmick_attached_to_actor(kSelf, 0u, 0u, kSelf, kSelf, true));
    CHECK(nax::is_server_gimmick_attached_to_actor(kSelf, 0u, kSelf, kSelf, true));
    CHECK(nax::is_server_gimmick_attached_to_actor(kSelf, 1u, 0u, kSelf, true));

    // 4. Non-ammo player-equipped weapon/shield/lantern (holder == self, is_ammo_direct_item == false):
    //    still blocked on both client and server.
    CHECK(nax::is_gimmick_attached_to_actor(kSelf, 0u, 0u, kArrow, kSelf, false));
    CHECK(nax::is_server_gimmick_attached_to_actor(kSelf, 0u, 0u, kSelf, false));

    // 5. Static camp arrow (holder == 0) remains skipped under Dropped Items Only mode.
    CHECK(!nax::is_dropped_ground_item(0u, 0u, kSelf, false, false, false, true));
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--write-default-ini") == 0) {
        std::ofstream ofs(argv[2], std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            std::fprintf(stderr, "Failed to open output INI path: %s\n", argv[2]);
            return 1;
        }
        const std::string text = nax::build_default_config_ini(nax::AutoLootConfig{});
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        return ofs.good() ? 0 : 1;
    }
    if (argc == 3 && std::strcmp(argv[1], "--write-lang-template") == 0) {
        std::ofstream ofs(argv[2], std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            std::fprintf(stderr, "Failed to open output language template path: %s\n", argv[2]);
            return 1;
        }
        const std::string text = nax::build_language_template_ini();
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
        return ofs.good() ? 0 : 1;
    }

    run_test("aob_pattern_matches_unique_sequence_with_wildcards", aob_pattern_matches_unique_sequence_with_wildcards);
    run_test("aob_pattern_rejects_ambiguous_multiple_hits", aob_pattern_rejects_ambiguous_multiple_hits);
    run_test("aob_parser_rejects_malformed_hex_and_all_wildcards", aob_parser_rejects_malformed_hex_and_all_wildcards);
    run_test("aob_readable_scanner_skips_noaccess_pages_and_finds_unique_hit", aob_readable_scanner_skips_noaccess_pages_and_finds_unique_hit);
    run_test("pe_section_finder_validates_loaded_self_and_rejects_invalid_headers", pe_section_finder_validates_loaded_self_and_rejects_invalid_headers);
    run_test("rip_relative_resolver_handles_positive_negative_and_null", rip_relative_resolver_handles_positive_negative_and_null);
    run_test("config_parser_clamps_out_of_range_and_rejects_negative_and_overflow_u32", config_parser_clamps_out_of_range_and_rejects_negative_and_overflow_u32);
    run_test("config_serializer_round_trips_custom_hotkeys_and_ignores_process_locale", config_serializer_round_trips_custom_hotkeys_and_ignores_process_locale);
    run_test("reload_config_file_preserves_existing_config_when_missing_or_empty", reload_config_file_preserves_existing_config_when_missing_or_empty);
    run_test("stealable_or_unverified_gimmick_skipped_by_default_and_allowed_when_opted_in", stealable_or_unverified_gimmick_skipped_by_default_and_allowed_when_opted_in);
    run_test("catchable_insects_and_butterflies_are_scheduled_and_respect_config", catchable_insects_and_butterflies_are_scheduled_and_respect_config);
    run_test("self_actor_living_npcs_and_inactive_gimmicks_are_never_looted", self_actor_living_npcs_and_inactive_gimmicks_are_never_looted);
    run_test("scheduler_enforces_range_dedup_cooldown_nonmonotonic_time_and_per_tick_cap", scheduler_enforces_range_dedup_cooldown_nonmonotonic_time_and_per_tick_cap);
    run_test("pickup_timer_payload_matches_verified_13_byte_wire_layout", pickup_timer_payload_matches_verified_13_byte_wire_layout);
    run_test("server_loot_payload_and_failure_backoff_behave_as_specified", server_loot_payload_and_failure_backoff_behave_as_specified);
    run_test("units_per_meter_autodetects_centimeters_defaults_safe_on_zero_and_respects_override", units_per_meter_autodetects_centimeters_defaults_safe_on_zero_and_respects_override);
    run_test("logger_buffers_info_and_flushes_on_dirty_or_warn", logger_buffers_info_and_flushes_on_dirty_or_warn);
    run_test("range_preset_cycle_wraps_cleanly", range_preset_cycle_wraps_cleanly);
    run_test("push_char_once_timer_payload_matches_verified_8_byte_wire_layout", push_char_once_timer_payload_matches_verified_8_byte_wire_layout);
    run_test("inventory_full_guard_pauses_when_full_and_clamps_budget_to_free_slots", inventory_full_guard_pauses_when_full_and_clamps_budget_to_free_slots);
    run_test("rarity_filter_skips_lower_rarity_known_items_and_passes_unknown_drop_tables", rarity_filter_skips_lower_rarity_known_items_and_passes_unknown_drop_tables);
    run_test("config_save_and_reload_round_trips_rarity_inventory_guard_and_menu_hotkey", config_save_and_reload_round_trips_rarity_inventory_guard_and_menu_hotkey);
    run_test("auto_sell_enforces_default_and_per_type_rarity_overrides_for_owner_scenario", auto_sell_enforces_default_and_per_type_rarity_overrides_for_owner_scenario);
    run_test("auto_sell_never_sells_protected_locked_unsellable_or_unresolved_items", auto_sell_never_sells_protected_locked_unsellable_or_unresolved_items);
    run_test("sell_payload_scheduler_backoff_and_config_round_trip_behave_as_specified", sell_payload_scheduler_backoff_and_config_round_trip_behave_as_specified);
    run_test("auto_sell_protects_tools_utility_and_custom_excluded_item_keys", auto_sell_protects_tools_utility_and_custom_excluded_item_keys);
    run_test("ui_sound_synthesizer_produces_valid_soft_pcm_wav_without_clipping", ui_sound_synthesizer_produces_valid_soft_pcm_wav_without_clipping);
    run_test("examine_inspect_ui_phase_and_attached_gimmick_props_are_never_looted", examine_inspect_ui_phase_and_attached_gimmick_props_are_never_looted);
    run_test("config_language_parses_english_and_german_aliases_and_round_trips", config_language_parses_english_and_german_aliases_and_round_trips);
    run_test("hotkey_names_parse_serialize_and_reject_unsafe_binds", hotkey_names_parse_serialize_and_reject_unsafe_binds);
    run_test("live_fish_and_land_critters_are_independently_toggled_and_fail_safe", live_fish_and_land_critters_are_independently_toggled_and_fail_safe);
    run_test("auto_sell_protects_active_quest_items_and_keeps_best_equipment_per_type", auto_sell_protects_active_quest_items_and_keeps_best_equipment_per_type);
    run_test("caught_or_hidden_pooled_critters_are_never_recaught", caught_or_hidden_pooled_critters_are_never_recaught);
    run_test("dead_body_actor_types_and_raw_sub_item_drops_follow_engine_rules", dead_body_actor_types_and_raw_sub_item_drops_follow_engine_rules);
    run_test("all_five_category_toggles_isolate_and_round_trip_independently", all_five_category_toggles_isolate_and_round_trip_independently);
    run_test("quest_condition_and_dropset_item_extraction_protects_bekker_shield_and_mounted_equip", quest_condition_and_dropset_item_extraction_protects_bekker_shield_and_mounted_equip);
    run_test("chopped_tree_and_mined_ore_drops_lootable_while_held_props_and_unharvested_nodes_blocked", chopped_tree_and_mined_ore_drops_lootable_while_held_props_and_unharvested_nodes_blocked);
    run_test("duplicate_tools_keep_one_copy_and_protect_ammo_while_server_guard_blocks_last_copy", duplicate_tools_keep_one_copy_and_protect_ammo_while_server_guard_blocks_last_copy);
    run_test("abyss_floating_cores_and_non_pickup_gimmicks_are_never_looted", abyss_floating_cores_and_non_pickup_gimmicks_are_never_looted);
    run_test("new_loot_subcategories_and_socket_sell_protection_work_and_fail_safe", new_loot_subcategories_and_socket_sell_protection_work_and_fail_safe);
    run_test("sell_learned_papers_only_sells_verified_learned_non_quest_readables", sell_learned_papers_only_sells_verified_learned_non_quest_readables);
    run_test("unmined_ore_veins_opt_in_whitelist_excludes_non_mine_nodes_and_round_trips", unmined_ore_veins_opt_in_whitelist_excludes_non_mine_nodes_and_round_trips);
    run_test("external_language_packs_parse_utf8_fallback_missing_keys_and_format_placeholders_safely", external_language_packs_parse_utf8_fallback_missing_keys_and_format_placeholders_safely);
    run_test("language_catalog_scans_directory_sorts_cycles_and_ignores_invalid_files", language_catalog_scans_directory_sorts_cycles_and_ignores_invalid_files);
    run_test("proximity_untaken_quest_guard_protects_only_within_clamped_area_and_drops_outside", proximity_untaken_quest_guard_protects_only_within_clamped_area_and_drops_outside);
    run_test("server_timer_handler_vtable_accepts_third_party_slot2_hooks_and_rejects_invalid_pointers", server_timer_handler_vtable_accepts_third_party_slot2_hooks_and_rejects_invalid_pointers);
    run_test("split_auto_sell_categories_and_camp_donation_guard_isolate_and_round_trip", split_auto_sell_categories_and_camp_donation_guard_isolate_and_round_trip);
    run_test("auto_butcher_birds_and_auto_open_loot_bags_enforce_whitelist_and_safety_guards", auto_butcher_birds_and_auto_open_loot_bags_enforce_whitelist_and_safety_guards);
    run_test("gold_bars_and_unopened_loot_bags_are_never_auto_sold", gold_bars_and_unopened_loot_bags_are_never_auto_sold);
    run_test("per_category_camp_donation_routing_overrides_camp_guard_and_round_trips", per_category_camp_donation_routing_overrides_camp_guard_and_round_trips);
    run_test("dropped_items_only_mode_loots_corpses_and_dynamic_drops_while_skipping_static_camp_and_world_items", dropped_items_only_mode_loots_corpses_and_dynamic_drops_while_skipping_static_camp_and_world_items);
    run_test("caught_critter_never_recaught_while_continuously_alive_and_resets_after_absence", caught_critter_never_recaught_while_continuously_alive_and_resets_after_absence);
    run_test("housing_items_classify_independently_default_keep_all_and_support_sell_or_camp_donate", housing_items_classify_independently_default_keep_all_and_support_sell_or_camp_donate);
    run_test("romance_gift_protection_blocks_auto_sell_and_camp_donate_and_round_trips", romance_gift_protection_blocks_auto_sell_and_camp_donate_and_round_trips);
    run_test("love_interest_gift_guide_sorts_deduplicates_and_localizes_cleanly", love_interest_gift_guide_sorts_deduplicates_and_localizes_cleanly);
    run_test("auto_read_documents_filters_batches_retries_and_round_trips", auto_read_documents_filters_batches_retries_and_round_trips);
    run_test("detached_fired_ammo_arrows_lootable_from_living_archers_and_self_while_equipped_quiver_blocked", detached_fired_ammo_arrows_lootable_from_living_archers_and_self_while_equipped_quiver_blocked);
    run_test("inventory_free_slot_reserve_and_suppress_notifications_clamp_and_round_trip", inventory_free_slot_reserve_and_suppress_notifications_clamp_and_round_trip);
    run_test("insects_split_released_creatures_and_player_housing_guards_behave_as_specified", insects_split_released_creatures_and_player_housing_guards_behave_as_specified);
    run_test("auto_sell_equipment_refinement_filter_protects_refined_gear_and_round_trips", auto_sell_equipment_refinement_filter_protects_refined_gear_and_round_trips);

    for (const auto& f : g_failures) {
        std::fprintf(stderr, "FAILURE in %s (line %d): %s\n", f.name, f.line, f.expr);
    }
    return (g_failed == 0) ? 0 : 1;
}
