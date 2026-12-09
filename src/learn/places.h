#pragma once

// Describing places for Find Objects: the trunk's cells round a place,
// with their context, pooled over the snippet's square - the description
// the detector's head learns on and the scan shows it (the Python app's
// app/detection/features.py: pooled_at, Tile, tile_cells, read_places).
//
// Places are in the resampled picture's pixels (core/resampled_picture.h):
// the image resampled so the square of ground is the snippet's size.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "core/resampled_picture.h"
#include "learn/trunk.h"

namespace geolabeller::learn {

// Picture read round a tile's reach, so its cells are not an edge's
// (features.CONTEXT).
inline constexpr int kContext = 128;
// Places read together: a square this wide (features.PLACE_CORE).
inline constexpr double kPlaceCore = 512.0;

// features.pooled_at: the descriptions, n x kTrunkFeatures, of snippets
// ``size`` px square centred at (xs[i], ys[i]) - pixels of the picture
// ``cells`` were made from - each the cells it covers, weighted by how
// much of each it covers. A snippet over the picture's edge is the
// average of what is inside.
std::vector<float> pooled_at(const Cells& cells, double size,
                             std::span<const double> xs,
                             std::span<const double> ys);

// The cells of one rectangle of a resampled picture: cells.at(0, 0)'s
// corner is resampled pixel (ox, oy). The picture they were made from is
// kept when asked (``rgb``, width x height), else empty.
struct Tile {
    int ox = 0;
    int oy = 0;
    Cells cells;
    std::vector<std::uint8_t> rgb;
    int width = 0;
    int height = 0;

    // pooled_at for places in the resampled picture's pixels.
    std::vector<float> pooled(double size, std::span<const double> xs,
                              std::span<const double> ys) const;
    // n snippets of size x size pixels (red, green, blue, one after
    // another) centred at the places (resampled pixels), cut from the
    // kept picture as Resampled.chips cuts them from the whole one.
    // Throws std::logic_error when the picture was not kept or a snippet
    // is not inside it.
    std::vector<std::uint8_t> chips(int size, std::span<const double> xs,
                                    std::span<const double> ys) const;
};

// features.tile_cells: the cells snippets of ``size`` px centred anywhere
// in the resampled rectangle [x0, x1) x [y0, y1) need, read through
// ``picture`` with kContext px of picture beyond them, aligned to the cell
// grid of the whole picture. Nothing where it is all black (no data):
// nothing is there to find. ``keep_rgb`` keeps the picture.
std::optional<Tile> tile_cells(const Trunk& trunk, ResampledPicture& picture,
                               double x0, double y0, double x1, double y1,
                               double size, bool keep_rgb = false);

// What read_places gives: for each place, its snippet (size x size x 3
// bytes) and its description (kTrunkFeatures numbers), and whether it was
// read - not where all round it is black, whose snippet and description
// are zeros.
struct Places {
    std::vector<std::uint8_t> chips;
    std::vector<float> described;
    std::vector<bool> read;
};

// features.read_places: the places (rxs[i], rys[i]) of the resampled
// picture, read in squares of ``core`` px shared by the places inside,
// so a cluster costs one run of the network. ``stop`` is asked before
// each square; LearnCancelled when it says stop.
Places read_places(const Trunk& trunk, ResampledPicture& picture,
                   std::span<const double> rxs, std::span<const double> rys,
                   int size, double core = kPlaceCore,
                   const std::function<bool()>& stop = {});

}  // namespace geolabeller::learn
