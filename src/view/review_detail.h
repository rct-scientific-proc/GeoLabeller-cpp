#pragma once

// The Model Review window's Details panel without its widgets: the Python
// app's DetailPanel and ContextView (app/model_review/detail.py) and the
// window's glue for them (window.py: _set_detail, _refresh_detail_text,
// _request_detail, _on_detail_pixels, _frame_of, _on_details, the key R).
// The chip in hand and everything known of it in words; the picture of its
// surroundings to read, and where on that picture the chip's box, its
// centre and the labels near it fall; Measure's two clicks and the length
// between them.
//
// The window draws what the getters give and wires the panel to the grid:
//   - after every call into the ReviewGrid: take_reloads() once, then
//     follow(grid, project, reloaded) - the chip in hand followed (a new
//     one shown, none cleared), its words again when the grid refreshed
//     its cells, its picture asked for again when it is new, the page was
//     rebuilt, the chip size changed, or its centre moved;
//   - after follow() and every call below: take_read() names the picture
//     to read now, if any (the snippet loader, the newest request winning);
//   - a picture read for Details: take_pixels(key, its size or nullopt
//     for a failed read, grid);
//   - the Context box: set_context(); the Details tick: set_shown();
//   - R or the Measure button: toggle_measure(); a press and a move on the
//     picture: press() and move(), with the widget's size;
//   - the "as a new label" tick clicked: tick_as_new(on), and when it
//     answers true, grid.set_as_new(on), then follow();
//   - the window shown with nothing owed (ReviewGrid::shown() false):
//     shown_again(grid).
//
// Words are Python's to the byte, the info lines with their <b> tags.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/project.h"
#include "core/review_source.h"
#include "view/review_grid.h"

namespace geolabeller::view {

// detail.py's limits and words.
inline constexpr int kDetailDefaultContext = 3;     // chips across
inline constexpr int kDetailMinContext = 2;
inline constexpr int kDetailMaxContext = 8;
inline constexpr int kDetailDescriptionLines = 4;   // the box's height, in lines
inline constexpr int kDetailMinWidth = 240;         // the panel's least width
inline constexpr const char* kDetailNothing =
    "No chip in hand: move the cursor onto one, or click one.";
inline constexpr const char* kDetailReading = "Reading...";
inline constexpr const char* kDetailCouldNotRead =
    "No picture: this chip could not be read.";
// The settings the window keeps for the panel.
inline constexpr const char* kReviewDetailsKey = "model_review/details";
inline constexpr const char* kReviewContextKey = "model_review/context";

// How the picture is drawn (screen pixels; colours with their alpha).
struct DetailColour {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
};
inline constexpr DetailColour kDetailBoxColour{255, 200, 0, 255};       // 2 px
inline constexpr DetailColour kDetailMarkColour{255, 255, 255, 230};    // 2 px on
inline constexpr DetailColour kDetailHaloColour{0, 0, 0, 210};          // 4 px
inline constexpr DetailColour kDetailMovedColour{0, 220, 255, 240};     // moved centre
inline constexpr DetailColour kDetailNearColour{80, 200, 255, 255};     // a label near
inline constexpr DetailColour kDetailTextBack{0, 0, 0, 170};            // behind words
inline constexpr DetailColour kDetailBackground{30, 30, 30, 255};
inline constexpr DetailColour kDetailMessageColour{150, 150, 150, 255};
inline constexpr int kDetailMarkRingPx = 6;     // the centre's ring
inline constexpr int kDetailMarkGapPx = 9;      // its arms start here...
inline constexpr int kDetailMarkPx = 9;         // ...and run this far
inline constexpr int kDetailNearRingPx = 8;     // a label near: its ring
inline constexpr int kDetailMeasureDotPx = 3;   // Measure's ends

// A picture to read for Details, under the loader key ("detail", key).
struct DetailRead {
    ChipKey key = 0;
    std::string path;
    double x = 0.0;
    double y = 0.0;
    int size = 0;
    bool operator==(const DetailRead&) const = default;
};

// The picture fitted in the widget (KeepAspectRatio, centred): its
// top-left corner and the screen pixels to a picture pixel.
struct DetailGeometry {
    double left = 0.0;
    double top = 0.0;
    double scale = 1.0;
};

// A label already there, on the picture: its pixel (column, row; the ring
// is drawn at the pixel's middle, +0.5) and its class.
struct DetailMark {
    double col = 0.0;
    double row = 0.0;
    std::string text;
    bool operator==(const DetailMark&) const = default;
};

enum class DetailButton { Left, Right, Middle };

// _frame_of: (x0, y0, w, h), the source pixels a picture of ``size``
// around the chip's centre shows - snippet_frame inside the image when its
// size is known, else the square round the rounded centre.
std::array<int, 4> review_frame_of(const Chip& chip, int size);

// The picture fitted in a widget of this size; nullopt for no picture, or
// no room for one - a widget of no width or height has no picture point
// (Python 3.0.0: a press there divided by a scale of 0).
std::optional<DetailGeometry> detail_geometry(int picture_w, int picture_h, int widget_w,
                                              int widget_h);

// ContextView.picture_point: the picture pixel under a widget position
// (fractions kept), or nullopt off the picture or with none.
std::optional<std::array<double, 2>> detail_picture_point(int picture_w, int picture_h,
                                                          int widget_w, int widget_h,
                                                          double x, double y);

// Is a near mark at (col, row) drawn: its ring's middle on the picture
// (paintEvent's target.contains).
bool detail_mark_on_picture(int picture_w, int picture_h, int widget_w, int widget_h,
                            double col, double row);

// str.splitlines(): the lines of a text, any of Python's line breaks
// (\n, \r, \r\n, \v, \f, \x1c-\x1e, \x85, U+2028, U+2029) ending one.
std::vector<std::string> python_splitlines(const std::string& text);

// html.escape(text, quote=False): &, < and > as entities.
std::string html_escape_text(const std::string& text);

class ReviewDetail {
public:
    // The Context box and the Details tick as the settings left them
    // (the box holds a value to its range).
    explicit ReviewDetail(int context = kDetailDefaultContext, bool shown = true);

