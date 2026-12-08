#include "core/waypoint_io.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <utility>

#include "core/etree_writer.h"
#include "core/identity.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/version.h"
#include "core/xml_reader.h"

namespace geolabeller {

namespace {

constexpr const char* kGpxNamespace = "http://www.topografix.com/GPX/1/1";

// The C runtime's sentence for an error number, which is the one Python
// shows ("No such file or directory").
std::string error_text(int error) {
#ifdef _WIN32
    char text[128] = "";
    strerror_s(text, sizeof text, error);
    return text;
#else
    return std::strerror(error);
#endif
}

// The whole file, or the error number of what stopped it.
std::optional<std::string> file_bytes(const std::filesystem::path& file,
                                      int& error) {
    if (file.empty()) {
        error = ENOENT;
        return std::nullopt;
    }
    std::FILE* handle = nullptr;
#ifdef _WIN32
    error = _wfopen_s(&handle, file.c_str(), L"rb");
#else
    errno = 0;
    handle = std::fopen(file.c_str(), "rb");
    error = handle == nullptr ? errno : 0;
#endif
    if (handle == nullptr) return std::nullopt;
    std::string bytes;
    char block[65536];
    for (;;) {
        const size_t count = std::fread(block, 1, sizeof block, handle);
        bytes.append(block, count);
        if (count < sizeof block) break;
    }
    const bool failed = std::ferror(handle) != 0;
    if (failed) error = errno;
    std::fclose(handle);
    if (failed) return std::nullopt;
    return bytes;
}

// (lat, lon) when both are numbers on the globe.
std::optional<LatLon> position(std::optional<double> lat,
                               std::optional<double> lon) {
    if (!lat || !lon) return std::nullopt;
    if (!std::isfinite(*lat) || !std::isfinite(*lon)) return std::nullopt;
    if (!(-90.0 <= *lat && *lat <= 90.0) ||
        !(-180.0 <= *lon && *lon <= 180.0)) {
        return std::nullopt;
    }
    return LatLon{*lat, *lon};
}

// float(value) of a value read from JSON: a number, true or false, or
// a text float() reads; nothing for anything else.
std::optional<double> json_float(const Json& entry, const char* key) {
    const auto found = entry.find(key);
    if (found == entry.end()) return std::nullopt;
    if (found->is_boolean()) return found->get<bool>() ? 1.0 : 0.0;
    if (found->is_number()) return found->get<double>();
    if (found->is_string()) {
        return python_float(found->get_ref<const std::string&>());
    }
    return std::nullopt;
}

WaypointsRead read_gpx(std::string_view content, const std::string& path) {
    std::vector<XmlElement> elements;
    try {
        elements = parse_xml(content);
    } catch (const XmlParseError& error) {
        throw WaypointFileError(path + " is not well-formed XML: " +
                                error.what());
    } catch (const XmlUnsupported& error) {
        throw WaypointFileError(path + " " + error.what() + ".");
    }
    const std::string_view root = xml_local_name(elements.front().tag);
    if (root != "gpx") {
        throw WaypointFileError(path + " is XML but not GPX (its root "
                                "element is <" + std::string(root) + ">).");
    }
    // Any namespace (GPX 1.0, 1.1, none) and any depth: only wpt elements
    // are waypoints - route and track points are not.
    WaypointsRead read;
    read.source = "gpx";
    const int count = static_cast<int>(elements.size());
    for (int i = 0; i < count; ++i) {
        const XmlElement& element = elements[static_cast<size_t>(i)];
        if (xml_local_name(element.tag) != "wpt") continue;
        const auto number = [&](std::string_view key) {
            const std::string* value = element.attribute(key);
            return value == nullptr ? std::nullopt : python_float(*value);
        };
        const auto place = position(number("lat"), number("lon"));
        if (!place) {
            ++read.skipped;
            continue;
        }
        // The first child called name; everything below the element
        // follows it in the list.
        std::string name;
        for (int j = i + 1; j < count; ++j) {
            const XmlElement& below = elements[static_cast<size_t>(j)];
            if (below.parent < i) break;
            if (below.parent == i && xml_local_name(below.tag) == "name") {
                name = python_strip(below.text);
                break;
            }
        }
        read.found.push_back({std::move(name), place->lat, place->lon});
    }
    return read;
}

WaypointsRead read_project(std::string_view content, const std::string& path) {
    Json data;
    try {
        data = python_json_load(content);
    } catch (const PythonJsonError& error) {
        throw WaypointFileError(path + " is not readable JSON: " +
                                error.what());
    }
    if (!data.is_object() ||
        !(data.contains("waypoints") || data.contains("images") ||
          data.contains("format_version"))) {
        throw WaypointFileError(path + " is JSON but not a GeoLabeller "
                                "project.");
    }
    WaypointsRead read;
    read.source = "project";
    const auto entries = data.find("waypoints");
    if (entries == data.end()) return read;
    if (!entries->is_array()) {
        throw WaypointFileError(path + ": the project's waypoints entry is "
                                "not a list.");
    }
    for (const Json& entry : *entries) {
        const auto place = entry.is_object()
            ? position(json_float(entry, "lat"), json_float(entry, "lon"))
            : std::nullopt;
        if (!place) {
            ++read.skipped;
            continue;
        }
        // str(entry.get("name") or "").strip()
        std::string name;
        const auto named = entry.find("name");
        if (named != entry.end() && python_truthy(*named)) {
            name = python_strip(python_str(*named));
        }
        read.found.push_back({std::move(name), place->lat, place->lon});
    }
    return read;
}

// The grid plan_import files positions in. Two tolerances to a cell, not
// one: positions the tolerance apart then sit in one cell or in two that
// touch whatever the division rounds to (at one tolerance a cell, a pair
// either side of two cell edges could land two cells apart).
constexpr double kCellDeg = 2 * kSamePlaceDeg;

using Cell = std::pair<double, double>;
// A name (folded, trimmed) and the positions filed under it.
using Names = std::map<std::string, std::vector<LatLon>>;

// The grid cell of a position; nothing for one no grid holds (not finite,
// or too large to divide). Those are equal to nothing in a cell, so they
// are kept together and compared with each other.
std::optional<Cell> cell_of(LatLon place) {
    const double row = std::floor(place.lat / kCellDeg);
    const double column = std::floor(place.lon / kCellDeg);
    if (!std::isfinite(row) || !std::isfinite(column)) return std::nullopt;
    return Cell{row, column};
}

class Filed {
public:
    void file(const std::string& name, LatLon place) {
        const auto cell = cell_of(place);
        (cell ? cells_[*cell] : loose_)[name].push_back(place);
    }

