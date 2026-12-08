#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace geolabeller::raster {

// Start GDAL and PROJ, once. ``share_dir`` holds their data: share_dir/proj
// (proj.db) and share_dir/gdal. Without proj.db no coordinate system can be
// named, so this comes before any file is opened.
void init(const std::filesystem::path& share_dir);

// init() with the "share" folder beside the running executable, where the
// build copies the data.
void init_beside_executable();

struct Versions {
    std::string gdal;
    std::string proj;
    std::vector<std::string> drivers;   // GDAL's raster and vector formats
};
Versions versions();

}  // namespace geolabeller::raster
