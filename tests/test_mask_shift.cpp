// Mask entries moved with their image, against the Python app's
// app/masks.py (tests/oracle/make_mask_shift_fixtures.py made the fixture).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/mask_shift.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixture =
    std::string(GEOLABELLER_FIXTURES) + "/mask_shift/cases.json";

std::optional<Json> answer(const Json& one) {
    const int width = one["width"].get<int>();
    const int height = one["height"].get<int>();
    if (one["call"] == "shift") {
        return shift_entry(one["entry"], one["dx"].get<std::int64_t>(),
                           one["dy"].get<std::int64_t>(), width, height);
    }
    return entry_to_full_image(one["entry"], width, height);
}

// The 1s of an entry as (row, column) places on its image, by walking
// its runs one pixel at a time: slow and plain, for small entries only.
std::vector<std::pair<std::int64_t, std::int64_t>> painted(const Json& entry) {
    const auto runs = entry_runs(entry);
    REQUIRE(runs);
    const std::int64_t width = entry["width"].get<std::int64_t>();
    const std::int64_t x0 = entry["x0"].get<std::int64_t>();
    const std::int64_t y0 = entry["y0"].get<std::int64_t>();
    std::vector<std::pair<std::int64_t, std::int64_t>> places;
    std::int64_t position = 0;
    bool ones = false;
    for (const std::int64_t run : *runs) {
        for (std::int64_t i = 0; ones && i < run; ++i) {
            places.emplace_back(y0 + (position + i) / width,
                                x0 + (position + i) % width);
        }
        position += run;
        ones = !ones;
    }
    return places;
}

}  // namespace

TEST_CASE("A mask entry is shifted and anchored as the Python app does it",
          "[mask_shift]") {
    const Json cases = read_json(kFixture);
    REQUIRE(cases.size() >= 500);
    int answered = 0;
    int refused = 0;
    for (const Json& one : cases) {
        const std::string name = one["name"].get<std::string>();
        CAPTURE(name);
        const std::optional<Json> mine = answer(one);
        if (one["expected"].is_null()) {
            // The Python app raised: one["error"] says what.
            CHECK_FALSE(mine);
            ++refused;
            continue;
        }
        REQUIRE(mine);
        // The same fields in the same order with the same values: the
        // text of the two is the same.
        CHECK(dump_as_python(*mine) == dump_as_python(one["expected"]));
        ++answered;
    }
    CHECK(answered >= 450);
    CHECK(refused >= 35);
}

TEST_CASE("A shifted mask covers the pixels it covered, moved",
          "[mask_shift]") {
    // Not the Python app's word for it: each pixel, one at a time.
    const Json cases = read_json(kFixture);
    int compared = 0;
    for (const Json& one : cases) {
        if (one["call"] != "shift" || one["expected"].is_null()) continue;
        const Json& entry = one["entry"];
        if (!entry["width"].is_number_integer() ||
            entry["width"].get<std::int64_t>() <= 0 ||
            entry["width"].get<std::int64_t>() > 1000 ||
            !entry["x0"].is_number_integer() ||
            !entry["y0"].is_number_integer()) {
            continue;
        }
        const std::string name = one["name"].get<std::string>();
        CAPTURE(name);
        const std::int64_t dx = one["dx"].get<std::int64_t>();
        const std::int64_t dy = one["dy"].get<std::int64_t>();
        const std::int64_t width = one["width"].get<std::int64_t>();
        const std::int64_t height = one["height"].get<std::int64_t>();
        std::vector<std::pair<std::int64_t, std::int64_t>> expected;
        for (const auto& [row, column] : painted(entry)) {
            const std::int64_t r = row - dy;
            const std::int64_t c = column - dx;
            if (r >= 0 && r < height && c >= 0 && c < width) {
                expected.emplace_back(r, c);
            }
        }
        const std::optional<Json> mine = answer(one);
        REQUIRE(mine);
        if (width > 0) CHECK(painted(*mine) == expected);
        ++compared;
    }
    CHECK(compared >= 300);
}

TEST_CASE("The runs of an entry are read from text or from a list",
          "[mask_shift]") {
    Json entry = Json::object();
    entry["rle"] = "12, +3,,85_000";
    CHECK(entry_runs(entry) == std::vector<std::int64_t>{12, 3, 85000});
    entry["rle"] = Json::array({4, "5", 6.9, true});
    CHECK(entry_runs(entry) == std::vector<std::int64_t>{4, 5, 6, 1});
    entry["rle"] = "";
    CHECK(entry_runs(entry) == std::vector<std::int64_t>{});
    entry["rle"] = "1,two";
    CHECK_FALSE(entry_runs(entry));
    entry["rle"] = 5;
    CHECK_FALSE(entry_runs(entry));
    entry.erase("rle");
    CHECK_FALSE(entry_runs(entry));
    CHECK_FALSE(entry_runs(Json::array()));
}
