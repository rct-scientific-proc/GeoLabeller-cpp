#include "raster/rasterio_like.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <cpl_error.h>
#include <ogr_spatialref.h>

#include "raster/open_dataset.h"

namespace geolabeller::raster {

ScopedConfig::ScopedConfig(const char* key, const char* value) : key_(key) {
    const char* before = CPLGetThreadLocalConfigOption(key, nullptr);
    had_ = before != nullptr;
    if (had_) before_ = before;
    CPLSetThreadLocalConfigOption(key, value);
}

ScopedConfig::~ScopedConfig() {
    CPLSetThreadLocalConfigOption(key_, had_ ? before_.c_str() : nullptr);
}

std::string rasterio_message(std::string message) {
    std::replace(message.begin(), message.end(), '`', '\'');
    std::replace(message.begin(), message.end(), '\n', ' ');
    return message;
}

GDALDatasetUniquePtr open_as_rasterio(const std::string& path,
                                      std::string* error) {
    CPLErrorReset();
    GDALDatasetUniquePtr dataset(GDALDataset::FromHandle(GDALOpenEx(
        path.c_str(),
        GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR, nullptr,
        nullptr, nullptr)));
    if (!dataset && error != nullptr) {
        *error = rasterio_message(
            last_error("The file could not be opened as an image"));
    }
    return dataset;
}

std::optional<double> rasterio_nodata(GDALRasterBand* band) {
    int set = 0;
    const double value = band->GetNoDataValue(&set);
    if (!set) return std::nullopt;
    bool fits = true;
    switch (band->GetRasterDataType()) {
        case GDT_Byte:
            fits = value >= 0.0 && value <= 255.0;
            break;
        case GDT_Int8:
            fits = value >= -128.0 && value <= 127.0;
            break;
        case GDT_UInt16:
            fits = value >= 0.0 && value <= 65535.0;
            break;
        case GDT_Int16:
        case GDT_CInt16:
            fits = value >= -32768.0 && value <= 32767.0;
            break;
        case GDT_UInt32:
            fits = value >= 0.0 && value <= 4294967295.0;
            break;
        case GDT_Int32:
            fits = value >= -2147483648.0 && value <= 2147483647.0;
            break;
        case GDT_UInt64:
            // Below 2**64: the largest whole number of the type is not a
            // double, and the first double above it is.
            fits = value >= 0.0 && value < 18446744073709551616.0;
            break;
        case GDT_Int64:
            fits = value >= -9223372036854775808.0 &&
                   value < 9223372036854775808.0;
            break;
        case GDT_Float32:
        case GDT_CInt32:
        case GDT_CFloat32:
            fits = std::isnan(value) || std::isinf(value) ||
                   std::abs(value) <= static_cast<double>(
                                          std::numeric_limits<float>::max());
            break;
        default:
            break;
    }
    if (!fits) return std::nullopt;
    return value;
}

bool is_float_type(GDALDataType type) {
    return type == GDT_Float32 || type == GDT_Float64 || type == GDT_Float16;
}

std::string rasterio_crs_wkt(GDALDataset& dataset) {
    const char* stored = dataset.GetProjectionRef();
    if (stored == nullptr || *stored == '\0') return {};
    OGRSpatialReference srs;
    if (srs.importFromWkt(stored) != OGRERR_NONE) return stored;
    char* exported = nullptr;
    if (srs.exportToWkt(&exported) != OGRERR_NONE || exported == nullptr) {
        CPLFree(exported);
        return stored;
    }
    std::string wkt = exported;
    CPLFree(exported);
    return wkt;
}

bool gdal_failed(CPLErr result, std::string& message) {
    if (result == CE_None) {
        CPLErrorReset();
        return false;
    }
    if (CPLGetLastErrorType() != CE_Failure) {
        CPLErrorReset();
        return false;
    }
    message = rasterio_message(CPLGetLastErrorMsg());
    CPLErrorReset();
    return true;
}

}  // namespace geolabeller::raster
