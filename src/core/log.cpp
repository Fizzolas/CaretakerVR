// CaretakerVR -- logging implementation.
#include "core/log.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// MSVC linker-provided symbol: the base address of this DLL. Used to resolve
// our own directory without asking the loader for a module handle. Declared at
// global scope: inside the unnamed namespace below it would gain internal
// linkage and no longer refer to the linker-provided symbol.
extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace cvr::log {
namespace {

constexpr std::size_t kMaxTextChars = 440; // keeps a formatted line under ~512 chars

struct State {
    std::mutex mutex;
    std::vector<std::string> ring = std::vector<std::string>(kRingLines);
    std::size_t head = 0;   // next slot to overwrite
    std::size_t count = 0;  // valid entries, <= kRingLines
    std::atomic<int> level{static_cast<int>(Level::Info)};
    unsigned long long total = 0;
};

// Intentionally leaked: logging must stay valid through DLL_PROCESS_DETACH and
// after free_library(), where destroying a mutex/vector would be unsafe.
State& state() {
    static State* instance = new State();
    return *instance;
}

const char* tag(Level level) noexcept {
    switch (level) {
    case Level::Error: return "E";
    case Level::Warn:  return "W";
    case Level::Info:  return "I";
    case Level::Debug: return "D";
    default:           return "?";
    }
}

void clock_strings(char* short_buf, std::size_t short_len, char* long_buf, std::size_t long_len) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    std::snprintf(short_buf, short_len, "%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    std::snprintf(long_buf, long_len, "%04u-%02u-%02u %02u:%02u:%02u.%03u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

std::string timestamp() {
    char short_buf[32]{};
    char long_buf[48]{};
    clock_strings(short_buf, sizeof(short_buf), long_buf, sizeof(long_buf));
    return std::string(short_buf);
}

std::string full_timestamp() {
    char short_buf[32]{};
    char long_buf[48]{};
    clock_strings(short_buf, sizeof(short_buf), long_buf, sizeof(long_buf));
    return std::string(long_buf);
}

void vlogf_impl(Level level, const char* fmt, va_list args) noexcept {
    if (fmt == nullptr) {
        return;
    }
    try {
        // Deliberately one pass into a fixed buffer: ring entries are truncated
        // anyway, so a longer format has nothing to gain.
        char buffer[1024]{};
        const int written = std::vsnprintf(buffer, sizeof(buffer), fmt, args);
        if (written < 0) {
            buffer[sizeof(buffer) - 1] = '\0';
        }
        line(level, buffer);
    } catch (...) {
        // Logging must never propagate.
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------
void set_level(Level level) noexcept {
    state().level.store(static_cast<int>(level), std::memory_order_relaxed);
}

Level level() noexcept {
    const int value = state().level.load(std::memory_order_relaxed);
    if (value < static_cast<int>(Level::Error) || value > static_cast<int>(Level::Debug)) {
        return Level::Info;
    }
    return static_cast<Level>(value);
}

bool enabled(Level level) noexcept {
    return static_cast<int>(level) <= state().level.load(std::memory_order_relaxed);
}

Level level_from_string(std::string_view text) noexcept {
    try {
        std::string lower;
        lower.reserve(text.size());
        for (char c : text) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
            lower.push_back(c);
        }
        // Trim surrounding whitespace.
        const std::size_t first = lower.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            return Level::Info;
        }
        const std::size_t last = lower.find_last_not_of(" \t\r\n");
        const std::string_view word(lower.data() + first, last - first + 1);

        if (word == "error" || word == "err" || word == "e") return Level::Error;
        if (word == "warn" || word == "warning" || word == "w") return Level::Warn;
        if (word == "debug" || word == "trace" || word == "d") return Level::Debug;
        return Level::Info;
    } catch (...) {
        return Level::Info;
    }
}

const char* level_name(Level level) noexcept {
    switch (level) {
    case Level::Error: return "error";
    case Level::Warn:  return "warn";
    case Level::Info:  return "info";
    case Level::Debug: return "debug";
    default:           return "info";
    }
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------
void line(Level level, const char* text) noexcept {
    try {
        if (!enabled(level)) {
            return;
        }
        if (text == nullptr) {
            text = "";
        }

        State& st = state();
        std::string entry;
        entry.reserve(kMaxTextChars + 40);
        entry.append("[");
        entry.append(timestamp());
        entry.append("][");
        entry.append(tag(level));
        entry.append("] ");

        const std::size_t length = std::strlen(text);
        const std::size_t used = length < kMaxTextChars ? length : kMaxTextChars;
        for (std::size_t i = 0; i < used; ++i) {
            const char c = text[i];
            entry.push_back((c == '\r' || c == '\n' || c == '\t') ? ' ' : c);
        }
        if (length > used) {
            entry.append("...");
        }

        {
            std::lock_guard<std::mutex> lock(st.mutex);
            st.ring[st.head] = entry;
            st.head = (st.head + 1) % kRingLines;
            if (st.count < kRingLines) {
                ++st.count;
            }
            ++st.total;
        }

        // Mirror to the debugger if one is attached; harmless otherwise.
        OutputDebugStringA(entry.c_str());
        OutputDebugStringA("\n");
    } catch (...) {
        // Swallow: a logging failure must never reach the game.
    }
}

void logf(Level level, const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    vlogf_impl(level, fmt, args);
    va_end(args);
}

void error(const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    vlogf_impl(Level::Error, fmt, args);
    va_end(args);
}

void warn(const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    vlogf_impl(Level::Warn, fmt, args);
    va_end(args);
}

void info(const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    vlogf_impl(Level::Info, fmt, args);
    va_end(args);
}

void debug(const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
    vlogf_impl(Level::Debug, fmt, args);
    va_end(args);
}

// ---------------------------------------------------------------------------
// Diagnostics
// ---------------------------------------------------------------------------
std::vector<std::string> recent(std::size_t max_lines) noexcept {
    try {
        State& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);

        const std::size_t wanted = max_lines == 0 ? st.count : std::min(max_lines, st.count);
        std::vector<std::string> out;
        out.reserve(wanted);
        if (wanted == 0) {
            return out;
        }
        const std::size_t start = (st.head + kRingLines - wanted) % kRingLines;
        for (std::size_t i = 0; i < wanted; ++i) {
            out.push_back(st.ring[(start + i) % kRingLines]);
        }
        return out;
    } catch (...) {
        return {};
    }
}

std::string dump(const char* header) noexcept {
    try {
        std::string out;
        if (header != nullptr && *header != '\0') {
            out.append(header);
            out.push_back('\n');
        }
        const std::vector<std::string> lines = recent();
        out.reserve(out.size() + lines.size() * 64);
        for (const std::string& l : lines) {
            out.append(l);
            out.push_back('\n');
        }
        return out;
    } catch (...) {
        return {};
    }
}

unsigned long long total_lines() noexcept {
    try {
        State& st = state();
        std::lock_guard<std::mutex> lock(st.mutex);
        return st.total;
    } catch (...) {
        return 0;
    }
}

bool to_file(const char* header) noexcept {
    try {
        const std::wstring directory = module_dir();
        if (directory.empty()) {
            return false;
        }
        const std::filesystem::path path = std::filesystem::path(directory) / L"CaretakerVR.log";

        std::string body;
        body.reserve(64 * 1024);
        body.append("# CaretakerVR log snapshot\n");
        body.append("# written: ");
        body.append(full_timestamp());
        body.push_back('\n');
        if (header != nullptr && *header != '\0') {
            body.append("# note: ");
            body.append(header);
            body.push_back('\n');
        }
        for (const std::string& l : recent()) {
            body.append(l);
            body.push_back('\n');
        }

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            return false;
        }
        file.write(body.data(), static_cast<std::streamsize>(body.size()));
        file.flush();
        return file.good();
    } catch (...) {
        return false;
    }
}

std::wstring module_dir() noexcept {
    try {
        wchar_t buffer[MAX_PATH * 2]{};
        const DWORD length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase),
                                                buffer,
                                                static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])));
        if (length == 0 || length >= sizeof(buffer) / sizeof(buffer[0])) {
            return {};
        }
        std::filesystem::path dir = std::filesystem::path(buffer, buffer + length).parent_path();
        if (dir.filename() == L"CaretakerVR" && dir.has_parent_path()) {
            dir = dir.parent_path();
        }
        return dir.wstring();
    } catch (...) {
        return {};
    }
}

} // namespace cvr::log
