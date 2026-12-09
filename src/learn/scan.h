#pragma once

// Every place on an image scored, and one proposal kept per object (the
// Python app's app/detection/scan.py). The image is scored on a grid of
// places a sixth of a snippet apart, in the resampled picture, tile by
// tile (kScanCore px square, with the picture round each that its
// snippets need): the cost is the picture's area, the memory one tile's.
// Then the places the head is surest something is at are kept, no two
// within half a snippet.

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include "core/resampled_picture.h"
#include "learn/namer.h"
#include "learn/places.h"
#include "learn/trunk.h"

namespace geolabeller::learn {

// A scan tile's square (resampled px), scan.SCAN_CORE.
inline constexpr int kScanCore = 2048;

// scan.default_step: places a sixth of a snippet apart, 4 px at least.
double default_step(int pixels);

// scan.tile_rects: the scan's tiles of a resampled picture, (x0, y0, x1,
// y1), row by row.
std::vector<std::array<int, 4>> tile_rects(int width, int height,
                                           int core = kScanCore);

// np.arange(start, stop, step) of doubles, as numpy fills it: the first
// value, the second (start + step), then start + i x (second - first).
std::vector<double> numpy_arange(double start, double stop, double step);

// scan.grid_axes: the scan's places across and down the picture.
struct GridAxes {
    std::vector<double> xs;
    std::vector<double> ys;
};
GridAxes grid_axes(int out_width, int out_height, double step);

// The detector's probabilities at the grid's places: rows x columns x
// outputs, output 0 the background.
struct Probabilities {
    int rows = 0;
    int columns = 0;
    int outputs = 0;
    std::vector<float> values;

    float at(int row, int column, int output) const {
        return values[(static_cast<size_t>(row) * columns + column) *
                          outputs +
                      output];
    }
};

// scan.TileGrid: the grid places inside one tile, xs[c0, c1) across and
// ys[r0, r1) down, and the head's probabilities at each; the tile's cells
// (its picture kept if asked).
struct TileGrid {
    size_t c0 = 0;
    size_t c1 = 0;
    size_t r0 = 0;
    size_t r1 = 0;
    Probabilities probs;
    Tile tile;
};

// scan.tile_grid: nothing where the tile holds no grid place, or no data
// (nothing is there to find). ``head`` gives ``outputs`` probabilities a
// description; ``size`` is the snippet's (detector.spec.pixels).
std::optional<TileGrid> tile_grid(const Trunk& trunk, ResampledPicture& picture,
                                  const HeadProbabilities& head, int outputs,
                                  int size, const std::array<int, 4>& rect,
                                  const GridAxes& axes, bool keep_rgb = false);

// scan.grid_probabilities: the whole picture's grid, tile by tile; a tile
// with no data is background throughout. ``stop`` is asked before each
// tile (LearnCancelled), ``progress`` told (done, total) tiles.
struct ScanGrid {
    GridAxes axes;
    Probabilities probs;
};
ScanGrid grid_probabilities(
    const Trunk& trunk, ResampledPicture& picture, const HeadProbabilities& head,
    int outputs, int size, double step, const std::function<bool()>& stop = {},
    const std::function<void(size_t, size_t)>& progress = {},
    int core = kScanCore);

// One of peaks' places, in the grid's (resampled) pixels.
struct Peak {
    double x = 0.0;
    double y = 0.0;
    double score = 0.0;         // 1 - P(background)
    int best = 0;               // the likeliest class, 0 = the first class
    double class_score = 0.0;   // P(best) / score
};

// scan.peaks: the places where something-is-here (1 - P(background)) is
// at least ``threshold`` and highest of its 3 x 3, surest first, none
// within ``spacing`` of a surer one, each moved to the weighted centre of
// its 3 x 3. ``xs`` and ``ys`` are the grid's columns' and rows' places.
std::vector<Peak> peaks(const std::vector<double>& xs,
                        const std::vector<double>& ys,
                        const Probabilities& probs, double threshold,
                        double spacing);

// scan.find_objects for one picture: the peaks at ``threshold``, no two
// within ``spacing`` (half a snippet when 0), in ORIGINAL pixels.
std::vector<Peak> find_objects(const Trunk& trunk, ResampledPicture& picture,
                               const HeadProbabilities& head, int outputs,
                               int size, double threshold, double step = 0.0,
                               double spacing = 0.0,
                               const std::function<bool()>& stop = {},
                               const std::function<void(size_t, size_t)>&
                                   progress = {});

}  // namespace geolabeller::learn
