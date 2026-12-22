// CaretakerVR -- INI configuration implementation.
#include "core/config.hpp"

#include <windows.h>

#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

namespace cvr {
namespace {

std::string trim(std::string_view text) {
    std::size_t first = 0;
    while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first])) != 0) {
        ++first;
    }
    std::size_t last = text.size();
    while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1])) != 0) {
        --last;
    }
    return std::string(text.substr(first, last - first));
}

std::string lower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        out.push_back(c);
    }
    return out;
}

std::wstring env_var(const wchar_t* name) {
    const DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) {
        return {};
    }
    std::wstring value(static_cast<std::size_t>(needed), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), needed);
    if (written == 0 || written >= needed) {
        return {};
    }
    value.resize(static_cast<std::size_t>(written));
    return value;
}

std::wstring roaming_appdata() {
    std::wstring appdata = env_var(L"APPDATA");
    if (!appdata.empty()) {
        return appdata;
    }
    const std::wstring profile = env_var(L"USERPROFILE");
    if (!profile.empty()) {
        return profile + L"\\AppData\\Roaming";
    }
    return {};
}

// "  value  " -> "value"; "value # note" -> "value"; "\"quoted # text\"" -> "quoted # text".
std::string parse_value(std::string_view raw) {
    std::string value = trim(raw);
    if (value.empty()) {
        return value;
    }
    const char first = value.front();
    if (first == '"' || first == '\'') {
        const std::size_t close = value.find(first, 1);
        if (close != std::string::npos) {
            return value.substr(1, close - 1);
        }
        return value.substr(1);
    }
    const std::size_t comment = value.find('#');
    if (comment != std::string::npos) {
        value = trim(value.substr(0, comment));
    }
    return value;
}

std::string format_value(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    const bool has_space_edges = value.front() == ' ' || value.back() == ' ';
    const bool has_comment_char = value.find('#') != std::string_view::npos ||
                                  value.find(';') != std::string_view::npos;
    const bool has_quote = value.find('"') != std::string_view::npos;
    if (has_quote || (!has_space_edges && !has_comment_char)) {
        return std::string(value);
    }
    std::string out;
    out.reserve(value.size() + 2);
    out.push_back('"');
    out.append(value);
    out.push_back('"');
    return out;
}

bool parse_bool(const std::string& text, bool fallback) {
    const std::string word = lower(trim(text));
    if (word == "1" || word == "true" || word == "yes" || word == "on" || word == "y") {
        return true;
    }
    if (word == "0" || word == "false" || word == "no" || word == "off" || word == "n") {
        return false;
    }
    return fallback;
}

int parse_int(const std::string& text, int fallback) {
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(begin, &end, 10);
    if (end == begin || errno == ERANGE) {
        return fallback;
    }
    for (const char* p = end; p != nullptr && *p != '\0'; ++p) {
        if (std::isspace(static_cast<unsigned char>(*p)) == 0) {
            return fallback;
        }
    }
    if (value < static_cast<long>(INT_MIN) || value > static_cast<long>(INT_MAX)) {
        return fallback;
    }
    return static_cast<int>(value);
}

double parse_double(const std::string& text, double fallback) {
    const char* begin = text.c_str();
    char* end = nullptr;
    errno = 0;
    const double value = std::strtod(begin, &end);
    if (end == begin || errno == ERANGE) {
        return fallback;
    }
    for (const char* p = end; p != nullptr && *p != '\0'; ++p) {
        if (std::isspace(static_cast<unsigned char>(*p)) == 0) {
            return fallback;
        }
    }
    if (!std::isfinite(value)) {
        return fallback;
    }
    return value;
}

} // namespace

// ---------------------------------------------------------------------------
// Paths
// ---------------------------------------------------------------------------
std::wstring Config::default_directory() noexcept {
    try {
        const std::wstring base = roaming_appdata();
        if (base.empty()) {
            return {};
        }
        std::filesystem::path path(base);
        path /= L"UnrealVRMod";
        path /= kGameProfileName;
        path /= L"plugins";
        return path.wstring();
    } catch (...) {
        return {};
    }
}

std::wstring Config::default_path() noexcept {
    try {
        const std::wstring directory = default_directory();
        if (directory.empty()) {
            return {};
        }
        return (std::filesystem::path(directory) / kPluginConfigName).wstring();
    } catch (...) {
        return {};
    }
}

// ---------------------------------------------------------------------------
// Lifetime / path
// ---------------------------------------------------------------------------
Config::Config(std::wstring path) noexcept {
    try {
        path_ = std::move(path);
    } catch (...) {
        path_.clear();
    }
}

void Config::set_path(std::wstring path) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        path_ = std::move(path);
    } catch (...) {
        // Keep the previous path.
    }
}

std::wstring Config::path() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return path_;
    } catch (...) {
        return {};
    }
}

