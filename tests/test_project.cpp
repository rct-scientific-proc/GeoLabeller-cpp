// The project model and its file, against what the Python app reads and
// writes (tests/oracle/make_project_fixtures.py made the fixtures).
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/canonical_path.h"
#include "core/geo.h"
#include "core/identity.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "json_compare.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/project/";

std::filesystem::path scratch_file(const std::string& name) {
    const std::filesystem::path folder =
        scratch_root() / "project";
    std::filesystem::create_directories(folder);
    return folder / from_utf8(name);
}

Project load_fixture(const std::string& relative) {
    return load_project(from_utf8(kFixtures + relative));
}

}  // namespace

TEST_CASE("A project the Python app saved is written back the same",
          "[project]") {
    const std::string name = GENERATE_COPY(std::string("survey"),
                                           std::string("second"),
                                           std::string("empty"));
    CAPTURE(name);
    const std::string file = kFixtures + "written/" + name + ".geolabel";
    const Project project = load_project(from_utf8(file));

    Json mine = project_to_json(project);
    const Json theirs = read_json(file);
    std::vector<std::string> differences;
    compare(mine, theirs, CompareOptions{}, differences);
    INFO(joined(differences));
    REQUIRE(differences.empty());

    // And as text: the same order, indentation, escapes and number
    // spelling as json.dumps(indent=2). (The numbers each program derives
    // for itself were taken from the Python file where they agreed.)
    CHECK(dump_as_python(mine) == read_text(file));
}

TEST_CASE("A saved file reads back as the same project", "[project]") {
    const Project project = load_fixture("written/survey.geolabel");
    const auto file = scratch_file("round trip \xc3\xa9t\xc3\xa9.geolabel");
    const Json written = save_project(project, file);
    const Project again = load_project(file);
    CHECK(project_to_json(again) == written);
    CHECK(content_digest(again) == content_digest(project));
    // No temporary file is left beside it.
    auto temporary = file;
    temporary += ".tmp";
    CHECK_FALSE(std::filesystem::exists(temporary));
}

TEST_CASE("What the file stores is kept to the last digit", "[project]") {
    Project project = load_fixture("written/survey.geolabel");
    const auto found = project.find_label(1);
    REQUIRE(found);
    CHECK(*found.label->lon == -74.01366932493542);
    CHECK(*found.label->lat == 40.707560636746855);
    CHECK(found.label->pixel_x == 1024.5);
    CHECK(found.label->pixel_y == 768.25);
    CHECK(found.label->group_id == "HULL-77");
    CHECK(found.label->confidence == 4);
    CHECK(found.label->review == "accepted");
    CHECK(found.label->masks.size() == 1);
    CHECK(found.label->masks[0]["rle"] == "3145728,14,4082,14,9437310");
    CHECK(found.label->attribution["created"]["by"] == "ruth");
    CHECK(*found.label->orientation_px_rad == -2.356194490192345);
    CHECK(found.image->name == "tile_014");

    // A label whose file gave it no ground position keeps none in the
    // model, and is asked for through its image.
    Project script = load_fixture("tolerant/no_ground.json");
    const auto bare = script.find_label(1);
    REQUIRE(bare);
    CHECK_FALSE(bare.label->lat);
    CHECK_FALSE(bare.label->lon);
    const auto ground = bare.image->ground_of(*bare.label);
    REQUIRE(ground);
    CHECK(ground->lat > 41.0);
    CHECK(ground->lat < 43.0);
}

TEST_CASE("Files a script wrote load as the Python app loads them",
          "[project]") {
    const std::string name = GENERATE_COPY(
        std::string("numbers_as_text"), std::string("whole_numbers"),
        std::string("no_ground"), std::string("latitude_off_the_globe"),
        std::string("ids_missing"), std::string("ratings_not_ratings"),
        std::string("stale_counters"), std::string("group_names_disagree"),
        std::string("duplicate_image_entries"),
        std::string("legacy_mask_runs"), std::string("odd_display_settings"),
        std::string("presets_as_numbers"), std::string("odd_group_splits"),
        std::string("group_splits_not_an_object"), std::string("format_5_3"));
    CAPTURE(name);
    const Project project = load_fixture("tolerant/" + name + ".json");
    Json mine = project_to_json(project);
    const Json theirs = read_json(kFixtures + "tolerant/" + name +
                                  ".expected.json");
    CompareOptions options;
    options.skip_identifiers = name == "ids_missing";
    // A whole number a script wrote where a fraction belongs (a width of
    // 3) is written back as 3.0 here and as 3 by the Python app: the same
    // value, and the same to every reader.
    options.any_number_kind = true;
    std::vector<std::string> differences;
    compare(mine, theirs, options, differences);
    INFO(joined(differences));
    CHECK(differences.empty());
}

