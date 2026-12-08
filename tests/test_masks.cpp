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
    out.bands.assign(recipe["bands"].get<size_t>(), std::vector<double>(area));
    for (std::vector<double>& band : out.bands) {
        for (double& value : band) {
            value = offset +
                    scale * (static_cast<double>(generator.next() >> 11) *
                             0x1p-53);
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
    for (const Json& one : section("pixel_difference")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const auto mine =
            pixel_difference(picture(one["image"].get<std::string>()),
                             one["x"].get<int>(), one["y"].get<int>());
        if (one["expected"].is_null()) {
            CHECK_FALSE(mine);
            continue;
        }
        REQUIRE(mine);
        CHECK(hex_of(mine->values) == one["expected"].get<std::string>());
        ++found;
    }
    CHECK(found >= 70);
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
    int refused = 0;
    for (const Json& one : section("fill_enclosed")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const std::optional<Bitmap> barrier = optional_bitmap(one["barrier"]);
        const auto mine = fill_enclosed(bitmap_of(one["mask"]),
                                        barrier ? &*barrier : nullptr);
        if (one["expected"].is_null()) {
            CHECK_FALSE(mine);
            ++refused;
            continue;
        }
        REQUIRE(mine);
        CHECK(mine->mask == bitmap_of(one["expected"]));
        CHECK(mine->changed == one["added"].get<std::int64_t>());
        filled += mine->changed > 0 ? 1 : 0;
    }
    CHECK(filled >= 60);
    CHECK(refused >= 14);
}

TEST_CASE("A polygon covers the pixels the Python app's covers", "[masks]") {
    int drawn = 0;
    int refused = 0;
    for (const Json& one : section("polygon")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        std::vector<PolygonPoint> points;
        for (const Json& point : one["points"]) {
            points.push_back({float_of(point[0]), float_of(point[1])});
        }
        const auto mine = polygon_mask(points, one["width"].get<int>(),
                                       one["height"].get<int>());
        CHECK(mine == optional_bitmap(one["expected"]));
        ++(mine ? drawn : refused);
    }
    CHECK(drawn >= 130);
    CHECK(refused >= 7);
}

TEST_CASE("Mask statistics are the Python app's to the bit", "[masks]") {
    // window_totals' sum of squares is np.dot in Python: the BLAS kernel
    // of the machine picks the order of its adds, so no other program can
    // promise its bits. Here it is summed pairwise; the two agree to a few
    // units in the last place. Everything else - the means, the sums, the
    // counts, every statistic given Python's totals - is compared exactly.
    constexpr double kSquaresTolerance = 1e-13;     // relative
    int compared = 0;
    int refused = 0;
    double worst_squares = 0.0;
    double worst_spread = 0.0;
    for (const Json& one : section("statistics")) {
        CAPTURE(one["name"].get<std::string>(), one["error"]);
        const RawWindow pixels = raw_window(one["recipe"]);
        const Bitmap mask = bitmap_of(one["mask"]);
        const std::optional<double> nodata =
            one["nodata"].is_null()
                ? std::nullopt
                : std::optional<double>(float_of(one["nodata"]));

        const Json& totals = one["totals"];
        WindowTotals python;
        python.shift = floats_of(totals["shift"]);
        python.count = totals["count"].get<std::vector<std::int64_t>>();
        python.total = floats_of(totals["total"]);
        python.squares = floats_of(totals["squares"]);

        const WindowTotals mine = window_totals(pixels, nodata);
        CHECK(same_numbers(mine.shift, python.shift));
        CHECK(mine.count == python.count);
        CHECK(same_numbers(mine.total, python.total));
        REQUIRE(mine.squares.size() == python.squares.size());
        for (size_t band = 0; band < mine.squares.size(); ++band) {
            const double expected = python.squares[band];
            const double apart = std::abs(mine.squares[band] - expected);
            if (std::isfinite(expected) && expected != 0.0) {
                worst_squares = std::max(worst_squares, apart / expected);
                CHECK(apart <= kSquaresTolerance * expected);
            } else {
                CHECK(same_number(mine.squares[band], expected));
            }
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
        }
        const std::vector<double> spread =
            floats_of(expected["background_std"]);
        INFO("given Python's totals: " << text_of(given->background_std));
        INFO("expected: " << text_of(spread));
        CHECK(same_numbers(given->background_std, spread));
        // On this program's own totals the background's spread carries
        // the sum of squares' last digits. Its square is the background's
        // second moment less its mean squared, so the two programs' squares
        // differ by no more than that tolerance of the second moment. (Where
        // the background is nearly constant and far from the window's mean
        // the subtraction cancels to rounding noise: Python can say 7.8e-05
        // where this says 0, both nothing.)
        REQUIRE(own->background_std.size() == spread.size());
        for (size_t band = 0; band < spread.size(); ++band) {
            const double a = own->background_std[band];
            const double b = spread[band];
            if (!std::isfinite(b)) {
                CHECK(same_number(a, b));
                continue;
            }
            // The valid background pixels: the window's less the
            // object's.
            std::int64_t object_valid = 0;
            for (size_t at = 0; at < mask.bits.size(); ++at) {
                const double value = pixels.bands[band][at];
                if (mask.bits[at] != 0 && std::isfinite(value) &&
                    !(nodata && value == *nodata)) {
                    ++object_valid;
                }
            }
            const double second =
                python.squares[band] /
                static_cast<double>(python.count[band] - object_valid);
            const double apart = std::abs(a * a - b * b);
            if (second > 0.0) {
                worst_spread = std::max(worst_spread, apart / second);
            }
            CHECK(apart <= kSquaresTolerance * second);
        }
        ++compared;
    }
    INFO("worst difference from Python: window squares "
         << worst_squares << " of the value, background spread squared "
         << worst_spread << " of the second moment");
    CHECK(worst_squares <= kSquaresTolerance);
    CHECK(worst_spread <= kSquaresTolerance);
    CHECK(compared >= 130);
    CHECK(refused >= 10);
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
