#pragma once

// The square of ground Find Objects looks at: its side in metres on the
// ground, and in pixels as the network is given it. The C++ counterpart of
// the Python app's app/detection/snippet.py (its reading half is
// raster/resampled.h).
//
// Ryan, 2026-12-09: the square is cut from the GeoTIFF's original pixels
// and resampled to the snippet size, so images of different resolutions
// show the network an object of a given size on the ground at one size.
// Each image is resampled by one factor (scale_of), not each snippet on its
// own.

#include <optional>
#include <stdexcept>

#include "core/project.h"

namespace geolabeller {

// Along the rows (x) and down the columns (y).
struct PerAxis {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const PerAxis&) const = default;
};

struct SnippetSpec {
    double metres = 0.0;    // the square's side on the ground
    int pixels = 0;         // the snippet's side as the network is given it

    // std::invalid_argument, with the Python app's words, unless both are
    // above zero (a NaN is not).
    SnippetSpec(double metres, int pixels);
    bool operator==(const SnippetSpec&) const = default;
};

// The image's geodesic width and height in metres, as the project file's
// derived geodesic_width_m and geodesic_height_m fields hold them (rounded
// to the millimetre): top left to top right, and top left to bottom left.
// nullopt without georeferencing.
std::optional<PerAxis> geodesic_extent(const ImageEntry& image);
PerAxis geodesic_extent(const ImageEntry::Corners& corners);

// Ground metres across one pixel of ``image``, along its rows and down its
// columns: the geodesic width and height over the original width and
// height. nullopt without a size or georeferencing, or when either extent
// is zero.
std::optional<PerAxis> metres_per_pixel(const ImageEntry& image);

// Resampled pixels for one original pixel, across and down.
std::optional<PerAxis> scale_of(const ImageEntry& image,
                                const SnippetSpec& spec);

// The whole resampled image's size: each side int(round(side * scale)),
// a half going to the even number as Python rounds, and at least 1.
// std::invalid_argument for a NaN, std::overflow_error for an infinity or
// a side past what an int holds.
struct ResampledSize {
    int width = 0;
    int height = 0;
    bool operator==(const ResampledSize&) const = default;
};
ResampledSize resampled_size(int width, int height, const PerAxis& scale);

}  // namespace geolabeller
