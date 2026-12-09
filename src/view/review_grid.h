#pragma once

// The Model Review window's grid without its widgets - the Python app's
// ModelReviewWindow (app/model_review/window.py) less its pictures, its
// Details panel, its reference strip and its learning: the chips the
// filters let through, a page of them at a time; the cursor, the pick and
// the clicks; the verdicts and the window's own undo; what each cell and
// the status line say; the Predicted, Show, Order and Suggested boxes; the
// New label box and Ignore; the Labels panel and its order; the keys.
//
// The window draws what the getters give and hands its clicks, keys and
// boxes here, one call each (see each call). What it shows changes only
// where the Python window changes it: a cell's words and colours when the
// cells are refreshed, its tooltip when the page is built or the chip
// re-read, the status line when the counts are shown (a note shown once),
// the Predicted box when it is filled again - so a chip changed in between
// shows as it was, exactly as in Python.
//
// What the model cannot do itself it is told, or tells:
//   - the project is read through ``project`` whenever Python reads it;
//   - an import is the window's (core/review_import.h): Ctrl+Enter answers
//     ReviewKey::Import, the window asks with import_summary(), takes the
//     chips with begin_import(), applies them to the project, then calls
//     record_outcomes, set_classes, refresh_earlier and note, as Python's
//     main window does;
//   - opening a file is the window's too: read and match (review_source.h),
//     the project's old memory moved in (migrate_memory), then open() here,
//     then the notes' places written (notes_to_place, place_labels,
//     write_outcomes) and note() of what moved;
//   - a note written back into the review file (record_outcomes,
//     rename_verdicts) goes out through ``write_notes``, the labels' places
//     already taken (place_labels);
//   - Auto-center's finder needs the cell's picture: the window answers for
//     each chip through the callback auto_centre() takes;
//   - pictures: the page's are wanted again whenever rebuilds() moves on,
//     one chip's whenever take_reloads() names it.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/project.h"
#include "core/review_ledger.h"
#include "core/review_outcomes.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "view/session.h"
#include "view/snippet_keys.h"

namespace geolabeller::view {

using ChipKey = std::int64_t;

// Colours the window gives things (window.py, labels_panel.py).
inline constexpr Colour kReviewIgnoreColour{150, 150, 150};     // Ignore
inline constexpr Colour kReviewLabelledColour{80, 200, 255};    // in project
inline constexpr Colour kReviewTextColour{220, 220, 220};       // a class with
                                                                // no colour
// The local undo keeps this many steps.
inline constexpr int kReviewUndoLimit = 200;

// What the model's training suggests for a chip (learner.py's Suggestion),
// handed in as data: the learning is not the grid's.
struct ReviewSuggestion {
    std::string class_name;
    double confidence = 0.0;
    // class -> probability, in the learner's order (a Python dict).
    std::vector<std::pair<std::string, double>> probabilities;

