#include "core/group_splits.h"

#include <utility>

namespace geolabeller {

namespace {

// A group path without the slashes some are written with at their ends.
std::string own_path(std::string_view group_path) {
    while (!group_path.empty() && group_path.front() == '/') {
        group_path.remove_prefix(1);
    }
    while (!group_path.empty() && group_path.back() == '/') {
        group_path.remove_suffix(1);
    }
    return std::string(group_path);
}

}  // namespace

bool is_split(std::string_view word) {
    return word == kSplitTrain || word == kSplitValidate || word == kSplitTest;
}

bool is_split_choice(std::string_view word) {
    return is_split(word) || word == kSplitNone;
}

std::string_view split_title(std::string_view choice) {
    if (choice == kSplitTrain) return "Train";
    if (choice == kSplitValidate) return "Validate";
    if (choice == kSplitTest) return "Test";
    if (choice == kSplitNone) return "None";
    return {};
}

GivenSplit resolve_split(const SplitsByGroup& by_group,
                         std::string_view group_path) {
    std::string path = own_path(group_path);
    while (!path.empty()) {
        const auto found = by_group.find(path);
        if (found != by_group.end() && is_split_choice(found->second)) {
            return {found->second, path};
        }
        const size_t cut = path.find_last_of('/');
        path = cut == std::string::npos ? std::string() : path.substr(0, cut);
    }
    return {};
}

std::string split_of(const SplitsByGroup& by_group,
                     std::string_view group_path) {
    GivenSplit given = resolve_split(by_group, group_path);
    return is_split(given.split) ? std::move(given.split) : std::string();
}

bool set_split(SplitsByGroup& by_group, std::string_view group_path,
               std::string_view split) {
    const std::string path = own_path(group_path);
    if (path.empty() || (!split.empty() && !is_split_choice(split))) {
        return false;
    }
    const std::string wanted(is_split(split) ? split : kSplitNone);
    // What the group would be in with no entry of its own.
    SplitsByGroup others = by_group;
    others.erase(path);
    std::string inherited = split_of(others, path);
    if (inherited.empty()) inherited = std::string(kSplitNone);
    const auto own = by_group.find(path);
    if (wanted == inherited) {
        if (own == by_group.end()) return false;
        by_group.erase(own);
        return true;
    }
    if (own != by_group.end() && own->second == wanted) return false;
    by_group[path] = wanted;
    return true;
}

SplitsByGroup group_splits_from_json(const Json& data) {
    SplitsByGroup out;
    if (!data.is_object()) return out;
    for (const auto& [group, value] : data.items()) {
        if (!value.is_string()) continue;
        const std::string& word = value.get_ref<const std::string&>();
        if (is_split_choice(word)) out[group] = word;
    }
    return out;
}

Json group_splits_to_json(const SplitsByGroup& by_group) {
    Json out = Json::object();
    for (const auto& [group, split] : by_group) out[group] = split;
    return out;
}

std::string describe_split(std::string_view group_path,
                           std::string_view split) {
    std::string text = "\"" + std::string(group_path) + "\" is in ";
    if (is_split(split)) return text + "the " + std::string(split) + " set";
    return text + "no set";
}

}  // namespace geolabeller
