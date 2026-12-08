#pragma once

// The snippet strip: which labels the Snippet Editor works through - the
// Python app's SnippetStrip (app/snippet_editor/strip.py) without its
// widgets. The Class and Show choices with their live counts, the list
// in its order, the snippet in hand, the line explaining an empty list,
// one row per linked object, and stepping.
//
// A list widget's behaviour that the Python strip leans on is kept: a
// choice made again is no change (a combo's setCurrentIndex to the index
// it has), and moving off a row retires it when it no longer belongs.
// What the window draws - thumbnails, the rows in sight - is the window's.

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "view/snippet_entry.h"

namespace geolabeller::view {

class SnippetStrip {
public:
    // The Show filter's first choice; then a needs/done pair per
    // worklist, then "Classes differ".
    static constexpr int kFilterAll = 0;
    static constexpr int kFilterNeeds = 1;
    static constexpr int kFilterDone = 2;

    // One entry of the Class dropdown: "All classes" ("all:"), a class
    // ("class:<name>"), a line between them and the linked objects (a
    // separator: no text, no data), a linked object ("object:<id>").
    struct ClassItem {
        std::string text;
        std::string data;
        bool separator = false;
    };

    // -- told by the window --------------------------------------------------
    // The entry now in hand (nullptr: none), as the list's current row
    // changes. Entries live in the strip; a section edits one in place and
    // calls refresh().
    std::function<void(const SnippetEntry*)> on_picked;
    // The list was filled again: true when what it lists was chosen anew
    // (class, filter, worklists) - a grid beside it goes to its first
    // page - false when the same choice was refilled.
    std::function<void(bool chosen_anew)> on_rebuilt;

    // -- data in ---------------------------------------------------------------
    // Every label's entry. Kept in class, image name, label id order.
    void set_labels(std::vector<SnippetEntry> entries);
    // The project's classes: a class in view that lost its last snippet
    // stays in view.
    void set_known_classes(const std::vector<std::string>& names);
    // A needs/done pair on the filter for each; a choice still offered
    // stays chosen, else All.
    void set_worklists(std::vector<const Worklist*> worklists);
    const std::vector<const Worklist*>& worklists() const { return worklists_; }
    // One row per linked object, or every snippet.
    void set_one_per_object(bool on);
    bool one_per_object() const { return one_per_object_; }
    // The image the map shows, whose view stands for an object.
    void set_shown_image(std::string image_path);
    // Whether the current row is in someone's hand (the Single view shows
    // it): a refill keeps it listed though it no longer needs doing. The
    // Grid says not.
    bool current_in_hand = true;

    // -- the Class dropdown ---------------------------------------------------
    const std::vector<ClassItem>& class_items() const { return class_items_; }
    int class_index() const { return class_index_; }
    // The user's choice; the same one again changes nothing.
    void choose_class(int index);
    // One linked object listed, chosen for the user (a click in the linked
    // row); false when it is not offered.
    bool show_object(const std::string& object_id);
    // The class listed alone, the object listed, or nullopt.
    std::optional<std::string> shown_class() const;
    std::optional<std::string> shown_object() const;

    // -- the Show filter ---------------------------------------------------------
    const std::vector<std::string>& filter_texts() const { return filter_texts_; }
    int filter_mode() const { return filter_mode_; }
    void set_filter_mode(int mode);
    // The index of "Classes differ": after the needs/done pairs.
    int differ_mode() const { return 1 + 2 * static_cast<int>(worklists_.size()); }

