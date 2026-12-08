#include "core/project.h"

#include <algorithm>
#include <cmath>

#include "core/canonical_path.h"
#include "core/identity.h"

namespace geolabeller {

int valid_confidence(const Json& value) {
    // Strict on purpose: a 6, a 2.5, "3" or true found in a file is not a
    // rating anyone gave.
    if (value.is_number_integer() || value.is_number_unsigned()) {
        const auto rating = value.get<std::int64_t>();
        if (rating >= 1 && rating <= 5) return static_cast<int>(rating);
    }
    return 0;
}

std::string valid_review(const Json& value) {
    if (value.is_string()) {
        const std::string& text = value.get_ref<const std::string&>();
        if (text == kReviewAccepted || text == kReviewRejected ||
            text == kReviewRecheck) {
            return text;
        }
    }
    return {};
}

// -- ImageEntry ---------------------------------------------------------------------

CrsKey ImageEntry::crs_key() const {
    CrsKey key;
    if (crs_epsg) {
        key.epsg = crs_epsg;
    } else {
        key.wkt = crs_wkt;
    }
    return key;
}

bool ImageEntry::georeferenced() const {
    return affine.has_value() && CrsTransformer::get(crs_key()) != nullptr;
}

std::optional<LatLon> ImageEntry::pixel_to_latlon(double pixel_x,
                                                  double pixel_y) const {
    if (!affine) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(crs_key());
    if (transformer == nullptr) return std::nullopt;
    const auto& [a, b, c, d, e, f] = *affine;
    const double x = a * pixel_x + b * pixel_y + c;
    const double y = d * pixel_x + e * pixel_y + f;
    LatLon out;
    if (!transformer->to_wgs84(x, y, out.lon, out.lat)) return std::nullopt;
    if (out.lon < -180.0 || out.lon > 180.0) {
        // A geographic file written past 180 degrees says 180.01: the same
        // meridian within -180..180, as a click on the map gives.
        out.lon = std::fmod(std::fmod(out.lon + 180.0, 360.0) + 360.0, 360.0) -
                  180.0;
    }
    return out;
}

std::optional<std::array<double, 2>> ImageEntry::latlon_to_pixel(
    double lat, double lon) const {
    if (!affine) return std::nullopt;
    const CrsTransformer* transformer = CrsTransformer::get(crs_key());
    if (transformer == nullptr) return std::nullopt;
    const auto& [a, b, c, d, e, f] = *affine;
    double x = 0.0;
    double y = 0.0;
    if (!transformer->from_wgs84(lon, lat, x, y)) return std::nullopt;

    // A geographic file written past 180 degrees runs on past it (179.99
    // to 180.01), a whole turn away from the longitude a click stores:
    // bring x to the turn nearest the file's middle. Every other file
    // keeps the transformer's answer.
    if (const double turn = transformer->turn(); turn > 0.0) {
        const double w = original_width;
        const double h = original_height;
        const double xs[] = {c, a * w + c, b * h + c, a * w + b * h + c};
        const double lowest = *std::min_element(std::begin(xs), std::end(xs));
        const double highest = *std::max_element(std::begin(xs), std::end(xs));
        if (!(-turn / 2.0 <= lowest && highest <= turn / 2.0)) {
            const double middle = a * (w / 2.0) + b * (h / 2.0) + c;
            x += turn * std::nearbyint((middle - x) / turn);
        }
    }

    const double determinant = a * e - b * d;
    if (determinant == 0.0) return std::nullopt;
    const double dx = x - c;
    const double dy = y - f;
    return std::array<double, 2>{(e * dx - b * dy) / determinant,
                                 (-d * dx + a * dy) / determinant};
}

std::optional<LatLon> ImageEntry::ground_of(const Label& label) const {
    if (label.lat && label.lon) return LatLon{*label.lat, *label.lon};
    return pixel_to_latlon(label.pixel_x, label.pixel_y);
}

std::optional<ImageEntry::Corners> ImageEntry::corners() const {
    if (original_width <= 0 || original_height <= 0) return std::nullopt;
    const double w = original_width;
    const double h = original_height;
    const auto top_left = pixel_to_latlon(0, 0);
    const auto top_right = pixel_to_latlon(w, 0);
    const auto bottom_right = pixel_to_latlon(w, h);
    const auto bottom_left = pixel_to_latlon(0, h);
    if (!top_left || !top_right || !bottom_right || !bottom_left) {
        return std::nullopt;
    }
    return Corners{*top_left, *top_right, *bottom_right, *bottom_left};
}

Label* ImageEntry::find(LabelId id) {
    for (Label& label : labels) {
        if (label.id == id) return &label;
    }
    return nullptr;
}

const Label* ImageEntry::find(LabelId id) const {
    for (const Label& label : labels) {
        if (label.id == id) return &label;
    }
    return nullptr;
}

// -- images ---------------------------------------------------------------------------

ImageEntry* Project::image(std::string_view path) {
    const auto found = by_path_.find(canonical_path(path));
    return found == by_path_.end() ? nullptr : found->second;
}

const ImageEntry* Project::image(std::string_view path) const {
    const auto found = by_path_.find(canonical_path(path));
    return found == by_path_.end() ? nullptr : found->second;
}

ImageEntry& Project::add_image(std::string_view path, std::string_view name,
                               std::string_view group, int width, int height) {
    const std::string key = canonical_path(path);
    if (const auto found = by_path_.find(key); found != by_path_.end()) {
        return *found->second;
    }
    auto entry = std::make_unique<ImageEntry>();
    entry->path = key;
    entry->name = std::string(name);
    entry->group = std::string(group);
    entry->original_width = width;
    entry->original_height = height;
    ImageEntry* raw = entry.get();
    images_.push_back(std::move(entry));
    by_path_[key] = raw;
    return *raw;
}

bool Project::insert_image(std::unique_ptr<ImageEntry> entry,
                           std::optional<size_t> position) {
    if (!entry) return false;
    entry->path = canonical_path(entry->path);
    if (by_path_.count(entry->path) != 0) return false;
    ImageEntry* raw = entry.get();
    const size_t at = std::min(position.value_or(images_.size()),
                               images_.size());
    images_.insert(images_.begin() + static_cast<std::ptrdiff_t>(at),
                   std::move(entry));
    by_path_[raw->path] = raw;
    for (const Label& label : raw->labels) {
        index_label(label, raw->path);
        next_id = std::max(next_id, label.id + 1);
    }
    return true;
}

std::unique_ptr<ImageEntry> Project::remove_image(std::string_view path) {
    const std::string key = canonical_path(path);
    const auto found = by_path_.find(key);
    if (found == by_path_.end()) return nullptr;
    ImageEntry* raw = found->second;
    for (const Label& label : raw->labels) unindex_label(label);
    by_path_.erase(found);
    const auto at = std::find_if(
        images_.begin(), images_.end(),
        [raw](const std::unique_ptr<ImageEntry>& e) { return e.get() == raw; });
    std::unique_ptr<ImageEntry> out = std::move(*at);
    images_.erase(at);
    return out;
}

size_t Project::image_position(std::string_view path) const {
    const ImageEntry* wanted = image(path);
    for (size_t i = 0; i < images_.size(); ++i) {
        if (images_[i].get() == wanted && wanted != nullptr) return i;
    }
    return images_.size();
}

bool Project::relocate_image(std::string_view old_path,
                             std::string_view new_path) {
    const std::string old_key = canonical_path(old_path);
    const std::string new_key = canonical_path(new_path);
    const auto found = by_path_.find(old_key);
    if (found == by_path_.end() || by_path_.count(new_key) != 0) return false;
    ImageEntry* raw = found->second;
    by_path_.erase(found);
    raw->path = new_key;
    by_path_[new_key] = raw;
    // The label lookup names each label's image by path: re-point them, or
    // every label on this image becomes unreachable by id.
    for (const Label& label : raw->labels) label_image_[label.id] = new_key;
    return true;
}

void Project::reorder_images(const std::vector<std::string>& order) {
    std::unordered_map<const ImageEntry*, size_t> position;
    position.reserve(images_.size());
    for (size_t i = 0; i < images_.size(); ++i) {
        position[images_[i].get()] = i;
    }
    std::vector<std::unique_ptr<ImageEntry>> placed;
    placed.reserve(images_.size());
    for (const std::string& path : order) {
        const auto found = by_path_.find(canonical_path(path));
        if (found == by_path_.end()) continue;
        std::unique_ptr<ImageEntry>& entry = images_[position[found->second]];
        // A path named twice keeps its first place.
        if (entry) placed.push_back(std::move(entry));
    }
    for (std::unique_ptr<ImageEntry>& entry : images_) {
        if (entry) placed.push_back(std::move(entry));
    }
    images_ = std::move(placed);
}

void Project::update_image_group(std::string_view path,
                                 std::string_view group) {
    if (ImageEntry* entry = image(path)) entry->group = std::string(group);
}

void Project::set_hard_negative_source(std::string_view path, bool flagged) {
    if (ImageEntry* entry = image(path)) entry->hard_negative_source = flagged;
}

// -- classes ---------------------------------------------------------------------------

bool Project::add_class(std::string_view name) {
    if (name.empty() ||
        std::find(classes.begin(), classes.end(), name) != classes.end()) {
        return false;
    }
    classes.emplace_back(name);
    return true;
}

void Project::remove_class(std::string_view name) {
    const auto found = std::find(classes.begin(), classes.end(), name);
    if (found == classes.end()) return;
    classes.erase(found);
    for (const auto& entry : images_) {
        for (const Label& label : entry->labels) {
            if (label.class_name == name) unindex_label(label);
        }
        std::erase_if(entry->labels, [&](const Label& label) {
            return label.class_name == name;
        });
    }
}

int Project::rename_class(std::string_view old_name,
                          std::string_view new_name) {
    const auto old_at = std::find(classes.begin(), classes.end(), old_name);
    if (old_at == classes.end() || new_name.empty() || new_name == old_name) {
        return 0;
    }
    if (std::find(classes.begin(), classes.end(), new_name) != classes.end()) {
        classes.erase(old_at);      // merge: the new name keeps its place
    } else {
        *old_at = std::string(new_name);
    }
    int count = 0;
    for (const auto& entry : images_) {
        for (Label& label : entry->labels) {
            if (label.class_name == old_name) {
                label.class_name = std::string(new_name);
                ++count;
            }
        }
    }
    return count;
}

// -- labels ----------------------------------------------------------------------------

void Project::index_object(const Label& label) {
    by_object_[label.object_id].insert(label.id);
}

void Project::unindex_object(const Label& label) {
    const auto found = by_object_.find(label.object_id);
    if (found == by_object_.end()) return;
    found->second.erase(label.id);
    if (found->second.empty()) by_object_.erase(found);
}

void Project::index_label(const Label& label, const std::string& image_path) {
    index_object(label);
    label_image_[label.id] = image_path;
}

void Project::unindex_label(const Label& label) {
    unindex_object(label);
    label_image_.erase(label.id);
}

void Project::rebuild_index() {
    by_path_.clear();
    label_image_.clear();
    by_object_.clear();
    for (const auto& entry : images_) {
        by_path_[entry->path] = entry.get();
        for (const Label& label : entry->labels) {
            index_label(label, entry->path);
        }
    }
}

Project::Found Project::find_label(LabelId id) {
    const auto found = label_image_.find(id);
    if (found == label_image_.end()) return {};
    const auto entry = by_path_.find(found->second);
    if (entry == by_path_.end()) return {};
    Label* label = entry->second->find(id);
    if (label == nullptr) return {};
    return {entry->second, label};
}

const ImageEntry* Project::image_of_label(LabelId id) const {
    const auto found = label_image_.find(id);
    if (found == label_image_.end()) return nullptr;
    const auto entry = by_path_.find(found->second);
    return entry == by_path_.end() ? nullptr : entry->second;
}

std::string reserved_class_text() {
    return std::string("'") + kReservedClass +
           "' is reserved: the HDF5 export writes its sliding-window "
           "negatives under that name, and a label class with the same name "
           "would appear as a second, ambiguous 'hard_negative' in every "
           "exported dataset.\n\nTo give the model confusers, flag whole "
           "images instead: right click an image on the canvas and choose "
           "\"Hard negative source\".";
}

size_t Project::label_count() const {
    size_t count = 0;
    for (const auto& entry : images_) count += entry->labels.size();
    return count;
}

Label& Project::add_label(std::string_view class_name, double pixel_x,
                          double pixel_y, std::optional<double> lon,
                          std::optional<double> lat,
                          std::string_view image_name,
                          std::string_view image_group,
                          std::string_view image_path,
                          std::string_view description) {
    ImageEntry& entry = add_image(image_path, image_name, image_group);
    Label label;
    label.id = next_id++;
    label.class_name = std::string(class_name);
    label.pixel_x = pixel_x;
    label.pixel_y = pixel_y;
    label.lon = lon;
    label.lat = lat;
    label.unique_id = new_uuid();
    label.object_id = new_uuid();
    label.description = std::string(description);
    entry.labels.push_back(std::move(label));
    index_label(entry.labels.back(), entry.path);
    return entry.labels.back();
}

Label& Project::put_label(std::string_view image_path, Label label) {
    ImageEntry& entry = add_image(image_path, stem(image_path));
    if (label.unique_id.empty()) label.unique_id = new_uuid();
    if (label.object_id.empty()) label.object_id = new_uuid();
    next_id = std::max(next_id, label.id + 1);
    entry.labels.push_back(std::move(label));
    index_label(entry.labels.back(), entry.path);
    return entry.labels.back();
}

bool Project::move_label(LabelId id, double pixel_x, double pixel_y,
                         std::optional<double> lon, std::optional<double> lat,
                         std::string_view image_path,
                         std::string_view image_name,
                         std::string_view image_group) {
    const Found found = find_label(id);
    if (!found) return false;
    found.label->pixel_x = pixel_x;
    found.label->pixel_y = pixel_y;
    found.label->lon = lon;
    found.label->lat = lat;
    if (!image_path.empty() &&
        canonical_path(image_path) != found.image->path) {
        ImageEntry& target = add_image(image_path, image_name, image_group);
        Label moved = std::move(*found.label);
        std::erase_if(found.image->labels,
                      [id](const Label& other) { return other.id == id; });
        target.labels.push_back(std::move(moved));
        label_image_[id] = target.path;
    }
    return true;
}

void Project::remove_label(LabelId id) {
    const Found found = find_label(id);
    if (!found) return;
    unindex_label(*found.label);
    std::erase_if(found.image->labels,
                  [id](const Label& other) { return other.id == id; });
}

void Project::remove_labels(const std::vector<LabelId>& ids) {
    // Which labels leave which image, then one pass along each image.
    std::unordered_map<ImageEntry*, std::vector<LabelId>> leaving;
    for (const LabelId id : ids) {
        const auto found = label_image_.find(id);
        if (found == label_image_.end()) continue;
        const auto entry = by_path_.find(found->second);
        if (entry != by_path_.end()) leaving[entry->second].push_back(id);
    }
    for (auto& [entry, gone] : leaving) {
        std::sort(gone.begin(), gone.end());
        std::vector<Label>& labels = entry->labels;
        size_t kept = 0;
        for (size_t i = 0; i < labels.size(); ++i) {
            if (std::binary_search(gone.begin(), gone.end(), labels[i].id)) {
                unindex_label(labels[i]);
                continue;
            }
            if (kept != i) labels[kept] = std::move(labels[i]);
            ++kept;
        }
        labels.erase(labels.begin() + static_cast<std::ptrdiff_t>(kept),
                     labels.end());
    }
}

bool Project::insert_labels(std::string_view image_path,
                            std::vector<std::pair<size_t, Label>> labels) {
    ImageEntry* entry = image(image_path);
    if (entry == nullptr) return false;
    std::vector<Label>& existing = entry->labels;
    std::vector<Label> merged;
    merged.reserve(existing.size() + labels.size());
    size_t next = 0;
    for (auto& [place, label] : labels) {
        while (merged.size() < place && next < existing.size()) {
            merged.push_back(std::move(existing[next++]));
        }
        index_label(label, entry->path);
        next_id = std::max(next_id, label.id + 1);
        merged.push_back(std::move(label));
    }
    while (next < existing.size()) {
        merged.push_back(std::move(existing[next++]));
    }
    existing = std::move(merged);
    return true;
}

void Project::clear_labels() {
    for (const auto& entry : images_) entry->labels.clear();
    // The id counter stays: an id once given out is never given again.
    label_image_.clear();
    by_object_.clear();
}

// -- linked objects ----------------------------------------------------------------------

std::string Project::link_labels(LabelId first, LabelId second) {
    const Found one = find_label(first);
    const Found two = find_label(second);
    if (!one || !two) return {};

    std::string object_id = !one.label->object_id.empty()
                                ? one.label->object_id
                                : two.label->object_id;
    if (object_id.empty()) object_id = new_uuid();
    // The first label's group name wins a conflict, as its object_id does;
    // a group with no name adopts whatever the other side brings.
    const std::string group_id = !one.label->group_id.empty()
                                     ? one.label->group_id
                                     : two.label->group_id;

    if (!one.label->object_id.empty() && !two.label->object_id.empty() &&
        one.label->object_id != two.label->object_id) {
        // Two objects become one: every label of the second's joins.
        const std::vector<LabelId> moving =
            object_label_ids(two.label->object_id);
        for (const LabelId id : moving) {
            const Found other = find_label(id);
            if (!other) continue;
            unindex_object(*other.label);
            other.label->object_id = object_id;
            index_object(*other.label);
        }
    } else {
        unindex_object(*one.label);
        unindex_object(*two.label);
        one.label->object_id = object_id;
        two.label->object_id = object_id;
        index_object(*one.label);
        index_object(*two.label);
    }
    if (!group_id.empty()) apply_group_id(object_id, group_id);
    return object_id;
}

void Project::apply_group_id(const std::string& object_id,
                             const std::string& group_id) {
    for (const LabelId id : object_label_ids(object_id)) {
        if (const Found found = find_label(id)) {
            found.label->group_id = group_id;
        }
    }
}

std::vector<LabelId> Project::set_group_id(LabelId id,
                                           std::string_view group_id) {
    const Found found = find_label(id);
    if (!found) return {};
    // .strip()
    while (!group_id.empty() && std::isspace(static_cast<unsigned char>(
                                    group_id.front()))) {
        group_id.remove_prefix(1);
    }
    while (!group_id.empty() &&
           std::isspace(static_cast<unsigned char>(group_id.back()))) {
        group_id.remove_suffix(1);
    }
    const std::string object_id = found.label->object_id;
    apply_group_id(object_id, std::string(group_id));
    std::vector<LabelId> changed = object_label_ids(object_id);
    if (changed.empty()) changed.push_back(id);
    return changed;
}

void Project::unlink_label(LabelId id) {
    const Found found = find_label(id);
    if (!found) return;
    unindex_object(*found.label);
    found.label->object_id = new_uuid();
    found.label->group_id.clear();
    index_object(*found.label);
}

std::vector<Project::Found> Project::linked_labels(LabelId id) {
    const Found source = find_label(id);
    if (!source || source.label->object_id.empty()) return {};
    const std::vector<LabelId> ids = object_label_ids(source.label->object_id);
    if (ids.size() <= 1) return {};
    std::vector<Found> out;
    for (const LabelId other : ids) {
        if (const Found found = find_label(other)) out.push_back(found);
    }
    return out;
}

std::vector<LabelId> Project::object_label_ids(
    const std::string& object_id) const {
    const auto found = by_object_.find(object_id);
    if (found == by_object_.end()) return {};
    std::vector<LabelId> ids(found->second.begin(), found->second.end());
    std::sort(ids.begin(), ids.end());
    return ids;
}

size_t Project::object_size(const std::string& object_id) const {
    const auto found = by_object_.find(object_id);
    return found == by_object_.end() ? 0 : found->second.size();
}

// -- waypoints ---------------------------------------------------------------------------

namespace {

std::string stripped(std::string_view text) {
    while (!text.empty() &&
           std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

}  // namespace

Waypoint& Project::add_waypoint(double lat, double lon,
                                std::string_view name) {
    Waypoint point;
    point.id = next_waypoint_id;
    point.name = stripped(name);
    if (point.name.empty()) {
        point.name = "WP " + std::to_string(next_waypoint_id);
    }
    point.lat = lat;
    point.lon = lon;
    ++next_waypoint_id;
    waypoints.push_back(std::move(point));
    return waypoints.back();
}

Waypoint* Project::waypoint(std::int64_t id) {
    for (Waypoint& point : waypoints) {
        if (point.id == id) return &point;
    }
    return nullptr;
}

bool Project::remove_waypoint(std::int64_t id) {
    const auto found =
        std::find_if(waypoints.begin(), waypoints.end(),
                     [id](const Waypoint& point) { return point.id == id; });
    if (found == waypoints.end()) return false;
    waypoints.erase(found);
    return true;
}

bool Project::rename_waypoint(std::int64_t id, std::string_view name) {
    Waypoint* point = waypoint(id);
    const std::string clean = stripped(name);
    if (point == nullptr || clean.empty()) return false;
    point->name = clean;
    return true;
}

std::vector<std::string> mask_names_in_use(const Project& project) {
    std::vector<std::string> names;
    for (const auto& entry : project.images()) {
        for (const Label& label : entry->labels) {
            if (!label.masks.is_array()) continue;
            for (const Json& mask : label.masks) {
                if (!mask.is_object()) continue;
                const auto found = mask.find("name");
                if (found == mask.end() || !found->is_string()) continue;
                const std::string name =
                    stripped(found->get_ref<const std::string&>());
                if (!name.empty() &&
                    std::find(names.begin(), names.end(), name) ==
                        names.end()) {
                    names.push_back(name);
                }
            }
        }
    }
    return names;
}

}  // namespace geolabeller