    // -- wiring to the grid (see the top of the file) ----------------------------
    void follow(const ReviewGrid& grid, const Project* project,
                const std::vector<ChipKey>& reloaded);
    // The read to make now, once.
    std::optional<DetailRead> take_read();
    // A picture read for Details arrived for ``key``: its size (width,
    // height), or nullopt when the read failed. Ignored unless that chip is
    // in hand.
    void take_pixels(ChipKey key, std::optional<std::array<int, 2>> size,
                     const ReviewGrid& grid);
    // The Context box: a value typed or stepped (held to 2..8); a change
    // reads the picture again.
    void set_context(int value, const ReviewGrid& grid);
    // The Details tick: hidden, nothing is read for the panel; shown, the
    // picture is asked for. The reference strip follows the same tick.
    void set_shown(bool on, const ReviewGrid& grid);
    // The window shown again with nothing owed: the picture asked for if
    // there is a chip in hand and no picture.
    void shown_again(const ReviewGrid& grid);

    // -- the panel, as DetailPanel's calls (follow() makes them) -----------------
    // show_chip: everything known of the chip. ``image`` is the project's
    // entry (for latitude, longitude and metres), ``suggestion`` the
    // model's, each may be null. True when the chip is new to the panel:
    // the picture goes to "Reading..." and is to be read.
    bool show_chip(const Chip& chip, const ImageEntry* image,
                   const ReviewSuggestion* suggestion);
    void clear();
    // _request_detail for this chip at this chip size (nothing when hidden).
    void request(const Chip& chip, int chip_px);
    // set_picture: the picture of ``chip``, read with its top-left source
    // pixel at ``frame``; ``chip_frame`` the chip's own window (x0, y0, w, h).
    void set_picture(const Chip& chip, std::array<int, 2> picture_size,
                     std::array<double, 2> frame, std::array<int, 4> chip_frame);
    // picture_failed: the picture could not be read.
    void picture_failed();

    // -- Measure -----------------------------------------------------------------
    // R, or the button: Measure on or off; off drops the line and its words.
    void toggle_measure();
    void set_measuring(bool on);
    // A press on the picture's widget (its size given): measuring, a left
    // press puts a point (the second gives the length, a third starts
    // again), a right press clears; else nothing.
    void press(double x, double y, DetailButton button, int widget_w, int widget_h);
    // The mouse moved over the widget: the line's loose end follows.
    void move(double x, double y, int widget_w, int widget_h);

