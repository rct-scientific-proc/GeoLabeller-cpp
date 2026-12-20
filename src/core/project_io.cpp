#include "core/project_io.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

#include "core/canonical_path.h"
#include "core/identity.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/python_text.h"
#include "core/review_ledger.h"
#include "core/sha256.h"
#include "core/snippet_spec.h"
#include "core/waypoint_io.h"

namespace geolabeller {

namespace {

// -- what a file may put in the model --------------------------------------------
//
// Each field is brought to its declared type as it is read, or the file is
// refused in one sentence that names the image, the label and the field
// (the Python app's hunt M9, 2.10.2). A file written by a script - a quoted
// number, a class given as an index, a null where a position belongs -
// must not load and then fail wherever the value is first used.

const Json kMissing = Json::value_t::discarded;

bool is_missing(const Json& value) { return value.is_discarded(); }

bool is_whole(const Json& value) {
    return value.is_number_integer() || value.is_number_unsigned();
}

// How a refusal says what the file holds.
std::string found_text(const Json& value) {
    if (is_missing(value)) return "missing";
    if (value.is_null()) return "null";
    if (value.is_boolean()) return value.get<bool>() ? "true" : "false";
    if (value.is_number()) return "the number " + value.dump();
    if (value.is_string()) {
        std::string text = value.get<std::string>();
        if (text.size() > 40) text.resize(40);
        return "the text '" + text + "'";
    }
    return value.is_array() ? "a list" : "a set of fields";
}

[[noreturn]] void refuse(const std::string& where, const std::string& field,
                         const Json& value, const std::string& wanted) {
    throw ProjectFileError(where + ": " + field + " is " + found_text(value) +
                           ", not " + wanted + ".");
}

// float(text), for a text that spells a number.
std::optional<double> spelled_number(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end = nullptr;
    const double number = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) return std::nullopt;
    while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') ++end;
    if (*end != '\0') return std::nullopt;
    return number;
}

const Json& get(const Json& fields, const char* key,
                const Json& fallback = kMissing) {
    const auto found = fields.find(key);
    return found == fields.end() ? fallback : *found;
}

// A finite number as the file has it, or the number a text spells.
double number(const Json& value, const std::string& where,
              const std::string& field) {
    if (value.is_number() && !value.is_boolean()) {
        const double n = value.get<double>();
        if (std::isfinite(n)) return n;
    } else if (value.is_string()) {
        const auto n = spelled_number(value.get_ref<const std::string&>());
        if (n && std::isfinite(*n)) return *n;
    }
    refuse(where, field, value, "a number");
}

// As number, for a value that may be unset: nullopt for null, a missing
// field, and a number that is not finite.
std::optional<double> number_or_none(const Json& value,
                                     const std::string& where,
                                     const std::string& field) {
    if (value.is_null() || is_missing(value)) return std::nullopt;
    if (value.is_string()) {
        const auto n = spelled_number(value.get_ref<const std::string&>());
        if (n && !std::isfinite(*n)) return std::nullopt;
    }
    if (value.is_number_float() && !std::isfinite(value.get<double>())) {
        return std::nullopt;
    }
    return number(value, where, field);
}

// A whole number: an integer, a float without a fraction (300.0) or a
// text that spells one.
std::int64_t whole(const Json& value, const std::string& where,
                   const std::string& field) {
    if (is_whole(value)) return value.get<std::int64_t>();
    std::optional<double> n;
    if (value.is_number_float()) {
        n = value.get<double>();
    } else if (value.is_string()) {
        n = spelled_number(value.get_ref<const std::string&>());
    }
    if (n && std::isfinite(*n) && *n == std::floor(*n) &&
        std::abs(*n) < 9.0e18) {
        return static_cast<std::int64_t>(*n);
    }
    refuse(where, field, value, "a whole number");
}

// repr(float) as Python gives it, for a number read where text belongs.
std::string float_text(double value) { return Json(value).dump(); }

// Text as it is; a number as its text; nullopt for null, a missing field
// and a number that is not finite.
std::optional<std::string> text_or_none(const Json& value,
                                        const std::string& where,
                                        const std::string& field) {
    if (value.is_string()) return value.get<std::string>();
    if (value.is_null() || is_missing(value)) return std::nullopt;
    if (value.is_number_float()) {
        const double n = value.get<double>();
        if (!std::isfinite(n)) return std::nullopt;
        return float_text(n);
    }
    if (is_whole(value)) return value.dump();
    refuse(where, field, value, "text");
}

std::string text(const Json& value, const std::string& where,
                 const std::string& field) {
    return text_or_none(value, where, field).value_or(std::string());
}

// A list; an empty one for null and for a missing field.
const Json& list(const Json& value, const std::string& where,
                 const std::string& field) {
    static const Json empty = Json::array();
    if (value.is_array()) return value;
    if (value.is_null() || is_missing(value)) return empty;
    refuse(where, field, value, "a list");
}

std::vector<std::string> texts(const Json& value, const std::string& where,
                               const std::string& field,
                               const std::string& each) {
    std::vector<std::string> out;
    for (const Json& item : list(value, where, field)) {
        auto one = text_or_none(item, where, each);
        if (!one) refuse(where, each, item, "text");
        out.push_back(std::move(*one));
    }
    return out;
}

// One entry of the file - a label, an image, a waypoint: a JSON object.
const Json& fields(const Json& value, const std::string& where,
                   const std::string& field) {
    if (value.is_object()) return value;
    refuse(where, field, value, "a set of fields");
}

bool truthy(const Json& value) {            // bool(value), as Python has it
    if (is_missing(value) || value.is_null()) return false;
    if (value.is_boolean()) return value.get<bool>();
    if (value.is_number()) return value.get<double>() != 0.0;
    if (value.is_string()) return !value.get_ref<const std::string&>().empty();
    return !value.empty();
}

// round(value, 3): a distance in metres, to the millimetre.
double round3(double value) { return round_decimal(value, 3); }

// -- labels -------------------------------------------------------------------------

std::string label_where(const Json& data, const std::string& on) {
    const Json& id = get(data, "id");
    std::string where = is_whole(id) ? "Label " + id.dump() : "A label";
    if (!on.empty()) where += " on image " + on;
    return where;
}

// Stored mask entries, each checked for type: the window four whole
// numbers, the name text, the rle text. What an entry SAYS - runs that do
// not add up - is the Snippet Editor's to fail on.
Json checked_masks(const Json& entries, const std::string& where) {
    Json masks = Json::array();
    for (const Json& entry : entries) {
        Json mask = fields(entry, where, "a mask");
        for (const char* key : {"x0", "y0", "width", "height"}) {
            const auto found = mask.find(key);
            if (found != mask.end() && !is_whole(*found)) {
                *found = whole(*found, where, std::string("a mask's ") + key);
            }
        }
        if (const auto name = mask.find("name");
            name != mask.end() && !name->is_string()) {
            *name = text(*name, where, "a mask's name");
        }
        if (const auto rle = mask.find("rle"); rle != mask.end()) {
            if (rle->is_array()) {
                // The pre-release form, a list of runs: the compact string.
                std::string joined;
                for (const Json& run : *rle) {
                    if (!joined.empty()) joined += ',';
                    joined += std::to_string(whole(run, where, "a mask's rle"));
                }
                *rle = joined;
            } else if (!rle->is_null() && !rle->is_string()) {
                refuse(where, "a mask's rle", *rle, "text");
            }
        }
        masks.push_back(std::move(mask));
    }
    return masks;
}

Label label_from_json(const Json& data, int image_width, int image_height,
                      const std::string& on) {
    const std::string where = label_where(data, on);
    Label label;
    label.id = whole(get(data, "id"), where, "id");
    const Json& class_name = get(data, "class_name");
    if (!class_name.is_string()) {
        // Not made text: a class index is not a class.
        refuse(where, "class_name", class_name, "text");
    }
    label.class_name = class_name.get<std::string>();

    static const Json zero = 0;
    const Json& pixel_x = get(data, "pixel_x", get(data, "x", zero));
    const Json& pixel_y = get(data, "pixel_y", get(data, "y", zero));
    label.pixel_x = number(pixel_x, where, "pixel_x");
    label.pixel_y = number(pixel_y, where, "pixel_y");
    // The file holds fractions of the image; the model holds pixels.
    if (image_width > 0 && image_height > 0) {
        label.pixel_x *= image_width;
        label.pixel_y *= image_height;
    }
    if (!std::isfinite(label.pixel_x)) {
        refuse(where, "pixel_x", pixel_x, "a place in the image");
    }
    if (!std::isfinite(label.pixel_y)) {
        refuse(where, "pixel_y", pixel_y, "a place in the image");
    }

    // lat / lon that are null, not finite or off the globe are no ground
    // position: both unset.
    label.lon = number_or_none(get(data, "lon"), where, "lon");
    label.lat = number_or_none(get(data, "lat"), where, "lat");
    if (!label.lon || !label.lat || *label.lat < -90.0 || *label.lat > 90.0) {
        label.lon.reset();
        label.lat.reset();
    }

    label.length_m = number_or_none(get(data, "length_m"), where, "length_m");
    label.width_m = number_or_none(get(data, "width_m"), where, "width_m");
    label.orientation_px_rad = number_or_none(get(data, "orientation_px_rad"),
                                              where, "orientation_px_rad");
    label.orientation_deg = number_or_none(get(data, "orientation_deg"), where,
                                           "orientation_deg");
    label.description = text(get(data, "description"), where, "description");
    label.group_id = text(get(data, "group_id"), where, "group_id");
    // An identifier the file does not have is made up.
    label.unique_id = text(get(data, "unique_id"), where, "unique_id");
    if (label.unique_id.empty()) label.unique_id = new_uuid();
    label.object_id = text(get(data, "object_id"), where, "object_id");
    if (label.object_id.empty()) label.object_id = new_uuid();

    label.orientation_derived = truthy(get(data, "orientation_derived"));
    label.confidence = valid_confidence(get(data, "confidence"));
    label.review = valid_review(get(data, "review"));
    label.attribution = valid_attribution(get(data, "attribution"));

    const Json& masks = get(data, "masks");
    if (masks.is_array()) {
        if (!masks.empty()) label.masks = checked_masks(masks, where);
    } else if (!masks.is_null() && !is_missing(masks)) {
        refuse(where, "masks", masks, "a list");
    }
    return label;
}

Json label_to_json(const Label& label, int image_width, int image_height) {
    Json d = Json::object();
    d["id"] = label.id;
    d["unique_id"] = label.unique_id;
    d["class_name"] = label.class_name;
    if (image_width > 0 && image_height > 0) {
        d["pixel_x"] = label.pixel_x / image_width;
        d["pixel_y"] = label.pixel_y / image_height;
    } else {
        d["pixel_x"] = label.pixel_x;
        d["pixel_y"] = label.pixel_y;
    }
    // Without a ground position: 0.0, as the format writes it for imagery
    // that has none (image_to_json puts the pixel's own place here when
    // the image can say where that is).
    d["lon"] = label.lon.value_or(0.0);
    d["lat"] = label.lat.value_or(0.0);
    d["object_id"] = label.object_id;
    // Each of these is written only when set, so a project that never
    // uses one serialises exactly as it did before the field existed.
    if (label.length_m) d["length_m"] = *label.length_m;
    if (label.width_m) d["width_m"] = *label.width_m;
    if (!label.description.empty()) d["description"] = label.description;
    if (!label.group_id.empty()) d["group_id"] = label.group_id;
    if (label.orientation_px_rad) {
        d["orientation_px_rad"] = *label.orientation_px_rad;
    }
    if (label.orientation_deg) d["orientation_deg"] = *label.orientation_deg;
    if (label.orientation_derived) d["orientation_derived"] = true;
    if (label.confidence != 0) d["confidence"] = label.confidence;
    if (!label.review.empty()) d["review"] = label.review;
    if (label.attribution.is_object() && !label.attribution.empty()) {
        // Sorted by field name, as the Python app writes it.
        std::vector<std::string> keys;
        for (const auto& item : label.attribution.items()) {
            keys.push_back(item.key());
        }
        std::sort(keys.begin(), keys.end());
        Json sorted = Json::object();
        for (const std::string& key : keys) sorted[key] = label.attribution[key];
        d["attribution"] = std::move(sorted);
    }
    if (label.masks.is_array() && !label.masks.empty()) d["masks"] = label.masks;
    return d;
}

Waypoint waypoint_from_json(const Json& data) {
    const Json& entry = fields(data, "The project", "a waypoint");
    static const Json empty_text = "";
    static const Json zero = 0.0;
    const Json& name = get(entry, "name", empty_text);
    std::string where = "A waypoint";
    if (name.is_string() && !name.get_ref<const std::string&>().empty()) {
        std::string shown = name.get<std::string>();
        if (shown.size() > 38) shown.resize(38);
        where = "Waypoint '" + shown + "'";
    }
    Waypoint point;
    point.lat = number(get(entry, "lat", zero), where, "lat");
    if (point.lat < -90.0 || point.lat > 90.0) {
        refuse(where, "lat", get(entry, "lat"), "a latitude");
    }
    static const Json zero_id = 0;
    point.id = whole(get(entry, "id", zero_id), where, "id");
    point.name = text(name, where, "name");
    point.lon = number(get(entry, "lon", zero), where, "lon");
    return point;
}

Json waypoint_to_json(const Waypoint& point) {
    Json d = Json::object();
    d["id"] = point.id;
    d["name"] = point.name;
    d["lat"] = point.lat;
    d["lon"] = point.lon;
    return d;
}

std::string read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw ProjectFileError("The file could not be opened: " +
                               to_utf8(file));
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    std::string bytes = buffer.str();
    // A UTF-8 byte order mark, from a file another tool wrote.
    if (bytes.size() >= 3 && bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        bytes.erase(0, 3);
    }
    return bytes;
}

}  // namespace

