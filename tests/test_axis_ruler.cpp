// The rulers round the map, against what the Python app's own ruler
// widgets paint (tests/oracle/make_axis_ruler_fixtures.py made the
// fixture: each view was set on the app's canvas and each ruler's
// paintEvent run against a painter that writes its calls down).
//
// A view is given to the camera as the fixture holds it - the place at
// its middle, map units a pixel, its size - and the rulers must come out
// tick for tick: the same values to the last bit, at the same pixels,
// with the same labels at the same places. Label widths are the ones
// Python's font gave, handed back through the width callback.
//
// One kind of number is not compared to the last bit: ground metres a
// stored pixel, which each side works out with its own build of PROJ.
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "fixture_values.h"
#include "view/axis_ruler.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using namespace geolabeller::view;
using Catch::Matchers::WithinRel;

namespace {

// PROJ against pyproj on one image's pixel: the same formulas in two
// builds agree far closer than this.
constexpr double kProjTolerance = 1e-9;

const Json& cases() {
    static const Json data = json_file(std::string(GEOLABELLER_FIXTURES) +
                                       "/axis_ruler/cases.json");
    return data;
}

Camera camera_of(const Json& view) {
    Camera camera;
    camera.resize(view["viewport"][0].get<double>(),
                  view["viewport"][1].get<double>());
    camera.centre_on(view["centre"][0].get<double>(),
                     view["centre"][1].get<double>());
    camera.set_scale(view["scale"].get<double>());
    // Inside the camera's zoom limits: held as given.
    REQUIRE(same_number(camera.scale(), view["scale"].get<double>()));
    return camera;
}

RulerUnit unit_of(const Json& view) {
    return view["unit"].get<std::string>() == "px" ? RulerUnit::Pixels
                                                   : RulerUnit::Metres;
}

// The widths Python's font gave the labels of one ruler. A label Python
// did not draw has no width here, and its tick is then wrong anyway.
TextWidth widths_of(const Json& ruler) {
    std::map<std::string, double, std::less<>> widths;
    for (const Json& tick : ruler["ticks"]) {
        widths[tick[2].get<std::string>()] = tick[4].get<double>();
    }
    return [widths](std::string_view text) {
        const auto found = widths.find(text);
        return found == widths.end() ? 0.0 : found->second;
    };
}

// Tick for tick what Python drew: [value, pixel, text, text start, width].
void check_ticks(const Ruler& ruler, const Json& expected) {
    const Json& ticks = expected["ticks"];
    REQUIRE(ruler.ticks.size() == ticks.size());
    for (size_t i = 0; i < ticks.size(); ++i) {
        INFO("tick " << i << ": " << ticks[i].dump());
        const RulerTick& tick = ruler.ticks[i];
        CHECK(same_number(tick.value, ticks[i][0].get<double>()));
        CHECK(tick.at == ticks[i][1].get<int>());
        CHECK(tick.text == ticks[i][2].get<std::string>());
        CHECK(tick.text_at == ticks[i][3].get<double>());
    }
}

struct Built {
    Scene scene;
    std::vector<LayerId> ids;
};

// The scene's layers in a C++ scene, added in Python's order, and stacked
// as stored if Python's were.
void build(const Json& scene, Built& built) {
    for (const Json& entry : scene["layers"]) {
        FileHeader header;
        header.width = entry["width"].get<int>();
        header.height = entry["height"].get<int>();
        if (!entry["epsg"].is_null()) {
            header.affine = entry["affine"].get<std::array<double, 6>>();
            header.crs.epsg = entry["epsg"].get<int>();
        }
        const std::string name = entry["name"].get<std::string>();
        const Layer& layer = built.scene.add(
            "D:/rulers/" + name + ".tif", name,
            entry["group"].get<std::string>(), header,
            entry["visible"].get<bool>());
        built.ids.push_back(layer.id);
    }
    std::vector<LayerId> stack;
    for (const Json& index : scene["stacked"]) {
        stack.push_back(built.ids[index.get<size_t>()]);
    }
    if (!stack.empty()) built.scene.stack_as_stored(stack);
}

template <typename Visit>
// The views of a canvas with no frame and no scroll bars, as the C++ map
// is. Round the Python app's own canvas, with its frame, the ticks stand
// a frame's width along from where the view counts them, and the labels
// are kept inside a ruler a little longer than the map (2.11.7, which
// put the ticks over their places on the map): the C++ map has neither.
void each_view(const Visit& visit) {
    for (const Json& scene : cases()["scenes"]) {
        for (const Json& view : scene["views"]) {
            if (!view["bare"].get<bool>()) continue;
            INFO("scene: " << scene["name"].get<std::string>()
                           << ", view: " << view["name"].get<std::string>());
            visit(scene, view);
        }
    }
}

RulerRect rect_of(const Json& box) {
    return {box[0].get<double>(), box[1].get<double>(), box[2].get<double>(),
            box[3].get<double>()};
}

RulerColour colour_of(const std::string& name) {
    const auto part = [&name](size_t at) {
        return static_cast<unsigned char>(
            std::stoi(name.substr(at, 2), nullptr, 16));
    };
    return {part(1), part(3), part(5)};
}

}  // namespace

