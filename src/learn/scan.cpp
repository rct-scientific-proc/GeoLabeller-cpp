#include "learn/scan.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

#include "core/chip_source.h"
#include "learn/numpy_sum.h"

namespace geolabeller::learn {

double default_step(int pixels) {
    return std::max(4.0, pixels / 6.0);
}

std::vector<std::array<int, 4>> tile_rects(int width, int height, int core) {
    const int columns = std::max(
        1, static_cast<int>(std::ceil(static_cast<double>(width) / core)));
    const int rows = std::max(
        1, static_cast<int>(std::ceil(static_cast<double>(height) / core)));
    std::vector<std::array<int, 4>> out;
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < columns; ++c) {
            out.push_back({c * core, r * core, std::min(width, (c + 1) * core),
                           std::min(height, (r + 1) * core)});
        }
    }
    return out;
}

std::vector<double> numpy_arange(double start, double stop, double step) {
    const double length = std::ceil((stop - start) / step);
    if (!(length > 0)) return {};
    const auto n = static_cast<size_t>(length);
    std::vector<double> out(n);
    out[0] = start;
    if (n > 1) out[1] = start + step;
    const double delta = n > 1 ? out[1] - out[0] : step;
    for (size_t i = 2; i < n; ++i) out[i] = start + static_cast<double>(i) * delta;
    return out;
}

GridAxes grid_axes(int out_width, int out_height, double step) {
    return {numpy_arange(step / 2.0, out_width, step),
            numpy_arange(step / 2.0, out_height, step)};
}

std::optional<TileGrid> tile_grid(const Trunk& trunk, ResampledPicture& picture,
                                  const HeadProbabilities& head, int outputs,
                                  int size, const std::array<int, 4>& rect,
                                  const GridAxes& axes, bool keep_rgb) {
    const auto [x0, y0, x1, y1] = rect;
    // np.searchsorted, side left: the first place at or past the value.
    const auto first = [](const std::vector<double>& v, double value) {
        return static_cast<size_t>(
            std::lower_bound(v.begin(), v.end(), value) - v.begin());
    };
    TileGrid grid;
    grid.c0 = first(axes.xs, x0);
    grid.c1 = first(axes.xs, x1);
    grid.r0 = first(axes.ys, y0);
    grid.r1 = first(axes.ys, y1);
    if (grid.c1 <= grid.c0 || grid.r1 <= grid.r0) return std::nullopt;
    std::optional<Tile> tile =
        tile_cells(trunk, picture, x0, y0, x1, y1, size, keep_rgb);
    if (!tile) return std::nullopt;
    // np.meshgrid(xs[c0:c1], ys[r0:r1]) ravelled: row by row.
    std::vector<double> gx;
    std::vector<double> gy;
    for (size_t r = grid.r0; r < grid.r1; ++r) {
        for (size_t c = grid.c0; c < grid.c1; ++c) {
            gx.push_back(axes.xs[c]);
            gy.push_back(axes.ys[r]);
        }
    }
    grid.probs.rows = static_cast<int>(grid.r1 - grid.r0);
    grid.probs.columns = static_cast<int>(grid.c1 - grid.c0);
    grid.probs.outputs = outputs;
    grid.probs.values = head(tile->pooled(size, gx, gy), gx.size());
    if (grid.probs.values.size() != gx.size() * static_cast<size_t>(outputs)) {
        throw std::logic_error("learn::tile_grid: the head gave another count");
    }
    grid.tile = std::move(*tile);
    return grid;
}

ScanGrid grid_probabilities(const Trunk& trunk, ResampledPicture& picture,
                            const HeadProbabilities& head, int outputs,
                            int size, double step,
                            const std::function<bool()>& stop,
                            const std::function<void(size_t, size_t)>& progress,
                            int core) {
    ScanGrid out;
    out.axes = grid_axes(picture.out_width(), picture.out_height(), step);
    Probabilities& probs = out.probs;
    probs.rows = static_cast<int>(out.axes.ys.size());
    probs.columns = static_cast<int>(out.axes.xs.size());
    probs.outputs = outputs;
    probs.values.assign(
        static_cast<size_t>(probs.rows) * probs.columns * outputs, 0.0f);
    for (size_t i = 0; i < probs.values.size(); i += static_cast<size_t>(outputs)) {
        probs.values[i] = 1.0f;
    }
    const auto rects = tile_rects(picture.out_width(), picture.out_height(), core);
    for (size_t done = 0; done < rects.size(); ++done) {
        if (stop && stop()) throw LearnCancelled();
        if (progress) progress(done, rects.size());
        const std::optional<TileGrid> grid = tile_grid(
            trunk, picture, head, outputs, size, rects[done], out.axes);
        if (!grid) continue;
        for (size_t r = grid->r0; r < grid->r1; ++r) {
            for (size_t c = grid->c0; c < grid->c1; ++c) {
                const float* from =
                    grid->probs.values.data() +
                    ((r - grid->r0) * grid->probs.columns + (c - grid->c0)) *
                        outputs;
                std::copy(from, from + outputs,
                          probs.values.begin() +
                              static_cast<std::ptrdiff_t>(
                                  (r * probs.columns + c) * outputs));
            }
        }
    }
    if (progress) progress(rects.size(), rects.size());
    return out;
}