// -- images -------------------------------------------------------------------------

ImageEntry image_from_json(const Json& data) {
    const Json& entry = fields(data, "The project", "an image");
    const Json& path = get(entry, "path");
    const Json& name = get(entry, "name");
    std::string on;
    if (name.is_string() && !name.get_ref<const std::string&>().empty()) {
        on = name.get<std::string>();
    } else if (path.is_string()) {
        on = base_name(path.get_ref<const std::string&>());
    }
    const std::string where = on.empty() ? "An image" : "Image " + on;
    if (!path.is_string()) refuse(where, "path", path, "text");
    if (is_missing(name) || name.is_null()) refuse(where, "name", name, "text");

    ImageEntry image;
    image.path = path.get<std::string>();
    image.name = text(name, where, "name");
    image.group = text(get(entry, "group"), where, "group");

    const auto size = [&](const char* key) -> int {
        const Json& value = get(entry, key);
        if (is_missing(value) || value.is_null()) return 0;
        const std::int64_t n = whole(value, where, key);
        if (n < 0 || n > 2147483647) refuse(where, key, value, "an image size");
        return static_cast<int>(n);
    };
    image.original_width = size("original_width");
    image.original_height = size("original_height");

    const Json& reader = get(entry, "reader");
    if (reader.is_object()) {
        for (const auto& [key, value] : reader.items()) {
            image.reader[key] = text(value, where, "reader " + key);
        }
    } else if (!reader.is_null() && !is_missing(reader)) {
        refuse(where, "reader", reader, "a set of fields");
    }
    if (image.reader.empty()) {
        // The legacy reader_ext.
        const std::string legacy =
            text(get(entry, "reader_ext"), where, "reader_ext");
        if (!legacy.empty()) image.reader[legacy] = "custom";
    }

    const Json& affine = get(entry, "affine_coeffs");
    if (!affine.is_null() && !is_missing(affine)) {
        if (!affine.is_array() || affine.size() != 6) {
            refuse(where, "affine_coeffs", affine, "six numbers");
        }
        std::array<double, 6> coefficients{};
        for (size_t i = 0; i < 6; ++i) {
            coefficients[i] =
                number(affine[i], where, "a coefficient of affine_coeffs");
        }
        image.affine = coefficients;
    }
    const Json& epsg = get(entry, "crs_epsg");
    if (!epsg.is_null() && !is_missing(epsg)) {
        image.crs_epsg = static_cast<int>(whole(epsg, where, "crs_epsg"));
    }
    image.crs_wkt = text(get(entry, "crs_wkt"), where, "crs_wkt");
    image.hard_negative_source = truthy(get(entry, "hard_negative_source"));
    image.location = text(get(entry, "location"), where, "location");

    int index = 0;
    for (const Json& label : list(get(entry, "labels"), where, "labels")) {
        ++index;
        if (!label.is_object()) {
            fields(label, where, "label number " + std::to_string(index));
        }
        image.labels.push_back(label_from_json(
            label, image.original_width, image.original_height, on));
    }
    return image;
}

