#pragma once

// Export > HDF5 Dataset: the arithmetic of the Python app's app/h5_export.py
// - where the example crops and the hard-negative grid lie, which grid
// windows an example's ground keeps out, how the negatives are shared over
// train / validate / test, and what an export would hold - with no raster
// opened and no file written. raster/h5_writer.h writes the file and
// raster/h5_export.h cuts the pixels; view/h5_gather.h turns a project and
// the layers shown into the images an export reads.
//
// Examples (gt = true) are cut around the labels: one H x W crop centred on
// each label and eight more shifted by an offset - up, down, left, right
// and the diagonals - so an object is never sliced by a window edge. Hard
// negatives (gt = false, class "hard_negative") slide the same window over
// the raster with some overlap, leaving out every window that shares a
// pixel with an example's crop or another label's: no ground is taught as
// both an object and not one.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/project.h"

namespace geolabeller {
class NumpyGenerator;
}

namespace geolabeller::raster {

// The class every sliding-window negative is written under, always last
// in the file's list (the ML team's trainer requires it there).
inline constexpr const char* kHardNegative = "hard_negative";

// How far the eight offset copies sit from the centred crop: a quarter of
// the default 64 px snippet.
inline constexpr int kDefaultPositiveOffset = 16;

// Where the example crops come from (the dialog's first axis).
inline constexpr const char* kExamplesNone = "none";
inline constexpr const char* kExamplesObject = "object";
inline constexpr const char* kExamplesObjectVisible = "object_visible";
inline constexpr const char* kExamplesVisible = "visible";
inline constexpr const char* kExamplesAll = "all";

// Which images the hard-negative window slides over (the second axis).
inline constexpr const char* kNegativesNone = "none";
inline constexpr const char* kNegativesSame = "same";
inline constexpr const char* kNegativesVisible = "visible";
inline constexpr const char* kNegativesFlagged = "flagged";
inline constexpr const char* kNegativesAll = "all";

// A combo box's entries: the text shown and the value it stands for, in
// the order the dialog lists them.
template <class Value>
using Choices = std::vector<std::pair<const char*, Value>>;

// "Split (this batch)": the value written in the split column.
const Choices<int>& split_choices();
// "Channels": 3 or 1.
const Choices<int>& channel_choices();
// "Image compression": "" (none), "gzip" or "lzf".
const Choices<std::string>& compression_choices();
// "Pixel format": "uint8", "float32" or "float16".
const Choices<std::string>& pixel_format_choices();

// The float formats store one grey channel of native-scale values.
bool is_float_format(const std::string& pixel_dtype);

// The one sentence a fixed-size file is refused with: the dialog shows it
// in place of "snippets will be appended", and the writer throws it.
inline constexpr const char* kFixedSizeRefusal =
    "Cannot append: this file was rewritten by another tool "
    "(optimize_h5.py does this) and its datasets are fixed-size, so it "
    "must be re-created - export to a new file, or have that tool write "
    "resizable datasets.";
// A folder named as the output (3.0.0): it read as no settings, so the
// dialog promised an append the writer then failed in HDF5's words.
inline constexpr const char* kFolderRefusal =
    "Cannot export into a folder - name the .h5 file to write (or one to "
    "append to) instead.";
// What the dialog says under an output file that is no dataset it reads
// settings from and is not refused: one of no bytes is written as new
// (3.0.0: it was promised an append like any other), any other appended
// to.
inline constexpr const char* kEmptyFileNote =
    "Empty file - it will be written as a new dataset.";
inline constexpr const char* kAppendNote =
    "Existing file - snippets will be appended.";

// One raster's part in an export (Python's ExportImage).
//
// ``labels`` become example crops. ``protect`` are labels whose ground must
// not be written as a hard negative though they are not exported: every
// label on the image, whatever its class. Labels are copies, so an export
// running on a thread does not read the project while it changes.
struct ExportImage {
    std::string path;
    std::vector<Label> labels;
    // False slides the hard-negative window over this raster as well.
    bool examples_only = false;
    // The image's free-text location tag, written with every snippet.
    std::string location;
    std::vector<Label> protect;
    // The raster's size as the project knows it; only the estimate reads
    // these (the export reads the file's own).
    int src_width = 0;
    int src_height = 0;
};

// Top-left offsets tiling [0, total) with windows of ``window`` every
// ``step``, plus a last one shifted to end at the edge. None when the
// window is larger than the extent.
std::vector<std::int64_t> snippet_positions(std::int64_t total,
                                            std::int64_t window,
                                            std::int64_t step);

// The grid step for a window side and an overlap: round(side * (1 -
// overlap)), at least 1.
std::int64_t grid_step(int side, double overlap);

// A label as the crops are cut for it: where it is, its class's index
// and the object it belongs to.
struct LabelPoint {
    double x = 0.0;
    double y = 0.0;
    int class_index = 0;
    std::string object_id;
};

// One example crop: its top-left, the class and object id it is written
// with, and which label (an index into the points) it is framed on.
struct Crop {
    std::int64_t x0 = 0;
    std::int64_t y0 = 0;
    int class_index = 0;
    std::string object_id;
    size_t owner = 0;
};

// The example crops of every label, in the order they are written: the
// centred crop of every label first, then the eight offset copies of
// each. Every crop is pushed back inside the raster; crops that land on
// one spot are kept once, for whichever label sits nearest its centre (by
// the larger of the two distances), and the first to claim the spot keeps
// its place in the order. None when the raster is smaller than a crop.
//
// Throws std::invalid_argument with Python's words for a position that is
// not a number (round() of NaN or infinity raises there).
std::vector<Crop> positive_windows(const std::vector<LabelPoint>& points,
                                   int image_width, int image_height,
                                   int width, int height, int offset);

// Which windows of the grid (rows ``ys``, columns ``xs``, both sorted)
// share ground with a crop at one of ``positions``: one byte a window, row
// by row, 1 = withheld. A window at x0 overlaps a crop at px exactly when
// px - width < x0 < px + width.
std::vector<std::uint8_t> excluded_grid(
    const std::vector<std::array<std::int64_t, 2>>& positions,
    const std::vector<std::int64_t>& xs, const std::vector<std::int64_t>& ys,
    int width, int height);

// ``count`` split values (0 train, 1 validate, 2 test) in the proportions
// of ``ratio``, exact quotas shuffled by ``rng`` (numpy's shuffle). None
// for a count of 0 or less, and then rng is not drawn from.
std::vector<std::uint8_t> negative_split_pool(std::int64_t count,
                                              const std::array<double, 3>& ratio,
                                              NumpyGenerator& rng);

// What an export would contain, from label positions and the grid step
// alone (no raster read): the dialog shows it as the settings change.
struct Estimate {
    std::int64_t examples = 0;
    std::int64_t negatives = 0;
    std::int64_t total = 0;
    // Crops per class name: in ``class_names``' order (only classes with
    // crops) when names were given, else in the order first met.
    std::vector<std::pair<std::string, std::int64_t>> per_class;
    // The image data alone, which is most of the file.
    std::int64_t bytes = 0;
};

// Python's estimate_export. An image whose size is unknown (0) counts one
// crop per label - the least its labels write - and no negatives; one
// known to be smaller than a snippet counts nothing, as the export writes
// nothing from it. A crop counts under the class of the label it is
// framed on (Crop::owner). nullopt
// where Python raises (a label position that is not a number): the
// dialog then shows no estimate.
std::optional<Estimate> estimate_export(
    const std::vector<ExportImage>& images, int width, int height,
    double overlap, int channels, int positive_offset,
    const std::string& pixel_dtype = "uint8",
    const std::vector<std::string>* class_names = nullptr);

// The estimate as the line (and the class spread under it) the dialog
// shows.
std::string format_estimate(const Estimate& estimate);

}  // namespace geolabeller::raster
