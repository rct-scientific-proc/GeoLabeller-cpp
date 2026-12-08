#pragma once

// The rulers along the top and the left of the map: what each one shows for
// a view, as ticks a window can draw with whatever it draws with.
//
// There are four, as in the Python app (app/axis_ruler.py), and all four
// are always there. Next to the map, degrees: longitude along the top,
// latitude down the left. Outside those, distance: how far across and how
// far down the view reaches, counted from its top-left corner - in ground
// metres wherever the ground under the view is known, in stored pixels
// over a picture with no georeferencing. A ruler with nothing to say is
// left blank rather than taken away:
//
//   the degree rulers   while no image is open
//   longitude           east of 180 degrees and west of -180 (the pixel
//                       zone is east of 180)
//   latitude            north of 85 degrees, south of -85, and while the
//                       middle of the view is in the pixel zone, where
//                       heights are rows
//   the distance rulers never, for a view the camera can hold
//
// Positions are whole view pixels, the ones the Python canvas gives its
// rulers: along a top ruler from the map's left edge, along a left ruler
// from its top edge.

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "view/camera.h"
#include "view/scene.h"

namespace geolabeller::view {

// -- how the rulers look ----------------------------------------------------

struct RulerColour {
    unsigned char red = 0, green = 0, blue = 0;
    bool operator==(const RulerColour&) const = default;
};

// Each ruler is a white strip with a one-pixel grey line on the side
// beside the map; ticks and labels are black.
inline constexpr RulerColour kRulerBackground{255, 255, 255};
inline constexpr RulerColour kRulerBorder{128, 128, 128};
inline constexpr RulerColour kRulerInk{0, 0, 0};
inline constexpr std::string_view kRulerFont = "Arial";

// Measured across the ruler, from its outer side: pixel 0 is furthest from
// the map, pixel ``thickness - 1`` lies beside it and carries the grey line.
struct RulerStyle {
    int thickness = 0;
    // A tick is one pixel wide and covers these pixels, both included.
    int tick_from = 0;
    int tick_to = 0;
    // Where the baseline of the labels lies; the letters stand on it
    // towards the outer side.
    int text_baseline = 0;
    double font_points = 0.0;
};
inline constexpr RulerStyle kDegreeRulerStyle{30, 22, 29, 18, 8.0};
inline constexpr RulerStyle kDistanceRulerStyle{26, 19, 25, 17, 7.0};

// -- a ruler ----------------------------------------------------------------

enum class RulerEdge { Top, Left };
enum class RulerKind { Degrees, Distance };
enum class RulerUnit { Metres, Pixels };

const RulerStyle& ruler_style(RulerKind kind);

struct RulerTick {
    // Degrees, east and north positive, on a degree ruler; metres or
    // stored pixels from the view's corner on a distance ruler.
    double value = 0.0;
    // The view pixel the tick is drawn at, along the ruler.
    int at = 0;
    // UTF-8. Every tick has a label.
    std::string text;
    // Where the label starts, along the ruler. Along the top the label is
    // upright and this is its left end. Down the left the label is turned
    // a quarter turn anticlockwise, to read upwards, and this is its
    // lower end, where the first letter is; it may fall on a half pixel.
    // A label is not kept inside a degree ruler (the first and last may
    // be cut by its ends); a distance ruler keeps it inside along the
    // top, and from running off the bottom down the left.
    double text_at = 0.0;

    bool operator==(const RulerTick&) const = default;
};

struct Ruler {
    RulerEdge edge = RulerEdge::Top;
    RulerKind kind = RulerKind::Degrees;
    // View pixels along the ruler.
    double length = 0.0;
    // In the order drawn: west to east, south to north (so up the
    // screen), and outwards from the view's corner.
    std::vector<RulerTick> ticks;

    bool operator==(const Ruler&) const = default;
};

// The width of a label in pixels, in the ruler's font. The label's place
// is worked out from it.
using TextWidth = std::function<double(std::string_view)>;

// -- the pieces -------------------------------------------------------------

// A rounded interval between ticks - 1, 2 or 5 times a power of ten - that
// puts about five to ten of them in ``range``. 1 for a range that is not
// a positive number.
double nice_interval(double range);

// "73.980000°W", "40.750000°N": six decimals and the hemisphere.
std::string format_longitude(double degrees);
std::string format_latitude(double degrees);

std::string_view unit_text(RulerUnit unit);     // "m", "px"
// "0", "0.25 m", "250 m", "2 km"; "250 px", "20k px".
std::string format_distance(double amount, RulerUnit unit = RulerUnit::Metres);

// -- the degree rulers ------------------------------------------------------

// ``any_layers``: whether the map holds any image at all, shown or not.
Ruler longitude_ruler(const Camera& camera, bool any_layers,
                      const TextWidth& text_width);
Ruler latitude_ruler(const Camera& camera, bool any_layers,
                     const TextWidth& text_width);

// -- the distance rulers ----------------------------------------------------

// What one view pixel covers, and in what unit.
struct RulerScale {
    double amount = 0.0;
    RulerUnit unit = RulerUnit::Metres;
};

// Ground metres across one stored pixel of the image, by its own
// georeferencing: between the middles of its first two pixels, on the
// ellipsoid. nullopt for a picture with no georeferencing.
std::optional<double> source_metres_per_pixel(const Layer& layer);

// On the map: ground metres, by the latitude at the middle of the view.
// In the pixel zone: ground metres through the georeferencing of the image
// under the middle of the view (the nearest one, off every image), and
// stored pixels when that image has none. ``data_at`` is passed to
// Scene::topmost_at where shown images overlap.
RulerScale ruler_scale(const Camera& camera, const Scene& scene,
                       const Scene::DataAt& data_at = {});

// Ticks from 0 at the view's corner, as far as the ruler is long.
// ``length`` is the ruler's length in view pixels: the view's width for
// the top ruler, its height for the left one.
Ruler distance_ruler(const RulerScale& scale, RulerEdge edge, double length,
                     const TextWidth& text_width);

// -- all four ---------------------------------------------------------------

struct MapRulers {
    RulerScale scale;
    Ruler top_distance;
    Ruler top_degrees;
    Ruler left_distance;
    Ruler left_degrees;
};

// The four rulers of a view, each as long as the view. The degree rulers'
// labels are measured with ``degree_text`` (kDegreeRulerStyle's font), the
// distance rulers' with ``distance_text``.
MapRulers map_rulers(const Camera& camera, const Scene& scene,
                     const TextWidth& degree_text,
                     const TextWidth& distance_text,
                     const Scene::DataAt& data_at = {});

// -- where they go ----------------------------------------------------------

// Window pixels, y down.
struct RulerRect {
    double x = 0.0, y = 0.0, width = 0.0, height = 0.0;
    bool operator==(const RulerRect&) const = default;
};

// The map and its rulers in an area ``width`` by ``height`` whose top-left
// corner is (0, 0): the distance rulers outermost, the degree rulers
// between them and the map, a white square in the corner.
struct RulerLayout {
    RulerRect top_distance;
    RulerRect top_degrees;
    RulerRect left_distance;
    RulerRect left_degrees;
    RulerRect corner;
    RulerRect map;
};
RulerLayout ruler_layout(double width, double height);

}  // namespace geolabeller::view