TEST_CASE("The interval between ticks is the one Python rounds to",
          "[rulers]") {
    int steps = 0;
    for (const Json& entry : cases()["nice_interval"]) {
        const double range = entry[0].get<double>();
        INFO("range: " << entry[0].dump());
        CHECK(same_number(nice_interval(range), entry[1].get<double>()));
        ++steps;
    }
    CHECK(steps > 500);
    // What Python refuses with an error, no ruler asks for.
    CHECK(nice_interval(std::nan("")) == 1.0);
    CHECK(nice_interval(HUGE_VAL) == 1.0);
    CHECK(nice_interval(5e-324) == 1.0);
}

TEST_CASE("A longitude and a latitude are labelled as Python labels them",
          "[rulers]") {
    const Json& format = cases()["format"];
    for (const Json& entry : format["longitude"]) {
        INFO("longitude: " << entry[0].dump());
        CHECK(format_longitude(entry[0].get<double>()) ==
              entry[1].get<std::string>());
    }
    for (const Json& entry : format["latitude"]) {
        INFO("latitude: " << entry[0].dump());
        CHECK(format_latitude(entry[0].get<double>()) ==
              entry[1].get<std::string>());
    }
    CHECK(format["longitude"].size() > 100);
    CHECK(format["latitude"].size() > 100);
}

TEST_CASE("A distance is labelled as Python labels it in its own unit",
          "[rulers]") {
    int metres = 0, pixels = 0;
    for (const Json& entry : cases()["format"]["distance"]) {
        INFO("distance: " << entry.dump());
        const bool px = entry[1].get<std::string>() == "px";
        CHECK(format_distance(entry[0].get<double>(),
                              px ? RulerUnit::Pixels : RulerUnit::Metres) ==
              entry[2].get<std::string>());
        ++(px ? pixels : metres);
    }
    CHECK(metres > 400);
    CHECK(pixels > 400);

    // The Python app's own cases (tests/test_ruler_units.py).
    CHECK(format_distance(0.0) == "0");
    CHECK(format_distance(250.0) == "250 m");
    CHECK(format_distance(2000.0) == "2 km");
    CHECK(format_distance(0.25) == "0.25 m");
    CHECK(format_distance(20000.0, RulerUnit::Pixels) == "20k px");
    for (const double amount : {5.0, 250.0, 2000.0}) {
        const std::string label = format_distance(amount, RulerUnit::Pixels);
        CHECK(label.ends_with(" px"));
        CHECK(label.find('m') == std::string::npos);
    }
    CHECK(unit_text(RulerUnit::Metres) == "m");
    CHECK(unit_text(RulerUnit::Pixels) == "px");
}

