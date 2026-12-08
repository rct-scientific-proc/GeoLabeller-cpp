#pragma once

// Export > Sub-images: a small GeoTIFF around every label, cut out of the
// label's own image with its pixels untouched - every band, the pixel
// type, the coordinate system, the no-data value and each band's colour
// interpretation kept - in a folder per class.
//
// No window here: the plan for one label, the export over a project, and
// the sentences said about it.

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/geo.h"
#include "core/project.h"
#include "raster/affine.h"
#include "raster/source.h"

namespace geolabeller::raster {

namespace subimage_text {
// Nothing to export.
inline constexpr const char* kNoLabelsTitle = "Export";
inline constexpr const char* kNoLabels = "No labels to export.";
// The size asked for: a number box from 0.1 to 10000, two decimals, 10 to
// start with.
inline constexpr const char* kSizeTitle = "Sub-image Size";
inline constexpr const char* kSizeLabel =
    "Enter the sub-image size in meters (width and height):";
inline constexpr double kSizeDefault = 10.0;
inline constexpr double kSizeMin = 0.1;
inline constexpr double kSizeMax = 10000.0;
inline constexpr int kSizeDecimals = 2;
inline constexpr const char* kFolderTitle =
    "Select Output Directory for Sub-images";
inline constexpr const char* kProgress = "Exporting sub-images...";
inline constexpr const char* kCancel = "Cancel";
// The title of the message at the end (subimage_summary_title).
inline constexpr const char* kDoneTitle = "Export Complete";
inline constexpr const char* kCancelledTitle = "Export Cancelled";
}  // namespace subimage_text

// The transform of the part of an image that starts at (column, row).
Affine window_transform(const Affine& transform, double column, double row);

// Ground metres across and down the pixel at (px, py), for any coordinate
// system: the pixel and its right and lower neighbours taken to WGS84 and
// measured on the ellipsoid. (0, 0) when the system cannot be taken
// there; not a number when a corner has no place on the earth.
struct GroundResolution {
    double x = 0.0;
    double y = 0.0;
};
GroundResolution ground_res_per_pixel(const Affine& transform,
                                      const CrsKey& crs, int px, int py);

// What is worked out for one label before a pixel is read.
struct SubimagePlan {
    // Why the label gets no sub-image, in the words the message lists;
    // empty when it gets one.
    std::string error;

    // The square asked for, in pixels of this image, and the part of the
    // image that is cut out: the square centred on the label, moved to
    // stay inside the image and cut where the image is smaller.
    std::int64_t full_width = 0;
    std::int64_t full_height = 0;
    Window window;

    Affine transform{};         // of the sub-image
    std::string folder;         // the class's folder, "/" separated
    std::string path;           // <folder>/<object id>_<label id>.tif

    bool ok() const { return error.empty(); }
};

// The plan for ``label`` on an image of this size, transform and
// coordinate system, for a square of ``size_m`` metres under
// ``output_dir``.
SubimagePlan plan_subimage(const std::string& image_path, const Label& label,
                           int image_width, int image_height,
                           const Affine& transform, const CrsKey& crs,
                           double size_m, const std::string& output_dir);

struct SubimageResult {
    int exported = 0;
    int rejected = 0;                   // left out: rejected in review
    std::vector<std::string> errors;    // one sentence per label not written
    bool cancelled = false;
    // The labels meant to be written - every label not rejected in
    // review - for a cancelled export's "N of M".
    int to_export = 0;
};

// A sub-image for every label of the project, image by image in the
// project's order. ``progress`` (may be empty) is told the label's place
// from 0 and how many there are before each one, and stops the export by
// answering false.
SubimageResult export_subimages(
    const Project& project, double size_m, const std::string& output_dir,
    const std::function<bool(int, int)>& progress);

// How many labels the project holds: what the progress counts to, and 0
// is when there is nothing to export.
int subimage_label_count(const Project& project);

// The message at the end. It is a warning when there were errors
// (subimage_summary_is_warning); when there were none it is also what the
// status bar shows. A cancelled export says so and how far it got, under
// its own title (Python 2.11.7: it was reported as complete).
std::string subimage_summary_text(const SubimageResult& result,
                                  const std::string& output_dir);
bool subimage_summary_is_warning(const SubimageResult& result);
const char* subimage_summary_title(const SubimageResult& result);

}  // namespace geolabeller::raster
