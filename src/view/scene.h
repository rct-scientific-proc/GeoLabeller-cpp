#pragma once

// Every image on the map: which are shown, in what order they are drawn,
// and where each lies - on the map, in the pixel zone, or stacked as
// stored while Waterfall lasts.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/file_header.h"
#include "view/layer.h"

namespace geolabeller::view {

class Scene {
public:
    // A layer for ``path`` (canonical), drawn above those already there.
    // The layer already there for that path, unchanged, if there is one.
    Layer& add(std::string_view path, std::string_view name,
               std::string_view group, const FileHeader& header,
               bool visible);
    void remove(LayerId id);
    void clear();

    Layer* get(LayerId id);
    const Layer* get(LayerId id) const;
    Layer* by_path(std::string_view path);
    const Layer* by_path(std::string_view path) const;
    LayerId id_of(std::string_view path) const;
    // In the order they were added.
    const std::vector<LayerId>& order() const { return order_; }
    size_t size() const { return order_.size(); }
    bool empty() const { return order_.empty(); }

    void set_visible(LayerId id, bool visible);
    size_t visible_count() const { return visible_.size(); }
    const std::unordered_set<LayerId>& visible() const { return visible_; }
    // The layers shown, lowest first.
    std::vector<const Layer*> drawn() const;

    // The layer is filed under another group: a plain picture moves to
    // that group's column.
    void set_group(LayerId id, std::string_view group);
    // The file's header changed (found elsewhere, cropped): placed again.
    void rehead(LayerId id, const FileHeader& header);
    // Re-key the layer to another path (the file was found elsewhere).
    bool relocate(LayerId id, std::string_view new_path);
    // Drawn above every other layer.
    void raise(LayerId id);
    // The rows of the Layers panel were moved: the layers are drawn in
    // its order, the bottom row on top.
    void set_draw_order(const std::vector<LayerId>& top_to_bottom);
    // The pixels must be read again (other bands, another stretch).
    void pixels_changed(LayerId id);

    // -- Waterfall ---------------------------------------------------------
    // Lay the layers out as stored, one below the other in the order
    // given, all with one left edge. A layer on the map is shown raw
    // meanwhile; its georeferencing is kept. The height of the stack.
    double stack_as_stored(const std::vector<LayerId>& ids);
    // Everything back where it was.
    void unstack();
    bool stacked() const { return stacked_; }
    bool in_stack(LayerId id) const { return stack_set_.count(id) != 0; }
    const std::vector<LayerId>& stack() const { return stack_; }

    // -- questions ---------------------------------------------------------
    // Every layer, shown or not, whose bounds meet ``view``; as added.
    std::vector<LayerId> in_view(const Rect& view) const;

    // Whether the layer's picture holds data at a stored pixel, when a
    // picture in memory can say.
    using DataAt =
        std::function<std::optional<bool>(const Layer&, double, double)>;
    // The layer a click at a place lands on: the highest shown layer
    // whose image holds the place and draws data there; else the highest
    // whose bounds hold it; else none.
    LayerId topmost_at(double wx, double wy, const DataAt& data_at = {}) const;
    // The shown layer nearest a place that is on none (for the readout).
    LayerId nearest_to(double wx, double wy) const;

    // The box round the layers (every one, or those shown).
    std::optional<Rect> extent(bool only_visible = false) const;

    // Counted up on every change the drawing has to follow.
    std::uint64_t version() const { return version_; }

private:
    void place(Layer& layer);
    double zone_column(const std::string& group, int width);

    std::unordered_map<LayerId, std::unique_ptr<Layer>> layers_;
    std::unordered_map<std::string, LayerId> by_path_;
    std::vector<LayerId> order_;
    std::unordered_set<LayerId> visible_;
    LayerId next_id_ = 1;
    double next_z_ = 1.0;
    std::uint64_t version_ = 0;

    // Group -> (left edge, widest picture) of its column in the pixel zone.
    std::map<std::string, std::pair<double, double>> zone_groups_;
    double zone_next_x_ = kPixelZoneOriginX;

    bool stacked_ = false;
    std::vector<LayerId> stack_;
    std::unordered_set<LayerId> stack_set_;
};

}  // namespace geolabeller::view
