// Known objects and the stops a cycle makes at them, against the Python
// app's app/known_objects.py (tests/oracle/make_known_objects_fixtures.py
// made the fixtures).
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/hypot.h"
#include "core/known_objects.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "exactly.h"
#include "json_compare.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using Catch::Matchers::WithinAbs;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/known_objects/";

Project load_fixture(const std::string& name) {
    return load_project(from_utf8(kFixtures + name + ".geolabel"));
}

std::optional<MapBounds> bounds_from(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return MapBounds{value[0].get<double>(), value[1].get<double>(),
                     value[2].get<double>(), value[3].get<double>()};
}

std::vector<MapPoint> points_from(const Json& list) {
    std::vector<MapPoint> points;
    for (const Json& point : list) {
        points.push_back({point[0].get<double>(), point[1].get<double>()});
    }
    return points;
}

std::vector<double> numbers_from(const Json& list) {
    std::vector<double> values;
    for (const Json& value : list) values.push_back(value.get<double>());
    return values;
}

// Each object's position in its index: how the fixtures name an object.
std::unordered_map<std::string, size_t> positions(const ObjectIndex& index) {
    std::unordered_map<std::string, size_t> position;
    for (size_t i = 0; i < index.objects().size(); ++i) {
        position[index.objects()[i]->object_id] = i;
    }
    return position;
}

// A number the fixture holds, compared exactly - or, for a place PROJ
// worked out on each side, within ``tolerance`` metres.
void check_number(double actual, double expected, double tolerance) {
    if (tolerance == 0.0) {
        CHECK_THAT(actual, IsExactly(expected));
    } else {
        CHECK_THAT(actual, WithinAbs(expected, tolerance));
    }
}

void check_points(const std::vector<MapPoint>& actual, const Json& expected,
                  double tolerance = 0.0) {
    REQUIRE(actual.size() == expected.size());
    for (size_t i = 0; i < actual.size(); ++i) {
        CAPTURE(i);
        check_number(actual[i].x, expected[i][0].get<double>(), tolerance);
        check_number(actual[i].y, expected[i][1].get<double>(), tolerance);
    }
}

void check_objects(const ObjectIndex& index, const Json& expected,
                   double tolerance) {
    REQUIRE(index.objects().size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        const KnownObject& obj = *index.objects()[i];
        const Json& want = expected[i];
        CAPTURE(i, obj.object_id, obj.name);
        CHECK(obj.object_id == want["object_id"].get<std::string>());
        check_number(obj.x, want["x"].get<double>(), tolerance);
        check_number(obj.y, want["y"].get<double>(), tolerance);
        REQUIRE(obj.places.size() == want["places"].size());
        for (size_t k = 0; k < obj.places.size(); ++k) {
            CAPTURE(k);
            CHECK(obj.places[k].label_id ==
                  want["places"][k][0].get<LabelId>());
            check_number(obj.places[k].x, want["places"][k][1].get<double>(),
                         tolerance);
            check_number(obj.places[k].y, want["places"][k][2].get<double>(),
                         tolerance);
        }
        check_points(obj.clump, want["clump"], tolerance);
        CHECK(std::vector<std::string>(obj.paths.begin(), obj.paths.end()) ==
              want["paths"].get<std::vector<std::string>>());
        CHECK(std::vector<std::string>(obj.classes.begin(),
                                       obj.classes.end()) ==
              want["classes"].get<std::vector<std::string>>());
        CHECK(obj.name == want["name"].get<std::string>());
        CHECK(obj.class_name == want["class_name"].get<std::string>());
        CHECK(index.by_id(obj.object_id) == index.objects()[i]);
    }
}

// has_data and to_image as the fixture script builds them from the same
// values: an object has data unless it is one of the excluded, west of
// min_x or below max_y; an image place is an affine of the map place, or
// none west of a line.
HasData has_data_from(const Json& spec,
                      const std::unordered_map<std::string, size_t>& position) {
    const std::vector<size_t> list =
        spec["excluded"].get<std::vector<size_t>>();
    const std::set<size_t> excluded(list.begin(), list.end());
    const std::optional<double> min_x =
        spec["min_x"].is_null() ? std::nullopt
                                : std::optional(spec["min_x"].get<double>());
    const std::optional<double> max_y =
        spec["max_y"].is_null() ? std::nullopt
                                : std::optional(spec["max_y"].get<double>());
    return [=, &position](const KnownObject& obj, double x, double y) {
        if (excluded.contains(position.at(obj.object_id))) return false;
        if (min_x && !(x >= *min_x)) return false;
        if (max_y && !(y <= *max_y)) return false;
        return true;
    };
}

