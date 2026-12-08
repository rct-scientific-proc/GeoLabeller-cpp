#pragma once

// What an image file says about itself, as far as the project cares: its
// size and where it sits on the ground. Logic that compares a file with
// the project's record of it (missing images, re-seating labels, ground
// truth imports) takes this, and a function that reads one, so none of
// that logic needs GDAL: the raster library supplies the reader, a test
// supplies a table.

#include <array>
#include <functional>
#include <optional>
#include <string>

#include "core/geo.h"

namespace geolabeller {

struct FileHeader {
    int width = 0;
    int height = 0;
    // Pixel -> CRS coordinates, as ImageEntry::affine. Unset for a file
    // without georeferencing.
    std::optional<std::array<double, 6>> affine;
    CrsKey crs;                 // empty for a file without a CRS
};

// The header of the file at ``path`` (UTF-8), or nullopt when there is no
// such file or it cannot be read as an image.
using HeaderReader =
    std::function<std::optional<FileHeader>(const std::string& path)>;

}  // namespace geolabeller