Json image_to_json(const ImageEntry& image) {
    const bool placed = image.georeferenced();
    Json labels = Json::array();
    for (const Label& label : image.labels) {
        Json d = label_to_json(label, image.original_width,
                               image.original_height);
        std::optional<LatLon> ground;
        if (label.lat && label.lon) {
            ground = LatLon{*label.lat, *label.lon};
        } else if ((ground = image.ground_of(label))) {
            // No ground position of its own: written as where its pixel
            // is, so the file holds numbers, as the format says.
            d["lat"] = ground->lat;
            d["lon"] = ground->lon;
        }
        if (ground && placed) {
            // How far along its row the label is, on the ground: from the
            // image's left edge at that row.
            if (const auto edge = image.pixel_to_latlon(0.0, label.pixel_y)) {
                d["geodesic_distance"] = round3(geodesic_distance(
                    edge->lat, edge->lon, ground->lat, ground->lon));
            }
        }
        labels.push_back(std::move(d));
    }

    Json d = Json::object();
    d["path"] = image.path;
    d["name"] = image.name;
    d["group"] = image.group;
    d["labels"] = std::move(labels);
    d["original_width"] = image.original_width;
    d["original_height"] = image.original_height;
    // Always there: "default" for an ordinary GeoTIFF.
    if (image.reader.is_object() && !image.reader.empty()) {
        d["reader"] = image.reader;
    } else {
        std::string ext = extension_lower(image.path);
        if (ext.empty()) ext = "tif";
        Json reader = Json::object();
        reader[ext] = "default";
        d["reader"] = std::move(reader);
    }
    if (image.affine) d["affine_coeffs"] = *image.affine;
    if (image.crs_epsg) {
        d["crs_epsg"] = *image.crs_epsg;
    } else if (!image.crs_wkt.empty()) {
        d["crs_wkt"] = image.crs_wkt;
    }
    if (image.hard_negative_source) d["hard_negative_source"] = true;
    if (!image.location.empty()) d["location"] = image.location;

    // Derived, for readers of a ground truth export; never read back.
    if (const auto corners = image.corners()) {
        const auto place = [](const LatLon& at) {
            Json p = Json::object();
            p["lat"] = at.lat;
            p["lon"] = at.lon;
            return p;
        };
        Json block = Json::object();
        block["top_left"] = place(corners->top_left);
        block["top_right"] = place(corners->top_right);
        block["bottom_right"] = place(corners->bottom_right);
        block["bottom_left"] = place(corners->bottom_left);
        d["corners_wgs84"] = std::move(block);
        const PerAxis extent = geodesic_extent(*corners);
        d["geodesic_width_m"] = extent.x;
        d["geodesic_height_m"] = extent.y;
    }
    return d;
}

