// CaretakerVR -- INI configuration.
//
// File: %APPDATA%\UnrealVRMod\VoyageSteam-Win64-Shipping\plugins\CaretakerVR.ini
//
//     # comment
//     [core]
//     log_level=info
//     tick_log_every_ticks=600
//
// A missing or unreadable file is *not* an error: every getter falls back to
// its default. Values are authoritative as text, typed accessors parse them on
// demand, so a partially written file can never take the plugin down.
#pragma once

#include <cstddef>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace cvr {

// UEVR persists per-game data under this profile directory.
inline constexpr const wchar_t* kGameProfileName = L"VoyageSteam-Win64-Shipping";
inline constexpr const wchar_t* kPluginConfigName = L"CaretakerVR.ini";

class Config {
public:
    // %APPDATA%\UnrealVRMod\<profile>\plugins\CaretakerVR.ini
    static std::wstring default_path() noexcept;
    // %APPDATA%\UnrealVRMod\<profile>\plugins
    static std::wstring default_directory() noexcept;

    Config() noexcept = default;
    explicit Config(std::wstring path) noexcept;

    void set_path(std::wstring path) noexcept;
    std::wstring path() const noexcept;

    // Reads the file at path(). Returns true only when a file was parsed;
    // false means "defaults", not "error". Clears any previously loaded data.
    bool load() noexcept;
    bool load(const std::wstring& path) noexcept;
    bool reload() noexcept { return load(); }

    // Writes every known key back to path(), creating parent directories.
    bool save() const noexcept;

    bool loaded_from_file() const noexcept;
    bool dirty() const noexcept;
    std::size_t key_count() const noexcept;

    bool has(std::string_view section, std::string_view key) const noexcept;

    bool        get_bool(std::string_view section, std::string_view key, bool fallback) const noexcept;
    int         get_int(std::string_view section, std::string_view key, int fallback) const noexcept;
    double      get_double(std::string_view section, std::string_view key, double fallback) const noexcept;
    std::string get_string(std::string_view section, std::string_view key, std::string_view fallback) const noexcept;

    void set_bool(std::string_view section, std::string_view key, bool value) noexcept;
    void set_int(std::string_view section, std::string_view key, int value) noexcept;
    void set_double(std::string_view section, std::string_view key, double value) noexcept;
    void set_string(std::string_view section, std::string_view key, std::string_view value) noexcept;

private:
    using Section = std::map<std::string, std::string>;
    using Sections = std::map<std::string, Section>;

    Sections::const_iterator find_section_locked(std::string_view section) const;
    Section::const_iterator find_key_locked(const Section& sec, std::string_view key) const;
    void set_locked(std::string_view section, std::string_view key, std::string value) noexcept;

    mutable std::recursive_mutex mutex_;
    Sections sections_;
    std::wstring path_;
    bool loaded_{false};
    mutable bool dirty_{false};
};

} // namespace cvr
