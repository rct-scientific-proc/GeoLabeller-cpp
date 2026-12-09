#pragma once

// Test pictures the oracles make too (tests/oracle/make_trunk_fixtures.py,
// picture()), in integer arithmetic only so both make the same bytes; and
// a ResampledPicture held in memory, read as the oracles' MemoryPicture
// reads (make_places_fixtures.py).

#include <algorithm>
#include <cstdint>
#include <vector>

#include "core/resampled_picture.h"

namespace geolabeller::testing {

// make_trunk_fixtures.picture: a ramp that wraps (sharp edges), hashed
// noise and a few bright discs; rows top to bottom, red, green, blue.
inline std::vector<std::uint8_t> test_picture(int width, int height, int seed) {
    const std::uint64_t s = static_cast<std::uint64_t>(seed);
    const std::uint64_t mask = 0xFFFFFFFFull;
    std::vector<std::uint8_t> out(static_cast<size_t>(width) * height * 3);
    for (std::uint64_t y = 0; y < static_cast<std::uint64_t>(height); ++y) {
        for (std::uint64_t x = 0; x < static_cast<std::uint64_t>(width); ++x) {
            for (std::uint64_t c = 0; c < 3; ++c) {
                const std::uint64_t ramp =
                    (x * (3 + s) + y * (5 + 2 * s) + c * 60) % 256;
                const std::uint64_t h = ((x * 73856093ull) & mask) ^
                                        ((y * 19349663ull) & mask) ^
                                        ((c * 83492791ull) & mask) ^
                                        ((s * 2654435761ull) & mask);
                std::uint64_t value = ramp / 2 + ((h >> 13) & 63);
                for (int k = 0; k < 3; ++k) {
                    const std::int64_t cx =
                        (seed * 37 + k * 53) % std::max(1, width);
                    const std::int64_t cy =
                        (seed * 29 + k * 41) % std::max(1, height);
                    const std::int64_t r = 3 + 2 * k;
                    const std::int64_t dx = static_cast<std::int64_t>(x) - cx;
                    const std::int64_t dy = static_cast<std::int64_t>(y) - cy;
                    if (dx * dx + dy * dy < r * r) {
                        value = static_cast<std::uint64_t>(230 - 30 * k);
                    }
                }
                out[(y * width + x) * 3 + c] = static_cast<std::uint8_t>(
                    std::min<std::uint64_t>(value, 255));
            }
        }
    }
    return out;
}

// numpy's "symmetric" padding, again and again past the edge, either way.
inline int mirrored_index(int i, int n) {
    const int period = 2 * n;
    int j = i % period;
    if (j < 0) j += period;
    return j < n ? j : period - 1 - j;
}

// A resampled picture held whole: a read is cut from it, mirrored past
// its edges.
class MemoryPicture : public ResampledPicture {
public:
    MemoryPicture(std::vector<std::uint8_t> rgb, int width, int height,
                  double fx = 1.0, double fy = 1.0)
        : rgb_(std::move(rgb)), width_(width), height_(height), fx_(fx),
          fy_(fy) {}

    int out_width() const override { return width_; }
    int out_height() const override { return height_; }
    double fx() const override { return fx_; }
    double fy() const override { return fy_; }

    std::vector<std::uint8_t> read(int x0, int y0, int width,
                                   int height) override {
        ++reads;
        std::vector<std::uint8_t> out(static_cast<size_t>(width) * height * 3);
        for (int y = 0; y < height; ++y) {
            const int sy = mirrored_index(y0 + y, height_);
            for (int x = 0; x < width; ++x) {
                const int sx = mirrored_index(x0 + x, width_);
                const std::uint8_t* from =
                    rgb_.data() + (static_cast<size_t>(sy) * width_ + sx) * 3;
                std::uint8_t* to =
                    out.data() + (static_cast<size_t>(y) * width + x) * 3;
                to[0] = from[0];
                to[1] = from[1];
                to[2] = from[2];
            }
        }
        return out;
    }

    int reads = 0;

private:
    std::vector<std::uint8_t> rgb_;
    int width_;
    int height_;
    double fx_;
    double fy_;
};

}  // namespace geolabeller::testing
