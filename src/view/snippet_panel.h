#pragma once

// The Snippet Panel: every label as the exports would write it, in one
// column beside the map (View > Snippet Panel) - the Python app's
// SnippetPanel (app/snippet_panel.py), as a model with no window: which
// labels it lists, in what order, under what caption, and the choices of
// its two boxes.
//
// All, one class ("All: boat"), or Linked only - and then every linked
// object, or one ("Aurora  (3)", "(unnamed) 3f2a91c0  (2)"). The size is
// the snippet's in source pixels round each label.

#include <optional>
#include <string>
#include <vector>

#include "view/snippet_entry.h"

namespace geolabeller::view {

class SnippetPanel {
public:
    static constexpr const char* kAll = "All";
    static constexpr const char* kLinked = "Linked only";
    static constexpr const char* kClassPrefix = "All: ";
    static constexpr const char* kAllGroups = "All groups";
    static constexpr int kSizeMin = 32;
    static constexpr int kSizeMax = 512;
    static constexpr int kSizeStep = 32;
    static constexpr int kDefaultSize = 128;
    // Shown 1:1 up to this; a larger snippet is shown smaller.
    static constexpr int kDisplayMax = 256;

    // The project's labels, in its order (image by image): the choices
    // kept where they still exist, else All.
    void set_labels(std::vector<SnippetEntry> entries);

    // The filter box: All, "All: <class>" for each class (sorted), Linked only.
    const std::vector<std::string>& filter_choices() const { return filters_; }
    int filter_index() const { return filter_; }
    void set_filter(int index);
    // Linked only: the second box, of linked objects, is shown.
    bool groups_shown() const;

    struct Group {
        std::string text;                       // "Aurora  (3)"
        std::optional<std::string> object_id;   // none: All groups
    };
    const std::vector<Group>& group_choices() const { return groups_; }
    int group_index() const { return group_; }
    void set_group(int index);

    // Source pixels round each label; and as shown.
    int size() const { return size_; }
    void set_size(int size);
    int display_px() const;

    // The labels listed, in order.
    std::vector<const SnippetEntry*> tiles() const;
    const SnippetEntry* entry(LabelId id) const;
    // How many labels it holds, listed or not.
    size_t label_count() const { return entries_.size(); }

    // "[G-7]  boat  ·  pass_1": the Group ID first when there is one.
    static std::string caption(const SnippetEntry& entry);
    // "boat on pass_1.tif", and "\nGroup: G-7".
    static std::string tooltip(const SnippetEntry& entry);

private:
    void refresh_filters();
    void refresh_groups();

    std::vector<SnippetEntry> entries_;
    std::vector<std::string> filters_{kAll, kLinked};
    int filter_ = 0;
    std::vector<Group> groups_{Group{kAllGroups, std::nullopt}};
    int group_ = 0;
    int size_ = kDefaultSize;
};

}  // namespace geolabeller::view
