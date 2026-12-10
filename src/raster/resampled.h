#pragma once

// One image, resampled by one factor, read a rectangle at a time: the
// reading half of the Python app's app/detection/snippet.py (Resampled).
// The square of ground itself is core/snippet_spec.h.
//
// The resampled image is never made whole - a 20,000 px image enlarged
// would be gigabytes. A rectangle of it is read from the original pixels
// under it (with a margin for the filter), drawn the way the group's
// Display Settings draw them (as Model Review's chips are), and resampled
// with Pillow's filters as the Python app resamples it: a pass across and
// then a pass down, each averaged (BOX) along an axis that shrinks and
// BICUBIC along one that enlarges. BOX takes the original pixels whose
// centres fall in a resampled pixel, so a centre exactly on the line
// between two goes to either by rounding: there, and only there, a
// rectangle can differ from the whole image by one original row or column.
// Past the image's edge it is the whole image mirrored, as numpy's
// "symmetric" padding of it would be: the edge pixel twice, then the image
// backwards, and so on (the Python app's since 2026-12-09; before, a
// rectangle wholly outside was one pixel spread over it, and one mostly
// outside mirrored only the part it read).

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "core/resampled_picture.h"
#include "core/snippet_spec.h"
#include "raster/snippet_read.h"
#include "raster/source.h"

namespace geolabeller::raster {

// Original pixels read round a rectangle, for the filter (RESAMPLE_MARGIN).
inline constexpr int kResampleMargin = 3;

class Resampled {
public:
    // Opens the file once for every read; std::runtime_error, saying why,
    // when it cannot be opened. ``display`` is the group's Display
    // Settings, snapshotted by the caller. Used on the thread that made it,
    // as a Source is.
    Resampled(const std::string& path, const PerAxis& scale,
              const DisplaySettings& display);
    ~Resampled();
    Resampled(const Resampled&) = delete;
    Resampled& operator=(const Resampled&) = delete;

    const std::string& path() const { return path_; }
    const PerAxis& scale() const { return scale_; }
    const DisplaySettings& display() const { return display_; }
    int width() const { return width_; }            // original
    int height() const { return height_; }
    int out_width() const { return out_width_; }    // resampled
    int out_height() const { return out_height_; }
    // The exact factors from original pixels to resampled ones: the
    // rounded size over the original size.
    double fx() const { return fx_; }
    double fy() const { return fy_; }

    // A place in original pixels, in resampled ones.
    PerAxis to_resampled(double x, double y) const {
        return {x * fx_, y * fy_};
    }

    // w x h original pixels at (x0, y0), drawn the group's way; black
    // where there is no data, or when the file fails the read.
    RgbImage original(int x0, int y0, int w, int h);

    // ow x oh pixels of the resampled image at (ox0, oy0), as cut from the
    // whole one. Beyond the image's edge, the whole image mirrored (above).
    // std::invalid_argument for a negative size.
    RgbImage read(int ox0, int oy0, int ow, int oh);

    // size x size squares of the resampled image centred at (xs[i], ys[i])
    // in ORIGINAL pixels, in the places' order (read in row order). The
    // square's left is round(x * fx - size / 2), a half to the even pixel;
    // its top likewise. std::invalid_argument when xs and ys differ in
    // length.
    std::vector<RgbImage> chips(const std::vector<double>& xs,
                                const std::vector<double>& ys, int size);

private:
    // read() of a rectangle inside the image (w, h above nought).
    RgbImage inside(int cx0, int cy0, int w, int h);

    std::string path_;
    PerAxis scale_;
    DisplaySettings display_;
    std::unique_ptr<Source> source_;
    int width_ = 0;
    int height_ = 0;
    int out_width_ = 0;
    int out_height_ = 0;
    double fx_ = 1.0;
    double fy_ = 1.0;
};

// A Resampled as the describing and the scan read one (learn/places.h,
// learn/scan.h take a core ResampledPicture: learn cannot call raster).
// The sizes and factors are the Resampled's own, and a read is its read's
// bytes. It reads through ``resampled``, which must outlive it, on the
// thread that made that.
class ResampledReader : public ResampledPicture {
public:
    explicit ResampledReader(Resampled& resampled) : resampled_(resampled) {}

    int out_width() const override { return resampled_.out_width(); }
    int out_height() const override { return resampled_.out_height(); }
    double fx() const override { return resampled_.fx(); }
    double fy() const override { return resampled_.fy(); }

    // height rows of width pixels, red, green, blue: Resampled::read.
    std::vector<std::uint8_t> read(int x0, int y0, int width,
                                   int height) override;

private:
    Resampled& resampled_;
};

}  // namespace geolabeller::raster
