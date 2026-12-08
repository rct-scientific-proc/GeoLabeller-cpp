#pragma once

// The Single view's linked row: every view of the object in hand, side by
// side - the Python app's LinkedRow (app/snippet_editor/linked_row.py),
// with no window. Linked labels are one object seen on several images,
// and what they record should agree; under the snippet being worked on
// each view shows its image, class and the list's badges, so a
// disagreement shows at a glance. Hidden for a label that is alone.
//
// The row holds label ids; what it says of them is read from the strip's
// entries as they are now (an edit shows at the next caption).

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "view/snippet_entry.h"

namespace geolabeller::view {

class LinkedRow {
public:
    // The row for ``entry`` among ``all`` (the strip's entries): its
    // object's views by image name, then label id; none, or a label alone,
    // hides it.
    void show_for(const SnippetEntry* entry, const std::vector<SnippetEntry>& all);
    // The pictures are to be read again (the Display Settings changed).
    void redraw() { ++generation_; }

    bool visible() const { return !ids_.empty(); }
    // The views, in the row's order.
    const std::vector<LabelId>& ids() const { return ids_; }
    // The view in hand (bold, and the one Unlink takes out).
    std::optional<LabelId> current() const { return current_; }
    // "This object in 3 images - G-12  -  classes differ: boat, ship".
    const std::string& title() const { return title_; }
    // One "All as <class> (n)" per class the views carry, most views
    // first - only while they differ.
    const std::vector<std::pair<std::string, int>>& class_buttons() const {
        return class_buttons_;
    }
    // Counts up whenever the row's pictures must be read again: other
    // views, a view moved or on another image, or redraw().
    std::uint64_t generation() const { return generation_; }

    // A view's caption: its image, its class and ``badges``, its group.
    static std::string caption(const SnippetEntry& entry,
                               const std::string& badges);
    // "This object in 3 images", or "This object: 3 labels in 2 images".
    static std::string count_text(const std::vector<const SnippetEntry*>& members);

private:
    struct Where {
        LabelId id = 0;
        std::string path;
        double x = 0.0, y = 0.0;
        bool operator==(const Where&) const = default;
    };
    void clear();

    std::vector<LabelId> ids_;
    std::vector<Where> where_;
    std::optional<LabelId> current_;
    std::string title_;
    std::vector<std::pair<std::string, int>> class_buttons_;
    std::uint64_t generation_ = 0;
};

}  // namespace geolabeller::view
