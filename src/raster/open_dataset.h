#pragma once

// Internal to the raster library: not for the app to include.
#include <string>

#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "core/geo.h"

namespace geolabeller::raster {

// Open ``path`` (UTF-8) for reading as a raster image. A null pointer when
// it cannot be, with the reason in ``error`` - never an empty reason.
//
// GDAL lists a file's whole folder on every open, looking for sidecar
// files; in a folder of ten thousand images that is most of an open. A
// folder found to hold no sidecar file (listed once, the first time
// something in it is opened) is not listed again.
GDALDatasetUniquePtr open_raster(const std::string& path, std::string* error);

// GDAL's last error message, or ``fallback`` when it gave none.
std::string last_error(const std::string& fallback);

// What names this CRS in a project file: its EPSG code where it has one
// (its own, or the registry entry it matches with confidence, as the
// Python app's to_epsg() answers), else its WKT.
CrsKey crs_key_of(const OGRSpatialReference& srs);

}  // namespace geolabeller::raster