TEST_CASE("Identifiers a file lacks are made up, each its own",
          "[project]") {
    Project project = load_fixture("tolerant/ids_missing.json");
    const auto found = project.find_label(3);
    REQUIRE(found);
    CHECK(found.label->unique_id.size() == 36);
    CHECK(found.label->object_id.size() == 36);
    CHECK(found.label->unique_id != found.label->object_id);
    CHECK(new_uuid() != new_uuid());
    const std::string id = new_uuid();
    CHECK(id[14] == '4');                           // version 4
    CHECK(std::string("89ab").find(id[19]) != std::string::npos);
}

TEST_CASE("A file of the wrong kind is refused in the Python app's sentence",
          "[project]") {
    const Json cases = read_json(kFixtures + "refused.json");
    REQUIRE(cases.size() >= 20);
    for (const Json& one : cases) {
        const std::string name = one["name"].get<std::string>();
        CAPTURE(name);
        try {
            (void)project_from_json(one["file"]);
            FAIL("loaded, where the Python app refuses");
        } catch (const ProjectFileError& error) {
            CHECK(std::string(error.what()) ==
                  one["sentence"].get<std::string>());
        }
    }
}

TEST_CASE("Only the current format and the one before it are read",
          "[project]") {
    Json old_format = Json::object();
    old_format["version"] = "4.9";
    old_format["classes"] = Json::array();
    old_format["images"] = Json::array();
    try {
        (void)project_from_json(old_format);
        FAIL("an older format loaded");
    } catch (const ProjectFileError& error) {
        const std::string sentence = error.what();
        CHECK(sentence.find("4.9") != std::string::npos);
        CHECK(sentence.find("5.4") != std::string::npos);
        CHECK(sentence.find("Python") != std::string::npos);
    }
    old_format.erase("version");                    // none: format 1.0
    CHECK_THROWS_AS(project_from_json(old_format), ProjectFileError);
    old_format["version"] = "6.0";
    CHECK_THROWS_AS(project_from_json(old_format), ProjectFileError);
    old_format["version"] = "5.2";
    CHECK_THROWS_AS(project_from_json(old_format), ProjectFileError);
    // 5.3 has every field of 5.4 but the train / validate / test sets.
    old_format["version"] = "5.3";
    CHECK_NOTHROW(project_from_json(old_format));
    old_format["version"] = kProjectFormat;
    CHECK_NOTHROW(project_from_json(old_format));
    CHECK(std::string(kProjectFormat) == "5.4");

    const auto broken = scratch_file("broken.geolabel");
    {
        std::ofstream out(broken);
        out << "{\"version\": \"5.4\", ";
    }
    CHECK_THROWS_AS(load_project(broken), ProjectFileError);
    CHECK_THROWS_AS(load_project(scratch_file("not there.geolabel")),
                    ProjectFileError);
}

TEST_CASE("One spelling for one file", "[project]") {
    const Json functions = read_json(kFixtures + "functions.json");
    for (const Json& pair : functions["canonical_path"]) {
        const std::string given = pair[0].get<std::string>();
        CAPTURE(given);
        CHECK(canonical_path(given) == pair[1].get<std::string>());
    }
    CHECK(base_name("D:/a/b.tif") == "b.tif");
    CHECK(base_name("D:\\a\\b.tif") == "b.tif");
    CHECK(stem("D:/a/b.c.tif") == "b.c");
    CHECK(stem(".hidden") == ".hidden");
    CHECK(extension_lower("D:/a/B.TIF") == "tif");
    CHECK(extension_lower("D:/a/noext").empty());
}