    // "rock 0.91 (Ignore 0.07, shadow 0.02)".
    std::string describe() const;
};

// An entry of a drop-down: its text, and its data (nullopt for Python's
// None: All classes, Any, and a separator line).
struct ReviewChoice {
    std::string text;
    std::optional<std::string> data;
    bool enabled = true;        // greyed when false: not to be chosen
    bool separator = false;     // a line between groups
    bool operator==(const ReviewChoice&) const = default;
};

// One cell of the page, as ChipCell.set_state and _set_tooltip left it.
struct ReviewCell {
    ChipKey key = 0;
    std::string score;          // the caption's left: "0.97  vessel"
    std::string verdict;        // ...and right: "rock", "earlier: Ignore"
    // The frame's and the verdict's colour; none when no verdict.
    std::optional<Colour> colour;
    bool selected = false;      // picked: a white frame
    bool earlier = false;       // reviewed before, nothing to import: shaded
    bool cursor = false;        // the keyboard's chip: a dashed line
    bool labelled = false;      // labelled already: blue
    // What the hover says: the tooltip, or the description popup's words
    // above the description.
    std::string hover_text;
    // The tooltip: hover_text, or "" for a chip with a description (the
    // popup shows the words instead).
    std::string tooltip;
};

// One row of the Labels panel: Ignore first, then the classes in the
// window's order.
struct ReviewPanelRow {
    std::string verdict;        // a class name, or kIgnore
    std::string text;           // "3  vessel  (12)": key, name, count
    std::optional<Colour> colour;
};

// Where the window should scroll the grid, once.
struct ReviewScroll {
    bool top = false;                   // a fresh page: from its top
    std::optional<ChipKey> key;         // ...then this cell into view
};

// What a key did (keyPressEvent): handled here, or the window's to do.
enum class ReviewKey {
    Ignored,        // not the window's: Qt passed it on
    Done,           // done here
    OpenFile,       // Ctrl+O: the Open dialog
    Save,           // Ctrl+S: save the project
    ProjectUndo,    // Ctrl+Z with nothing to take back here
    ProjectRedo,    // Ctrl+Y, Ctrl+Shift+Z likewise
    Import,         // Ctrl+Enter with verdicts: ask, then begin_import()
    ShowOnImage,    // M with a chip in hand: the image window
    Measure,        // R: Details' Measure on or off
};

// The settings the window restores and saves (model_review/... keys).
struct ReviewOptions {
    int per_page = 60;              // 6..600
    int columns = 6;                // 1..16: Up and Down step this far
    int chip_px = 224;              // 32..2048: the seat rule's width
    int labelled_px = 10;           // 1..500: labelled already within
    double score_floor = 0.0;       // 0..1, two decimals
    double accept_floor = 0.90;     // 0.5..0.99, two decimals
    bool show_reviewed = false;
    bool show_labelled = true;
};

// Auto-center's finder for one chip of the page: no picture yet
// (``waiting``), or nothing clearer (no centre), or the new centre in the
// image's pixels (the picture's frame plus what the finder found).
struct ReviewCentreFound {
    bool waiting = false;
    std::optional<std::array<double, 2>> centre;
};

class ReviewGrid {
public:
    explicit ReviewGrid(Settings& settings, ReviewOptions options = {});

    // -- told by the grid ---------------------------------------------------------
    // The project as it stands (Python's project_getter); null for none.
    std::function<const Project*()> project;
    // A class to add to the project (Add class...); the host adds it and
    // calls set_classes before returning, as Python's main window does.
    std::function<void(const std::string&)> on_class_requested;
    // Add class... given the reserved name (kReservedClass) the project
    // does not have: the window says why not (Python's _refuse_reserved).
    std::function<void()> on_reserved_refused;
    // Notes for the review file (_write_outcomes after its labels'
    // places); true when written.
    std::function<bool(ReviewNotes&)> write_notes;

    // -- data in -------------------------------------------------------------------
    // The project's classes in its order, with their marker colours (one a
    // class, cycled; none for no colours). A verdict of a class no longer
    // there is taken back.
    void set_classes(std::vector<std::string> names, std::vector<Colour> colours);
    // A file's chips, matched (and any old memory moved in): the grid is
    // this file's from here. ``has_file``: there is a file to write notes
    // into.
    void open(std::vector<Chip> chips, std::string source, bool has_file = true);
    // The chips against the project as it stands; ``rebuild`` false
    // rebuilds the page only when a chip's standing changed.
    void refresh_earlier(bool rebuild = true);
    // The project's labels changed: refreshed now when ``visible``, else
    // when shown().
    void refresh_labels(bool visible);
    // The window shown (showEvent): a refresh owed while hidden. True when
    // there was one to catch up on; false when there was none, and the
    // window asks again for the pictures it lacks (_request_unread).
    bool shown();
    // A word for the status line, shown once.
    void note(std::string text);
    // An import went through: each chip takes its note (chip key -> the
    // note, as the import made them), and the notes go to the file.
    bool record_outcomes(const std::vector<std::pair<ChipKey, Verdict>>& notes);
    // The project renamed a class: the verdicts, notes, suggestions and
    // saved order say the new name. Before set_classes.
    void rename_verdicts(const std::string& old_name, const std::string& new_name);
    // The model's suggestions are in: the grid goes over to them, the
    // surest first. The host's note follows (note()).
    void take_suggestions(std::vector<std::pair<ChipKey, ReviewSuggestion>> suggestions);
    // The one write an open makes (_note_places): ``notes`` (notes_to_place
    // of the open's chips) take their labels' places and go out through
    // write_notes. True when written.
    bool write_open_notes(ReviewNotes& notes) { return write_outcomes(notes); }

