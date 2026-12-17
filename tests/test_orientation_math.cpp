// A drawn line as an angle, a true heading and a length, against the
// Python app (tests/oracle/make_orientation_math_fixtures.py made the
// fixture).
//
// The angle of a vector in pixel space is arithmetic and is compared to
// the last bit. Everything that goes to the ground goes through PROJ,
// and the fixture was written by PROJ 9.8.1 (pyproj 3.8.0) while this
// build links PROJ 9.9.0: a place may come back a few units in the last
// place away, some nanometres on the ground. Those results are compared
// within the tolerances below, each with what was measured over the
// fixture when it was set.
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/orientation_math.h"
#include "fixture_values.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

// A true heading, on every line down to a nanometre long. Measured: 7e-9
// degrees at worst.
constexpr double kHeadingToleranceDeg = 1e-7;
// A ground length, on lines up to 28 km. Measured: 4.3e-9 m at worst.
constexpr double kLengthToleranceM = 1e-6;
// A pixel angle carried from a heading. Measured: 1.8e-10 radians at
// worst.
constexpr double kAngleToleranceRad = 1e-8;

struct Fixture {
    Json data;
    std::map<std::string, ImageEntry> images;
};

const Fixture& fixture() {
    static const Fixture loaded = [] {
        Fixture out;
        out.data = json_file(std::string(GEOLABELLER_FIXTURES) +
                             "/orientation_math/cases.json");
        for (const Json& entry : out.data["images"]) {
            ImageEntry image;
            image.name = entry["name"].get<std::string>();
            image.path = "D:/fixtures/" + image.name + ".tif";
            image.original_width = entry["width"].get<int>();
            image.original_height = entry["height"].get<int>();
            if (!entry["affine"].is_null()) {
                image.affine = entry["affine"].get<std::array<double, 6>>();
            }
            if (!entry["crs_epsg"].is_null()) {
                image.crs_epsg = entry["crs_epsg"].get<int>();
            }
            image.crs_wkt = entry["crs_wkt"].get<std::string>();
            out.images.emplace(image.name, std::move(image));
        }
        return out;
    }();
    return loaded;
}

const ImageEntry& image_of(const Json& entry) {
    return fixture().images.at(entry["image"].get<std::string>());
}

// The difference of two angles the short way round.
double turned(double a, double b, double whole_turn) {
    return std::abs(std::remainder(a - b, whole_turn));
}

}  // namespace

TEST_CASE("A CRS has a way to the ground where Python finds one") {
    int with = 0;
    int without = 0;
    for (const Json& entry : fixture().data["has_ground"]) {
        INFO("image: " << entry["image"].get<std::string>());
        const bool expected = entry["value"].get<bool>();
        CHECK(crs_has_ground(image_of(entry).crs_key()) == expected);
        ++(expected ? with : without);
    }
    CHECK(with >= 10);
    CHECK(without >= 3);
    CHECK_FALSE(crs_has_ground(CrsKey{}));
}

TEST_CASE("A drawn vector has the angle Python gives, to the last bit") {
    WINDOWS_MATHS();
    int without_length = 0;
    for (const Json& entry : fixture().data["principal"]) {
        INFO("line: " << entry["line"].dump());
        const auto line = entry["line"].get<std::array<double, 4>>();
        const auto angle =
            principal_angle_rad(line[0], line[1], line[2], line[3]);
        CHECK(same_number(angle, optional_number(entry["angle"])));
        if (angle) {
            CHECK(*angle > -std::numbers::pi);
            CHECK(*angle <= std::numbers::pi);
        } else {
            ++without_length;
        }
    }
    CHECK(without_length >= 3);
    CHECK(fixture().data["principal"].size() > 200);
}

TEST_CASE("A drawn line has the true heading and the length Python measures") {
    WINDOWS_MATHS();
    int measured = 0;
    int headed = 0;
    int unmeasured = 0;
    for (const Json& entry : fixture().data["lines"]) {
        INFO("image: " << entry["image"].get<std::string>()
                       << " line: " << entry["line"].dump());
        const ImageEntry& image = image_of(entry);
        const auto line = entry["line"].get<std::array<double, 4>>();
        const auto heading =
            true_heading_deg(line[0], line[1], line[2], line[3], image);
        const auto length =
            ground_length_m(line[0], line[1], line[2], line[3], image);
        if (entry.contains("raises")) {
            // Python raises in pyproj for a CRS with no way to the ground
            // (its callers ask crs_has_ground first); here there is
            // nothing to measure.
            CHECK_FALSE(heading.has_value());
            CHECK_FALSE(length.has_value());
            ++unmeasured;
            continue;
        }
        const auto expected_heading = optional_number(entry["heading"]);
        const auto expected_length = optional_number(entry["length"]);
        REQUIRE(length.has_value() == expected_length.has_value());
        REQUIRE(heading.has_value() == expected_heading.has_value());
        if (!expected_length) {
            ++unmeasured;
            continue;
        }
        ++measured;
        CHECK(std::abs(*length - *expected_length) <= kLengthToleranceM);
        if (!expected_heading) continue;
        ++headed;
        CHECK(*heading >= 0.0);
        CHECK(*heading < 360.0);
        CHECK(turned(*heading, *expected_heading, 360.0) <=
              kHeadingToleranceDeg);
    }
    CHECK(measured > 400);
    CHECK(headed > 400);
    CHECK(unmeasured > 100);
}

TEST_CASE("A heading is carried to the pixel angle the image itself gives") {
    int carried = 0;
    int nothing = 0;
    int python_differs = 0;
    for (const Json& entry : fixture().data["angles"]) {
        INFO("image: " << entry["image"].get<std::string>() << " heading "
                       << entry["heading"].dump() << " at "
                       << entry["lat"].dump() << ", " << entry["lon"].dump());
        const ImageEntry& image = image_of(entry);
        const auto heading = optional_number(entry["heading"]);
        std::optional<LatLon> place;
        if (!entry["lat"].is_null()) {
            place = LatLon{number_of(entry["lat"]), number_of(entry["lon"])};
        }
        const auto angle = pixel_angle_from_heading(heading, place, image);
        if (entry.contains("raises") || entry["by_image"].is_null()) {
            // No heading, no place, no georeferencing, or (where Python
            // raises) a CRS with no way to the ground.
            CHECK_FALSE(angle.has_value());
            if (!entry.contains("raises")) CHECK(entry["python"].is_null());
            ++nothing;
            continue;
        }
        REQUIRE(angle.has_value());
        ++carried;
        // The Python app's own function (2.11.7).
        const double python = number_of(entry["python"]);
        CHECK(turned(*angle, python, 2.0 * std::numbers::pi) <=
              kAngleToleranceRad);

        // The same walk with both ends placed by the image agrees, except
        // within ten metres of the 180th meridian. There the walk forward
        // crosses it: on an image whose CRS wraps there and is not written
        // past it, the image's walk is half a turn out; elsewhere the
        // function's walk back differs from it in the sixth decimal.
        const double expected = number_of(entry["by_image"]);
        if (turned(python, expected, 2.0 * std::numbers::pi) > 1e-6) {
            ++python_differs;
            const std::string name = entry["image"].get<std::string>();
            CHECK((name == "past 180" || name == "before -180" ||
                   name == "degrees to 180" ||
                   name == "web mercator at 180"));
        }
    }
    CHECK(carried > 1500);
    CHECK(nothing > 100);
    // (The oracle's own count, 82, takes pi and -pi as different.)
    CHECK(python_differs == 78);
}
