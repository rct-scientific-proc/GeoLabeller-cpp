#pragma once

// Export > HDF5 Dataset: the pixels cut from each raster and the whole run
// over the images, as the Python app's export_image and H5ExportWorker do
// it. raster/h5_plan.h works out where the crops and the grid lie,
// raster/h5_writer.h writes the file, and view/h5_gather.h turns the
// project and the layers shown into the images handed in here.
//
// The run is a plain function: the caller puts it on a thread of its own,
// shows the progress it reports and asks it to stop through the cancel
// callback. Nothing here reads the project: every label is a copy in its
// ExportImage.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "raster/h5_plan.h"
#include "raster/h5_writer.h"
#include "raster/source.h"

namespace geolabeller {
class NumpyGenerator;
}

namespace geolabeller::raster {

struct Scaling;

// What the export dialog hands over, with the class list the main window
// adds (Python's options dict). The defaults are the dialog's.
struct H5Options {
    int height = 64;
    int width = 64;
    // How much neighbouring grid windows share: 0 to 0.95.
    double overlap = 0.5;
    int channels = 3;
    // "uint8", "float32" or "float16".
    std::string pixel_dtype = "uint8";
    // The split every example (and, unless split_negatives, every hard
    // negative) is written with: 0 train, 1 validate, 2 test.
    int split_value = 0;
    int chunk = kDefaultChunk;
    // How far the eight offset copies sit; 0 for the centred crop alone.
    int positive_offset = kDefaultPositiveOffset;
    // "" (none), "gzip" or "lzf".
    std::string compression;
    // The dialog's two axes (kExamples*, kNegatives*): the main window
    // turns them into the images (view/h5_gather.h); the run itself does
    // not read them.
    std::string examples_scope = kExamplesAll;
    std::string negatives_scope = kNegativesAll;
    std::vector<std::string> object_ids;
    // Share the hard negatives over train / validate / test in
    // negative_ratio's proportions instead of giving them split_value.
    bool split_negatives = false;
    std::array<double, 3> negative_ratio = {0.7, 0.15, 0.15};
    // The project's classes and kHardNegative last: the file's class list.
    std::vector<std::string> classes;
};

// One raster's part of an export: how many snippets it added, how many
// hard negatives went to each split, and how many grid windows were held
// back for sharing ground with an example.
struct ImageExport {
    std::int64_t added = 0;
    std::array<std::int64_t, 3> negative_counts = {0, 0, 0};
    std::int64_t excluded = 0;
};

// A raster could not be exported; what() is what the Python app reports
// for it.
class H5ImageError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The uint8 format's pixels of ``window``: height x width x channels bytes,
// a pixel's channels together. The first three bands (or the first, as
// grey) through ``scaling`` - the file's own default stretch, null for a
// byte image, which is written as stored - clipped to 0..255, no data
// black. One channel is the luminance of the three. nullopt when no pixel
// of the bands drawn holds data. ``nodata`` is how many pixels hold none.
// Throws H5ImageError when the file cannot be read.
std::optional<std::vector<std::uint8_t>> h5_window_bytes(
    Source& source, const Window& window, int channels, const Scaling* scaling,
    std::int64_t& nodata);

// The float formats' pixels of ``window``: one grey value a pixel, band 1
// as stored for a float image, an integer image divided by its type's
// largest value (the luminance of the first three bands when it has
// them). No stretch. Pixels without data take the mean of the rest
// (``nodata`` says how many); nullopt when none has data. Throws
// H5ImageError when the file cannot be read.
std::optional<std::vector<float>> h5_window_floats(Source& source,
                                                   const Window& window,
                                                   std::int64_t& nodata);

// One raster's examples and hard negatives into ``writer`` (Python's
// export_image): the crops round its labels, then - unless examples_only -
// the grid of hard negatives, leaving out every window that shares ground
// with an example's crop or with any other label of the image.
//
// ``negative_ratio`` (null for none) shares the hard negatives over the
// splits; ``rng`` shuffles them. ``cancelled`` (may be empty) is asked
// before every crop and every grid window; a cancelled image returns what
// it has added. Throws H5ImageError with Python's words when the image
// cannot be exported - a mask of a label exported that cannot be read,
// numbers or name, before anything is written - and the snippets it had
// already added stay in the writer (run_h5_export takes them back). A
// mask of a label only protected that cannot be read is left out, and
// "label <id>: <why>" goes to ``skipped_masks`` (may be null).
ImageExport export_image(H5DatasetWriter& writer, const ExportImage& image,
                         const H5Options& options, int hard_negative_index,
                         const std::function<bool()>& cancelled,
                         const std::array<double, 3>* negative_ratio,
                         NumpyGenerator& rng,
                         std::vector<std::string>* skipped_masks = nullptr);

// What a run did (Python's summary dict and error string).
struct H5ExportResult {
    // The file could not be opened, created or finished: ``error`` says
    // why, in the Python app's words, and the rest is not filled in.
    std::string error;
    std::int64_t total = 0;             // rows the file holds now
    std::string path;
    bool cancelled = false;
    // Images that could not be exported: path and why ("file not found"
    // for one that is not there). Nothing of them is in the file.
    std::vector<std::pair<std::string, std::string>> errors;
    // Unreadable masks of labels only protected, left out of images that
    // were exported: path and "label <id>: <why>".
    std::vector<std::pair<std::string, std::string>> skipped_masks;
    std::vector<std::string> added_classes;
    std::vector<std::string> dropped_classes;
    bool split_negatives = false;
    std::array<std::int64_t, 3> negative_counts = {0, 0, 0};
    std::int64_t excluded = 0;

    bool failed() const { return !error.empty(); }
};

// Before each image: its index, how many images there are, and the
// snippets written so far.
using H5Progress =
    std::function<void(int index, int total, std::int64_t samples)>;
// True once the person has asked the run to stop.
using H5Cancelled = std::function<bool()>;

// The whole export (Python's H5ExportWorker.process): opens or makes
// ``out_path`` and writes every image's snippets into it, an image that
// fails reported, taken back out of the file and skipped. A split_value
// other than 0, 1 or 2 is refused before the file is opened. ``seed`` fixes the generator that shuffles
// the hard negatives over the splits (the app leaves it unset: a fresh one
// each run, as Python's default_rng()). Runs on the caller's thread.
H5ExportResult run_h5_export(const std::string& out_path,
                             const std::vector<ExportImage>& images,
                             const H5Options& options,
                             const H5Progress& progress = {},
                             const H5Cancelled& cancelled = {},
                             std::optional<std::uint64_t> seed = std::nullopt);

}  // namespace geolabeller::raster
