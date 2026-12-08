#pragma once

// The Snippet Editor's Grid view without its widgets - the Python app's
// OrientationEditor (app/snippet_editor/orientation_section.py): the
// strip's snippets a page of 60 at a time, in its order; the page kept
// across a refill by what its first chip is listed under; snippets picked
// for Change class (click, Ctrl+click, Shift+click, the page, none); and
// Review mode, where a click rejects - shown at once and stored a moment
// later, once it is plainly not the first half of a double-click - a
// right-click flags, and A accepts what is left of the page.
//
// The window draws the page and hands its clicks here. Whatever reads or
// moves on stores a waiting reject first (flush_review): another mark,
// another page, a view switch, an undo, a save, Show on Map, closing.

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "view/snippet_strip.h"

namespace geolabeller::view {

inline constexpr const char* kGridOrient = "orient";
inline constexpr const char* kGridReview = "review";

class SnippetGrid {
public:
    static constexpr int kPageSize = 60;
    static constexpr int kColumns = 3;
    static constexpr int kCellPx = 224;     // source pixels, shown 1:1

    explicit SnippetGrid(SnippetStrip& strip) : strip_(strip) {}

    // -- told by the grid ------------------------------------------------------
    // One snippet marked, or many as one step ((ids, status)).
    std::function<void(LabelId, const std::string&)> on_review_marked;
    std::function<void(const std::vector<LabelId>&, const std::string&)>
        on_reviews_marked;
    // The picked snippets to take a class: those labels (one per object,
    // every view of each picked object), whose class it is not already.
    std::function<void(const std::vector<LabelId>&, const std::string&)>
        on_classes_requested;
    // A double-click: open the snippet in the Single view.
    std::function<void(LabelId)> on_open_requested;

    // -- from the strip and the window --------------------------------------------
    // The strip filled its list again (its on_rebuilt).
    void strip_rebuilt(bool chosen_anew);
    // Whether the Grid is the view showing; away, its page is built when
    // it comes back.
    void set_active(bool active);
    bool active() const { return active_; }
    // How long a click waits to be told from a double-click, in seconds.
    void set_double_click_time(double seconds) { double_click_ = seconds; }
    // The clock, each frame: a waiting reject is stored once it is due.
    void tick(double now);

    // -- the page ----------------------------------------------------------------------
    const std::vector<LabelId>& cells() const { return cells_; }
    int page() const { return page_; }
    int page_count() const;
    void step_page(int delta);
    // "61-120 of 200", or "none"; the page buttons - as the page was last
    // built (a list changed in the Single view shows when the Grid does).
    const std::string& page_text() const { return page_text_; }
    bool can_go_back() const { return can_go_back_; }
    bool can_go_on() const { return can_go_on_; }
    // A cell's caption: the image (and class, when the list is not of
    // one), what Review mode found, the heading, the group folder.
    // Written when the page is built and when what it says changes (the
    // mode, the Orientation section, a review, a heading): a list changed
    // in the Single view leaves the page's captions as they were.
    std::string caption(LabelId id) const;
    // A cell's entry changed (a heading drawn or cleared): its caption.
    void refresh_caption(LabelId id);

    // -- picking for Change class ---------------------------------------------------------
    // A click on a cell: ``ctrl`` adds or takes it, ``shift`` picks the
    // run from the last click, neither picks it alone.
    void pick(LabelId id, bool ctrl, bool shift);
    void select_all();
    // Nothing picked; true when something was.
    bool select_none();
    std::vector<LabelId> selected() const;
    bool is_selected(LabelId id) const { return selected_.count(id) != 0; }
    // "Nothing picked", "1 picked", "3 picked".
    std::string selected_text() const;
    // The project's classes, for the box; what is typed in it.
    void set_classes(std::vector<std::string> names) { classes_ = std::move(names); }
    const std::vector<std::string>& classes() const { return classes_; }
    std::string class_text;
    bool can_change_class() const;
    void apply_class();

    // -- modes and marks -------------------------------------------------------------------
    const std::string& mode() const { return mode_; }
    // kGridOrient, or kGridReview - which needs the Review section on.
    void set_mode(const std::string& mode);
    bool review_shown() const { return review_shown_; }
    void set_review_shown(bool shown);
    bool orientation_shown() const { return orientation_shown_; }
    void set_orientation_shown(bool shown);
    // A plain key in the Grid (A accepts the page in Review mode, Escape
    // picks nothing): true when it was used.
    bool key_pressed(char letter, bool escape);
    // Review mode: a click (``asked`` "rejected") or right-click
    // ("recheck") on a cell; again takes it back.
    void review_clicked(LabelId id, const std::string& asked, double now);
    // A double-click on a cell: the click it began with was neither a
    // mark nor a pick.
    void open_requested(LabelId id);
    // Store a reject still waiting to be told from a double-click.
    void flush_review();
    bool review_waiting() const { return pending_.has_value(); }
    // Accept every unmarked snippet of the page, and turn to the next.
    void accept_page();
    // What a cell wears in Review mode ("" none).
    std::string cell_review(LabelId id) const;
    // A label's review changed elsewhere: its cell follows.
    void refresh_review(LabelId id);

private:
    void build();
    int page_of(const std::vector<LabelId>& ids) const;
    void show_review(LabelId id, std::optional<std::string> status = std::nullopt);
    std::string caption_text(const SnippetEntry& entry) const;
    void mark(LabelId id, const std::string& status);

    // What a label's row was listed under, as of the last refill.
    struct Was {
        std::string class_name;
        std::string object_id;
    };

    SnippetStrip& strip_;
    std::vector<LabelId> cells_;
    std::unordered_map<LabelId, std::string> cell_reviews_;
    std::unordered_map<LabelId, std::string> captions_;
    std::vector<LabelId> order_;                // the strip's, last refill
    std::unordered_map<LabelId, Was> was_;
    int page_ = 0;
    std::string page_text_ = "none";
    bool can_go_back_ = true;
    bool can_go_on_ = true;
    bool active_ = true;
    bool stale_ = false;
    std::string mode_ = kGridOrient;
    bool review_shown_ = true;
    bool orientation_shown_ = true;
    std::optional<std::pair<LabelId, std::string>> pending_;
    double pending_due_ = 0.0;
    double double_click_ = 0.5;
    std::set<LabelId> selected_;
    std::optional<LabelId> anchor_;
    struct PickBefore {
        LabelId id = 0;
        std::set<LabelId> selected;
        std::optional<LabelId> anchor;
    };
    std::optional<PickBefore> pick_before_click_;
    std::vector<std::string> classes_;
};

}  // namespace geolabeller::view
