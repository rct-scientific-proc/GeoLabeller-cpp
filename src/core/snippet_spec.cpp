#include "core/snippet_spec.h"

#include <climits>
#include <cmath>
#include <cstdint>

#include "core/chip_source.h"
#include "core/geo.h"
#include "core/numbers.h"

namespace geolabeller {

namespace {

// int(round(value)) for one side, then max(1, ...), with Python's errors.
int resampled_side(int side, double scale) {
    const double value = side * scale;
    if (std::isnan(value)) {
        throw std::invalid_argument("cannot convert float NaN to integer");
    }
    if (std::isinf(value)) {
        throw std::overflow_error(
            "cannot convert float infinity to integer");
    }
    const std::int64_t rounded = python_round_int(value);
    if (rounded > INT_MAX) {
        throw std::overflow_error("a resampled image too large to read");
    }
    return rounded < 1 ? 1 : static_cast<int>(rounded);
}

}  // namespace

SnippetSpec::SnippetSpec(double metres, int pixels)
    : metres(metres), pixels(pixels) {
    if (!(metres > 0) || !(pixels > 0)) {
        throw std::invalid_argument(
            "a snippet needs a positive size in metres and in pixels");
    }
}

PerAxis geodesic_extent(const ImageEntry::Corners& corners) {
    return PerAxis{
        round_decimal(geodesic_distance(
                          corners.top_left.lat, corners.top_left.lon,
                          corners.top_right.lat, corners.top_right.lon),
                      3),
        round_decimal(geodesic_distance(
                          corners.top_left.lat, corners.top_left.lon,
                          corners.bottom_left.lat, corners.bottom_left.lon),
                      3)};
}

std::optional<PerAxis> geodesic_extent(const ImageEntry& image) {
    const auto corners = image.corners();
    if (!corners) return std::nullopt;
    return geodesic_extent(*corners);
}

std::optional<PerAxis> metres_per_pixel(const ImageEntry& image) {
    if (image.original_width == 0 || image.original_height == 0) {
        return std::nullopt;
    }
    const auto extent = geodesic_extent(image);
    // Python's "not width": zero is no extent (a NaN would pass).
    if (!extent || extent->x == 0.0 || extent->y == 0.0) return std::nullopt;
    return PerAxis{extent->x / image.original_width,
                   extent->y / image.original_height};
}

std::optional<PerAxis> scale_of(const ImageEntry& image,
                                const SnippetSpec& spec) {
    const auto per_pixel = metres_per_pixel(image);
    if (!per_pixel) return std::nullopt;
    // spec.pixels * per_pixel / spec.metres, in Python's order.
    return PerAxis{spec.pixels * per_pixel->x / spec.metres,
                   spec.pixels * per_pixel->y / spec.metres};
}

ResampledSize resampled_size(int width, int height, const PerAxis& scale) {
    return {resampled_side(width, scale.x), resampled_side(height, scale.y)};
}

}  // namespace geolabeller