ToImage to_image_from(const Json& spec) {
    if (spec.is_null()) return {};
    const std::vector<double> m = numbers_from(spec["affine"]);
    const std::optional<double> none_west_of =
        spec["none_west_of"].is_null()
            ? std::nullopt
            : std::optional(spec["none_west_of"].get<double>());
    return [=](double x, double y) -> std::optional<MapPoint> {
        if (none_west_of && x < *none_west_of) return std::nullopt;
        const double shown_x = m[0] * x + m[1] * y + m[2];
        const double shown_y = m[3] * x + m[4] * y + m[5];
        return MapPoint{shown_x, shown_y};
    };
}

void check_stop(const Stop& stop, const Json& want,
                const std::unordered_map<std::string, size_t>& position) {
    REQUIRE(stop.obj);
    CHECK(position.at(stop.obj->object_id) == want["object"].get<size_t>());
    CHECK_THAT(stop.x, IsExactly(want["x"].get<double>()));
    CHECK_THAT(stop.y, IsExactly(want["y"].get<double>()));
    CHECK(stop.labelled_here == want["labelled_here"].get<bool>());
    if (want["around"].is_null()) {
        CHECK_FALSE(stop.around);
    } else {
        REQUIRE(stop.around);
        check_points(*stop.around, want["around"]);
    }
}

ObjectPtr object_at(const std::string& name, double x, double y,
                    std::set<std::string> paths = {"other"},
                    std::vector<MapPoint> clump = {}) {
    KnownObject obj;
    obj.object_id = name;
    obj.x = x;
    obj.y = y;
    obj.places = {{1, x, y}};
    obj.clump = std::move(clump);
    obj.paths = std::move(paths);
    obj.classes = {"v"};
    obj.name = "v";
    return std::make_shared<const KnownObject>(std::move(obj));
}

std::vector<std::string> ids_of(const std::vector<ObjectPtr>& objects) {
    std::vector<std::string> ids;
    for (const ObjectPtr& obj : objects) ids.push_back(obj->object_id);
    return ids;
}

std::vector<std::string> ids_of(const std::vector<Stop>& stops) {
    std::vector<std::string> ids;
    for (const Stop& stop : stops) ids.push_back(stop.obj->object_id);
    return ids;
}

}  // namespace

TEST_CASE("A length is Python's hypot, and the runtime's is numpy's",
          "[known_objects]") {
    WINDOWS_MATHS();
    const Json numbers = read_json(kFixtures + "numbers.json");
    REQUIRE(numbers["hypot"].size() > 1000);
    size_t differ = 0;
    for (const Json& one : numbers["hypot"]) {
        const double x = one[0].get<double>();
        const double y = one[1].get<double>();
        CAPTURE(x, y);
        CHECK_THAT(python_hypot(x, y), IsExactly(one[2].get<double>()));
        CHECK_THAT(std::hypot(x, y), IsExactly(one[3].get<double>()));
        if (one[2].get<double>() != one[3].get<double>()) ++differ;
    }
    // The two are not one function: were they, these cases could not tell
    // a port that used the wrong one.
    CHECK(differ > 50);

    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(python_hypot(infinity, nan) == infinity);
    CHECK(python_hypot(nan, -infinity) == infinity);
    CHECK(std::isnan(python_hypot(nan, 1.0)));
    CHECK(python_hypot(1e308, 1.7e308) > 1.7e308);
}

