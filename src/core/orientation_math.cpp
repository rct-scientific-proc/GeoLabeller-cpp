#include "core/orientation_math.h"

#include <cmath>
#include <numbers>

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
    const LatLon ahead =
        geodesic_direct(place->lat, place->lon, *heading_deg, 10.0);
    const auto from = image.latlon_to_pixel(place->lat, place->lon);
    const auto to = image.latlon_to_pixel(ahead.lat, ahead.lon);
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
