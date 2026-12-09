#pragma once

// Named binary masks on a label's snippet: the rest of the Python app's
// app/masks.py, beside what core/mask_shift.h already holds (the runs of a
// stored mask, and moving it with its image).
//
// Two kinds of thing are worked on here.
//
// - Stored masks: JSON entries {"name", "x0", "y0", "width", "height",
//   "rle"} on a label (core/mask_shift.h says how the runs read). Since
//   format 4.0 an entry's window is the whole image, which can be billions
//   of pixels, so nothing here makes an array the size of an entry: they
//   are read, cut to a window, merged and written as per-row spans of 1s,
//   costing the number of runs in time and the window asked for in memory.
// - Windows: what the editor paints in, a snippet or a crop, small enough
//   to hold pixel by pixel. A Bitmap is one: the counterpart of the
//   (height, width) numpy bool arrays app/masks.py passes about.
//
// Every function gives what the Python one gives, to the bit; the tests
// hold each against the Python app over random masks
// (tests/oracle/make_masks_fixtures.py).
//
// When things go wrong:
// - Where the Python app raises on what a file or a person gave it - runs
//   that lie about their window, a window of negative size, a pixel that
//   is not on the snippet - the function here returns std::nullopt.
// - Where it would raise because the caller passed arrays that do not fit
//   each other (a barrier of another size than the mask, pixels of no
//   channels), that is a mistake in the calling code, and
//   std::invalid_argument is thrown. numpy would sometimes broadcast such
//   arrays instead; nothing in the app relies on that.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/json.h"

namespace geolabeller {

// A binary window: ``height`` rows of ``width`` pixels, row-major, each
// byte 0 or 1.
struct Bitmap {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> bits;

    Bitmap() = default;
    // ``columns`` by ``rows``, all 0. Neither may be negative.
    Bitmap(int columns, int rows);

    bool at(int x, int y) const {
        return bits[static_cast<size_t>(y) * static_cast<size_t>(width) +
                    static_cast<size_t>(x)] != 0;
    }
    void set(int x, int y, bool on) {
        bits[static_cast<size_t>(y) * static_cast<size_t>(width) +
             static_cast<size_t>(x)] = on ? 1 : 0;
    }
    bool operator==(const Bitmap&) const = default;
};

// A window of byte values, row-major: how unlike one pixel the others are
// (pixel_difference).
struct ByteImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> values;

    bool operator==(const ByteImage&) const = default;
};

// The snippet as displayed, for the Wand: ``height`` rows of ``width``
// pixels of ``channels`` bytes each (RGB is 3; 1 is a grey picture, the
// Python app's (height, width) array), row-major with the channels
// interleaved. A view: the bytes belong to the caller.
struct DisplayPixels {
    int width = 0;
    int height = 0;
    int channels = 1;
    const std::uint8_t* data = nullptr;
};

// A window of raw source values, for the statistics: per band,
// ``height`` * ``width`` values row-major, as the band's own numbers
// converted to double (which is what the Python app compares and sums).
struct RawWindow {
    int width = 0;
    int height = 0;
    std::vector<std::vector<double>> bands;
};

// --- Encoding ---------------------------------------------------------------

// The runs of a window read row-major, alternating 0s and 1s and always
// starting with a run of 0s (a window whose first pixel is set starts
// with a run of none). Empty for a window of no pixels.
std::vector<std::int64_t> encode_rle(const Bitmap& mask);

// The runs as an entry stores them: one comma-separated string.
std::string rle_text(const std::vector<std::int64_t>& runs);

// The window the runs encode. nullopt when a run is negative, when the
// runs do not add up to width * height (a mask that lies must fail, not
// be drawn shifted), or when the width or height is negative.
std::optional<Bitmap> decode_rle(const std::vector<std::int64_t>& runs,
                                 std::int64_t width, std::int64_t height);