    // -- the list ------------------------------------------------------------------
    // Label ids, in the list's order.
    const std::vector<LabelId>& rows() const { return rows_; }
    int row_count() const { return static_cast<int>(rows_.size()); }
    // The row in hand; -1 for none.
    int current_row() const;
    std::optional<LabelId> current_id() const { return current_id_; }
    SnippetEntry* current_entry();
    const SnippetEntry* current_entry() const;
    SnippetEntry* entry(LabelId id);
    const SnippetEntry* entry(LabelId id) const;
    const std::vector<SnippetEntry>& entries() const { return entries_; }
    // The entries, for a section editing their fields in place: the list's
    // order and rows stay as they are until refresh().
    std::vector<SnippetEntry>& entries_for_edit() { return entries_; }
    std::vector<const SnippetEntry*> listed_entries() const;
    // A row's text: the image (and its class when the list is not of one),
    // what the row stands for, each worklist's badge, the group folder.
    std::string caption(LabelId id) const;
    // The line under the list; empty when the list has snippets.
    const std::string& message() const { return message_; }

    // -- choosing a row ---------------------------------------------------------
    // The user's click on a row (or a step): in hand, the row left retired
    // when it no longer belongs.
    void set_current_row(int row);
    // A listed snippet in hand; false when it is not listed. One per
    // object, a view of a listed object that is not its row becomes the
    // object's row and is in hand.
    bool select(LabelId id);
    // Space and Ctrl+Space: the next or previous row, round the end.
    void cycle(int delta);

    // -- after an edit ------------------------------------------------------------
    // An entry changed in place (the one in hand by default): its count is
    // taken again. Not a refill: a snippet just finished stays listed.
    void refresh(std::optional<LabelId> id = std::nullopt);
    void refresh_many(const std::vector<LabelId>& ids);
    // Fill the list again for the choice as it is (Display Settings
    // changed, say).
    void refill() { rebuild(false); }

    // -- questions ------------------------------------------------------------------
    bool in_class(const SnippetEntry& entry) const;
    bool matches(const SnippetEntry& entry) const;
    bool classes_differ(const SnippetEntry& entry) const;
    // Is the list one row per object just now? Not while the dropdown
    // shows one object.
    bool collapsing() const;
    // The entries a value given to this one is given to: one per object,
    // every view of its object; else the entry alone.
    std::vector<SnippetEntry*> stands_for(LabelId id);
    // What an entry's row is listed under, the same before a refill and
    // after: its label - or, one per object, its object.
    std::string row_key(const SnippetEntry& entry) const;
    // The same for a label as it was: its class and object then.
    std::string row_key(LabelId id, const std::string& class_name,
                        const std::string& object_id) const;

private:
    void rebuild(bool chosen_anew, bool in_hand = true);
    void reset_filter(int mode);
    void update_counts();
    void update_message();
    void retire(LabelId id);
    void picked();
    std::optional<std::pair<const Worklist*, bool>> chosen() const;
    std::pair<std::string, std::string> shown() const;
    std::string object_key(const SnippetEntry& entry) const;
    const SnippetEntry& representative(
        const std::vector<const SnippetEntry*>& views) const;
    std::vector<const SnippetEntry*> one_row_per_object(
        const std::vector<const SnippetEntry*>& in_class,
        std::optional<LabelId> keep) const;
    std::vector<std::pair<std::string, std::string>> linked_objects() const;
    std::optional<int> object_row(const SnippetEntry& entry) const;
    int nearest_row(const std::vector<LabelId>& old_order, size_t at) const;
    int row_of(LabelId id) const;

    std::vector<SnippetEntry> entries_;
    std::unordered_map<LabelId, size_t> index_;     // label id -> entries_
    std::unordered_set<std::string> known_classes_;
    std::vector<const Worklist*> worklists_;
    bool one_per_object_ = false;
    std::optional<std::string> shown_image_;
    std::unordered_map<std::string, LabelId> preferred_;    // object -> view
    std::unordered_map<LabelId, int> object_sizes_;         // row -> views
    std::unordered_map<std::string, std::vector<size_t>> views_by_object_;
    std::unordered_set<std::string> differing_;

    std::vector<ClassItem> class_items_;
    int class_index_ = -1;
    std::vector<std::string> filter_texts_{"", ""};
    int filter_mode_ = kFilterAll;
    std::vector<LabelId> rows_;
    std::optional<LabelId> current_id_;
    std::string message_;
};

}  // namespace geolabeller::view
