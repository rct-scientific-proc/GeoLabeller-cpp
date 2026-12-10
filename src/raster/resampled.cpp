#include "raster/resampled.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <numeric>
#include <stdexcept>

#include "core/chip_source.h"
#include "raster/pillow_resample.h"
#include "raster/stretch.h"

namespace geolabeller::raster {

namespace {

// Where position ``i`` of an axis ``n`` long reads from when the axis is
// mirrored without end past both edges, the edge pixel repeated: numpy's
// pad(mode="symmetric") of the whole axis (the Python app's _mirrored).
int symmetric(std::int64_t i, int n) {
    const std::int64_t period = 2 * static_cast<std::int64_t>(n);
    std::int64_t m = i % period;
    if (m < 0) m += period;
    return static_cast<int>(m < n ? m : period - 1 - m);
}

// The part ``width`` x ``height`` at (x0, y0) of ``picture``.
RgbImage cut(const RgbImage& picture, int x0, int y0, int width, int height) {
    RgbImage out;
    out.width = width;
    out.height = height;
    out.rgb.resize(static_cast<size_t>(width) * height * 3);
    for (int y = 0; y < height; ++y) {
        std::memcpy(out.rgb.data() + static_cast<size_t>(y) * width * 3,
                    picture.at(x0, y0 + y), static_cast<size_t>(width) * 3);
    }
    return out;
}

}  // namespace

Resampled::Resampled(const std::string& path, const PerAxis& scale,
                     const DisplaySettings& display)
    : path_(path), scale_(scale), display_(display) {
    std::string error;
    source_ = Source::open(path_, &error);
    if (!source_) {
        throw std::runtime_error(error.empty() ? "cannot open " + path_
                                               : error);
    }
    // The file's stretch, worked out once (every read draws through it).
    cached_band_scaling(*source_, display_.stretch);
    width_ = source_->width();
    height_ = source_->height();
    const ResampledSize size = resampled_size(width_, height_, scale_);
    out_width_ = size.width;
    out_height_ = size.height;
    fx_ = static_cast<double>(out_width_) / width_;
    fy_ = static_cast<double>(out_height_) / height_;
}

Resampled::~Resampled() = default;

RgbImage Resampled::original(int x0, int y0, int w, int h) {
    RgbImage out;
    out.width = std::max(w, 0);
    out.height = std::max(h, 0);
    out.rgb.assign(static_cast<size_t>(out.width) * out.height * 3, 0);
    if (out.rgb.empty()) return out;
    RgbImage rgb;
    ReadResult result = ReadResult::Failed;
    try {
        result = read_display_window(*source_, Window{x0, y0, w, h}, display_,
                                     rgb);
    } catch (const std::exception&) {
        // A bad block reads as nothing.
        result = ReadResult::Failed;
    }
    if (result != ReadResult::Drawn) return out;
    if (rgb.width == w && rgb.height == h) return rgb;
    // A short read: what there is, at the top left.
    const int ww = std::min(w, rgb.width);
    const int hh = std::min(h, rgb.height);
    for (int y = 0; y < hh; ++y) {
        std::memcpy(out.rgb.data() + static_cast<size_t>(y) * w * 3,
                    rgb.at(0, y), static_cast<size_t>(ww) * 3);
    }
    return out;
}

RgbImage Resampled::read(int ox0, int oy0, int ow, int oh) {
    if (ow < 0 || oh < 0) {
        throw std::invalid_argument("a rectangle cannot have a negative size");
    }
    if (ow == 0 || oh == 0) {
        RgbImage none;
        none.width = ow;
        none.height = oh;
        return none;
    }
    if (ox0 >= 0 && oy0 >= 0 &&
        static_cast<std::int64_t>(ox0) + ow <= out_width_ &&
        static_cast<std::int64_t>(oy0) + oh <= out_height_) {
        return inside(ox0, oy0, ow, oh);
    }
    // The whole image mirrored: each column and row of the rectangle is one
    // of the image's; the part they span is read once, then gathered.
    std::vector<int> columns(static_cast<size_t>(ow));
    for (int x = 0; x < ow; ++x) {
        columns[static_cast<size_t>(x)] =
            symmetric(static_cast<std::int64_t>(ox0) + x, out_width_);
    }
    std::vector<int> rows(static_cast<size_t>(oh));
    for (int y = 0; y < oh; ++y) {
        rows[static_cast<size_t>(y)] =
            symmetric(static_cast<std::int64_t>(oy0) + y, out_height_);
    }
    const auto [left, right] = std::minmax_element(columns.begin(), columns.end());
    const auto [top, bottom] = std::minmax_element(rows.begin(), rows.end());
    const int x0 = *left;
    const int y0 = *top;
    const RgbImage part = inside(x0, y0, *right + 1 - x0, *bottom + 1 - y0);
    RgbImage out;
    out.width = ow;
    out.height = oh;
    out.rgb.resize(static_cast<size_t>(ow) * oh * 3);
    for (int y = 0; y < oh; ++y) {
        const int row = rows[static_cast<size_t>(y)] - y0;
        std::uint8_t* line = out.rgb.data() + static_cast<size_t>(y) * ow * 3;
        for (int x = 0; x < ow; ++x) {
            std::memcpy(line + static_cast<size_t>(x) * 3,
                        part.at(columns[static_cast<size_t>(x)] - x0, row), 3);
        }
    }
    return out;
}

RgbImage Resampled::inside(int cx0, int cy0, int w, int h) {
    const int cx1 = cx0 + w;
    const int cy1 = cy0 + h;
    // The original pixels under it, with a margin for the filter.
    const double bx0 = cx0 / fx_;
    const double bx1 = cx1 / fx_;
    const double by0 = cy0 / fy_;
    const double by1 = cy1 / fy_;
    const int rx0 =
        std::max(0, static_cast<int>(std::floor(bx0)) - kResampleMargin);
    const int ry0 =
        std::max(0, static_cast<int>(std::floor(by0)) - kResampleMargin);
    const int rx1 =
        std::min(width_, static_cast<int>(std::ceil(bx1)) + kResampleMargin);
    const int ry1 =
        std::min(height_, static_cast<int>(std::ceil(by1)) + kResampleMargin);
    const RgbImage crop = original(rx0, ry0, rx1 - rx0, ry1 - ry0);
    const int size_w = cx1 - cx0;
    const int size_h = cy1 - cy0;
    RgbImage part;
    if (out_width_ == width_ && out_height_ == height_) {
        part = cut(crop, cx0 - rx0, cy0 - ry0, size_w, size_h);
    } else {
        // A pass across, then one down, as two calls: Pillow's one call
        // with a box comes out otherwise for some shapes. Each pass has its
        // own filter: averaged (BOX) along an axis that shrinks, BICUBIC
        // along one that enlarges (or stays).
        const auto filter = [](double factor) {
            return factor < 1.0 ? ResampleFilter::Box : ResampleFilter::Bicubic;
        };
        const int rows = crop.height;
        const RgbImage across = pillow_resize(
            crop, size_w, rows, filter(fx_),
            ResampleBox{bx0 - rx0, 0.0, bx1 - rx0, static_cast<double>(rows)});
        part = pillow_resize(across, size_w, size_h, filter(fy_),
                             ResampleBox{0.0, by0 - ry0,
                                         static_cast<double>(size_w),
                                         by1 - ry0});
    }
    return part;
}

std::vector<RgbImage> Resampled::chips(const std::vector<double>& xs,
                                       const std::vector<double>& ys,
                                       int size) {
    if (xs.size() != ys.size()) {
        throw std::invalid_argument("chips need as many ys as xs");
    }
    const size_t n = xs.size();
    std::vector<double> rx(n);
    std::vector<double> ry(n);
    for (size_t i = 0; i < n; ++i) {
        rx[i] = xs[i] * fx_;
        ry[i] = ys[i] * fy_;
    }
    // Read in row order.
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (ry[a] != ry[b]) return ry[a] < ry[b];
        return rx[a] < rx[b];
    });
    std::vector<RgbImage> out(n);
    for (const size_t i : order) {
        const int left = static_cast<int>(python_round_int(rx[i] - size / 2.0));
        const int top = static_cast<int>(python_round_int(ry[i] - size / 2.0));
        out[i] = read(left, top, size, size);
    }
    return out;
}

std::vector<std::uint8_t> ResampledReader::read(int x0, int y0, int width,
                                                int height) {
    return resampled_.read(x0, y0, width, height).rgb;
}

}  // namespace geolabeller::raster
