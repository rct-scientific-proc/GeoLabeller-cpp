// Session: the modes, and the cycles that step through a group's images -
// Cycle, View Cycle, Labeled Cycle, Object Cycle and Waterfall - with their
// stops at objects other images labelled.

#include <algorithm>
#include <cmath>
#include <tuple>

#include "view/session.h"

namespace geolabeller::view {

namespace {

constexpr const char* kStopsKey = "cycle/stop_at_objects";
constexpr const char* kLinkStopKey = "cycle/link_to_stop";
// Images read ahead either side of the one a cycle is on.
constexpr int kPrefetchRadius = 1;

constexpr Mode kStepCycleModes[] = {Mode::Cycle, Mode::ViewCycle,
                                    Mode::Waterfall, Mode::LabeledCycle,
                                    Mode::ObjectCycle};

constexpr const char* kObjectCycleHow =
    "Object Cycle: point at a linked label and press Shift+O, or right-click "
    "it > Cycle This Object's Images";

template <typename T>
bool holds(const std::vector<T>& values, const T& value) {
    return std::find(values.begin(), values.end(), value) != values.end();
}

template <typename T>
int index_of(const std::vector<T>& values, const T& value) {
    const auto found = std::find(values.begin(), values.end(), value);
    return found == values.end() ? -1
                                 : static_cast<int>(found - values.begin());
}

MapBounds as_bounds(const Rect& rect) {
    return {rect.west, rect.south, rect.east, rect.north};
}

// ``queue`` less ``id``, and ``index`` moved to keep its image - or, when
// that is the image removed, moved to the next the run would have shown
// (the one before it when it was the last). True when the current went.
bool without(std::vector<LayerId>& queue, int& index, LayerId id) {
    const int position = index_of(queue, id);
    queue.erase(std::remove(queue.begin(), queue.end(), id), queue.end());
    if (queue.empty()) {
        const bool current = position == index;
        index = -1;
        return current;
    }
    if (position < index) {
        --index;
        return false;
    }
    if (position > index) return false;
    index = std::max(0, index - 1);
    return true;
}

}  // namespace

// -- the mode ---------------------------------------------------------------------

void Session::set_mode(Mode mode) {
    if (mode == mode_) {
        // A mode's key pressed in the mode: a stray key mid-run must not
        // throw the place away, but at the end of a run - or with another
        // group selected - it means "go".
        if (mode == Mode::Waterfall && scene_.stacked() &&
            tree_.selected_group_is_bottom_level() ==
                std::optional<bool>(false)) {
            say("Waterfall needs a bottom-level group (no sub-groups) - the "
                "current one is kept",
                5000);
            return;
        }
        if (repeat_starts_a_new_cycle(mode)) {
            const bool from_the_top = cycle_at_end_;
            if (from_the_top && view_cycle_runs_again()) {
                restart_from_the_top();
                return;
            }
            suspend_cycle();
            // Starting over - not resuming the end just reached.
            if (from_the_top) cycle_parked_.erase(mode);
            start_step_cycle(mode);
        }
        return;
    }
    const bool was_waterfall = scene_.stacked();
    const Mode left = mode_;
    // Where a cycle is, for a Waterfall entered from it - read before the
    // cycle is parked.
    const LayerId image = cycle_image();

    // Switching modes ends a measurement in progress; chain linking only
    // makes sense while labels can be clicked; a move and a box link wait
    // for a click in the mode they were asked in. A pending "Link with"
    // is kept: Pan is the way to drag the map to a partner out of view.
    clear_ruler();
    if (!is_labelling(mode) && chain_active_) set_chain_link(false);
    end_move();
    if (box_anchor_ != 0) end_box_link();
    mode_ = mode;
    pan_active_ = false;
    right_pan_ = false;
    ruler_dragging_ = false;

    // Leaving a cycle parks it, whatever comes next - another cycle mode
    // included.
    suspend_cycle();
    if (is_step_cycle(left)) clear_status();
    if (was_waterfall && mode != Mode::Waterfall) leave_waterfall(mode, image);
    if (is_step_cycle(mode)) start_step_cycle(mode, image);
    touch();
}

void Session::start_step_cycle(Mode mode, LayerId start_at) {
    switch (mode) {
        case Mode::Cycle: start_cycle(); break;
        case Mode::ViewCycle: start_view_cycle(); break;
        case Mode::ObjectCycle: start_object_cycle_mode(); break;
        case Mode::Waterfall: start_waterfall(start_at); break;
        case Mode::LabeledCycle: start_labeled_cycle(); break;
        default: break;
    }
}

LayerId Session::cycle_image() const {
    if (cycle_index_ >= 0 &&
        cycle_index_ < static_cast<int>(cycle_layers_.size())) {
        return cycle_layers_[static_cast<size_t>(cycle_index_)];
    }
    for (const Mode parked_mode : kStepCycleModes) {
        const auto parked = cycle_parked_.find(parked_mode);
        if (parked == cycle_parked_.end()) continue;
        const auto& [queue, index] = parked->second;
        if (index >= 0 && index < static_cast<int>(queue.size())) {
            return queue[static_cast<size_t>(index)];
        }
    }
    return kNoLayer;
}

std::optional<std::pair<int, int>> Session::cycle_position() const {
    if (cycle_layers_.empty() || cycle_index_ < 0) return std::nullopt;
    // The queue is walked from its end to its start, so the index counts
    // down and the position up.
    const int count = static_cast<int>(cycle_layers_.size());
    return std::make_pair(count - cycle_index_, count);
}

std::pair<const char*, const char*> Session::cycle_scope() const {
    switch (mode_) {
        case Mode::ViewCycle: return {"view cycle", "V"};
        case Mode::LabeledCycle: return {"labeled images", "Shift+C"};
        case Mode::ObjectCycle: return {"object", "Shift+O"};
        case Mode::Waterfall: return {"waterfall", "W"};
        default: return {"group", "C"};
    }
}

void Session::show_cycle_status(const char* prefix) {
    if (prefix == nullptr) {
        const Mode mode = cycle_mode_.value_or(Mode::Cycle);
        prefix = mode == Mode::ViewCycle      ? "View Cycle"
                 : mode == Mode::LabeledCycle ? "Labeled Cycle"
                 : mode == Mode::ObjectCycle  ? "Object Cycle"
                 : mode == Mode::Waterfall    ? "Waterfall"
                                              : "Cycle mode";
    }
    const int count = static_cast<int>(cycle_layers_.size());
    say(std::string(prefix) + ": Layer " +
            std::to_string(count - cycle_index_) + "/" +
            std::to_string(count) + stop_status() +
            " - Space=next, Ctrl+Space=prev",
        0);
}

// -- Waterfall's layout -------------------------------------------------------------

void Session::leave_waterfall(Mode mode, LayerId focus) {
    // Undo the raw layout and keep the place: the view goes to the
    // geography of the image the run was on, which stays switched on, and
    // a cycle started next opens on that image.
    unstack_waterfall();
    if (focus == kNoLayer || scene_.get(focus) == nullptr) return;
    zoom_to_layer(focus);
    const std::vector<LayerId> group = tree_.layers_in_selected_group();
    const int at = index_of(group, focus);
    if (at < 0) return;
    cycle_parked_[Mode::Cycle] = {group, at};
    std::vector<LayerId> queue;
    if (mode == Mode::ViewCycle) {
        const std::vector<LayerId> seen = scene_.in_view(camera_.bounds());
        const std::unordered_set<LayerId> on_screen(seen.begin(), seen.end());
        for (const LayerId id : group) {
            if (on_screen.count(id) != 0) queue.push_back(id);
        }
    } else if (mode == Mode::LabeledCycle) {
        queue = labeled_layers(group);
    } else {
        return;
    }
    const int in_queue = index_of(queue, focus);
    if (in_queue >= 0) cycle_parked_[mode] = {queue, in_queue};
}

void Session::stack_waterfall(const std::vector<LayerId>& ids) {
    // One image shown at a time: the images of the group the user has
    // switched on go off until the mode is left.
    std::vector<LayerId> shown;
    for (const LayerId id : ids) {
        const Layer* layer = scene_.get(id);
        if (layer != nullptr && layer->visible) shown.push_back(id);
    }
    waterfall_hid_.clear();
    for (const LayerId id : shown) {
        // The user's: one a cycle switched on is the cycle's to hide.
        if (cycle_turned_on_.count(id) == 0) waterfall_hid_.push_back(id);
    }
    set_layers_visible(shown, false);
    waterfall_group_ = ids;
    scene_.stack_as_stored(ids);
    markers_stale_ = true;
    touch();
}

void Session::unstack_waterfall() {
    scene_.unstack();
    std::vector<LayerId> back;
    for (const LayerId id : waterfall_hid_) {
        if (scene_.get(id) != nullptr) back.push_back(id);
    }
    waterfall_hid_.clear();
    waterfall_group_.clear();
    if (!back.empty()) {
        set_layers_visible(back, true);
        // The user's again, though the run switched them on in turn.
        for (const LayerId id : back) cycle_turned_on_.erase(id);
    }
    markers_stale_ = true;
    touch();
}

bool Session::waterfall_go_to(LayerId id) {
    // Waterfall shows one image of its run at a time, each in a place of
    // its own: to show something on another image of the run, the run goes
    // to that image, as Space would.
    if (mode_ != Mode::Waterfall) return false;
    const int index = index_of(cycle_layers_, id);
    if (index < 0) return false;
    if (id != cycle_shown_) {
        cycle_at_end_ = false;
        cycle_index_ = index;
        cycle_show(id);
        show_cycle_status();
    }
    return true;
}

// -- parking and resuming -------------------------------------------------------------

bool Session::repeat_starts_a_new_cycle(Mode mode) const {
    if (!is_step_cycle(mode)) return false;
    if (cycle_layers_.empty() || cycle_index_ < 0 || cycle_at_end_) return true;
    // The selected GROUP is compared, not the queue: a View Cycle's queue
    // is the part of the group that was on screen, and differs on nearly
    // every step. No group selected is not a request for a different one.
    const std::vector<LayerId> selected = tree_.layers_in_selected_group();
    return !selected.empty() && selected != cycle_group_;
}

void Session::suspend_cycle() {
    // Warmed neighbours are only worth their memory inside the cycle, and
    // the marking of "this image's labels" goes with it too.
    warm_.clear();
    set_active_image(kNoLayer);
    // A detour comes back to the stop it left - kept through a second
    // leave on the way, taken by the next image shown.
    if (stop_index_ >= 0 && stop_index_ < static_cast<int>(stops_.size())) {
        stop_resume_ = std::make_pair(
            cycle_shown_,
            std::optional<std::string>(
                stops_[static_cast<size_t>(stop_index_)].obj->object_id));
    } else if (at_whole_view()) {
        stop_resume_ =
            std::make_pair(cycle_shown_, std::optional<std::string>());
    }
    stops_.clear();
    stop_index_ = -1;
    stop_scale_set_.reset();
    // Out of the cycle, the Class box is the user's own again.
    restore_own_class();
    cycle_direction_ = -1;
    if (!cycle_layers_.empty() && cycle_index_ >= 0 && cycle_mode_) {
        // Each mode parks its own run. A finished View Cycle is not
        // parked: coming back to it means the next area, not the end of
        // the last one.
        if (!(*cycle_mode_ == Mode::ViewCycle && cycle_at_end_)) {
            cycle_parked_[*cycle_mode_] = {cycle_layers_, cycle_index_};
        }
    }
    cycle_layers_.clear();
    cycle_group_.clear();
    cycle_mode_.reset();
    cycle_index_ = -1;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    group_label_.clear();
    touch();
}

void Session::forget_cycle() {
    // The layers are gone (a new or opened project): nothing to park.
    cycle_layers_.clear();
    cycle_group_.clear();
    cycle_mode_.reset();
    cycle_index_ = -1;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    cycle_direction_ = -1;
    cycle_shown_ = kNoLayer;
    cycle_turned_on_.clear();
    cycle_parked_.clear();
    cycle_current_removed_ = false;
    waterfall_group_.clear();
    waterfall_hid_.clear();
    stops_.clear();
    stop_index_ = -1;
    stop_scale_set_.reset();
    stop_resume_.reset();
    object_cycle_object_.clear();
    object_cycle_start_.reset();
    object_cycle_views_.clear();
    class_switched_ = false;
}

std::optional<int> Session::parked_index(const std::vector<LayerId>& layers,
                                         Mode mode) {
    // Only into the identical queue: change the group, or load a layer
    // into it, and the parked place no longer refers to the same run. The
    // park is taken: it lives from one leave to the next start.
    const auto parked = cycle_parked_.find(mode);
    if (parked == cycle_parked_.end()) return std::nullopt;
    const std::vector<LayerId> queue = std::move(parked->second.first);
    const int index = parked->second.second;
    cycle_parked_.erase(parked);
    if (queue != layers || index < 0 ||
        index >= static_cast<int>(layers.size())) {
        return std::nullopt;
    }
    return index;
}

// -- showing an image ---------------------------------------------------------------

void Session::cycle_show(LayerId id) {
    const Layer* layer = scene_.get(id);
    if (layer == nullptr) {
        forget_cycled_layer(id);
        return;
    }
    // Only an image the cycle itself switched on is hidden - one the user
    // had on already is theirs to keep.
    const LayerId previous = cycle_shown_;
    if (previous != kNoLayer && previous != id &&
        cycle_turned_on_.count(previous) != 0) {
        set_layer_visible(previous, false);
        cycle_turned_on_.erase(previous);
    }
    if (!layer->visible) cycle_turned_on_.insert(id);
    set_layer_visible(id, true);
    cycle_shown_ = id;
    // Its labels are marked: where images overlap, the neighbours' labels
    // lie over this one and nothing else says which are its.
    set_active_image(id);
    if (cycle_mode_ == Mode::ObjectCycle) {
        // The object's own view is the marker drawn for it here.
        const auto view = object_cycle_views_.find(id);
        if (view != object_cycle_views_.end() && view->second) {
            preferred_[object_cycle_object_] = *view->second;
            markers_stale_ = true;
        }
    }
    cycle_zoom_to(id);
}

void Session::cycle_zoom_to(LayerId id) {
    // A measurement belongs to the image it was taken on.
    clear_ruler();
    stops_ = stops_for(id);
    const auto resume = stop_resume_;
    stop_resume_.reset();
    if (!stops_.empty()) {
        // Arriving backwards: its whole-image look, else its last stop.
        stop_index_ = cycle_direction_ < 0 ? 0 : last_stop_index();
        if (resume && resume->first == id) {
            if (!resume->second) stop_index_ = last_stop_index();
            for (size_t i = 0; i < stops_.size(); ++i) {
                if (resume->second &&
                    stops_[i].obj->object_id == *resume->second) {
                    stop_index_ = static_cast<int>(i);
                }
            }
        }
        go_to_stop(id);
    } else {
        stop_index_ = -1;
        stop_scale_set_.reset();
        restore_own_class();
        zoom_to_layer(id);
    }
    prefetch_cycle_neighbours();
}

void Session::prefetch_cycle_neighbours() {
    warm_.clear();
    if (cycle_layers_.empty() || cycle_index_ < 0) return;
    // Nearest first, and the direction of travel ahead of the other, so
    // the likelier image is the one already reading when the next key
    // lands.
    for (int radius = 1; radius <= kPrefetchRadius; ++radius) {
        const int first = cycle_direction_ < 0 ? -radius : radius;
        for (const int offset : {first, -first}) {
            const int index = cycle_index_ + offset;
            if (index >= 0 && index < static_cast<int>(cycle_layers_.size())) {
                warm_.push_back(cycle_layers_[static_cast<size_t>(index)]);
            }
        }
    }
}

// -- stops at objects other images labelled -------------------------------------------

bool Session::stops_enabled() const { return settings_.flag(kStopsKey, false); }

bool Session::link_to_stop() const { return settings_.flag(kLinkStopKey, true); }

void Session::set_link_to_stop(bool on) {
    settings_.set_flag(kLinkStopKey, on);
    touch();
}

void Session::set_stops_enabled(bool on) {
    settings_.set_flag(kStopsKey, on);
    touch();
    // Mid-run, the image shown takes the switch at once.
    if (!is_step_cycle(mode_) || cycle_shown_ == kNoLayer ||
        cycle_index_ < 0 ||
        cycle_index_ >= static_cast<int>(cycle_layers_.size())) {
        return;
    }
    if (cycle_mode_ == Mode::ObjectCycle) {
        refresh_object_cycle();
        if (cycle_index_ < 0 ||
            cycle_index_ >= static_cast<int>(cycle_layers_.size())) {
            return;
        }
        cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    } else {
        // At its first stop, whichever way the run last moved.
        cycle_direction_ = -1;
        cycle_zoom_to(cycle_shown_);
        // Stops to see on the final image: not the end yet.
        if (stop_index_ >= 0) cycle_at_end_ = false;
    }
    show_cycle_status();
}

const ObjectIndex& Session::known_objects() {
    // Every object's place, built again only when the project has changed
    // since.
    if (!object_index_ || object_index_serial_ != edit_serial_) {
        if (object_index_epoch_ != project_epoch_) {
            // Another project: what was on which image's data is asked
            // again (it holds from one run to the next).
            stop_data_.clear();
            covering_.reset();
            object_index_epoch_ = project_epoch_;
        }
        object_index_ = ObjectIndex::of(project_);
        object_index_serial_ = edit_serial_;
    }
    return *object_index_;
}

bool Session::on_data(const Layer& layer, const KnownObject& object, double x,
                      double y) {
    // Asked of the picture in memory when there is one, else of the file -
    // once a run.
    const auto key = std::make_pair(layer.id, object.object_id);
    const auto known = stop_data_.find(key);
    if (known != stop_data_.end()) return known->second;
    bool has = false;
    const auto pixel = layer.to_pixel(x, y);
    if (pixel && layer.holds_pixel(pixel->x, pixel->y)) {
        std::optional<bool> seen;
        if (data_at_) seen = data_at_(layer, pixel->x, pixel->y);
        if (seen) {
            has = *seen;
        } else if (data_in_file_) {
            has = data_in_file_(layer, pixel->x, pixel->y);
        } else {
            has = true;         // nobody to ask: its rectangle is its data
        }
    }
    stop_data_[key] = has;
    return has;
}

std::vector<Stop> Session::stops_for(LayerId id) {
    if (!stops_enabled()) return {};
    const Layer* layer = scene_.get(id);
    if (layer == nullptr || layer->bounds.empty()) return {};
    if (!layer->geo()) return stops_as_stored(*layer);
    const ObjectIndex& index = known_objects();
    const MapBounds bounds = as_bounds(layer->bounds);
    if (cycle_mode_ == Mode::ObjectCycle) {
        const ObjectPtr object = index.by_id(object_cycle_object_);
        if (!object) return {};
        std::optional<LabelId> view;
        const auto found = object_cycle_views_.find(id);
        if (found != object_cycle_views_.end()) view = found->second;
        const auto place = view ? object->place_of(*view) : std::nullopt;
        Stop stop;
        stop.obj = object;
        stop.x = x_on(bounds, layer->wraps, place ? place->x : object->x);
        stop.y = place ? place->y : object->y;
        stop.labelled_here = view.has_value();
        return {stop};
    }
    const Layer& here = *layer;
    return stops_on(index, bounds, layer->wraps, layer->path,
                    [this, &here](const KnownObject& object, double x,
                                  double y) {
                        return on_data(here, object, x, y);
                    });
}

std::vector<Stop> Session::stops_as_stored(const Layer& layer) {
    // The same objects as on the map - found by the image's ground there -
    // each put where the file's georeferencing has its ground among the
    // stored pixels, its clump too: the stored rows may lie turned to the
    // map, so the spread is measured as shown. An image without
    // georeferencing has no ground, and no stops.
    if (!layer.placeable || layer.ground.empty()) return {};
    const double west = layer.bounds.west;
    const double north = layer.bounds.north;
    const Layer& here = layer;
    const ToImage to_image = [&here, west, north](
                                 double x, double y) -> std::optional<MapPoint> {
        const LatLon place = to_lonlat(MapPoint{x, y});
        const auto pixel = here.latlon_to_pixel(place.lat, place.lon);
        if (!pixel || !std::isfinite((*pixel)[0]) ||
            !std::isfinite((*pixel)[1])) {
            return std::nullopt;
        }
        return MapPoint{west + (*pixel)[0] * kPixelZoneScale,
                        north - (*pixel)[1] * kPixelZoneScale};
    };
    return stops_on(known_objects(), as_bounds(layer.ground), layer.wraps,
                    layer.path,
                    [this, &here](const KnownObject& object, double x,
                                  double y) {
                        return on_data(here, object, x, y);
                    },
                    to_image);
}

std::optional<double> Session::map_metres_per_unit(const Layer& layer) const {
    // Map metres across one scene unit of an image shown as stored - by a
    // pixel at its middle. The zoom kept at stops is the map's, so one
    // chosen in Cycle holds in Waterfall and back.
    if (layer.width <= 0 || layer.height <= 0) return std::nullopt;
    const double mx = layer.width / 2.0;
    const double my = layer.height / 2.0;
    const auto here = layer.pixel_to_latlon(mx, my);
    const auto across = layer.pixel_to_latlon(mx + 1.0, my);
    const auto down = layer.pixel_to_latlon(mx, my + 1.0);
    if (!here || !across || !down) return std::nullopt;
    const MapPoint a = to_mercator(*here);
    const MapPoint b = to_mercator(*across);
    const MapPoint c = to_mercator(*down);
    // Neighbouring pixels either side of 180 degrees are a step apart, not
    // a world.
    const auto step = [](double from, double to) {
        return std::remainder(to - from, kWorldWidth);
    };
    const double pixel = std::sqrt(std::hypot(step(a.x, b.x), b.y - a.y) *
                                   std::hypot(step(a.x, c.x), c.y - a.y));
    if (!(pixel > 0.0)) return std::nullopt;
    return pixel / kPixelZoneScale;
}

double Session::stop_floor(const Layer& layer) const {
    // Scene units a screen pixel at a stop: the user's own zoom at a stop
    // before, else kStopPixels of the image across the view.
    if (stop_zoom_) {
        if (layer.geo()) return *stop_zoom_;
        if (const auto metres = map_metres_per_unit(layer)) {
            return *stop_zoom_ / *metres;
        }
    }
    const double pixel = layer.bounds.width() / std::max(1, layer.width);
    return kStopPixels * pixel /
           std::max(1.0, std::min(camera_.width(), camera_.height()));
}

std::optional<int> Session::whole_view_index() const {
    // One past the last stop: the whole-image look that follows an
    // image's objects. None on an image without stops, or in Object Cycle.
    if (stops_.empty() || cycle_mode_ == Mode::ObjectCycle) return std::nullopt;
    return static_cast<int>(stops_.size());
}

bool Session::at_whole_view() const {
    const auto whole = whole_view_index();
    return whole && stop_index_ == *whole;
}

int Session::last_stop_index() const {
    const auto whole = whole_view_index();
    return whole ? *whole : static_cast<int>(stops_.size()) - 1;
}

bool Session::classes_as_found(const KnownObject& object) {
    // Whether the object's labels still have the classes it was found
    // with, the most common the same.
    std::map<std::string, int> counts;
    for (const LabelId member : project_.object_label_ids(object.object_id)) {
        if (const auto found = project_.find_label(member)) {
            ++counts[found.label->class_name];
        }
    }
    std::set<std::string> names;
    int most = 0;
    for (const auto& [name, count] : counts) {
        names.insert(name);
        most = std::max(most, count);
    }
    const auto own = counts.find(object.class_name);
    return names == object.classes &&
           (own == counts.end() ? 0 : own->second) == most;
}

const Stop* Session::current_stop() {
    // The stop the run is at - its object as the project has it now: a
    // class renamed or a label re-classed since the image was shown would
    // otherwise leave the stop on the old class.
    if (stop_index_ < 0 || stop_index_ >= static_cast<int>(stops_.size())) {
        return nullptr;
    }
    Stop& stop = stops_[static_cast<size_t>(stop_index_)];
    if (!classes_as_found(*stop.obj)) {
        if (const ObjectPtr fresh = known_objects().by_id(stop.obj->object_id)) {
            stop.obj = fresh;
        }
    }
    return &stop;
}

void Session::go_to_stop(LayerId id) {
    if (id == kNoLayer) id = cycle_shown_;
    const Layer* layer = scene_.get(id);
    if (layer == nullptr) return;
    if (at_whole_view()) {
        // After the image's objects, one more Space frames the whole
        // image, to look for anything the stops kept out of sight. Its
        // zoom is no zoom at a stop, so nothing is learned from it.
        stop_scale_set_.reset();
        restore_own_class();
        zoom_to_layer(id);
        return;
    }
    const Stop* stop = current_stop();
    if (stop == nullptr) return;
    const MapBounds window =
        stop_window(*stop, stop_floor(*layer),
                    static_cast<int>(camera_.width()),
                    static_cast<int>(camera_.height()));
    zoom_to_world({window.west, window.south, window.east, window.north});
    stop_scale_set_ = camera_.scale();
    follow_object_class(*stop->obj);
}

void Session::follow_object_class(const KnownObject& object) {
    // At a stop the Class box takes the object's class: a label placed
    // there is of the object. For a class the project no longer has, the
    // box is the user's own.
    const std::string& name = object.class_name;
    if (name.empty() || !holds(project_.classes, name)) {
        restore_own_class();
        return;
    }
    if (current_class_ != name) set_class_by_cycle(name);
    class_switched_ = name != own_class_;
}

void Session::restore_own_class() {
    // Away from an object, the box is the user's own class again, so
    // something else spotted there is not labelled as the last object.
    if (!class_switched_) return;
    class_switched_ = false;
    if (!holds(project_.classes, own_class_)) {
        // The user's class went meanwhile: the box falls back to the
        // first, as it does when the class it shows goes.
        own_class_ = project_.classes.empty() ? std::string()
                                              : project_.classes.front();
    }
    if (!own_class_.empty() && current_class_ != own_class_) {
        set_class_by_cycle(own_class_);
    }
}

void Session::learn_stop_zoom() {
    // Leaving a stop: a zoom the user changed there is how close they like
    // to look - the stops after take it.
    if (stop_index_ < 0 || !stop_scale_set_ || !(*stop_scale_set_ > 0.0)) {
        return;
    }
    double now = camera_.scale();
    if (!(now > 0.0) ||
        std::abs(now - *stop_scale_set_) <= 0.02 * *stop_scale_set_) {
        return;
    }
    const Layer* layer = scene_.get(cycle_shown_);
    if (layer != nullptr && !layer->geo()) {
        // Kept as the map's metres, whichever mode it was set in.
        const auto metres = map_metres_per_unit(*layer);
        if (!metres) return;
        now *= *metres;
    }
    stop_zoom_ = now;
}

bool Session::step_stop(int step) {
    learn_stop_zoom();
    const int index = stop_index_ + step;
    if (stop_index_ < 0 || index < 0 || index > last_stop_index()) return false;
    cycle_direction_ = -step;
    stop_index_ = index;
    // Back off the final image's last stop: no longer at the end.
    cycle_at_end_ = false;
    go_to_stop();
    show_cycle_status();
    return true;
}

std::string Session::stop_status() const {
    if (at_whole_view()) {
        return " - the whole image, for anything the stops missed";
    }
    if (stop_index_ < 0 || stop_index_ >= static_cast<int>(stops_.size())) {
        return {};
    }
    const Stop& stop = stops_[static_cast<size_t>(stop_index_)];
    if (cycle_mode_ == Mode::ObjectCycle) {
        return stop.labelled_here ? "" : " - not labelled on this image yet";
    }
    const size_t others = stop.obj->paths.size();
    return " - object " + std::to_string(stop_index_ + 1) + "/" +
           std::to_string(stops_.size()) + ": " + stop.obj->name +
           ", labelled on " + std::to_string(others) + " other image" +
           (others == 1 ? "" : "s");
}

void Session::link_to_stop_object(LabelId label_id,
                                  std::string_view image_path) {
    // A label just placed at a stop joins the stop's object - when the
    // switch is on, the label is on the image the run is at, the object is
    // not labelled there already, and the classes agree. Its own undo
    // step, after the placement's: Ctrl+Z unlinks and keeps the label.
    if (!(stops_enabled() && link_to_stop() && is_step_cycle(mode_) &&
          stop_index_ >= 0 &&
          stop_index_ < static_cast<int>(stops_.size()))) {
        return;
    }
    if (scene_.id_of(image_path) != cycle_shown_) return;
    const Stop* stop = current_stop();
    const auto placed = project_.find_label(label_id);
    if (stop == nullptr || !placed) return;
    const std::string class_name = placed.label->class_name;
    const std::string object_name = stop->obj->name;
    const std::string here = path_key(image_path);
    std::vector<LabelId> members;
    std::set<std::string> images;
    bool class_agrees = false;
    for (const LabelId member :
         project_.object_label_ids(stop->obj->object_id)) {
        if (member == label_id) continue;
        const auto other = project_.find_label(member);
        if (!other) continue;
        const std::string key = path_key(other.image->path);
        if (key == here) return;        // labelled here already
        members.push_back(member);
        images.insert(key);
        if (other.label->class_name == class_name) class_agrees = true;
    }
    if (members.empty()) return;
    if (!class_agrees) {
        say("Added " + class_name +
                " - not linked: the object at this stop is labelled " +
                object_name,
            6000);
        return;
    }
    link_labels(members.front(), label_id);
    say("Added " + class_name +
            " and linked it to the object at this stop, now on " +
            std::to_string(images.size() + 1) + " images (Ctrl+Z unlinks it)",
        6000);
}

std::vector<std::pair<LayerId, std::string>> Session::covering_layers(
    const std::string& object_id) {
    // Every image on the map whose data holds the object's place - for
    // Object Cycle with the stops on. Kept for the run while the place and
    // the map stay as they are.
    const ObjectPtr object = known_objects().by_id(object_id);
    if (!object) return {};
    if (covering_ && covering_->object_id == object_id &&
        std::abs(covering_->x - object->x) < 0.0005 &&
        std::abs(covering_->y - object->y) < 0.0005 &&
        covering_->layers == scene_.size()) {
        return covering_->found;
    }
    Covering covering;
    covering.object_id = object_id;
    covering.x = object->x;
    covering.y = object->y;
    covering.layers = scene_.size();
    for (const LayerId id : scene_.order()) {
        const Layer* layer = scene_.get(id);
        if (layer == nullptr || !layer->geo() || layer->bounds.empty()) continue;
        const double x =
            x_on(as_bounds(layer->bounds), layer->wraps, object->x);
        if (!layer->bounds.contains(x, object->y)) continue;
        if (on_data(*layer, *object, x, object->y)) {
            const ImageEntry* image = project_.image(layer->path);
            covering.found.emplace_back(id,
                                        image != nullptr ? image->name
                                                         : layer->name);
        }
    }
    covering_ = std::move(covering);
    return covering_->found;
}

// -- Cycle ------------------------------------------------------------------------

void Session::start_cycle() {
    const std::string group_name = tree_.selected_group_name();
    group_label_ = group_name.empty() ? std::string() : "Group: " + group_name;
    cycle_layers_ = tree_.layers_in_selected_group();
    if (cycle_layers_.empty()) {
        say("No layers in selected group");
        cycle_index_ = -1;
        return;
    }
    cycle_group_ = cycle_layers_;
    cycle_mode_ = Mode::Cycle;
    // Pick up where a detour left off, else start at the last layer.
    const auto resumed = parked_index(cycle_layers_, Mode::Cycle);
    if (!resumed) stop_resume_.reset();
    cycle_at_end_ = false;
    cycle_index_ =
        resumed ? *resumed : static_cast<int>(cycle_layers_.size()) - 1;
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status(resumed ? "Cycle resumed" : "Cycle mode");
}

std::vector<LayerId> Session::labeled_layers(const std::vector<LayerId>& group) {
    std::vector<LayerId> labeled;
    for (const LayerId id : group) {
        const Layer* layer = scene_.get(id);
        const ImageEntry* image =
            layer != nullptr ? project_.image(layer->path) : nullptr;
        if (image != nullptr && !image->labels.empty()) labeled.push_back(id);
    }
    return labeled;
}

void Session::start_labeled_cycle() {
    const std::vector<LayerId> group = tree_.layers_in_selected_group();
    const std::string group_name = tree_.selected_group_name();
    group_label_ = "Labeled Cycle";
    if (group.empty()) {
        say("Labeled Cycle needs a group: select one in the layer panel (or "
            "one of its images) and press Shift+C again",
            5000);
        cycle_index_ = -1;
        return;
    }
    const std::vector<LayerId> queue = labeled_layers(group);
    if (queue.empty()) {
        cycle_parked_.erase(Mode::LabeledCycle);
        say("No labeled images in '" + group_name + "' yet", 5000);
        cycle_index_ = -1;
        return;
    }
    // Back to the image a detour left - while it is still one of the
    // labelled images of this group. (Not "the same queue", as Cycle asks:
    // the detour may well have been to label another image.)
    std::optional<int> resumed;
    const auto parked = cycle_parked_.find(Mode::LabeledCycle);
    if (parked != cycle_parked_.end()) {
        const auto [was_queue, was_index] = parked->second;
        cycle_parked_.erase(parked);
        if (was_index >= 0 && was_index < static_cast<int>(was_queue.size())) {
            const LayerId was_on = was_queue[static_cast<size_t>(was_index)];
            const bool within = std::all_of(
                was_queue.begin(), was_queue.end(),
                [&](LayerId id) { return holds(group, id); });
            const int at = index_of(queue, was_on);
            if (at >= 0 && within) resumed = at;
        }
    }
    if (!resumed) stop_resume_.reset();
    cycle_layers_ = queue;
    cycle_group_ = group;
    cycle_mode_ = Mode::LabeledCycle;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    cycle_index_ = resumed ? *resumed : static_cast<int>(queue.size()) - 1;
    group_label_ = "Labeled Cycle: " + group_name + " - " +
                   std::to_string(queue.size()) + " of " +
                   std::to_string(group.size()) + " labeled";
    cycle_show(queue[static_cast<size_t>(cycle_index_)]);
    show_cycle_status(resumed ? "Labeled Cycle resumed" : "Labeled Cycle");
}

// -- View Cycle -------------------------------------------------------------------

std::optional<std::pair<std::vector<LayerId>, int>> Session::resume_view_cycle(
    const std::vector<LayerId>& group,
    const std::unordered_set<LayerId>& on_screen) {
    // A detour - the ruler, a label, a nudge of the view - comes back to
    // the image it left, as long as that image is still on screen and the
    // group is the same. The park is taken either way.
    const auto parked = cycle_parked_.find(Mode::ViewCycle);
    if (parked == cycle_parked_.end()) return std::nullopt;
    const auto [queue, index] = parked->second;
    cycle_parked_.erase(parked);
    if (queue.empty() || index < 0 || index >= static_cast<int>(queue.size())) {
        return std::nullopt;
    }
    const bool within = std::all_of(queue.begin(), queue.end(), [&](LayerId id) {
        return holds(group, id);
    });
    if (!within || on_screen.count(queue[static_cast<size_t>(index)]) == 0) {
        return std::nullopt;
    }
    return std::make_pair(queue, index);
}

void Session::start_view_cycle() {
    // The selected group's images that intersect the view - hidden ones
    // too - in the tree's order.
    group_label_ = "View Cycle";
    const std::vector<LayerId> group = tree_.layers_in_selected_group();
    const std::string group_name = tree_.selected_group_name();
    if (group.empty()) {
        say("View Cycle needs a group: select one in the layer panel (or one "
            "of its images) and press V again",
            5000);
        cycle_index_ = -1;
        return;
    }
    const std::vector<LayerId> seen = scene_.in_view(camera_.bounds());
    const std::unordered_set<LayerId> on_screen(seen.begin(), seen.end());
    const auto resumed = resume_view_cycle(group, on_screen);
    if (resumed) {
        cycle_layers_ = resumed->first;
        cycle_index_ = resumed->second;
    } else {
        stop_resume_.reset();
        cycle_layers_.clear();
        for (const LayerId id : group) {
            if (on_screen.count(id) != 0) cycle_layers_.push_back(id);
        }
        cycle_index_ = static_cast<int>(cycle_layers_.size()) - 1;
    }
    if (cycle_layers_.empty()) {
        say("No images of '" + group_name +
                "' on screen: zoom or pan to them and press V again",
            5000);
        cycle_index_ = -1;
        return;
    }
    cycle_group_ = group;
    cycle_mode_ = Mode::ViewCycle;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    group_label_ = "View Cycle: " + group_name + " - " +
                   std::to_string(cycle_layers_.size()) + " of " +
                   std::to_string(group.size()) + " on screen";
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status(resumed ? "View Cycle resumed" : "View Cycle");
}

bool Session::view_cycle_runs_again() const {
    // V at the end of a View Cycle: the same run over while the view has
    // not moved since the end was reached and the group is the same; once
    // the user has panned or zoomed, V takes the group's images now on
    // screen.
    if (cycle_mode_ != Mode::ViewCycle || !cycle_at_end_ || !cycle_end_view_) {
        return false;
    }
    const Rect then = *cycle_end_view_;
    const Rect now = camera_.bounds();
    const double span = std::max({then.width(), then.height(), 1e-9});
    if (std::abs(now.west - then.west) > span * 0.01 ||
        std::abs(now.south - then.south) > span * 0.01 ||
        std::abs(now.east - then.east) > span * 0.01 ||
        std::abs(now.north - then.north) > span * 0.01) {
        return false;
    }
    const std::vector<LayerId> selected = tree_.layers_in_selected_group();
    return selected.empty() || selected == cycle_group_;
}

void Session::restart_from_the_top() {
    cycle_direction_ = -1;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    cycle_index_ = static_cast<int>(cycle_layers_.size()) - 1;
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status();
}

// -- Object Cycle -----------------------------------------------------------------

void Session::object_cycle_key(std::optional<LabelId> in_hand) {
    // The label it starts from is the one under the pointer, else the
    // Snippet Editor's in hand. With neither: in the mode, stay (or start
    // the object again, at the end of a run); out of it, resume the run a
    // detour left.
    LabelId label = label_under_pointer();
    if (label == 0 && in_hand) label = *in_hand;
    if (label != 0) {
        start_object_cycle(label);
        return;
    }
    if (mode_ == Mode::ObjectCycle) {
        if (cycle_at_end_ && !object_cycle_object_.empty()) {
            suspend_cycle();
            cycle_parked_.erase(Mode::ObjectCycle);
            start_object_cycle_mode();
        }
        return;
    }
    if (!object_cycle_object_.empty() &&
        cycle_parked_.count(Mode::ObjectCycle) != 0) {
        set_mode(Mode::ObjectCycle);
        return;
    }
    say(kObjectCycleHow, 6000);
}

void Session::start_object_cycle(LabelId label_id) {
    const auto found = project_.find_label(label_id);
    if (!found) return;
    const std::string object_id = found.label->object_id;
    std::set<std::string> paths;
    for (const LabelId member : project_.object_label_ids(object_id)) {
        if (const auto other = project_.find_label(member)) {
            paths.insert(path_key(other.image->path));
        }
    }
    if (stops_enabled()) {
        // Images covering it count too: one label is enough to go looking
        // for the object on the rest.
        for (const auto& [layer_id, name] : covering_layers(object_id)) {
            if (const Layer* layer = scene_.get(layer_id)) {
                paths.insert(path_key(layer->path));
            }
        }
    }
    if (paths.size() < 2) {
        say(stops_enabled()
                ? "Object Cycle: this label is not linked to a label on "
                  "another image, and no other image covers it"
                : "Object Cycle: this label is not linked to a label on "
                  "another image",
            6000);
        return;
    }
    object_cycle_object_ = object_id;
    object_cycle_start_ = label_id;
    cycle_parked_.erase(Mode::ObjectCycle);
    if (mode_ == Mode::ObjectCycle) {
        suspend_cycle();
        cycle_parked_.erase(Mode::ObjectCycle);
        start_object_cycle_mode();
    } else {
        set_mode(Mode::ObjectCycle);
    }
}

Session::ObjectStops Session::object_cycle_stops(const std::string& object_id) {
    // The object's stops in the order of image name, then label id: one
    // layer per image - a second view on one image is no second stop -
    // with the object's label on each, and how many of its images could
    // not be shown (file missing). With the stops at objects on, the
    // images that cover the object without a label of it join in, in name
    // order among the others.
    struct View {
        std::string name;
        LabelId label = 0;
        const ImageEntry* image = nullptr;
    };
    std::vector<View> views;
    for (const LabelId member : project_.object_label_ids(object_id)) {
        if (const auto found = project_.find_label(member)) {
            views.push_back({found.image->name, member, found.image});
        }
    }
    std::sort(views.begin(), views.end(), [](const View& a, const View& b) {
        return std::tie(a.name, a.label) < std::tie(b.name, b.label);
    });
    struct Entry {
        std::string name;
        bool covering = false;      // sorts after a label of the same name
        LabelId label = 0;
        LayerId layer = kNoLayer;
    };
    std::vector<Entry> entries;
    ObjectStops out;
    std::set<std::string> seen;
    for (const View& view : views) {
        if (!seen.insert(view.image->path).second) continue;
        // A file that has come back since it was last looked for joins in.
        Layer* layer = scene_.by_path(view.image->path);
        if (layer == nullptr || !there_now(*layer)) {
            ++out.missing;
            continue;
        }
        entries.push_back({view.name, false, view.label, layer->id});
        out.views[layer->id] = view.label;
    }
    if (stops_enabled()) {
        for (const auto& [layer_id, name] : covering_layers(object_id)) {
            if (out.views.count(layer_id) != 0) continue;
            entries.push_back({name, true, 0, layer_id});
            out.views[layer_id] = std::nullopt;
        }
        std::stable_sort(entries.begin(), entries.end(),
                         [](const Entry& a, const Entry& b) {
                             return std::tie(a.name, a.covering, a.label) <
                                    std::tie(b.name, b.covering, b.label);
                         });
    }
    for (const Entry& entry : entries) out.layers.push_back(entry.layer);
    return out;
}

std::string Session::object_cycle_title(const std::string& object_id,
                                        size_t count, int missing) const {
    std::string name;
    const std::vector<LabelId> members = project_.object_label_ids(object_id);
    if (!members.empty()) {
        // find_label is not const: the label is read through its image.
        for (const auto& image : project_.images()) {
            if (const Label* label = image->find(members.front())) {
                name = label->class_name;
                if (!label->group_id.empty()) {
                    name += " '" + label->group_id + "'";
                }
                break;
            }
        }
    }
    std::string lost = missing > 0
                           ? ", " + std::to_string(missing) + " not found"
                           : std::string();
    int unlabelled = 0;
    for (const auto& [layer, view] : object_cycle_views_) {
        if (!view) ++unlabelled;
    }
    if (unlabelled > 0) {
        lost = ", " + std::to_string(unlabelled) + " not labelled yet" + lost;
    }
    return "Object Cycle: " + name + " - " + std::to_string(count) +
           " images" + lost;
}

void Session::start_object_cycle_mode() {
    // A start asked for opens on its label's image; without one, the run a
    // detour left resumes where it was, and a fresh run opens on the first
    // image.
    const std::string object_id = object_cycle_object_;
    std::optional<std::pair<std::vector<LayerId>, int>> parked;
    const auto was = cycle_parked_.find(Mode::ObjectCycle);
    if (was != cycle_parked_.end()) {
        parked = was->second;
        cycle_parked_.erase(was);
    }
    const std::optional<LabelId> start = object_cycle_start_;
    object_cycle_start_.reset();
    if (object_id.empty()) {
        say(kObjectCycleHow, 6000);
        cycle_index_ = -1;
        return;
    }
    ObjectStops found = object_cycle_stops(object_id);
    if (found.layers.empty()) {
        say("Object Cycle: none of this object's images is on this machine - "
            "use File > Locate Missing Images",
            6000);
        cycle_index_ = -1;
        return;
    }
    // Walked from the end of the queue to its start, as every cycle is.
    std::vector<LayerId> queue(found.layers.rbegin(), found.layers.rend());
    std::optional<int> index;
    if (start) {
        if (const auto label = project_.find_label(*start)) {
            const int at = index_of(queue, scene_.id_of(label.image->path));
            if (at >= 0) index = at;
        }
    } else if (parked && parked->second >= 0 &&
               parked->second < static_cast<int>(parked->first.size())) {
        const int at = index_of(
            queue, parked->first[static_cast<size_t>(parked->second)]);
        if (at >= 0) index = at;
    }
    const bool resumed = !start && index.has_value();
    if (!resumed) stop_resume_.reset();
    if (!index) index = static_cast<int>(queue.size()) - 1;
    object_cycle_views_ = std::move(found.views);
    cycle_layers_ = queue;
    cycle_group_ = queue;
    cycle_mode_ = Mode::ObjectCycle;
    cycle_at_end_ = false;
    cycle_end_view_.reset();
    cycle_index_ = *index;
    group_label_ = object_cycle_title(object_id, queue.size(), found.missing);
    cycle_show(queue[static_cast<size_t>(*index)]);
    show_cycle_status(resumed ? "Object Cycle resumed" : "Object Cycle");
}

bool Session::refresh_object_cycle() {
    // Before a step: the stops as the object is now - a view linked,
    // unlinked or removed since the last step changes them - keeping the
    // place by image. False, and said, when there is nothing left to step
    // to.
    ObjectStops found;
    if (!object_cycle_object_.empty()) {
        found = object_cycle_stops(object_cycle_object_);
    }
    std::vector<LayerId> queue(found.layers.rbegin(), found.layers.rend());
    object_cycle_views_ = std::move(found.views);
    if (queue == cycle_layers_) return true;
    const LayerId current =
        cycle_index_ >= 0 &&
                cycle_index_ < static_cast<int>(cycle_layers_.size())
            ? cycle_layers_[static_cast<size_t>(cycle_index_)]
            : kNoLayer;
    if (queue.size() < 2) {
        cycle_layers_ = queue;
        cycle_group_ = queue;
        cycle_index_ = queue.empty() ? -1 : 0;
        cycle_at_end_ = false;
        say("Object Cycle: this object is no longer on more than one image",
            6000);
        return false;
    }
    int index = index_of(queue, current);
    if (index < 0) {
        // Its image left the object: the place in the run is kept.
        index = std::min(std::max(cycle_index_, 0),
                         static_cast<int>(queue.size()) - 1);
    }
    cycle_layers_ = queue;
    cycle_group_ = queue;
    cycle_index_ = index;
    cycle_at_end_ = false;
    group_label_ = object_cycle_title(object_cycle_object_, queue.size(),
                                      found.missing);
    return true;
}

// -- Waterfall --------------------------------------------------------------------

void Session::start_waterfall(LayerId start_at) {
    // A group of groups has no one run of images to step through. (Pan
    // first, then the message: leaving a mode clears its status line.)
    if (tree_.selected_group_is_bottom_level() == std::optional<bool>(false)) {
        set_mode(Mode::Pan);
        say("Waterfall needs a bottom-level group (no sub-groups) - select "
            "one and try again",
            5000);
        return;
    }
    const std::string group_name = tree_.selected_group_name();
    group_label_ = group_name.empty() ? std::string() : "Group: " + group_name;
    const std::vector<LayerId> ids = tree_.layers_in_selected_group();
    if (ids.empty()) {
        set_mode(Mode::Pan);
        say("No layers in selected group");
        return;
    }
    // Another group (W pressed again): this one goes back as it was found
    // first.
    if (scene_.stacked() && ids != waterfall_group_) unstack_waterfall();
    if (!scene_.stacked()) stack_waterfall(ids);

    cycle_layers_ = ids;
    cycle_group_ = ids;
    cycle_mode_ = Mode::Waterfall;
    const auto resumed = parked_index(ids, Mode::Waterfall);
    const int asked = start_at == kNoLayer ? -1 : index_of(ids, start_at);
    int index = 0;
    if (asked >= 0) {
        index = asked;
    } else if (resumed) {
        index = *resumed;
    } else {
        index = static_cast<int>(ids.size()) - 1;   // where cycles start
    }
    // A fresh run takes up no stop a run before was left at. From a cycle
    // on one of the group's images, that cycle's stop is kept: the same
    // object, shown as stored.
    if (asked < 0 && !resumed) stop_resume_.reset();
    cycle_at_end_ = false;
    cycle_index_ = index;
    cycle_show(ids[static_cast<size_t>(index)]);
    show_cycle_status();
}

// -- stepping ---------------------------------------------------------------------

void Session::cycle_next() {
    if (!is_step_cycle(mode_)) return;
    if (cycle_mode_ == Mode::ObjectCycle && !refresh_object_cycle()) return;
    if (cycle_layers_.empty() || cycle_index_ < 0) {
        say("No layers to cycle through");
        return;
    }
    if (step_stop(+1)) return;          // the image's next stop
    cycle_direction_ = -1;
    if (cycle_index_ == 0) {
        // On the final image: stay on it, and say so.
        if (!cycle_at_end_) {
            // Where the view is at the end: V here runs the queue again
            // unless the view moves first.
            cycle_end_view_ = camera_.bounds();
        }
        cycle_at_end_ = true;
        const auto [scope, restart_key] = cycle_scope();
        const std::string count = std::to_string(cycle_layers_.size());
        notice(std::string("End of ") + scope + " \xE2\x80\x94 " + count +
               " of " + count +
               (cycle_mode_ == Mode::ViewCycle ? " on screen" : ""));
        say(std::string("End of ") + scope + ": Layer " + count + "/" + count +
                " - Ctrl+Space=prev, " + restart_key + "=start again",
            0);
        return;
    }
    --cycle_index_;
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status();
}

void Session::cycle_prev() {
    if (!is_step_cycle(mode_)) return;
    if (cycle_mode_ == Mode::ObjectCycle && !refresh_object_cycle()) return;
    if (cycle_layers_.empty() || cycle_index_ < 0) {
        say("No layers to cycle through");
        return;
    }
    if (step_stop(-1)) return;          // the image's stop before
    cycle_direction_ = 1;
    // Already on the first image: stay, and say so.
    if (cycle_index_ >= static_cast<int>(cycle_layers_.size()) - 1) {
        const auto [scope, restart_key] = cycle_scope();
        notice(std::string("Start of ") + scope + " \xE2\x80\x94 1 of " +
               std::to_string(cycle_layers_.size()));
        return;
    }
    // Stepping back off the final image: no longer at the end.
    cycle_at_end_ = false;
    ++cycle_index_;
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status();
}

// -- images removed under a cycle -----------------------------------------------------

void Session::forget_cycled_layer(LayerId id) {
    // Out of the live run and the parked runs, the position moving with
    // the images that remain. If it was the image showing, the run moves
    // on once the removal is done (settle_cycle_after_removal).
    cycle_turned_on_.erase(id);
    if (cycle_shown_ == id) {
        cycle_shown_ = kNoLayer;
        set_active_image(kNoLayer);
    }
    for (auto it = cycle_parked_.begin(); it != cycle_parked_.end();) {
        auto& [queue, index] = it->second;
        if (holds(queue, id)) {
            without(queue, index, id);
            if (queue.empty()) {
                it = cycle_parked_.erase(it);
                continue;
            }
        }
        ++it;
    }
    cycle_group_.erase(std::remove(cycle_group_.begin(), cycle_group_.end(), id),
                       cycle_group_.end());
    object_cycle_views_.erase(id);
    if (holds(cycle_layers_, id)) {
        const bool was_final = cycle_layers_.front() == id;
        if (without(cycle_layers_, cycle_index_, id)) {
            cycle_current_removed_ = true;
            // The final image gone: the run ends on the one before it.
            cycle_at_end_ = was_final && !cycle_layers_.empty();
        }
    }
}

void Session::settle_cycle_after_removal() {
    if (!cycle_current_removed_) return;
    cycle_current_removed_ = false;
    if (cycle_layers_.empty()) {
        cycle_index_ = -1;
        cycle_at_end_ = false;
        // Not left in a Waterfall of nothing.
        if (mode_ == Mode::Waterfall) set_mode(Mode::Pan);
        say("Cycle ended: its images were removed", 5000);
        return;
    }
    // Opened at its first stop, as a step on shows an image.
    cycle_direction_ = -1;
    cycle_show(cycle_layers_[static_cast<size_t>(cycle_index_)]);
    show_cycle_status();
}

}  // namespace geolabeller::view