TEST_CASE("A pixel's ground place, and back, match the Python app",
          "[project]") {
    const Project project = load_fixture("written/survey.geolabel");
    const Json functions = read_json(kFixtures + "functions.json");
    int compared = 0;
    for (const Json& entry : functions["ground"]) {
        const std::string path = entry["path"].get<std::string>();
        const ImageEntry* image = project.image(path);
        REQUIRE(image != nullptr);
        for (const Json& sample : entry["samples"]) {
            const double px = sample["pixel"][0].get<double>();
            const double py = sample["pixel"][1].get<double>();
            CAPTURE(path, px, py);
            const auto place = image->pixel_to_latlon(px, py);
            if (sample["latlon"].is_null()) {
                CHECK_FALSE(place);
                continue;
            }
            REQUIRE(place);
            // 1e-9 degrees is about a tenth of a millimetre.
            CHECK_THAT(place->lat,
                       WithinAbs(sample["latlon"][0].get<double>(), 1e-9));
            CHECK_THAT(place->lon,
                       WithinAbs(sample["latlon"][1].get<double>(), 1e-9));
            const auto back = image->latlon_to_pixel(
                sample["latlon"][0].get<double>(),
                sample["latlon"][1].get<double>());
            REQUIRE(back);
            CHECK_THAT((*back)[0],
                       WithinAbs(sample["back"][0].get<double>(), 1e-5));
            CHECK_THAT((*back)[1],
                       WithinAbs(sample["back"][1].get<double>(), 1e-5));
            ++compared;
        }
    }
    CHECK(compared >= 30);
}

TEST_CASE("A file written past 180 degrees keeps its own longitudes",
          "[project]") {
    const Project project = load_fixture("written/survey.geolabel");
    const ImageEntry* fiji = project.image("D:/survey/dateline/fiji.tif");
    REQUIRE(fiji != nullptr);
    // Column 150 is at 180.005 in the file: -179.995 on the globe.
    const auto place = fiji->pixel_to_latlon(150.0, 50.0);
    REQUIRE(place);
    CHECK_THAT(place->lon, WithinAbs(-179.995, 1e-9));
    // And the way back lands on the same column, not a turn away.
    const auto pixel = fiji->latlon_to_pixel(place->lat, place->lon);
    REQUIRE(pixel);
    CHECK_THAT((*pixel)[0], WithinAbs(150.0, 1e-6));
    CHECK_THAT((*pixel)[1], WithinAbs(50.0, 1e-6));
}

TEST_CASE("Distances and headings are on the WGS84 ellipsoid", "[project]") {
    const Json functions = read_json(kFixtures + "functions.json");
    for (const Json& one : functions["geodesic"]) {
        const double lat1 = one["from"][0].get<double>();
        const double lon1 = one["from"][1].get<double>();
        const double lat2 = one["to"][0].get<double>();
        const double lon2 = one["to"][1].get<double>();
        CAPTURE(lat1, lon1, lat2, lon2);
        const double expected = one["distance"].get<double>();
        CHECK_THAT(geodesic_distance(lat1, lon1, lat2, lon2),
                   WithinAbs(expected, 1e-6));
        const GeodesicLine line = geodesic_inverse(lat1, lon1, lat2, lon2);
        CHECK_THAT(line.distance_m, WithinAbs(expected, 1e-6));
        if (expected > 1.0) {
            CHECK_THAT(line.azimuth_deg,
                       WithinAbs(one["azimuth"].get<double>(), 1e-9));
            CHECK_THAT(line.back_azimuth_deg,
                       WithinAbs(one["back_azimuth"].get<double>(), 1e-9));
            // There and back: the direct problem undoes the inverse.
            const LatLon there =
                geodesic_direct(lat1, lon1, line.azimuth_deg, line.distance_m);
            CHECK_THAT(there.lat, WithinAbs(lat2, 1e-9));
            CHECK_THAT(geodesic_distance(there.lat, there.lon, lat2, lon2),
                       WithinAbs(0.0, 1e-6));
        }
    }
}

TEST_CASE("The map's own coordinates there and back", "[project]") {
    double x = 0.0;
    double y = 0.0;
    lonlat_to_mercator(-73.99999938283723, 40.713957002778706, x, y);
    // pyproj: Transformer.from_crs(4326, 3857, always_xy=True)
    CHECK_THAT(x, WithinAbs(-8237642.25, 1e-6));
    CHECK_THAT(y, WithinAbs(4970241.5, 1e-6));
    double lon = 0.0;
    double lat = 0.0;
    mercator_to_lonlat(x, y, lon, lat);
    CHECK_THAT(lon, WithinAbs(-73.99999938283723, 1e-12));
    CHECK_THAT(lat, WithinAbs(40.713957002778706, 1e-12));
    lonlat_to_mercator(180.0, 0.0, x, y);
    CHECK_THAT(x, WithinAbs(kMercatorMax, 1e-6));
    CHECK_THAT(y, WithinAbs(0.0, 1e-6));
}

