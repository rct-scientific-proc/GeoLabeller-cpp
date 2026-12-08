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
