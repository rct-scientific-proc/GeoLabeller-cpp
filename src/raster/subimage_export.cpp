#include "raster/subimage_export.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <optional>
#include <system_error>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "core/numbers.h"
#include "core/paths.h"
#include "raster/open_dataset.h"
#include "raster/python_paths.h"
#include "raster/rasterio_like.h"

namespace geolabeller::raster {

namespace {

// int(round(value)) of a float. False, with what Python says, for a value
// that is no whole number at all. A number too large for 64 bits is held
// at the largest: it is only ever compared with an image's size.
bool rounded_whole(double value, std::int64_t& whole, std::string& error) {
    if (std::isnan(value)) {
        error = "cannot convert float NaN to integer";
        return false;
    }
    if (std::isinf(value)) {
        error = "cannot convert float infinity to integer";
        return false;
    }
    const double nearest = std::nearbyint(value);   // halves to even
    constexpr double kLimit = 4.0e18;
    whole = nearest >= kLimit    ? static_cast<std::int64_t>(kLimit)
            : nearest <= -kLimit ? -static_cast<std::int64_t>(kLimit)
                                 : static_cast<std::int64_t>(nearest);
    return true;
}

// f"{id:06d}"
std::string six_digits(std::int64_t id) {
    const bool negative = id < 0;
    std::string digits = std::to_string(id);
    if (negative) digits.erase(0, 1);
    const size_t width = negative ? 5 : 6;
    if (digits.size() < width) digits.insert(0, width - digits.size(), '0');
    return negative ? "-" + digits : digits;
}

std::string label_text(const Label& label) { return std::to_string(label.id); }

std::string processing_error(const Label& label,
                             const std::string& image_path,
                             const std::string& reason) {
    return "Error processing label " + label_text(label) + " from " +
           image_path + ": " + reason;
}

// An image opened for the labels on it, or why it could not be.
struct Opened {
    std::string path;
    GDALDatasetUniquePtr dataset;
    std::string error;
    bool has_crs = false;
    CrsKey crs;
    Affine transform{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
};

void open_image(Opened& opened, const std::string& path) {
    opened = Opened();
    opened.path = path;
    opened.dataset = open_as_rasterio(path, &opened.error);
    if (!opened.dataset) return;
    const char* projection = opened.dataset->GetProjectionRef();
    opened.has_crs = projection != nullptr && *projection != '\0';
    if (opened.has_crs) {
        OGRSpatialReference srs;
        if (srs.importFromWkt(projection) == OGRERR_NONE) {
            srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
            opened.crs = crs_key_of(srs);
        }
    }
    double gdal[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    opened.dataset->GetGeoTransform(gdal);
    opened.transform = {gdal[1], gdal[2], gdal[0], gdal[4], gdal[5], gdal[3]};
    CPLErrorReset();
}

// The window's pixels written as a GeoTIFF of their own. False with the
// reason Python would give.
bool write_subimage(GDALDataset& source, const SubimagePlan& plan,
                    std::string& error) {
    const int count = source.GetRasterCount();
    GDALRasterBand* first = source.GetRasterBand(1);
    const GDALDataType stored = first->GetRasterDataType();
    for (int b = 2; b <= count; ++b) {
        if (source.GetRasterBand(b)->GetRasterDataType() != stored) {
            error = "more than one 'dtype' found";
            return false;
        }
    }
    // numpy has one complex type of 32-bit parts.
    const GDALDataType type =
        (stored == GDT_CInt32 || stored == GDT_CFloat16) ? GDT_CFloat32
                                                         : stored;
    const Window& window = plan.window;
    std::vector<GByte> pixels(static_cast<size_t>(window.width) *
                              window.height * count *
                              GDALGetDataTypeSizeBytes(type));
    CPLErrorReset();
    if (source.RasterIO(GF_Read, window.x, window.y, window.width,
                        window.height, pixels.data(), window.width,
                        window.height, type, count, nullptr, 0, 0, 0,
                        nullptr) != CE_None) {
        error = "Read failed. See previous exception for details.";
        return false;
    }

    if (!pypath::make_folders(from_utf8(plan.folder), error)) return false;

    // The path as Python's Path() writes it: how it is handed to GDAL and
    // so how it stands in what GDAL says of it.
    const std::string path = pypath::as_native(pypath::parse_path(plan.path));
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (driver == nullptr) {
        error = "No such driver registered: GTiff";
        return false;
    }
    CPLStringList options;
    options.SetNameValue("COMPRESS", "lzw");
    CPLErrorReset();
    GDALDatasetUniquePtr chip(driver->Create(path.c_str(), window.width,
                                             window.height, count, type,
                                             options.List()));
    if (!chip) {
        error = rasterio_message(
            last_error("The sub-image could not be created"));
        return false;
    }
    std::string message;
    if (const std::optional<double> nodata = rasterio_nodata(first)) {
        for (int b = 1; b <= count; ++b) {
            if (gdal_failed(chip->GetRasterBand(b)->SetNoDataValue(*nodata),
                            message)) {
                error = message;
                return false;
            }
        }
    }
    double gdal[6] = {plan.transform[2], plan.transform[0], plan.transform[1],
                      plan.transform[5], plan.transform[3], plan.transform[4]};
    if (chip->SetGeoTransform(gdal) != CE_None) {
        error = "transform not set";
        return false;
    }
    CPLErrorReset();
    const std::string wkt = rasterio_crs_wkt(source);
    if (!wkt.empty() &&
        gdal_failed(chip->SetProjection(wkt.c_str()), message)) {
        error = message;
        return false;
    }
    if (chip->RasterIO(GF_Write, 0, 0, window.width, window.height,
                       pixels.data(), window.width, window.height, type,
                       count, nullptr, 0, 0, 0, nullptr) != CE_None) {
        error = "Write failed. See previous exception for details.";
        return false;
    }
    // Each band's colour interpretation (what makes three bands RGB). A
    // band that will not take it ends the tagging and nothing more.
    CPLErrorReset();
    for (int b = 1; b <= count; ++b) {
        if (gdal_failed(chip->GetRasterBand(b)->SetColorInterpretation(
                            source.GetRasterBand(b)->GetColorInterpretation()),
                        message)) {
            break;
        }
    }
    chip.reset();
    CPLErrorReset();
    return true;
}

}  // namespace

Affine window_transform(const Affine& transform, double column, double row) {
    double x = 0.0;
    double y = 0.0;
    affine_apply(transform, column, row, x, y);
    return affine_times(
        affine_translation(x - transform[2], y - transform[5]), transform);
}

GroundResolution ground_res_per_pixel(const Affine& transform,
                                      const CrsKey& crs, int px, int py) {
    const CrsTransformer* to_ground =
        crs.empty() ? nullptr : CrsTransformer::get(crs);
    if (to_ground == nullptr) return {0.0, 0.0};
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct Place {
        bool known = false;
        double lon = 0.0;
        double lat = 0.0;
    };
    const auto place = [&](double column, double row) {
        double x = 0.0;
        double y = 0.0;
        affine_apply(transform, column, row, x, y);
        Place out;
        out.known = to_ground->to_wgs84(x, y, out.lon, out.lat);
        return out;
    };
    const Place a = place(px, py);
    const Place b = place(px + 1.0, py);
    const Place c = place(px, py + 1.0);
    // A corner that is nowhere on the earth leaves the distance not a
    // number, as the ellipsoid's own arithmetic does in Python.
    const auto between = [nan](const Place& from, const Place& to) {
        if (!from.known || !to.known) return nan;
        return geodesic_distance(from.lat, from.lon, to.lat, to.lon);
    };
    return {between(a, b), between(a, c)};
}

SubimagePlan plan_subimage(const std::string& image_path, const Label& label,
                           int image_width, int image_height,
                           const Affine& transform, const CrsKey& crs,
                           double size_m, const std::string& output_dir) {
    SubimagePlan plan;
    const std::string id = label_text(label);
    // Tested where the label is, as the canvas tests a click: a label
    // anywhere inside the image gets a sub-image.
    if (!(0 <= label.pixel_x && label.pixel_x < image_width &&
          0 <= label.pixel_y && label.pixel_y < image_height)) {
        plan.error = "Label " + id + ": pixel coords (" +
                     fixed(label.pixel_x, 2) + ", " +
                     fixed(label.pixel_y, 2) + ") outside image bounds (" +
                     std::to_string(image_width) + "x" +
                     std::to_string(image_height) + ")";
        return plan;
    }
    const int pixel_x = static_cast<int>(label.pixel_x);
    const int pixel_y = static_cast<int>(label.pixel_y);
    const GroundResolution ground =
        ground_res_per_pixel(transform, crs, pixel_x, pixel_y);
    if (ground.x <= 0 || ground.y <= 0) {
        plan.error = "Label " + id + ": could not determine pixel resolution";
        return plan;
    }
    // The nearest whole number of pixels to the metres asked for, at
    // least one, on each axis from its own ground pixel size.
    std::string reason;
    if (!rounded_whole(size_m / ground.x, plan.full_width, reason) ||
        !rounded_whole(size_m / ground.y, plan.full_height, reason)) {
        plan.error = processing_error(label, image_path, reason);
        return plan;
    }
    plan.full_width = std::max<std::int64_t>(1, plan.full_width);
    plan.full_height = std::max<std::int64_t>(1, plan.full_height);

    // Centred on the label by the rule every snippet is centred by: the
    // label rounded to a whole pixel, the window around it, moved (not
    // cut) to stay inside the image.
    const auto start = [](double at, std::int64_t size, std::int64_t extent) {
        const std::int64_t centred =
            static_cast<std::int64_t>(std::nearbyint(at)) - size / 2;
        return std::min(std::max<std::int64_t>(centred, 0),
                        std::max<std::int64_t>(0, extent - size));
    };
    const std::int64_t column = start(label.pixel_x, plan.full_width,
                                      image_width);
    const std::int64_t row = start(label.pixel_y, plan.full_height,
                                   image_height);
    const std::int64_t width =
        std::min<std::int64_t>(image_width, column + plan.full_width) - column;
    const std::int64_t height =
        std::min<std::int64_t>(image_height, row + plan.full_height) - row;
    if (width <= 0 || height <= 0) {
        plan.error = "Label " + id + ": invalid window size, skipped";
        return plan;
    }
    if (width < plan.full_width / 2 || height < plan.full_height / 2) {
        plan.error = "Label " + id + " too close to edge, skipped";
        return plan;
    }
    plan.window = {static_cast<int>(column), static_cast<int>(row),
                   static_cast<int>(width), static_cast<int>(height)};
    plan.transform = window_transform(transform, static_cast<double>(column),
                                      static_cast<double>(row));
    plan.folder =
        pypath::as_posix(pypath::join_paths(output_dir, {label.class_name}));
    plan.path = pypath::as_posix(pypath::join_paths(
        output_dir,
        {label.class_name,
         label.object_id + "_" + six_digits(label.id) + ".tif"}));
    return plan;
}

int subimage_label_count(const Project& project) {
    size_t count = 0;
    for (const auto& image : project.images()) count += image->labels.size();
    return static_cast<int>(count);
}

SubimageResult export_subimages(
    const Project& project, double size_m, const std::string& output_dir,
    const std::function<bool(int, int)>& progress) {
    SubimageResult result;
    const int total = subimage_label_count(project);
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            if (label.review != kReviewRejected) ++result.to_export;
        }
    }
    int index = -1;
    // The image the labels in hand are on, kept open from one label to
    // the next.
    Opened opened;
    bool have_opened = false;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            ++index;
            if (progress && !progress(index, total)) {
                result.cancelled = true;
                return result;
            }
            if (label.review == kReviewRejected) {
                ++result.rejected;      // kept in the project, not exported
                continue;
            }
            const std::string& path = image->path;
            std::error_code ignored;
            if (!std::filesystem::exists(from_utf8(path), ignored)) {
                result.errors.push_back("Image not found: " + path);
                continue;
            }
            if (!have_opened || opened.path != path) {
                open_image(opened, path);
                have_opened = true;
            }
            if (!opened.dataset) {
                result.errors.push_back(
                    processing_error(label, path, opened.error));
                continue;
            }
            if (!opened.has_crs) {
                result.errors.push_back("Image has no CRS: " + path);
                continue;
            }
            const SubimagePlan plan = plan_subimage(
                path, label, opened.dataset->GetRasterXSize(),
                opened.dataset->GetRasterYSize(), opened.transform,
                opened.crs, size_m, output_dir);
            if (!plan.ok()) {
                result.errors.push_back(plan.error);
                continue;
            }
            std::string reason;
            if (!write_subimage(*opened.dataset, plan, reason)) {
                result.errors.push_back(processing_error(label, path, reason));
                continue;
            }
            ++result.exported;
        }
    }
    return result;
}

