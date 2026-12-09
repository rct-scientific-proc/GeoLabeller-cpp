// Masks: encoding, stored entries cut to windows and merged, the Wand and
// the tidy tools, polygons and statistics, against the Python app's
// app/masks.py (tests/oracle/make_masks_fixtures.py made the fixture).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/masks.h"
#include "fixture_values.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace Catch {
// A window as rows of 0s and 1s, for a failure's message.
template <>
struct StringMaker<geolabeller::Bitmap> {
    static std::string convert(const geolabeller::Bitmap& mask) {
        std::string out = std::to_string(mask.width) + "x" +
                          std::to_string(mask.height);
        for (int y = 0; y < std::min(mask.height, 60); ++y) {
            out += "\n";
            for (int x = 0; x < std::min(mask.width, 120); ++x) {
                out += mask.at(x, y) ? '1' : '0';
            }
        }
        return out;
    }
};
}  // namespace Catch

namespace {

const std::string kFixture =
    std::string(GEOLABELLER_FIXTURES) + "/masks/cases.json";

const Json& fixture() {
    static const Json data = read_json(kFixture);
    return data;
}

const Json& section(const char* name) {
    const Json& cases = fixture()[name];
    REQUIRE(cases.is_array());
    return cases;
}

// A window as the script writes one: numpy's packbits, the first pixel in
// the top bit of the first byte, in hexadecimal.
Bitmap bitmap_of(const Json& value) {
    Bitmap out(value["w"].get<int>(), value["h"].get<int>());
    const std::string bytes = from_hex(value["bits"].get<std::string>());
    for (size_t i = 0; i < out.bits.size(); ++i) {
        const auto byte = static_cast<unsigned char>(bytes[i / 8]);
        out.bits[i] = static_cast<std::uint8_t>((byte >> (7 - i % 8)) & 1);
    }
    return out;
}

std::optional<Bitmap> optional_bitmap(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return bitmap_of(value);
}

double float_of(const Json& value) {
    return number_from_bits(value.get<std::string>());
}

std::vector<double> floats_of(const Json& values) {
    std::vector<double> out;
    for (const Json& value : values) out.push_back(float_of(value));
    return out;
}

std::string hex_of(const std::vector<std::uint8_t>& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    for (const std::uint8_t byte : bytes) {
        out += digits[byte >> 4];
        out += digits[byte & 0x0F];
    }
    return out;
}

// The display pixels of a named picture, kept for the run.
DisplayPixels picture(const std::string& name) {
    static std::map<std::string, std::string> bytes;
    const Json& image = fixture()["images"][name];
    auto found = bytes.find(name);
    if (found == bytes.end()) {
        found = bytes.emplace(name, from_hex(image["bytes"].get<std::string>()))
                    .first;
    }
    DisplayPixels out;
    out.width = image["w"].get<int>();
    out.height = image["h"].get<int>();
    out.channels = image["channels"].get<int>();
    out.data = reinterpret_cast<const std::uint8_t*>(found->second.data());
    return out;
}

// splitmix64, as the script has it.
struct SplitMix {
    std::uint64_t state;
    std::uint64_t next() {
        state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }
};

// The raw window a recipe makes, as the script's raw_window does.
RawWindow raw_window(const Json& recipe) {
    SplitMix generator{recipe["seed"].get<std::uint64_t>()};
    const double offset = float_of(recipe["offset"]);
    const double scale = float_of(recipe["scale"]);
    const std::optional<double> nodata =
        recipe["nodata_value"].is_null()
            ? std::nullopt
            : std::optional<double>(float_of(recipe["nodata_value"]));
    const std::string dtype = recipe["dtype"].get<std::string>();
    const auto nan = recipe["nan"].get<std::uint64_t>();
    const auto sentinel = recipe["nodata"].get<std::uint64_t>();
    const auto infinite = recipe["inf"].get<std::uint64_t>();
    RawWindow out;
    out.width = recipe["width"].get<int>();
    out.height = recipe["height"].get<int>();
    const auto area =
        static_cast<size_t>(out.width) * static_cast<size_t>(out.height);
    // A rectangle raised above the rest: an object standing out of its
    // background.
    const Json* lift = recipe.contains("raise") ? &recipe["raise"] : nullptr;
    const auto raised = [&](size_t index) {
        if (lift == nullptr) return false;
        const auto x = static_cast<std::int64_t>(index % static_cast<size_t>(out.width));
        const auto y = static_cast<std::int64_t>(index / static_cast<size_t>(out.width));
        const auto x0 = (*lift)["x0"].get<std::int64_t>();
        const auto y0 = (*lift)["y0"].get<std::int64_t>();
        return x0 <= x && x < x0 + (*lift)["w"].get<std::int64_t>() && y0 <= y &&
               y < y0 + (*lift)["h"].get<std::int64_t>();
    };
    const double by = lift != nullptr ? float_of((*lift)["by"]) : 0.0;
    out.bands.assign(recipe["bands"].get<size_t>(), std::vector<double>(area));
    for (std::vector<double>& band : out.bands) {
        for (size_t index = 0; index < area; ++index) {
            double& value = band[index];
            value = offset +
                    scale * (static_cast<double>(generator.next() >> 11) *
                             0x1p-53);
            if (raised(index)) value += by;
            if (dtype == "int32") {
                value = std::floor(value);
            } else if (dtype == "float32") {
                value = static_cast<double>(static_cast<float>(value));
            }
            const std::uint64_t r = generator.next() % 1000;
            if (r < nan) {
                value = std::numeric_limits<double>::quiet_NaN();
            } else if (r < nan + sentinel) {
                value = *nodata;
            } else if (r < nan + sentinel + infinite) {
                value = r % 2 == 0 ? std::numeric_limits<double>::infinity()
                                   : -std::numeric_limits<double>::infinity();
            }
        }
    }
    return out;
}

bool same_numbers(const std::vector<double>& a, const std::vector<double>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!same_number(a[i], b[i])) return false;
    }
    return true;
}

