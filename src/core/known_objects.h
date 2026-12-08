#pragma once

// Objects other images' labels put on an image: the C++ counterpart of the
// Python app's app/known_objects.py.
//
// In a survey flown in passes, an object labelled on five images is almost
// always on a sixth that covers the same ground. A cycle step can stop at
// each such object not labelled on the image yet, zoomed to where the other
// passes put it; and Object Cycle visits, as well as the images the object
// is labelled on, the ones that cover it without its label.
//
// An object's place is its clump: the tightest group holding at least half
// its views, with any others near that group. Stray views count for
// nothing, neither where the stop is nor how wide.
//
// This is the bookkeeping: every object's place on the ground, the views
// that agree on it, and which objects lie on a layer. Places are Web
// Mercator metres, the map's own units.

#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/geo.h"
#include "core/project.h"

namespace geolabeller {

// Once round the world along the equator, in map metres.
inline constexpr double kWorldWidth = 2.0 * std::numbers::pi * kEarthRadius;

// Views further from the clump's core than this many times the core's own
// reach are strays; nearer, they join it.
inline constexpr double kClumpReach = 3.0;

// From this many views the Python app works the distances between them out
// with numpy, whose hypot is the C runtime's and not math.hypot's. The two
// differ in the last digit often enough to change which views tie, so the
// port keeps both, each where Python uses it (see clump).
inline constexpr size_t kClumpRuntimeHypotFrom = 16;

// A place on the map, Web Mercator metres; or, for a stop on an image
// shown as stored, a place in the scene.
struct MapPoint {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const MapPoint&) const = default;
};

// A rectangle on the map.
struct MapBounds {
    double west = 0.0;
    double south = 0.0;
    double east = 0.0;
    double north = 0.0;
    bool operator==(const MapBounds&) const = default;
};

// One spelling of an image's path to compare by: canonical_path, lower
// case, backslashes - Python's os.path.normcase on Windows, which lowers
// letters the way the file system does and not the way text does.
std::string path_key(std::string_view path);

// WGS84 degrees to Web Mercator metres and back, by the canvas's formulas
// to the last digit. Not lonlat_to_mercator / mercator_to_lonlat of geo.h:
// those multiply in another order and clamp the latitude, and this one
// brings the longitude back within -180..180.
MapPoint to_mercator(const LatLon& place);
LatLon to_lonlat(const MapPoint& point);

// ``x`` as drawn on a layer: on one across the 180 degree meridian, ground
// on the far side is drawn one world width east.
double x_on(const std::optional<MapBounds>& bounds, bool wraps, double x);

// The median of a few values (at least one): the middle one, or half way
// between the middle two.
double median(std::vector<double> values);

// Longitudes either side of 180 degrees brought to one side of it, so the
// median of a place straddling it is not half a world away.
std::vector<double> median_x(std::vector<double> xs);

// The views of ``points`` that agree on where the object is, in the order
// given.
//
// The core is the tightest group of at least half of them (two at least):
// the view whose k-th nearest view (itself the first) is nearest, with
// those k. Of two groups as large, the tighter wins; of two as tight, the
// first. The views within kClumpReach times the core's reach of its median
// join it; the rest are strays. One view is its own clump; two are one
// clump, however far apart - neither is "most".
std::vector<MapPoint> clump(const std::vector<MapPoint>& points);

// Where one label of an object is.
struct ObjectPlace {
    LabelId label_id = 0;
    double x = 0.0;
    double y = 0.0;
    bool operator==(const ObjectPlace&) const = default;
};

// One object with a place on the ground: a linked set of labels, or a
// label linked to none.
struct KnownObject {
    std::string object_id;
    double x = 0.0;                     // the median of its clump
    double y = 0.0;
    std::vector<ObjectPlace> places;    // of all its labels that have one
    std::vector<MapPoint> clump;        // the views that agree
    std::set<std::string> paths;        // path_key of every image it is on
    std::set<std::string> classes;
    std::string name;                   // "vessel 'convoy lead'"
    // The class most of its labels have; of two as common, the class of
    // the label it is named by (the first).
    std::string class_name;

    std::optional<MapPoint> place_of(LabelId label_id) const;
};

// Objects are made once and shared: an index holds them, and a stop keeps
// its own alive after the index is rebuilt.
using ObjectPtr = std::shared_ptr<const KnownObject>;

// Where a cycle stops on an image: the object, and the place to look - its
// label there when it has one (Object Cycle), else where the other images
// put it.
//
// On the map x, y are Web Mercator metres. On an image Waterfall shows as
// stored they are its own place in the scene, and ``around`` holds the
// object's clump there too: the stored pixels may lie turned to the map,
// so the clump's spread is measured as shown.
struct Stop {
    ObjectPtr obj;
    double x = 0.0;
    double y = 0.0;
    bool labelled_here = false;
    std::optional<std::vector<MapPoint>> around;
};

// A label of an object, with the image it is on.
struct ObjectMember {
    const Label* label = nullptr;
    const ImageEntry* image = nullptr;
};

// The object its ``members`` make. nullopt when none of them has a place
// on the ground.
std::optional<KnownObject> object_from(std::string_view object_id,
                                       std::span<const ObjectMember> members);

// Every object of a project with a place on the ground, found by area.
class ObjectIndex {
public:
    ObjectIndex() = default;
    explicit ObjectIndex(std::vector<ObjectPtr> objects);

    // Objects in the order their first label is met: images in project
    // order, labels in each image's.
    static ObjectIndex of(const Project& project);

    const std::vector<ObjectPtr>& objects() const { return objects_; }
    // The object with this id, or null.
    ObjectPtr by_id(const std::string& object_id) const;

    // The objects whose place lies inside ``bounds``, in the index's
    // order; none without bounds. With ``wraps`` (a layer across the 180
    // degree meridian) an object one world width west of them counts too.
    std::vector<ObjectPtr> within(const std::optional<MapBounds>& bounds,
                                  bool wraps = false) const;

private:
    std::vector<ObjectPtr> objects_;
    std::unordered_map<std::string, size_t> by_id_;
    std::vector<double> xs_;
    std::vector<double> ys_;
};

// Whether an object's place (x as drawn on the layer) is on the image's
// data.
using HasData =
    std::function<bool(const KnownObject& obj, double x, double y)>;
// A map place's place on an image shown as stored, or nullopt.
using ToImage = std::function<std::optional<MapPoint>(double x, double y)>;

// The stops on an image: the objects whose place lies on it - on its data,
// ``has_data`` says - and that are not labelled on it yet. North to south,
// then west to east, so a run of stops reads down the image.
//
// ``bounds`` is the image's ground on the map. For an image shown as
// stored (Waterfall), ``to_image`` gives a map place's place on it as
// shown: the stops, and the data asked, are there - and read down the
// image as shown, its top row first.
std::vector<Stop> stops_on(const ObjectIndex& index,
                           const std::optional<MapBounds>& bounds, bool wraps,
                           std::string_view image_path,
                           const HasData& has_data,
                           const ToImage& to_image = {});

// The rectangle to show a stop in: the view at ``floor_scale`` metres a
// screen pixel, centred on the stop - wider when that does not hold the
// object's clump, with ``margin`` round it. Strays are not held, nor
// anything round a stop at the object's own label on the image (Object
// Cycle): that label is what is looked at there.
MapBounds stop_window(const Stop& stop, double floor_scale, int view_w,
                      int view_h, double margin = 1.5);

}  // namespace geolabeller
