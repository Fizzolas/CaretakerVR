// CaretakerVR -- logging.
//
// Small, self-contained, dependency-free logger:
//   * four levels (error / warn / info / debug),
//   * printf-style formatting,
//   * a 512-line in-memory ring buffer that diagnostics can read back,
//   * to_file() snapshots the ring to <dll dir>\CaretakerVR.log.
//
// All entry points are noexcept and never throw. The state lives behind a
// std::mutex, so logging is safe from the game thread, the render thread and
// VEH-style callbacks alike. Deliberately no spdlog/nlohmann here.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cvr::log {

enum class Level : int {
    Error = 0,
    Warn  = 1,
    Info  = 2,
    Debug = 3,
};

// Number of lines kept in the in-memory ring buffer.
inline constexpr std::size_t kRingLines = 512;

// ---- configuration -------------------------------------------------------
void set_level(Level level) noexcept;
Level level() noexcept;
bool enabled(Level level) noexcept;

// "error" / "warn" / "info" / "debug" -> Level, unknown -> Info.
Level level_from_string(std::string_view text) noexcept;
const char* level_name(Level level) noexcept;

// ---- writing -------------------------------------------------------------
// One already-formatted line (a trailing newline is not required and is
// stripped). Multi-line text is folded into a single ring entry.
void line(Level level, const char* text) noexcept;

// printf-style. Safe with nullptr fmt (ignored).
void logf(Level level, const char* fmt, ...) noexcept;

// Convenience wrappers around logf().
void error(const char* fmt, ...) noexcept;
void warn(const char* fmt, ...) noexcept;
void info(const char* fmt, ...) noexcept;
void debug(const char* fmt, ...) noexcept;

// ---- diagnostics ---------------------------------------------------------
// Ring contents, oldest first. max_lines == 0 means "all buffered lines".
std::vector<std::string> recent(std::size_t max_lines = 0) noexcept;

// Whole ring as text, optionally prefixed by a header line.
std::string dump(const char* header = nullptr) noexcept;

// Total number of lines ever written (wraps the ring).
unsigned long long total_lines() noexcept;

// Snapshot the ring to <directory of this DLL>\CaretakerVR.log.
// Returns true when the file was written. Never throws; on failure the caller
// can simply keep going -- logging is best effort.
bool to_file(const char* header = nullptr) noexcept;

// Directory containing this DLL (no trailing separator), or empty on failure.
std::wstring module_dir() noexcept;

} // namespace cvr::log