std::string text_of(const std::vector<double>& values) {
    std::string out;
    char text[40];
    for (const double value : values) {
        std::snprintf(text, sizeof text, "%.17g ", value);
        out += text;
    }
    return out;
}

}  // namespace

TEST_CASE("Windows are run-length encoded and decoded as the Python app does",
          "[masks]") {
    int encoded = 0;
    for (const Json& one : section("encode")) {
        CAPTURE(one["name"].get<std::string>());
        CHECK(encode_rle(bitmap_of(one["mask"])) ==
              one["runs"].get<std::vector<std::int64_t>>());
        ++encoded;
    }
    CHECK(encoded >= 120);
    int decoded = 0;
    int refused = 0;
    for (const Json& one : section("decode")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const auto mine =
            decode_rle(one["runs"].get<std::vector<std::int64_t>>(),
                       one["width"].get<std::int64_t>(),
                       one["height"].get<std::int64_t>());
        CHECK(mine == optional_bitmap(one["expected"]));
        ++(mine ? decoded : refused);
    }
    CHECK(decoded >= 140);
    CHECK(refused >= 8);
}

TEST_CASE("Mask entries are written as the Python app writes them",
          "[masks]") {
    for (const Json& one : section("mask_entry")) {
        CAPTURE(one["name"].get<std::string>());
        const Json mine = mask_entry(one["label"].get<std::string>(),
                                     one["x0"].get<std::int64_t>(),
                                     one["y0"].get<std::int64_t>(),
                                     bitmap_of(one["mask"]));
        CHECK(dump_as_python(mine) == dump_as_python(one["expected"]));
    }
    int written = 0;
    for (const Json& one : section("full_image_entry")) {
        CAPTURE(one["name"].get<std::string>());
        const Json mine = full_image_entry(
            one["label"].get<std::string>(), one["x0"].get<std::int64_t>(),
            one["y0"].get<std::int64_t>(), bitmap_of(one["mask"]),
            one["image_width"].get<int>(), one["image_height"].get<int>());
        CHECK(dump_as_python(mine) == dump_as_python(one["expected"]));
        ++written;
    }
    CHECK(written >= 80);
}

TEST_CASE("A stored mask is prepared as the Python app prepares it",
          "[masks]") {
    int prepared = 0;
    int refused = 0;
    for (const Json& one : section("prepare")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const auto mine = prepare_entry(one["entry"]);
        const Json& expected = one["expected"];
        if (expected.is_null()) {
            CHECK_FALSE(mine);
            ++refused;
            continue;
        }
        REQUIRE(mine);
        CHECK(mine->x0 == expected["x0"].get<std::int64_t>());
        CHECK(mine->y0 == expected["y0"].get<std::int64_t>());
        CHECK(mine->width == expected["width"].get<std::int64_t>());
        CHECK(mine->height == expected["height"].get<std::int64_t>());
        CHECK(mine->runs == expected["runs"].get<std::vector<std::int64_t>>());
        if (expected["box"].is_null()) {
            CHECK_FALSE(mine->box);
        } else {
            REQUIRE(mine->box);
            const auto box = expected["box"].get<std::vector<std::int64_t>>();
            CHECK(mine->box->row0 == box[0]);
            CHECK(mine->box->row1 == box[1]);
            CHECK(mine->box->col0 == box[2]);
            CHECK(mine->box->col1 == box[3]);
        }
        ++prepared;
    }
    CHECK(prepared >= 170);
    CHECK(refused >= 12);
}

