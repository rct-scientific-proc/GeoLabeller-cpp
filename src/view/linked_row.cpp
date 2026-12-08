#include "view/linked_row.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace geolabeller::view {

void LinkedRow::clear() {
    ids_.clear();
    where_.clear();
}

void LinkedRow::show_for(const SnippetEntry* entry,
                         const std::vector<SnippetEntry>& all) {
    current_.reset();
    if (entry == nullptr) {
        clear();
        title_.clear();
        class_buttons_.clear();
        return;
    }
    current_ = entry->label_id;
    std::vector<const SnippetEntry*> members;
    for (const SnippetEntry& other : all) {
        if (other.object_id == entry->object_id) members.push_back(&other);
    }
    std::sort(members.begin(), members.end(),
              [](const SnippetEntry* a, const SnippetEntry* b) {
                  return std::tie(a->image_name, a->label_id) <
                         std::tie(b->image_name, b->label_id);
              });
    if (members.size() < 2) {
        current_.reset();               // nothing to unlink
        clear();
        title_.clear();
        class_buttons_.clear();
        return;
    }
    // The same snippets cut from the same places: a recaption will do. A
    // view moved, or on another image now, is read again.
    std::vector<Where> where;
    for (const SnippetEntry* member : members) {
        where.push_back({member->label_id, member->image_path, member->pixel_x,
                         member->pixel_y});
    }
    if (where != where_) {
        where_ = std::move(where);
        ++generation_;
    }
    ids_.clear();
    for (const SnippetEntry* member : members) ids_.push_back(member->label_id);

    title_ = count_text(members);
    if (!entry->group_id.empty()) title_ += " - " + entry->group_id;
    std::map<std::string, int> counts;
    for (const SnippetEntry* member : members) ++counts[member->class_name];
    if (counts.size() > 1) {
        title_ += "  -  classes differ: ";
        bool first = true;
        for (const auto& [name, count] : counts) {    // sorted by name
            if (!first) title_ += ", ";
            title_ += name;
            first = false;
        }
    }
    class_buttons_.clear();
    if (counts.size() > 1) {
        class_buttons_.assign(counts.begin(), counts.end());
        std::stable_sort(class_buttons_.begin(), class_buttons_.end(),
                         [](const auto& a, const auto& b) {
                             return a.second != b.second ? a.second > b.second
                                                         : a.first < b.first;
                         });
    }
}

std::string LinkedRow::caption(const SnippetEntry& entry,
                               const std::string& badges) {
    std::string text = entry.image_name + "\n" + entry.class_name + badges;
    if (!entry.group.empty()) text += "\n" + entry.group;
    return text;
}

std::string LinkedRow::count_text(
    const std::vector<const SnippetEntry*>& members) {
    std::set<std::string> paths;
    for (const SnippetEntry* member : members) paths.insert(member->image_path);
    const size_t images = paths.size();
    if (images == members.size()) {
        return "This object in " + std::to_string(images) + " images";
    }
    return "This object: " + std::to_string(members.size()) + " labels in " +
           std::to_string(images) + " image" + (images != 1 ? "s" : "");
}

}  // namespace geolabeller::view
