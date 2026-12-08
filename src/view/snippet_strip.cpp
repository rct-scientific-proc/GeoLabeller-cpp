#include "view/snippet_strip.h"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace geolabeller::view {

namespace {

constexpr const char* kAllClasses = "All classes";
constexpr const char* kMiddleDot = "\xC2\xB7";

// The first ``count`` characters of UTF-8 text, as Python's text[:count].
std::string first_characters(const std::string& text, size_t count) {
    size_t at = 0;
    for (size_t taken = 0; at < text.size() && taken < count; ++taken) {
        ++at;
        while (at < text.size() &&
               (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) {
            ++at;
        }
    }
    return text.substr(0, at);
}

// Python's text.partition(":") of a dropdown item's data.
std::pair<std::string, std::string> kind_and_value(const std::string& data) {
    const size_t colon = data.find(':');
    if (colon == std::string::npos) return {data, ""};
    return {data.substr(0, colon), data.substr(colon + 1)};
}

}  // namespace

// -- data in -------------------------------------------------------------------

void SnippetStrip::set_labels(std::vector<SnippetEntry> entries) {
    std::stable_sort(entries.begin(), entries.end(),
                     [](const SnippetEntry& a, const SnippetEntry& b) {
                         return std::tie(a.class_name, a.image_name, a.label_id) <
                                std::tie(b.class_name, b.image_name, b.label_id);
                     });
    entries_ = std::move(entries);
    index_.clear();
    for (size_t i = 0; i < entries_.size(); ++i) index_[entries_[i].label_id] = i;

    std::set<std::string> classes;
    for (const SnippetEntry& entry : entries_) classes.insert(entry.class_name);
    // What the dropdown had chosen, if anything ("all:" when nothing yet).
    const bool had = class_index_ >= 0 &&
                     class_index_ < static_cast<int>(class_items_.size()) &&
                     !class_items_[class_index_].separator;
    const std::optional<std::string> current =
        had ? std::optional<std::string>(class_items_[class_index_].data)
            : std::nullopt;
    const auto [kind, value] = kind_and_value(current.value_or("all:"));
    if (kind == "class" && known_classes_.count(value) != 0) {
        // The class in view stays in view with nothing listed when its
        // last snippet went, rather than falling to All classes.
        classes.insert(value);
    }
    class_items_.clear();
    class_items_.push_back({kAllClasses, "all:", false});
    for (const std::string& name : classes) {
        class_items_.push_back({name, "class:" + name, false});
    }
    // Then every linked object, so its views can be worked through
    // together.
    const auto objects = linked_objects();
    if (!objects.empty()) {
        class_items_.push_back({"", "", true});
        for (const auto& [object_id, text] : objects) {
            class_items_.push_back({text, "object:" + object_id, false});
        }
    }
    int index = -1;
    if (current) {
        for (size_t i = 0; i < class_items_.size(); ++i) {
            if (!class_items_[i].separator && class_items_[i].data == *current) {
                index = static_cast<int>(i);
                break;
            }
        }
    }
    class_index_ = index >= 0 ? index : 0;
    // A choice that is gone (its linked object, say) falls back to All
    // classes - with nothing in hand.
    rebuild(false, index >= 0 || kind == "all");
}

void SnippetStrip::set_known_classes(const std::vector<std::string>& names) {
    known_classes_ = std::unordered_set<std::string>(names.begin(), names.end());
}

void SnippetStrip::set_worklists(std::vector<const Worklist*> worklists) {
    const auto was = chosen();
    const bool was_differ = filter_mode_ == differ_mode();
    worklists_ = std::move(worklists);
    int mode = kFilterAll;
    if (was_differ) {
        mode = differ_mode();
    } else if (was) {
        const auto found =
            std::find(worklists_.begin(), worklists_.end(), was->first);
        if (found != worklists_.end()) {
            mode = 1 + 2 * static_cast<int>(found - worklists_.begin()) +
                   (was->second ? 1 : 0);
        }
    }
    reset_filter(mode);
}

void SnippetStrip::reset_filter(int mode) {
    filter_texts_.assign(2 + 2 * worklists_.size(), "");
    filter_mode_ = mode;
    rebuild(true);
}

void SnippetStrip::set_one_per_object(bool on) {
    if (on == one_per_object_) return;
    one_per_object_ = on;
    rebuild(false);
}

void SnippetStrip::set_shown_image(std::string image_path) {
    if (image_path.empty()) {
        shown_image_.reset();
    } else {
        shown_image_ = std::move(image_path);
    }
}

// -- the Class dropdown ------------------------------------------------------------

void SnippetStrip::choose_class(int index) {
    if (index < 0 || index >= static_cast<int>(class_items_.size())) return;
    if (class_items_[index].separator || index == class_index_) return;
    class_index_ = index;
    rebuild(true);
}

bool SnippetStrip::show_object(const std::string& object_id) {
    const std::string data = "object:" + object_id;
    for (size_t i = 0; i < class_items_.size(); ++i) {
        if (!class_items_[i].separator && class_items_[i].data == data) {
            choose_class(static_cast<int>(i));
            return true;
        }
    }
    return false;
}

std::pair<std::string, std::string> SnippetStrip::shown() const {
    if (class_index_ < 0 || class_index_ >= static_cast<int>(class_items_.size()) ||
        class_items_[class_index_].separator) {
        return {"all", ""};
    }
    return kind_and_value(class_items_[class_index_].data);
}

std::optional<std::string> SnippetStrip::shown_class() const {
    const auto [kind, value] = shown();
    if (kind == "class") return value;
    return std::nullopt;
}

std::optional<std::string> SnippetStrip::shown_object() const {
    const auto [kind, value] = shown();
    if (kind == "object") return value;
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>>
SnippetStrip::linked_objects() const {
    // (object_id, caption) for each object of two labels or more, in class
    // then name order.
    std::map<std::string, std::vector<const SnippetEntry*>> members;
    std::vector<std::string> order;
    for (const SnippetEntry& entry : entries_) {
        if (entry.object_id.empty()) continue;
        auto& group = members[entry.object_id];
        if (group.empty()) order.push_back(entry.object_id);
        group.push_back(&entry);
    }
    std::vector<std::tuple<std::string, std::string, std::string, std::string>> rows;
    for (const std::string& object_id : order) {
        const auto& group = members[object_id];
        if (group.size() < 2) continue;
        std::set<std::string> names;
        for (const SnippetEntry* entry : group) names.insert(entry->class_name);
        std::string classes;
        for (const std::string& name : names) {
            if (!classes.empty()) classes += "/";
            classes += name;
        }
        std::string named;
        for (const SnippetEntry* entry : group) {
            if (!entry->group_id.empty()) {
                named = entry->group_id;
                break;
            }
        }
        std::string text = classes + " " + kMiddleDot + " ";
        if (!named.empty()) text += named + " " + kMiddleDot + " ";
        text += "linked " + first_characters(object_id, 8) + " (" +
                std::to_string(group.size()) + " labels)";
        rows.emplace_back(classes, named, object_id, text);
    }
    std::sort(rows.begin(), rows.end());
    std::vector<std::pair<std::string, std::string>> out;
    for (auto& [classes, named, object_id, text] : rows) {
        out.emplace_back(object_id, text);
    }
    return out;
}

// -- the Show filter ---------------------------------------------------------------

void SnippetStrip::set_filter_mode(int mode) {
    if (mode < 0 || mode >= static_cast<int>(filter_texts_.size())) return;
    if (mode == filter_mode_) return;
    filter_mode_ = mode;
    rebuild(true);
}

std::optional<std::pair<const Worklist*, bool>> SnippetStrip::chosen() const {
    if (filter_mode_ <= kFilterAll) return std::nullopt;
    const int index = (filter_mode_ - 1) / 2;
    const bool done = (filter_mode_ - 1) % 2 != 0;
    if (index >= static_cast<int>(worklists_.size())) return std::nullopt;
    return std::make_pair(worklists_[index], done);
}

// -- questions -----------------------------------------------------------------------

std::string SnippetStrip::object_key(const SnippetEntry& entry) const {
    if (entry.object_id.empty()) return "l" + std::to_string(entry.label_id);
    return "o" + entry.object_id;
}

bool SnippetStrip::in_class(const SnippetEntry& entry) const {
    const auto [kind, value] = shown();
    if (kind == "object") return entry.object_id == value;
    if (kind == "class") return entry.class_name == value;
    return true;
}

bool SnippetStrip::classes_differ(const SnippetEntry& entry) const {
    return differing_.count(object_key(entry)) != 0;
}

bool SnippetStrip::matches(const SnippetEntry& entry) const {
    if (filter_mode_ == differ_mode()) return classes_differ(entry);
    const auto which = chosen();
    if (!which) return true;
    return which->first->is_done(entry) == which->second;
}

bool SnippetStrip::collapsing() const {
    return one_per_object_ && shown().first != "object";
}

std::vector<SnippetEntry*> SnippetStrip::stands_for(LabelId id) {
    std::vector<SnippetEntry*> out;
    SnippetEntry* own = entry(id);
    if (own == nullptr) return out;
    if (collapsing()) {
        const auto found = views_by_object_.find(object_key(*own));
        if (found != views_by_object_.end()) {
            for (size_t i : found->second) out.push_back(&entries_[i]);
            return out;
        }
    }
    out.push_back(own);
    return out;
}

std::string SnippetStrip::row_key(const SnippetEntry& entry) const {
    return row_key(entry.label_id, entry.class_name, entry.object_id);
}

std::string SnippetStrip::row_key(LabelId id, const std::string& class_name,
                                  const std::string& object_id) const {
    // What a label is listed under: its object's row when the list folds
    // objects (and the label is of the class shown), else its own.
    const std::string own = "l" + std::to_string(id);
    if (!collapsing()) return own;
    const auto [kind, value] = shown();
    if (kind != "class" || class_name == value) {
        return object_id.empty() ? own : "o" + object_id;
    }
    return own;
}

const SnippetEntry& SnippetStrip::representative(
    const std::vector<const SnippetEntry*>& views) const {
    const auto lowest = [](const std::vector<const SnippetEntry*>& among) {
        return *std::min_element(among.begin(), among.end(),
                                 [](const SnippetEntry* a, const SnippetEntry* b) {
                                     return a->label_id < b->label_id;
                                 });
    };
    if (shown_image_) {
        std::vector<const SnippetEntry*> on_shown;
        for (const SnippetEntry* entry : views) {
            if (entry->image_path == *shown_image_) on_shown.push_back(entry);
        }
        if (!on_shown.empty()) return *lowest(on_shown);
    }
    const auto preferred = preferred_.find(object_key(*views.front()));
    if (preferred != preferred_.end()) {
        for (const SnippetEntry* entry : views) {
            if (entry->label_id == preferred->second) return *entry;
        }
    }
    return *lowest(views);
}

std::vector<const SnippetEntry*> SnippetStrip::one_row_per_object(
    const std::vector<const SnippetEntry*>& in_class,
    std::optional<LabelId> keep) const {
    // In order of each object's first view: in_class is in the list's
    // order, and a row keeps its object's place whichever view it shows.
    std::vector<std::string> order;
    std::unordered_map<std::string, std::vector<const SnippetEntry*>> by_object;
    for (const SnippetEntry* entry : in_class) {
        auto& views = by_object[object_key(*entry)];
        if (views.empty()) order.push_back(object_key(*entry));
        views.push_back(entry);
    }
    std::vector<const SnippetEntry*> rows;
    rows.reserve(order.size());
    for (const std::string& key : order) {
        const auto& views = by_object[key];
        const SnippetEntry* in_hand = nullptr;
        if (keep) {
            for (const SnippetEntry* entry : views) {
                if (entry->label_id == *keep) {
                    in_hand = entry;
                    break;
                }
            }
        }
        rows.push_back(in_hand != nullptr ? in_hand : &representative(views));
    }
    return rows;
}

// -- the list --------------------------------------------------------------------------

int SnippetStrip::row_of(LabelId id) const {
    const auto found = std::find(rows_.begin(), rows_.end(), id);
    return found == rows_.end() ? -1 : static_cast<int>(found - rows_.begin());
}

int SnippetStrip::current_row() const {
    return current_id_ ? row_of(*current_id_) : -1;
}

SnippetEntry* SnippetStrip::entry(LabelId id) {
    const auto found = index_.find(id);
    return found == index_.end() ? nullptr : &entries_[found->second];
}

const SnippetEntry* SnippetStrip::entry(LabelId id) const {
    const auto found = index_.find(id);
    return found == index_.end() ? nullptr : &entries_[found->second];
}

SnippetEntry* SnippetStrip::current_entry() {
    return current_id_ ? entry(*current_id_) : nullptr;
}

const SnippetEntry* SnippetStrip::current_entry() const {
    return current_id_ ? entry(*current_id_) : nullptr;
}

std::vector<const SnippetEntry*> SnippetStrip::listed_entries() const {
    std::vector<const SnippetEntry*> out;
    out.reserve(rows_.size());
    for (LabelId id : rows_) out.push_back(entry(id));
    return out;
}

std::string SnippetStrip::caption(LabelId id) const {
    const SnippetEntry* found = entry(id);
    if (found == nullptr) return "";
    std::string text = found->image_name;
    if (!shown_class()) {        // all classes, or an object
        text = found->class_name + "  " + kMiddleDot + "  " + text;
    }
    std::vector<std::string> notes;
    const auto views = object_sizes_.find(id);
    if (views != object_sizes_.end() && views->second > 1) {
        notes.push_back(std::to_string(views->second) + " views");
    }
    if (classes_differ(*found)) notes.push_back("classes differ");
    if (!notes.empty()) {
        text += "  (";
        for (size_t i = 0; i < notes.size(); ++i) {
            if (i) text += ", ";
            text += notes[i];
        }
        text += ")";
    }
    for (const Worklist* worklist : worklists_) text += worklist->badge(*found);
    if (!found->group.empty()) text += "\n" + found->group;
    return text;
}

// -- choosing a row ----------------------------------------------------------------------

void SnippetStrip::picked() {
    if (on_picked) on_picked(current_entry());
}

void SnippetStrip::set_current_row(int row) {
    if (row < 0 || row >= row_count()) return;
    const int was = current_row();
    if (row == was) return;
    const std::optional<LabelId> previous =
        was >= 0 ? std::optional<LabelId>(rows_[was]) : std::nullopt;
    current_id_ = rows_[row];
    picked();
    if (previous) retire(*previous);
}

bool SnippetStrip::select(LabelId id) {
    int row = row_of(id);
    if (row < 0 && collapsing()) {
        const SnippetEntry* found = entry(id);
        if (found != nullptr) {
            const std::string key = object_key(*found);
            bool listed = false;
            for (LabelId other : rows_) {
                if (object_key(*entry(other)) == key) {
                    listed = true;
                    break;
                }
            }
            if (listed) {
                // The view the user asked to see: its object's row now.
                preferred_[key] = id;
                current_id_ = id;
                rebuild(false);
                row = row_of(id);
            }
        }
    }
    if (row < 0) return false;
    set_current_row(row);
    return true;
}

void SnippetStrip::cycle(int delta) {
    const int count = row_count();
    if (count == 0) return;
    const int row = current_row();
    set_current_row((((row + delta) % count) + count) % count);
}

void SnippetStrip::retire(LabelId id) {
    // A snippet that no longer belongs goes once the user has left it.
    const SnippetEntry* found = entry(id);
    const int row = row_of(id);
    if (found == nullptr || row < 0 || matches(*found)) return;
    if (current_id_ == id) return;
    rows_.erase(rows_.begin() + row);
    update_message();
}

// -- after an edit -------------------------------------------------------------------------

void SnippetStrip::refresh(std::optional<LabelId>) {
    // Captions are made as they are drawn: only the counts wait for this.
    update_counts();
}

void SnippetStrip::refresh_many(const std::vector<LabelId>&) {
    update_counts();
}

// -- building --------------------------------------------------------------------------------

void SnippetStrip::rebuild(bool chosen_anew, bool in_hand) {
    // The order before this refill, for landing near a snippet that has
    // gone from the list.
    const std::vector<LabelId> old_order = rows_;
    rows_.clear();
    views_by_object_.clear();
    for (size_t i = 0; i < entries_.size(); ++i) {
        views_by_object_[object_key(entries_[i])].push_back(i);
    }
    differing_.clear();
    for (const auto& [key, group] : views_by_object_) {
        std::set<std::string> names;
        for (size_t i : group) names.insert(entries_[i].class_name);
        if (names.size() > 1) differing_.insert(key);
    }
    const std::optional<LabelId> keep = current_id_;
    std::vector<const SnippetEntry*> candidates;
    for (const SnippetEntry& entry : entries_) {
        if (in_class(entry)) candidates.push_back(&entry);
    }
    object_sizes_.clear();
    if (collapsing()) {
        candidates = one_row_per_object(candidates, keep);
        for (const SnippetEntry* row : candidates) {
            object_sizes_[row->label_id] = static_cast<int>(
                views_by_object_[object_key(*row)].size());
        }
    }
    for (const SnippetEntry* entry : candidates) {
        // A refill keeps the snippet in hand listed though it no longer
        // needs doing: it is retired when the user moves off it.
        if (!matches(*entry) &&
            (chosen_anew || !current_in_hand || entry->label_id != keep)) {
            continue;
        }
        rows_.push_back(entry->label_id);
    }
    update_counts();
    if (!rows_.empty() && in_hand) {
        int row = 0;
        const SnippetEntry* kept = keep ? entry(*keep) : nullptr;
        std::optional<int> by_object;
        if (keep && row_of(*keep) >= 0) {
            row = row_of(*keep);
        } else if (collapsing() && kept != nullptr &&
                   (by_object = object_row(*kept))) {
            // The object in hand, by whichever view stands for it now.
            row = *by_object;
        } else if (!chosen_anew && keep) {
            const auto at = std::find(old_order.begin(), old_order.end(), *keep);
            if (at != old_order.end()) {
                // Gone from the list (its class changed, say): the next one
                // still listed, as stepping would.
                row = nearest_row(old_order,
                                  static_cast<size_t>(at - old_order.begin()));
            }
        }
        current_id_ = rows_[row];
        picked();
    } else {
        current_id_.reset();
        picked();
    }
    update_message();
    if (on_rebuilt) on_rebuilt(chosen_anew);
}

std::optional<int> SnippetStrip::object_row(const SnippetEntry& entry) const {
    const std::string key = object_key(entry);
    for (size_t row = 0; row < rows_.size(); ++row) {
        if (object_key(*this->entry(rows_[row])) == key) {
            return static_cast<int>(row);
        }
    }
    return std::nullopt;
}

int SnippetStrip::nearest_row(const std::vector<LabelId>& old_order,
                              size_t at) const {
    for (size_t i = at + 1; i < old_order.size(); ++i) {
        const int row = row_of(old_order[i]);
        if (row >= 0) return row;
    }
    for (size_t i = at; i-- > 0;) {
        const int row = row_of(old_order[i]);
        if (row >= 0) return row;
    }
    return 0;
}

void SnippetStrip::update_counts() {
    // For the class in view: the number left to do falls as the work is
    // done. One per object, objects, each by the view standing for it.
    std::vector<const SnippetEntry*> in_view;
    for (const SnippetEntry& entry : entries_) {
        if (in_class(entry)) in_view.push_back(&entry);
    }
    const bool objects = collapsing();
    if (objects) in_view = one_row_per_object(in_view, current_id_);
    std::vector<std::string> texts;
    texts.push_back("All (" + std::to_string(in_view.size()) +
                    (objects ? " objects" : "") + ")");
    for (const Worklist* worklist : worklists_) {
        size_t done = 0;
        for (const SnippetEntry* entry : in_view) {
            if (worklist->is_done(*entry)) ++done;
        }
        texts.push_back(worklist->needs + " (" +
                        std::to_string(in_view.size() - done) + ")");
        texts.push_back(worklist->done + " (" + std::to_string(done) + ")");
    }
    size_t differ = 0;
    for (const SnippetEntry* entry : in_view) {
        if (classes_differ(*entry)) ++differ;
    }
    texts.push_back("Classes differ (" + std::to_string(differ) + ")");
    filter_texts_ = std::move(texts);
}

void SnippetStrip::update_message() {
    if (!rows_.empty() || entries_.empty()) {
        message_.clear();
        return;
    }
    const auto which = chosen();
    if (filter_mode_ == differ_mode()) {
        message_ = "Every object's views agree on a class.";
    } else if (!which) {
        message_ = "No snippets in this class.";
    } else if (which->second) {
        message_ = which->first->none_done;
    } else {
        message_ = which->first->nothing_left;
    }
}

}  // namespace geolabeller::view
