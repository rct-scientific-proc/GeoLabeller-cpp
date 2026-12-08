#pragma once

// One image on the map: where its stored pixels are drawn.
//
// The Python app warps every image to Web Mercator on the CPU. Here the
// stored pixels are drawn as they are, on a mesh whose corners PROJ has
// placed on the map - so "where is pixel (column, row)" is asked of the
// layer, and the answer is the same whether a tile, a marker or a click
// asks.
//
// Three placements:
//   on the map     georeferenced, with a path from its CRS to the map
//   pixel zone     no georeferencing (or none usable): a plain picture,
//                  laid out east of the map, 50 map units a pixel
//   as stored      Waterfall: a georeferenced image shown raw in the
//                  pixel zone, its georeferencing kept for the labels

#include <array>
#include <optional>
#include <string>

#include "core/file_header.h"
#include "core/geo.h"
#include "view/geometry.h"

namespace geolabeller::view {

using LayerId = int;
inline constexpr LayerId kNoLayer = 0;
inline constexpr int kNoFraction = 1 << 30;

// Where a picture's data is, as fractions of its width and height (the
// raster library's DataFraction, kept here without the dependency).
struct Fraction {
    double left = 0.0, top = 0.0, right = 1.0, bottom = 1.0;
    bool operator==(const Fraction&) const = default;
};

struct Layer {
    LayerId id = kNoLayer;
    std::string path;       // canonical, as the project holds it
    std::string name;
    std::string group;      // "folder/subfolder"

    int width = 0;          // stored pixels
    int height = 0;
    std::optional<std::array<double, 6>> affine;
    CrsKey crs;

    bool visible = false;
    bool missing = false;   // the file was not there when last looked for
    double z = 0.0;         // drawn in rising order

    bool placeable = false; // has a place on the map
    bool as_stored = false; // Waterfall: shown raw meanwhile
    bool wraps = false;     // crosses 180 degrees: drawn past the east edge

    Rect bounds;            // where it is drawn now
    Rect ground;            // its place on the map (placeable layers)
    Rect zone;              // its place in the pixel zone (the others)

    // Where the data of the picture is, once a read has shown it; unset
    // until then, and for a picture that is data all over. Measured on a
    // picture of the whole image at ``fraction_level`` of its pyramid: a
    // finer picture measures it again, more closely.
    std::optional<Fraction> data_fraction;
    int fraction_level = kNoFraction;
    bool fraction_known() const { return fraction_level != kNoFraction; }

    // Map units across one stored pixel as the layer is drawn now (kept
    // by the scene; native_resolution() works it out).
    double native = 0.0;

    // Counted up when the placement changes (meshes are built again) and
    // when the pixels must be read again (other bands, another stretch).
    int placement_version = 0;
    int pixels_version = 0;

    // Drawn on the map by its georeferencing.
    bool geo() const { return placeable && !as_stored; }
    bool holds_pixel(double px, double py) const {
        return px >= 0.0 && py >= 0.0 && px < width && py < height;
    }

    // A stored pixel (column, row; fractions allowed) to where it is
    // drawn, and back. nullopt where the projection has no answer.
    std::optional<Point> to_world(double px, double py) const;
    std::optional<Point> to_pixel(double wx, double wy) const;

    // A stored pixel to the ground and back by the file's georeferencing,
    // however the image is drawn now. nullopt without georeferencing.
    std::optional<LatLon> pixel_to_latlon(double px, double py) const;
    std::optional<std::array<double, 2>> latlon_to_pixel(double lat,
                                                         double lon) const;

    // Map units across one stored pixel, by the pixel at the image's
    // middle. 0 when it cannot be told.
    double native_resolution() const;

    // What to frame the layer by: the rectangle of its data once a
    // picture has shown where that is, else its bounds.
    Rect frame_bounds() const;

    // Where a place on the map (Web Mercator) is drawn for this layer:
    // past the east edge for the far side of a layer across 180 degrees.
    double x_on(double mercator_x) const {
        return wraps && mercator_x < 0.0 ? mercator_x + kWorldWidth
                                         : mercator_x;
    }
};

// Work out the layer's place on the map from its georeferencing:
// ``ground``, ``wraps`` and ``placeable``. False - a plain picture - for a
// layer without georeferencing, or with a CRS that has no path to the map.
bool place_on_map(Layer& layer);

// The header's georeferencing onto the layer (a new file, a relocated one).
void take_header(Layer& layer, const FileHeader& header);

}  // namespace geolabeller::view