// ---------------------------------------------------------------------------
// Load / save
// ---------------------------------------------------------------------------
bool Config::load(const std::wstring& path) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        path_ = path;
        sections_.clear();
        loaded_ = false;
        dirty_ = false;

        if (path_.empty()) {
            return false;
        }
        const std::filesystem::path file_path(path_);
        std::error_code ec;
        if (!std::filesystem::exists(file_path, ec) || ec) {
            return false;
        }

        std::ifstream file(file_path, std::ios::binary);
        if (!file.is_open()) {
            return false;
        }

        std::string current_section;
        std::string raw;
        while (std::getline(file, raw)) {
            if (!raw.empty() && raw.back() == '\r') {
                raw.pop_back();
            }
            const std::string text = trim(raw);
            if (text.empty() || text.front() == '#' || text.front() == ';') {
                continue;
            }
            if (text.front() == '[') {
                const std::size_t close = text.find(']');
                if (close != std::string::npos) {
                    current_section = lower(trim(std::string_view(text).substr(1, close - 1)));
                }
                continue;
            }
            const std::size_t equals = text.find('=');
            if (equals == std::string::npos) {
                continue;
            }
            const std::string key = lower(trim(std::string_view(text).substr(0, equals)));
            if (key.empty()) {
                continue;
            }
            const std::string value = parse_value(std::string_view(text).substr(equals + 1));
            sections_[current_section][key] = value;
        }
        loaded_ = true;
        return true;
    } catch (...) {
        return false;
    }
}

bool Config::load() noexcept {
    std::wstring target;
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        target = path_;
    } catch (...) {
        return false;
    }
    if (target.empty()) {
        target = default_path();
    }
    return load(target);
}

bool Config::save() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        if (path_.empty()) {
            return false;
        }
        const std::filesystem::path file_path(path_);
        std::error_code ec;
        if (file_path.has_parent_path()) {
            std::filesystem::create_directories(file_path.parent_path(), ec);
        }

        std::ofstream file(file_path, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            return false;
        }
        file << "# CaretakerVR configuration.\n";
        file << "# Format: [section] groups, key=value pairs, '#' starts a comment.\n";
        file << "# Delete this file to regenerate defaults.\n";
        for (const auto& [section_name, section] : sections_) {
            file << "\n[" << section_name << "]\n";
            for (const auto& [key, value] : section) {
                file << key << "=" << format_value(value) << "\n";
            }
        }
        file.flush();
        if (!file.good()) {
            return false;
        }
        dirty_ = false;
        return true;
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
Config::Sections::const_iterator Config::find_section_locked(std::string_view section) const {
    return sections_.find(lower(section));
}

Config::Section::const_iterator Config::find_key_locked(const Section& sec, std::string_view key) const {
    return sec.find(lower(key));
}

bool Config::loaded_from_file() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return loaded_;
    } catch (...) {
        return false;
    }
}

bool Config::dirty() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return dirty_;
    } catch (...) {
        return false;
    }
}

std::size_t Config::key_count() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        std::size_t total = 0;
        for (const auto& entry : sections_) {
            total += entry.second.size();
        }
        return total;
    } catch (...) {
        return 0;
    }
}

bool Config::has(std::string_view section, std::string_view key) const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        const auto sec = find_section_locked(section);
        if (sec == sections_.end()) {
            return false;
        }
        return find_key_locked(sec->second, key) != sec->second.end();
    } catch (...) {
        return false;
    }
}

std::string Config::get_string(std::string_view section, std::string_view key, std::string_view fallback) const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        const auto sec = find_section_locked(section);
        if (sec != sections_.end()) {
            const auto entry = find_key_locked(sec->second, key);
            if (entry != sec->second.end()) {
                return entry->second;
            }
        }
        return std::string(fallback);
    } catch (...) {
        try {
            return std::string(fallback);
        } catch (...) {
            return {};
        }
    }
}

bool Config::get_bool(std::string_view section, std::string_view key, bool fallback) const noexcept {
    const std::string raw = get_string(section, key, {});
    if (raw.empty()) {
        return fallback;
    }
    return parse_bool(raw, fallback);
}

int Config::get_int(std::string_view section, std::string_view key, int fallback) const noexcept {
    const std::string raw = get_string(section, key, {});
    if (raw.empty()) {
        return fallback;
    }
    return parse_int(raw, fallback);
}

double Config::get_double(std::string_view section, std::string_view key, double fallback) const noexcept {
    const std::string raw = get_string(section, key, {});
    if (raw.empty()) {
        return fallback;
    }
    return parse_double(raw, fallback);
}

void Config::set_locked(std::string_view section, std::string_view key, std::string value) noexcept {
    try {
        std::string section_name = lower(section);
        std::string key_name = lower(key);
        if (key_name.empty()) {
            return;
        }
        sections_[section_name][key_name] = std::move(value);
        dirty_ = true;
    } catch (...) {
        // Swallow: a failed config write must not disturb the game.
    }
}

void Config::set_bool(std::string_view section, std::string_view key, bool value) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        set_locked(section, key, value ? "true" : "false");
    } catch (...) {
    }
}

void Config::set_int(std::string_view section, std::string_view key, int value) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%d", value);
        set_locked(section, key, buffer);
    } catch (...) {
    }
}

void Config::set_double(std::string_view section, std::string_view key, double value) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        char buffer[48]{};
        std::snprintf(buffer, sizeof(buffer), "%.10g", value);
        set_locked(section, key, buffer);
    } catch (...) {
    }
}

void Config::set_string(std::string_view section, std::string_view key, std::string_view value) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        set_locked(section, key, std::string(value));
    } catch (...) {
    }
}

} // namespace cvr