    // Is a waypoint of this name (any name, for an unnamed entry) filed
    // at this place? Only its own cell and the eight around it can hold
    // one.
    bool here(const std::string& name, LatLon place) const {
        const auto cell = cell_of(place);
        if (!cell) return among(loose_, name, place);
        for (const double row : {-1.0, 0.0, 1.0}) {
            for (const double column : {-1.0, 0.0, 1.0}) {
                const auto near = cells_.find(
                    Cell{cell->first + row, cell->second + column});
                if (near != cells_.end() && among(near->second, name, place)) {
                    return true;
                }
            }
        }
        return false;
    }

private:
    static bool at(const std::vector<LatLon>& places, LatLon place) {
        for (const LatLon& filed : places) {
            if (same_place(place, filed)) return true;
        }
        return false;
    }

    static bool among(const Names& names, const std::string& name,
                      LatLon place) {
        if (name.empty()) {
            for (const auto& entry : names) {
                if (at(entry.second, place)) return true;
            }
            return false;
        }
        const auto found = names.find(name);
        return found != names.end() && at(found->second, place);
    }

    std::map<Cell, Names> cells_;
    Names loose_;
};

std::string name_key(std::string_view name) {
    return python_casefold(python_strip(name));
}

}  // namespace

std::string gpx_document(std::span<const Waypoint> waypoints,
                         const GpxOptions& options) {
    pugi::xml_document xml;
    pugi::xml_node root = xml.append_child("gpx");
    root.append_attribute("xmlns") = kGpxNamespace;
    root.append_attribute("version") = "1.1";
    const std::string creator =
        options.creator.empty() ? std::string("GeoLabeller ") + version()
                                : options.creator;
    root.append_attribute("creator") = creator.c_str();
    pugi::xml_node metadata = root.append_child("metadata");
    append_text_element(metadata, "time",
                        options.created.empty() ? utc_now() : options.created);
    for (const Waypoint& waypoint : waypoints) {
        pugi::xml_node point = root.append_child("wpt");
        point.append_attribute("lat") =
            python_fixed(waypoint.lat, 8).c_str();
        point.append_attribute("lon") =
            python_fixed(waypoint.lon, 8).c_str();
        append_text_element(point, "name", xml_clean(waypoint.name));
    }
    return elementtree_text(xml);
}

int write_gpx(const std::filesystem::path& file,
              std::span<const Waypoint> waypoints,
              const GpxOptions& options) {
    write_text_file(file, gpx_document(waypoints, options));
    return static_cast<int>(waypoints.size());
}

WaypointsRead read_waypoints(const std::filesystem::path& file) {
    const std::string path = to_utf8(file);
    int error = 0;
    const auto bytes = file_bytes(file, error);
    if (!bytes) {
        throw WaypointFileError("Could not read " + path + ": " +
                                error_text(error));
    }
    return parse_waypoints(*bytes, path);
}

WaypointsRead parse_waypoints(std::string_view content,
                              std::string_view path) {
    // The kind is told by the first byte that is not a byte order mark's
    // or white space, looked for in the first 4096.
    const std::string_view head = content.substr(0, 4096);
    const size_t start = head.find_first_not_of("\xEF\xBB\xBF \t\r\n");
    const char first = start == std::string_view::npos ? '\0' : head[start];
    const std::string name(path);
    if (first == '<') return read_gpx(content, name);
    if (first == '{' || first == '[') return read_project(content, name);
    throw WaypointFileError(name + " is neither a GPX file nor a "
                            "GeoLabeller project.");
}

bool same_place(LatLon a, LatLon b) {
    return std::abs(a.lat - b.lat) <= kSamePlaceDeg &&
           std::abs(a.lon - b.lon) <= kSamePlaceDeg;
}

WaypointImportPlan plan_import(const Project& project,
                               std::span<const FoundWaypoint> found) {
    Filed have;
    for (const Waypoint& waypoint : project.waypoints) {
        have.file(name_key(waypoint.name), {waypoint.lat, waypoint.lon});
    }
    WaypointImportPlan plan;
    for (const FoundWaypoint& entry : found) {
        const std::string key = name_key(entry.name);
        const LatLon place{entry.lat, entry.lon};
        if (have.here(key, place)) {
            ++plan.already;
            continue;
        }
        plan.fresh.push_back(entry);
        have.file(key, place);      // the file's own repeats
    }
    return plan;
}

std::vector<Waypoint> apply_import(Project& project,
                                   std::span<const FoundWaypoint> fresh) {
    std::vector<Waypoint> made;
    made.reserve(fresh.size());
    for (const FoundWaypoint& entry : fresh) {
        // Trimmed here as Python trims: of the white space of every
        // script, where the project trims ASCII's.
        made.push_back(project.add_waypoint(entry.lat, entry.lon,
                                            python_strip(entry.name)));
    }
    return made;
}

}  // namespace geolabeller