TEST_CASE("The rulers are as thick and ticked and lettered as Python "
          "paints them",
          "[rulers]") {
    const Json& style = cases()["style"];
    const auto check = [](const RulerStyle& ours, const Json& theirs) {
        CHECK(ours.thickness == theirs["thickness"].get<int>());
        CHECK(ours.tick_from == theirs["tick_from"].get<int>());
        CHECK(ours.tick_to == theirs["tick_to"].get<int>());
        // The tick ends on the row beside the map.
        CHECK(ours.tick_to == ours.thickness - 1);
        CHECK(ours.text_baseline == theirs["text_baseline"].get<int>());
        CHECK(ours.font_points == theirs["points"].get<double>());
        CHECK(kRulerFont == theirs["font"].get<std::string>());
        CHECK(kRulerBackground ==
              colour_of(theirs["background"].get<std::string>()));
        CHECK(kRulerBorder == colour_of(theirs["border"].get<std::string>()));
        CHECK(kRulerInk == colour_of(theirs["ink"].get<std::string>()));
    };
    check(kDegreeRulerStyle, style["degrees"]);
    check(kDistanceRulerStyle, style["distance"]);
    CHECK(&ruler_style(RulerKind::Degrees) == &kDegreeRulerStyle);
    CHECK(&ruler_style(RulerKind::Distance) == &kDistanceRulerStyle);
}

TEST_CASE("The rulers lie round the map where MapCanvasWithAxes puts them",
          "[rulers]") {
    for (const Json& entry : cases()["layout"]) {
        INFO("size: " << entry["size"].dump());
        const RulerLayout layout = ruler_layout(
            entry["size"][0].get<double>(), entry["size"][1].get<double>());
        CHECK(layout.top_distance == rect_of(entry["across"]));
        CHECK(layout.top_degrees == rect_of(entry["longitude"]));
        CHECK(layout.left_distance == rect_of(entry["down"]));
        CHECK(layout.left_degrees == rect_of(entry["latitude"]));
        CHECK(layout.map == rect_of(entry["map"]));
        // Python fills the corner with two white pieces, one above the
        // other; together they are the square.
        const RulerRect upper = rect_of(entry["corners"][0]);
        const RulerRect lower = rect_of(entry["corners"][1]);
        CHECK(upper.x == layout.corner.x);
        CHECK(upper.y == layout.corner.y);
        CHECK(upper.width == layout.corner.width);
        CHECK(lower.x == layout.corner.x);
        CHECK(lower.y == upper.y + upper.height);
        CHECK(lower.width == layout.corner.width);
        CHECK(upper.height + lower.height == layout.corner.height);
    }
    // An area too small for the rulers leaves a map of no size, not a
    // negative one.
    const RulerLayout tiny = ruler_layout(20.0, 30.0);
    CHECK(tiny.map.width == 0.0);
    CHECK(tiny.map.height == 0.0);
}

TEST_CASE("The longitude ruler has Python's ticks at Python's pixels",
          "[rulers]") {
    int views = 0, blank = 0, ticks = 0;
    each_view([&](const Json& scene, const Json& view) {
        const Camera camera = camera_of(view);
        const Json& expected = view["longitude"];
        const Ruler ruler = longitude_ruler(
            camera, !scene["layers"].empty(), widths_of(expected));
        CHECK(ruler.edge == RulerEdge::Top);
        CHECK(ruler.kind == RulerKind::Degrees);
        CHECK(ruler.length == camera.width());
        check_ticks(ruler, expected);
        ++views;
        blank += expected["ticks"].empty() ? 1 : 0;
        ticks += static_cast<int>(expected["ticks"].size());
    });
    // The fixture holds rulers with ticks and rulers left blank.
    CHECK(views > 250);
    CHECK(blank > 60);
    CHECK(ticks > 1300);
}

TEST_CASE("The latitude ruler has Python's ticks at Python's pixels",
          "[rulers]") {
    int views = 0, blank = 0, ticks = 0;
    each_view([&](const Json& scene, const Json& view) {
        const Camera camera = camera_of(view);
        const Json& expected = view["latitude"];
        const Ruler ruler = latitude_ruler(
            camera, !scene["layers"].empty(), widths_of(expected));
        CHECK(ruler.edge == RulerEdge::Left);
        CHECK(ruler.kind == RulerKind::Degrees);
        CHECK(ruler.length == camera.height());
        check_ticks(ruler, expected);
        ++views;
        blank += expected["ticks"].empty() ? 1 : 0;
        ticks += static_cast<int>(expected["ticks"].size());
    });
    CHECK(views > 250);
    CHECK(blank > 60);
    CHECK(ticks > 1400);
}

