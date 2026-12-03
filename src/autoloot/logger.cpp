#include "logger.h"

#include <windows.h>

#include <cstdio>
#include <cstring>

namespace nax {

Logger& Logger::instance() {
    static Logger inst;
    return inst;
}

void Logger::init(const std::wstring& file_path, const char* banner_title) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stream_.is_open()) {
        stream_.close();
    }
    bytes_written_ = 0;
    dirty_ = false;
    cap_reached_ = false;
    initialized_ = false;

    stream_.open(file_path, std::ios::binary | std::ios::trunc);
    if (stream_.is_open()) {
        const char* title = (banner_title && banner_title[0] != '\0') ? banner_title : "Nax-AutoLoot";
        char banner[128];
        const int blen = std::snprintf(banner, sizeof(banner), "=== %s Log ===\r\n", title);
        if (blen > 0) {
            const size_t n = (static_cast<size_t>(blen) < sizeof(banner)) ? static_cast<size_t>(blen) : (sizeof(banner) - 1);
            stream_.write(banner, static_cast<std::streamsize>(n));
            bytes_written_ = n;
        }
        stream_.flush();
        last_flush_ms_ = GetTickCount64();
        dirty_ = false;
        initialized_ = true;
    }
}

void Logger::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stream_.is_open()) {
        stream_.flush();
        stream_.close();
    }
    dirty_ = false;
    initialized_ = false;
}

void Logger::flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_ && stream_.is_open()) {
        stream_.flush();
        last_flush_ms_ = GetTickCount64();
        dirty_ = false;
    }
}

void Logger::flush_if_dirty() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_ && stream_.is_open() && dirty_) {
        stream_.flush();
        last_flush_ms_ = GetTickCount64();
        dirty_ = false;
    }
}

void Logger::info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_line("INFO", false, fmt, args);
    va_end(args);
}

void Logger::warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_line("WARN", true, fmt, args);
    va_end(args);
}

void Logger::error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    write_line("ERROR", true, fmt, args);
    va_end(args);
}

void Logger::debug(bool enabled, const char* fmt, ...) {
    if (!enabled) return;
    va_list args;
    va_start(args, fmt);
    write_line("DEBUG", false, fmt, args);
    va_end(args);
}

void Logger::write_line(const char* level, bool force_flush, const char* fmt, va_list args) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !stream_.is_open() || cap_reached_) {
        return;
    }

    char msg[2048];
    const int msg_len = std::vsnprintf(msg, sizeof(msg), fmt, args);
    if (msg_len < 0) {
        return;
    }
    const size_t clamped_msg_len = (static_cast<size_t>(msg_len) < sizeof(msg))
        ? static_cast<size_t>(msg_len)
        : (sizeof(msg) - 1);

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char header[64];
    const int hdr_len = std::snprintf(header, sizeof(header), "[%02u:%02u:%02u.%03u] [%s] ",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level);
    if (hdr_len <= 0) {
        return;
    }
    const size_t clamped_hdr_len = (static_cast<size_t>(hdr_len) < sizeof(header))
        ? static_cast<size_t>(hdr_len)
        : (sizeof(header) - 1);

    const size_t line_bytes = clamped_hdr_len + clamped_msg_len + 2;
    if (bytes_written_ + line_bytes > kMaxLogBytes) {
        static constexpr char kNotice[] = "[WARN] Log size cap (4 MB) reached for this session; pausing further log writes.\r\n";
        stream_.write(kNotice, sizeof(kNotice) - 1);
        stream_.flush();
        cap_reached_ = true;
        return;
    }

    stream_.write(header, static_cast<std::streamsize>(clamped_hdr_len));
    stream_.write(msg, static_cast<std::streamsize>(clamped_msg_len));
    stream_.write("\r\n", 2);
    bytes_written_ += line_bytes;
    dirty_ = true;

    const uint64_t now_ms = GetTickCount64();
    if (force_flush || now_ms < last_flush_ms_ || (now_ms - last_flush_ms_) >= kFlushIntervalMs) {
        stream_.flush();
        last_flush_ms_ = now_ms;
        dirty_ = false;
    }
}

} // namespace nax
