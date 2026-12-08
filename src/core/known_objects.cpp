#include "core/known_objects.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

#include "core/canonical_path.h"
#include "core/hypot.h"

namespace geolabeller {

namespace {

std::wstring widen(const std::string& text) {
    const int size = MultiByteToWideChar(
        CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(std::max(size, 0)), L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.data(),
                            static_cast<int>(text.size()), wide.data(), size);
    }
    return wide;
}

std::string narrow(const std::wstring& wide) {
    const int size = WideCharToMultiByte(
        CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0,
        nullptr, nullptr);
    std::string text(static_cast<size_t>(std::max(size, 0)), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                            static_cast<int>(wide.size()), text.data(), size,
                            nullptr, nullptr);
    }
    return text;
}

// Python's a % b for b > 0: the remainder takes the divisor's sign.
double python_mod(double a, double b) {
    double mod = std::fmod(a, b);
    if (mod != 0.0) {
        if (mod < 0.0) mod += b;
    } else {
        mod = 0.0;
    }
    return mod;
}

// numpy's hypot, which is the C runtime's.
double runtime_hypot(double x, double y) { return std::hypot(x, y); }

// The tuple (-y, x) of one stop before another's, as Python compares
// tuples: by the first part that differs.
bool reads_before(const Stop& a, const Stop& b) {
    const double first = -a.y;
    const double second = -b.y;
    if (first != second) return first < second;
    return a.x < b.x;
}

bool finite(const MapPoint& point) {
    return std::isfinite(point.x) && std::isfinite(point.y);
}

// object_from, with each member's path key worked out by the caller (an
// index asks once per image, not once per label).
std::optional<KnownObject> make_object(
    std::string_view object_id, std::span<const ObjectMember> members,
    std::span<const std::string* const> keys) {
    KnownObject obj;
    obj.object_id = std::string(object_id);
    // class -> labels, in the order first met
    std::vector<std::pair<const std::string*, int>> counts;
    for (size_t i = 0; i < members.size(); ++i) {
        const Label& label = *members[i].label;
        const ImageEntry& image = *members[i].image;
        obj.paths.insert(*keys[i]);
        obj.classes.insert(label.class_name);
        const auto counted =
            std::find_if(counts.begin(), counts.end(), [&](const auto& one) {
                return *one.first == label.class_name;
            });
        if (counted == counts.end()) {
            counts.emplace_back(&label.class_name, 1);
        } else {
            ++counted->second;
        }
        if (obj.name.empty()) {
            obj.name = label.class_name;
            if (!label.group_id.empty()) {
                obj.name += " '" + label.group_id + "'";
            }
        }
        const std::optional<LatLon> ground = image.ground_of(label);
        if (!ground) continue;
        const MapPoint at = to_mercator(*ground);
        // A latitude of -90, or a ground place that is no number, is
        // nowhere on the map: the label counts as one without a place.
        if (!finite(at)) continue;
        obj.places.push_back({label.id, at.x, at.y});
    }
    if (obj.places.empty()) return std::nullopt;

    std::vector<double> xs;
    xs.reserve(obj.places.size());
    for (const ObjectPlace& place : obj.places) xs.push_back(place.x);
    xs = median_x(std::move(xs));
    std::vector<MapPoint> views;
    views.reserve(obj.places.size());
    for (size_t i = 0; i < obj.places.size(); ++i) {
        views.push_back({xs[i], obj.places[i].y});
    }
    obj.clump = clump(views);

    std::vector<double> clump_xs;
    std::vector<double> clump_ys;
    for (const MapPoint& view : obj.clump) {
        clump_xs.push_back(view.x);
        clump_ys.push_back(view.y);
    }
    obj.x = median(std::move(clump_xs));
    obj.y = median(std::move(clump_ys));
    // Back from the one side of 180 degrees median_x brought them to.
    if (obj.x > kWorldWidth / 2.0) obj.x -= kWorldWidth;
    for (MapPoint& view : obj.clump) {
        if (view.x > kWorldWidth / 2.0) view.x -= kWorldWidth;
    }

    // The first of equals: the class first met, the name's.
    const auto most = std::max_element(
        counts.begin(), counts.end(),
        [](const auto& a, const auto& b) { return a.second < b.second; });
    obj.class_name = *most->first;
    return obj;
}

}  // namespace

std::string path_key(std::string_view path) {
    std::string text = canonical_path(path);
    if (text.empty()) return text;
    std::replace(text.begin(), text.end(), '/', '\\');
    const std::wstring wide = widen(text);
    // The call Python's os.path.normcase makes.
    const int size =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(),
                      static_cast<int>(wide.size()), nullptr, 0, nullptr,
                      nullptr, 0);
    if (size <= 0) return text;
    std::wstring lowered(static_cast<size_t>(size), L'\0');
    const int mapped =
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.data(),
                      static_cast<int>(wide.size()), lowered.data(), size,
                      nullptr, nullptr, 0);
    lowered.resize(static_cast<size_t>(std::max(mapped, 0)));
    return narrow(lowered);
}