TEST_CASE("A stored mask is read whole as the Python app reads it",
          "[masks]") {
    int read = 0;
    int refused = 0;
    for (const Json& one : section("entry_array")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const auto mine = entry_array(one["entry"]);
        CHECK(mine == optional_bitmap(one["expected"]));
        ++(mine ? read : refused);
    }
    CHECK(read >= 60);
    CHECK(refused >= 20);
}

TEST_CASE("A stored mask is cut to a window as the Python app cuts it",
          "[masks]") {
    int cut = 0;
    int refused = 0;
    int prepared = 0;
    for (const Json& one : section("entry_in_window")) {
        CAPTURE(one["name"].get<std::string>(), one["prepared"],
                one["error"]);
        const auto x0 = one["x0"].get<std::int64_t>();
        const auto y0 = one["y0"].get<std::int64_t>();
        const int width = one["width"].get<int>();
        const int height = one["height"].get<int>();
        std::optional<Bitmap> mine;
        if (one["prepared"].get<bool>()) {
            const auto entry = prepare_entry(one["entry"]);
            REQUIRE(entry);
            mine = entry_in_window(*entry, x0, y0, width, height);
            ++prepared;
        } else {
            mine = entry_in_window(one["entry"], x0, y0, width, height);
        }
        CHECK(mine == optional_bitmap(one["expected"]));
        ++(mine ? cut : refused);
    }
    CHECK(cut >= 650);
    CHECK(refused >= 30);
    CHECK(prepared >= 330);
}

TEST_CASE("An edited window is merged into the stored mask as the Python "
          "app merges it",
          "[masks]") {
    int merged = 0;
    int legacy = 0;
    int refused = 0;
    for (const Json& one : section("merged")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const std::string label = one["label"].get<std::string>();
        const auto x0 = one["x0"].get<std::int64_t>();
        const auto y0 = one["y0"].get<std::int64_t>();
        const Bitmap layer = bitmap_of(one["layer"]);
        const Json* previous =
            one["previous"].is_null() ? nullptr : &one["previous"];
        std::optional<Json> mine;
        if (one["image_size"].is_null()) {
            mine = merged_entry(label, x0, y0, layer, previous);
            ++legacy;
        } else {
            mine = merged_entry(label, x0, y0, layer, previous,
                                one["image_size"][0].get<int>(),
                                one["image_size"][1].get<int>());
        }
        if (one["expected"].is_null()) {
            CHECK_FALSE(mine);
            ++refused;
            continue;
        }
        REQUIRE(mine);
        CHECK(dump_as_python(*mine) == dump_as_python(one["expected"]));
        ++merged;
    }
    CHECK(merged >= 180);
    CHECK(legacy >= 25);
    CHECK(refused >= 6);
}

TEST_CASE("Flooding goes where the Python app's flood goes", "[masks]") {
    int diagonal = 0;
    for (const Json& one : section("flood")) {
        CAPTURE(one["name"].get<std::string>(), one["diagonal"]);
        const bool corners = one["diagonal"].get<bool>();
        CHECK(flood(bitmap_of(one["seed"]), bitmap_of(one["ground"]),
                    corners) == bitmap_of(one["expected"]));
        diagonal += corners ? 1 : 0;
    }
    CHECK(diagonal >= 120);
}