std::string subimage_summary_text(const SubimageResult& result,
                                  const std::string& output_dir) {
    std::string text =
        result.cancelled
            ? "Export cancelled: " + std::to_string(result.exported) + " of " +
                  std::to_string(result.to_export) + " sub-images written to " +
                  output_dir + " before it stopped"
            : "Exported " + std::to_string(result.exported) +
                  " sub-images to " + output_dir;
    if (result.rejected != 0) {
        text += "\n\n" + std::to_string(result.rejected) +
                " label(s) rejected in review were left out.";
    }
    if (!result.errors.empty()) {
        text += "\n\n" + std::to_string(result.errors.size()) +
                " errors occurred:";
        const size_t shown = std::min<size_t>(result.errors.size(), 5);
        for (size_t i = 0; i < shown; ++i) text += "\n" + result.errors[i];
        if (result.errors.size() > 5) {
            text += "\n... and " + std::to_string(result.errors.size() - 5) +
                    " more errors";
        }
    }
    return text;
}

bool subimage_summary_is_warning(const SubimageResult& result) {
    return !result.errors.empty();
}

const char* subimage_summary_title(const SubimageResult& result) {
    return result.cancelled ? subimage_text::kCancelledTitle
                            : subimage_text::kDoneTitle;
}

}  // namespace geolabeller::raster