TEST_CASE("The distance rulers have Python's ticks for Python's scale",
          "[rulers]") {
    int metres = 0, pixels = 0, ticks = 0;
    each_view([&](const Json&, const Json& view) {
        const RulerScale scale{view["per_pixel"].get<double>(),
                               unit_of(view)};
        ++(scale.unit == RulerUnit::Pixels ? pixels : metres);
        // As long as Python's ruler, which with no frame round the canvas
        // is as long as the view.
        const Json& across = view["across"];
        CHECK(across["length"] == view["viewport"][0]);
        CHECK(view["down"]["length"] == view["viewport"][1]);
        const Ruler top =
            distance_ruler(scale, RulerEdge::Top,
                           across["length"].get<double>(), widths_of(across));
        CHECK(top.edge == RulerEdge::Top);
        CHECK(top.kind == RulerKind::Distance);
        check_ticks(top, across);
        const Json& down = view["down"];
        const Ruler left =
            distance_ruler(scale, RulerEdge::Left,
                           down["length"].get<double>(), widths_of(down));
        CHECK(left.edge == RulerEdge::Left);
        check_ticks(left, down);
        // Every distance ruler starts at the view's corner.
        REQUIRE_FALSE(top.ticks.empty());
        CHECK(top.ticks.front().at == 0);
        CHECK(top.ticks.front().text == "0");
        ticks += static_cast<int>(top.ticks.size() + left.ticks.size());
    });
    CHECK(metres > 240);
    CHECK(pixels > 15);
    CHECK(ticks > 4000);
}

TEST_CASE("An image's ground metres a stored pixel are the ones Python "
          "measures",
          "[rulers]") {
    int measured = 0, plain = 0;
    for (const Json& scene : cases()["scenes"]) {
        Built built;
        build(scene, built);
        for (size_t i = 0; i < built.ids.size(); ++i) {
            const Json& entry = scene["layers"][i];
            INFO("layer: " << entry["name"].get<std::string>());
            const Layer* layer = built.scene.get(built.ids[i]);
            REQUIRE(layer != nullptr);
            const auto metres = source_metres_per_pixel(*layer);
            if (entry["metres"].is_null()) {
                CHECK_FALSE(metres.has_value());
                ++plain;
                continue;
            }
            REQUIRE(metres.has_value());
            CHECK_THAT(*metres, WithinRel(entry["metres"].get<double>(),
                                          kProjTolerance));
            ++measured;
        }
    }
    CHECK(measured > 8);
    CHECK(plain > 4);
}

TEST_CASE("A view pixel covers what Python's canvas says and in its unit",
          "[rulers]") {
    WINDOWS_MATHS();
    int on_map = 0, through_image = 0, in_pixels = 0;
    for (const Json& scene : cases()["scenes"]) {
        Built built;
        build(scene, built);
        // A Waterfall stack lies where Python's does. (A plain picture
        // out of Waterfall does not: the C++ scene hangs it below the
        // zone's origin, Python stands it on it. Such a view reads pixels
        // wherever its middle is, so the answers still agree.)
        for (const Json& index : scene["stacked"]) {
            const Json& box = scene["layers"][index.get<size_t>()]["bounds"];
            const Layer* layer =
                built.scene.get(built.ids[index.get<size_t>()]);
            REQUIRE(layer != nullptr);
            CHECK(layer->bounds == Rect{box[0].get<double>(),
                                        box[1].get<double>(),
                                        box[2].get<double>(),
                                        box[3].get<double>()});
        }
        for (const Json& view : scene["views"]) {
            INFO("scene: " << scene["name"].get<std::string>()
                           << ", view: " << view["name"].get<std::string>());
            const Camera camera = camera_of(view);
            const RulerScale scale = ruler_scale(camera, built.scene);
            CHECK(scale.unit == unit_of(view));
            const double expected = view["per_pixel"].get<double>();
            const bool by_image = !view["by_layer"].is_null() &&
                                  scale.unit == RulerUnit::Metres;
            if (by_image) {
                // Through the image's georeferencing: PROJ's numbers.
                CHECK_THAT(scale.amount, WithinRel(expected, kProjTolerance));
                ++through_image;
            } else {
                CHECK(same_number(scale.amount, expected));
                ++(scale.unit == RulerUnit::Pixels ? in_pixels : on_map);
            }
        }
    }
    CHECK(on_map > 300);
    CHECK(through_image > 40);
    CHECK(in_pixels > 30);
}