// -- the project ----------------------------------------------------------------------

Json project_to_json(const Project& project) {
    Json d = Json::object();
    // Single-digit minors only: readers compare this as text.
    d["version"] = kProjectFormat;
    d["classes"] = project.classes;
    Json images = Json::array();
    for (const auto& image : project.images()) {
        images.push_back(image_to_json(*image));
    }
    d["images"] = std::move(images);
    Json waypoints = Json::array();
    for (const Waypoint& point : project.waypoints) {
        waypoints.push_back(waypoint_to_json(point));
    }
    d["waypoints"] = std::move(waypoints);
    d["_next_id"] = project.next_id;
    d["_next_waypoint_id"] = project.next_waypoint_id;
    if (!project.descriptions.empty()) d["descriptions"] = project.descriptions;
    if (!project.mask_names.empty()) d["mask_names"] = project.mask_names;
    if (!project.display_settings.empty()) {
        Json settings = Json::object();
        for (const auto& [group, value] : project.display_settings) {
            settings[group] = value.to_json();
        }
        d["display_settings"] = std::move(settings);
    }
    // Train / validate / test by group, from 5.4: likewise only groups
    // that say something of their own.
    if (!project.group_splits.empty()) {
        d["group_splits"] = group_splits_to_json(project.group_splits);
    }
    // Model Review verdicts of 5.0 to 5.2 not yet moved into their review
    // file: written back until they are (Python 3.0.0; 2.9.4 to 2.11.7
    // dropped them at the first save). Where 5.2 wrote them, so the format
    // stayed 5.3: a reader of 5.0 and later knows the key, and 2.9.4 and
    // later read it to move it.
    if (!project.model_review.empty()) {
        Json memory = Json::array();
        for (const Verdict& verdict : project.model_review) {
            memory.push_back(verdict.to_dict());
        }
        d["model_review"] = std::move(memory);
    }
    return d;
}