TEST_CASE("Map metres and degrees are the canvas's to the last digit",
          "[known_objects]") {
    WINDOWS_MATHS();
    const Json numbers = read_json(kFixtures + "numbers.json");
    CHECK_THAT(kWorldWidth, IsExactly(numbers["world_width"].get<double>()));
    REQUIRE(numbers["to_mercator"].size() > 200);
    for (const Json& one : numbers["to_mercator"]) {
        const LatLon place{one[1].get<double>(), one[0].get<double>()};
        CAPTURE(place.lon, place.lat);
        const MapPoint at = to_mercator(place);
        CHECK_THAT(at.x, IsExactly(one[2].get<double>()));
        CHECK_THAT(at.y, IsExactly(one[3].get<double>()));
    }
    REQUIRE(numbers["to_lonlat"].size() > 200);
    for (const Json& one : numbers["to_lonlat"]) {
        const MapPoint at{one[0].get<double>(), one[1].get<double>()};
        CAPTURE(at.x, at.y);
        const LatLon place = to_lonlat(at);
        CHECK_THAT(place.lon, IsExactly(one[2].get<double>()));
        CHECK_THAT(place.lat, IsExactly(one[3].get<double>()));
    }
}

TEST_CASE("A path is compared by one spelling, lowered as Windows does",
          "[known_objects]") {
    WINDOWS_PATHS();
    const Json numbers = read_json(kFixtures + "numbers.json");
    REQUIRE(numbers["path_key"].size() > 20);
    for (const Json& one : numbers["path_key"]) {
        const std::string path = one[0].get<std::string>();
        CAPTURE(path);
        CHECK(path_key(path) == one[1].get<std::string>());
    }
    CHECK(path_key("C:/s/A.tif") == path_key("c:\\S\\sub\\..\\a.TIF"));
    CHECK(path_key("C:/s/a.tif") != path_key("C:/s/b.tif"));
}

TEST_CASE("Medians, and longitudes brought to one side of 180 degrees",
          "[known_objects]") {
    const Json numbers = read_json(kFixtures + "numbers.json");
    REQUIRE(numbers["median"].size() > 100);
    for (const Json& one : numbers["median"]) {
        CAPTURE(one[0].dump());
        CHECK_THAT(median(numbers_from(one[0])),
                   IsExactly(one[1].get<double>()));
    }
    REQUIRE(numbers["median_x"].size() > 50);
    for (const Json& one : numbers["median_x"]) {
        CAPTURE(one[0].dump());
        const std::vector<double> xs = median_x(numbers_from(one[0]));
        const std::vector<double> want = numbers_from(one[1]);
        REQUIRE(xs.size() == want.size());
        for (size_t i = 0; i < xs.size(); ++i) {
            CHECK_THAT(xs[i], IsExactly(want[i]));
        }
    }
    REQUIRE(numbers["x_on"].size() > 50);
    for (const Json& one : numbers["x_on"]) {
        CAPTURE(one.dump());
        CHECK_THAT(x_on(bounds_from(one[0]), one[1].get<bool>(),
                        one[2].get<double>()),
                   IsExactly(one[3].get<double>()));
    }
}

TEST_CASE("The views that agree on an object's place are Python's clump",
          "[known_objects]") {
    WINDOWS_MATHS();
    const Json clumps = read_json(kFixtures + "clumps.json");
    CHECK(clumps["numpy_from"].get<size_t>() == kClumpRuntimeHypotFrom);
    CHECK(clumps["clump_reach"].get<double>() == kClumpReach);
    REQUIRE(clumps["cases"].size() > 150);
    size_t number = 0;
    size_t with_strays = 0;
    for (const Json& one : clumps["cases"]) {
        CAPTURE(number++, one["points"].size());
        const std::vector<MapPoint> points = points_from(one["points"]);
        std::vector<MapPoint> want;
        for (const Json& index : one["kept"]) {
            want.push_back(points[index.get<size_t>()]);
        }
        const std::vector<MapPoint> agreed = clump(points);
        REQUIRE(agreed.size() == want.size());
        for (size_t i = 0; i < agreed.size(); ++i) {
            CAPTURE(i);
            CHECK_THAT(agreed[i].x, IsExactly(want[i].x));
            CHECK_THAT(agreed[i].y, IsExactly(want[i].y));
        }
        if (want.size() < points.size()) ++with_strays;
    }
    CHECK(with_strays > 50);
}

