#pragma once

// Waypoint exchange: GPX out, GPX or a GeoLabeller project in. The C++
// counterpart of the Python app's app/waypoint_io.py; the files written
// are the same files and a file refused is refused in the same words.
//
// GPX 1.1 is the waypoint interchange format everything else reads - GPS
// receivers, Google Earth, QGIS, GDAL. On import a GeoLabeller project
// file (.geolabel / .json) is accepted too: a colleague's waypoints can
// be taken from their project directly, since Import Ground Truth
// deliberately leaves waypoints alone.
//
// No dialogs here: the window puts the file dialogs and the confirmation
// around these.

#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "core/geo.h"
#include "core/project.h"

namespace geolabeller {

inline constexpr const char* kGpxExtension = ".gpx";

// Two positions closer than this are the same place: 1e-7 degrees is
// about a centimetre, far inside how precisely anyone places a waypoint.
inline constexpr double kSamePlaceDeg = 1e-7;

// The file could not be read as waypoints; what() says why, in the
// sentence the Python app shows.
class WaypointFileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// One waypoint read from a file. A blank name is auto-named on apply.
struct FoundWaypoint {
    std::string name;
    double lat = 0.0;
    double lon = 0.0;

    bool operator==(const FoundWaypoint&) const = default;
};

// What a file held: the usable entries, how many were not, and the kind
// of file it was ("gpx" or "project").
struct WaypointsRead {
    std::vector<FoundWaypoint> found;
    int skipped = 0;
    std::string source;
};

// -- writing -----------------------------------------------------------------

struct GpxOptions {
    // The program named in the file; empty = "GeoLabeller <version>".
    std::string creator;
    // The moment written into the file ("2026-12-07T21:30:05Z"); empty =
    // now.
    std::string created;
};

// The waypoints as a GPX 1.1 document, line ends as "\n". A name loses
// any control character, which XML cannot carry (one such character made
// the whole file unreadable).
std::string gpx_document(std::span<const Waypoint> waypoints,
                         const GpxOptions& options = {});

// Write the document to ``file``; returns how many waypoints were
// written. Throws std::runtime_error when the file cannot be written.
int write_gpx(const std::filesystem::path& file,
              std::span<const Waypoint> waypoints,
              const GpxOptions& options = {});

// -- reading -----------------------------------------------------------------

// The waypoints in a GPX file or a GeoLabeller project file. The kind is
// told from the content, not the extension. Throws WaypointFileError for
// anything that is neither.
WaypointsRead read_waypoints(const std::filesystem::path& file);

// The same from a file's bytes; ``path`` is the file's name as the
// sentences of a refusal give it.
WaypointsRead parse_waypoints(std::string_view content, std::string_view path);

// -- into the project --------------------------------------------------------

bool same_place(LatLon a, LatLon b);

struct WaypointImportPlan {
    // The entries to add, in the file's order.
    std::vector<FoundWaypoint> fresh;
    // How many are in the project already.
    int already = 0;
};

// Already here: at the same place as a project waypoint and either
// unnamed in the file or named the same (case and padding aside). A
// renamed waypoint at the same spot is new - the name is information. So
// importing a file twice adds nothing the second time, and the file's own
// repeats are added once.
WaypointImportPlan plan_import(const Project& project,
                               std::span<const FoundWaypoint> found);

// Add ``fresh`` to the project; returns the waypoints made (new ids,
// blank names auto-named "WP n").
std::vector<Waypoint> apply_import(Project& project,
                                   std::span<const FoundWaypoint> fresh);

}  // namespace geolabeller