    // -- the boxes and settings --------------------------------------------------------
    // Each applies only a change, as Qt's boxes emit only on one; values
    // are held to the box's range (and two decimals for the floors).
    void set_per_page(int value);
    void set_columns(int value);
    void set_chip_px(int value);
    void set_labelled_px(int value);
    void set_score_floor(double value);
    void set_accept_floor(double value);
    void set_show_reviewed(bool on);
    void set_show_labelled(bool on);
    // An entry chosen in Predicted, Show, Order by, Suggested.
    void choose_predicted(int index);
    void choose_show(int index);
    void choose_order(int index);
    void choose_suggested(int index);
    const ReviewOptions& options() const { return options_; }

    const std::vector<ReviewChoice>& predicted_choices() const { return predicted_; }
    int predicted_index() const { return predicted_index_; }
    const std::vector<ReviewChoice>& show_choices() const { return show_; }
    int show_index() const { return show_index_; }
    const std::vector<ReviewChoice>& order_choices() const;
    int order_index() const { return order_index_; }
    const std::vector<ReviewChoice>& suggested_choices() const { return suggested_; }
    int suggested_index() const { return suggested_index_; }

    // -- the list and the page ------------------------------------------------------------
    const std::vector<Chip>& chips() const { return chips_; }
    const Chip* chip(ChipKey key) const;
    const std::string& source() const { return source_; }
    const std::vector<ChipKey>& listed() const { return listed_; }
    const std::vector<ChipKey>& shown_keys() const { return visible_; }
    int page() const { return page_; }
    int page_count() const;
    // "13-24 of 40", or "none"; the Previous and Next buttons.
    const std::string& page_text() const { return page_text_; }
    bool can_go_back() const { return can_go_back_; }
    bool can_go_on() const { return can_go_on_; }
    // Previous / Next, PageUp / PageDown: true when the grid changed.
    bool step_page(int delta);
    // The cells of the page, in its order (columns() to a row).
    const std::vector<ReviewCell>& cells() const { return cells_; }
    const ReviewCell* cell(ChipKey key) const;
    // Bumped by every rebuild of the page: its pictures are wanted again.
    std::uint64_t rebuilds() const { return rebuilds_; }
    // Bumped by every refresh of the cells' words (Python's _refresh_cells):
    // Details' words, the image window and the reference strip follow it.
    std::uint64_t refreshes() const { return refreshes_; }
    // Bumped wherever the verdicts or the chips changed (where Python sets
    // _reference_dirty): the reference strip gathers its examples again at
    // its next refresh.
    std::uint64_t verdict_changes() const { return verdict_changes_; }
    // When each chip's verdict was given, a tick (later is newer): the
    // reference strip puts the newest first.
    const std::map<ChipKey, std::uint64_t>& verdict_seq() const { return verdict_seq_; }
    // Chips whose centre moved: their pictures to read again.
    std::vector<ChipKey> take_reloads();
    ReviewScroll take_scroll();

    // -- clicks and the cursor ------------------------------------------------------------
    // A left click on a cell (its release): plain labels it, Shift labels
    // the run from the last click, Ctrl picks or unpicks it.
    void click(ChipKey key, bool ctrl, bool shift);
    // A right click: the verdict, and a move, taken back.
    void right_click(ChipKey key);
    // A double-click's second press: the verdict its first click gave is
    // taken back. Then recentre(), when it landed on the picture.
    void double_click(ChipKey key);
    // The centre put here (image pixels: the picture's frame plus where
    // the double-click landed on it); only for a cell with its picture.
    void recentre(ChipKey key, double x, double y);
    // The mouse rested on a cell: it is the chip in hand.
    void hover_rest(ChipKey key);
    void select_all();
    void select_none();
    void set_cursor(std::optional<ChipKey> key);
    // The arrow keys: along the page, turning it past either end.
    void move_cursor(int delta);
    std::optional<ChipKey> cursor() const { return cursor_; }
    std::optional<ChipKey> anchor() const { return anchor_; }
    const std::set<ChipKey>& selected() const { return selected_; }
    // The chip in hand: Details shows it.
    std::optional<ChipKey> detail_key() const { return detail_key_; }

