#include "raster/image_header.h"

#include <cstdlib>
#include <memory>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "raster/open_dataset.h"

namespace geolabeller::raster {

std::optional<ImageHeader> read_header(const std::string& path,
                                       std::string* error) {
    GDALDatasetUniquePtr dataset = open_raster(path, error);
    if (!dataset) return std::nullopt;
    ImageHeader header;
    header.path = path;
    header.width = dataset->GetRasterXSize();
    header.height = dataset->GetRasterYSize();
    header.bands = dataset->GetRasterCount();

    GDALRasterBand* band = dataset->GetRasterBand(1);
    header.dtype = GDALGetDataTypeName(band->GetRasterDataType());
    band->GetBlockSize(&header.block_width, &header.block_height);
    int has_nodata = 0;
    const double nodata = band->GetNoDataValue(&has_nodata);
    if (has_nodata) header.nodata = nodata;
    header.has_colour_table = band->GetColorTable() != nullptr;
    for (int i = 0; i < band->GetOverviewCount(); ++i) {
        GDALRasterBand* overview = band->GetOverview(i);
        header.overviews.emplace_back(overview->GetXSize(),
                                      overview->GetYSize());
    }
    if (const char* compression =
            dataset->GetMetadataItem("COMPRESSION", "IMAGE_STRUCTURE")) {
        header.compression = compression;
    }

    // GDAL's order is (c, a, b, f, d, e); stored here as (a, b, c, d, e, f).
    double gt[6] = {0, 1, 0, 0, 0, 1};
    const bool has_transform = dataset->GetGeoTransform(gt) == CE_None;
    header.affine = {gt[1], gt[2], gt[0], gt[4], gt[5], gt[3]};

    if (const OGRSpatialReference* srs = dataset->GetSpatialRef();
        srs != nullptr && has_transform) {
        header.georeferenced = true;
        if (const char* name = srs->GetName()) header.crs_name = name;
        const char* authority = srs->GetAuthorityName(nullptr);
        const char* code = srs->GetAuthorityCode(nullptr);
        if (authority != nullptr && code != nullptr &&
            std::string(authority) == "EPSG") {
            header.epsg = std::atoi(code);
        }
        char* wkt = nullptr;
        if (srs->exportToWkt(&wkt) == OGRERR_NONE && wkt != nullptr) {
            header.crs_wkt = wkt;
        }
        CPLFree(wkt);
    }
    return header;
}

std::optional<std::array<double, 2>> pixel_to_lonlat(const ImageHeader& header,
                                                     double px, double py) {
    if (!header.georeferenced || header.crs_wkt.empty()) return std::nullopt;
    OGRSpatialReference source;
    if (source.importFromWkt(header.crs_wkt.c_str()) != OGRERR_NONE) {
        return std::nullopt;
    }
    OGRSpatialReference wgs84;
    wgs84.importFromEPSG(4326);
    // x = easting or longitude, y = northing or latitude, whatever order
    // the authority lists them in (pyproj's always_xy).
    source.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    wgs84.SetAxisMappingStrategy(OAMS_TRADITIONAL_GIS_ORDER);
    std::unique_ptr<OGRCoordinateTransformation> transform(
        OGRCreateCoordinateTransformation(&source, &wgs84));
    if (!transform) return std::nullopt;
    const auto& [a, b, c, d, e, f] = header.affine;
    double x = a * px + b * py + c;
    double y = d * px + e * py + f;
    if (!transform->Transform(1, &x, &y)) return std::nullopt;
    return std::array<double, 2>{x, y};
}

}  // namespace geolabeller::raster
