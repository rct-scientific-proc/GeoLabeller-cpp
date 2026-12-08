#pragma once

// The map's own coordinates: Web Mercator metres, x east and y NORTH (the
// Python app's scene has y down; here north is up, and only the screen has
// y down). Past the Mercator's east edge lies the pixel zone, where images
// without georeferencing are laid out, and where Waterfall shows images as
// stored.

#include <algorithm>
#include <cmath>

#include "core/geo.h"

namespace geolabeller::view {

constexpr double kWorldEdge = kMercatorMax;
constexpr double kWorldWidth = 2.0 * kMercatorMax;

// Well beyond the Mercator's edge (about 20 million).
constexpr double kPixelZoneOriginX = 25'000'000.0;
constexpr double kPixelZoneOriginY = 0.0;
constexpr double kPixelZoneScale = 50.0;        // map units a stored pixel
constexpr double kPixelZoneGroupGap = 5000.0;   // between group columns
constexpr double kWaterfallGap = 2000.0;        // between stacked images

struct Point {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const Point&) const = default;
};

struct Rect {
    double west = 0.0;
    double south = 0.0;
    double east = 0.0;
    double north = 0.0;

    double width() const { return east - west; }
    double height() const { return north - south; }
    Point centre() const { return {(west + east) / 2.0, (south + north) / 2.0}; }
    bool empty() const { return !(east > west && north > south); }
    bool contains(double x, double y) const {
        return x >= west && x <= east && y >= south && y <= north;
    }
    bool contains(const Rect& other) const {
        return other.west >= west && other.east <= east &&
               other.south >= south && other.north <= north;
    }
    bool intersects(const Rect& other) const {
        return other.west <= east && other.east >= west &&
               other.south <= north && other.north >= south;
    }
    Rect united(const Rect& other) const {
        return {std::min(west, other.west), std::min(south, other.south),
                std::max(east, other.east), std::max(north, other.north)};
    }
    Rect intersected(const Rect& other) const {
        return {std::max(west, other.west), std::max(south, other.south),
                std::min(east, other.east), std::min(north, other.north)};
    }
    Rect grown(double by) const {
        return {west - by, south - by, east + by, north + by};
    }
    bool operator==(const Rect&) const = default;
};

inline bool in_pixel_zone(double x) { return x >= kPixelZoneOriginX; }

}  // namespace geolabeller::view
