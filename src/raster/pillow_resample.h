#pragma once

// Pillow's Image.resize for RGB pictures, byte for byte: the resampling the
// Python app does with Pillow (13.0.0), ported from its libImaging/
// Resample.c and the checks of _imaging.c's resize, in Pillow's own order
// of operations. Two filters: BOX (each output pixel the mean of the input
// pixels its box covers) and BICUBIC (a = -0.5), worked in Pillow's fixed
// point (22 bits after the point), a pass across and a pass down, each
// rounded to bytes.
//
// No GDAL here; it is in raster because the pictures it works on are.

#include <optional>

#include "raster/snippet_read.h"

namespace geolabeller::raster {

enum class ResampleFilter { Box, Bicubic };

// The region of the picture to scale, in its pixels, fractions allowed:
// Pillow's ``box`` (x0, y0, x1, y1).
struct ResampleBox {
    double x0 = 0.0;
    double y0 = 0.0;
    double x1 = 0.0;
    double y1 = 0.0;
};

// Image.resize((width, height), filter, box=box) of ``picture``; the whole
// picture when ``box`` is absent. The box's numbers are taken to single
// precision, as Pillow takes them. std::invalid_argument, in Pillow's
// words, for a size below 1 or a box that is empty or leaves the picture.
RgbImage pillow_resize(const RgbImage& picture, int width, int height,
                       ResampleFilter filter,
                       const std::optional<ResampleBox>& box = std::nullopt);

}  // namespace geolabeller::raster
