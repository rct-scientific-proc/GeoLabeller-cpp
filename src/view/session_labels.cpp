// Session: the labels - how each is drawn, and every edit made to them.

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/identity.h"
#include "core/numbers.h"
#include "core/orientation_math.h"
#include "core/sha256.h"
#include "view/session.h"

namespace geolabeller::view {

namespace {

constexpr Colour kClassColours[] = {
    {255, 50, 50},  {50, 255, 50},  {50, 50, 255}, {255, 255, 50},
    {255, 50, 255}, {50, 255, 255}, {255, 128, 0}, {128, 0, 255},
};

// Hues that stay apart from the chain highlight's yellow and the measured
// outline's cyan.
constexpr Colour kRingPalette[] = {
    {230, 25, 75},  {60, 180, 75},  {0, 130, 200},  {245, 130, 48},
    {145, 30, 180}, {240, 50, 230}, {170, 110, 40}, {128, 128, 0},
    {0, 128, 128},  {230, 190, 60}, {250, 140, 160}, {140, 220, 130},
};

constexpr const char* kWarnMoveKey = "labels/warn_move_other_image";

std::string plural(size_t count, const char* one, const char* many) {
    return count == 1 ? one : many;
}

std::string joined(const std::vector<std::string>& parts, const char* with) {
    std::string out;
    for (const std::string& part : parts) {
        if (!out.empty()) out += with;
        out += part;
    }
    return out;
}

std::string trimmed(std::string_view text) {
    const auto is_space = [](unsigned char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' ||
               c == '\v';
    };
    while (!text.empty() && is_space(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

}  // namespace

Colour class_colour(const Project& project, std::string_view class_name) {
    const auto found = std::find(project.classes.begin(),
                                 project.classes.end(), class_name);
    if (found == project.classes.end()) return kClassColours[0];
    return kClassColours[static_cast<size_t>(found - project.classes.begin()) %
                         std::size(kClassColours)];
}

Colour ring_colour(std::string_view object_id) {
    // sha256 and nothing weaker: the Python app runs where md5 is refused,
    // and both programs must give an object the same colour.
    const std::string hex = sha256_hex(object_id);
    const int first = std::stoi(hex.substr(0, 2), nullptr, 16);
    return kRingPalette[static_cast<size_t>(first) % std::size(kRingPalette)];
}

// -- how the labels are drawn ---------------------------------------------------

std::optional<Point> Session::marker_place(const ImageEntry& image,
                                           const Label& label,
                                           const Layer* layer,
                                           bool& follows_image) const {
    follows_image = false;
    if (layer != nullptr && !layer->geo()) {
        // A plain picture, or an image shown as stored: by its pixels,
        // and seen only while the image is.
        follows_image = true;
        return Point{layer->bounds.west + label.pixel_x * kPixelZoneScale,
                     layer->bounds.north - label.pixel_y * kPixelZoneScale};
    }
    // On the map a label is where it is on the ground, whether its image
    // is shown or not.
    const auto ground = image.ground_of(label);
    if (!ground) return std::nullopt;
    double x = 0.0, y = 0.0;
    lonlat_to_mercator(ground->lon, ground->lat, x, y);
    if (layer != nullptr) x = layer->x_on(x);
    return Point{x, y};
}

void Session::rebuild_markers() {
    markers_.clear();
    markers_stale_ = false;
    markers_scene_ = scene_.version();

    struct Candidate {
        const Label* label = nullptr;
        const ImageEntry* image = nullptr;
        const Layer* layer = nullptr;
        Point at;
        bool placed = false;
        bool shown = false;
        // Full, a dot, or not drawn; and how many views a full one is for.
        int role = 0;           // 0 full, 1 dot, 2 hidden
        int views = 0;
    };
    std::vector<Candidate> all;
    all.reserve(project_.label_count());
    std::unordered_map<std::string_view, std::vector<size_t>> by_object;
    const bool one_per_object = marker_mode_ != MarkerMode::Every;

    for (const auto& image : project_.images()) {
        if (image->labels.empty()) continue;
        const Layer* layer = scene_.by_path(image->path);
        for (const Label& label : image->labels) {
            Candidate candidate;
            candidate.label = &label;
            candidate.image = image.get();
            candidate.layer = layer;
            bool follows = false;
            if (const auto at = marker_place(*image, label, layer, follows)) {
                candidate.at = *at;
                candidate.placed = true;
            }
            candidate.shown = candidate.placed &&
                              (!follows || (layer != nullptr && layer->visible));
            if (one_per_object && !label.object_id.empty() &&
                project_.object_size(label.object_id) >= 2) {
                by_object[label.object_id].push_back(all.size());
            }
            all.push_back(candidate);
        }
    }

    // One marker per linked object: which of its labels is the one drawn.
    for (auto& [object_id, members] : by_object) {
        if (members.size() < 2) continue;
        std::sort(members.begin(), members.end(), [&](size_t a, size_t b) {
            return all[a].label->id < all[b].label->id;
        });
        std::optional<size_t> primary;
        if (active_image_ != kNoLayer) {
            for (const size_t index : members) {
                const Layer* layer = all[index].layer;
                if (layer != nullptr && layer->id == active_image_) {
                    primary = index;
                    break;
                }
            }
        }
        if (!primary) {
            const auto asked = preferred_.find(std::string(object_id));
            if (asked != preferred_.end()) {
                for (const size_t index : members) {
                    if (all[index].label->id == asked->second) primary = index;
                }
            }
        }
        if (!primary) {
            // The one on the topmost shown layer; an image not on the map
            // counts between a shown layer and a hidden one.
            std::pair<int, double> best{-1, 0.0};
            for (const size_t index : members) {
                const Layer* layer = all[index].layer;
                const std::pair<int, double> rank =
                    layer == nullptr    ? std::pair<int, double>{1, 0.0}
                    : layer->visible    ? std::pair<int, double>{2, layer->z}
                                        : std::pair<int, double>{0, 0.0};
                if (rank > best) {
                    best = rank;
                    primary = index;
                }
            }
        }
        for (const size_t index : members) {
            if (primary && index == *primary) {
                all[index].views = static_cast<int>(members.size());
            } else {
                all[index].role = marker_mode_ == MarkerMode::Dots ? 1 : 2;
            }
        }
    }

    std::unordered_map<std::string_view, Colour> colours;
    const auto colour_of = [&](const std::string& class_name) {
        const auto known = colours.find(class_name);
        if (known != colours.end()) return known->second;
        const Colour colour = class_colour(project_, class_name);
        colours.emplace(class_name, colour);
        return colour;
    };
    const auto ring_of = [&](const Label& label) -> std::optional<Colour> {
        if (label.object_id.empty() ||
            project_.object_size(label.object_id) < 2) {
            return std::nullopt;
        }
        const auto known = ring_cache_.find(label.object_id);
        if (known != ring_cache_.end()) return known->second;
        const Colour colour = ring_colour(label.object_id);
        ring_cache_.emplace(label.object_id, colour);
        return colour;
    };
    const auto fill = [&](const Candidate& candidate) {
        const Label& label = *candidate.label;
        Marker marker;
        marker.id = label.id;
        marker.layer = candidate.layer != nullptr ? candidate.layer->id
                                                  : kNoLayer;
        marker.at = candidate.at;
        marker.label = &label;
        marker.image = candidate.image;
        marker.colour = colour_of(label.class_name);
        marker.ring = ring_of(label);
        marker.on_active = active_image_ != kNoLayer &&
                           marker.layer == active_image_;
        marker.rejected = label.review == kReviewRejected;
        marker.measured = label.length_m || label.width_m;
        marker.dot = candidate.role == 1;
        marker.views = candidate.views;
        if (!marker.dot) {
            marker.caption = label.class_name;
            if (marker.measured) {
                marker.caption +=
                    " (" + (label.length_m ? fixed(*label.length_m, 1) : "?") +
                    "\xC3\x97" +
                    (label.width_m ? fixed(*label.width_m, 1) : "?") + " m)";
            }
            if (marker.views > 1) {
                marker.caption += " \xC3\x97" + std::to_string(marker.views);
            }
        }
        if (!label.group_id.empty()) marker.tooltip = "Group: " + label.group_id;
        if (!label.description.empty()) {
            if (!marker.tooltip.empty()) marker.tooltip += "\n";
            marker.tooltip += label.description;
        }
        const auto made = label.attribution.find("created");
        if (made != label.attribution.end() && made->is_object()) {
            const auto by = made->find("by");
            if (by != made->end() && by->is_string()) {
                if (!marker.tooltip.empty()) marker.tooltip += "\n";
                marker.tooltip += "Labelled by " + by->get<std::string>();
            }
        }
        return marker;
    };

    markers_.reserve(all.size());
    for (const Candidate& candidate : all) {
        if (!candidate.shown || candidate.role == 2) continue;
        markers_.push_back(fill(candidate));
    }

    if (!scene_.stacked()) return;
    // Waterfall pulls overlapping images apart, so a label is drawn on
    // every other image of the stack that holds its place too, and is hit
    // there as the label it is.
    struct Stacked {
        const Layer* layer = nullptr;
        double west = 0.0, south = 0.0, east = 0.0, north = 0.0;
        bool boxed = false;
    };
    std::vector<Stacked> stack;
    for (const LayerId id : scene_.stack()) {
        const Layer* layer = scene_.get(id);
        if (layer == nullptr || !layer->placeable || !layer->visible) continue;
        Stacked entry;
        entry.layer = layer;
        const double corners[4][2] = {{0.0, 0.0},
                                      {double(layer->width), 0.0},
                                      {double(layer->width),
                                       double(layer->height)},
                                      {0.0, double(layer->height)}};
        entry.boxed = true;
        entry.west = entry.south = 1e300;
        entry.east = entry.north = -1e300;
        for (const auto& corner : corners) {
            const auto place = layer->pixel_to_latlon(corner[0], corner[1]);
            if (!place) {
                entry.boxed = false;
                break;
            }
            entry.west = std::min(entry.west, place->lon);
            entry.east = std::max(entry.east, place->lon);
            entry.south = std::min(entry.south, place->lat);
            entry.north = std::max(entry.north, place->lat);
        }
        constexpr double kPad = 1e-6;
        entry.west -= kPad;
        entry.south -= kPad;
        entry.east += kPad;
        entry.north += kPad;
        // Corners either side of 180 degrees span nearly the whole world
        // and leave out the image itself: no quick answer from the box.
        if (entry.east - entry.west > 180.0) entry.boxed = false;
        stack.push_back(entry);
    }
    if (stack.empty()) return;
    for (const Candidate& candidate : all) {
        // A label another view of its object stands for is not projected
        // either; nor one on a plain picture, which has no place on the
        // ground.
        if (candidate.role != 0 || candidate.layer == nullptr ||
            !candidate.layer->placeable) {
            continue;
        }
        const auto ground = candidate.image->ground_of(*candidate.label);
        if (!ground) continue;
        for (const Stacked& entry : stack) {
            if (entry.layer == candidate.layer) continue;
            if (entry.boxed &&
                !(ground->lon >= entry.west && ground->lon <= entry.east &&
                  ground->lat >= entry.south && ground->lat <= entry.north)) {
                continue;
            }
            const auto pixel =
                entry.layer->latlon_to_pixel(ground->lat, ground->lon);
            if (!pixel || !entry.layer->holds_pixel((*pixel)[0], (*pixel)[1])) {
                continue;
            }
            Marker marker = fill(candidate);
            marker.projection = true;
            marker.layer = entry.layer->id;
            marker.on_active = false;
            marker.at = {entry.layer->bounds.west +
                             (*pixel)[0] * kPixelZoneScale,
                         entry.layer->bounds.north -
                             (*pixel)[1] * kPixelZoneScale};
            markers_.push_back(std::move(marker));
        }
    }
}

const std::vector<Marker>& Session::markers() {
    if (markers_stale_ || markers_scene_ != scene_.version()) rebuild_markers();
    return markers_;
}

LabelId Session::label_at(double sx, double sy) {
    // A marker's hit area is twice the marker, a dot's no smaller. Of the
    // markers holding the point: the nearest, then the latest drawn.
    const double reach = kMarkerPixels;
    LabelId best = 0;
    double best_distance = 0.0;
    LabelId projected = 0;
    for (const Marker& marker : markers()) {
        const Point at = camera_.to_screen(marker.at.x, marker.at.y);
        const double dx = at.x - sx;
        const double dy = at.y - sy;
        if (std::abs(dx) > reach || std::abs(dy) > reach) continue;
        if (marker.projection) {
            if (projected == 0) projected = marker.id;
            continue;
        }
        const double distance = dx * dx + dy * dy;
        if (best == 0 || distance <= best_distance) {
            best = marker.id;
            best_distance = distance;
        }
    }
    return best != 0 ? best : projected;
}

LabelId Session::label_under_pointer() {
    if (!pointer_inside_) return 0;
    return label_at(pointer_.x, pointer_.y);
}

const Marker* Session::marker_of(LabelId id) {
    for (const Marker& marker : markers()) {
        if (marker.id == id && !marker.projection) return &marker;
    }
    return nullptr;
}

void Session::set_active_image(LayerId id) {
    if (active_image_ == id) return;
    active_image_ = id;
    markers_stale_ = true;
    touch();
}

// -- recording --------------------------------------------------------------------

bool Session::record(std::string_view name, const EditScope& scope,
                     const std::function<void()>& change) {
    const bool recorded = history_.edit(project_, name, scope, change);
    edited();
    return recorded;
}

std::vector<LabelId> Session::object_ids_of(std::initializer_list<LabelId> ids) {
    std::vector<LabelId> all;
    for (const LabelId id : ids) {
        const auto found = project_.find_label(id);
        if (!found) continue;
        all.push_back(id);
        if (found.label->object_id.empty()) continue;
        for (const LabelId other :
             project_.object_label_ids(found.label->object_id)) {
            all.push_back(other);
        }
    }
    std::sort(all.begin(), all.end());
    all.erase(std::unique(all.begin(), all.end()), all.end());
    return all;
}

void Session::stamp(Label& label, std::string_view what) {
    const Json made = geolabeller::stamp(user());
    if (made.is_null()) return;
    if (!label.attribution.is_object()) label.attribution = Json::object();
    label.attribution[std::string(what)] = made;
}

void Session::end_gestures_without_a_label() {
    const auto there = [&](LabelId id) {
        return static_cast<bool>(project_.find_label(id));
    };
    if (move_label_ != 0 && !there(move_label_)) end_move();
    if (box_anchor_ != 0 && !there(box_anchor_)) end_box_link();
    if (link_source_ != 0 && !there(link_source_)) end_link();
    if (chain_anchor_ != 0 && !there(chain_anchor_)) chain_anchor_ = 0;
    for (auto it = chain_members_.begin(); it != chain_members_.end();) {
        it = there(*it) ? std::next(it) : chain_members_.erase(it);
    }
}

// -- edits ------------------------------------------------------------------------

void Session::place_label(const Layer& layer, const PointOnLayer& at) {
    if (current_class_.empty()) {
        say("No class selected");
        return;
    }
    LabelId made = 0;
    const std::string path = layer.path;
    const std::string name = layer.name;
    const bool by_pixel = !layer.geo();
    record("Place label", {}, [&] {
        Label& label = project_.add_label(
            current_class_, at.px, at.py, at.lon, at.lat, layer.name,
            layer.group, layer.path, active_description());
        stamp(label, "created");
        made = label.id;
    });
    char text[512];
    if (by_pixel) {
        std::snprintf(text, sizeof text,
                      "Added label: %s at pixel (%.1f, %.1f) on %s",
                      current_class_.c_str(), at.px, at.py, name.c_str());
    } else {
        std::snprintf(text, sizeof text, "Added label: %s at (%.6f, %.6f) on %s",
                      current_class_.c_str(), at.lon.value_or(0.0),
                      at.lat.value_or(0.0), name.c_str());
    }
    say(text);
    // At a cycle's stop: joined to the stop's object.
    link_to_stop_object(made, path);
}

void Session::remove_label(LabelId id) {
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = {id};
    scope.coalesce = history_.turn_token();
    record("Remove label", scope, [&] { project_.remove_label(id); });
    end_gestures_without_a_label();
    say("Removed label");
}

int Session::remove_close_labels(const std::vector<LabelId>& ids) {
    std::vector<LabelId> going;
    for (const LabelId id : ids) {
        if (project_.find_label(id) &&
            std::find(going.begin(), going.end(), id) == going.end()) {
            going.push_back(id);
        }
    }
    if (going.empty()) return 0;
    EditScope scope;
    scope.labels = going;
    record("Remove close labels", scope, [&] {
        for (const LabelId id : going) project_.remove_label(id);
    });
    end_gestures_without_a_label();
    const int count = static_cast<int>(going.size());
    say("Removed " + std::to_string(count) + " close label" +
            (count == 1 ? "" : "s"),
        3000);
    return count;
}

void Session::link_labels(LabelId first, LabelId second) {
    EditScope scope;
    scope.labels = object_ids_of({first, second});
    scope.coalesce = history_.turn_token();
    std::string object_id;
    record("Link labels", scope, [&] {
        object_id = project_.link_labels(first, second);
        if (object_id.empty()) return;
        for (const LabelId id : {first, second}) {
            if (const auto found = project_.find_label(id)) {
                stamp(*found.label, "link");
            }
        }
    });
    if (object_id.empty()) {
        say("Failed to link labels");
        return;
    }
    say("Linked labels (object has " +
        std::to_string(project_.object_size(object_id)) + " labels)");
}

void Session::unlink_label(LabelId id) {
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = object_ids_of({id});
    scope.coalesce = history_.turn_token();
    record("Unlink label", scope, [&] { project_.unlink_label(id); });
    say("Label unlinked from object");
}

void Session::set_description(LabelId id, std::string_view text) {
    if (!project_.find_label(id)) return;
    const std::string wanted = trimmed(text);
    EditScope scope;
    scope.labels = {id};
    record("Describe label", scope, [&] {
        const auto found = project_.find_label(id);
        if (found.label->description == wanted) return;
        found.label->description = wanted;
        stamp(*found.label, "description");
    });
    say(wanted.empty() ? "Description cleared" : "Description saved");
}

void Session::set_group_id(LabelId id, std::string_view text) {
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = object_ids_of({id});
    std::vector<LabelId> changed;
    record("Set group ID", scope, [&] {
        changed = project_.set_group_id(id, text);
        for (const LabelId other : changed) {
            if (const auto found = project_.find_label(other)) {
                stamp(*found.label, "group_id");
            }
        }
    });
    const auto found = project_.find_label(id);
    const std::string note =
        changed.size() > 1
            ? " across " + std::to_string(changed.size()) + " linked labels"
            : std::string();
    say((found && !found.label->group_id.empty() ? "Group ID set"
                                                 : "Group ID cleared") +
            note,
        4000);
}

void Session::set_label_class(LabelId id, std::string_view class_name,
                              bool whole_object) {
    const std::string wanted = trimmed(class_name);
    if (wanted.empty() || !project_.find_label(id)) return;
    const std::vector<LabelId> ids =
        whole_object ? object_ids_of({id}) : std::vector<LabelId>{id};
    const bool new_class =
        std::find(project_.classes.begin(), project_.classes.end(), wanted) ==
        project_.classes.end();
    if (new_class && wanted == kReservedClass) {
        say(std::string("'") + kReservedClass +
                "' is reserved for the HDF5 export's negatives and cannot "
                "be a class.",
            6000);
        return;
    }
    std::vector<LabelId> changed;
    for (const LabelId other : ids) {
        const auto found = project_.find_label(other);
        if (found && found.label->class_name != wanted) changed.push_back(other);
    }
    if (changed.empty()) return;
    EditScope scope;
    scope.labels = ids;
    if (new_class) scope.lists = {ProjectList::Classes};
    record("Change class", scope, [&] {
        if (new_class) project_.add_class(wanted);
        for (const LabelId other : changed) {
            const auto found = project_.find_label(other);
            found.label->class_name = wanted;
            stamp(*found.label, "class");
        }
    });
    if (new_class) refresh_class_box();
    say((new_class ? "New class '" + wanted + "'. " : std::string()) +
            "Class changed to " + wanted +
            (changed.size() > 1 ? " on " + std::to_string(changed.size()) +
                                      " labels of the object"
                                : std::string()),
        4000);
}

void Session::toggle_image_of(LabelId id) {
    const auto found = project_.find_label(id);
    if (!found) return;
    const Layer* layer = scene_.by_path(found.image->path);
    if (layer == nullptr) return;
    set_layer_visible(layer->id, !layer->visible);
}

void Session::toggle_hard_negative(LayerId id) {
    const Layer* layer = scene_.get(id);
    if (layer == nullptr) return;
    const ImageEntry* image = project_.image(layer->path);
    if (image == nullptr) return;
    const bool flagged = !image->hard_negative_source;
    const std::string path = layer->path;
    const std::string name = layer->name;
    EditScope scope;
    scope.images = {path};
    record("Flag hard negative source", scope,
           [&] { project_.set_hard_negative_source(path, flagged); });
    say(flagged ? name + " flagged as a hard negative source"
                : name + " is no longer a hard negative source",
        4000);
}

void Session::clear_all_labels() {
    if (project_.label_count() == 0) return;
    EditScope scope;
    scope.all_labels = true;
    record("Clear all labels", scope, [&] { project_.clear_labels(); });
    end_gestures_without_a_label();
    say("All labels cleared");
}

// -- moving a label ---------------------------------------------------------------

bool Session::warn_before_cross_image_move() const {
    return settings_.flag(kWarnMoveKey, true);
}

void Session::set_warn_before_cross_image_move(bool on) {
    settings_.set_flag(kWarnMoveKey, on);
    touch();
}

MovePlan Session::plan_move(LabelId id, const Layer& target,
                            const PointOnLayer& at) {
    MovePlan plan;
    const auto found = project_.find_label(id);
    if (!found) return plan;
    const Label& label = *found.label;
    plan.label = id;
    plan.pixel_x = at.px;
    plan.pixel_y = at.py;
    plan.lon = at.lon;
    plan.lat = at.lat;
    plan.target = target.id;
    plan.other_image = path_key(target.path) != path_key(found.image->path);
    if (!plan.other_image) return plan;

    // Masks are run-lengths over the image they were painted on, and the
    // pixel angle an angle in that image's grid: neither means anything on
    // another. The true-north heading does, and is turned into the new
    // image's pixel angle where that has georeferencing.
    if (label.masks.is_array() && !label.masks.empty()) {
        plan.lost.push_back("its " + std::to_string(label.masks.size()) +
                            " mask(s)");
    }
    const ImageEntry* target_image = project_.image(target.path);
    if (label.orientation_deg && target_image != nullptr && at.lon && at.lat) {
        plan.pixel_angle = pixel_angle_from_heading(
            label.orientation_deg, LatLon{*at.lat, *at.lon}, *target_image);
    }
    if (!plan.pixel_angle &&
        (label.orientation_px_rad || label.orientation_deg)) {
        plan.lost.push_back("its orientation");
    }
    if (warn_before_cross_image_move()) {
        plan.question = "Label #" + std::to_string(label.id) + " (" +
                        label.class_name + ") is on " + found.image->name +
                        ".\n\nMove it to " + target.name + "?";
        if (!plan.lost.empty()) {
            plan.question += "\n\nIt will lose " + joined(plan.lost, " and ") +
                             ", recorded on " + found.image->name +
                             "'s pixels.";
        }
    }
    return plan;
}

void Session::apply_move(const MovePlan& plan, bool keep_warning) {
    const auto found = project_.find_label(plan.label);
    const Layer* target = scene_.get(plan.target);
    if (!found || target == nullptr) return;
    if (!keep_warning) set_warn_before_cross_image_move(false);
    const std::string target_path = target->path;
    const std::string target_name = target->name;
    const std::string target_group = target->group;
    EditScope scope;
    scope.labels = {plan.label};
    if (!project_.has_image(target_path)) scope.images = {target_path};
    record("Move label", scope, [&] {
        project_.move_label(plan.label, plan.pixel_x, plan.pixel_y, plan.lon,
                            plan.lat,
                            plan.other_image ? target_path : std::string(),
                            target_name, target_group);
        const auto moved = project_.find_label(plan.label);
        if (!moved) return;
        if (plan.other_image) {
            moved.label->masks = Json::array();
            moved.label->orientation_px_rad = plan.pixel_angle;
            moved.label->orientation_derived = plan.pixel_angle.has_value();
            if (!plan.pixel_angle) moved.label->orientation_deg.reset();
        }
        stamp(*moved.label, "position");
    });
    std::string text = "Moved label #" + std::to_string(plan.label);
    if (plan.other_image) {
        text += " to " + target_name;
        if (!plan.lost.empty()) {
            text += " - without " + joined(plan.lost, " and ");
        }
    }
    say(text, 5000);
}

std::optional<MovePlan> Session::take_move_question() {
    std::optional<MovePlan> waiting;
    waiting.swap(move_question_);
    return waiting;
}

void Session::cancel_move_question() {
    say("Move cancelled - the label is where it was", 4000);
}

// -- showing a label --------------------------------------------------------------

void Session::reveal_label(LabelId id) {
    const auto found = project_.find_label(id);
    if (!found) return;
    Layer* shown = scene_.by_path(found.image->path);
    if (shown == nullptr) return;
    const Layer* layer = shown;
    if (!there_now(*shown)) {
        say("Image not found: " + found.image->path +
                " - use File > Locate Missing Images",
            6000);
        return;
    }
    const LayerId layer_id = layer->id;
    if (!found.label->object_id.empty()) {
        // With one marker per object, this is the one of its object drawn.
        preferred_[found.label->object_id] = id;
        markers_stale_ = true;
    }
    if (waterfall_go_to(layer_id)) {
        // Its image is one of the run's: shown as stored, the label in it
        // as close as on the map.
        layer = scene_.get(layer_id);
        const auto metres = map_metres_per_unit(*layer);
        if (!metres) {
            zoom_to_layer(layer_id);
            return;
        }
        // Ten metres of ground across, by the image's own pixel size.
        const double x =
            layer->bounds.west + found.label->pixel_x * kPixelZoneScale;
        const double y =
            layer->bounds.north - found.label->pixel_y * kPixelZoneScale;
        const double half = 5.0 / *metres;
        zoom_to_world({x - half, y - half, x + half, y + half});
        return;
    }
    set_layer_visible(layer_id, true);
    layer = scene_.get(layer_id);
    const auto ground =
        layer->geo() ? found.image->ground_of(*found.label) : std::nullopt;
    if (ground) {
        zoom_to_point(ground->lon, ground->lat, 10.0, layer_id);
    } else {
        // A plain picture has no place on the ground: the image is framed.
        zoom_to_layer(layer_id);
    }
}

void Session::bring_into_view(LabelId id) {
    const auto found = project_.find_label(id);
    if (!found) return;
    if (mode_ == Mode::Waterfall) {
        // One image of the run at a time, each in a place of its own: the
        // run goes to the label's image; a label off the run is left.
        const Layer* layer = scene_.by_path(found.image->path);
        if (layer == nullptr || !waterfall_go_to(layer->id)) return;
    }
    const Marker* marker = marker_of(id);
    if (marker == nullptr) return;
    if (!camera_.bounds().contains(marker->at.x, marker->at.y)) {
        camera_.centre_on(marker->at.x, marker->at.y);
        frame_waiting_.reset();
        touch();
    }
}

// -- undo -------------------------------------------------------------------------

void Session::sync_layers_with_project() {
    // An undone removal brings image records back, a redone one takes them
    // away again; a re-seat undone gives an image its old shape.
    std::vector<LayerId> gone;
    for (const LayerId id : scene_.order()) {
        const Layer* layer = scene_.get(id);
        if (layer != nullptr && !project_.has_image(layer->path)) {
            gone.push_back(id);
        }
    }
    for (const LayerId id : gone) {
        forget_layer(id);
        if (TreeNode* node = tree_.node_of(id)) tree_.remove(node);
        scene_.remove(id);
    }
    std::vector<std::pair<LayerId, std::string>> back;
    for (const auto& image : project_.images()) {
        Layer* layer = scene_.by_path(image->path);
        if (layer == nullptr) {
            back.emplace_back(add_layer_for(*image, false)->id, image->path);
            continue;
        }
        FileHeader header;
        header.width = image->original_width;
        header.height = image->original_height;
        header.affine = image->affine;
        header.crs = image->crs_key();
        // A file found not to be as it was recorded is drawn by the file,
        // whatever the record says now: a re-seat taken back gives the
        // record its old shape, and the file is still the one on disk.
        const auto seen = file_headers_.find(layer->id);
        if (seen != file_headers_.end()) header = seen->second;
        if (header.width != layer->width || header.height != layer->height ||
            header.affine != layer->affine || !(header.crs == layer->crs)) {
            scene_.rehead(layer->id, header);
        }
    }
    if (!gone.empty()) tree_.drop_empty_groups();
    // An image taken out because its file was missing is missing still.
    look_for_files(std::move(back), false);
}

void Session::after_history(const Step& step, std::string_view verb) {
    if (!step.images.empty() || step.image_order) sync_layers_with_project();
    if (step.carries(ProjectList::Classes)) refresh_class_box();
    if (step.carries(ProjectList::Descriptions) &&
        description_index_ > static_cast<int>(project_.descriptions.size())) {
        description_index_ = 0;
    }
    object_index_.reset();
    edited();
    end_gestures_without_a_label();
    const std::vector<LabelId> ids = step.label_ids();
    if (ids.size() == 1) bring_into_view(ids.front());
    say(std::string(verb) + ": " + step.name, 4000);
}

bool Session::undo() {
    const Step* step = history_.undo(project_);
    if (step == nullptr) {
        say("Nothing to undo", 2000);
        return false;
    }
    after_history(*step, "Undid");
    return true;
}

bool Session::redo() {
    const Step* step = history_.redo(project_);
    if (step == nullptr) {
        say("Nothing to redo", 2000);
        return false;
    }
    after_history(*step, "Redid");
    return true;
}

// -- the Class and Description boxes ----------------------------------------------

void Session::refresh_class_box() {
    const auto& classes = project_.classes;
    if (std::find(classes.begin(), classes.end(), current_class_) ==
        classes.end()) {
        current_class_ = classes.empty() ? std::string() : classes.front();
    }
    if (!class_switched_) own_class_ = current_class_;
    touch();
}

void Session::choose_class(std::string_view name) {
    const auto& classes = project_.classes;
    if (std::find(classes.begin(), classes.end(), name) == classes.end()) {
        return;
    }
    // The user's choice: what the box comes back to away from a cycle's
    // stop - also when it is the class a stop shows already.
    current_class_ = std::string(name);
    own_class_ = current_class_;
    class_switched_ = false;
    touch();
}

bool Session::choose_class_number(int number) {
    if (number < 1 || number > static_cast<int>(project_.classes.size())) {
        return false;
    }
    choose_class(project_.classes[static_cast<size_t>(number - 1)]);
    return true;
}

void Session::set_class_by_cycle(std::string_view name) {
    current_class_ = std::string(name);
    touch();
}

std::string Session::active_description() const {
    if (description_index_ <= 0 ||
        description_index_ > static_cast<int>(project_.descriptions.size())) {
        return {};
    }
    return project_.descriptions[static_cast<size_t>(description_index_ - 1)];
}

void Session::set_description_index(int number) {
    if (number < 0 || number > static_cast<int>(project_.descriptions.size())) {
        return;
    }
    description_index_ = number;
    touch();
}

bool Session::choose_description(int number) {
    if (number < 0 || number > static_cast<int>(project_.descriptions.size())) {
        return false;
    }
    // The preset already in hand switches itself off: its own key again
    // goes back to none.
    if (number == description_index_) number = 0;
    description_index_ = number;
    const std::string text = number == 0
                                 ? std::string("Description: none")
                                 : "Description: " + active_description();
    say(text, 2000);
    // Over the imagery, where the eyes are.
    notice(text);
    return true;
}

int Session::labels_of_classes(const std::vector<std::string>& classes) const {
    int count = 0;
    for (const auto& image : project_.images()) {
        for (const Label& label : image->labels) {
            if (std::find(classes.begin(), classes.end(), label.class_name) !=
                classes.end()) {
                ++count;
            }
        }
    }
    return count;
}

void Session::set_classes(const std::vector<std::string>& classes) {
    std::vector<std::string> removed;
    for (const std::string& name : project_.classes) {
        if (std::find(classes.begin(), classes.end(), name) == classes.end()) {
            removed.push_back(name);
        }
    }
    EditScope scope;
    scope.all_labels = !removed.empty();
    scope.lists = {ProjectList::Classes};
    record("Edit classes", scope, [&] {
        // Each removed class and its labels first: remove_class does
        // nothing once the name is off the list.
        for (const std::string& name : removed) project_.remove_class(name);
        project_.classes = classes;
    });
    refresh_class_box();
    end_gestures_without_a_label();
}

int Session::rename_class(std::string_view old_name, std::string_view new_name) {
    const std::string from(old_name);
    const std::string to = trimmed(new_name);
    const auto& classes = project_.classes;
    if (to.empty() || to == from ||
        std::find(classes.begin(), classes.end(), from) == classes.end()) {
        return 0;
    }
    EditScope scope;
    for (const auto& image : project_.images()) {
        for (const Label& label : image->labels) {
            if (label.class_name == from) scope.labels.push_back(label.id);
        }
    }
    // What the old review memory says a chip became is renamed too.
    scope.lists = {ProjectList::Classes, ProjectList::ModelReview};
    const bool was_current = current_class_ == from;
    int count = 0;
    record("Rename class", scope,
           [&] { count = project_.rename_class(from, to); });
    // The user's class, whatever a cycle's stop shows meanwhile.
    if (own_class_ == from) own_class_ = to;
    if (was_current) current_class_ = to;
    refresh_class_box();
    object_index_.reset();
    say("Renamed " + from + " to " + to + ": " + std::to_string(count) +
            " label" + plural(static_cast<size_t>(count), "", "s"),
        5000);
    return count;
}

void Session::set_descriptions(const std::vector<std::string>& descriptions) {
    // Presets only seed new labels: nothing on the labels there are to
    // reconcile.
    const std::string current = active_description();
    EditScope scope;
    scope.lists = {ProjectList::Descriptions};
    record("Edit description presets", scope,
           [&] { project_.descriptions = descriptions; });
    description_index_ = 0;
    for (size_t i = 0; i < project_.descriptions.size(); ++i) {
        if (!current.empty() && project_.descriptions[i] == current) {
            description_index_ = static_cast<int>(i) + 1;
        }
    }
}

std::vector<std::string> Session::mask_name_presets() const {
    // Seeded from the masks already painted, so the list is of use on a
    // project that has names in its masks and none in its presets.
    std::vector<std::string> presets = project_.mask_names;
    for (const std::string& name : mask_names_in_use(project_)) {
        if (std::find(presets.begin(), presets.end(), name) == presets.end()) {
            presets.push_back(name);
        }
    }
    return presets;
}

void Session::set_mask_names(const std::vector<std::string>& names) {
    EditScope scope;
    scope.lists = {ProjectList::MaskNames};
    record("Edit mask names", scope, [&] { project_.mask_names = names; });
}

}  // namespace geolabeller::view