TEST_CASE("The Wand takes what the Python app's Wand takes", "[masks]") {
    int found = 0;
    int off = 0;
    for (const Json& one : section("pixel_difference")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const auto mine =
            pixel_difference(picture(one["image"].get<std::string>()),
                             one["x"].get<int>(), one["y"].get<int>());
        if (one["expected"].is_null()) {
            CHECK_FALSE(mine);
            ++off;
            continue;
        }
        REQUIRE(mine);
        CHECK(hex_of(mine->values) == one["expected"].get<std::string>());
        ++found;
    }
    CHECK(found >= 70);
    CHECK(off >= 7);            // a negative x or y among them
    int taken = 0;
    for (const Json& one : section("similar_region")) {
        CAPTURE(one["name"].get<std::string>());
        const DisplayPixels pixels =
            picture(one["image"].get<std::string>());
        const std::optional<Bitmap> barrier = optional_bitmap(one["barrier"]);
        std::optional<ByteImage> difference;
        if (!one["difference_from"].is_null()) {
            difference = pixel_difference(pixels,
                                          one["difference_from"][0].get<int>(),
                                          one["difference_from"][1].get<int>());
            REQUIRE(difference);
        }
        const Bitmap mine = similar_region(
            pixels, one["x"].get<int>(), one["y"].get<int>(),
            one["tolerance"].get<int>(), barrier ? &*barrier : nullptr,
            difference ? &*difference : nullptr);
        const Bitmap expected = bitmap_of(one["expected"]);
        CHECK(mine == expected);
        if (std::count(expected.bits.begin(), expected.bits.end(), 1) > 1) {
            ++taken;
        }
    }
    CHECK(taken >= 150);
}

TEST_CASE("Grow and Shrink change a mask as the Python app's do",
          "[masks]") {
    for (const Json& one : section("grow")) {
        CAPTURE(one["name"].get<std::string>());
        const std::optional<Bitmap> barrier = optional_bitmap(one["barrier"]);
        CHECK(grow(bitmap_of(one["mask"]), barrier ? &*barrier : nullptr) ==
              bitmap_of(one["expected"]));
    }
    for (const Json& one : section("shrink")) {
        CAPTURE(one["name"].get<std::string>());
        CHECK(shrink(bitmap_of(one["mask"])) == bitmap_of(one["expected"]));
    }
}

TEST_CASE("A mask's pieces are numbered as the Python app numbers them",
          "[masks]") {
    for (const Json& one : section("pieces")) {
        CAPTURE(one["name"].get<std::string>());
        const Pieces mine = pieces(bitmap_of(one["mask"]));
        std::vector<std::int32_t> expected;
        const Json& runs = one["labels"];
        for (size_t i = 0; i + 1 < runs.size(); i += 2) {
            expected.insert(expected.end(), runs[i + 1].get<size_t>(),
                            runs[i].get<std::int32_t>());
        }
        CHECK(mine.labels == expected);
        CHECK(mine.count == one["count"].get<int>());
    }
    int cleaned = 0;
    for (const Json& one : section("remove_specks")) {
        CAPTURE(one["name"].get<std::string>(), one["smaller_than"]);
        const Tidied mine = remove_specks(
            bitmap_of(one["mask"]), one["smaller_than"].get<std::int64_t>());
        CHECK(mine.mask == bitmap_of(one["expected"]));
        CHECK(mine.changed == one["removed"].get<std::int64_t>());
        cleaned += mine.changed > 0 ? 1 : 0;
    }
    CHECK(cleaned >= 40);
}

TEST_CASE("Fill Enclosed fills what the Python app fills", "[masks]") {
    int filled = 0;
    int empty = 0;
    for (const Json& one : section("fill_enclosed")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const std::optional<Bitmap> barrier = optional_bitmap(one["barrier"]);
        const Bitmap mask = bitmap_of(one["mask"]);
        // Python raises for nothing since 3.0.0: a window of no rows or no
        // columns comes back as it was.
        REQUIRE_FALSE(one["expected"].is_null());
        const Tidied mine = fill_enclosed(mask, barrier ? &*barrier : nullptr);
        CHECK(mine.mask == bitmap_of(one["expected"]));
        CHECK(mine.changed == one["added"].get<std::int64_t>());
        filled += mine.changed > 0 ? 1 : 0;
        empty += mask.bits.empty() ? 1 : 0;
    }
    CHECK(filled >= 60);
    CHECK(empty >= 14);
}

