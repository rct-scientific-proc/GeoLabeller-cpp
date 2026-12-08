// Session: the mouse and the keys over the map - what a press, a drag and a
// release do in each mode, and the gestures that wait for a click (Link
// with, Link by Box, Move, the link chain, the ruler).

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/geo.h"
#include "view/session.h"

namespace geolabeller::view {

namespace {

// "1,234.5" - a number with thousands separators and one decimal.
std::string grouped(double value) {
    char digits[64];
    std::snprintf(digits, sizeof digits, "%.1f", std::abs(value));
    std::string text = digits;
    const size_t point = text.find('.');
    for (size_t at = point; at > 3; at -= 3) text.insert(at - 3, ",");
    return value < 0.0 ? "-" + text : text;
}

std::string ruler_text(double value, bool pixels) {
    char text[64];
    if (pixels) return grouped(value) + " px";
    if (value >= 1000.0) {
        std::snprintf(text, sizeof text, "%.3f km", value / 1000.0);
    } else {
        std::snprintf(text, sizeof text, "%.2f m", value);
    }
    return text;
}

}  // namespace

// -- where a point of the map is on an image ------------------------------------------

Session::PointOnLayer Session::point_on_layer(const Layer& layer,
                                              const Point& world) const {
    PointOnLayer out;
    if (layer.geo()) {
        double lon = 0.0, lat = 0.0;
        mercator_to_lonlat(world.x, world.y, lon, lat);
        // Past the map's east edge, on a layer across the 180 degree
        // meridian: the same meridian, within -180..180.
        if (lon > 180.0 && layer.wraps) lon -= 360.0;
        const auto pixel = layer.latlon_to_pixel(lat, lon);
        if (!pixel) return out;
        out.px = (*pixel)[0];
        out.py = (*pixel)[1];
        out.lon = lon;
        out.lat = lat;
    } else {
        // Shown by its pixels (a plain picture, or as stored in
        // Waterfall): the place is a pixel, and where the file carries
        // georeferencing the ground is read from that pixel. A plain
        // picture has no ground: its labels carry the placeholder the
        // Python app gives them.
        out.px = (world.x - layer.bounds.west) / kPixelZoneScale;
        out.py = (layer.bounds.north - world.y) / kPixelZoneScale;
        const auto ground = layer.pixel_to_latlon(out.px, out.py);
        out.lon = ground ? ground->lon : 0.0;
        out.lat = ground ? ground->lat : 0.0;
    }
    // An image's rectangle on the map holds transparent margin - a turned
    // image leaves wedges at its corners - and a click there is outside
    // the stored pixels.
    out.inside = layer.width <= 0 || layer.height <= 0 ||
                 layer.holds_pixel(out.px, out.py);
    return out;
}

LayerId Session::layer_at(const Point& world) const {
    return scene_.topmost_at(world.x, world.y, data_at_);
}

bool Session::draws_data_at(const Layer& layer, const Point& world) const {
    if (!data_at_) return true;
    const auto pixel = layer.to_pixel(world.x, world.y);
    if (!pixel) return false;
    return data_at_(layer, pixel->x, pixel->y).value_or(false);
}

const Layer* Session::move_target(LabelId id, const Point& world) const {
    // The label's own image whenever the click is on it and it is showing,
    // even with another image drawn over the top: a small correction must
    // not land the label on a neighbour. Not its own where that one's
    // picture is transparent and another image's pixels are what is drawn.
    const ImageEntry* image = project_.image_of_label(id);
    const Layer* own = image != nullptr ? scene_.by_path(image->path) : nullptr;
    if (own != nullptr && own->visible &&
        own->bounds.contains(world.x, world.y) &&
        point_on_layer(*own, world).inside) {
        if (draws_data_at(*own, world)) return own;
        const Layer* other = scene_.get(layer_at(world));
        if (other == nullptr || !draws_data_at(*other, world)) return own;
        return other;
    }
    return scene_.get(layer_at(world));
}

// -- the status bar's readout ---------------------------------------------------------

void Session::update_readout(double sx, double sy) {
    readout_view_ = camera_.bounds();
    readout_scene_ = scene_.version();
    const Point world = camera_.to_world(sx, sy);
    Readout now;
    now.valid = true;
    const LayerId hit = layer_at(world);
    const Layer* layer = scene_.get(hit);
    if (layer != nullptr) {
        now.layer_name = layer->name;
        now.layer_group = layer->group;
    } else if (const Layer* near = scene_.get(
                   scene_.nearest_to(world.x, world.y))) {
        // Over blank ground the readout still says roughly where.
        now.layer_name = near->name;
        now.layer_group = near->group;
        now.nearest = true;
    }
    if (in_pixel_zone(world.x)) {
        now.pixel = true;
        if (layer != nullptr && !layer->geo()) {
            now.x = (world.x - layer->bounds.west) / kPixelZoneScale;
            now.y = (layer->bounds.north - world.y) / kPixelZoneScale;
            now.layer = hit;
            now.on_layer = Point{now.x, now.y};
        }
    } else {
        double lon = 0.0, lat = 0.0;
        mercator_to_lonlat(world.x, world.y, lon, lat);
        if (lon > 180.0 && layer != nullptr && layer->wraps) lon -= 360.0;
        now.x = lon;
        now.y = lat;
        if (layer != nullptr && layer->geo()) {
            now.layer = hit;
            if (const auto pixel = layer->latlon_to_pixel(lat, lon)) {
                now.on_layer = Point{(*pixel)[0], (*pixel)[1]};
            }
        }
    }
    const bool changed =
        !readout_.valid || readout_.pixel != now.pixel ||
        readout_.layer != now.layer || readout_.layer_name != now.layer_name ||
        readout_.nearest != now.nearest ||
        (now.pixel ? std::round(readout_.x * 10) != std::round(now.x * 10) ||
                         std::round(readout_.y * 10) != std::round(now.y * 10)
                   : std::round(readout_.x * 1e6) != std::round(now.x * 1e6) ||
                         std::round(readout_.y * 1e6) !=
                             std::round(now.y * 1e6));
    readout_ = now;
    if (changed) touch();
}

// -- the right-click menus ------------------------------------------------------------

void Session::show_map_menu(double sx, double sy) {
    MenuRequest request;
    request.screen = {sx, sy};
    request.world = camera_.to_world(sx, sy);
    request.in_pixel_zone = in_pixel_zone(request.world.x);
    request.layer = layer_at(request.world);
    request.serial = ++menu_serial_;
    // A waypoint under the pointer takes the click and gets its own menu.
    const std::int64_t waypoint = waypoint_at(sx, sy);
    if (waypoint != 0) {
        request.kind = MenuRequest::Kind::Waypoint;
        request.waypoint = waypoint;
    } else {
        request.kind = MenuRequest::Kind::Map;
    }
    menu_ = request;
    touch();
}

void Session::show_label_menu(double sx, double sy) {
    // With no label under the pointer this falls through to the map's
    // menu, so the waypoint and hard-negative actions are in reach in the
    // labelling modes too.
    const LabelId label = label_at(sx, sy);
    if (label == 0) {
        show_map_menu(sx, sy);
        return;
    }
    MenuRequest request;
    request.kind = MenuRequest::Kind::Label;
    request.label = label;
    request.screen = {sx, sy};
    request.world = camera_.to_world(sx, sy);
    request.in_pixel_zone = in_pixel_zone(request.world.x);
    if (const ImageEntry* image = project_.image_of_label(label)) {
        request.layer = scene_.id_of(image->path);
    }
    request.serial = ++menu_serial_;
    menu_ = request;
    touch();
}

std::optional<MenuRequest> Session::take_menu() {
    std::optional<MenuRequest> asked;
    asked.swap(menu_);
    return asked;
}

// -- the ruler ------------------------------------------------------------------------

void Session::ruler_begin(double sx, double sy) {
    clear_ruler();
    ruler_start_ = camera_.to_world(sx, sy);
    ruler_dragging_ = true;
    overlay_.ruler = true;
    overlay_.ruler_from = ruler_start_;
    ruler_update(sx, sy);
}

void Session::ruler_update(double sx, double sy) {
    if (!overlay_.ruler) return;
    const Point end = camera_.to_world(sx, sy);
    overlay_.ruler_to = end;
    const Point start = ruler_start_;
    double value = 0.0;
    bool pixels = false;
    if (in_pixel_zone(start.x)) {
        // An image with georeferencing shown as stored (Waterfall) is
        // measured on the ground by it; one without has no scale, and the
        // distance is in its pixels.
        bool measured = false;
        if (const Layer* layer = scene_.get(layer_at(start))) {
            const auto a = layer->pixel_to_latlon(
                (start.x - layer->bounds.west) / kPixelZoneScale,
                (layer->bounds.north - start.y) / kPixelZoneScale);
            const auto b = layer->pixel_to_latlon(
                (end.x - layer->bounds.west) / kPixelZoneScale,
                (layer->bounds.north - end.y) / kPixelZoneScale);
            if (a && b) {
                value = geodesic_distance(a->lat, a->lon, b->lat, b->lon);
                measured = true;
            }
        }
        if (!measured) {
            value = std::hypot(end.x - start.x, end.y - start.y) /
                    kPixelZoneScale;
            pixels = true;
        }
    } else {
        // On the ellipsoid, not across the map's stretched metres.
        double lon1 = 0.0, lat1 = 0.0, lon2 = 0.0, lat2 = 0.0;
        mercator_to_lonlat(start.x, start.y, lon1, lat1);
        mercator_to_lonlat(end.x, end.y, lon2, lat2);
        value = geodesic_distance(lat1, lon1, lat2, lon2);
    }
    overlay_.ruler_text = ruler_text(value, pixels);
    say("Distance: " + overlay_.ruler_text, 0);
}

void Session::clear_ruler() {
    const bool had = overlay_.ruler;
    overlay_.ruler = false;
    overlay_.ruler_text.clear();
    ruler_dragging_ = false;
    if (had) clear_status();
}

void Session::clear_crosshair() {
    if (!overlay_.crosshair) return;
    overlay_.crosshair.reset();
    touch();
}

// -- gestures that wait for a click -----------------------------------------------------

void Session::begin_link(LabelId source) {
    if (!project_.find_label(source)) return;
    link_source_ = source;
    say("Link mode: Click another label to link, or right-click/Escape to "
        "cancel",
        0);
}

void Session::end_link(std::string message) {
    if (link_source_ == 0) return;
    link_source_ = 0;
    if (message.empty()) {
        clear_status();
    } else {
        say(std::move(message));
    }
}

void Session::begin_move(LabelId id) {
    if (!project_.find_label(id)) return;
    if (link_source_ != 0) end_link();
    end_move();
    move_label_ = id;
    say("Move label: click its new position - right-click or Escape cancels",
        0);
}

void Session::end_move(std::string message) {
    if (move_label_ == 0) return;
    move_label_ = 0;
    if (message.empty()) {
        clear_status();
    } else {
        say(std::move(message));
    }
}

void Session::move_click(double sx, double sy) {
    // A click that cannot be a destination leaves the move waiting, so a
    // miss is not the end of it.
    const LabelId id = move_label_;
    const Point world = camera_.to_world(sx, sy);
    const Layer* layer = move_target(id, world);
    if (layer == nullptr) {
        say("No image there - click on an image to move the label, or Escape "
            "to cancel",
            4000);
        return;
    }
    const PointOnLayer at = point_on_layer(*layer, world);
    if (!at.inside) {
        say("No image data there - the click landed in " + layer->name +
                "'s transparent margin",
            4000);
        return;
    }
    end_move();
    MovePlan plan = plan_move(id, *layer, at);
    if (plan.label == 0) return;
    if (!plan.question.empty()) {
        // Onto another image the label changes hands, which is rarely what
        // a click meant: the window asks first.
        move_question_ = std::move(plan);
        touch();
        return;
    }
    apply_move(plan);
}

void Session::set_chain_link(bool active) {
    if (active == chain_active_) return;
    chain_anchor_ = 0;
    chain_members_.clear();
    chain_active_ = active;
    if (active) {
        // The chain takes the mouse over from a single link.
        if (link_source_ != 0) end_link();
        say("Chain link: click a label to anchor a chain - N = new chain, "
            "Esc = done",
            0);
    } else {
        clear_status();
    }
}

void Session::chain_new() {
    if (!chain_active_) return;
    chain_anchor_ = 0;
    chain_members_.clear();
    say("Chain link: new chain - click a label to anchor it", 0);
}

void Session::chain_click(LabelId id) {
    // First click, or the anchor was removed: anchor a new chain.
    if (chain_anchor_ == 0 || !project_.find_label(chain_anchor_)) {
        chain_anchor_ = id;
        chain_members_ = {id};
        say("Chain link: anchored - click labels to link them, N = new "
            "chain, Esc = done",
            0);
        return;
    }
    if (chain_members_.count(id) != 0) return;
    chain_members_.insert(id);
    // Linked at once, click by click: nothing to commit, nothing to lose.
    link_labels(chain_anchor_, id);
    say("Chain link: " + std::to_string(chain_members_.size()) +
            " labels in this chain - N = new chain, Esc = done",
        0);
}

void Session::begin_box_link(LabelId anchor) {
    if (!project_.find_label(anchor)) return;
    if (link_source_ != 0) end_link();
    if (chain_active_) set_chain_link(false);
    box_anchor_ = anchor;
    say("Box link: drag a box around labels to link them to label #" +
            std::to_string(anchor) + " - right-click or Esc cancels",
        0);
}

void Session::end_box_link(std::string message) {
    if (box_anchor_ == 0) return;
    box_anchor_ = 0;
    box_dragging_ = false;
    overlay_.box = false;
    if (message.empty()) {
        clear_status();
    } else {
        say(std::move(message));
    }
}

void Session::apply_box_link() {
    const LabelId anchor = box_anchor_;
    const double left = std::min(overlay_.box_from.x, overlay_.box_to.x);
    const double right = std::max(overlay_.box_from.x, overlay_.box_to.x);
    const double top = std::min(overlay_.box_from.y, overlay_.box_to.y);
    const double bottom = std::max(overlay_.box_from.y, overlay_.box_to.y);
    // A label seen on another image of a Waterfall counts as the label it
    // is, as a click on it does.
    std::set<LabelId> hits;
    for (const Marker& marker : markers()) {
        const Point at = camera_.to_screen(marker.at.x, marker.at.y);
        if (at.x >= left && at.x <= right && at.y >= top && at.y <= bottom &&
            marker.id != anchor) {
            hits.insert(marker.id);
        }
    }
    if (hits.empty()) {
        // Nothing caught: still armed, for another drag.
        say("Box link: no labels in the box - drag around label markers to "
            "link them to label #" +
                std::to_string(anchor),
            0);
        return;
    }
    for (const LabelId id : hits) link_labels(anchor, id);
    end_box_link("Box link: " + std::to_string(hits.size()) +
                 " labels linked to label #" + std::to_string(anchor));
}

LabelId Session::highlighted() const {
    if (move_label_ != 0) return move_label_;
    if (link_source_ != 0) return link_source_;
    return box_anchor_;
}

// -- the mouse ------------------------------------------------------------------------

void Session::mouse_press(int button, double x, double y, Modifiers mods) {
    pointer_ = {x, y};
    pointer_inside_ = true;
    const bool left = button == MouseButtons::kLeft;
    const bool right = button == MouseButtons::kRight;

    // Box link takes every press whatever the mode: a left press starts
    // (or restarts) the box, a right click gives up.
    if (box_anchor_ != 0) {
        if (left) {
            box_dragging_ = true;
            overlay_.box = true;
            overlay_.box_from = overlay_.box_to = {x, y};
            touch();
        } else if (right) {
            end_box_link("Box link cancelled");
        }
        return;
    }
    // Moving a label: the next left click is where it goes.
    if (move_label_ != 0) {
        if (left) {
            move_click(x, y);
        } else if (right) {
            end_move();
        }
        return;
    }
    // Shift+left-drag measures from whatever mode is on, so reaching for
    // the ruler never costs a mode switch - or a cycle its queue.
    if (left && mods.shift && mode_ != Mode::Ruler) {
        ruler_begin(x, y);
        return;
    }
    if (mode_ == Mode::Ruler) {
        if (left) {
            ruler_begin(x, y);
        } else if (right) {
            pan_active_ = true;
            pan_last_ = {x, y};
        }
        return;
    }
    if (mode_ == Mode::Pan) {
        if (left) {
            pan_active_ = true;
            pan_last_ = {x, y};
        } else if (right) {
            show_map_menu(x, y);
        }
        return;
    }

    // The labelling modes: Label and the cycles.
    if (left) {
        if (link_source_ != 0) {
            const LabelId source = link_source_;
            const LabelId hit = label_at(x, y);
            end_link();
            if (hit != 0 && hit != source) link_labels(source, hit);
            return;
        }
        // The chain: clicks pick labels to link, and a miss does nothing.
        if (chain_active_) {
            const LabelId hit = label_at(x, y);
            if (hit != 0) chain_click(hit);
            return;
        }
        if (is_step_cycle(mode_) && mods.ctrl) {
            show_label_menu(x, y);
            return;
        }
        if (current_class_.empty()) return;
        const Point world = camera_.to_world(x, y);
        // Only on an image itself, never the nearest one.
        const Layer* layer = scene_.get(layer_at(world));
        if (layer == nullptr) return;
        const PointOnLayer at = point_on_layer(*layer, world);
        if (!at.inside) {
            say("No image data there - the click landed in " + layer->name +
                    "'s transparent margin",
                4000);
            return;
        }
        place_label(*layer, at);
    } else if (right) {
        // A right click without a drag opens the label's menu; a right
        // drag pans. Which it is shows on release.
        if (link_source_ != 0) {
            end_link();
        } else {
            right_pan_ = true;
            right_moved_ = false;
            right_start_ = {x, y};
        }
    }
}

void Session::mouse_release(int button, double x, double y, Modifiers) {
    pointer_ = {x, y};
    const bool left = button == MouseButtons::kLeft;
    const bool right = button == MouseButtons::kRight;

    if (box_dragging_ && left) {
        box_dragging_ = false;
        overlay_.box = false;
        overlay_.box_to = {x, y};
        // A tiny box is a stray click: still armed, for another drag.
        if (std::abs(overlay_.box_to.x - overlay_.box_from.x) >= 5.0 &&
            std::abs(overlay_.box_to.y - overlay_.box_from.y) >= 5.0) {
            apply_box_link();
        }
        touch();
        return;
    }
    // A Shift+drag measurement begun in another mode ends before that
    // mode's own release can act on the same click.
    if (ruler_dragging_ && left) {
        ruler_dragging_ = false;
        if (mode_ != Mode::Ruler) return;
    }
    if (mode_ == Mode::Ruler) {
        if (left) {
            ruler_dragging_ = false;
        } else if (right) {
            pan_active_ = false;
        }
        return;
    }
    if (mode_ == Mode::Pan) {
        if (left) pan_active_ = false;
        return;
    }
    if (is_labelling(mode_) && right && right_pan_) {
        right_pan_ = false;
        if (!right_moved_) show_label_menu(x, y);
    }
}

void Session::mouse_move(double x, double y, Modifiers) {
    pointer_inside_ = true;
    if (box_dragging_) {
        overlay_.box_to = {x, y};
        touch();
    }
    if (ruler_dragging_) ruler_update(x, y);

    if ((mode_ == Mode::Pan || mode_ == Mode::Ruler) && pan_active_) {
        camera_.pan(x - pan_last_.x, y - pan_last_.y);
        pan_last_ = {x, y};
        touch();
    }
    if (is_labelling(mode_) && right_pan_) {
        // Panning starts once the pointer has moved past a small
        // threshold, so a still right click stays a click.
        if (!right_moved_) {
            if (std::abs(x - right_start_.x) + std::abs(y - right_start_.y) >=
                kRightDragPixels) {
                right_moved_ = true;
                right_start_ = {x, y};      // no jump by the threshold
            }
        }
        if (right_moved_) {
            camera_.pan(x - right_start_.x, y - right_start_.y);
            right_start_ = {x, y};
            touch();
        }
    }
    pointer_ = {x, y};
    update_readout(x, y);
}

void Session::mouse_leave() {
    pointer_inside_ = false;
    if (readout_.valid) {
        readout_ = Readout{};
        touch();
    }
}

void Session::wheel(double x, double y, double notches) {
    if (camera_.wheel(x, y, notches)) {
        touch();
        update_readout(x, y);
    }
}

bool Session::escape() {
    if (box_anchor_ != 0) {
        end_box_link("Box link cancelled");
        return true;
    }
    if (move_label_ != 0) {
        end_move("Move cancelled");
        return true;
    }
    if (link_source_ != 0) {
        end_link();
        return true;
    }
    if (chain_active_) {
        set_chain_link(false);
        return true;
    }
    if (overlay_.ruler || overlay_.crosshair) {
        // One press clears the passing marks: a measurement and the go-to
        // crosshair.
        clear_ruler();
        clear_crosshair();
        touch();
        return true;
    }
    return false;
}

}  // namespace geolabeller::view
