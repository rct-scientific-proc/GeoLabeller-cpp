// Typed coordinates, against what the Python app makes of the same text
// (tests/oracle/make_goto_location_fixtures.py made the fixture). Every
// comparison is exact: the same groups of tokens, the same degrees to the
// last bit, the same refusals.
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/goto_location.h"
#include "fixture_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const Json& cases() {
    static const Json data = json_file(std::string(GEOLABELLER_FIXTURES) +
                                       "/goto_location/cases.json");
    return data;
}

}  // namespace

TEST_CASE("A typed text is split into the groups of tokens Python finds") {
    int unusable = 0;
    for (const Json& entry : cases()["parse"]) {
        const std::string text = entry["text"].get<std::string>();
        INFO("text: " << entry["text"].dump());
        const auto groups = tokenise_coordinates(text);
        if (entry["groups"].is_null()) {
            ++unusable;
            CHECK_FALSE(groups.has_value());
            continue;
        }
        REQUIRE(groups.has_value());
        CHECK(*groups ==
              entry["groups"].get<std::vector<std::vector<std::string>>>());
    }
    // The fixture holds both kinds.
    CHECK(unusable > 300);
    CHECK(cases()["parse"].size() - static_cast<size_t>(unusable) > 300);
}

TEST_CASE("A group of tokens comes to the degrees and the mark Python gives") {
    int groups = 0;
    for (const Json& entry : cases()["parse"]) {
        if (entry["degrees"].is_null()) continue;
        INFO("text: " << entry["text"].dump());
        const auto tokens =
            entry["groups"].get<std::vector<std::vector<std::string>>>();
        for (size_t i = 0; i < tokens.size(); ++i) {
            const Json& expected = entry["degrees"][i];
            const auto value = group_to_degrees(tokens[i]);
            ++groups;
            if (expected.is_null()) {
                CHECK_FALSE(value.has_value());
                continue;
            }
            REQUIRE(value.has_value());
            CHECK(same_number(value->degrees, number_of(expected[0])));
            CHECK(value->mark ==
                  (expected[1].is_null() ? std::string()
                                         : expected[1].get<std::string>()));
        }
    }
    CHECK(groups > 1500);
}

TEST_CASE("A typed text is the position Python reads, to the last bit") {
    int read = 0;
    for (const Json& entry : cases()["parse"]) {
        const std::string text = entry["text"].get<std::string>();
        INFO("text: " << entry["text"].dump());
        const auto place = parse_lat_lon(text);
        if (entry["result"].is_null()) {
            CHECK_FALSE(place.has_value());
            continue;
        }
        ++read;
        REQUIRE(place.has_value());
        CHECK(same_number(place->lat, number_of(entry["result"][0])));
        CHECK(same_number(place->lon, number_of(entry["result"][1])));
    }
    CHECK(read > 500);
    CHECK(cases()["parse"].size() > 1500);
}

TEST_CASE("A token is a number unless it is a letter or an axis word") {
    for (const char* word : {"N", "S", "E", "W", "LAT", "LON"}) {
        CHECK_FALSE(is_number_token(word));
    }
    for (const char* number : {"40", "-73.98", ".5", "+0"}) {
        CHECK(is_number_token(number));
    }
}

TEST_CASE("A position is echoed back in Python's words") {
    for (const Json& entry : cases()["format"]) {
        const LatLon place{number_of(entry["lat"]), number_of(entry["lon"])};
        INFO("lat " << entry["lat"].dump() << " lon " << entry["lon"].dump());
        CHECK(format_lat_lon(place) == entry["text"].get<std::string>());
    }
    CHECK(cases()["format"].size() > 100);
}

TEST_CASE("Web Mercator's last latitude is the Python app's") {
    CHECK(kGotoMaxLatitude == cases()["max_latitude"].get<double>());
}