TEST_CASE("Combining two projects takes everything from both", "[project]") {
    const Project first = load_fixture("written/survey.geolabel");
    const Project second = load_fixture("written/second.geolabel");
    const Project combined = combine_projects(first, second);
    Json mine = project_to_json(combined);
    const Json theirs = read_json(kFixtures + "combined.geolabel");
    CompareOptions options;
    options.loose_pixels = true;    // Python clones through the file form
    std::vector<std::string> differences;
    compare(mine, theirs, options, differences);
    INFO(joined(differences));
    CHECK(differences.empty());
    // Neither input changed.
    CHECK(project_to_json(first) ==
          project_to_json(load_fixture("written/survey.geolabel")));
}

TEST_CASE("Labels are added, moved, linked and removed", "[project]") {
    Project project;
    project.add_class("vessel");
    CHECK_FALSE(project.add_class("vessel"));
    CHECK_FALSE(project.add_class(""));

    // The same file under two spellings is one image.
    Label& first = project.add_label("vessel", 10.0, 20.0, 15.0, 42.0, "a",
                                     "g", "D:\\dir\\a.tif");
    const LabelId a = first.id;
    const LabelId b = project
                          .add_label("vessel", 30.0, 40.0, 15.1, 42.1, "a",
                                     "g", "D:/dir/sub/../a.tif")
                          .id;
    const LabelId c = project
                          .add_label("vessel", 5.0, 6.0, std::nullopt,
                                     std::nullopt, "b", "g", "D:/dir/b.tif")
                          .id;
    CHECK(project.image_count() == 2);
    CHECK(project.label_count() == 3);
    CHECK(a == 1);
    CHECK(b == 2);
    CHECK(c == 3);
    CHECK(project.next_id == 4);
    CHECK(project.find_label(a).image->path == "D:/dir/a.tif");

    // Linking: one object, and the name goes to all of it.
    const std::string object = project.link_labels(a, c);
    CHECK_FALSE(object.empty());
    CHECK(project.find_label(c).label->object_id == object);
    CHECK(project.linked_labels(a).size() == 2);
    CHECK(project.linked_labels(b).empty());
    CHECK(project.set_group_id(c, "  hull 9 ") == std::vector<LabelId>{a, c});
    CHECK(project.find_label(a).label->group_id == "hull 9");
    // Two objects merge: b's joins, and takes the name.
    CHECK(project.link_labels(a, b) == object);
    CHECK(project.find_label(b).label->group_id == "hull 9");
    CHECK(project.object_label_ids(object) == std::vector<LabelId>{a, b, c});
    CHECK(project.link_labels(a, 99).empty());

    // Unlinking: its own object again, and no name.
    project.unlink_label(b);
    CHECK(project.find_label(b).label->object_id != object);
    CHECK(project.find_label(b).label->group_id.empty());
    CHECK(project.object_size(object) == 2);

    // Moving within its image, then onto another.
    CHECK(project.move_label(a, 11.0, 21.0, 15.5, 42.5));
    CHECK(project.find_label(a).label->pixel_x == 11.0);
    CHECK(project.find_label(a).image->path == "D:/dir/a.tif");
    CHECK(project.move_label(a, 1.0, 2.0, std::nullopt, std::nullopt,
                             "D:/dir/b.tif", "b", "g"));
    CHECK(project.find_label(a).image->path == "D:/dir/b.tif");
    CHECK_FALSE(project.find_label(a).label->lat);
    CHECK(project.image("D:/dir/a.tif")->labels.size() == 1);
    CHECK(project.image("D:/dir/b.tif")->labels.size() == 2);
    CHECK(project.linked_labels(a).size() == 2);    // still one object
    CHECK_FALSE(project.move_label(99, 0, 0, 0.0, 0.0));

    // Relocating an image keeps its labels reachable by id.
    CHECK(project.relocate_image("D:/dir/b.tif", "E:/moved/b.tif"));
    CHECK(project.find_label(a).image->path == "E:/moved/b.tif");
    CHECK_FALSE(project.relocate_image("E:/moved/b.tif", "D:/dir/a.tif"));
    CHECK_FALSE(project.relocate_image("D:/nowhere.tif", "D:/x.tif"));

    // Removing a label, then an image with what is on it.
    project.remove_label(c);
    CHECK_FALSE(project.find_label(c));
    CHECK(project.label_count() == 2);
    CHECK(project.object_size(object) == 1);
    const size_t position = project.image_position("E:/moved/b.tif");
    auto removed = project.remove_image("E:/moved/b.tif");
    REQUIRE(removed);
    CHECK_FALSE(project.find_label(a));
    CHECK(project.image_count() == 1);
    // Put back where it was (an undo): everything is reachable again.
    CHECK(project.insert_image(std::move(removed), position));
    CHECK(project.find_label(a));
    CHECK(project.image_position("E:/moved/b.tif") == position);

    // An id once given out is never given again.
    project.clear_labels();
    CHECK(project.label_count() == 0);
    CHECK(project.add_label("vessel", 0, 0, 0.0, 0.0, "a", "g",
                            "D:/dir/a.tif")
              .id == 4);
}

