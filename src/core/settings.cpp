#include "core/settings.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include "core/canonical_path.h"
#include "core/paths.h"
#include "core/project_io.h"

namespace geolabeller {

namespace {

constexpr const char* kRecentKey = "recent/projects";

// One file, however its path was spelled.
std::string compared(std::string_view path) {
    std::string key = canonical_path(path);
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return key;
}

}  // namespace

Settings::Settings(std::filesystem::path file) : file_(std::move(file)) {
    std::ifstream in(file_, std::ios::binary);
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    const Json read = Json::parse(text.str(), nullptr, false);
    if (read.is_object()) values_ = read;
}

void Settings::save() const {
    if (file_.empty()) return;
    try {
        std::error_code ignored;
        std::filesystem::create_directories(file_.parent_path(), ignored);
        write_json_file(values_, file_);
    } catch (const std::exception&) {
        // A setting that cannot be kept is not worth stopping the work for.
    }
}

bool Settings::has(std::string_view key) const {
    return values_.contains(std::string(key));
}

bool Settings::flag(std::string_view key, bool fallback) const {
    const auto found = values_.find(std::string(key));
    if (found == values_.end() || !found->is_boolean()) return fallback;
    return found->get<bool>();
}

double Settings::number(std::string_view key, double fallback) const {
    const auto found = values_.find(std::string(key));
    if (found == values_.end() || !found->is_number()) return fallback;
    return found->get<double>();
}

std::string Settings::text(std::string_view key,
                           std::string_view fallback) const {
    const auto found = values_.find(std::string(key));
    if (found == values_.end() || !found->is_string()) {
        return std::string(fallback);
    }
    return found->get<std::string>();
}

std::vector<std::string> Settings::strings(std::string_view key) const {
    std::vector<std::string> values;
    const auto found = values_.find(std::string(key));
    if (found == values_.end() || !found->is_array()) return values;
    for (const Json& item : *found) {
        if (item.is_string()) values.push_back(item.get<std::string>());
    }
    return values;
}

void Settings::set(std::string_view key, Json value) {
    const std::string name(key);
    const auto found = values_.find(name);
    if (found != values_.end() && *found == value) return;
    values_[name] = std::move(value);
    save();
}

void Settings::set_flag(std::string_view key, bool value) { set(key, value); }

void Settings::set_number(std::string_view key, double value) {
    set(key, value);
}

void Settings::set_text(std::string_view key, std::string_view value) {
    set(key, std::string(value));
}

void Settings::set_strings(std::string_view key,
                           const std::vector<std::string>& values) {
    set(key, values);
}

void Settings::remove(std::string_view key) {
    if (values_.erase(std::string(key)) != 0) save();
}

void Settings::merge(const Json& values) {
    if (!values.is_object() || values.empty()) return;
    for (const auto& [key, value] : values.items()) values_[key] = value;
    save();
}

std::vector<std::string> recent_projects(const Settings& settings) {
    return settings.strings(kRecentKey);
}

void remember_project(Settings& settings, std::string_view path) {
    if (path.empty()) return;
    const std::vector<std::string> known = settings.strings(kRecentKey);
    const std::string key = compared(path);
    // The spelling already listed wins, so an entry does not change shape
    // because it was typed differently this time.
    std::string first(path);
    std::vector<std::string> kept;
    bool found = false;
    for (const std::string& entry : known) {
        if (compared(entry) == key) {
            if (!found) first = entry;
            found = true;
        } else {
            kept.push_back(entry);
        }
    }
    if (kept.size() > kRecentLimit - 1) kept.resize(kRecentLimit - 1);
    kept.insert(kept.begin(), first);
    settings.set_strings(kRecentKey, kept);
}

void forget_project(Settings& settings, std::string_view path) {
    const std::string key = compared(path);
    std::vector<std::string> kept;
    for (const std::string& entry : settings.strings(kRecentKey)) {
        if (compared(entry) != key) kept.push_back(entry);
    }
    settings.set_strings(kRecentKey, kept);
}

void clear_recent_projects(Settings& settings) {
    settings.set_strings(kRecentKey, {});
}

}  // namespace geolabeller
