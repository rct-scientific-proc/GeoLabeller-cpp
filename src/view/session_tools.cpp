// Session: waypoints, going to a place, and the map menu's layer actions.

#include <algorithm>
#include <cmath>

#include "core/goto_location.h"
#include "core/identity.h"
#include "view/session.h"

namespace geolabeller::view {

namespace {

std::string stripped(std::string_view text) {
    while (!text.empty() &&
           (text.front() == ' ' || text.front() == '\t' ||
            text.front() == '\n' || text.front() == '\r')) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\t' || text.back() == '\n' ||
            text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

EditScope waypoint_scope() {
    EditScope scope;
    scope.lists = {ProjectList::Waypoints, ProjectList::NextWaypointId};
    return scope;
}

}  // namespace

Point Session::place_of(double lat, double lon) const {
    // Where a place given by latitude and longitude alone is drawn: one
    // world width east, past the map's edge, where a shown layer across
    // the 180 degree meridian holds that ground - the rule a label's
    // marker follows for its own layer.
    double x = 0.0, y = 0.0;
    lonlat_to_mercator(lon, lat, x, y);
    if (x < 0.0) {
        for (const LayerId id : scene_.visible()) {
            const Layer* layer = scene_.get(id);
            if (layer != nullptr && layer->wraps && layer->geo() &&
                layer->bounds.contains(x + kWorldWidth, y)) {
                return {x + kWorldWidth, y};
            }
        }
    }
    return {x, y};
}

// -- waypoints ----------------------------------------------------------------------

std::int64_t Session::add_waypoint(double lat, double lon,
                                   std::string_view name) {
    std::int64_t id = 0;
    std::string given;
    record("Add waypoint", waypoint_scope(), [&] {
        const Waypoint& made = project_.add_waypoint(lat, lon, name);
        id = made.id;
        given = made.name;
    });
    say("Added waypoint '" + given + "' at " +
            format_lat_lon(LatLon{lat, lon}),
        5000);
    return id;
}

void Session::go_to_waypoint(std::int64_t id) {
    const Waypoint* waypoint = project_.waypoint(id);
    if (waypoint == nullptr) return;
    zoom_to_point(waypoint->lon, waypoint->lat, goto_width_m_);
    say("Moved to waypoint '" + waypoint->name + "' - " +
            format_lat_lon(LatLon{waypoint->lat, waypoint->lon}),
        5000);
}

void Session::rename_waypoint(std::int64_t id, std::string_view name) {
    const std::string wanted = stripped(name);
    if (wanted.empty() || project_.waypoint(id) == nullptr) return;
    record("Rename waypoint", waypoint_scope(),
           [&] { project_.rename_waypoint(id, wanted); });
    if (const Waypoint* waypoint = project_.waypoint(id)) {
        say("Renamed waypoint to '" + waypoint->name + "'");
    }
}

void Session::remove_waypoint(std::int64_t id) {
    const Waypoint* waypoint = project_.waypoint(id);
    if (waypoint == nullptr) return;
    const std::string name = waypoint->name;
    record("Remove waypoint", waypoint_scope(),
           [&] { project_.remove_waypoint(id); });
    say("Removed waypoint '" + name + "'");
}

int Session::import_waypoints(const std::vector<FoundWaypoint>& fresh,
                              const std::string& source_name) {
    if (fresh.empty()) return 0;
    size_t added = 0;
    record("Import waypoints", waypoint_scope(),
           [&] { added = apply_import(project_, fresh).size(); });
    say("Imported " + std::to_string(added) + " waypoint(s) from " +
            source_name,
        5000);
    return static_cast<int>(added);
}

Session::GroundTruthImported Session::import_ground_truth(
    const ImportPlan& plan, const std::string& source_name,
    const DuplicateOptions& options) {
    GroundTruthImported done;
    done.step = history_.turn_token();
    EditScope scope = import_edit_scope(plan);
    scope.coalesce = done.step;
    // A window cannot be waited for in the middle of an edit: the pairs
    // are taken down, both of each kept, and decided afterwards.
    const AskDuplicates note = [&](std::vector<Overlap>& overlaps,
                                   const std::string&, const std::string&) {
        done.asked = overlaps;
        return false;
    };
    record(kImportStepName, scope, [&] {
        done.outcome = geolabeller::import_ground_truth(
            project_, plan, source_name, options, note, read_header_);
    });
    end_gestures_without_a_label();
    return done;
}

SettledDuplicates Session::settle_imported(const std::vector<Overlap>& answers,
                                           std::uint64_t step,
                                           const char* step_name) {
    EditScope scope;
    for (const Overlap& overlap : answers) {
        scope.labels.push_back(overlap.old_id);
        scope.labels.push_back(overlap.new_id);
    }
    scope.coalesce = step;
    RemovedDuplicates removed;
    record(step_name, scope,
           [&] { removed = resolve_overlaps(project_, answers); });
    end_gestures_without_a_label();
    SettledDuplicates settled;
    settled.clause = describe_duplicates(removed.removed_old,
                                         removed.removed_new, answers.size());
    settled.removed_old = std::move(removed.removed_old);
    settled.removed_new = std::move(removed.removed_new);
    return settled;
}

Session::ReviewImported Session::import_model_review(
    const std::vector<Chip>& chips, const std::string& source,
    const DuplicateOptions& options) {
    ReviewImported done;
    if (chips.empty()) return done;
    done.step = history_.turn_token();
    // A chip reviewed before may change the label it made, and one
    // labelled already the label it is near: those labels are the step's
    // to restore - and so are the labels a new one may displace as a
    // duplicate.
    std::set<LabelId> touched;
    std::vector<ImagePlace> places;
    places.reserve(chips.size());
    for (const Chip& chip : chips) {
        if (chip.earlier && chip.earlier->label_id) {
            touched.insert(*chip.earlier->label_id);
        }
        for (const Near& near : chip.near) touched.insert(near.label_id);
        places.push_back({chip.image_path, chip.pixel_x, chip.pixel_y});
    }
    const std::set<LabelId> nearby =
        nearby_ids(project_, places, options.distance_px);
    touched.insert(nearby.begin(), nearby.end());
    EditScope scope;
    scope.labels.assign(touched.begin(), touched.end());
    scope.lists = {ProjectList::Classes};
    scope.coalesce = done.step;
    // A window cannot be waited for in the middle of an edit: the pairs
    // are taken down, both of each kept, and decided afterwards.
    const AskDuplicates note = [&](std::vector<Overlap>& overlaps,
                                   const std::string&, const std::string&) {
        done.asked = overlaps;
        return false;
    };
    record(kReviewImportStepName, scope, [&] {
        done.result = apply_verdicts(project_, chips, source,
                                     geolabeller::stamp(user()));
        // A label asked for beside one already there is not a duplicate
        // of it: the user said so.
        const std::set<LabelId> spared = [&] {
            std::set<LabelId> ids(done.result.changed_ids.begin(),
                                  done.result.changed_ids.end());
            ids.insert(done.result.as_new_ids.begin(),
                       done.result.as_new_ids.end());
            return ids;
        }();
        std::vector<LabelId> added;
        for (const LabelId id : done.result.label_ids) {
            if (!spared.contains(id)) added.push_back(id);
        }
        const std::vector<Overlap> pairs =
            find_overlaps(project_, added, options.distance_px);
        done.settled = settle_duplicates(project_, added, options, note,
                                         "Already here", source);
        // A note names the label kept, not a duplicate removed (3.0.0);
        // an Ask answered later does the same (settle_imported's caller).
        name_kept_labels(done.result, project_, pairs, done.settled.removed_new);
    });
    end_gestures_without_a_label();
    return done;
}

size_t Session::drop_review_memory(const MigratedMemory& migrated, bool written) {
    const size_t dropped = drop_moved_memory(project_.model_review, migrated, written);
    if (dropped > 0) {
        changed_outside_history_ = true;
        edited();
    }
    return dropped;
}

void Session::set_waypoints_shown(bool shown) {
    if (waypoints_shown_ == shown) return;
    waypoints_shown_ = shown;
    touch();
}

std::int64_t Session::waypoint_at(double sx, double sy) const {
    if (waypoints_hidden()) return 0;
    // The mark is a ring with four arms, fourteen pixels from its middle.
    constexpr double kReach = 15.0;
    for (const Waypoint& waypoint : project_.waypoints) {
        const Point place = place_of(waypoint.lat, waypoint.lon);
        const Point at = camera_.to_screen(place.x, place.y);
        if (std::abs(at.x - sx) <= kReach && std::abs(at.y - sy) <= kReach) {
            return waypoint.id;
        }
    }
    return 0;
}

// -- going to a place ---------------------------------------------------------------

void Session::go_to(double lat, double lon, double width_m) {
    if (width_m > 0.0) goto_width_m_ = width_m;
    zoom_to_point(lon, lat, goto_width_m_);
    overlay_.crosshair = place_of(lat, lon);
    say("Moved to " + format_lat_lon(LatLon{lat, lon}) +
            " - press Escape to clear the marker",
        8000);
}

// -- the map menu's layer actions ----------------------------------------------------

void Session::select_layers_in_view(bool select) {
    const std::vector<LayerId> seen = scene_.in_view(camera_.bounds());
    if (select) {
        // "Select layers in view": every image the view touches goes on.
        set_layers_visible(seen, true);
        return;
    }
    // "Unselect layers outside view": the rest go off.
    const std::unordered_set<LayerId> inside(seen.begin(), seen.end());
    std::vector<LayerId> outside;
    for (const LayerId id : scene_.order()) {
        if (inside.count(id) == 0) outside.push_back(id);
    }
    set_layers_visible(outside, false);
}

}  // namespace geolabeller::view
