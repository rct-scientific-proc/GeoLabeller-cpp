#pragma once

// Moving a label's masks with their image: the part of the Python app's
// app/masks.py that re-seating and loading need.
//
// A mask is stored on its label as a named binary layer,
//
//     {"name": "hull", "x0": 0, "y0": 0, "width": 30000, "height": 24000,
//      "rle": "361200128,14,29986,..."}
//
// a window of the image read row by row as runs of 0s and 1s in turn,
// always starting with a run of 0s; the runs add up to width * height.
// Since format 4.0 the window is the whole image. A window can cover
// billions of pixels, so everything here works on the runs: no array the
// size of a window is ever made.
//
// Entries stay JSON in and JSON out, with the fields the Python app
// writes, in its order.

#include <cstdint>
#include <optional>
#include <vector>

#include "core/json.h"

namespace geolabeller {

// The runs of a stored mask, from the text form or the array form older
// files hold. nullopt when there is no "rle" or a run is not a whole
// number. The runs are not checked against the window here.
std::optional<std::vector<std::int64_t>> entry_runs(const Json& entry);

// One of the four numbers of an entry's window ("x0", "y0", "width" or
// "height"), read as the Python app's int() reads it: a number cut
// towards zero, a bool as 0 or 1, text as a whole number. nullopt when it
// is missing, is none of those, or lies outside what an int holds: an
// image is never wider or taller than that, so neither is a window worth
// reading. core/masks.cpp reads windows by the same rule.
std::optional<std::int64_t> entry_window_number(const Json& entry,
                                                const char* key);

// Whole-image runs built from spans of 1s that arrive in reading order:
// (row, first column, one past the last column), in image coordinates.
// Parts outside the image are clipped, and spans that touch become one
// run. The Python app's _spans_to_entry, which shifting, anchoring and
// merging all end in.
class FullImageRuns {
public:
    FullImageRuns(std::int64_t width, std::int64_t height)
        : width_(width), height_(height) {}

    // False when a span starts before the end of the one before it (the
    // Python app raises "mask spans out of order").
    bool add(std::int64_t row, std::int64_t c0, std::int64_t c1);

    // The entry the spans make: name, x0 = 0, y0 = 0, width, height and
    // the runs as text, in that order.
    Json entry(const Json& name);

private:
    std::int64_t width_;
    std::int64_t height_;
    std::int64_t position_ = 0;
    std::vector<std::int64_t> runs_;
};

// The entry anchored to the whole image, ``image_width`` by
// ``image_height``: an entry that already is comes back as it is, every
// field kept; a windowed one (format 3.9) has its runs worked out again
// and comes back with the six fields above, what lies outside the image
// clipped.
//
// nullopt where the Python app raises: a field missing or not a number,
// a negative run, or runs that do not cover the window exactly. A mask
// that lies must fail, not be drawn shifted.
std::optional<Json> entry_to_full_image(const Json& entry, int image_width,
                                        int image_height);

// The entry on an image cropped by ``dx`` columns on the left and ``dy``
// rows on the top (negative: added), ``new_width`` by ``new_height``
// afterwards, as a whole-image entry; what leaves the image is clipped.
// Only the six fields above come back: anything else the entry carried
// is not copied, as in the Python app. nullopt as entry_to_full_image.
std::optional<Json> shift_entry(const Json& entry, std::int64_t dx,
                                std::int64_t dy, int new_width,
                                int new_height);

}  // namespace geolabeller
