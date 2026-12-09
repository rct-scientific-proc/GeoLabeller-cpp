#pragma once

// What Find Objects reads an image through: the image resampled so that
// the square of ground is the snippet's size in pixels (the Python app's
// snippet.Resampled), read a rectangle at a time. raster::Resampled is it
// in the app, pictures held in memory in the tests; the describing and
// scanning (learn/) only see this interface, as the learner sees
// ChipSource.

#include <cstdint>
#include <vector>

namespace geolabeller {

class ResampledPicture {
public:
    virtual ~ResampledPicture() = default;

    // The whole resampled image's size.
    virtual int out_width() const = 0;
    virtual int out_height() const = 0;
    // Resampled pixels for one original pixel, across and down: the
    // resampled size over the original size.
    virtual double fx() const = 0;
    virtual double fy() const = 0;

    // ``height`` rows of ``width`` pixels, red, green, blue, of the
    // rectangle of the resampled image at (x0, y0), as cut from the whole
    // one; past the image's edge the picture mirrored (numpy's
    // "symmetric"). Black where the file holds no data or cannot be read.
    virtual std::vector<std::uint8_t> read(int x0, int y0, int width,
                                           int height) = 0;
};

}  // namespace geolabeller
