#pragma once

// The Snippet Editor's sections other than Masks, as models with no window:
// what each holds for the snippet in hand, what it says, and what an edit
// does - the Python app's NotesSection, OrientationSection (with the
// Grid's orientation storing, OrientationEditor.orient_from_source_line),
// SizeSection, ConfidenceSection and ReviewSection (app/snippet_editor/).
//
// A section edits the strip's entry in place - the list already shows the
// new value - and tells the window through SectionOut: the value for the
// main window to store (one undo step each, or one for reports made in one
// turn), and which entries changed, for the list, the linked row and every
// section to show again.

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/project.h"
#include "view/snippet_entry.h"
#include "view/snippet_strip.h"

namespace geolabeller::view {

// A drag shorter than this, in screen pixels, is a click.
inline constexpr double kOrientMinDragPx = 6.0;

// What the sections tell the window. Unset ones are not called.
struct SectionOut {
    // For the main window to store.
    std::function<void(LabelId, std::optional<double> px_rad,
                       std::optional<double> deg, bool derived)>
        orientation_changed;
    std::function<void(LabelId, std::optional<double> length_m,
                       std::optional<double> width_m)>
        size_changed;
    std::function<void(LabelId, int)> confidence_changed;
    std::function<void(const std::vector<LabelId>&, int)> confidences_changed;
    std::function<void(LabelId, const std::string&)> review_changed;
    std::function<void(const std::vector<LabelId>&, const std::string&)>
        reviews_changed;
    std::function<void(LabelId)> remove_requested;
    std::function<void(LabelId, const std::string&)> description_changed;
    std::function<void(LabelId, const std::string&)> group_id_changed;
    // For the window: entries edited here, shown again everywhere.
    std::function<void(LabelId)> entry_changed;
    std::function<void(const std::vector<LabelId>&)> entries_changed;
    // A key finished the snippet in hand: on to the next.
    std::function<void()> advance_requested;
};

// Where an image lies on the ground, as the sections read it from the file
// (the project's record of an image can predate its georeferencing): the
// image with its size, and its transform and CRS only when the CRS reaches
// the ground. Null for a file that cannot be read.
using SnippetGeoLookup =
    std::function<const ImageEntry*(const std::string& image_path)>;

// -- Notes ----------------------------------------------------------------------------

// The label's description (its own) and its object's Group ID (every
// linked label's), stored when the field is left.
class NotesSection {
public:
    NotesSection(SnippetStrip& strip, const SectionOut& out)
        : strip_(strip), out_(out) {}

    // The snippet in hand changed: a note still being typed is stored on
    // the snippet it was typed on first.
    void show_entry(SnippetEntry* entry);
    void refresh(LabelId id);

    // The fields, as typed. ``*_typed`` is set by the window when the text
    // changes in the field.
    std::string description;
    std::string group_id;
    bool description_typed = false;
    bool group_typed = false;

    // The field was left (a click elsewhere, Ctrl+Enter, Enter).
    void store_description();
    void store_group_id();
    // Escape: what is stored, back in the fields.
    void put_back() { fill(); }

    bool enabled() const { return held() != nullptr; }

private:
    void fill();
    SnippetEntry* held() const { return id_ ? strip_.entry(*id_) : nullptr; }

    SnippetStrip& strip_;
    const SectionOut& out_;
    std::optional<LabelId> id_;
};

// -- Orientation ---------------------------------------------------------------------

// Headings drawn tail to nose - on a Grid cell or with the Single view's
// Orient tool - and carried to the object's other views.
class OrientationSection {
public:
    OrientationSection(SnippetStrip& strip, const SectionOut& out,
                       SnippetGeoLookup geo)
        : strip_(strip), out_(out), geo_(std::move(geo)) {}

    // "Apply heading to linked labels" (on at the start, not remembered).
    bool propagate = true;

