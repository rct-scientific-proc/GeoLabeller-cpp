#pragma once

// Internal to the raster library: not for the app to include.
#include <string>

#include <gdal_priv.h>

namespace geolabeller::raster {

// Open ``path`` (UTF-8) for reading as a raster image. A null pointer when
// it cannot be, with the reason in ``error`` - never an empty reason.
GDALDatasetUniquePtr open_raster(const std::string& path, std::string* error);

// GDAL's last error message, or ``fallback`` when it gave none.
std::string last_error(const std::string& fallback);

}  // namespace geolabeller::raster