Project project_from_json(const Json& data) {
    if (!data.is_object()) {
        throw ProjectFileError(
            "The file is not a GeoLabeller project: it holds " +
            found_text(data) + " where a project's fields belong.");
    }
    const std::string top = "The project";

    static const Json first_format = "1.0";
    const Json& version = get(data, "version", first_format);
    if (!version.is_string()) {
        refuse(top, "version", version, "text such as \"5.4\"");
    }
    const std::string& format = version.get_ref<const std::string&>();
    // Compared as text, as every reader of the format does.
    if (format < kOldestProjectFormat) {
        throw ProjectFileError(
            "The file is in project format " + format +
            "; this program reads formats " + kOldestProjectFormat + " and " +
            kProjectFormat +
            ". Open it in the Python GeoLabeller and save it, and it "
            "will open here.");
    }
    if (format > kProjectFormat) {
        throw ProjectFileError(
            "The file is in project format " + format +
            ", which is newer than this program reads (" + kProjectFormat +
            ").");
    }

    Project project;
    for (const Json& name : list(get(data, "classes"), top, "classes")) {
        // Not made text: 2 may be a class's place in some list.
        if (!name.is_string()) refuse(top, "a class name", name, "text");
        project.classes.push_back(name.get<std::string>());
    }
    project.descriptions = texts(get(data, "descriptions"), top,
                                 "descriptions", "a description preset");
    project.mask_names = texts(get(data, "mask_names"), top, "mask_names",
                               "a mask name preset");
    project.display_settings =
        display_settings_from_json(get(data, "display_settings"));
    // Train / validate / test by group arrived in 5.4; a 5.3 file has none.
    project.group_splits = group_splits_from_json(get(data, "group_splits"));
    // Model Review's memory, formats 5.0 to 5.2: read to be moved into the
    // review file it belongs to (Python 2.9.4), and written back until it
    // is (3.0.0). Records that cannot be read are left out; what gets past
    // that - a label id that is an infinite number - is a value of the
    // wrong kind, as Python's load says it.
    try {
        project.model_review =
            verdicts_from_project_data(get(data, "model_review"));
    } catch (const PythonOverflowError&) {
        throw ProjectFileError(top +
                               ": model_review holds a value of the wrong kind.");
    }

    const Json& next_id = get(data, "_next_id");
    project.next_id = (next_id.is_null() || is_missing(next_id))
                          ? 1
                          : whole(next_id, top, "_next_id");

    std::int64_t highest_waypoint = 0;
    for (const Json& entry : list(get(data, "waypoints"), top, "waypoints")) {
        project.waypoints.push_back(waypoint_from_json(entry));
        highest_waypoint =
            std::max(highest_waypoint, project.waypoints.back().id);
    }
    const Json& next_waypoint = get(data, "_next_waypoint_id");
    project.next_waypoint_id =
        (next_waypoint.is_null() || is_missing(next_waypoint))
            ? highest_waypoint + 1
            : whole(next_waypoint, top, "_next_waypoint_id");

    for (const Json& entry : list(get(data, "images"), top, "images")) {
        auto image = std::make_unique<ImageEntry>(image_from_json(entry));
        image->path = canonical_path(image->path);
        ImageEntry* existing = project.image(image->path);
        if (existing == nullptr) {
            project.insert_image(std::move(image));
            continue;
        }
        // Two entries for one raster (a file under both separator
        // spellings, each with its own labels): merge, never overwrite -
        // dropping labels to tidy up a key is not a trade worth making.
        for (Label& label : image->labels) {
            existing->labels.push_back(std::move(label));
        }
        if (existing->location.empty()) existing->location = image->location;
        existing->hard_negative_source =
            existing->hard_negative_source || image->hard_negative_source;
        if (!existing->affine) {
            existing->affine = image->affine;
            existing->crs_epsg = image->crs_epsg;
            existing->crs_wkt = image->crs_wkt;
        }
    }
    project.rebuild_index();

    // Never hand out an id a label already holds: a truncated, merged or
    // hand-edited file can carry a stale counter, and two labels with one
    // id are indistinguishable to every lookup.
    LabelId highest = 0;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            highest = std::max(highest, label.id);
        }
    }
    project.next_id = std::max(project.next_id, highest + 1);

    // Every label sharing an object_id carries the same group_id. A
    // hand-edited or merged file can disagree with itself: the first name
    // in the object (by label id) wins.
    std::unordered_map<std::string, std::vector<Label*>> objects;
    for (const auto& image : project.images()) {
        for (Label& label : image->labels) {
            objects[label.object_id].push_back(&label);
        }
    }
    for (auto& [object_id, members] : objects) {
        if (members.size() < 2) continue;
        std::sort(members.begin(), members.end(),
                  [](const Label* a, const Label* b) { return a->id < b->id; });
        std::string first;
        for (const Label* label : members) {
            if (!label->group_id.empty()) {
                first = label->group_id;
                break;
            }
        }
        if (first.empty()) continue;
        for (Label* label : members) label->group_id = first;
    }
    return project;
}