    // -- verdicts -----------------------------------------------------------------------
    // The label a click gives - a class, or kIgnore - also given to the
    // picked chips, or the chip under the cursor, which moves on.
    void set_active(const std::string& verdict);
    const std::optional<std::string>& active() const { return active_; }
    // The classes in the window's order: the New label box, keys 1-9 and
    // Shift+1-9, the Labels panel.
    const std::vector<std::string>& classes() const { return classes_; }
    // The New label box's entry; -1 for none.
    int label_index() const { return label_index_; }
    // An entry picked in the New label box.
    void pick_label(int index);
    bool ignore_checked() const { return ignore_checked_; }
    // The Ignore (0) button clicked.
    void click_ignore();
    // Add class...: the typed name, cleaned; asked of the host, then
    // active. The reserved name is refused unless the project has it.
    void add_class(std::string_view typed);
    void clear_verdicts(const std::vector<ChipKey>& keys);
    // Ignore the rest of the page (I).
    void ignore_rest_of_page();
    // Accept (S): the suggestions onto the picked chips or the cursor's.
    void accept_suggestions();
    // Accept the page at or above the accept floor.
    void accept_page();
    // Details' "as a new label" tick, for the chip in hand.
    void set_as_new(bool on);
    // Auto-center: the picked chips, or the page; ``find`` answers for
    // each chip with its picture.
    void auto_centre(const std::function<ReviewCentreFound(const Chip&)>& find);
    // The chips Auto-center looks at, in the page's order.
    std::vector<ChipKey> auto_centre_keys() const;
    // M, or Details' button: true when there is a chip in hand to show.
    bool show_on_image();
    // The colour a class is drawn in here: Ignore's grey, the project's
    // colour, else light grey; none for no class.
    std::optional<Colour> colour_of(const std::optional<std::string>& class_name) const;

    // -- the local undo ---------------------------------------------------------------------
    bool undo();
    bool redo();
    size_t undo_count() const { return undo_.size(); }
    size_t redo_count() const { return redo_.size(); }
    // How the status line names the step undo / redo would take.
    std::optional<std::string> undo_what() const;
    std::optional<std::string> redo_what() const;

    // -- counts and import ------------------------------------------------------------------
    const std::string& status_text() const { return status_; }
    const std::string& import_text() const { return import_text_; }
    bool can_import() const { return can_import_; }
    // The chips an import has something to do for, in the file's order.
    std::vector<ChipKey> with_verdicts() const;
    // The question before an import.
    std::string import_summary() const;
    // The import is going ahead: the local undo is the project's from
    // here. The chips to import.
    std::vector<ChipKey> begin_import();
    const std::map<ChipKey, ReviewSuggestion>& suggestions() const { return suggestions_; }
    const std::set<ChipKey>& borrowed() const { return borrowed_; }

    // -- the Labels panel ---------------------------------------------------------------------
    const std::vector<ReviewPanelRow>& panel_rows() const { return panel_rows_; }
    // The active label's row, or -1.
    int panel_current() const;
    const std::string& panel_filter() const { return panel_filter_; }
    // Rows are dragged only while the filter box is empty, and never
    // Ignore.
    bool panel_draggable() const { return panel_draggable_; }
    void panel_click(int row);
    void set_panel_filter(std::string text);
    // Enter in the filter box: the first class left (Ignore only alone).
    void panel_enter();
    // Escape in the filter box: cleared.
    void panel_escape();
    // A row dragged from ``from`` to end at ``to`` (rows as listed): the
    // classes' order is the user's from here. False when it cannot be.
    bool panel_drop(int from, int to);

    // -- keys --------------------------------------------------------------------------------
    ReviewKey key_pressed(const KeyPress& press);

private:
    struct UndoChip {
        ChipKey key = 0;
        std::optional<std::string> verdict;
        double x = 0.0;
        double y = 0.0;
    };
    struct UndoEntry {
        std::uint64_t id = 0;
        std::string what;
        std::vector<UndoChip> chips;
    };
    struct LastClick {
        ChipKey key = 0;
        std::optional<std::string> before;
        std::optional<std::uint64_t> entry;
    };

