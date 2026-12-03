#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nax {

struct AobPattern {
    std::vector<uint8_t> bytes;
    std::vector<uint8_t> mask; // 1 = exact match, 0 = wildcard (??)

    bool valid() const noexcept { return !bytes.empty() && bytes.size() == mask.size(); }
};

struct SectionSpan {
    const uint8_t* data = nullptr;
    size_t size = 0;
    uintptr_t base_va = 0;
    uint32_t rva = 0;
    uint32_t image_size = 0;
    char name[9] = {};
};

// Parse an IDA-style hex pattern such as "48 8B 05 ?? ?? ?? ??".
AobPattern parse_aob(std::string_view pattern);

// Find all matching offsets within [data, data + size).
std::vector<size_t> find_aob_all(const uint8_t* data, size_t size, const AobPattern& pattern);

// Find a unique match within [data, data + size). Returns false if 0 or >1 matches exist.
bool find_aob_unique(const uint8_t* data, size_t size, const AobPattern& pattern, size_t& out_offset);

// Safely scan committed readable non-guard pages within [data, data + size) using VirtualQuery and SEH.
bool find_aob_unique_readable(const uint8_t* data, size_t size, const AobPattern& pattern, size_t& out_offset);

// Resolve a 32-bit RIP-relative displacement: target = instr_va + instr_len + *(int32_t*)(instr_ptr + disp_offset).
uintptr_t resolve_rip_relative(const uint8_t* instr_ptr, uintptr_t instr_va, size_t disp_offset, size_t instr_len) noexcept;

// Locate a named PE64 section inside an already-mapped module in memory with full bounds and SEH protection.
bool find_loaded_pe_section(uintptr_t module_base, std::string_view section_name, SectionSpan& out_span) noexcept;

// Locate the primary read-only executable PE64 code section (matching OptionalHeader.BaseOfCode or the largest RX
// non-writable CNT_CODE section) so Denuvo section-name randomization across game updates never breaks symbol scans.
bool find_loaded_pe_primary_code_section(uintptr_t module_base, SectionSpan& out_span) noexcept;

} // namespace nax