Project load_project(const std::filesystem::path& file) {
    const std::string bytes = read_file(file);
    Json data;
    try {
        data = Json::parse(bytes);
    } catch (const Json::parse_error& error) {
        throw ProjectFileError(
            std::string("The file is not valid JSON (") + error.what() + ").");
    }
    return project_from_json(data);
}

void write_json_file(const Json& data, const std::filesystem::path& file,
                     bool pretty) {
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    std::string text;
    if (pretty) {
        // Windows line endings, as the Python app's text-mode write gives:
        // a file does not change its line endings between the two apps.
        const std::string plain = dump_as_python(data);
        text.reserve(plain.size() + plain.size() / 16);
        for (const char c : plain) {
            if (c == '\n') text += '\r';
            text += c;
        }
    } else {
        text = data.dump(-1, ' ', true);
    }
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            throw std::runtime_error("The file could not be written: " +
                                     to_utf8(temporary));
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            out.close();
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw std::runtime_error("The file could not be written: " +
                                     to_utf8(temporary));
        }
    }
    std::error_code failed;
    std::filesystem::rename(temporary, file, failed);
    if (failed) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw std::runtime_error("The file could not be written: " +
                                 to_utf8(file) + " (" + failed.message() + ")");
    }
}

Json save_project(const Project& project, const std::filesystem::path& file) {
    Json data = project_to_json(project);
    write_json_file(data, file, true);
    return data;
}

