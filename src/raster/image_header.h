#pragma once

#include <array>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace geolabeller::raster {

// What a GeoTIFF's header says, read without touching its pixels - what a
// bulk import reads per file.
struct ImageHeader {
    std::string path;               // UTF-8
    int width = 0;
    int height = 0;
    int bands = 0;
    std::string dtype;              // GDAL's name: Byte, UInt16, Float32...
    int block_width = 0;
    int block_height = 0;
    std::string compression;        // "" when uncompressed
    std::optional<double> nodata;
    bool has_colour_table = false;
    std::vector<std::pair<int, int>> overviews;     // (width, height) each

    // Georeferenced = it names a coordinate system. An image without one
    // has no ground, and belongs in the pixel zone.
    bool georeferenced = false;
    // The affine as the Python app stores it (rasterio order):
    // x = a*col + b*row + c,  y = d*col + e*row + f.
    std::array<double, 6> affine{1, 0, 0, 0, 1, 0};
    std::string crs_name;
    std::optional<int> epsg;
    std::string crs_wkt;
};

// The header of ``path``, or nullopt with the reason in ``error``.
std::optional<ImageHeader> read_header(const std::string& path,
                                       std::string* error = nullptr);

// Where a pixel is on the ground: (lon, lat) in WGS84 degrees for column
// ``px``, row ``py`` (fractions allowed; 0,0 is the image's top-left
// corner). nullopt for an image that is not georeferenced.
std::optional<std::array<double, 2>> pixel_to_lonlat(const ImageHeader& header,
                                                     double px, double py);

}  // namespace geolabeller::raster
