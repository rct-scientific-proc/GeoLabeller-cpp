#include "view/axis_ruler.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "core/geo.h"
#include "core/numbers.h"

namespace geolabeller::view {

namespace {

// Python's math.radians multiplies by this one constant.
constexpr double kRadians = std::numbers::pi / 180.0;

// The degree rulers stop here: the map's own east and west edges, and a
// round latitude short of where the Mercator runs out.
constexpr double kLongitudeEdge = 180.0;
constexpr double kLatitudeEdge = 85.0;

constexpr std::string_view kDegreeSign = "\xC2\xB0";

// Where a longitude is on the map, multiplied in the order the Python
// ruler multiplies, so that the place is Python's to the last bit (core's
// lonlat_to_mercator takes another order).
double longitude_x(double lon) { return kEarthRadius * (lon * kRadians); }

double latitude_y(double lat) {
    double x = 0.0, y = 0.0;
    lonlat_to_mercator(0.0, lat, x, y);
    return y;
}

double longitude_at(double x) {
    double lon = 0.0, lat = 0.0;
    mercator_to_lonlat(x, 0.0, lon, lat);
    return lon;
}

double latitude_at(double y) {
    double lon = 0.0, lat = 0.0;
    mercator_to_lonlat(0.0, y, lon, lat);
    return lat;
}

// The whole pixel a place in the view is drawn at. The Python rulers ask
// the canvas (mapFromScene), which rounds as Qt 5 rounds a point: a half
// goes right, or down. nullopt for a place too far off to have a pixel.
std::optional<int> whole_pixel(double at) {
    if (!(std::fabs(at) < 2.0e9)) return std::nullopt;
    if (at >= 0.0) return static_cast<int>(at + 0.5);
    const int below = static_cast<int>(at - 1.0);
    return static_cast<int>(at - static_cast<double>(below) + 0.5) + below;
}

// The first multiple of ``interval`` at or past ``from``. Python counts
// the steps in whole numbers, whose zero has no sign: the tick at zero is
// 0, never -0 (which would be labelled "-0.000000").
double first_tick(double from, double interval) {
    double steps = std::ceil(from / interval);
    if (steps == 0.0) steps = 0.0;
    return steps * interval;
}

double width_of(const TextWidth& text_width, const std::string& text) {
    return text_width ? text_width(text) : 0.0;
}

// The ticks of a degree ruler from ``low`` to ``high`` degrees. ``place``
// gives the view pixel of a value, ``label`` its text, and ``text_start``
// where the text starts for a tick's pixel and the text's width.
template <typename Place, typename Label, typename TextStart>
void degree_ticks(Ruler& ruler, double low, double high, const Place& place,
                  const Label& label, const TextStart& text_start,
                  const TextWidth& text_width) {
    if (!(high > low)) return;
    const double interval = nice_interval(high - low);
    double value = first_tick(low, interval);
    while (value <= high) {
        const std::optional<int> at = place(value);
        if (at && *at >= 0 && *at <= ruler.length) {
            RulerTick tick;
            tick.value = value;
            tick.at = *at;
            tick.text = label(value);
            tick.text_at = text_start(*at, width_of(text_width, tick.text));
            ruler.ticks.push_back(std::move(tick));
        }
        // A step too small to move the value would never end (no view
        // the camera holds is that close).
        const double next = value + interval;
        if (!(next > value)) break;
        value = next;
    }
}

// The image whose scale a view in the pixel zone reads: the one under the
// middle of the view, and off every image - in the gap between two of a
// Waterfall stack, say - the nearest, so that the unit does not flicker
// as the view crosses a gap. Of two as near, the first of the stack; out
// of Waterfall the one drawn on top (Python walks a set there, and takes
// whichever comes first).
const Layer* layer_for_scale(const Scene& scene, const Point& at,
                             const Scene::DataAt& data_at) {
    if (const Layer* under = scene.get(scene.topmost_at(at.x, at.y, data_at))) {
        return under;
    }
    const bool stacked = scene.stacked();
    const Layer* nearest = nullptr;
    double best = 0.0;
    const auto consider = [&](const Layer* layer) {
        if (layer == nullptr) return;
        // From the middle of the view to the image's box; zero inside.
        const Rect& box = layer->bounds;
        const double dx = std::max({box.west - at.x, 0.0, at.x - box.east});
        const double dy = std::max({box.south - at.y, 0.0, at.y - box.north});
        const double gap = dx * dx + dy * dy;
        if (nearest == nullptr || gap < best ||
            (!stacked && gap == best && layer->z > nearest->z)) {
            nearest = layer;
            best = gap;
        }
    };
    if (stacked) {
        for (const LayerId id : scene.stack()) consider(scene.get(id));
    } else {
        for (const LayerId id : scene.visible()) consider(scene.get(id));
    }
    return nearest;
}

}  // namespace

const RulerStyle& ruler_style(RulerKind kind) {
    return kind == RulerKind::Degrees ? kDegreeRulerStyle
                                      : kDistanceRulerStyle;
}

double nice_interval(double range) {
    // Python raises for a range that is not a number, and for one so
    // small that a seventh of it is nothing; no ruler asks for either.
    if (!(range > 0.0) || !std::isfinite(range)) return 1.0;
    const double rough = range / 7.0;
    if (!(rough > 0.0)) return 1.0;
    const double magnitude = std::pow(10.0, std::floor(std::log10(rough)));
    if (!(magnitude > 0.0)) return 1.0;
    const double normalised = rough / magnitude;
    double nice = 10.0;
    if (normalised < 1.5) {
        nice = 1.0;
    } else if (normalised < 3.0) {
        nice = 2.0;
    } else if (normalised < 7.0) {
        nice = 5.0;
    }
    return nice * magnitude;
}

std::string format_longitude(double degrees) {
    std::string text = degrees >= 0.0 ? fixed(degrees, 6) : fixed(-degrees, 6);
    text += kDegreeSign;
    text += degrees >= 0.0 ? 'E' : 'W';
    return text;
}

std::string format_latitude(double degrees) {
    std::string text = degrees >= 0.0 ? fixed(degrees, 6) : fixed(-degrees, 6);
    text += kDegreeSign;
    text += degrees >= 0.0 ? 'N' : 'S';
    return text;
}

std::string_view unit_text(RulerUnit unit) {
    return unit == RulerUnit::Metres ? "m" : "px";
}

std::string format_distance(double amount, RulerUnit unit) {
    if (amount == 0.0) return "0";
    if (unit != RulerUnit::Metres) {
        // A count of pixels is never dressed up as metres; a large one
        // is kept short.
        std::string text = amount >= 10000.0 ? general(amount / 1000.0) + "k "
                                             : general(amount) + " ";
        text += unit_text(unit);
        return text;
    }
    if (amount >= 1000.0) return general(amount / 1000.0) + " km";
    if (amount >= 1.0) return general(amount) + " m";
    return fixed(amount, 2) + " m";
}

Ruler longitude_ruler(const Camera& camera, bool any_layers,
                      const TextWidth& text_width) {
    Ruler ruler{RulerEdge::Top, RulerKind::Degrees, camera.width(), {}};
    if (!any_layers) return ruler;
    const Rect view = camera.bounds();
    const double west = std::clamp(longitude_at(view.west), -kLongitudeEdge,
                                   kLongitudeEdge);
    const double east = std::clamp(longitude_at(view.east), -kLongitudeEdge,
                                   kLongitudeEdge);
    degree_ticks(
        ruler, west, east,
        [&camera](double lon) {
            return whole_pixel(camera.to_screen(longitude_x(lon), 0.0).x);
        },
        format_longitude,
        // Centred on the tick, on a whole pixel.
        [](int at, double width) { return std::trunc(at - width / 2.0); },
        text_width);
    return ruler;
}

Ruler latitude_ruler(const Camera& camera, bool any_layers,
                     const TextWidth& text_width) {
    Ruler ruler{RulerEdge::Left, RulerKind::Degrees, camera.height(), {}};
    if (!any_layers) return ruler;
    const Rect view = camera.bounds();
    // Looking at pictures as stored (Waterfall, files with no
    // georeferencing): heights there are rows, not latitudes. By the
    // middle of the view: a framed image has a margin reaching out of the
    // zone.
    if (in_pixel_zone((view.west + view.east) / 2.0)) return ruler;
    const double south = std::clamp(latitude_at(view.south), -kLatitudeEdge,
                                    kLatitudeEdge);
    const double north = std::clamp(latitude_at(view.north), -kLatitudeEdge,
                                    kLatitudeEdge);
    degree_ticks(
        ruler, south, north,
        [&camera](double lat) {
            return whole_pixel(camera.to_screen(0.0, latitude_y(lat)).y);
        },
        format_latitude,
        // Centred on the tick: the text starts half its width below.
        [](int at, double width) { return at + width / 2.0; }, text_width);
    return ruler;
}

std::optional<double> source_metres_per_pixel(const Layer& layer) {
    const auto here = layer.pixel_to_latlon(0.5, 0.5);
    const auto across = layer.pixel_to_latlon(1.5, 0.5);
    if (!here || !across) return std::nullopt;
    const double metres =
        geodesic_distance(here->lat, here->lon, across->lat, across->lon);
    if (!(metres > 0.0) || !std::isfinite(metres)) return std::nullopt;
    return metres;
}

RulerScale ruler_scale(const Camera& camera, const Scene& scene,
                       const Scene::DataAt& data_at) {
    const double per_pixel = camera.scale();
    if (!(per_pixel > 0.0)) return {0.0, RulerUnit::Metres};
    const Point middle = camera.centre();
    if (!in_pixel_zone(middle.x)) {
        // The map's metres are stretched by 1 / cos(latitude).
        return {per_pixel * std::cos(latitude_at(middle.y) * kRadians),
                RulerUnit::Metres};
    }
    // Stored pixels, which have a ground size whenever the image kept its
    // georeferencing (Waterfall shows such images as stored).
    const double stored_pixels = per_pixel / kPixelZoneScale;
    if (const Layer* layer = layer_for_scale(scene, middle, data_at)) {
        if (const auto metres = source_metres_per_pixel(*layer)) {
            return {stored_pixels * *metres, RulerUnit::Metres};
        }
    }
    return {stored_pixels, RulerUnit::Pixels};
}

Ruler distance_ruler(const RulerScale& scale, RulerEdge edge, double length,
                     const TextWidth& text_width) {
    Ruler ruler{edge, RulerKind::Distance, length, {}};
    const double per_pixel = scale.amount;
    if (!(per_pixel > 0.0) || !(length > 0.0) || !(length < 2.0e9)) {
        return ruler;
    }
    const double whole = length * per_pixel;
    if (!std::isfinite(whole)) return ruler;
    const double interval = nice_interval(whole);
    if (!(interval > 0.0)) return ruler;

    for (int step = 0;; ++step) {
        const double amount = step * interval;
        const double place = amount / per_pixel;    // pixels from the corner
        if (!(place <= length)) break;
        RulerTick tick;
        tick.value = amount;
        tick.at = static_cast<int>(place);
        tick.text = format_distance(amount, scale.unit);
        const double width = width_of(text_width, tick.text);
        if (edge == RulerEdge::Top) {
            // Centred on the tick, and kept inside the ruler at both ends.
            tick.text_at = std::max(
                0.0, std::min(std::trunc(tick.at - width / 2.0),
                              length - width));
        } else {
            // Kept from running off the bottom; the first is cut by the
            // top, as Python's is.
            tick.text_at = std::min(tick.at + width / 2.0, length);
        }
        ruler.ticks.push_back(std::move(tick));
    }
    return ruler;
}

MapRulers map_rulers(const Camera& camera, const Scene& scene,
                     const TextWidth& degree_text,
                     const TextWidth& distance_text,
                     const Scene::DataAt& data_at) {
    MapRulers rulers;
    const bool any_layers = !scene.empty();
    rulers.scale = ruler_scale(camera, scene, data_at);
    rulers.top_distance = distance_ruler(rulers.scale, RulerEdge::Top,
                                         camera.width(), distance_text);
    rulers.top_degrees = longitude_ruler(camera, any_layers, degree_text);
    rulers.left_distance = distance_ruler(rulers.scale, RulerEdge::Left,
                                          camera.height(), distance_text);
    rulers.left_degrees = latitude_ruler(camera, any_layers, degree_text);
    return rulers;
}

RulerLayout ruler_layout(double width, double height) {
    const double outer = kDistanceRulerStyle.thickness;
    const double inner = kDegreeRulerStyle.thickness;
    const double both = outer + inner;
    const double map_width = std::max(0.0, width - both);
    const double map_height = std::max(0.0, height - both);
    RulerLayout layout;
    layout.top_distance = {both, 0.0, map_width, outer};
    layout.top_degrees = {both, outer, map_width, inner};
    layout.left_distance = {0.0, both, outer, map_height};
    layout.left_degrees = {outer, both, inner, map_height};
    layout.corner = {0.0, 0.0, both, both};
    layout.map = {both, both, map_width, map_height};
    return layout;
}

}  // namespace geolabeller::view