    const Project& current_project() const;
    Chip* find(ChipKey key);
    const Chip* find(ChipKey key) const;
    ReviewCell* find_cell(ChipKey key);
    void index_chips();
    bool kept(const Chip& chip) const;
    std::optional<std::string> predicted_data() const;
    std::optional<std::string> show_data() const;
    std::optional<std::string> suggested_data() const;
    std::optional<std::string> suggested_class(ChipKey key) const;
    double confidence(ChipKey key) const;
    std::vector<ChipKey> listed_chips();
    void fill_filter();
    void fill_verdict_filter();
    void fill_suggested_filter();
    void rebuild();
    void turn_to(int start);
    void set_tooltip(ReviewCell& cell, const Chip& chip) const;
    void refresh_cells();
    void show_counts();
    void apply_order();
    void show_active();
    void set_detail(std::optional<ChipKey> key);
    void reload(Chip& chip);
    void mark_near_one(Chip& chip);
    UndoEntry& remember(const std::vector<Chip*>& chips, std::string what);
    UndoEntry restore(const UndoEntry& entry);
    std::optional<std::uint64_t> give(const std::vector<ChipKey>& keys,
                                      const std::string& verdict,
                                      std::optional<std::string> what);
    std::optional<std::uint64_t> apply_active(const std::vector<ChipKey>& keys);
    std::optional<std::uint64_t> give_each(
        const std::vector<std::pair<Chip*, std::string>>& pairs, std::string what);
    std::vector<std::pair<Chip*, std::string>> suggested_pairs(
        const std::vector<ChipKey>& keys);
    int cursor_start() const;
    void label_cursor(const std::string& verdict);
    void ignore_clicked(bool checked);
    bool write_outcomes(ReviewNotes& notes);
    void on_panel_reordered(const std::vector<std::string>& names);
    void panel_set_classes(std::vector<std::string> names, std::vector<Colour> colours);
    void panel_set_counts(const std::map<std::string, std::int64_t>& counts);
    void panel_rebuild();
    std::optional<Colour> panel_colour_of(const std::string& verdict) const;
    std::uint64_t next_tick() { return ++tick_; }

    Settings& settings_;
    ReviewOptions options_;

    std::vector<Chip> chips_;
    std::unordered_map<ChipKey, size_t> by_key_;
    std::vector<ChipKey> listed_;       // the filters' list, every page
    std::int64_t below_score_ = 0;      // ...and how many the floor hid
    std::vector<ChipKey> visible_;      // the page of them
    int page_start_ = 0;                // the page's first chip's rank
    int page_ = 0;
    std::string source_;
    bool has_file_ = false;
    // Chips holding, for this session only, a label the chip-size rule
    // took against a stored place it is not near.
    std::set<ChipKey> borrowed_;
    bool stale_ = false;                // the labels changed while hidden

    std::vector<std::string> classes_;          // the window's order
    std::vector<std::string> project_classes_;
    std::vector<Colour> colours_;               // by the project's order
    std::unordered_map<std::string, Colour> colour_by_name_;

    std::set<ChipKey> selected_;
    std::optional<ChipKey> anchor_;
    std::optional<ChipKey> cursor_;
    std::optional<std::string> active_;
    std::optional<ChipKey> detail_key_;
    std::vector<ReviewCell> cells_;
    std::string note_;

    std::vector<UndoEntry> undo_;
    std::vector<UndoEntry> redo_;
    std::uint64_t next_entry_ = 1;
    std::optional<LastClick> last_click_;

    std::map<ChipKey, ReviewSuggestion> suggestions_;
    std::map<ChipKey, std::uint64_t> verdict_seq_;  // when each verdict came
    std::uint64_t tick_ = 0;

    // The boxes, as Qt holds them.
    std::vector<ReviewChoice> predicted_;
    int predicted_index_ = -1;
    std::vector<ReviewChoice> show_;
    int show_index_ = 0;
    std::vector<ReviewChoice> suggested_;
    int suggested_index_ = -1;
    int order_index_ = 0;
    int label_index_ = -1;
    bool ignore_checked_ = false;
    std::string page_text_;
    bool can_go_back_ = true;
    bool can_go_on_ = true;
    std::string status_;
    std::string import_text_ = "Import to project";
    bool can_import_ = false;

    // The Labels panel, as it holds its own copies.
    std::vector<std::string> panel_classes_;
    std::vector<Colour> panel_colours_;
    std::map<std::string, std::int64_t> panel_counts_;
    std::optional<std::string> panel_active_;
    std::string panel_filter_;
    std::vector<ReviewPanelRow> panel_rows_;
    bool panel_draggable_ = true;

    std::uint64_t rebuilds_ = 0;
    std::uint64_t refreshes_ = 0;
    std::uint64_t verdict_changes_ = 0;
    std::vector<ChipKey> reloads_;
    ReviewScroll scroll_;
};

// "1".."9" for the first nine classes, "⇧1".."⇧9" for the next nine
// (labels_panel.key_hint; ``index`` 0 based), " " beyond.
std::string review_key_hint(int index);

// name_of: "Ignore" for kIgnore, a class as it is.
std::string review_name_of(const std::string& class_name);

}  // namespace geolabeller::view
