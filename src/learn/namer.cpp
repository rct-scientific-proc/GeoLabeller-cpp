#include "learn/namer.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "core/chip_source.h"

namespace geolabeller::learn {

namespace {

// np.rot90(m, turns, axes=(1, 2)) of one px x px snippet, read at (row,
// column) of the result: where in the original it comes from.
std::pair<int, int> turned(int turns, int row, int column, int px) {
    switch (turns) {
        case 1:  // transpose(flip(m, 2)): m[column][px - 1 - row]
            return {column, px - 1 - row};
        case 2:
            return {px - 1 - row, px - 1 - column};
        case 3:  // flip(transpose(m), 2): m[px - 1 - column][row]
            return {px - 1 - column, row};
        default:
            return {row, column};
    }
}

std::vector<std::uint8_t> transformed(const std::vector<std::uint8_t>& chips,
                                      size_t count, int px, int turns,
                                      bool mirror) {
    const size_t chip = static_cast<size_t>(px) * px * 3;
    std::vector<std::uint8_t> out(chips.size());
    for (size_t i = 0; i < count; ++i) {
        const std::uint8_t* from = chips.data() + i * chip;
        std::uint8_t* to = out.data() + i * chip;
        for (int row = 0; row < px; ++row) {
            for (int column = 0; column < px; ++column) {
                auto [r, c] = turned(turns, row, column, px);
                // The mirror is taken first, then turned: m[:, ::-1]
                // read at (r, c) is m[r, px - 1 - c].
                if (mirror) c = px - 1 - c;
                const std::uint8_t* pixel =
                    from + (static_cast<size_t>(r) * px + c) * 3;
                std::uint8_t* into =
                    to + (static_cast<size_t>(row) * px + column) * 3;
                into[0] = pixel[0];
                into[1] = pixel[1];
                into[2] = pixel[2];
            }
        }
    }
    return out;
}

// PyTorch's area_pixel_compute_source_index and guard_index_and_lambda,
// align_corners=False, in 32 bits: for each output index, the two input
// indices and their weights.
struct Axis {
    std::vector<std::int64_t> i0, i1;
    std::vector<float> w0, w1;
};

Axis linear_axis(int in, int out) {
    Axis a;
    const float scale = static_cast<float>(in) / static_cast<float>(out);
    for (int o = 0; o < out; ++o) {
        float real = scale * (static_cast<float>(o) + 0.5f) - 0.5f;
        if (real < 0.0f) real = 0.0f;
        const std::int64_t index = std::min(
            static_cast<std::int64_t>(std::floor(real)),
            static_cast<std::int64_t>(in) - 1);
        const float lambda1 = std::min(
            std::max(real - static_cast<float>(index), 0.0f), 1.0f);
        a.i0.push_back(index);
        a.i1.push_back(index + (index < in - 1 ? 1 : 0));
        a.w0.push_back(1.0f - lambda1);
        a.w1.push_back(lambda1);
    }
    return a;
}

}  // namespace

std::vector<std::vector<std::uint8_t>> chip_views(
    const std::vector<std::uint8_t>& chips, size_t count, int px, int views) {
    if (chips.size() != count * static_cast<size_t>(px) * px * 3) {
        throw std::invalid_argument("learn::chip_views: not count snippets");
    }
    std::vector<std::vector<std::uint8_t>> out;
    out.push_back(chips);
    if (views >= 2) out.push_back(transformed(chips, count, px, 0, true));
    if (views >= 8) {
        for (int turns = 1; turns <= 3; ++turns) {
            out.push_back(transformed(chips, count, px, turns, false));
            out.push_back(transformed(chips, count, px, turns, true));
        }
    }
    return out;
}

std::vector<float> bilinear_resize(const float* planes, size_t count,
                                   int height, int width, int out_height,
                                   int out_width) {
    const Axis down = linear_axis(height, out_height);
    const Axis across = linear_axis(width, out_width);
    const size_t in_plane = static_cast<size_t>(height) * width;
    const size_t out_plane = static_cast<size_t>(out_height) * out_width;
    std::vector<float> out(count * out_plane);
    for (size_t p = 0; p < count; ++p) {
        const float* in = planes + p * in_plane;
        float* to = out.data() + p * out_plane;
        for (int y = 0; y < out_height; ++y) {
            const float* row0 = in + down.i0[static_cast<size_t>(y)] * width;
            const float* row1 = in + down.i1[static_cast<size_t>(y)] * width;
            const float h0 = down.w0[static_cast<size_t>(y)];
            const float h1 = down.w1[static_cast<size_t>(y)];
            for (int x = 0; x < out_width; ++x) {
                const auto c0 = across.i0[static_cast<size_t>(x)];
                const auto c1 = across.i1[static_cast<size_t>(x)];
                const float v0 = across.w0[static_cast<size_t>(x)];
                const float v1 = across.w1[static_cast<size_t>(x)];
                // interpolate<2>: the outer dimension (rows) sums inner
                // sums (columns), each first term times its weight, then
                // the next added.
                float top = row0[c0] * v0;
                top += row0[c1] * v1;
                float bottom = row1[c0] * v0;
                bottom += row1[c1] * v1;
                float value = top * h0;
                value += bottom * h1;
                to[static_cast<size_t>(y) * out_width + x] = value;
            }
        }
    }
    return out;
}

std::vector<float> pooled_chips(const Trunk& trunk,
                                const std::vector<std::uint8_t>& chips,
                                size_t count, int px, int net_px,
                                const std::function<bool()>& stop) {
    const size_t chip = static_cast<size_t>(px) * px * 3;
    if (chips.size() != count * chip) {
        throw std::invalid_argument("learn::pooled_chips: not count snippets");
    }
    const int side = (net_px && net_px != px) ? net_px : px;
    std::vector<float> out(count * kTrunkFeatures);
    std::vector<float> ready;
    for (size_t start = 0; start < count; start += kNamerBatch) {
        if (stop && stop()) throw LearnCancelled();
        const size_t n = std::min(kNamerBatch, count - start);
        ready.resize(n * 3 * static_cast<size_t>(px) * px);
        for (size_t i = 0; i < n; ++i) {
            normalise_picture(chips.data() + (start + i) * chip, px, px,
                              ready.data() + i * 3 * px * px);
        }
        if (side != px) {
            ready = bilinear_resize(ready.data(), n * 3, px, px, side, side);
        }
        const std::vector<float> cells = trunk.run(ready.data(), n, side, side);
        const auto cells_a_side =
            static_cast<size_t>((side + kCellPx - 1) / kCellPx);
        const size_t plane = cells_a_side * cells_a_side;
        for (size_t i = 0; i < n * kTrunkFeatures; ++i) {
            const float* values = cells.data() + i * plane;
            float sum = 0.0f;
            for (size_t k = 0; k < plane; ++k) sum += values[k];
            out[start * kTrunkFeatures + i] =
                sum / static_cast<float>(plane);
        }
    }
    return out;
}

std::vector<std::vector<float>> describe_views(
    const Trunk& trunk, const std::vector<std::uint8_t>& chips, size_t count,
    int px, int views, int net_px, const std::function<bool()>& stop) {
    std::vector<std::vector<float>> out;
    for (const auto& view : chip_views(chips, count, px, views)) {
        out.push_back(pooled_chips(trunk, view, count, px, net_px, stop));
    }
    return out;
}

std::vector<float> averaged_probabilities(
    const HeadProbabilities& head,
    const std::vector<std::vector<float>>& described, size_t count) {
    if (described.empty()) {
        throw std::invalid_argument("learn::averaged_probabilities: no views");
    }
    std::vector<float> total;
    for (const auto& view : described) {
        const std::vector<float> p = head(view, count);
        if (total.empty()) {
            total = p;
        } else {
            for (size_t i = 0; i < total.size(); ++i) total[i] += p[i];
        }
    }
    const auto views = static_cast<float>(described.size());
    for (float& value : total) value /= views;
    return total;
}

}  // namespace geolabeller::learn
