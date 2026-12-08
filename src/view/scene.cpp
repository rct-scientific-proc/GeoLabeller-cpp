#include "view/scene.h"

#include <algorithm>
#include <cmath>

#include "core/canonical_path.h"

namespace geolabeller::view {

Layer* Scene::get(LayerId id) {
    const auto found = layers_.find(id);
    return found == layers_.end() ? nullptr : found->second.get();
}

const Layer* Scene::get(LayerId id) const {
    const auto found = layers_.find(id);
    return found == layers_.end() ? nullptr : found->second.get();
}

LayerId Scene::id_of(std::string_view path) const {
    const auto found = by_path_.find(canonical_path(path));
    return found == by_path_.end() ? kNoLayer : found->second;
}

Layer* Scene::by_path(std::string_view path) { return get(id_of(path)); }

const Layer* Scene::by_path(std::string_view path) const {
    return get(id_of(path));
}

double Scene::zone_column(const std::string& group, int width) {
    const double scaled = width * kPixelZoneScale;
    const auto found = zone_groups_.find(group);
    if (found != zone_groups_.end()) {
        found->second.second = std::max(found->second.second, scaled);
        return found->second.first;
    }
    const double origin = zone_next_x_;
    zone_groups_[group] = {origin, scaled};
    zone_next_x_ = origin + scaled + kPixelZoneGroupGap;
    return origin;
}

void Scene::place(Layer& layer) {
    if (place_on_map(layer)) {
        layer.zone = Rect{};
        if (!layer.as_stored) layer.bounds = layer.ground;
    } else {
        // A plain picture: every image of a group at one place in the
        // pixel zone, each group in a column of its own.
        const double x = zone_column(layer.group, layer.width);
        layer.zone = {x, kPixelZoneOriginY - layer.height * kPixelZoneScale,
                      x + layer.width * kPixelZoneScale, kPixelZoneOriginY};
        if (!layer.as_stored) layer.bounds = layer.zone;
    }
    layer.native = layer.native_resolution();
    ++layer.placement_version;
}

Layer& Scene::add(std::string_view path, std::string_view name,
                  std::string_view group, const FileHeader& header,
                  bool visible) {
    const std::string key = canonical_path(path);
    if (Layer* existing = by_path(key)) return *existing;
    auto layer = std::make_unique<Layer>();
    layer->id = next_id_++;
    layer->path = key;
    layer->name = std::string(name);
    layer->group = std::string(group);
    layer->visible = visible;
    layer->z = next_z_;
    next_z_ += 1.0;
    take_header(*layer, header);
    place(*layer);
    Layer& made = *layer;
    by_path_[key] = made.id;
    order_.push_back(made.id);
    if (visible) visible_.insert(made.id);
    layers_[made.id] = std::move(layer);
    ++version_;
    return made;
}

void Scene::remove(LayerId id) {
    const auto found = layers_.find(id);
    if (found == layers_.end()) return;
    by_path_.erase(found->second->path);
    visible_.erase(id);
    order_.erase(std::remove(order_.begin(), order_.end(), id), order_.end());
    stack_.erase(std::remove(stack_.begin(), stack_.end(), id), stack_.end());
    stack_set_.erase(id);
    layers_.erase(found);
    ++version_;
}

void Scene::clear() {
    layers_.clear();
    by_path_.clear();
    order_.clear();
    visible_.clear();
    zone_groups_.clear();
    zone_next_x_ = kPixelZoneOriginX;
    stacked_ = false;
    stack_.clear();
    stack_set_.clear();
    ++version_;
}

void Scene::set_visible(LayerId id, bool visible) {
    Layer* layer = get(id);
    if (layer == nullptr || layer->visible == visible) return;
    layer->visible = visible;
    if (visible) {
        visible_.insert(id);
    } else {
        visible_.erase(id);
    }
    ++version_;
}

std::vector<const Layer*> Scene::drawn() const {
    std::vector<const Layer*> shown;
    shown.reserve(visible_.size());
    for (const LayerId id : visible_) {
        if (const Layer* layer = get(id)) shown.push_back(layer);
    }
    std::sort(shown.begin(), shown.end(),
              [](const Layer* a, const Layer* b) { return a->z < b->z; });
    return shown;
}

void Scene::set_group(LayerId id, std::string_view group) {
    Layer* layer = get(id);
    if (layer == nullptr || layer->group == group) return;
    layer->group = std::string(group);
    if (!layer->placeable) place(*layer);
    ++version_;
}

void Scene::rehead(LayerId id, const FileHeader& header) {
    Layer* layer = get(id);
    if (layer == nullptr) return;
    take_header(*layer, header);
    layer->data_fraction.reset();
    layer->fraction_level = kNoFraction;
    place(*layer);
    ++layer->pixels_version;
    ++version_;
}

bool Scene::relocate(LayerId id, std::string_view new_path) {
    Layer* layer = get(id);
    const std::string key = canonical_path(new_path);
    if (layer == nullptr) return false;
    if (key == layer->path) return true;
    if (by_path_.count(key) != 0) return false;
    by_path_.erase(layer->path);
    layer->path = key;
    by_path_[key] = id;
    ++layer->pixels_version;
    ++version_;
    return true;
}

void Scene::raise(LayerId id) {
    Layer* layer = get(id);
    if (layer == nullptr) return;
    layer->z = next_z_;
    next_z_ += 1.0;
    ++version_;
}

void Scene::set_draw_order(const std::vector<LayerId>& top_to_bottom) {
    double z = 0.0;
    for (const LayerId id : top_to_bottom) {
        if (Layer* layer = get(id)) layer->z = z;
        z += 1.0;
    }
    next_z_ = z;
    ++version_;
}

void Scene::pixels_changed(LayerId id) {
    Layer* layer = get(id);
    if (layer == nullptr) return;
    ++layer->pixels_version;
    layer->data_fraction.reset();
    layer->fraction_level = kNoFraction;
    ++version_;
}

double Scene::stack_as_stored(const std::vector<LayerId>& ids) {
    if (stacked_) unstack();
    stacked_ = true;
    // The first image's top at 0, each of the rest below the one before.
    double north = 0.0;
    for (const LayerId id : ids) {
        Layer* layer = get(id);
        if (layer == nullptr || layer->width <= 0 || layer->height <= 0 ||
            stack_set_.count(id) != 0) {
            continue;       // unreadable: left out, and left as it was
        }
        layer->as_stored = true;
        const double w = layer->width * kPixelZoneScale;
        const double h = layer->height * kPixelZoneScale;
        const double south = north - h;
        layer->bounds = {kPixelZoneOriginX, south, kPixelZoneOriginX + w,
                         north};
        layer->native = kPixelZoneScale;
        ++layer->placement_version;
        stack_.push_back(id);
        stack_set_.insert(id);
        north = south - kWaterfallGap;
    }
    ++version_;
    return -north;
}

void Scene::unstack() {
    for (const LayerId id : stack_) {
        Layer* layer = get(id);
        if (layer == nullptr) continue;
        layer->as_stored = false;
        layer->bounds = layer->placeable ? layer->ground : layer->zone;
        layer->native = layer->native_resolution();
        ++layer->placement_version;
    }
    stack_.clear();
    stack_set_.clear();
    stacked_ = false;
    ++version_;
}

std::vector<LayerId> Scene::in_view(const Rect& view) const {
    std::vector<LayerId> found;
    for (const LayerId id : order_) {
        const Layer* layer = get(id);
        if (layer != nullptr && !layer->bounds.empty() &&
            layer->bounds.intersects(view)) {
            found.push_back(id);
        }
    }
    return found;
}

LayerId Scene::topmost_at(double wx, double wy, const DataAt& data_at) const {
    const Layer* on_data = nullptr;
    const Layer* in_box = nullptr;
    for (const LayerId id : visible_) {
        const Layer* layer = get(id);
        if (layer == nullptr || !layer->bounds.contains(wx, wy)) continue;
        if (in_box == nullptr || layer->z > in_box->z) in_box = layer;
        const auto pixel = layer->to_pixel(wx, wy);
        if (!pixel || !layer->holds_pixel(pixel->x, pixel->y)) continue;
        if (data_at) {
            // A picture in memory that shows no data there: looked through
            // to the layer below. No picture to ask: taken to hold it.
            const auto known = data_at(*layer, pixel->x, pixel->y);
            if (known && !*known) continue;
        }
        if (on_data == nullptr || layer->z > on_data->z) on_data = layer;
    }
    if (on_data != nullptr) return on_data->id;
    return in_box != nullptr ? in_box->id : kNoLayer;
}

LayerId Scene::nearest_to(double wx, double wy) const {
    const Layer* nearest = nullptr;
    double best = 0.0;
    for (const LayerId id : visible_) {
        const Layer* layer = get(id);
        if (layer == nullptr || layer->bounds.empty()) continue;
        const Rect& box = layer->bounds;
        const double dx = std::max({box.west - wx, 0.0, wx - box.east});
        const double dy = std::max({box.south - wy, 0.0, wy - box.north});
        const double distance = std::hypot(dx, dy);
        if (nearest == nullptr || distance < best ||
            (distance == best && layer->z > nearest->z)) {
            nearest = layer;
            best = distance;
        }
    }
    return nearest != nullptr ? nearest->id : kNoLayer;
}

std::optional<Rect> Scene::extent(bool only_visible) const {
    std::optional<Rect> box;
    for (const LayerId id : order_) {
        const Layer* layer = get(id);
        if (layer == nullptr || layer->bounds.empty()) continue;
        if (only_visible && !layer->visible) continue;
        box = box ? box->united(layer->bounds) : layer->bounds;
    }
    return box;
}

}  // namespace geolabeller::view