TEST_CASE("Of two images as near the first of the stack or the one on top "
          "gives the scale",
          "[rulers]") {
    // The same ground twice: 100 pixels of 2 m, and 200 pixels of 1 m.
    const auto header = [](int size, double metres) {
        FileHeader made;
        made.width = size;
        made.height = size;
        made.affine = {metres, 0.0, 583000.0, 0.0, -metres, 4507000.0};
        made.crs.epsg = 32618;
        return made;
    };
    Scene scene;
    const LayerId coarse =
        scene.add("D:/t/coarse.tif", "coarse", "g", header(100, 2.0), true).id;
    const LayerId fine =
        scene.add("D:/t/fine.tif", "fine", "g", header(200, 1.0), true).id;
    const double coarse_metres =
        source_metres_per_pixel(*scene.get(coarse)).value();
    const double fine_metres =
        source_metres_per_pixel(*scene.get(fine)).value();
    CHECK(coarse_metres > 1.9);
    CHECK(fine_metres < 1.1);

    Camera camera;
    camera.resize(400, 300);
    camera.set_scale(10.0);
    // The scale the ruler gives when it reads an image of ``metres``.
    const auto reads = [&](double metres) {
        const RulerScale scale = ruler_scale(camera, scene);
        return scale.unit == RulerUnit::Metres &&
               scale.amount == 10.0 / kPixelZoneScale * metres;
    };

    // In the zone with both on the map, equally far off (one box holds
    // both): the one drawn on top.
    REQUIRE(scene.get(coarse)->bounds == scene.get(fine)->bounds);
    camera.centre_on(kPixelZoneOriginX + 5000.0, -3000.0);
    CHECK(reads(fine_metres));
    scene.raise(coarse);
    CHECK(reads(coarse_metres));

    // Waterfall, the middle of the gap between the two: the first of the
    // stack, as Python's walk of it finds.
    scene.stack_as_stored({coarse, fine});
    const double gap_middle =
        scene.get(coarse)->bounds.south - kWaterfallGap / 2.0;
    REQUIRE(gap_middle - scene.get(fine)->bounds.north == kWaterfallGap / 2.0);
    camera.centre_on(kPixelZoneOriginX + 1000.0, gap_middle);
    CHECK(reads(coarse_metres));
    scene.stack_as_stored({fine, coarse});
    camera.centre_on(kPixelZoneOriginX + 1000.0,
                     scene.get(fine)->bounds.south - kWaterfallGap / 2.0);
    CHECK(reads(fine_metres));
    // Nearer one than the other: that one, whichever is first.
    camera.centre_on(kPixelZoneOriginX + 1000.0,
                     scene.get(coarse)->bounds.north + 10.0);
    CHECK(reads(coarse_metres));
}

TEST_CASE("Where shown images overlap the scale is read from the one whose "
          "picture has data there",
          "[rulers]") {
    // A transform that cannot be undone puts an image in the pixel zone,
    // yet its pixels have a ground size: 1 m across one, 3 m the other.
    const auto header = [](double metres) {
        FileHeader made;
        made.width = 100;
        made.height = 100;
        made.affine = {metres, 0.0, 583000.0, 0.0, 0.0, 4507000.0};
        made.crs.epsg = 32618;
        return made;
    };
    Scene scene;
    const Layer& below = scene.add("D:/t/one.tif", "one", "g", header(1.0),
                                   true);
    const Layer& above = scene.add("D:/t/three.tif", "three", "g",
                                   header(3.0), true);
    REQUIRE_FALSE(below.placeable);
    REQUIRE(below.bounds == above.bounds);
    Camera camera;
    camera.resize(400, 300);
    camera.set_scale(5.0);
    const Point middle = below.bounds.centre();
    camera.centre_on(middle.x, middle.y);

    const double one = source_metres_per_pixel(below).value();
    const double three = source_metres_per_pixel(above).value();
    CHECK(three > 2.9);
    CHECK(ruler_scale(camera, scene).amount == 5.0 / kPixelZoneScale * three);
    // The upper picture is empty there: the lower one is what is seen.
    const LayerId empty = above.id;
    const Scene::DataAt data_at = [empty](const Layer& layer, double,
                                          double) -> std::optional<bool> {
        return layer.id != empty;
    };
    CHECK(ruler_scale(camera, scene, data_at).amount ==
          5.0 / kPixelZoneScale * one);
}