MapPoint to_mercator(const LatLon& place) {
    // Python's math.radians is a multiplication by pi / 180, and every
    // operation here is in the order app/known_objects.py has it.
    const double to_radians = std::numbers::pi / 180.0;
    const double x = place.lon * to_radians * kEarthRadius;
    const double y = std::log(std::tan(std::numbers::pi / 4.0 +
                                       place.lat * to_radians / 2.0)) *
                     kEarthRadius;
    return {x, y};
}

LatLon to_lonlat(const MapPoint& point) {
    const double to_degrees = 180.0 / std::numbers::pi;
    double lon = point.x / kEarthRadius * to_degrees;
    lon = python_mod(lon + 180.0, 360.0) - 180.0;
    const double lat = (2.0 * std::atan(std::exp(point.y / kEarthRadius)) -
                        std::numbers::pi / 2.0) *
                       to_degrees;
    return {lat, lon};
}

double x_on(const std::optional<MapBounds>& bounds, bool wraps, double x) {
    if (wraps && bounds && x < bounds->west) return x + kWorldWidth;
    return x;
}

double median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    // Stable, as Python's sort is: of 0.0 and -0.0 the first stays first.
    std::stable_sort(values.begin(), values.end());
    const size_t middle = values.size() / 2;
    if (values.size() % 2 == 1) return values[middle];
    return (values[middle - 1] + values[middle]) / 2.0;
}

std::vector<double> median_x(std::vector<double> xs) {
    if (xs.empty()) return xs;
    const auto [low, high] = std::minmax_element(xs.begin(), xs.end());
    if (*high - *low > kWorldWidth / 2.0) {
        for (double& x : xs) {
            if (x < 0.0) x += kWorldWidth;
        }
    }
    return xs;
}

std::vector<MapPoint> clump(const std::vector<MapPoint>& points) {
    const size_t n = points.size();
    if (n < 2) return points;
    const size_t k = std::max<size_t>(2, (n + 1) / 2);
    // Python has two ways to the same core, a loop with math.hypot and,
    // from kClumpRuntimeHypotFrom views, numpy: the same steps, another
    // hypot.
    const auto apart =
        n < kClumpRuntimeHypotFrom ? &python_hypot : &runtime_hypot;

    std::vector<double> from(n);
    const auto distances_from = [&](size_t centre) {
        for (size_t j = 0; j < n; ++j) {
            from[j] = apart(points[j].x - points[centre].x,
                            points[j].y - points[centre].y);
        }
    };

    // The view whose k-th nearest view is nearest; the first of equals.
    size_t best = 0;
    double best_radius = std::numeric_limits<double>::infinity();
    std::vector<double> sorted(n);
    for (size_t i = 0; i < n; ++i) {
        distances_from(i);
        sorted = from;
        const auto kth = sorted.begin() + static_cast<std::ptrdiff_t>(k - 1);
        std::nth_element(sorted.begin(), kth, sorted.end());
        if (*kth < best_radius) {
            best = i;
            best_radius = *kth;
        }
    }

    // With its k nearest: the core. Of views as near, the earlier.
    distances_from(best);
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return from[a] < from[b]; });
    order.resize(k);
    std::vector<double> core_xs;
    std::vector<double> core_ys;
    for (const size_t i : order) {
        core_xs.push_back(points[i].x);
        core_ys.push_back(points[i].y);
    }
    const double cx = median(std::move(core_xs));
    const double cy = median(std::move(core_ys));

    double furthest = python_hypot(points[order[0]].x - cx,
                                   points[order[0]].y - cy);
    for (const size_t i : order) {
        const double away = python_hypot(points[i].x - cx, points[i].y - cy);
        if (away > furthest) furthest = away;
    }
    const double reach = kClumpReach * furthest;

    std::vector<MapPoint> agreed;
    for (const MapPoint& point : points) {
        if (python_hypot(point.x - cx, point.y - cy) <= reach) {
            agreed.push_back(point);
        }
    }
    return agreed;
}

std::optional<MapPoint> KnownObject::place_of(LabelId label_id) const {
    for (const ObjectPlace& place : places) {
        if (place.label_id == label_id) return MapPoint{place.x, place.y};
    }
    return std::nullopt;
}

std::optional<KnownObject> object_from(std::string_view object_id,
                                       std::span<const ObjectMember> members) {
    // One key per image: members of one image usually come together.
    std::vector<std::string> made;
    std::vector<const ImageEntry*> made_for;
    std::vector<size_t> which;
    which.reserve(members.size());
    for (const ObjectMember& member : members) {
        const auto found =
            std::find(made_for.begin(), made_for.end(), member.image);
        if (found == made_for.end()) {
            which.push_back(made.size());
            made_for.push_back(member.image);
            made.push_back(path_key(member.image->path));
        } else {
            which.push_back(static_cast<size_t>(found - made_for.begin()));
        }
    }
    std::vector<const std::string*> keys;
    keys.reserve(members.size());
    for (const size_t index : which) keys.push_back(&made[index]);
    return make_object(object_id, members, keys);
}