TEST_CASE("Classes are renamed, merged and removed", "[project]") {
    Project project = load_fixture("written/survey.geolabel");
    const size_t before = project.label_count();
    CHECK(project.rename_class("vessel", "ship") == 5);
    CHECK(project.classes[0] == "ship");
    CHECK(project.rename_class("nothing", "x") == 0);
    CHECK(project.rename_class("ship", "ship") == 0);
    CHECK(project.rename_class("ship", "") == 0);
    // Onto a name already there: the two merge, the kept name keeps its
    // place.
    CHECK(project.rename_class("ship", "buoy") == 5);
    CHECK(project.classes ==
          std::vector<std::string>{"buoy", "Schiff \xc3\xbc" "ber 30 m",
                                   "\xe8\x88\xb9"});
    CHECK(project.label_count() == before);
    project.remove_class("buoy");
    CHECK(project.label_count() == 1);
    CHECK_FALSE(project.find_label(1));
    CHECK(project.find_label(5));       // the one label of another class
}

TEST_CASE("Waypoints are named, renamed and removed", "[project]") {
    Project project;
    CHECK(project.add_waypoint(1.0, 2.0).name == "WP 1");
    CHECK(project.add_waypoint(3.0, 4.0, "  pier ").name == "pier");
    CHECK(project.add_waypoint(5.0, 6.0, "   ").name == "WP 3");
    CHECK(project.rename_waypoint(1, " quay "));
    CHECK(project.waypoint(1)->name == "quay");
    CHECK_FALSE(project.rename_waypoint(1, "  "));
    CHECK_FALSE(project.rename_waypoint(9, "x"));
    CHECK(project.remove_waypoint(2));
    CHECK_FALSE(project.remove_waypoint(2));
    CHECK(project.waypoints.size() == 2);
    CHECK(project.add_waypoint(0.0, 0.0).id == 4);
}

TEST_CASE("Unsaved work is told by what would be written", "[project]") {
    Project project = load_fixture("written/survey.geolabel");
    const std::string saved = content_digest(project);
    CHECK(saved.size() == 64);
    project.find_label(2).label->description = "changed";
    CHECK(content_digest(project) != saved);
    // Changed back is, correctly, no change.
    project.find_label(2).label->description.clear();
    CHECK(content_digest(project) == saved);
    // The id counters are bookkeeping, not work.
    project.next_id += 5;
    project.next_waypoint_id += 5;
    CHECK(content_digest(project) == saved);
}

TEST_CASE("The file has Windows line endings, as the Python app writes it",
          "[project]") {
    const Project project = load_fixture("written/second.geolabel");
    const auto file = scratch_file("line endings.geolabel");
    save_project(project, file);
    std::ifstream in(file, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 100);
    size_t bare = 0;
    for (size_t i = 0; i < bytes.size(); ++i) {
        if (bytes[i] == '\n' && (i == 0 || bytes[i - 1] != '\r')) ++bare;
    }
    CHECK(bare == 0);
    CHECK(bytes.find("\r\n") != std::string::npos);
}

TEST_CASE("Mask names in use are found, first seen first", "[project]") {
    const Project project = load_fixture("written/survey.geolabel");
    CHECK(mask_names_in_use(project) == std::vector<std::string>{"hull"});
}
