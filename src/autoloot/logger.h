#pragma once

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>

namespace nax {

class Logger {
public:
    static Logger& instance();

    void init(const std::wstring& file_path, const char* banner_title = "Nax-AutoLoot");
    void shutdown();
    void flush();
    void flush_if_dirty();

    void info(const char* fmt, ...);
    void warn(const char* fmt, ...);
    void error(const char* fmt, ...);
    void debug(bool enabled, const char* fmt, ...);

private:
    Logger() = default;
    void write_line(const char* level, bool force_flush, const char* fmt, va_list args);

    static constexpr size_t kMaxLogBytes = 4u * 1024u * 1024u;
    static constexpr uint64_t kFlushIntervalMs = 2000u;

    std::mutex mutex_;
    std::ofstream stream_;
    size_t bytes_written_ = 0;
    uint64_t last_flush_ms_ = 0;
    bool initialized_ = false;
    bool dirty_ = false;
    bool cap_reached_ = false;
};

} // namespace nax