// The entry of a mask painted in a window at (x0, y0): the form format
// 3.9 wrote, which readers still accept. name, x0, y0, width, height,
// rle, in that order.
Json mask_entry(const std::string& name, std::int64_t x0, std::int64_t y0,
                const Bitmap& mask);

// A painted window as a whole-image entry on an image ``image_width`` by
// ``image_height``: what lies outside the image is clipped. The runs are
// worked out from the window's row spans, so the image-sized canvas is
// never made.
Json full_image_entry(const std::string& name, std::int64_t x0,
                      std::int64_t y0, const Bitmap& mask, int image_width,
                      int image_height);

// --- Reading a stored mask --------------------------------------------------

// A stored mask read once, for many window reads: the Python app's
// prepare_entry. Its runs are parsed and checked, and the box round its
// painted pixels is known, so a window that cannot touch them is turned
// away on four comparisons instead of a walk over the runs. (The H5 export
// asks every mask about every crop.)
struct PreparedEntry {
    // The window, read as core/mask_shift.h's entry_window_number reads
    // it.
    std::int64_t x0 = 0;
    std::int64_t y0 = 0;
    std::int64_t width = 0;
    std::int64_t height = 0;
    std::vector<std::int64_t> runs;

    // Rows row0 to row1 and columns col0 to col1 (ends excluded), in
    // image coordinates: row0 is the first span's row and row1 one past
    // the last span's, col0 the least first column and col1 the greatest
    // end column. None when nothing is painted. (Until 3.0.0 Python began
    // col1 at 0, so the box of a mask lying wholly left of the image
    // reached column 0.)
    struct Box {
        std::int64_t row0 = 0;
        std::int64_t row1 = 0;
        std::int64_t col0 = 0;
        std::int64_t col1 = 0;
        bool operator==(const Box&) const = default;
    };
    std::optional<Box> box;
};

// nullopt where Python raises: x0, y0, width or height missing or not a
// number (core/mask_shift.h's entry_window_number; a window past what an
// int holds is refused here, where Python would go on), runs missing or
// not whole numbers, a negative run, or runs that do not cover the
// window. The name is not read.
std::optional<PreparedEntry> prepare_entry(const Json& entry);

// The (height, width) window of an entry as stored, its width and height
// read as every reader reads them (core/mask_shift.h's
// entry_window_number: text, fractions and true / false too, since
// 3.0.0); x0 and y0 are not read. nullopt where that refuses, and where
// decode_rle does.
std::optional<Bitmap> entry_array(const Json& entry);

// A stored mask cut to another window of the image, ``width`` by
// ``height`` at (x0, y0): its pixels inside the window land where they
// are, everything else is 0. This keeps a mask painted at one snippet
// size right under any other, and lines it up with the H5 export's crops.
// The entry's runs are walked, not decoded, so the memory is the
// window's. nullopt for a negative width or height, and where
// prepare_entry is.
std::optional<Bitmap> entry_in_window(const Json& entry, std::int64_t x0,
                                      std::int64_t y0, int width, int height);
std::optional<Bitmap> entry_in_window(const PreparedEntry& entry,
                                      std::int64_t x0, std::int64_t y0,
                                      int width, int height);

// An edited window put back into the mask stored before, without losing
// what lies outside the window (painted earlier at a larger snippet
// size): the window replaces its own rectangle, erasures included, and
// everything else is kept. ``previous`` may be null: nothing stored yet.
//
// This form gives a whole-image entry on an image ``image_width`` by
// ``image_height``, spliced span by span: the previous spans cut against
// the rectangle, the window's own put in, the lot written again. nullopt
// when ``previous`` cannot be read (as prepare_entry).
std::optional<Json> merged_entry(const std::string& name, std::int64_t x0,
                                 std::int64_t y0, const Bitmap& layer,
                                 const Json* previous, int image_width,
                                 int image_height);