TEST_CASE("A polygon covers the pixels the Python app's covers", "[masks]") {
    int drawn = 0;
    int not_finite = 0;
    int negative = 0;
    for (const Json& one : section("polygon")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        std::vector<PolygonPoint> points;
        bool finite = true;
        for (const Json& point : one["points"]) {
            points.push_back({float_of(point[0]), float_of(point[1])});
            finite = finite && std::isfinite(points.back().x) &&
                     std::isfinite(points.back().y);
        }
        const int width = one["width"].get<int>();
        const int height = one["height"].get<int>();
        // Python raises for nothing since 3.0.0: a negative size is a
        // window of none, and corners that are not finite fill nothing.
        REQUIRE_FALSE(one["expected"].is_null());
        const Bitmap mine = polygon_mask(points, width, height);
        const Bitmap expected = bitmap_of(one["expected"]);
        CHECK(mine == expected);
        const bool any =
            std::count(expected.bits.begin(), expected.bits.end(), 1) > 0;
        drawn += any ? 1 : 0;
        not_finite += finite ? 0 : 1;
        negative += width < 0 || height < 0 ? 1 : 0;
        if (!finite) CHECK_FALSE(any);
    }
    CHECK(drawn >= 120);
    CHECK(not_finite >= 7);
    CHECK(negative >= 3);
}

TEST_CASE("Mask statistics are the Python app's to the bit", "[masks]") {
    // Every number exactly: the strips' counts, sums and spreads, and every
    // statistic, on Python's totals and on this program's own. (Until 3.0.0
    // Python took a sum of squares with np.dot, whose order the BLAS kernel
    // picks, and that alone was compared to a tolerance.)
    int compared = 0;
    int refused = 0;
    size_t strips = 0;
    for (const Json& one : section("statistics")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const RawWindow pixels = raw_window(one["recipe"]);
        const Bitmap mask = bitmap_of(one["mask"]);
        const std::optional<double> nodata =
            one["nodata"].is_null()
                ? std::nullopt
                : std::optional<double>(float_of(one["nodata"]));

        const WindowTotals mine = window_totals(pixels, nodata);
        CHECK(mine.rows == pixels.height);
        CHECK(mine.strips == (pixels.width + kStatisticsStrip - 1) /
                                 kStatisticsStrip);
        const Json& totals = one["totals"];
        REQUIRE(mine.bands.size() == totals.size());
        WindowTotals python;
        python.rows = pixels.height;
        python.strips = mine.strips;
        for (size_t band = 0; band < totals.size(); ++band) {
            WindowTotals::Band strip;
            strip.count = totals[band]["count"].get<std::vector<std::int64_t>>();
            strip.total = floats_of(totals[band]["total"]);
            strip.spread = floats_of(totals[band]["spread"]);
            CHECK(mine.bands[band].count == strip.count);
            CHECK(same_numbers(mine.bands[band].total, strip.total));
            CHECK(same_numbers(mine.bands[band].spread, strip.spread));
            strips += strip.count.size();
            python.bands.push_back(std::move(strip));
        }

        const Json& expected = one["expected"];
        const auto given = mask_statistics(pixels, mask, nodata, &python);
        const auto own = mask_statistics(pixels, mask, nodata);
        if (expected.is_null()) {
            CHECK_FALSE(given);
            CHECK_FALSE(own);
            ++refused;
            continue;
        }
        REQUIRE(given);
        REQUIRE(own);
        for (const auto* result : {&*given, &*own}) {
            CHECK(result->pixels_object ==
                  expected["pixels_object"].get<std::int64_t>());
            CHECK(result->pixels_background ==
                  expected["pixels_background"].get<std::int64_t>());
            CHECK(same_numbers(result->object_mean,
                               floats_of(expected["object_mean"])));
            CHECK(same_numbers(result->object_std,
                               floats_of(expected["object_std"])));
            CHECK(same_numbers(result->background_mean,
                               floats_of(expected["background_mean"])));
            const std::vector<double> spread =
                floats_of(expected["background_std"]);
            INFO("got " << text_of(result->background_std));
            INFO("expected " << text_of(spread));
            CHECK(same_numbers(result->background_std, spread));
        }
        ++compared;
    }
    CHECK(compared >= 150);
    CHECK(refused >= 25);
    CHECK(strips >= 19000);
}

TEST_CASE("A background of one value has no spread, however bright the "
          "object",
          "[masks]") {
    // The fault 3.0.0 mends: the background was the window less the object,
    // and where it was flat and far from the window's mean the two
    // cancelled to rounding noise (7.8e-05 in the Python app).
    RawWindow raw{150, 90, {std::vector<double>(150 * 90, 7.25)}};
    Bitmap mask(150, 90);
    for (int y = 10; y < 70; ++y) {
        for (int x = 20; x < 120; ++x) {
            raw.bands[0][static_cast<size_t>(y) * 150 + x] = 905.47 + x % 3;
            mask.set(x, y, true);
        }
    }
    const auto stats = mask_statistics(raw, mask);
    REQUIRE(stats);
    CHECK(stats->background_mean[0] == 7.25);
    CHECK(stats->background_std[0] == 0.0);
    CHECK(stats->object_std[0] > 0.8);
}