    // A line drawn across a Grid cell, in the cell's snippet pixels (its
    // window is SnippetGrid::kCellPx square round the label).
    void grid_line(LabelId id, double sx, double sy, double ex, double ey);
    // A line in the image's own pixels: the one way a drawn heading is
    // stored, whichever view it was drawn in.
    void orient_from_source_line(LabelId id, double col_start, double row_start,
                                 double col_end, double row_end);
    // Right-click, or the panel's Clear.
    void clear(LabelId id);
    // The Single view's Orient tool: a line in snippet pixels of the window
    // whose corner in the image is ``corner``, and its right-click - both
    // for the snippet in hand.
    void single_line(double sx, double sy, double ex, double ey,
                     std::array<int, 2> corner);
    void clear_in_hand();

    // The section's panel, for the snippet in hand.
    void show_entry(const SnippetEntry* entry) {
        id_ = entry != nullptr ? std::optional<LabelId>(entry->label_id) : std::nullopt;
    }
    void refresh(LabelId) {}
    std::string readout() const;
    bool can_clear() const;
    std::optional<LabelId> in_hand() const;

    // The Single view's arrow: through the label's own pixel, in snippet
    // pixels of the window whose corner is ``corner``.
    struct Arrow {
        double angle_rad = 0.0;
        bool derived = false;       // carried from a linked label: violet
        double x = 0.0, y = 0.0;
    };
    std::optional<Arrow> arrow(std::array<int, 2> corner, bool shown) const;

private:
    void carry(const SnippetEntry& source, std::optional<double> deg);
    SnippetEntry* held() const { return id_ ? strip_.entry(*id_) : nullptr; }

    SnippetStrip& strip_;
    const SectionOut& out_;
    SnippetGeoLookup geo_;
    std::optional<LabelId> id_;
};

// -- Size --------------------------------------------------------------------------------

// A length and width measured with the Measure tool, in metres on the
// ground: the first line the length, the next the width, and a further
// line the width again.
class SizeSection {
public:
    enum class Target { Length, Width };

    SizeSection(SnippetStrip& strip, const SectionOut& out, SnippetGeoLookup geo)
        : strip_(strip), out_(out), geo_(std::move(geo)) {}

    // "Apply size to linked labels" (remembered per user, by the window).
    bool share_with_linked = false;
    // The section switched on: off, nothing is measured or drawn.
    bool shown = true;

    // ``corner``: the Single view's window's corner in the image, which a
    // line drawn on it is taken from.
    void show_entry(SnippetEntry* entry, std::array<int, 2> corner);
    // The label was edited: shown again, the line being drawn forgotten.
    void refresh(LabelId id);
    // The corner moved (the snippet's window read again at another size).
    void set_corner(std::array<int, 2> corner) { corner_ = corner; }

    Target target() const { return target_; }
    void set_target(Target target) { target_ = target; }
    // There are metres to measure: a snippet in hand, on a georeferenced
    // image.
    bool available() const;

    // A line being drawn and one let go, in snippet pixels.
    void line_moved(double sx, double sy, double ex, double ey);
    void line_drawn(double sx, double sy, double ex, double ey);
    // Right-click with the Measure tool, or the panel's Clear.
    void clear();
    // L and W: which line is next; false when there is nothing to measure.
    bool key(char letter);

    // The panel's words.
    std::string length_text() const;    // "Length: 12.3 m", "Length: not measured"
    std::string width_text() const;
    std::string live_text() const { return live_; }
    std::string note() const;            // no georeferencing
    bool can_clear() const;
    // This session's lines on the snippet in hand, in snippet pixels, each
    // with its caption ("L 12.3 m").
    struct Line {
        double sx, sy, ex, ey;
        std::string caption;
    };
    std::vector<Line> lines() const;

private:
    const ImageEntry* image() const;
    void commit(SnippetEntry& entry);
    SnippetEntry* held() const { return id_ ? strip_.entry(*id_) : nullptr; }

    SnippetStrip& strip_;
    const SectionOut& out_;
    SnippetGeoLookup geo_;
    std::optional<LabelId> id_;
    std::array<int, 2> corner_{0, 0};
    Target target_ = Target::Length;
    std::string live_;
    // label id -> the lines drawn on it this session, in the image's
    // pixels, in the order first drawn.
    std::map<LabelId, std::vector<std::pair<Target, std::array<double, 4>>>> drawn_;
};

// -- Confidence ---------------------------------------------------------------------------

// How sure the labeller is: 1-5, 0 unrated.
class ConfidenceSection {
public:
    ConfidenceSection(SnippetStrip& strip, const SectionOut& out)
        : strip_(strip), out_(out) {}

