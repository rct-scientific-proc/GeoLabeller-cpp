#pragma once

// An image as tiles of stored pixels, level by level.
//
// Level 0 is the image at full resolution; level L is it at 1 / 2^L. A
// tile is 512 pixels of its level a side (less at the image's right and
// bottom edges). The levels go on past the one where the image fits a
// single tile, down to a picture a few dozen pixels across: a survey of
// thousands of images seen from far out wants no more of each.
//
// The reads are decimated reads of the file (from its overviews where it
// has them), so no level is ever built or kept by the app.

#include <cstdint>
#include <functional>
#include <vector>

#include "view/layer.h"

namespace geolabeller::view {

constexpr int kTileSize = 512;
// The coarsest level is the first at which the image's longer side is at
// most this many pixels.
constexpr int kSmallestPicture = 32;
// Cells a side of the mesh a tile of an image on the map is drawn on.
constexpr int kMeshCells = 16;

struct TileKey {
    LayerId layer = kNoLayer;
    int level = 0;
    int tx = 0;
    int ty = 0;
    bool operator==(const TileKey&) const = default;
};

struct TileKeyHash {
    size_t operator()(const TileKey& key) const {
        std::uint64_t h = static_cast<std::uint64_t>(key.layer);
        h = h * 1000003u + static_cast<std::uint64_t>(key.level);
        h = h * 1000003u + static_cast<std::uint64_t>(key.tx);
        h = h * 1000003u + static_cast<std::uint64_t>(key.ty);
        return std::hash<std::uint64_t>{}(h);
    }
};

// How many levels an image of this size has (at least 1).
int level_count(int width, int height);

// The level a zoom asks for: the coarsest whose pixels are still no
// larger than a screen pixel. ``scale``: map units a screen pixel;
// ``native``: map units a stored pixel.
int level_for(double scale, double native, int levels);

// Tiles across and down at a level.
struct TileCount {
    int across = 0;
    int down = 0;
};
TileCount tile_count(int width, int height, int level);

// A tile's stored pixels and the size they are read at.
struct TileSpan {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int out_width = 0;
    int out_height = 0;
    bool operator==(const TileSpan&) const = default;
};
TileSpan tile_span(int width, int height, int level, int tx, int ty);

// The tiles of ``level`` that ``view`` shows of the layer: tx0..tx1 and
// ty0..ty1 inclusive; empty() when it shows none.
struct TileRange {
    int level = 0;
    int tx0 = 0, ty0 = 0, tx1 = -1, ty1 = -1;
    bool empty() const { return tx1 < tx0 || ty1 < ty0; }
    int count() const {
        return empty() ? 0 : (tx1 - tx0 + 1) * (ty1 - ty0 + 1);
    }
};
TileRange tiles_in_view(const Layer& layer, const Rect& view, int level);

// The tile of ``level`` holding the stored pixel (clamped to the image).
TileKey tile_holding(const Layer& layer, int level, double px, double py);

// What a tile is drawn on: a grid of points placed on the map, each with
// its place in the tile's picture. Positions are relative to ``anchor``
// (a float is not enough for a place on the map; it is for a place
// within a tile). Empty when a corner has no place.
struct TileMesh {
    Point anchor;
    std::vector<float> vertices;        // x, y, u, v
    std::vector<std::uint16_t> indices; // triangles
    bool empty() const { return indices.empty(); }
};
TileMesh tile_mesh(const Layer& layer, int level, int tx, int ty);

// The triangles of a mesh of ``cells`` a side, its points row by row: the
// same for every tile, so a drawing keeps them once.
std::vector<std::uint16_t> mesh_indices(int cells);

// The first level at which the image is a single tile: its whole picture.
int whole_level(int width, int height);

}  // namespace geolabeller::view
