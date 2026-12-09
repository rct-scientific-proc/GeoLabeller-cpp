// Ported from Pillow's libImaging/Resample.c (Pillow 13.0.0), used under its
// MIT-CMU licence: see pillow_resample.h and
// packaging/notices/pillow-resample.txt.
//     Copyright (c) 1997-2011 by Secret Labs AB
//     Copyright (c) 1995-2011 by Fredrik Lundh and contributors
//     Copyright (c) 2010 by Jeffrey 'Alex' Clark and contributors

#include "raster/pillow_resample.h"

#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <vector>

namespace geolabeller::raster {

namespace {

// Pillow's fixed point for 8-bit pictures (Resample.c, PRECISION_BITS):
// 8 bits for the result, 2 for the filter's overshoot, the rest after the
// point.
constexpr int kPrecisionBits = 32 - 8 - 2;

double box_filter(double x) {
    if (x > -0.5 && x <= 0.5) return 1.0;
    return 0.0;
}

double bicubic_filter(double x) {
    constexpr double a = -0.5;
    if (x < 0.0) x = -x;
    if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1;
    if (x < 2.0) return (((x - 5) * x + 8) * x - 4) * a;
    return 0.0;
}

struct Filter {
    double (*function)(double);
    double support;
};

Filter filter_of(ResampleFilter filter) {
    return filter == ResampleFilter::Box ? Filter{box_filter, 0.5}
                                         : Filter{bicubic_filter, 2.0};
}

// precompute_coeffs then normalize_coeffs_8bpc: for each output pixel the
// first input pixel it reads and how many (bounds, two a pixel), and the
// weights in fixed point, ``ksize`` a pixel.
struct Coefficients {
    int ksize = 0;
    std::vector<int> bounds;
    std::vector<std::int32_t> weights;
};

Coefficients precompute(int in_size, float in0, float in1, int out_size,
                        const Filter& filter) {
    // The difference in single precision, as Pillow works it.
    double scale = static_cast<double>(in1 - in0) / out_size;
    double filterscale = scale;
    if (filterscale < 1.0) filterscale = 1.0;
    const double support = filter.support * filterscale;
    Coefficients out;
    out.ksize = static_cast<int>(std::ceil(support)) * 2 + 1;
    if (out_size > INT_MAX / (out.ksize * static_cast<int>(sizeof(double)))) {
        throw std::bad_alloc();
    }
    const size_t ksize = static_cast<size_t>(out.ksize);
    std::vector<double> kk(static_cast<size_t>(out_size) * ksize, 0.0);
    out.bounds.assign(static_cast<size_t>(out_size) * 2, 0);
    const double inv_filterscale = 1.0 / filterscale;
    for (int xx = 0; xx < out_size; ++xx) {
        const double center = in0 + (xx + 0.5) * scale;
        double ww = 0.0;
        int xmin = static_cast<int>(center - support + 0.5);
        if (xmin < 0) xmin = 0;
        int xmax = static_cast<int>(center + support + 0.5);
        if (xmax > in_size) xmax = in_size;
        xmax -= xmin;
        double* k = kk.data() + static_cast<size_t>(xx) * ksize;
        for (int x = 0; x < xmax; ++x) {
            const double w =
                filter.function((x + xmin - center + 0.5) * inv_filterscale);
            k[x] = w;
            ww += w;
        }
        if (ww != 0.0) {
            for (int x = 0; x < xmax; ++x) k[x] /= ww;
        }
        out.bounds[static_cast<size_t>(xx) * 2] = xmin;
        out.bounds[static_cast<size_t>(xx) * 2 + 1] = xmax;
    }
    out.weights.resize(kk.size());
    for (size_t i = 0; i < kk.size(); ++i) {
        const double scaled = kk[i] * (1 << kPrecisionBits);
        out.weights[i] = static_cast<std::int32_t>(kk[i] < 0 ? -0.5 + scaled
                                                             : 0.5 + scaled);
    }
    return out;
}

// clip8: Pillow's table of -640..639 after the shift.
inline std::uint8_t clip8(std::int32_t in) {
    const std::int32_t value = in >> kPrecisionBits;
    if (value < 0) return 0;
    if (value > 255) return 255;
    return static_cast<std::uint8_t>(value);
}

// ResampleHorizontal: ``rows`` rows of ``source`` from row ``offset``, each
// to the coefficients' count of pixels.
RgbImage horizontal_pass(const RgbImage& source, int out_width, int rows,
                         int offset, const Coefficients& coeffs) {
    RgbImage out;
    out.width = out_width;
    out.height = rows;
    out.rgb.resize(static_cast<size_t>(out_width) * rows * 3);
    const size_t in_stride = static_cast<size_t>(source.width) * 3;
    for (int yy = 0; yy < rows; ++yy) {
        const std::uint8_t* line =
            source.rgb.data() + static_cast<size_t>(yy + offset) * in_stride;
        std::uint8_t* line_out =
            out.rgb.data() + static_cast<size_t>(yy) * out_width * 3;
        for (int xx = 0; xx < out_width; ++xx) {
            const int xmin = coeffs.bounds[static_cast<size_t>(xx) * 2];
            const int xmax = coeffs.bounds[static_cast<size_t>(xx) * 2 + 1];
            const std::int32_t* k =
                coeffs.weights.data() +
                static_cast<size_t>(xx) * static_cast<size_t>(coeffs.ksize);
            std::int32_t ss0 = 1 << (kPrecisionBits - 1);
            std::int32_t ss1 = ss0;
            std::int32_t ss2 = ss0;
            for (int x = 0; x < xmax; ++x) {
                const std::uint8_t* pixel =
                    line + static_cast<size_t>(x + xmin) * 3;
                ss0 += pixel[0] * k[x];
                ss1 += pixel[1] * k[x];
                ss2 += pixel[2] * k[x];
            }
            line_out[xx * 3] = clip8(ss0);
            line_out[xx * 3 + 1] = clip8(ss1);
            line_out[xx * 3 + 2] = clip8(ss2);
        }
    }
    return out;
}

// ResampleVertical: every column of ``source``, each to the coefficients'
// count of pixels.
RgbImage vertical_pass(const RgbImage& source, int out_height,
                       const Coefficients& coeffs) {
    RgbImage out;
    out.width = source.width;
    out.height = out_height;
    const size_t stride = static_cast<size_t>(source.width) * 3;
    out.rgb.resize(stride * out_height);
    for (int yy = 0; yy < out_height; ++yy) {
        const int ymin = coeffs.bounds[static_cast<size_t>(yy) * 2];
        const int ymax = coeffs.bounds[static_cast<size_t>(yy) * 2 + 1];
        const std::int32_t* k =
            coeffs.weights.data() +
            static_cast<size_t>(yy) * static_cast<size_t>(coeffs.ksize);
        std::uint8_t* line_out = out.rgb.data() + static_cast<size_t>(yy) * stride;
        for (size_t i = 0; i < stride; i += 3) {
            std::int32_t ss0 = 1 << (kPrecisionBits - 1);
            std::int32_t ss1 = ss0;
            std::int32_t ss2 = ss0;
            for (int y = 0; y < ymax; ++y) {
                const std::uint8_t* pixel =
                    source.rgb.data() + static_cast<size_t>(y + ymin) * stride +
                    i;
                ss0 += pixel[0] * k[y];
                ss1 += pixel[1] * k[y];
                ss2 += pixel[2] * k[y];
            }
            line_out[i] = clip8(ss0);
            line_out[i + 1] = clip8(ss1);
            line_out[i + 2] = clip8(ss2);
        }
    }
    return out;
}

// ImagingResampleInner.
RgbImage resample(const RgbImage& in, int xsize, int ysize,
                  const Filter& filter, const float box[4]) {
    const bool need_horizontal = xsize != in.width || box[0] != 0.0f ||
                                 box[2] != static_cast<float>(xsize);
    const bool need_vertical = ysize != in.height || box[1] != 0.0f ||
                               box[3] != static_cast<float>(ysize);
    // Pillow runs the vertical pass first when the height shrinks by more
    // than twice what the width does; each pass rounds to bytes, so the
    // order shows in the pixels.
    const bool horizontal_first =
        !((in.height - ysize) > 0 &&
          (in.height - ysize) > (in.width - xsize) * 2);

    Coefficients vertical;
    Coefficients horizontal;
    int ybox_first = 0;
    int ybox_last = 0;
    if ((need_horizontal && horizontal_first) || need_vertical) {
        vertical = precompute(in.height, box[1], box[3], ysize, filter);
    }
    if (need_horizontal) {
        if (horizontal_first) {
            // The rows the vertical pass reads, and its bounds moved to the
            // rows the horizontal pass makes.
            ybox_first = vertical.bounds[0];
            ybox_last = vertical.bounds[static_cast<size_t>(ysize) * 2 - 2] +
                        vertical.bounds[static_cast<size_t>(ysize) * 2 - 1];
            if (ybox_first != 0) {
                for (int i = 0; i < ysize; ++i) {
                    vertical.bounds[static_cast<size_t>(i) * 2] -= ybox_first;
                }
            }
        }
        horizontal = precompute(in.width, box[0], box[2], xsize, filter);
    }

    if (horizontal_first) {
        if (need_horizontal && need_vertical) {
            const RgbImage across = horizontal_pass(
                in, xsize, ybox_last - ybox_first, ybox_first, horizontal);
            return vertical_pass(across, ysize, vertical);
        }
        if (need_horizontal) {
            return horizontal_pass(in, xsize, ybox_last - ybox_first,
                                   ybox_first, horizontal);
        }
        if (need_vertical) return vertical_pass(in, ysize, vertical);
        return in;
    }
    // Vertical first (need_vertical is always so here).
    const RgbImage down = vertical_pass(in, ysize, vertical);
    if (!need_horizontal) return down;
    return horizontal_pass(down, xsize, ysize, 0, horizontal);
}

}  // namespace

RgbImage pillow_resize(const RgbImage& picture, int width, int height,
                       ResampleFilter filter,
                       const std::optional<ResampleBox>& box) {
    const ResampleBox asked =
        box.value_or(ResampleBox{0.0, 0.0, static_cast<double>(picture.width),
                                 static_cast<double>(picture.height)});
    // Image.resize: the same size and the whole picture is a copy.
    if (picture.width == width && picture.height == height &&
        asked.x0 == 0.0 && asked.y0 == 0.0 && asked.x1 == picture.width &&
        asked.y1 == picture.height) {
        return picture;
    }
    // _imaging.c's resize: the box as single-precision numbers ("ffff").
    const float b[4] = {static_cast<float>(asked.x0),
                        static_cast<float>(asked.y0),
                        static_cast<float>(asked.x1),
                        static_cast<float>(asked.y1)};
    if (width < 1 || height < 1) {
        throw std::invalid_argument("height and width must be > 0");
    }
    if (b[0] < 0 || b[1] < 0) {
        throw std::invalid_argument("box offset can't be negative");
    }
    if (b[2] > picture.width || b[3] > picture.height) {
        throw std::invalid_argument("box can't exceed original image size");
    }
    if (b[2] - b[0] < 0 || b[3] - b[1] < 0) {
        throw std::invalid_argument("box can't be empty");
    }
    // Whole-pixel corners and a box the size asked for: a crop.
    if (b[0] - static_cast<float>(static_cast<int>(b[0])) == 0 &&
        b[2] - b[0] == static_cast<float>(width) &&
        b[1] - static_cast<float>(static_cast<int>(b[1])) == 0 &&
        b[3] - b[1] == static_cast<float>(height)) {
        const int x0 = static_cast<int>(b[0]);
        const int y0 = static_cast<int>(b[1]);
        RgbImage out;
        out.width = static_cast<int>(b[2]) - x0;
        out.height = static_cast<int>(b[3]) - y0;
        out.rgb.resize(static_cast<size_t>(out.width) * out.height * 3);
        for (int y = 0; y < out.height; ++y) {
            std::memcpy(out.rgb.data() + static_cast<size_t>(y) * out.width * 3,
                        picture.at(x0, y0 + y),
                        static_cast<size_t>(out.width) * 3);
        }
        return out;
    }
    return resample(picture, width, height, filter_of(filter), b);
}

}  // namespace geolabeller::raster
