#include "view/pyramid.h"

#include <algorithm>
#include <cmath>

namespace geolabeller::view {

namespace {

// ceil(value / 2^level) without overflow at deep levels.
int shrunk(int value, int level) {
    const std::int64_t step = std::int64_t{1} << level;
    return static_cast<int>((static_cast<std::int64_t>(value) + step - 1) /
                            step);
}

}  // namespace

int level_count(int width, int height) {
    const int longer = std::max(width, height);
    int level = 0;
    while (level < 30 && shrunk(longer, level) > kSmallestPicture) ++level;
    return level + 1;
}

int level_for(double scale, double native, int levels) {
    if (!(scale > 0.0) || !(native > 0.0) || levels <= 1) return 0;
    const double level = std::floor(std::log2(scale / native));
    if (!(level > 0.0)) return 0;
    return std::min(static_cast<int>(level), levels - 1);
}

TileCount tile_count(int width, int height, int level) {
    if (width <= 0 || height <= 0) return {};
    return {(shrunk(width, level) + kTileSize - 1) / kTileSize,
            (shrunk(height, level) + kTileSize - 1) / kTileSize};
}

int whole_level(int width, int height) {
    int level = 0;
    while (level < 30) {
        const TileCount count = tile_count(width, height, level);
        if (count.across <= 1 && count.down <= 1) break;
        ++level;
    }
    return level;
}

TileSpan tile_span(int width, int height, int level, int tx, int ty) {
    const std::int64_t step = std::int64_t{1} << level;
    const std::int64_t side = kTileSize * step;
    const std::int64_t x = tx * side;
    const std::int64_t y = ty * side;
    if (x >= width || y >= height || tx < 0 || ty < 0) return {};
    TileSpan span;
    span.x = static_cast<int>(x);
    span.y = static_cast<int>(y);
    span.width = static_cast<int>(std::min<std::int64_t>(side, width - x));
    span.height = static_cast<int>(std::min<std::int64_t>(side, height - y));
    span.out_width = shrunk(span.width, level);
    span.out_height = shrunk(span.height, level);
    return span;
}

TileRange tiles_in_view(const Layer& layer, const Rect& view, int level) {
    TileRange range;
    range.level = level;
    const TileCount count = tile_count(layer.width, layer.height, level);
    if (count.across == 0 || !view.intersects(layer.bounds)) return range;
    const TileRange all{level, 0, 0, count.across - 1, count.down - 1};
    if (view.contains(layer.bounds)) return all;

    // The part of the view the layer can be in, asked for its stored
    // pixels at a grid of points: on the map an image may lie turned, or
    // bent by its projection.
    const Rect shown = view.intersected(layer.bounds);
    constexpr int kGrid = 4;
    double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
    bool any = false;
    for (int j = 0; j <= kGrid; ++j) {
        for (int i = 0; i <= kGrid; ++i) {
            const double wx = shown.west + shown.width() * i / kGrid;
            const double wy = shown.south + shown.height() * j / kGrid;
            const auto pixel = layer.to_pixel(wx, wy);
            if (!pixel) continue;
            if (!any) {
                left = right = pixel->x;
                top = bottom = pixel->y;
                any = true;
            } else {
                left = std::min(left, pixel->x);
                right = std::max(right, pixel->x);
                top = std::min(top, pixel->y);
                bottom = std::max(bottom, pixel->y);
            }
        }
    }
    if (!any) return all;
    // A pixel to spare all round: the grid's box is not quite the view's.
    left -= 1.0;
    top -= 1.0;
    right += 1.0;
    bottom += 1.0;
    if (right < 0.0 || bottom < 0.0 || left >= layer.width ||
        top >= layer.height) {
        return range;
    }
    const double side =
        static_cast<double>(kTileSize) * static_cast<double>(1ll << level);
    range.tx0 = std::clamp(static_cast<int>(std::floor(left / side)), 0,
                           count.across - 1);
    range.tx1 = std::clamp(static_cast<int>(std::floor(right / side)), 0,
                           count.across - 1);
    range.ty0 = std::clamp(static_cast<int>(std::floor(top / side)), 0,
                           count.down - 1);
    range.ty1 = std::clamp(static_cast<int>(std::floor(bottom / side)), 0,
                           count.down - 1);
    return range;
}

TileKey tile_holding(const Layer& layer, int level, double px, double py) {
    const TileCount count = tile_count(layer.width, layer.height, level);
    const double side =
        static_cast<double>(kTileSize) * static_cast<double>(1ll << level);
    TileKey key{layer.id, level, 0, 0};
    if (count.across == 0) return key;
    key.tx = std::clamp(static_cast<int>(std::floor(px / side)), 0,
                        count.across - 1);
    key.ty = std::clamp(static_cast<int>(std::floor(py / side)), 0,
                        count.down - 1);
    return key;
}

std::vector<std::uint16_t> mesh_indices(int cells) {
    const int side = cells + 1;
    std::vector<std::uint16_t> indices;
    indices.reserve(static_cast<size_t>(cells) * cells * 6);
    for (int j = 0; j < cells; ++j) {
        for (int i = 0; i < cells; ++i) {
            const auto a = static_cast<std::uint16_t>(j * side + i);
            const auto b = static_cast<std::uint16_t>(a + 1);
            const auto c = static_cast<std::uint16_t>(a + side);
            const auto d = static_cast<std::uint16_t>(c + 1);
            indices.insert(indices.end(), {a, b, c, b, d, c});
        }
    }
    return indices;
}

TileMesh tile_mesh(const Layer& layer, int level, int tx, int ty) {
    TileMesh mesh;
    const TileSpan span = tile_span(layer.width, layer.height, level, tx, ty);
    if (span.width <= 0 || span.height <= 0) return mesh;
    // A picture in the pixel zone is a rectangle: its four corners do.
    const int cells = layer.geo() ? kMeshCells : 1;
    const int side = cells + 1;
    std::vector<Point> places(static_cast<size_t>(side) * side);
    for (int j = 0; j < side; ++j) {
        for (int i = 0; i < side; ++i) {
            const double px =
                span.x + span.width * (static_cast<double>(i) / cells);
            const double py =
                span.y + span.height * (static_cast<double>(j) / cells);
            const auto place = layer.to_world(px, py);
            if (!place) return mesh;        // drawn from a coarser tile
            places[static_cast<size_t>(j) * side + i] = *place;
        }
    }
    mesh.anchor = places.front();
    mesh.vertices.reserve(places.size() * 4);
    for (int j = 0; j < side; ++j) {
        for (int i = 0; i < side; ++i) {
            const Point& place = places[static_cast<size_t>(j) * side + i];
            mesh.vertices.push_back(
                static_cast<float>(place.x - mesh.anchor.x));
            mesh.vertices.push_back(
                static_cast<float>(place.y - mesh.anchor.y));
            mesh.vertices.push_back(static_cast<float>(i) / cells);
            mesh.vertices.push_back(static_cast<float>(j) / cells);
        }
    }
    mesh.indices = mesh_indices(cells);
    return mesh;
}

}  // namespace geolabeller::view
