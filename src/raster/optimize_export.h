#pragma once

// Export > Optimized GeoTIFFs: a tiled copy with pyramid overviews of each
// loaded image, in a folder that mirrors the layer groups. Everything a
// copy can carry comes across: coordinate system, transform, pixel type,
// no-data value, colour interpretation, colour table, mask band, tags,
// band descriptions, scales, offsets and units.
//
// No window and no thread here: the choices the dialog offers, how its
// boxes are read, where each copy goes, the conversion itself, the loop
// over the images and the sentences said about it.

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace geolabeller::raster {

// -- what the dialog offers --------------------------------------------------

enum class OverviewResampling { Average, Nearest, Gauss, Cubic, Mode };

// "average", "nearest"...: the name written into the copy's tags.
const char* resampling_name(OverviewResampling resampling);

struct ResamplingChoice {
    const char* label;
    OverviewResampling value;
};
// In the order of the list; the first is the one chosen to start with.
inline constexpr ResamplingChoice kResamplingChoices[] = {
    {"Average (imagery)", OverviewResampling::Average},
    {"Nearest (categorical/palette)", OverviewResampling::Nearest},
    {"Gauss", OverviewResampling::Gauss},
    {"Cubic", OverviewResampling::Cubic},
    {"Mode", OverviewResampling::Mode},
};

struct CompressionChoice {
    const char* label;
    const char* value;      // "KEEP": as the source has it
};
inline constexpr CompressionChoice kCompressionChoices[] = {
    {"DEFLATE (recommended)", "DEFLATE"},
    {"LZW", "LZW"},
    {"ZSTD", "ZSTD"},
    {"None", "NONE"},
    {"Keep original", "KEEP"},
};

inline constexpr int kBlockSizeChoices[] = {256, 512};
inline constexpr int kDefaultBlockSize = 512;

// The pyramid levels asked for when the box says nothing usable.
const std::vector<std::int64_t>& default_overviews();
// "2, 4, 8, 16, 32": what the box holds to start with.
std::string default_overviews_text();

namespace optimize_text {
inline constexpr const char* kDialogTitle = "Create Optimized GeoTIFFs";
inline constexpr const char* kIntro =
    "Create tiled, pyramided copies of the loaded GeoTIFFs for faster "
    "rendering. The layer group structure is mirrored into the output "
    "directory, and each image is rewritten with internal tiling and "
    "overviews while keeping its CRS, bands, colormap and other metadata.";
inline constexpr const char* kOutputDirectory = "Output directory:";
inline constexpr const char* kOutputPlaceholder =
    "Choose a folder to write into...";
inline constexpr const char* kBrowse = "Browse...";
inline constexpr const char* kChooseFolderTitle = "Select Output Directory";
inline constexpr const char* kOptions = "Options";
inline constexpr const char* kPyramidLevels = "Pyramid levels:";
inline constexpr const char* kResampling = "Overview resampling:";
inline constexpr const char* kCompression = "Compression:";
inline constexpr const char* kBlockSize = "Tile block size:";
inline constexpr const char* kOverwrite = "Overwrite existing output files";
inline constexpr const char* kCreate = "Create";
inline constexpr const char* kCancel = "Cancel";
// The message boxes' title, and the one shown when nothing is loaded.
inline constexpr const char* kBoxTitle = "Optimized GeoTIFFs";
inline constexpr const char* kNoLayers = "No layers are loaded to optimize.";
// The progress window before the first image is named.
inline constexpr const char* kProgressTitle = "Creating Optimized GeoTIFFs";
inline constexpr const char* kPreparing = "Preparing...";
}  // namespace optimize_text

// "Structure to be created (3 image(s)):"
std::string optimize_structure_heading(size_t images);

// The folder typed into the dialog, as it is used: without the blanks
// around it. Create is enabled when this is not empty.
std::string optimize_output_dir(std::string_view typed);

// The "Pyramid levels" box read: whole numbers above 1 separated by commas
// or blanks, sorted, each once; anything else in the box is passed over,
// and the default levels stand in when nothing is left.
std::vector<std::int64_t> parse_overviews(std::string_view text);

// -- where each copy goes ----------------------------------------------------

// One component of a path made safe for the file system.
std::string sanitize_path_part(std::string_view part);

// The copy's path for a layer: a folder under ``output_dir`` for each
// part of ``group_path`` ("folder/sub"), then the source file's name
// without its extension, with ".tif". "/" separated.
std::string plan_output_path(const std::string& output_dir,
                             const std::string& group_path,
                             const std::string& file_path);

// The same for many layers ((group path, file path) each), all distinct:
// a name already taken, whatever its capitals, gets "_2", "_3"...
std::vector<std::string> plan_output_paths(
    const std::string& output_dir,
    const std::vector<std::pair<std::string, std::string>>& entries);

// A loaded layer, as the dialog and the export need it.
struct OptimizeLayer {
    std::string file_path;
    std::string group_path;     // "" at the top
};

// The dialog's preview of the folders and files to be created.
struct PreviewNode {
    std::string text;
    std::string tooltip;        // a file: the image it is a copy of
    bool folder = false;
    std::vector<PreviewNode> children;
};
std::vector<PreviewNode> optimize_preview(
    const std::vector<OptimizeLayer>& layers);

struct OptimizeTask {
    std::string source;
    std::string destination;
};
// One task per layer, in the layers' order.
std::vector<OptimizeTask> optimize_tasks(
    const std::vector<OptimizeLayer>& layers, const std::string& output_dir);

// -- the conversion ----------------------------------------------------------

struct OptimizeOptions {
    std::vector<std::int64_t> overviews = default_overviews();
    OverviewResampling resampling = OverviewResampling::Average;
    std::string compress = "DEFLATE";   // or LZW, ZSTD, NONE, KEEP
    int blocksize = 512;
    bool overwrite = false;
};

enum class OptimizeResult { Done, Skipped, Cancelled, Failed };

// Write a tiled copy of ``source`` with overviews to ``destination``.
// Skipped: the destination is there and ``overwrite`` is off. Cancelled:
// ``cancel_check`` (may be empty) answered true - it is asked before each
// block, before the overviews and before the copy takes its name. Failed:
// ``error`` says why. The copy is written beside its place as
// "<destination>.tmp" and renamed when whole, so nothing half-written is
// ever left under the destination's name. An image with a colour table
// gets nearest-neighbour overviews whatever was asked: its values are
// classes.
OptimizeResult optimize_geotiff(const std::string& source,
                                const std::string& destination,
                                const OptimizeOptions& options,
                                const std::function<bool()>& cancel_check,
                                std::string* error);

struct OptimizeError {
    std::string source;
    std::string reason;
};

struct OptimizeSummary {
    int done = 0;
    int skipped = 0;
    std::vector<OptimizeError> errors;
    bool cancelled = false;
};

// Every task in turn. ``progress`` (may be empty) is told the task's
// place from 0, how many there are and the source's file name before each
// one; ``cancelled`` (may be empty) is asked before each task and inside
// each conversion. A task that fails is noted and the rest go on.
OptimizeSummary optimize_all(
    const std::vector<OptimizeTask>& tasks, const OptimizeOptions& options,
    const std::function<void(int, int, const std::string&)>& progress,
    const std::function<bool()>& cancelled);

// -- what is said about it ---------------------------------------------------

// "Optimizing 2/7: tile_03.tif"
std::string optimize_progress_text(int index, int total,
                                   const std::string& filename);

// The message when the run ends. It is shown as a warning when there were
// errors (optimize_summary_is_warning), else as information.
std::string optimize_summary_text(const OptimizeSummary& summary);
bool optimize_summary_is_warning(const OptimizeSummary& summary);

// The status bar's line: "Optimized 3 image(s), 1 skipped".
std::string optimize_status_text(const OptimizeSummary& summary);

}  // namespace geolabeller::raster