TEST_CASE("The objects of a project are the Python app's, in its order",
          "[known_objects]") {
    WINDOWS_VALUES("paths in its spelling, and the last digit of its "
                   "C runtime's maths.");
    const std::string name =
        GENERATE_COPY(std::string("survey"), std::string("random"));
    CAPTURE(name);
    const Project project = load_fixture(name);
    const Json expected = read_json(kFixtures + name + ".objects.json");
    REQUIRE(project.label_count() == expected["labels"].get<size_t>());
    const ObjectIndex index = ObjectIndex::of(project);
    check_objects(index, expected["objects"], 0.0);

    REQUIRE(expected["place_of"].size() > 10);
    for (const Json& one : expected["place_of"]) {
        const KnownObject& obj = *index.objects()[one[0].get<size_t>()];
        const auto place = obj.place_of(one[1].get<LabelId>());
        CAPTURE(obj.object_id, one[1].get<LabelId>());
        if (one[2].is_null()) {
            CHECK_FALSE(place);
        } else {
            REQUIRE(place);
            CHECK_THAT(place->x, IsExactly(one[2][0].get<double>()));
            CHECK_THAT(place->y, IsExactly(one[2][1].get<double>()));
        }
    }
    CHECK(index.by_id("no such object") == nullptr);
}

TEST_CASE("A label with no ground place of its own is where its image "
          "puts its pixel",
          "[known_objects]") {
    WINDOWS_PATHS();
    const Project project = load_fixture("derived");
    const Json expected = read_json(kFixtures + "derived.objects.json");
    const ObjectIndex index = ObjectIndex::of(project);
    // Each side asks its own build of PROJ where the pixel is, so these
    // places agree to a millimetre and not to the last digit. The views
    // of the fixture are metres apart: the clumps are the same views.
    check_objects(index, expected["objects"], 1e-3);
}

TEST_CASE("Objects are found by the area they lie in", "[known_objects]") {
    const std::string name =
        GENERATE_COPY(std::string("survey"), std::string("random"));
    CAPTURE(name);
    const Project project = load_fixture(name);
    const Json expected = read_json(kFixtures + name + ".objects.json");
    const ObjectIndex index = ObjectIndex::of(project);
    const auto position = positions(index);
    REQUIRE(expected["within"].size() >= 80);
    size_t number = 0;
    size_t found_some = 0;
    for (const Json& one : expected["within"]) {
        CAPTURE(number++, one["bounds"].dump(), one["wraps"].get<bool>());
        std::vector<size_t> found;
        for (const ObjectPtr& obj : index.within(bounds_from(one["bounds"]),
                                                 one["wraps"].get<bool>())) {
            found.push_back(position.at(obj->object_id));
        }
        CHECK(found == one["found"].get<std::vector<size_t>>());
        if (!found.empty()) ++found_some;
    }
    CHECK(found_some > 40);
}

TEST_CASE("The stops on an image are the Python app's, in its order",
          "[known_objects]") {
    WINDOWS_MATHS();
    const std::string name =
        GENERATE_COPY(std::string("survey"), std::string("random"));
    CAPTURE(name);
    const Project project = load_fixture(name);
    const Json expected = read_json(kFixtures + name + ".objects.json");
    const ObjectIndex index = ObjectIndex::of(project);
    const auto position = positions(index);
    REQUIRE(expected["stops"].size() >= 80);
    size_t number = 0;
    size_t stops_met = 0;
    size_t shown_as_stored = 0;
    for (const Json& one : expected["stops"]) {
        CAPTURE(number++, one["image_path"].get<std::string>());
        const std::vector<Stop> stops = stops_on(
            index, bounds_from(one["bounds"]), one["wraps"].get<bool>(),
            one["image_path"].get<std::string>(),
            has_data_from(one["has_data"], position),
            to_image_from(one["to_image"]));
        REQUIRE(stops.size() == one["stops"].size());
        for (size_t i = 0; i < stops.size(); ++i) {
            CAPTURE(i);
            check_stop(stops[i], one["stops"][i], position);
            if (stops[i].around) ++shown_as_stored;
        }
        stops_met += stops.size();
    }
    CHECK(stops_met > 150);
    CHECK(shown_as_stored > 30);
}