TEST_CASE("Masks: what the C++ refuses that Python would not, and the "
          "caller's mistakes",
          "[masks]") {
    // A window past what an int holds: no image is that large, and the
    // readers in core/mask_shift.h refuse it too. Python reads it.
    Json entry = mask_entry("m", 0, 0, Bitmap(3, 2));
    entry["x0"] = std::int64_t{1} << 31;
    CHECK_FALSE(prepare_entry(entry));
    CHECK_FALSE(entry_in_window(entry, 0, 0, 4, 4));
    entry["x0"] = (std::int64_t{1} << 31) - 1;
    CHECK(prepare_entry(entry));

    // Arrays that do not fit each other.
    const Bitmap mask(4, 3);
    const Bitmap other(3, 4);
    CHECK_THROWS_AS(flood(mask, other), std::invalid_argument);
    CHECK_THROWS_AS(grow(mask, &other), std::invalid_argument);
    CHECK_THROWS_AS(fill_enclosed(mask, &other), std::invalid_argument);
    const std::vector<std::uint8_t> bytes(12, 7);
    DisplayPixels pixels{4, 3, 1, bytes.data()};
    CHECK_THROWS_AS(similar_region(pixels, 1, 1, 5, &other),
                    std::invalid_argument);
    pixels.channels = 0;
    CHECK_THROWS_AS(pixel_difference(pixels, 0, 0), std::invalid_argument);
    RawWindow raw{4, 3, {std::vector<double>(12, 1.0)}};
    CHECK_THROWS_AS(mask_statistics(raw, other), std::invalid_argument);
    // Totals of another window (Python raises for another count of bands
    // since 3.0.0, and fails on another size).
    Bitmap corner(4, 3);
    corner.set(0, 0, true);
    raw.bands[0][1] = 2.0;
    REQUIRE(mask_statistics(raw, corner));
    const WindowTotals wider =
        window_totals(RawWindow{70, 3, {std::vector<double>(210, 1.0)}});
    CHECK_THROWS_AS(mask_statistics(raw, corner, std::nullopt, &wider),
                    std::invalid_argument);
    const WindowTotals two_bands = window_totals(
        RawWindow{4, 3, {std::vector<double>(12, 1.0), std::vector<double>(12, 1.0)}});
    CHECK_THROWS_AS(mask_statistics(raw, corner, std::nullopt, &two_bands),
                    std::invalid_argument);
    raw.bands.push_back(std::vector<double>(11, 1.0));
    CHECK_THROWS_AS(window_totals(raw), std::invalid_argument);
}

TEST_CASE("Windows round-trip through their runs, and a stored mask of "
          "billions of pixels is read by its runs",
          "[masks]") {
    // Every window of the encode cases decodes back to itself.
    for (const Json& one : section("encode")) {
        const Bitmap mask = bitmap_of(one["mask"]);
        CHECK(decode_rle(encode_rle(mask), mask.width, mask.height) == mask);
    }
    // 100000 by 100000 pixels with a 3 by 3 square near the far corner:
    // ten billion bytes as an array, a few runs here.
    Bitmap square(3, 3);
    std::fill(square.bits.begin(), square.bits.end(), std::uint8_t{1});
    const Json stored =
        full_image_entry("m", 99990, 99995, square, 100000, 100000);
    const auto prepared = prepare_entry(stored);
    REQUIRE(prepared);
    REQUIRE(prepared->box);
    CHECK(*prepared->box == PreparedEntry::Box{99995, 99998, 99990, 99993});
    const auto window = entry_in_window(*prepared, 99989, 99994, 5, 5);
    REQUIRE(window);
    CHECK(std::count(window->bits.begin(), window->bits.end(), 1) == 9);
    CHECK(window->at(1, 1));
    CHECK_FALSE(window->at(0, 0));
    Bitmap erased(2, 1);
    const auto merged = merged_entry("m", 99991, 99996, erased, &stored,
                                     100000, 100000);
    REQUIRE(merged);
    const auto after = entry_in_window(*merged, 99989, 99994, 5, 5);
    REQUIRE(after);
    CHECK(std::count(after->bits.begin(), after->bits.end(), 1) == 7);
}
