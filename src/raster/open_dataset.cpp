#include "raster/open_dataset.h"

#include <cpl_error.h>

namespace geolabeller::raster {

std::string last_error(const std::string& fallback) {
    const char* last = CPLGetLastErrorMsg();
    return (last != nullptr && *last != '\0') ? std::string(last) : fallback;
}

GDALDatasetUniquePtr open_raster(const std::string& path, std::string* error) {
    CPLErrorReset();
    // VERBOSE_ERROR: without it a missing or unrecognised file fails with
    // no message at all.
    GDALDatasetUniquePtr dataset(GDALDataset::FromHandle(GDALOpenEx(
        path.c_str(),
        GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR, nullptr,
        nullptr, nullptr)));
    if (!dataset) {
        if (error != nullptr) {
            *error = last_error("The file could not be opened as an image");
        }
        return nullptr;
    }
    if (dataset->GetRasterCount() < 1) {
        if (error != nullptr) *error = "The file has no raster bands";
        return nullptr;
    }
    return dataset;
}

}  // namespace geolabeller::raster