TEST_CASE("The window a stop is shown in is the Python app's",
          "[known_objects]") {
    const std::string name =
        GENERATE_COPY(std::string("survey"), std::string("random"));
    CAPTURE(name);
    const Project project = load_fixture(name);
    const Json expected = read_json(kFixtures + name + ".objects.json");
    const ObjectIndex index = ObjectIndex::of(project);
    REQUIRE(expected["windows"].size() >= 80);
    size_t number = 0;
    for (const Json& one : expected["windows"]) {
        CAPTURE(number++, one.dump());
        const Json& from = one["stop"];
        Stop stop;
        stop.obj = index.objects()[from["object"].get<size_t>()];
        stop.x = from["x"].get<double>();
        stop.y = from["y"].get<double>();
        stop.labelled_here = from["labelled_here"].get<bool>();
        if (!from["around"].is_null()) {
            stop.around = points_from(from["around"]);
        }
        const double floor_scale = one["floor_scale"].get<double>();
        const int view_w = one["view_w"].get<int>();
        const int view_h = one["view_h"].get<int>();
        const MapBounds box =
            one["margin"].is_null()
                ? stop_window(stop, floor_scale, view_w, view_h)
                : stop_window(stop, floor_scale, view_w, view_h,
                              one["margin"].get<double>());
        CHECK_THAT(box.west, IsExactly(one["window"][0].get<double>()));
        CHECK_THAT(box.south, IsExactly(one["window"][1].get<double>()));
        CHECK_THAT(box.east, IsExactly(one["window"][2].get<double>()));
        CHECK_THAT(box.north, IsExactly(one["window"][3].get<double>()));
    }
}

TEST_CASE("An index of objects made by hand finds, skips and orders them",
          "[known_objects]") {
    WINDOWS_PATHS();
    // tests/test_known_objects.py, IndexAndStopsTest
    const std::vector<ObjectPtr> objects = {
        object_at("n", 100.0, 900.0),
        object_at("s", 50.0, 100.0),
        object_at("here", 500.0, 500.0, {path_key("C:/i.tif")}),
        object_at("off", 5000.0, 500.0),
        object_at("nodata", 20.0, 500.0),
    };
    const ObjectIndex index(objects);
    const MapBounds box{0.0, 0.0, 1000.0, 1000.0};
    CHECK(ids_of(index.within(box)) ==
          std::vector<std::string>{"n", "s", "here", "nodata"});
    CHECK(index.within(std::nullopt).empty());
    CHECK(ObjectIndex().within(box).empty());
    CHECK(index.by_id("s") == objects[1]);

    // Labelled here already (the path spelled another way), and off the
    // data: no stop.
    const HasData east_of_30 = [](const KnownObject&, double x, double) {
        return x > 30.0;
    };
    CHECK(ids_of(stops_on(index, box, false, "C:\\I.TIF", east_of_30)) ==
          std::vector<std::string>{"n", "s"});
    CHECK(stops_on(index, std::nullopt, false, "x", east_of_30).empty());

    // Down the image, then across.
    const HasData anywhere = [](const KnownObject&, double, double) {
        return true;
    };
    const ObjectIndex rows({object_at("b", 300.0, 500.0),
                            object_at("a", 100.0, 500.0),
                            object_at("top", 900.0, 800.0),
                            object_at("a again", 100.0, 500.0)});
    CHECK(ids_of(stops_on(rows, box, false, "x", anywhere)) ==
          std::vector<std::string>{"top", "a", "a again", "b"});

    // Two objects under one id: the later is the one the id finds.
    const ObjectIndex twice(
        {object_at("same", 1.0, 1.0), object_at("same", 2.0, 2.0)});
    CHECK(twice.by_id("same")->x == 2.0);
    CHECK(twice.within(box).size() == 2);
}

TEST_CASE("A layer across 180 degrees finds the far side one world east",
          "[known_objects]") {
    const ObjectPtr far = object_at("far", -kWorldWidth / 2 + 10, 0.0);
    const ObjectIndex index({far});
    const MapBounds bounds{kWorldWidth / 2 - 100, -50.0,
                           kWorldWidth / 2 + 100, 50.0};
    CHECK(index.within(bounds, false).empty());
    CHECK(index.within(bounds, true) == std::vector<ObjectPtr>{far});
    CHECK_THAT(x_on(bounds, true, far->x),
               WithinAbs(kWorldWidth / 2 + 10, 1e-6));
    CHECK(x_on(bounds, false, far->x) == far->x);
    CHECK(x_on(std::nullopt, true, far->x) == far->x);

    const std::vector<Stop> stops = stops_on(
        index, bounds, true, "x",
        [](const KnownObject&, double, double) { return true; });
    REQUIRE(stops.size() == 1);
    CHECK_THAT(stops[0].x, WithinAbs(kWorldWidth / 2 + 10, 1e-6));
}

