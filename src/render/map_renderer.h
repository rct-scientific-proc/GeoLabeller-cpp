#pragma once

// Drawing the imagery: the shown layers' tiles as textures on meshes.
//
// Every frame the renderer works out which tiles the view shows, draws
// the ones it has, and tells the loader which it wants - most wanted
// first, and said again each frame, so a tile the view has left is never
// read. Until a tile arrives, a coarser picture of the same ground is
// drawn in its place.
//
// A tile's texture is its stored pixels through the group's bands and
// stretch. Brightness, contrast and gamma are applied by the shader, so a
// slider redraws without a read.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "core/display_settings.h"
#include "raster/tile_loader.h"
#include "view/camera.h"
#include "view/pyramid.h"
#include "view/scene.h"

namespace geolabeller::render {

// Where on the window the map is drawn, in framebuffer pixels from the
// window's top-left corner.
struct Viewport {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int window_height = 0;
};

class MapRenderer {
public:
    using SettingsOf =
        std::function<const DisplaySettings&(const view::Layer&)>;

    explicit MapRenderer(raster::TileLoader& loader);
    ~MapRenderer();
    MapRenderer(const MapRenderer&) = delete;
    MapRenderer& operator=(const MapRenderer&) = delete;

    // Texture memory kept before the least recently drawn tiles go.
    void set_budget(size_t bytes) { budget_ = bytes; }

    // A read that failed: the layer, the pixels it was a read of, why.
    struct Failure {
        view::LayerId layer = view::kNoLayer;
        int pixels_version = 0;
        std::string error;
    };

    // Take in the reads that finished. True when any did (draw again).
    // A layer whose data rectangle was measured on the way is added to
    // ``framed``; one any of whose pixels were read, to ``read`` (once a
    // call); a read that failed, to ``failed``.
    bool collect(view::Scene& scene,
                 std::vector<view::LayerId>* framed = nullptr,
                 std::vector<view::LayerId>* read = nullptr,
                 std::vector<Failure>* failed = nullptr);

    // Draw the shown layers and ask for what is missing. ``warm``: layers
    // not in view whose pictures are wanted soon (a cycle's neighbours),
    // read after everything the view itself needs. ``held``: layers whose
    // whole pictures are read after all of that and kept, shown or not
    // (Preload Group).
    void draw(const view::Scene& scene, const view::Camera& camera,
              const SettingsOf& settings, const Viewport& viewport,
              const std::vector<view::LayerId>& warm = {},
              const std::vector<view::LayerId>& held = {});

    // Some tile the view shows is still being read.
    bool waiting() const { return view_missing_ > 0; }

    // Whether the layer's picture holds data at a stored pixel, by the
    // finest tile in memory that covers it; nullopt when none does.
    std::optional<bool> data_at(const view::Layer& layer, double px,
                                double py) const;
    // True once a picture of the whole layer is in memory.
    bool has_picture(const view::Layer& layer) const;
    // ...and that picture is the note of a read that failed.
    bool picture_failed(const view::Layer& layer) const;
    // True while any of the layer's pixels are in memory.
    bool holds(view::LayerId id) const;

    void forget(view::LayerId id);
    void clear();

    struct Stats {
        size_t tiles = 0;
        size_t bytes = 0;
        size_t wanted = 0;      // asked for this frame, not yet read
        size_t drawn = 0;       // tiles drawn this frame
    };
    Stats stats() const { return stats_; }

private:
    struct Tile {
        unsigned texture = 0;
        int width = 0;
        int height = 0;
        bool blank = false;         // every pixel is no data: nothing drawn
        bool failed = false;
        int pixels_version = -1;
        std::vector<std::uint8_t> holes;    // 1 bit a pixel: no data there
        size_t bytes = 0;
        std::uint64_t last_used = 0;
        // The mesh it is drawn on.
        unsigned vao = 0;
        unsigned vbo = 0;
        int placement_version = -1;
        int index_count = 0;
        bool grid = false;
        view::Point anchor;
    };
    struct Pending {
        std::uint64_t id = 0;
        int pixels_version = 0;
        bool fraction = false;
    };
    struct Want {
        int kind = 0;               // 0 whole picture, 1 in view, 2 warm
        double z = 0.0;
        double distance = 0.0;
        raster::TileRequest request;
    };

    void want(std::vector<Want>& wants, const view::Layer& layer,
              const view::TileKey& key, const DisplaySettings& settings,
              int kind, double distance);
    bool current(const Tile* tile, const view::Layer& layer) const;
    Tile* find(const view::TileKey& key);
    const Tile* find(const view::TileKey& key) const;
    bool ready_mesh(Tile& tile, const view::Layer& layer,
                    const view::TileKey& key);
    void draw_tile(Tile& tile, const view::Camera& camera);
    void release(Tile& tile);
    void evict();
    unsigned lut_texture(const DisplaySettings& settings);

    raster::TileLoader& loader_;
    size_t budget_ = size_t{512} << 20;
    std::unordered_map<view::TileKey, Tile, view::TileKeyHash> tiles_;
    std::unordered_map<view::TileKey, Pending, view::TileKeyHash> pending_;
    std::unordered_map<std::uint64_t, view::TileKey> by_request_;
    std::uint64_t next_request_ = 1;
    std::uint64_t frame_ = 0;
    size_t bytes_ = 0;
    size_t view_missing_ = 0;
    Stats stats_;

    unsigned program_ = 0;
    int u_offset_ = -1, u_per_unit_ = -1, u_half_ = -1, u_tile_ = -1,
        u_lut_ = -1, u_use_lut_ = -1;
    unsigned grid_indices_ = 0;
    unsigned quad_indices_ = 0;
    int grid_index_count_ = 0;
    // Lookup tables by what the three channels are set to.
    std::map<std::array<std::array<std::uint8_t, 256>, 3>, unsigned> luts_;
};

}  // namespace geolabeller::render
