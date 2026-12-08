#include "core/orientation_math.h"

#include <cmath>
#include <numbers>

#include "core/hypot.h"

namespace geolabeller {

namespace {

// Python's a % b on floats: the result takes the sign of b.
double python_mod(double a, double b) {
    double remainder = std::fmod(a, b);
    if (remainder != 0.0) {
        if ((b < 0.0) != (remainder < 0.0)) remainder += b;
    } else {
        remainder = std::copysign(0.0, b);
    }
    return remainder;
}

// The geodesic between the ground places of two pixels; nullopt where the
// image cannot place them.
std::optional<GeodesicLine> line_on_ground(double col_start, double row_start,
                                           double col_end, double row_end,
                                           const ImageEntry& image) {
    if (!image.affine || image.crs_key().empty()) return std::nullopt;
    if (col_start == col_end && row_start == row_end) return std::nullopt;
    const auto start = image.pixel_to_latlon(col_start, row_start);
    const auto end = image.pixel_to_latlon(col_end, row_end);
    if (!start || !end) return std::nullopt;
    return geodesic_inverse(start->lat, start->lon, end->lat, end->lon);
}

}  // namespace

bool crs_has_ground(const CrsKey& crs) {
    return CrsTransformer::get(crs) != nullptr;
}

std::optional<double> principal_angle_rad(double col_start, double row_start,
                                          double col_end, double row_end) {
    const double dcol = col_end - col_start;
    const double drow = row_end - row_start;
    if (dcol == 0.0 && drow == 0.0) return std::nullopt;
    double angle = std::atan2(-drow, dcol);
    // atan2(-0.0, negative) is -pi; the range is (-pi, pi].
    if (angle <= -std::numbers::pi) angle = std::numbers::pi;
    return angle;
}

std::optional<double> pixel_angle_from_heading(
    std::optional<double> heading_deg, std::optional<LatLon> place,
    const ImageEntry& image) {
    if (!heading_deg || !place) return std::nullopt;
    if (!image.affine || image.crs_key().empty()) return std::nullopt;
    LatLon start = *place;
    LatLon end = geodesic_direct(place->lat, place->lon, *heading_deg, 10.0);
    // A walk across the 180 degree meridian ends on the far side of the
    // world wherever the CRS's x wraps there: the walk gives -179.99...,
    // which a CRS in degrees keeps as it is and Web Mercator puts at
    // -20,037,5xx m, and the angle came out half a turn out. The same walk
    // backwards cannot cross the meridian as well, so when the step
    // forward is out of all proportion to the step back, the step back is
    // the one to go by; anywhere else the step forward is kept. Decided
    // on the CRS's own x and y as the Python app has them (2.11.7), not on
    // latlon_to_pixel's, which takes a file written past 180 degrees back
    // to its own side.
    const LatLon behind =
        geodesic_direct(place->lat, place->lon, *heading_deg + 180.0, 10.0);
    if (const CrsTransformer* crs = CrsTransformer::get(image.crs_key())) {
        double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
        if (crs->from_wgs84(place->lon, place->lat, x1, y1) &&
            crs->from_wgs84(behind.lon, behind.lat, x0, y0)) {
            const double back = python_hypot(x1 - x0, y1 - y0);
            // An end that cannot be placed is as far as can be (Python
            // gets inf there).
            const bool ahead_placed = crs->from_wgs84(end.lon, end.lat, x2, y2);
            if (back > 0.0 &&
                !(ahead_placed &&
                  python_hypot(x2 - x1, y2 - y1) <= 100.0 * back)) {
                end = start;
                start = behind;
            }
        }
    }
    const auto from = image.latlon_to_pixel(start.lat, start.lon);
    const auto to = image.latlon_to_pixel(end.lat, end.lon);
    if (!from || !to) return std::nullopt;
    return principal_angle_rad((*from)[0], (*from)[1], (*to)[0], (*to)[1]);
}

std::optional<double> true_heading_deg(double col_start, double row_start,
                                       double col_end, double row_end,
                                       const ImageEntry& image) {
    const auto line =
        line_on_ground(col_start, row_start, col_end, row_end, image);
    // A vector under a pixel can fall on one ground point.
    if (!line || line->distance_m == 0.0) return std::nullopt;
    return python_mod(line->azimuth_deg, 360.0);
}

std::optional<double> ground_length_m(double col_start, double row_start,
                                      double col_end, double row_end,
                                      const ImageEntry& image) {
    const auto line =
        line_on_ground(col_start, row_start, col_end, row_end, image);
    if (!line) return std::nullopt;
    const double distance = std::abs(line->distance_m);
    if (!(distance > 0.0)) return std::nullopt;
    return distance;
}

}  // namespace geolabeller