std::vector<Peak> peaks(const std::vector<double>& xs,
                        const std::vector<double>& ys,
                        const Probabilities& probs, double threshold,
                        double spacing) {
    const int rows = probs.rows;
    const int columns = probs.columns;
    if (static_cast<size_t>(rows) != ys.size() ||
        static_cast<size_t>(columns) != xs.size()) {
        throw std::invalid_argument("learn::peaks: the grid and its places differ");
    }
    // 1 - P(background), in 32 bits.
    std::vector<float> objectness(static_cast<size_t>(rows) * columns);
    for (size_t i = 0; i < objectness.size(); ++i) {
        objectness[i] = 1.0f - probs.values[i * probs.outputs];
    }
    const auto obj = [&](int r, int c) {
        return objectness[static_cast<size_t>(r) * columns + c];
    };
    // A Python float against a 32-bit array is taken as 32 bits.
    const auto floor32 = static_cast<float>(threshold);
    struct Candidate {
        int row;
        int column;
        float value;
    };
    std::vector<Candidate> found;      // np.nonzero: row by row
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < columns; ++c) {
            const float v = obj(r, c);
            float around = -1.0f;
            for (int dr = -1; dr <= 1; ++dr) {
                for (int dc = -1; dc <= 1; ++dc) {
                    const int rr = r + dr;
                    const int cc = c + dc;
                    if (rr < 0 || cc < 0 || rr >= rows || cc >= columns) continue;
                    around = std::max(around, obj(rr, cc));
                }
            }
            if (v >= around && v >= floor32) found.push_back({r, c, v});
        }
    }
    // np.argsort(...)[::-1]: surest first. Equal values (rare) come in the
    // reverse of the grid's order, as a stable sort reversed gives them.
    std::vector<size_t> order(found.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return found[a].value < found[b].value;
    });
    std::reverse(order.begin(), order.end());

    // The places kept, by the square of side ``spacing`` they are in: one
    // nearer than ``spacing`` is in the same square or one beside it, so
    // only those nine are looked through (2026-12-10: looking through
    // every place kept took a minute on a 10,000-pixel image of weak
    // scores). No spacing, no check, as scan.peaks.
    std::map<std::pair<std::int64_t, std::int64_t>,
             std::vector<std::pair<double, double>>>
        kept;
    std::vector<Peak> out;
    for (const size_t i : order) {
        const int r = found[i].row;
        const int c = found[i].column;
        const int r0 = std::max(0, r - 1);
        const int r1 = std::min(rows, r + 2);
        const int c0 = std::max(0, c - 1);
        const int c1 = std::min(columns, c + 2);
        // weight = np.clip(objectness[...], 0, None) (32 bits); total its
        // sum in 32 bits; the centre's sums in 64 bits; each in numpy's
        // order.
        float weights[9];
        double along_x[9];
        double along_y[9];
        size_t k = 0;
        for (int rr = r0; rr < r1; ++rr) {
            for (int cc = c0; cc < c1; ++cc) {
                const float weight = std::max(obj(rr, cc), 0.0f);
                weights[k] = weight;
                along_x[k] = static_cast<double>(weight) * xs[static_cast<size_t>(cc)];
                along_y[k] = static_cast<double>(weight) * ys[static_cast<size_t>(rr)];
                ++k;
            }
        }
        const float total = numpy_sum(weights, k);
        const double sum_x = numpy_sum(along_x, k);
        const double sum_y = numpy_sum(along_y, k);
        const double x = total > 0.0f ? sum_x / total : xs[static_cast<size_t>(c)];
        const double y = total > 0.0f ? sum_y / total : ys[static_cast<size_t>(r)];
        if (spacing > 0.0) {
            const auto cx = static_cast<std::int64_t>(std::floor(x / spacing));
            const auto cy = static_cast<std::int64_t>(std::floor(y / spacing));
            bool near = false;
            for (std::int64_t ax = cx - 1; ax <= cx + 1 && !near; ++ax) {
                for (std::int64_t ay = cy - 1; ay <= cy + 1 && !near; ++ay) {
                    const auto square = kept.find({ax, ay});
                    if (square == kept.end()) continue;
                    for (const auto& [kx, ky] : square->second) {
                        if ((x - kx) * (x - kx) + (y - ky) * (y - ky) <
                            spacing * spacing) {
                            near = true;
                            break;
                        }
                    }
                }
            }
            if (near) continue;
            kept[{cx, cy}].emplace_back(x, y);
        }
        Peak peak;
        peak.x = x;
        peak.y = y;
        const float score = obj(r, c);
        peak.score = score;
        // np.argmax(probs[r, c, 1:]): the first of the largest.
        int best = 0;
        for (int o = 1; o < probs.outputs - 1; ++o) {
            if (probs.at(r, c, 1 + o) > probs.at(r, c, 1 + best)) best = o;
        }
        peak.best = best;
        // A 32-bit probability over a Python float: worked in 32 bits.
        peak.class_score = score > 0.0f
                               ? static_cast<double>(probs.at(r, c, 1 + best) / score)
                               : 0.0;
        out.push_back(peak);
    }
    return out;
}

std::vector<Peak> find_objects(const Trunk& trunk, ResampledPicture& picture,
                               const HeadProbabilities& head, int outputs,
                               int size, double threshold, double step,
                               double spacing,
                               const std::function<bool()>& stop,
                               const std::function<void(size_t, size_t)>&
                                   progress) {
    if (step <= 0.0) step = default_step(size);
    if (spacing <= 0.0) spacing = size / 2.0;
    const ScanGrid grid = grid_probabilities(trunk, picture, head, outputs,
                                             size, step, stop, progress);
    std::vector<Peak> found =
        peaks(grid.axes.xs, grid.axes.ys, grid.probs, threshold, spacing);
    for (Peak& p : found) {
        p.x /= picture.fx();
        p.y /= picture.fy();
    }
    return found;
}

}  // namespace geolabeller::learn
