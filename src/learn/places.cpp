#include "learn/places.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

#include "core/chip_source.h"
#include "learn/numpy_sum.h"

namespace geolabeller::learn {

namespace {

// features._axis along one axis for one place: which ``span`` cells a
// snippet of ``size`` px centred at ``centre`` covers, clipped to the
// picture's ``cells``, and how much of each (summing to 1; worked in 64
// bits, kept in 32, as numpy does).
void axis(double centre, double size, int cells, int span,
          std::vector<int>& index, std::vector<float>& weight) {
    const double low = centre - size / 2.0;
    const auto first = static_cast<std::int64_t>(std::floor(low / kCellPx));
    std::vector<double> cover(static_cast<size_t>(span));
    for (int k = 0; k < span; ++k) {
        const std::int64_t i = first + k;
        const auto cell_low = static_cast<double>(i * kCellPx);
        double c = std::min(low + size, cell_low + kCellPx) -
                   std::max(low, cell_low);
        c = std::max(c, 0.0);
        if (i < 0 || i >= cells) c = 0.0;
        cover[static_cast<size_t>(k)] = c;
        index[static_cast<size_t>(k)] =
            static_cast<int>(std::clamp<std::int64_t>(i, 0, cells - 1));
    }
    const double total = numpy_sum(cover.data(), cover.size());
    const double divide = total > 0.0 ? total : 1.0;
    for (int k = 0; k < span; ++k) {
        weight[static_cast<size_t>(k)] =
            static_cast<float>(cover[static_cast<size_t>(k)] / divide);
    }
}

bool all_black(const std::vector<std::uint8_t>& rgb) {
    return std::all_of(rgb.begin(), rgb.end(),
                       [](std::uint8_t v) { return v == 0; });
}

}  // namespace

std::vector<float> pooled_at(const Cells& cells, double size,
                             std::span<const double> xs,
                             std::span<const double> ys) {
    if (xs.size() != ys.size()) {
        throw std::invalid_argument("learn::pooled_at: xs and ys differ");
    }
    const size_t n = xs.size();
    const int span = static_cast<int>(std::ceil(size / kCellPx)) + 1;
    std::vector<float> out(n * kTrunkFeatures, 0.0f);
    std::vector<int> iy(static_cast<size_t>(span));
    std::vector<int> ix(static_cast<size_t>(span));
    std::vector<float> wy(static_cast<size_t>(span));
    std::vector<float> wx(static_cast<size_t>(span));
    for (size_t p = 0; p < n; ++p) {
        axis(ys[p], size, cells.rows, span, iy, wy);
        axis(xs[p], size, cells.columns, span, ix, wx);
        float* row = out.data() + p * kTrunkFeatures;
        for (int a = 0; a < span; ++a) {
            for (int b = 0; b < span; ++b) {
                const float weight = wy[static_cast<size_t>(a)] *
                                     wx[static_cast<size_t>(b)];
                if (!(weight > 0.0f)) continue;
                const float* cell = cells.at(iy[static_cast<size_t>(a)],
                                             ix[static_cast<size_t>(b)]);
                for (int f = 0; f < kTrunkFeatures; ++f) {
                    // The product rounded to 32 bits, then added, as numpy
                    // makes the products an array and adds it.
                    const float product = weight * cell[f];
                    row[f] += product;
                }
            }
        }
    }
    return out;
}

std::vector<float> Tile::pooled(double size, std::span<const double> xs,
                                std::span<const double> ys) const {
    std::vector<double> local_x(xs.size());
    std::vector<double> local_y(ys.size());
    for (size_t i = 0; i < xs.size(); ++i) local_x[i] = xs[i] - ox;
    for (size_t i = 0; i < ys.size(); ++i) local_y[i] = ys[i] - oy;
    return pooled_at(cells, size, local_x, local_y);
}

std::vector<std::uint8_t> Tile::chips(int size, std::span<const double> xs,
                                      std::span<const double> ys) const {
    if (rgb.empty()) {
        throw std::logic_error("learn::Tile::chips: the picture was not kept");
    }
    const size_t chip = static_cast<size_t>(size) * size * 3;
    std::vector<std::uint8_t> out(xs.size() * chip);
    for (size_t i = 0; i < xs.size(); ++i) {
        const auto left = static_cast<int>(
            python_round_int(xs[i] - size / 2.0) - ox);
        const auto top = static_cast<int>(
            python_round_int(ys[i] - size / 2.0) - oy);
        if (left < 0 || top < 0 || left + size > width ||
            top + size > height) {
            throw std::logic_error(
                "learn::Tile::chips: a snippet is not inside the tile");
        }
        for (int y = 0; y < size; ++y) {
            const std::uint8_t* from =
                rgb.data() +
                (static_cast<size_t>(top + y) * width + left) * 3;
            std::copy(from, from + static_cast<size_t>(size) * 3,
                      out.data() + i * chip +
                          static_cast<size_t>(y) * size * 3);
        }
    }
    return out;
}

std::optional<Tile> tile_cells(const Trunk& trunk, ResampledPicture& picture,
                               double x0, double y0, double x1, double y1,
                               double size, bool keep_rgb) {
    const double reach = size / 2.0 + kContext;
    const auto grid = [](double value, bool up) {
        const double cells = value / kCellPx;
        return static_cast<int>(up ? std::ceil(cells) : std::floor(cells)) *
               kCellPx;
    };
    const int ox0 = grid(x0 - reach, false);
    const int oy0 = grid(y0 - reach, false);
    const int ox1 = grid(x1 + reach, true);
    const int oy1 = grid(y1 + reach, true);
    const int width = ox1 - ox0;
    const int height = oy1 - oy0;
    std::vector<std::uint8_t> rgb = picture.read(ox0, oy0, width, height);
    if (rgb.size() != static_cast<size_t>(width) * height * 3) {
        throw std::logic_error("learn::tile_cells: a read of another size");
    }
    if (all_black(rgb)) return std::nullopt;
    Tile tile;
    tile.ox = ox0;
    tile.oy = oy0;
    // One piece: the tile is its own context.
    tile.cells = feature_map(trunk, rgb.data(), width, height,
                             std::max(width, height) + kCellPx, 0);
    if (keep_rgb) {
        tile.rgb = std::move(rgb);
        tile.width = width;
        tile.height = height;
    }
    return tile;
}

Places read_places(const Trunk& trunk, ResampledPicture& picture,
                   std::span<const double> rxs, std::span<const double> rys,
                   int size, double core, const std::function<bool()>& stop) {
    if (rxs.size() != rys.size()) {
        throw std::invalid_argument("learn::read_places: xs and ys differ");
    }
    const size_t n = rxs.size();
    const size_t chip = static_cast<size_t>(size) * size * 3;
    Places out;
    out.chips.assign(n * chip, 0);
    out.described.assign(n * kTrunkFeatures, 0.0f);
    out.read.assign(n, false);
    std::vector<bool> done(n, false);
    // np.lexsort((rxs, rys)): by y, then x, a stable sort.
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (rys[a] != rys[b]) return rys[a] < rys[b];
        return rxs[a] < rxs[b];
    });
    std::vector<size_t> inside;
    std::vector<double> xs;
    std::vector<double> ys;
    for (const size_t i : order) {
        if (done[i]) continue;
        if (stop && stop()) throw LearnCancelled();
        const double x0 = rxs[i] - core / 2.0;
        const double y0 = rys[i] - core / 2.0;
        inside.clear();
        for (size_t k = 0; k < n; ++k) {
            if (!done[k] && rxs[k] >= x0 && rxs[k] < x0 + core &&
                rys[k] >= y0 && rys[k] < y0 + core) {
                inside.push_back(k);
                done[k] = true;
            }
        }
        const std::optional<Tile> tile = tile_cells(
            trunk, picture, x0, y0, x0 + core, y0 + core, size, true);
        if (!tile) continue;
        xs.clear();
        ys.clear();
        for (const size_t k : inside) {
            xs.push_back(rxs[k]);
            ys.push_back(rys[k]);
        }
        const std::vector<float> described = tile->pooled(size, xs, ys);
        const std::vector<std::uint8_t> chips = tile->chips(size, xs, ys);
        for (size_t j = 0; j < inside.size(); ++j) {
            const size_t k = inside[j];
            std::copy_n(described.begin() +
                            static_cast<std::ptrdiff_t>(j * kTrunkFeatures),
                        kTrunkFeatures,
                        out.described.begin() +
                            static_cast<std::ptrdiff_t>(k * kTrunkFeatures));
            std::copy_n(chips.begin() + static_cast<std::ptrdiff_t>(j * chip),
                        chip,
                        out.chips.begin() + static_cast<std::ptrdiff_t>(k * chip));
            out.read[k] = true;
        }
    }
    return out;
}

}  // namespace geolabeller::learn