// The form without an image size (format 3.9, and callers that do not
// know it): the entry covers the union of the two windows. The previous
// window's four numbers are read as every reader reads them
// (entry_window_number); nullopt where that refuses, and where
// entry_in_window does. (Until 3.0.0 Python took them as they were.)
std::optional<Json> merged_entry(const std::string& name, std::int64_t x0,
                                 std::int64_t y0, const Bitmap& layer,
                                 const Json* previous);

// --- Regions ------------------------------------------------------------------

// Every ``ground`` pixel that can be reached from a ``seed`` pixel through
// ground: up, down, left and right, or with ``diagonal`` corner to corner
// as well. Python passes whole runs at a time to keep up with a drag; a
// scanline fill does it here, at the cost of the region.
Bitmap flood(const Bitmap& seed, const Bitmap& ground, bool diagonal = false);

// How unlike pixel (x, y) every pixel is: the most any channel differs, in
// levels (the larger less the smaller, so nothing wraps). The Wand's
// ground at every tolerance, found once per press. nullopt when (x, y) is
// not a pixel of the snippet, a negative x or y included (until 3.0.0
// that counted from the far side, as numpy indexes).
std::optional<ByteImage> pixel_difference(const DisplayPixels& pixels, int x,
                                          int y);

// The Wand: the patch round pixel (x, y) that looks like it. A pixel is
// like the one clicked when every channel is within ``tolerance`` levels
// of it, and is in the patch when it can be reached from the click
// through such pixels, up, down, left and right. ``barrier`` pixels (other
// masks, when masks may not overlap) are never taken nor crossed.
// ``difference`` is pixel_difference(pixels, x, y) found already, for a
// drag that asks at tolerance after tolerance. Empty when (x, y) is
// outside the snippet or on the barrier.
//
// Python floods a window round the click that it widens while the patch
// reaches the window's edge, so a small patch costs its neighbourhood; a
// fill from the click does that by itself, with the same pixels.
Bitmap similar_region(const DisplayPixels& pixels, int x, int y,
                      int tolerance, const Bitmap* barrier = nullptr,
                      const ByteImage* difference = nullptr);

// The mask a pixel wider all round: every pixel beside one of its own
// (above, below, left or right) joins it, except ``barrier`` pixels that
// were not already its.
Bitmap grow(const Bitmap& mask, const Bitmap* barrier = nullptr);

// The mask a pixel narrower all round: a pixel stays only if the four
// beside it are in the mask too. Beyond the window counts as mask, so a
// mask cut off by the window's edge is not eaten inward from it.
Bitmap shrink(const Bitmap& mask);

// The separate pieces of a mask, numbered: 0 off the mask, 1 to ``count``
// on it, one number a piece, in the order of each piece's first pixel
// read row-major. Pixels that touch only corner to corner are one piece:
// a thin slanting stroke is one stroke, not a row of specks.
struct Pieces {
    int width = 0;
    int height = 0;
    std::vector<std::int32_t> labels;
    int count = 0;
};
Pieces pieces(const Bitmap& mask);

// A tidied mask and how much the tidying did: pieces removed
// (remove_specks) or pixels added (fill_enclosed). When it did nothing,
// ``mask`` is the mask given.
struct Tidied {
    Bitmap mask;
    std::int64_t changed = 0;
};

// The mask without its pieces of fewer than ``smaller_than`` pixels. The
// largest piece always stays, however small (the first of them, when two
// are as large): a mask that is one small piece is not a speck of itself.
Tidied remove_specks(const Bitmap& mask, std::int64_t smaller_than);

// The mask with every region it fully encloses filled. The open ground is
// flooded inward from the window's border (4-connected, so an outline
// whose pixels touch only corner to corner still closes); what it cannot
// reach is enclosed. An outline with a gap encloses nothing and comes
// back unchanged with 0 added: the editor's "close the hull first".
// ``barrier`` pixels (other masks) are walls the flood cannot cross and
// the fill never takes; with walls a hole is filled only if it touches
// this mask's own pixels. A window of no rows or no columns encloses
// nothing and comes back unchanged (Python raised until 3.0.0).
Tidied fill_enclosed(const Bitmap& mask, const Bitmap* barrier = nullptr);