TEST_CASE("The four rulers of a view come from its camera and its scene",
          "[rulers]") {
    int views = 0;
    for (const Json& scene : cases()["scenes"]) {
        Built built;
        build(scene, built);
        for (const Json& view : scene["views"]) {
            // Views of a canvas with no frame and no scroll bars, as the
            // C++ map is: the rulers are as long as the view.
            if (!view["bare"].get<bool>()) continue;
            INFO("scene: " << scene["name"].get<std::string>()
                           << ", view: " << view["name"].get<std::string>());
            const Camera camera = camera_of(view);
            const TextWidth degree_text = [&view](std::string_view text) {
                return widths_of(view["longitude"])(text) +
                       widths_of(view["latitude"])(text);
            };
            const TextWidth distance_text = [&view](std::string_view text) {
                // "0" is on both rulers, at one width.
                const double across = widths_of(view["across"])(text);
                return across != 0.0 ? across : widths_of(view["down"])(text);
            };
            const MapRulers rulers =
                map_rulers(camera, built.scene, degree_text, distance_text);
            CHECK(rulers.top_distance.length ==
                  view["across"]["length"].get<double>());
            CHECK(rulers.left_distance.length ==
                  view["down"]["length"].get<double>());
            check_ticks(rulers.top_degrees, view["longitude"]);
            check_ticks(rulers.left_degrees, view["latitude"]);
            const RulerScale scale = ruler_scale(camera, built.scene);
            CHECK(same_number(rulers.scale.amount, scale.amount));
            CHECK(rulers.scale.unit == scale.unit);
            if (same_number(scale.amount, view["per_pixel"].get<double>())) {
                check_ticks(rulers.top_distance, view["across"]);
                check_ticks(rulers.left_distance, view["down"]);
                ++views;
            } else {
                // A scale through PROJ differs from Python's in its last
                // bits, and a tick may then fall a pixel off Python's:
                // the rulers are still the ones this scale gives.
                CHECK(rulers.top_distance ==
                      distance_ruler(scale, RulerEdge::Top, camera.width(),
                                     distance_text));
                CHECK(rulers.left_distance ==
                      distance_ruler(scale, RulerEdge::Left, camera.height(),
                                     distance_text));
            }
        }
    }
    CHECK(views > 150);
}

TEST_CASE("A ruler with nothing to measure is blank", "[rulers]") {
    Camera camera;
    camera.resize(800, 600);
    camera.centre_on(-8238000.0, 4970000.0);
    camera.set_scale(2.0);
    // No image open: no degrees. An image open: both rulers have ticks,
    // and need no width callback to have them.
    CHECK(longitude_ruler(camera, false, {}).ticks.empty());
    CHECK(latitude_ruler(camera, false, {}).ticks.empty());
    CHECK_FALSE(longitude_ruler(camera, true, {}).ticks.empty());
    CHECK_FALSE(latitude_ruler(camera, true, {}).ticks.empty());

    // No scale, no length: no distances. Python raises on a scale that is
    // not a number; here the ruler is blank.
    const RulerScale metre{1.0, RulerUnit::Metres};
    CHECK_FALSE(distance_ruler(metre, RulerEdge::Top, 800.0, {}).ticks.empty());
    CHECK(distance_ruler(metre, RulerEdge::Top, 0.0, {}).ticks.empty());
    CHECK(distance_ruler(metre, RulerEdge::Left, -5.0, {}).ticks.empty());
    for (const double amount : {0.0, -1.0, std::nan(""), HUGE_VAL}) {
        const RulerScale scale{amount, RulerUnit::Metres};
        CHECK(distance_ruler(scale, RulerEdge::Top, 800.0, {}).ticks.empty());
        CHECK(distance_ruler(scale, RulerEdge::Left, 600.0, {}).ticks.empty());
    }
    CHECK(distance_ruler({1e300, RulerUnit::Metres}, RulerEdge::Top, 1e9, {})
              .ticks.empty());
}