std::string content_digest(const Project& project, const Json* data) {
    Json built;
    if (data == nullptr) {
        built = project_to_json(project);
        data = &built;
    }
    Json counted = Json::object();
    for (const auto& [key, value] : data->items()) {
        if (key != "_next_id" && key != "_next_waypoint_id") {
            counted[key] = value;
        }
    }
    return sha256_hex(dump_canonical(counted));
}

Project combine_projects(const Project& first, const Project& second) {
    Project combined;
    const auto add_unique = [](std::vector<std::string>& into,
                               const std::vector<std::string>& from) {
        for (const std::string& item : from) {
            if (std::find(into.begin(), into.end(), item) == into.end()) {
                into.push_back(item);
            }
        }
    };
    add_unique(combined.classes, first.classes);
    add_unique(combined.classes, second.classes);

    LabelId max_id = 0;
    for (const auto& image : first.images()) {
        auto cloned = std::make_unique<ImageEntry>(*image);
        for (const Label& label : cloned->labels) {
            max_id = std::max(max_id, label.id);
        }
        combined.insert_image(std::move(cloned));
    }
    // The second project's label ids are shifted clear of the first's.
    const LabelId offset = max_id;
    for (const auto& image : second.images()) {
        auto cloned = std::make_unique<ImageEntry>(*image);
        for (Label& label : cloned->labels) {
            label.id += offset;
            max_id = std::max(max_id, label.id);
        }
        ImageEntry* existing = combined.image(cloned->path);
        if (existing == nullptr) {
            combined.insert_image(std::move(cloned));
            continue;
        }
        for (Label& label : cloned->labels) {
            existing->labels.push_back(std::move(label));
        }
        // An image in both: take whichever per-image setting is set.
        existing->hard_negative_source =
            existing->hard_negative_source || cloned->hard_negative_source;
        if (existing->location.empty()) existing->location = cloned->location;
    }

    add_unique(combined.descriptions, first.descriptions);
    add_unique(combined.descriptions, second.descriptions);
    add_unique(combined.mask_names, first.mask_names);
    add_unique(combined.mask_names, second.mask_names);
    // Display settings: the first project's win; the second fills in
    // groups the first never set.
    combined.display_settings = second.display_settings;
    for (const auto& [group, settings] : first.display_settings) {
        combined.display_settings[group] = settings;
    }
    // Train / validate / test by group, the same way.
    combined.group_splits = second.group_splits;
    for (const auto& [group, split] : first.group_splits) {
        combined.group_splits[group] = split;
    }
    // Both projects' review memories: every verdict either gave. The
    // second's entries name the labels they made by id, and those ids were
    // shifted above: left as written, a later re-review of such a chip
    // would edit whichever of the first project's labels carried the
    // number (Python 2.8.14).
    combined.model_review = first.model_review;
    for (Verdict verdict : second.model_review) {
        if (verdict.label_id) *verdict.label_id += offset;
        combined.model_review.push_back(std::move(verdict));
    }
    // Both projects number waypoints from 1: renumber, keeping the names.
    // The second project's waypoints that the first holds already - every
    // one, when the two are copies of one project that two people worked
    // on - are left out by Import Waypoints' rule: the same place and the
    // same name, case and padding aside (Python 2.11.7; they were
    // doubled).
    for (const Waypoint& point : first.waypoints) {
        combined.add_waypoint(point.lat, point.lon, point.name);
    }
    std::vector<FoundWaypoint> theirs;
    theirs.reserve(second.waypoints.size());
    for (const Waypoint& point : second.waypoints) {
        theirs.push_back({point.name, point.lat, point.lon});
    }
    for (const FoundWaypoint& point : plan_import(combined, theirs).fresh) {
        combined.add_waypoint(point.lat, point.lon, point.name);
    }
    combined.next_id = max_id + 1;
    combined.rebuild_index();
    return combined;
}

}  // namespace geolabeller
