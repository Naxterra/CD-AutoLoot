#include "aob_scanner.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace nax {

namespace {

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool is_readable_protect(DWORD protect) noexcept {
    if (protect == 0 || (protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const DWORD base_prot = protect & 0xFFu;
    return base_prot == PAGE_READONLY ||
           base_prot == PAGE_READWRITE ||
           base_prot == PAGE_WRITECOPY ||
           base_prot == PAGE_EXECUTE_READ ||
           base_prot == PAGE_EXECUTE_READWRITE ||
           base_prot == PAGE_EXECUTE_WRITECOPY;
}

// POD-only SEH helper that finds up to 2 matches in a contiguous readable chunk.
bool seh_scan_chunk(const uint8_t* chunk, size_t chunk_size, const uint8_t* pat_bytes,
    const uint8_t* pat_mask, size_t pat_len, size_t anchor, size_t base_offset,
    size_t& hit_count, size_t& first_hit) noexcept {
    __try {
        if (!chunk || pat_len == 0 || pat_len > chunk_size) {
            return true;
        }
        const size_t limit = chunk_size - pat_len;
        const uint8_t anchor_byte = pat_bytes[anchor];
        for (size_t pos = 0; pos <= limit; ) {
            const uint8_t* found = static_cast<const uint8_t*>(
                std::memchr(chunk + pos + anchor, anchor_byte, (limit - pos) + 1));
            if (!found) {
                break;
            }
            const size_t cand = static_cast<size_t>(found - chunk) - anchor;
            bool matched = true;
            for (size_t j = 0; j < pat_len; ++j) {
                if (pat_mask[j] != 0 && chunk[cand + j] != pat_bytes[j]) {
                    matched = false;
                    break;
                }
            }
            if (matched) {
                if (hit_count == 0) {
                    first_hit = base_offset + cand;
                }
                ++hit_count;
                if (hit_count > 1) {
                    return true;
                }
            }
            pos = cand + 1;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_find_pe_section_raw(uintptr_t module_base, const char* name_bytes, size_t name_len,
    SectionSpan& out_span) noexcept {
    out_span = SectionSpan{};
    __try {
        if (!module_base || !name_bytes || name_len == 0 || name_len > 8) {
            return false;
        }
        const auto* base = reinterpret_cast<const uint8_t*>(module_base);
        if (base[0] != 'M' || base[1] != 'Z') {
            return false;
        }

        uint32_t pe_off = 0;
        std::memcpy(&pe_off, base + 0x3C, sizeof(pe_off));
        if (pe_off < 0x40 || pe_off > 0x1000) {
            return false;
        }

        const uint8_t* pe = base + pe_off;
        if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
            return false;
        }

        uint16_t num_sections = 0;
        uint16_t opt_hdr_size = 0;
        std::memcpy(&num_sections, pe + 6, sizeof(num_sections));
        std::memcpy(&opt_hdr_size, pe + 20, sizeof(opt_hdr_size));
        if (num_sections == 0 || opt_hdr_size < 0x70) {
            return false;
        }

        const uint8_t* opt = pe + 24;
        uint16_t opt_magic = 0;
        std::memcpy(&opt_magic, opt, sizeof(opt_magic));
        if (opt_magic != 0x20B) {
            return false; // Require PE32+ (x64)
        }

        uint32_t size_of_image = 0;
        uint32_t size_of_headers = 0;
        std::memcpy(&size_of_image, opt + 56, sizeof(size_of_image));
        std::memcpy(&size_of_headers, opt + 60, sizeof(size_of_headers));
        if (size_of_image == 0 || size_of_headers == 0 || size_of_headers > size_of_image) {
            return false;
        }

        const uint64_t sec_table_start = static_cast<uint64_t>(pe_off) + 24ULL + static_cast<uint64_t>(opt_hdr_size);
        const uint64_t sec_table_end = sec_table_start + static_cast<uint64_t>(num_sections) * 40ULL;
        if (sec_table_end > static_cast<uint64_t>(size_of_headers)) {
            return false;
        }

        const uint8_t* sec = base + sec_table_start;
        for (uint16_t i = 0; i < num_sections; ++i, sec += 40) {
            char name_buf[9] = {};
            std::memcpy(name_buf, sec, 8);
            const size_t actual_len = std::strlen(name_buf);
            if (actual_len == name_len && std::memcmp(name_buf, name_bytes, name_len) == 0) {
                uint32_t virtual_size = 0;
                uint32_t virtual_addr = 0;
                uint32_t raw_size = 0;
                std::memcpy(&virtual_size, sec + 8, sizeof(virtual_size));
                std::memcpy(&virtual_addr, sec + 12, sizeof(virtual_addr));
                std::memcpy(&raw_size, sec + 16, sizeof(raw_size));

                const uint32_t span_size = virtual_size ? virtual_size : raw_size;
                if (span_size == 0 || virtual_addr >= size_of_image) {
                    return false;
                }
                const uint64_t span_end = static_cast<uint64_t>(virtual_addr) + static_cast<uint64_t>(span_size);
                if (span_end > static_cast<uint64_t>(size_of_image)) {
                    return false;
                }
                out_span.data = base + virtual_addr;
                out_span.size = span_size;
                out_span.base_va = module_base + virtual_addr;
                out_span.rva = virtual_addr;
                out_span.image_size = size_of_image;
                std::memcpy(out_span.name, name_buf, sizeof(out_span.name));
                return true;
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_span = SectionSpan{};
        return false;
    }
}

bool seh_find_pe_primary_code_raw(uintptr_t module_base, SectionSpan& out_span) noexcept {
    out_span = SectionSpan{};
    __try {
        if (!module_base) {
            return false;
        }
        const auto* base = reinterpret_cast<const uint8_t*>(module_base);
        if (base[0] != 'M' || base[1] != 'Z') {
            return false;
        }

        uint32_t pe_off = 0;
        std::memcpy(&pe_off, base + 0x3C, sizeof(pe_off));
        if (pe_off < 0x40 || pe_off > 0x1000) {
            return false;
        }

        const uint8_t* pe = base + pe_off;
        if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
            return false;
        }

        uint16_t num_sections = 0;
        uint16_t opt_hdr_size = 0;
        std::memcpy(&num_sections, pe + 6, sizeof(num_sections));
        std::memcpy(&opt_hdr_size, pe + 20, sizeof(opt_hdr_size));
        if (num_sections == 0 || opt_hdr_size < 0x70) {
            return false;
        }

        const uint8_t* opt = pe + 24;
        uint16_t opt_magic = 0;
        std::memcpy(&opt_magic, opt, sizeof(opt_magic));
        if (opt_magic != 0x20B) {
            return false; // Require PE32+ (x64)
        }

        uint32_t base_of_code = 0;
        uint32_t size_of_image = 0;
        uint32_t size_of_headers = 0;
        std::memcpy(&base_of_code, opt + 20, sizeof(base_of_code));
        std::memcpy(&size_of_image, opt + 56, sizeof(size_of_image));
        std::memcpy(&size_of_headers, opt + 60, sizeof(size_of_headers));
        if (size_of_image == 0 || size_of_headers == 0 || size_of_headers > size_of_image) {
            return false;
        }

        const uint64_t sec_table_start = static_cast<uint64_t>(pe_off) + 24ULL + static_cast<uint64_t>(opt_hdr_size);
        const uint64_t sec_table_end = sec_table_start + static_cast<uint64_t>(num_sections) * 40ULL;
        if (sec_table_end > static_cast<uint64_t>(size_of_headers)) {
            return false;
        }

        constexpr uint32_t kCntCode = 0x00000020u;
        constexpr uint32_t kMemExecute = 0x20000000u;
        constexpr uint32_t kMemRead = 0x40000000u;
        constexpr uint32_t kMemWrite = 0x80000000u;
        constexpr uint32_t kRxCodeMask = kCntCode | kMemExecute | kMemRead | kMemWrite;
        constexpr uint32_t kRxCodeVal = kCntCode | kMemExecute | kMemRead;

        SectionSpan best{};
        bool found_exact_base = false;
        const uint8_t* sec = base + sec_table_start;
        for (uint16_t i = 0; i < num_sections; ++i, sec += 40) {
            uint32_t virtual_size = 0;
            uint32_t virtual_addr = 0;
            uint32_t raw_size = 0;
            uint32_t chars = 0;
            std::memcpy(&virtual_size, sec + 8, sizeof(virtual_size));
            std::memcpy(&virtual_addr, sec + 12, sizeof(virtual_addr));
            std::memcpy(&raw_size, sec + 16, sizeof(raw_size));
            std::memcpy(&chars, sec + 36, sizeof(chars));

            const uint32_t span_size = virtual_size ? virtual_size : raw_size;
            if (span_size == 0 || virtual_addr >= size_of_image) {
                continue;
            }
            const uint64_t span_end = static_cast<uint64_t>(virtual_addr) + static_cast<uint64_t>(span_size);
            if (span_end > static_cast<uint64_t>(size_of_image)) {
                continue;
            }

            const bool is_rx_nonwrite = ((chars & (kMemExecute | kMemRead | kMemWrite)) == (kMemExecute | kMemRead));
            const bool is_exact_base = (base_of_code != 0 && virtual_addr == base_of_code && is_rx_nonwrite);
            const bool is_rx_code = ((chars & kRxCodeMask) == kRxCodeVal);
            if (!is_exact_base && (!is_rx_code || found_exact_base)) {
                continue;
            }

            if (is_exact_base || span_size > best.size) {
                best = SectionSpan{};
                best.data = base + virtual_addr;
                best.size = span_size;
                best.base_va = module_base + virtual_addr;
                best.rva = virtual_addr;
                best.image_size = size_of_image;
                std::memcpy(best.name, sec, 8);
                best.name[8] = '\0';
                if (is_exact_base) {
                    found_exact_base = true;
                }
            }
        }

        if (best.data && best.size > 0) {
            out_span = best;
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out_span = SectionSpan{};
        return false;
    }
}

} // namespace

AobPattern parse_aob(std::string_view pattern) {
    AobPattern out;
    size_t i = 0;
    while (i < pattern.size()) {
        while (i < pattern.size() && (pattern[i] == ' ' || pattern[i] == '\t' || pattern[i] == '\r' || pattern[i] == '\n')) {
            ++i;
        }
        if (i >= pattern.size()) break;

        if (pattern[i] == '?') {
            out.bytes.push_back(0);
            out.mask.push_back(0);
            ++i;
            if (i < pattern.size() && pattern[i] == '?') ++i;
            continue;
        }

        if (i + 1 >= pattern.size()) {
            return {};
        }
        int hi = hex_nibble(pattern[i]);
        int lo = hex_nibble(pattern[i + 1]);
        if (hi < 0 || lo < 0) {
            return {};
        }
        out.bytes.push_back(static_cast<uint8_t>((hi << 4) | lo));
        out.mask.push_back(1);
        i += 2;
    }
    return out;
}

std::vector<size_t> find_aob_all(const uint8_t* data, size_t size, const AobPattern& pattern) {
    std::vector<size_t> hits;
    if (!data || !pattern.valid() || pattern.bytes.size() > size) {
        return hits;
    }

    const size_t pat_len = pattern.bytes.size();
    const size_t limit = size - pat_len;

    // Locate the first non-wildcard byte to accelerate scanning.
    size_t anchor = 0;
    while (anchor < pat_len && pattern.mask[anchor] == 0) {
        ++anchor;
    }
    if (anchor == pat_len) {
        return hits; // All wildcards is invalid for scanning.
    }
    const uint8_t anchor_byte = pattern.bytes[anchor];

    for (size_t pos = 0; pos <= limit; ) {
        const uint8_t* found = static_cast<const uint8_t*>(
            std::memchr(data + pos + anchor, anchor_byte, (limit - pos) + 1));
        if (!found) {
            break;
        }
        const size_t cand = static_cast<size_t>(found - data) - anchor;
        bool matched = true;
        for (size_t j = 0; j < pat_len; ++j) {
            if (pattern.mask[j] != 0 && data[cand + j] != pattern.bytes[j]) {
                matched = false;
                break;
            }
        }
        if (matched) {
            hits.push_back(cand);
        }
        pos = cand + 1;
    }
    return hits;
}

bool find_aob_unique(const uint8_t* data, size_t size, const AobPattern& pattern, size_t& out_offset) {
    auto hits = find_aob_all(data, size, pattern);
    if (hits.size() != 1) {
        return false;
    }
    out_offset = hits[0];
    return true;
}

bool find_aob_unique_readable(const uint8_t* data, size_t size, const AobPattern& pattern, size_t& out_offset) {
    if (!data || !pattern.valid() || pattern.bytes.size() > size) {
        return false;
    }

    const size_t pat_len = pattern.bytes.size();
    size_t anchor = 0;
    while (anchor < pat_len && pattern.mask[anchor] == 0) {
        ++anchor;
    }
    if (anchor == pat_len) {
        return false;
    }

    const uintptr_t scan_start = reinterpret_cast<uintptr_t>(data);
    const uintptr_t scan_end = scan_start + size;
    if (scan_end < scan_start) {
        return false;
    }

    size_t hit_count = 0;
    size_t first_hit = 0;
    bool scan_failed = false;

    // Coalesce adjacent committed readable regions so patterns crossing page boundaries are still found.
    uintptr_t cur = scan_start;
    uintptr_t run_start = 0;
    uintptr_t run_end = 0;

    auto flush_run = [&]() {
        if (run_end > run_start && hit_count <= 1 && !scan_failed) {
            const size_t run_len = static_cast<size_t>(run_end - run_start);
            const size_t base_off = static_cast<size_t>(run_start - scan_start);
            if (!seh_scan_chunk(reinterpret_cast<const uint8_t*>(run_start), run_len,
                    pattern.bytes.data(), pattern.mask.data(), pat_len, anchor, base_off, hit_count, first_hit)) {
                scan_failed = true;
            }
        }
        run_start = 0;
        run_end = 0;
    };

    while (cur < scan_end && hit_count <= 1 && !scan_failed) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi)) == 0 || mbi.RegionSize == 0) {
            flush_run();
            scan_failed = true;
            break;
        }
        const uintptr_t region_start = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
        const uintptr_t region_end = (region_start + mbi.RegionSize > region_start)
            ? std::min(scan_end, region_start + mbi.RegionSize)
            : scan_end;
        const uintptr_t seg_start = std::max(cur, region_start);

        if (mbi.State == MEM_COMMIT && is_readable_protect(mbi.Protect) && region_end > seg_start) {
            if (run_end == seg_start && run_start != 0) {
                run_end = region_end;
            } else {
                flush_run();
                run_start = seg_start;
                run_end = region_end;
            }
        } else {
            flush_run();
        }

        if (region_end <= cur) {
            scan_failed = true;
            break;
        }
        cur = region_end;
    }
    flush_run();

    if (scan_failed || hit_count != 1) {
        return false;
    }
    out_offset = first_hit;
    return true;
}

uintptr_t resolve_rip_relative(const uint8_t* instr_ptr, uintptr_t instr_va, size_t disp_offset, size_t instr_len) noexcept {
    if (!instr_ptr) {
        return 0;
    }
    int32_t disp = 0;
    std::memcpy(&disp, instr_ptr + disp_offset, sizeof(disp));
    return instr_va + instr_len + static_cast<uintptr_t>(static_cast<intptr_t>(disp));
}

bool find_loaded_pe_section(uintptr_t module_base, std::string_view section_name, SectionSpan& out_span) noexcept {
    return seh_find_pe_section_raw(module_base, section_name.data(), section_name.size(), out_span);
}

bool find_loaded_pe_primary_code_section(uintptr_t module_base, SectionSpan& out_span) noexcept {
    return seh_find_pe_primary_code_raw(module_base, out_span);
}

} // namespace nax