    // The "as a new label" tick clicked to ``on``: true when it changed (Qt
    // emits only then) - the window gives it to the grid (set_as_new).
    bool tick_as_new(bool on);

    // -- what the panel shows --------------------------------------------------------
    std::optional<ChipKey> key() const { return key_; }
    // The info label's lines, joined by "<br>" in info_text().
    const std::vector<std::string>& info_lines() const { return info_lines_; }
    std::string info_text() const;
    // The description box: its text (rich: <b>, <br>, escaped), and whether
    // the box is shown.
    const std::string& description_text() const { return description_; }
    bool description_shown() const { return description_shown_; }
    bool as_new_shown() const { return as_new_shown_; }
    bool as_new_checked() const { return as_new_checked_; }
    bool image_button_enabled() const { return image_button_; }
    int context() const { return context_; }
    bool shown() const { return shown_; }
    bool measuring() const { return measuring_; }
    // The line under Measure: "Measured: 12.3 m (45.6 px)", or "".
    const std::string& measure_info() const { return measure_info_; }
    // Measure's points on the picture (0, 1 or 2), the loose end while one
    // is down, and the words drawn beside the line ("12.3 m").
    const std::vector<std::array<double, 2>>& measure_points() const { return measure_; }
    const std::optional<std::array<double, 2>>& measure_hover() const { return hover_; }
    const std::string& measure_text() const { return measure_text_; }
    // In place of a picture: "Reading...", the could-not-read words, or "".
    std::string message() const;
    bool has_picture() const { return picture_.has_value(); }
    const std::optional<std::array<int, 2>>& picture_size() const { return picture_; }
    // On the picture, in its pixels: the chip's box (x, y, w, h), the
    // centre (column, row; drawn at +0.5), drawn in the moved colour when
    // moved; the labels near.
    const std::optional<std::array<double, 4>>& box() const { return box_; }
    const std::optional<std::array<double, 2>>& centre() const { return centre_; }
    bool moved() const { return moved_; }
    const std::vector<DetailMark>& marks() const { return marks_; }
    // The picture's top-left source pixel, once there is a picture.
    const std::optional<std::array<double, 2>>& picture_frame() const { return frame_; }
    const std::vector<Near>& near() const { return near_; }
    // The image Measure gives metres by (its path), or "".
    std::string image_path() const { return image_ ? image_->path : std::string(); }

    // Drawing helpers for a widget of this size.
    std::optional<DetailGeometry> geometry(int widget_w, int widget_h) const;
    std::optional<std::array<double, 2>> picture_point(double x, double y, int widget_w,
                                                       int widget_h) const;

private:
    void drop_measure();
    void update_marks();
    void measured();
    void read_now(const ReviewGrid& grid);

    std::optional<ChipKey> key_;
    std::optional<ImageEntry> image_;       // its labels left out
    std::vector<Near> near_;
    std::optional<std::array<double, 2>> frame_;

    std::vector<std::string> info_lines_{kDetailNothing};
    std::string description_;
    bool description_shown_ = false;
    bool as_new_shown_ = false;
    bool as_new_checked_ = false;
    bool image_button_ = false;
    std::string measure_info_;
    int context_ = kDetailDefaultContext;
    bool shown_ = true;

    // The picture (ContextView).
    std::optional<std::array<int, 2>> picture_;
    std::optional<std::array<double, 4>> box_;
    std::optional<std::array<double, 2>> centre_;
    bool moved_ = false;
    std::vector<DetailMark> marks_;
    bool reading_ = false;
    bool failed_ = false;
    bool measuring_ = false;
    std::vector<std::array<double, 2>> measure_;
    std::string measure_text_;
    std::optional<std::array<double, 2>> hover_;

    // Following the grid.
    std::optional<DetailRead> read_;
    std::optional<std::array<double, 2>> asked_;    // the centre last asked at
    std::uint64_t seen_refreshes_ = 0;
    std::uint64_t seen_rebuilds_ = 0;
    std::optional<int> seen_chip_px_;
};

}  // namespace geolabeller::view