TEST_CASE("A stop's window is the floor zoom round it, wider for its clump",
          "[known_objects]") {
    const ObjectPtr plain = object_at("n", 100.0, 900.0);
    Stop stop{plain, 100.0, 900.0, false, std::nullopt};
    CHECK(stop_window(stop, 0.5, 800, 600) ==
          MapBounds{-100.0, 750.0, 300.0, 1050.0});

    // Wider, to hold the clump with half again round it.
    const ObjectPtr wide = object_at("w", 0.0, 0.0, {"other"},
                                     {{-40.0, 0.0}, {40.0, 10.0}});
    const MapBounds held =
        stop_window({wide, 0.0, 0.0, false, std::nullopt}, 0.01, 800, 600);
    CHECK_THAT(held.south, WithinAbs(-60.0, 1e-9));
    CHECK_THAT(held.north, WithinAbs(60.0, 1e-9));
    CHECK_THAT((held.east - held.west) / (held.north - held.south),
               WithinAbs(800.0 / 600.0, 1e-9));

    // Strays are places of the object, not of its clump: not held.
    KnownObject strayed;
    strayed.object_id = "s";
    strayed.places = {{1, -4.0, 0.0}, {2, 4.0, 0.0}, {3, 400.0, 0.0}};
    strayed.clump = {{-4.0, 0.0}, {4.0, 0.0}};
    const MapBounds tight = stop_window(
        {std::make_shared<const KnownObject>(strayed), 0.0, 0.0, false,
         std::nullopt},
        0.01, 800, 600);
    CHECK_THAT(tight.east, WithinAbs(8.0, 1e-9));
    CHECK_THAT(tight.west, WithinAbs(-8.0, 1e-9));

    // At the object's own label on the image nothing round it is held.
    CHECK(stop_window({wide, 100.0, 900.0, true, std::nullopt}, 0.5, 800,
                      600) == MapBounds{-100.0, 750.0, 300.0, 1050.0});

    // On an image shown as stored, the clump as shown there is what is
    // held, not the map's.
    const std::vector<MapPoint> shown = {{110.0, 900.0}, {100.0, 880.0}};
    const MapBounds stored =
        stop_window({wide, 100.0, 900.0, false, shown}, 0.01, 600, 600);
    CHECK_THAT(stored.north - stored.south, WithinAbs(2 * 20.0 * 1.5, 1e-9));
}

TEST_CASE("A stop keeps its object after the index is rebuilt",
          "[known_objects]") {
    std::vector<Stop> stops;
    {
        const ObjectIndex index({object_at("kept", 5.0, 5.0)});
        stops = stops_on(index, MapBounds{0.0, 0.0, 10.0, 10.0}, false, "x",
                         [](const KnownObject&, double, double) {
                             return true;
                         });
    }
    REQUIRE(stops.size() == 1);
    CHECK(stops[0].obj->object_id == "kept");
    CHECK(stops[0].obj->place_of(1) == MapPoint{5.0, 5.0});
    CHECK_FALSE(stops[0].obj->place_of(2));
}

