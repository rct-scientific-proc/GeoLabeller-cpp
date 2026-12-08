#pragma once

// What the app remembers between runs: switches, recent projects, the
// user's name. One JSON file in the per-user settings folder.
//
// Whoever needs a setting is handed a Settings; nothing reaches for the
// user's file by itself. A test makes one with no file, and so can never
// read or change what the user has set.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"

namespace geolabeller {

class Settings {
public:
    // Kept in memory only.
    Settings() = default;
    // Read from ``file`` now (a missing or unreadable file is no settings)
    // and written back on every change.
    explicit Settings(std::filesystem::path file);

    bool has(std::string_view key) const;
    bool flag(std::string_view key, bool fallback) const;
    double number(std::string_view key, double fallback) const;
    std::string text(std::string_view key, std::string_view fallback = {}) const;
    std::vector<std::string> strings(std::string_view key) const;

    void set_flag(std::string_view key, bool value);
    void set_number(std::string_view key, double value);
    void set_text(std::string_view key, std::string_view value);
    void set_strings(std::string_view key,
                     const std::vector<std::string>& values);
    void remove(std::string_view key);
    // Every key of ``values`` (an object) set to its value, and the file
    // written once: settings brought from elsewhere (core/settings_import).
    void merge(const Json& values);

    const std::filesystem::path& file() const { return file_; }

private:
    void set(std::string_view key, Json value);
    void save() const;

    std::filesystem::path file_;
    Json values_ = Json::object();
};

// The projects opened lately, newest first: at most ``kRecentLimit``, one
// entry a file however its path is spelled.
inline constexpr size_t kRecentLimit = 10;
std::vector<std::string> recent_projects(const Settings& settings);
void remember_project(Settings& settings, std::string_view path);
void forget_project(Settings& settings, std::string_view path);
void clear_recent_projects(Settings& settings);

}  // namespace geolabeller