// A corner of a polygon in pixel coordinates: pixel (c, r) covers the
// unit square from (c, r) to (c + 1, r + 1).
struct PolygonPoint {
    double x = 0.0;
    double y = 0.0;
};

// The pixels inside a polygon, ``width`` by ``height``: those whose centre
// is inside, so two polygons sharing an edge share no pixel. Closed from
// the last corner to the first, clipped at the window, even-odd (a figure
// of eight fills both lobes). Fewer than three corners enclose nothing,
// and so does a polygon with a corner that is not a finite number (NaN or
// an infinity) or with corners so far out that where an edge crosses a
// row overflows: the window comes back empty. A negative width or height
// is a window of none. (Until 3.0.0 Python raised for a negative size and
// for most such corners, and filled for some.)
Bitmap polygon_mask(const std::vector<PolygonPoint>& points, int width,
                    int height);

// --- Statistics ---------------------------------------------------------------

// How many columns of a row one strip of window_totals holds.
constexpr int kStatisticsStrip = 64;

// Sums of a raw window, taken once per snippet so the readout after a
// stroke costs the stroke's pixels. Each row is cut into strips of
// kStatisticsStrip columns (the last one short), and for every band a
// strip has its count of valid pixels, their sum, and their spread: the
// sum of squared deviations from the strip's OWN mean. NaN, the
// infinities and the declared ``nodata`` count for nothing.
//
// Every sum is numpy's pairwise sum of one strip's values in reading
// order, as Python takes it, so every number is Python's to the bit.
// (Until 3.0.0 these were the window's sums about the window's mean, and
// the background the window less the object: a nearly constant background
// far from that mean cancelled to rounding noise, a spread of 7.8e-05
// where there was none. Python's sum of squares was np.dot then, whose
// order the BLAS kernel picks, so no other program could match its bits.)
struct WindowTotals {
    int rows = 0;       // the window's height
    int strips = 0;     // a row's: its width / kStatisticsStrip, rounded up
    // One a band, each ``rows`` * ``strips`` long, row by row.
    struct Band {
        std::vector<std::int64_t> count;
        std::vector<double> total;
        std::vector<double> spread;
    };
    std::vector<Band> bands;
};
// Throws std::invalid_argument when a band does not hold width * height
// values.
WindowTotals window_totals(const RawWindow& pixels,
                           std::optional<double> nodata = std::nullopt);

// Per-band mean and spread of the masked object against the rest of the
// window (raw values, not the display stretch), nodata left out of both.
// ``totals`` is window_totals(pixels, nodata) taken already: the strips
// the mask's bounding box touches are then read pixel by pixel - the
// object, and the background beside it - and every other strip is
// background, its count, sum and spread from the totals.
//
// Every spread is about a mean of its own, and the background's strips are
// put together as within-strip spread plus between-strip spread, which
// adds and never subtracts: a background of one value reads 0, however far
// the object lies from it. The sums are numpy's, in numpy's order, so
// every number is Python's to the bit, however many bands there are.
//
// nullopt when the mask holds no pixel or every pixel, when a band has
// nothing valid on one side, or when there are no bands. Throws
// std::invalid_argument when the mask is not the window's size or
// ``totals`` is not for this window (as many bands, rows and strips).
struct MaskStatistics {
    std::int64_t pixels_object = 0;
    std::int64_t pixels_background = 0;
    std::vector<double> object_mean;
    std::vector<double> object_std;
    std::vector<double> background_mean;
    std::vector<double> background_std;
};
std::optional<MaskStatistics> mask_statistics(
    const RawWindow& pixels, const Bitmap& mask,
    std::optional<double> nodata = std::nullopt,
    const WindowTotals* totals = nullptr);

}  // namespace geolabeller
