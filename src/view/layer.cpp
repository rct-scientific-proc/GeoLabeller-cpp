#include "view/layer.h"

#include <cmath>
#include <vector>

namespace geolabeller::view {

namespace {

constexpr int kEdgeSamples = 16;    // steps along each side of the image

// The CRS coordinates of a stored pixel.
void forward(const std::array<double, 6>& t, double px, double py, double& x,
             double& y) {
    x = t[0] * px + t[1] * py + t[2];
    y = t[3] * px + t[4] * py + t[5];
}

// The stored pixel of CRS coordinates. False for a transform that has no
// inverse.
bool backward(const std::array<double, 6>& t, double x, double y, double& px,
              double& py) {
    const double det = t[0] * t[4] - t[1] * t[3];
    if (det == 0.0 || !std::isfinite(det)) return false;
    const double dx = x - t[2];
    const double dy = y - t[5];
    px = (t[4] * dx - t[1] * dy) / det;
    py = (-t[3] * dx + t[0] * dy) / det;
    return std::isfinite(px) && std::isfinite(py);
}

// The points round the border of the rectangle (left, top)-(right, bottom)
// in stored pixels, in order, the first not repeated at the end.
std::vector<Point> border(double left, double top, double right,
                          double bottom, int steps) {
    std::vector<Point> points;
    points.reserve(static_cast<size_t>(steps) * 4);
    for (int i = 0; i < steps; ++i) {
        const double t = static_cast<double>(i) / steps;
        points.push_back({left + (right - left) * t, top});
    }
    for (int i = 0; i < steps; ++i) {
        const double t = static_cast<double>(i) / steps;
        points.push_back({right, top + (bottom - top) * t});
    }
    for (int i = 0; i < steps; ++i) {
        const double t = static_cast<double>(i) / steps;
        points.push_back({right - (right - left) * t, bottom});
    }
    for (int i = 0; i < steps; ++i) {
        const double t = static_cast<double>(i) / steps;
        points.push_back({left, bottom - (bottom - top) * t});
    }
    return points;
}

// A stored pixel on the map, before any unwrapping past the east edge.
std::optional<Point> mercator_of(const Layer& layer, double px, double py) {
    if (!layer.affine) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(layer.crs);
    if (transformer == nullptr) return std::nullopt;
    double x = 0.0, y = 0.0, lon = 0.0, lat = 0.0;
    forward(*layer.affine, px, py, x, y);
    if (!transformer->to_wgs84(x, y, lon, lat)) return std::nullopt;
    if (!std::isfinite(lon) || !std::isfinite(lat)) return std::nullopt;
    Point place;
    lonlat_to_mercator(lon, lat, place.x, place.y);
    if (!std::isfinite(place.x) || !std::isfinite(place.y)) return std::nullopt;
    return place;
}

}  // namespace

std::optional<Point> Layer::to_world(double px, double py) const {
    if (!geo()) {
        return Point{bounds.west + px * kPixelZoneScale,
                     bounds.north - py * kPixelZoneScale};
    }
    auto place = mercator_of(*this, px, py);
    if (place) place->x = x_on(place->x);
    return place;
}

std::optional<Point> Layer::to_pixel(double wx, double wy) const {
    if (!geo()) {
        return Point{(wx - bounds.west) / kPixelZoneScale,
                     (bounds.north - wy) / kPixelZoneScale};
    }
    if (!affine) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(crs);
    if (transformer == nullptr) return std::nullopt;
    const auto pixel_of = [&](double x) -> std::optional<Point> {
        double lon = 0.0, lat = 0.0, cx = 0.0, cy = 0.0;
        mercator_to_lonlat(x, wy, lon, lat);
        if (!transformer->from_wgs84(lon, lat, cx, cy)) return std::nullopt;
        Point pixel;
        if (!backward(*affine, cx, cy, pixel.x, pixel.y)) return std::nullopt;
        return pixel;
    };
    const auto as_drawn = pixel_of(wx);
    if (!wraps || wx <= kWorldEdge) return as_drawn;
    if (as_drawn && holds_pixel(as_drawn->x, as_drawn->y)) return as_drawn;
    // Past the east edge: the far side of 180 degrees. A file whose own
    // longitudes run past 180 has the place as drawn; any other has it a
    // world to the west.
    const auto turned = pixel_of(wx - kWorldWidth);
    if (turned && (!as_drawn || holds_pixel(turned->x, turned->y))) {
        return turned;
    }
    if (as_drawn && turned) {
        const double cx = width / 2.0;
        const double cy = height / 2.0;
        return std::hypot(turned->x - cx, turned->y - cy) <
                       std::hypot(as_drawn->x - cx, as_drawn->y - cy)
                   ? turned
                   : as_drawn;
    }
    return as_drawn ? as_drawn : turned;
}

std::optional<LatLon> Layer::pixel_to_latlon(double px, double py) const {
    if (!affine || crs.empty()) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(crs);
    if (transformer == nullptr) return std::nullopt;
    double x = 0.0, y = 0.0;
    forward(*affine, px, py, x, y);
    LatLon place;
    if (!transformer->to_wgs84(x, y, place.lon, place.lat)) return std::nullopt;
    if (!std::isfinite(place.lon) || !std::isfinite(place.lat)) {
        return std::nullopt;
    }
    if (place.lon < -180.0 || place.lon > 180.0) {
        // A geographic file written past 180 degrees says 180.01: the same
        // meridian within -180..180, as a click on the map gives and as
        // the image's record says it (ImageEntry::pixel_to_latlon).
        place.lon =
            std::fmod(std::fmod(place.lon + 180.0, 360.0) + 360.0, 360.0) -
            180.0;
    }
    return place;
}

std::optional<std::array<double, 2>> Layer::latlon_to_pixel(double lat,
                                                            double lon) const {
    if (!affine || crs.empty()) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(crs);
    if (transformer == nullptr) return std::nullopt;
    double x = 0.0, y = 0.0, px = 0.0, py = 0.0;
    if (!transformer->from_wgs84(lon, lat, x, y)) return std::nullopt;
    // A geographic file written past 180 degrees has the place a whole
    // turn away from the longitude a label stores.
    x = own_x(x, *affine, width, height, transformer->turn());
    if (!backward(*affine, x, y, px, py)) return std::nullopt;
    return std::array<double, 2>{px, py};
}

double Layer::native_resolution() const {
    if (width <= 0 || height <= 0) return 0.0;
    if (!geo()) return kPixelZoneScale;
    const double cx = width / 2.0;
    const double cy = height / 2.0;
    const auto here = to_world(cx, cy);
    const auto across = to_world(cx + 1.0, cy);
    const auto down = to_world(cx, cy + 1.0);
    if (here && across && down) {
        const double area =
            std::fabs((across->x - here->x) * (down->y - here->y) -
                      (across->y - here->y) * (down->x - here->x));
        if (area > 0.0 && std::isfinite(area)) return std::sqrt(area);
    }
    return bounds.width() > 0.0 ? bounds.width() / width : 0.0;
}

Rect Layer::frame_bounds() const {
    if (!data_fraction) return bounds;
    const Fraction& f = *data_fraction;
    if (!geo()) {
        const double w = bounds.width();
        const double h = bounds.height();
        return {bounds.west + f.left * w, bounds.north - f.bottom * h,
                bounds.west + f.right * w, bounds.north - f.top * h};
    }
    // On the map the data's rectangle may lie turned: framed by the box
    // round it.
    bool any = false;
    Rect box;
    for (const Point& pixel : border(f.left * width, f.top * height,
                                     f.right * width, f.bottom * height, 8)) {
        const auto place = to_world(pixel.x, pixel.y);
        if (!place) continue;
        const Rect here{place->x, place->y, place->x, place->y};
        box = any ? box.united(here) : here;
        any = true;
    }
    return any && !box.empty() ? box : bounds;
}

void take_header(Layer& layer, const FileHeader& header) {
    layer.width = header.width;
    layer.height = header.height;
    layer.affine = header.affine;
    layer.crs = header.crs;
}

bool place_on_map(Layer& layer) {
    layer.placeable = false;
    layer.wraps = false;
    layer.ground = Rect{};
    if (!layer.affine || layer.crs.empty() || layer.width <= 0 ||
        layer.height <= 0) {
        return false;
    }
    const std::array<double, 6>& t = *layer.affine;
    const double det = t[0] * t[4] - t[1] * t[3];
    if (det == 0.0 || !std::isfinite(det)) return false;
    if (CrsTransformer::get(layer.crs) == nullptr) return false;

    // The corners and the middle must have a place; the rest of the
    // border only widens the box.
    const double w = layer.width;
    const double h = layer.height;
    for (const Point& pixel : {Point{0, 0}, Point{w, 0}, Point{w, h},
                               Point{0, h}, Point{w / 2, h / 2}}) {
        if (!mercator_of(layer, pixel.x, pixel.y)) return false;
    }
    std::vector<Point> places;
    for (const Point& pixel : border(0, 0, w, h, kEdgeSamples)) {
        if (const auto place = mercator_of(layer, pixel.x, pixel.y)) {
            places.push_back(*place);
        }
    }
    if (places.size() < 4) return false;
    // Across 180 degrees the border jumps from one edge of the map to
    // the other between two neighbouring points. (An image of the whole
    // world is as wide, and jumps nowhere.)
    for (size_t i = 0; i < places.size(); ++i) {
        const Point& a = places[i];
        const Point& b = places[(i + 1) % places.size()];
        if (std::fabs(a.x - b.x) > kWorldEdge) {
            layer.wraps = true;
            break;
        }
    }
    bool any = false;
    Rect box;
    for (Point place : places) {
        if (layer.wraps && place.x < 0.0) place.x += kWorldWidth;
        const Rect here{place.x, place.y, place.x, place.y};
        box = any ? box.united(here) : here;
        any = true;
    }
    if (box.empty()) return false;
    // A file whose own longitudes run past 180 is drawn past the east
    // edge with no jump at all: across 180 degrees just the same.
    if (box.east > kWorldEdge + 1.0) layer.wraps = true;
    layer.ground = box;
    layer.placeable = true;
    return true;
}

}  // namespace geolabeller::view
