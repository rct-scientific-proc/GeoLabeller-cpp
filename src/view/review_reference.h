#pragma once

// The Model Review window's reference strip without its widgets: the
// Python app's ReferencePanel (app/model_review/reference.py) and the
// window's _refresh_reference (window.py). Chips already given a class,
// beside the grid: a class box with every class that has examples (Ignore
// last, each with its count), and under it the chosen class's examples -
// this session's verdicts first, the newest at the top, then earlier
// rounds' notes, then the project's labels - at most kReferenceMaxShown.
//
// The window draws what the getters give and wires the strip to the grid:
//   - after every call into the ReviewGrid: follow(grid, project) - the
//     strip marked out of date where the verdicts or the chips changed
//     (ReviewGrid::verdict_changes), gathered again when the grid
//     refreshed its cells (only if out of date), and always - pictures and
//     all - when the page was rebuilt or the chip size changed;
//   - then take_reads(): the pictures to read (the snippet loader, under
//     the key ("ref", generation, index), at the chip size); one arriving:
//     take_pixels(generation, index, ok) - one of an older set is dropped;
//   - the class box: choose(index, grid, project); the columns box:
//     set_columns() (true when it changed: save it); the Details tick:
//     set_shown(); the window shown with nothing owed (ReviewGrid::shown()
//     false): shown_again();
//   - the tiles: tile_px(width) a side, columns() to a row, tile_text(i)
//     the tooltip, has_picture(i); the line under them: count_text().
//
// The class box does not follow the chip in hand or the active label: it
// keeps the class chosen while that class has examples, else the first.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/learn_examples.h"
#include "core/project.h"
#include "view/review_grid.h"

namespace geolabeller::view {

// reference.py's limits and words.
inline constexpr int kReferenceMaxShown = 60;       // examples at most
inline constexpr int kReferenceDefaultColumns = 2;
inline constexpr int kReferenceMaxColumns = 6;
inline constexpr int kReferenceSpacing = 4;         // between tiles, px
inline constexpr int kReferenceMinTilePx = 24;
inline constexpr int kReferenceFallbackWidth = 240; // a strip with no width yet
inline constexpr const char* kReferenceNoneYet = "No chips of this class yet.";
inline constexpr const char* kReviewReferenceColumnsKey = "model_review/reference_columns";

// A picture to read for a tile, under the loader key ("ref", generation,
// index), at the chip size.
struct ReferenceRead {
    std::uint64_t generation = 0;
    int index = 0;
    std::string path;
    double x = 0.0;
    double y = 0.0;
    int size = 0;
    bool operator==(const ReferenceRead&) const = default;
};

// "a verdict given here", "reviewed in an earlier round", "a label in the
// project".
std::string reference_origin_text(ExampleOrigin origin);

class ReviewReference {
public:
    // The columns box as the settings left it (held to 1..6), and the
    // Details tick.
    explicit ReviewReference(int columns = kReferenceDefaultColumns, bool shown = true);

    // -- wiring (see the top of the file) -------------------------------------------
    void follow(const ReviewGrid& grid, const Project* project);
    std::vector<ReferenceRead> take_reads();
    // A tile's picture arrived (``ok``) or failed; one of an older set, or
    // past the tiles, is dropped.
    void take_pixels(std::uint64_t generation, int index, bool ok);
    // An entry picked in the class box: a change gathers again, pictures
    // and all. False when it was the entry already chosen.
    bool choose(int index, const ReviewGrid& grid, const Project* project);
    // The columns box (held to 1..6): true when it changed.
    bool set_columns(int value);
    void set_shown(bool on, const ReviewGrid& grid, const Project* project);
    // The window shown again with nothing owed: a tile still without its
    // picture has the strip gathered and read again.
    void shown_again(const ReviewGrid& grid, const Project* project);

    // -- the window's _refresh_reference (follow() calls it) --------------------------
    // Hidden, nothing; not ``force``d and nothing changed since the last
    // gathering, nothing; else the examples gathered again, and their
    // pictures asked for when the set changed or when ``force``d.
    void refresh(const ReviewGrid& grid, const Project* project, bool force);
    void mark_dirty() { dirty_ = true; }
    bool dirty() const { return dirty_; }
    // Bumped by every set of pictures asked for: a picture of an older set
    // is not this strip's.
    std::uint64_t generation() const { return generation_; }

    // -- what the strip shows -----------------------------------------------------------
    // The class box's entries ("rock (3)", data the class; Ignore last) and
    // the one chosen (-1 when there are none).
    const std::vector<ReviewChoice>& choices() const { return choices_; }
    int index() const { return index_; }
    std::optional<std::string> chosen() const;
    const std::vector<LearnExample>& examples() const { return examples_; }
    // A tile's tooltip: "C:/a/b.tif  (120, 45)\na label in the project".
    std::string tile_text(size_t index) const;
    bool has_picture(size_t index) const;
    int pictures() const;
    // The line under the tiles: "12 rock, the first 60 shown - 3 verdicts
    // here, 2 from earlier rounds, 7 labels.", "No chips of this class
    // yet.", or "".
    const std::string& count_text() const { return count_; }
    int columns() const { return columns_; }
    bool shown() const { return shown_; }
    // A tile's side in pixels for a strip ``viewport_width`` wide (0 for
    // none yet: then ``panel_width``, then 240).
    int tile_px(int viewport_width, int panel_width = 0) const;

private:
    void set_classes(const std::vector<std::pair<std::string, int>>& counts);
    bool set_examples(std::vector<LearnExample> examples, const std::string& text);

    int columns_ = kReferenceDefaultColumns;
    bool shown_ = true;
    bool dirty_ = true;         // the verdicts changed since the last gathering
    std::uint64_t generation_ = 0;
    std::vector<ReviewChoice> choices_;
    int index_ = -1;
    std::vector<LearnExample> examples_;
    std::vector<bool> pictures_;
    std::string count_ = kReferenceNoneYet;
    std::vector<ReferenceRead> reads_;

    std::uint64_t seen_changes_ = 0;
    std::uint64_t seen_refreshes_ = 0;
    std::uint64_t seen_rebuilds_ = 0;
    std::optional<int> seen_chip_px_;
};

}  // namespace geolabeller::view