ObjectIndex::ObjectIndex(std::vector<ObjectPtr> objects)
    : objects_(std::move(objects)) {
    xs_.reserve(objects_.size());
    ys_.reserve(objects_.size());
    for (size_t i = 0; i < objects_.size(); ++i) {
        by_id_[objects_[i]->object_id] = i;
        xs_.push_back(objects_[i]->x);
        ys_.push_back(objects_[i]->y);
    }
}

ObjectIndex ObjectIndex::of(const Project& project) {
    struct Group {
        const std::string* object_id = nullptr;
        std::vector<ObjectMember> members;
        std::vector<const std::string*> keys;
    };
    std::vector<Group> groups;
    std::unordered_map<std::string_view, size_t> group_of;
    std::vector<std::string> keys;
    keys.reserve(project.image_count());
    for (const auto& image : project.images()) {
        keys.push_back(path_key(image->path));
        const std::string* key = &keys.back();
        for (const Label& label : image->labels) {
            const auto [found, added] =
                group_of.try_emplace(label.object_id, groups.size());
            if (added) groups.push_back({&label.object_id, {}, {}});
            Group& group = groups[found->second];
            group.members.push_back({&label, image.get()});
            group.keys.push_back(key);
        }
    }
    std::vector<ObjectPtr> objects;
    for (const Group& group : groups) {
        std::optional<KnownObject> obj =
            make_object(*group.object_id, group.members, group.keys);
        if (obj) {
            objects.push_back(
                std::make_shared<const KnownObject>(std::move(*obj)));
        }
    }
    return ObjectIndex(std::move(objects));
}

ObjectPtr ObjectIndex::by_id(const std::string& object_id) const {
    const auto found = by_id_.find(object_id);
    return found == by_id_.end() ? nullptr : objects_[found->second];
}

std::vector<ObjectPtr> ObjectIndex::within(
    const std::optional<MapBounds>& bounds, bool wraps) const {
    std::vector<ObjectPtr> inside;
    if (objects_.empty() || !bounds) return inside;
    for (size_t i = 0; i < objects_.size(); ++i) {
        const double x = xs_[i];
        bool inside_x = x >= bounds->west && x <= bounds->east;
        if (wraps) {
            const double far_side = x + kWorldWidth;
            inside_x = inside_x ||
                       (far_side >= bounds->west && far_side <= bounds->east);
        }
        if (inside_x && ys_[i] >= bounds->south && ys_[i] <= bounds->north) {
            inside.push_back(objects_[i]);
        }
    }
    return inside;
}

std::vector<Stop> stops_on(const ObjectIndex& index,
                           const std::optional<MapBounds>& bounds, bool wraps,
                           std::string_view image_path,
                           const HasData& has_data, const ToImage& to_image) {
    const std::string here = path_key(image_path);
    std::vector<Stop> stops;
    for (const ObjectPtr& obj : index.within(bounds, wraps)) {
        if (obj->paths.contains(here)) continue;
        const double x = x_on(bounds, wraps, obj->x);
        if (!to_image) {
            if (has_data(*obj, x, obj->y)) {
                stops.push_back({obj, x, obj->y, false, std::nullopt});
            }
            continue;
        }
        const std::optional<MapPoint> place = to_image(x, obj->y);
        // A place that is no number cannot be shown, nor put in order.
        if (!place || !finite(*place)) continue;
        if (!has_data(*obj, place->x, place->y)) continue;
        std::vector<MapPoint> around;
        for (const MapPoint& view : obj->clump) {
            const std::optional<MapPoint> shown =
                to_image(x_on(bounds, wraps, view.x), view.y);
            if (shown) around.push_back(*shown);
        }
        stops.push_back({obj, place->x, place->y, false, std::move(around)});
    }
    std::stable_sort(stops.begin(), stops.end(), reads_before);
    return stops;
}

MapBounds stop_window(const Stop& stop, double floor_scale, int view_w,
                      int view_h, double margin) {
    view_w = std::max(1, view_w);
    view_h = std::max(1, view_h);
    double reach = 0.0;
    if (!stop.labelled_here) {
        const std::vector<MapPoint>& held =
            stop.around ? *stop.around : stop.obj->clump;
        for (const MapPoint& view : held) {
            double dx = view.x - stop.x;
            if (std::abs(dx) > kWorldWidth / 2.0) {     // the far side of 180
                dx -= std::copysign(kWorldWidth, dx);
            }
            if (std::abs(dx) > reach) reach = std::abs(dx);
            const double dy = std::abs(view.y - stop.y);
            if (dy > reach) reach = dy;
        }
    }
    const double held_scale = 2.0 * reach * margin / std::min(view_w, view_h);
    const double scale = held_scale > floor_scale ? held_scale : floor_scale;
    const double half_w = view_w * scale / 2.0;
    const double half_h = view_h * scale / 2.0;
    return {stop.x - half_w, stop.y - half_h, stop.x + half_w,
            stop.y + half_h};
}

}  // namespace geolabeller