    // "Advance after rating" (remembered by the window).
    bool advance = false;

    void show_entry(SnippetEntry* entry) {
        id_ = entry != nullptr ? std::optional<LabelId>(entry->label_id) : std::nullopt;
    }
    void refresh(LabelId) {}
    // The rating shown (0: none), and whether the buttons work.
    int value() const;
    bool enabled() const { return held() != nullptr; }
    bool can_clear() const { return enabled() && value() != 0; }

    // A button, or a key: 1-5 rates, 0 clears - one per object, every view
    // of the row's object.
    void rate(int value);
    // A digit key; false for any other.
    bool key(char letter);

private:
    SnippetEntry* held() const { return id_ ? strip_.entry(*id_) : nullptr; }

    SnippetStrip& strip_;
    const SectionOut& out_;
    std::optional<LabelId> id_;
};

// -- Review ----------------------------------------------------------------------------------

// Accepted, rejected or to be looked at again.
class ReviewSection {
public:
    ReviewSection(SnippetStrip& strip, const SectionOut& out)
        : strip_(strip), out_(out) {}

    // "Advance after marking": on at the start, not remembered.
    bool advance = true;

    void show_entry(SnippetEntry* entry) {
        id_ = entry != nullptr ? std::optional<LabelId>(entry->label_id) : std::nullopt;
    }
    void refresh(LabelId) {}
    // "Accepted", "Rejected", "Look again", "Not reviewed".
    std::string status_text() const;
    std::string status() const;
    bool enabled() const { return held() != nullptr; }
    bool can_clear() const { return enabled() && !status().empty(); }

    // A button or a key: a status, "" clears.
    void mark(const std::string& status);
    // What removing the label in hand loses that a glance might miss
    // ("has 2 painted masks", "is part of a linked object"); empty: it
    // goes at once.
    std::vector<std::string> removal_losses() const;
    // The question asked first when there is something to lose.
    std::string removal_question() const;
    // Remove label: asked for (after the question, when there is one).
    void remove();
    // A, X, F and Delete. ``delete_key`` for Delete. False for others, and
    // for Delete with nothing in hand.
    enum class KeyResult { NotMine, Taken, AskRemove };
    KeyResult key(char letter, bool delete_key);

private:
    SnippetEntry* held() const { return id_ ? strip_.entry(*id_) : nullptr; }

    SnippetStrip& strip_;
    const SectionOut& out_;
    std::optional<LabelId> id_;
};

// -- the five together ----------------------------------------------------------------

// The sections as the window holds them: each edit shown again in the list
// and in every section, as the Python window's _on_entry_changed does.
class SnippetSections {
public:
    SnippetSections(SnippetStrip& strip, SnippetGeoLookup geo);
    SnippetSections(const SnippetSections&) = delete;
    SnippetSections& operator=(const SnippetSections&) = delete;

    // Set by the window: the values to store, the removal, the advance;
    // its own entry_changed and entries_changed are left unset.
    SectionOut out;
    // After the list has an edit: what else shows it (the linked row).
    std::function<void(const std::vector<LabelId>&)> after_edit;

    void show_entry(SnippetEntry* entry, std::array<int, 2> corner);

    // A plain key in the Single view, for the sections switched on, in
    // their order (the Masks section's, which comes between Orientation
    // and Size, is the window's to ask first).
    enum class KeyResult { NotMine, Taken, AskRemove };
    KeyResult key(char letter, bool delete_key, bool size_on, bool confidence_on,
                  bool review_on);

private:
    void edited(const std::vector<LabelId>& ids);

    SnippetStrip& strip_;
    SectionOut inner_;          // the sections' out: forwards to ``out``

public:
    NotesSection notes;
    OrientationSection orientation;
    SizeSection size;
    ConfidenceSection confidence;
    ReviewSection review;
};

}  // namespace geolabeller::view
