#include "raster/hover_snippet.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_alg.h>
#include <gdal_priv.h>
#include <gdalwarper.h>
#include <ogr_spatialref.h>

#include "core/hypot.h"
#include "raster/rasterio_like.h"
#include "raster/source_impl.h"

namespace geolabeller::raster {

namespace {

constexpr int kMapEpsg = 3857;              // what the canvas draws in
constexpr double kMapRadius = 6378137.0;
constexpr double kPi = 3.141592653589793;
// How far, in pixels of the file, the warp may stray from the exact
// transform between the map and the file.
constexpr double kWarpTolerance = 0.125;

struct Planned {
    MapOrientedPlan plan;
    std::string crs_wkt;        // the file's coordinate system
};

bool finite(double value) { return std::isfinite(value); }

Planned planned(Source& source, double pixel_x, double pixel_y, int size_px) {
    Planned out;
    MapOrientedPlan& plan = out.plan;
    GDALDataset& dataset = *source.impl().dataset;
    const int width = source.width();
    const int height = source.height();
    double gdal[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    dataset.GetGeoTransform(gdal);
    const Affine affine = {gdal[1], gdal[2], gdal[0],
                           gdal[4], gdal[5], gdal[3]};
    out.crs_wkt = rasterio_crs_wkt(dataset);
    CPLErrorReset();
    if (out.crs_wkt.empty() ||
        affine_almost_equals(affine, kIdentityAffine)) {
        return out;
    }

    // x is the easting or the longitude whatever order the authority
    // lists the axes in.
    OGRSpatialReference file_srs;
    if (file_srs.importFromWkt(out.crs_wkt.c_str()) != OGRERR_NONE) return out;
    file_srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    OGRSpatialReference map_srs;
    if (map_srs.importFromEPSG(kMapEpsg) != OGRERR_NONE) return out;
    map_srs.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    const std::unique_ptr<OGRCoordinateTransformation> to_map(
        OGRCreateCoordinateTransformation(&file_srs, &map_srs));
    const std::unique_ptr<OGRCoordinateTransformation> to_file(
        OGRCreateCoordinateTransformation(&map_srs, &file_srs));
    if (!to_map || !to_file) {
        CPLErrorReset();
        return out;
    }

    // Where the label is on the map, and how long a pixel of the file is
    // there along each of the file's axes.
    double xs[3] = {0.0, 0.0, 0.0};
    double ys[3] = {0.0, 0.0, 0.0};
    affine_apply(affine, pixel_x, pixel_y, xs[0], ys[0]);
    affine_apply(affine, pixel_x + 1, pixel_y, xs[1], ys[1]);
    affine_apply(affine, pixel_x, pixel_y + 1, xs[2], ys[2]);
    if (!to_map->Transform(3, xs, ys)) {
        CPLErrorReset();
        return out;
    }

    // A geographic file written across 180 degrees - 179.99 to 180.01 -
    // has longitudes a transform never answers: it answers within
    // -180..180, the same meridian a whole turn away. ``own_x`` brings a
    // longitude to the turn nearest the middle of the file, and the map
    // square goes on the side of the map's edge where the file's own
    // longitudes lie, so the warp finds its pixels.
    bool past_180 = false;
    double unit = 1.0;          // radians in a unit of the file's system
    if (file_srs.IsGeographic()) {
        unit = file_srs.GetAngularUnits();
        const double half = kPi / unit;
        double lowest = std::numeric_limits<double>::infinity();
        double highest = -lowest;
        for (const auto& [column, row] :
             {std::pair{0, 0}, std::pair{width, 0}, std::pair{0, height},
              std::pair{width, height}}) {
            double x = 0.0;
            double y = 0.0;
            affine_apply(affine, column, row, x, y);
            lowest = std::min(lowest, x);
            highest = std::max(highest, x);
        }
        past_180 = lowest < -half || highest > half;
    }
    const auto own_x = [&](double x) {
        const double turn = 2.0 * kPi / unit;
        double middle = 0.0;
        double unused = 0.0;
        affine_apply(affine, width / 2.0, height / 2.0, middle, unused);
        return x + turn * std::nearbyint((middle - x) / turn);
    };
    if (past_180) {
        const double own = own_x(xs[0] / kMapRadius / unit) * unit;
        const double shift = own * kMapRadius - xs[0];
        for (double& x : xs) x += shift;
    }

    const double along_column = python_hypot(xs[1] - xs[0], ys[1] - ys[0]);
    const double along_row = python_hypot(xs[2] - xs[0], ys[2] - ys[0]);
    const double res = (along_column + along_row) / 2.0;
    if (!(along_column > 0 && along_row > 0) || !finite(xs[0]) ||
        !finite(ys[0]) || !finite(res)) {
        return out;
    }

    // The north-up square on the map, and its four corners in the file.
    const int size = std::max(1, size_px);
    const double half = size / 2.0 * res;
    double sx[4] = {xs[0] - half, xs[0] + half, xs[0] + half, xs[0] - half};
    double sy[4] = {ys[0] - half, ys[0] - half, ys[0] + half, ys[0] + half};
    if (!to_file->Transform(4, sx, sy)) {
        CPLErrorReset();
        return out;
    }
    const std::optional<Affine> to_pixels = affine_inverse(affine);
    if (!to_pixels) return out;
    double first_column = std::numeric_limits<double>::infinity();
    double first_row = first_column;
    double last_column = -first_column;
    double last_row = -first_column;
    for (int i = 0; i < 4; ++i) {
        const double x = past_180 ? own_x(sx[i]) : sx[i];
        double column = 0.0;
        double row = 0.0;
        affine_apply(*to_pixels, x, sy[i], column, row);
        if (!finite(column) || !finite(row)) return out;
        first_column = std::min(first_column, column);
        last_column = std::max(last_column, column);
        first_row = std::min(first_row, row);
        last_row = std::max(last_row, row);
    }
    const double x0 = std::max(0.0, std::floor(first_column) - 2.0);
    const double y0 = std::max(0.0, std::floor(first_row) - 2.0);
    const double x1 =
        std::min(static_cast<double>(width), std::ceil(last_column) + 2.0);
    const double y1 =
        std::min(static_cast<double>(height), std::ceil(last_row) + 2.0);
    if (x1 <= x0 || y1 <= y0) return out;   // nothing of the image there

    plan.as_it_lies = false;
    plan.size = size;
    plan.window = {static_cast<int>(x0), static_cast<int>(y0),
                   static_cast<int>(x1 - x0), static_cast<int>(y1 - y0)};
    plan.source_transform = affine_times(affine, affine_translation(x0, y0));
    plan.output_transform = {res, 0.0, xs[0] - size / 2.0 * res,
                             0.0, -res, ys[0] + size / 2.0 * res};
    return out;
}

// A picture in memory for the warp, three bands of bytes, placed by
// ``transform`` in the system ``wkt`` names.
//
// The transform goes to GDAL as the Python app's warp (rasterio's
// reproject) hands it over: one that is the identity, or the identity with
// rows running north, is taken there for "no transform at all" and
// replaced by a shift far too small to see - the turn of the rows with it.
GDALDatasetUniquePtr memory_picture(int width, int height,
                                    const Affine& transform,
                                    const char* wkt) {
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("MEM");
    if (driver == nullptr) return nullptr;
    GDALDatasetUniquePtr picture(
        driver->Create("", width, height, 3, GDT_Byte, nullptr));
    if (!picture || picture->SetProjection(wkt) != CE_None) return nullptr;
    constexpr Affine kRowsNorth = {1.0, 0.0, 0.0, 0.0, -1.0, 0.0};
    const Affine given =
        (affine_almost_equals(transform, kIdentityAffine) ||
         affine_almost_equals(transform, kRowsNorth))
            ? affine_translation(1e-100, 1e-100)
            : transform;
    double gdal[6] = {given[2], given[0], given[1],
                      given[5], given[3], given[4]};
    if (picture->SetGeoTransform(gdal) != CE_None) return nullptr;
    return picture;
}

// ``part`` - the planned window, drawn - warped onto the plan's grid, with
// the options the Python app's warp runs under. False when GDAL cannot.
bool warped(const RgbImage& part, const Planned& made, bool nearest,
            RgbImage& out) {
    const MapOrientedPlan& plan = made.plan;
    OGRSpatialReference map_srs;
    if (map_srs.importFromEPSG(kMapEpsg) != OGRERR_NONE) return false;
    char* exported = nullptr;
    if (map_srs.exportToWkt(&exported) != OGRERR_NONE || exported == nullptr) {
        CPLFree(exported);
        return false;
    }
    const std::string map_wkt = exported;
    CPLFree(exported);

    GDALDatasetUniquePtr from = memory_picture(
        part.width, part.height, plan.source_transform, made.crs_wkt.c_str());
    GDALDatasetUniquePtr onto = memory_picture(
        plan.size, plan.size, plan.output_transform, map_wkt.c_str());
    if (!from || !onto) return false;
    if (from->RasterIO(GF_Write, 0, 0, part.width, part.height,
                       const_cast<std::uint8_t*>(part.rgb.data()), part.width,
                       part.height, GDT_Byte, 3, nullptr, 3,
                       static_cast<GSpacing>(part.width) * 3, 1,
                       nullptr) != CE_None) {
        return false;
    }

    CPLStringList transformer_options;
    transformer_options.SetNameValue("GCPS_OK", "TRUE");
    void* exact = GDALCreateGenImgProjTransformer2(
        GDALDataset::ToHandle(from.get()), GDALDataset::ToHandle(onto.get()),
        transformer_options.List());
    if (exact == nullptr) return false;
    void* approximate = GDALCreateApproxTransformer(GDALGenImgProjTransform,
                                                    exact, kWarpTolerance);
    if (approximate == nullptr) {
        GDALDestroyGenImgProjTransformer(exact);
        return false;
    }
    GDALApproxTransformerOwnsSubtransformer(approximate, TRUE);

    GDALWarpOptions* options = GDALCreateWarpOptions();
    char** extras = options->papszWarpOptions;
    extras = CSLSetNameValue(extras, "UNIFIED_SRC_NODATA", "YES");
    extras = CSLSetNameValue(extras, "NUM_THREADS", "1");
    // Black wherever the image does not reach.
    extras = CSLSetNameValue(extras, "INIT_DEST", "NO_DATA");
    options->papszWarpOptions = extras;
    options->eWorkingDataType = GDT_Unknown;
    options->eResampleAlg = nearest ? GRA_NearestNeighbour : GRA_Bilinear;
    options->nBandCount = 3;
    options->panSrcBands = static_cast<int*>(CPLMalloc(3 * sizeof(int)));
    options->panDstBands = static_cast<int*>(CPLMalloc(3 * sizeof(int)));
    options->padfDstNoDataReal =
        static_cast<double*>(CPLMalloc(3 * sizeof(double)));
    options->padfDstNoDataImag =
        static_cast<double*>(CPLMalloc(3 * sizeof(double)));
    for (int i = 0; i < 3; ++i) {
        options->panSrcBands[i] = i + 1;
        options->panDstBands[i] = i + 1;
        options->padfDstNoDataReal[i] = 0.0;
        options->padfDstNoDataImag[i] = 0.0;
    }
    options->pfnTransformer = GDALApproxTransform;
    options->pTransformerArg = approximate;
    options->hSrcDS = GDALDataset::ToHandle(from.get());
    options->hDstDS = GDALDataset::ToHandle(onto.get());

    bool done = false;
    {
        GDALWarpOperation warper;
        done = warper.Initialize(options) == CE_None &&
               warper.ChunkAndWarpImage(0, 0, plan.size, plan.size) ==
                   CE_None;
    }
    GDALDestroyApproxTransformer(approximate);
    GDALDestroyWarpOptions(options);
    if (!done) return false;

    out.width = plan.size;
    out.height = plan.size;
    out.rgb.assign(static_cast<size_t>(plan.size) * plan.size * 3, 0);
    return onto->RasterIO(GF_Read, 0, 0, plan.size, plan.size, out.rgb.data(),
                          plan.size, plan.size, GDT_Byte, 3, nullptr, 3,
                          static_cast<GSpacing>(plan.size) * 3, 1,
                          nullptr) == CE_None;
}

}  // namespace

std::array<int, 2> hover_place(int cursor_x, int cursor_y, int width,
                               int height,
                               const std::optional<ScreenArea>& screen) {
    int x = cursor_x + kHoverOffsetPx;
    int y = cursor_y + kHoverOffsetPx;
    if (screen) {
        // The screen's last column and row, as Qt counts a rectangle's
        // right and bottom.
        const int right = screen->left + screen->width - 1;
        const int bottom = screen->top + screen->height - 1;
        if (x + width > right) x = cursor_x - kHoverOffsetPx - width;
        if (y + height > bottom) y = cursor_y - kHoverOffsetPx - height;
        x = std::max(screen->left, x);
        y = std::max(screen->top, y);
    }
    return {x, y};
}

MapOrientedPlan plan_map_oriented_snippet(Source& source, double pixel_x,
                                          double pixel_y, int size_px) {
    return planned(source, pixel_x, pixel_y, size_px).plan;
}

ReadResult read_map_oriented_snippet(Source& source, double pixel_x,
                                     double pixel_y, int size_px,
                                     const DisplaySettings& settings,
                                     RgbImage& out, std::string* error) {
    const Planned made = planned(source, pixel_x, pixel_y, size_px);
    if (made.plan.as_it_lies) {
        return read_label_snippet(source, pixel_x, pixel_y, size_px, settings,
                                  out, error);
    }
    RgbImage part;
    const ReadResult read =
        read_display_window(source, made.plan.window, settings, part, error);
    if (read != ReadResult::Drawn) {
        out = RgbImage();
        return read;
    }
    const bool nearest = paletted_band(settings, source).has_value();
    if (!warped(part, made, nearest, out)) {
        CPLErrorReset();
        return read_label_snippet(source, pixel_x, pixel_y, size_px, settings,
                                  out, error);
    }
    return ReadResult::Drawn;
}

ReadResult read_map_oriented_snippet(const std::string& image_path,
                                     double pixel_x, double pixel_y,
                                     int size_px,
                                     const DisplaySettings& settings,
                                     RgbImage& out, std::string* error) {
    out = RgbImage();
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return ReadResult::Failed;
    return read_map_oriented_snippet(*source, pixel_x, pixel_y, size_px,
                                     settings, out, error);
}

ReadResult read_hover_snippet(Source& source, double pixel_x, double pixel_y,
                              int size_px, const DisplaySettings& settings,
                              bool oriented, RgbImage& out,
                              std::string* error) {
    if (oriented) {
        return read_map_oriented_snippet(source, pixel_x, pixel_y, size_px,
                                         settings, out, error);
    }
    return read_label_snippet(source, pixel_x, pixel_y, size_px, settings,
                              out, error);
}

ReadResult read_hover_snippet(const std::string& image_path, double pixel_x,
                              double pixel_y, int size_px,
                              const DisplaySettings& settings, bool oriented,
                              RgbImage& out, std::string* error) {
    out = RgbImage();
    Source* source = thread_source(image_path, error);
    if (source == nullptr) return ReadResult::Failed;
    return read_hover_snippet(*source, pixel_x, pixel_y, size_px, settings,
                              oriented, out, error);
}

}  // namespace geolabeller::raster
