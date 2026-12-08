#include "view/snippet_panel.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

#include "core/python_text.h"
#include "core/canonical_path.h"

namespace geolabeller::view {

namespace {

// The first ``count`` characters, as Python's text[:count].
std::string head(const std::string& text, size_t count) {
    const std::u32string points = code_points(text);
    return utf8(std::u32string_view(points).substr(0, count));
}

}  // namespace

void SnippetPanel::set_labels(std::vector<SnippetEntry> entries) {
    entries_ = std::move(entries);
    refresh_filters();
    refresh_groups();
}

void SnippetPanel::refresh_filters() {
    std::set<std::string> classes;
    for (const SnippetEntry& entry : entries_) classes.insert(entry.class_name);
    std::vector<std::string> wanted{kAll};
    for (const std::string& name : classes) wanted.push_back(kClassPrefix + name);
    wanted.push_back(kLinked);
    if (wanted == filters_) return;
    // The choice kept when it is still offered, else All.
    const std::string current = filters_[static_cast<size_t>(filter_)];
    filters_ = std::move(wanted);
    const auto at = std::find(filters_.begin(), filters_.end(), current);
    filter_ = at == filters_.end() ? 0 : static_cast<int>(at - filters_.begin());
}

void SnippetPanel::refresh_groups() {
    // One per linked object, by its Group ID where one is set - the last
    // one set, in the project's order - else by its id; keyed by the id,
    // so two objects of one name stay two.
    struct Found {
        std::string name;
        int count = 0;
        size_t first = 0;
    };
    std::map<std::string, Found> found;
    size_t order = 0;
    for (const SnippetEntry& entry : entries_) {
        if (!entry.linked) continue;
        auto [at, added] = found.try_emplace(entry.object_id);
        if (added) at->second.first = order++;
        if (!entry.group_id.empty()) at->second.name = entry.group_id;
        ++at->second.count;
    }
    std::vector<std::pair<std::string, Found>> sorted(found.begin(), found.end());
    // Named ones first, by name whatever its case; unnamed after, by id;
    // ties as first met. (Python lowers the names, and casefold differs
    // from lower only for a few letters, such as the German sharp s.)
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.second.first < b.second.first;
    });
    const auto key = [](const std::pair<std::string, Found>& group) {
        return group.second.name.empty()
                   ? std::make_tuple(1, group.first)
                   : std::make_tuple(0, python_casefold(group.second.name));
    };
    std::stable_sort(sorted.begin(), sorted.end(),
                     [&](const auto& a, const auto& b) { return key(a) < key(b); });
    const std::optional<std::string> current = groups_[static_cast<size_t>(group_)].object_id;
    groups_.assign(1, Group{kAllGroups, std::nullopt});
    group_ = 0;
    for (const auto& [object_id, group] : sorted) {
        const std::string shown =
            group.name.empty() ? "(unnamed) " + head(object_id, 8) : group.name;
        groups_.push_back(
            Group{shown + "  (" + std::to_string(group.count) + ")", object_id});
        if (current && *current == object_id) {
            group_ = static_cast<int>(groups_.size()) - 1;
        }
    }
}

void SnippetPanel::set_filter(int index) {
    if (index >= 0 && index < static_cast<int>(filters_.size())) filter_ = index;
}

bool SnippetPanel::groups_shown() const {
    return filters_[static_cast<size_t>(filter_)] == kLinked;
}

void SnippetPanel::set_group(int index) {
    if (index >= 0 && index < static_cast<int>(groups_.size())) group_ = index;
}

void SnippetPanel::set_size(int size) {
    size_ = std::max(kSizeMin, std::min(kSizeMax, size));
}

int SnippetPanel::display_px() const { return std::min(size_, kDisplayMax); }

std::vector<const SnippetEntry*> SnippetPanel::tiles() const {
    std::vector<const SnippetEntry*> out;
    const std::string& choice = filters_[static_cast<size_t>(filter_)];
    if (choice == kLinked) {
        const std::optional<std::string>& wanted =
            groups_[static_cast<size_t>(group_)].object_id;
        for (const SnippetEntry& entry : entries_) {
            if (entry.linked && (!wanted || entry.object_id == *wanted)) {
                out.push_back(&entry);
            }
        }
        return out;
    }
    const std::string prefix = kClassPrefix;
    const bool one_class = choice.compare(0, prefix.size(), prefix) == 0;
    const std::string wanted = one_class ? choice.substr(prefix.size()) : std::string();
    for (const SnippetEntry& entry : entries_) {
        if (!one_class || entry.class_name == wanted) out.push_back(&entry);
    }
    return out;
}

const SnippetEntry* SnippetPanel::entry(LabelId id) const {
    for (const SnippetEntry& entry : entries_) {
        if (entry.label_id == id) return &entry;
    }
    return nullptr;
}

std::string SnippetPanel::caption(const SnippetEntry& entry) {
    std::string caption = entry.class_name + "  \xC2\xB7  " + entry.image_name;
    if (!entry.group_id.empty()) caption = "[" + entry.group_id + "]  " + caption;
    return caption;
}

std::string SnippetPanel::tooltip(const SnippetEntry& entry) {
    std::string text = entry.class_name + " on " + base_name(entry.image_path);
    if (!entry.group_id.empty()) text += "\nGroup: " + entry.group_id;
    return text;
}

}  // namespace geolabeller::view