TEST_CASE("An object is made of its labels: named, classed and placed",
          "[known_objects]") {
    // tests/test_known_objects.py, ObjectFromTest
    Project project;
    Label& first = project.add_label("vessel", 1.0, 1.0, -75.0, 42.0, "a",
                                     "s", "C:/s/a.tif");
    const LabelId a = first.id;
    const LabelId b = project
                          .add_label("ship", 1.0, 1.0, -75.0, 42.0, "B", "s",
                                     "C:\\s\\B.tif")
                          .id;
    // No ground place of its own, on an image that cannot give it one.
    const LabelId c = project
                          .add_label("ship", 2.0, 2.0, std::nullopt,
                                     std::nullopt, "B", "s", "C:/s/B.tif")
                          .id;
    project.link_labels(a, b);
    project.link_labels(a, c);
    project.set_group_id(a, "lead");
    const auto member = [&](LabelId id) {
        const Project::Found found = project.find_label(id);
        return ObjectMember{found.label, found.image};
    };

    const std::vector<ObjectMember> all = {member(a), member(b), member(c)};
    const std::optional<KnownObject> obj = object_from("o", all);
    REQUIRE(obj);
    CHECK(obj->object_id == "o");
    CHECK(obj->name == "vessel 'lead'");
    CHECK(obj->paths == std::set<std::string>{path_key("C:/s/a.tif"),
                                              path_key("C:/s/B.tif")});
    CHECK(obj->classes == std::set<std::string>{"vessel", "ship"});
    // ship twice, vessel once
    CHECK(obj->class_name == "ship");
    REQUIRE(obj->places.size() == 2);
    CHECK(obj->places[0].label_id == a);
    CHECK(obj->places[1].label_id == b);
    CHECK(obj->clump.size() == 2);

    // Of two classes as common, the one it is named by.
    const std::vector<ObjectMember> pair = {member(b), member(a)};
    const std::optional<KnownObject> tie = object_from("o", pair);
    REQUIRE(tie);
    CHECK(tie->class_name == "ship");
    CHECK(tie->name == "ship 'lead'");

    // None of its labels with a place: no object.
    const std::vector<ObjectMember> lost = {member(c)};
    CHECK_FALSE(object_from("o", lost));
    CHECK_FALSE(object_from("o", {}));

    // The south pole is nowhere on the map (the Python app stops with an
    // error there); the label counts as one without a place.
    Label& pole = project.add_label("vessel", 1.0, 1.0, 10.0, -90.0, "a",
                                    "s", "C:/s/a.tif");
    const LabelId d = pole.id;
    const std::vector<ObjectMember> south = {member(d)};
    CHECK_FALSE(object_from("p", south));
    const std::vector<ObjectMember> both = {member(d), member(a)};
    const std::optional<KnownObject> one = object_from("p", both);
    REQUIRE(one);
    CHECK(one->places.size() == 1);
}

TEST_CASE("Twenty thousand labels are indexed and searched at once",
          "[known_objects]") {
    // Mostly labels of their own, some objects of a few views and one of
    // a hundred, as a long survey has them.
    std::mt19937_64 random(7);
    std::uniform_real_distribution<double> lon(-75.2, -74.8);
    std::uniform_real_distribution<double> lat(41.8, 42.2);
    std::uniform_real_distribution<double> near(-1e-5, 1e-5);
    Project project;
    std::vector<LabelId> ids;
    for (int i = 0; i < 20000; ++i) {
        const std::string name = "tile_" + std::to_string(i % 40);
        ids.push_back(project
                          .add_label("vessel", 10.0, 10.0, lon(random),
                                     lat(random), name, "g",
                                     "D:/big/" + name + ".tif")
                          .id);
    }
    for (size_t i = 0; i + 4 < 3000; i += 5) {
        Label* first = project.find_label(ids[i]).label;
        for (size_t k = 1; k < 5; ++k) {
            Label* view = project.find_label(ids[i + k]).label;
            view->lon = *first->lon + near(random);
            view->lat = *first->lat + near(random);
            project.link_labels(ids[i], ids[i + k]);
        }
    }
    for (size_t k = 3001; k < 3100; ++k) project.link_labels(ids[3000], ids[k]);

    const auto started = std::chrono::steady_clock::now();
    const ObjectIndex index = ObjectIndex::of(project);
    const MapPoint corner = to_mercator({41.9, -75.1});
    const MapPoint other = to_mercator({42.1, -74.9});
    const MapBounds box{corner.x, corner.y, other.x, other.y};
    size_t stops = 0;
    for (int i = 0; i < 40; ++i) {
        stops += stops_on(index, box, false,
                          "D:/big/tile_" + std::to_string(i) + ".tif",
                          [](const KnownObject&, double, double) {
                              return true;
                          })
                     .size();
    }
    const std::chrono::duration<double> took =
        std::chrono::steady_clock::now() - started;

    CHECK(index.objects().size() == 20000 - 600 * 4 - 99);
    CHECK(stops > 40 * 3000);
    // Milliseconds as written; a walk of every label against every other,
    // four hundred million looks, is seconds.
    CHECK(took.count() < 1.0);
}
