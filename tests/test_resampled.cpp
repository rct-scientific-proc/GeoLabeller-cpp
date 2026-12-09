// The square of ground and the resampled image against the Python app's
// app/detection/snippet.py and Pillow 13.0.0
// (tests/oracle/make_resampled_fixtures.py). Every picture must be the
// Python app's byte for byte: its shape, its SHA-256, and its bytes where
// the fixture keeps them.
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/display_settings.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/sha256.h"
#include "core/snippet_spec.h"
#include "json_compare.h"
#include "raster/chip_store.h"
#include "raster/pillow_resample.h"
#include "raster/resampled.h"
#include "raster_fixture.h"
#include "scratch.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using raster::ResampleBox;
using raster::ResampleFilter;
using raster::Resampled;
using raster::RgbImage;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/resampled";

const Json& cases() {
    static const Json loaded = read_json(kFixtures + "/cases.json");
    return loaded;
}

// The bytes of the small pictures, one after another.
const std::string& expected_bytes() {
    static const std::string bytes = [] {
        std::ifstream in(from_utf8(kFixtures + "/expected.bin"),
                         std::ios::binary);
        std::ostringstream buffer;
        buffer << in.rdbuf();
        return buffer.str();
    }();
    return bytes;
}

const std::string& folder() {
    static const std::string made = [] {
        const std::string src = work_folder("resampled/src");
        for (const Json& image : cases()["images"]) {
            write_image(image["recipe"], src);
        }
        return src;
    }();
    return made;
}

std::string path_of(const std::string& name) { return folder() + "/" + name; }

// The oracle's picture_of: pictures by formula.
RgbImage picture_of(const Json& spec) {
    RgbImage out;
    out.width = spec["width"].get<int>();
    out.height = spec["height"].get<int>();
    out.rgb.resize(static_cast<size_t>(out.width) * out.height * 3);
    const std::string kind = spec["kind"].get<std::string>();
    for (int y = 0; y < out.height; ++y) {
        for (int x = 0; x < out.width; ++x) {
            for (int c = 0; c < 3; ++c) {
                int v = 0;
                if (kind == "formula") {
                    v = (x * 31 + y * 17 + c * 59 + (x * y) % 23 + (x ^ y) +
                         spec["salt"].get<int>() * 7) %
                        256;
                } else {
                    const int cell = spec["cell"].get<int>();
                    v = ((x / cell) + (y / cell) + c) % 2 ? 255 : 0;
                }
                out.rgb[(static_cast<size_t>(y) * out.width + x) * 3 + c] =
                    static_cast<std::uint8_t>(v);
            }
        }
    }
    return out;
}

std::string digest_of(const RgbImage& picture) {
    return sha256_hex(std::string_view(
        reinterpret_cast<const char*>(picture.rgb.data()),
        picture.rgb.size()));
}

// What is wrong with a picture, "" when it is Python's byte for byte.
std::string wrong_with(const RgbImage& picture, const Json& expected) {
    const int height = expected["shape"][0].get<int>();
    const int width = expected["shape"][1].get<int>();
    if (picture.width != width || picture.height != height) {
        return "is " + std::to_string(picture.width) + " x " +
               std::to_string(picture.height) + ", not " +
               std::to_string(width) + " x " + std::to_string(height);
    }
    if (picture.rgb.size() != static_cast<size_t>(width) * height * 3) {
        return "holds the wrong number of bytes";
    }
    if (expected.contains("offset")) {
        const std::string& all = expected_bytes();
        const size_t offset = expected["offset"].get<size_t>();
        const size_t length = expected["length"].get<size_t>();
        if (length != picture.rgb.size() || offset + length > all.size()) {
            return "the fixture's bytes do not fit";
        }
        for (size_t i = 0; i < length; ++i) {
            const auto theirs = static_cast<std::uint8_t>(all[offset + i]);
            if (picture.rgb[i] != theirs) {
                const size_t pixel = i / 3;
                return "first differs at row " +
                       std::to_string(pixel / static_cast<size_t>(width)) +
                       ", column " +
                       std::to_string(pixel % static_cast<size_t>(width)) +
                       ", channel " + std::to_string(i % 3) + ": " +
                       std::to_string(picture.rgb[i]) + ", not " +
                       std::to_string(theirs);
            }
        }
    }
    if (width > 0 && height > 0) {
        const std::pair<int, int> spots[] = {{0, 0},
                                             {height / 2, width / 2},
                                             {height - 1, width - 1},
                                             {height / 3, (2 * width) / 3}};
        for (size_t i = 0; i < 4; ++i) {
            const std::uint8_t* pixel =
                picture.at(spots[i].second, spots[i].first);
            const Json mine = {pixel[0], pixel[1], pixel[2]};
            if (mine != expected["samples"][i]) {
                return "pixel at row " + std::to_string(spots[i].first) +
                       ", column " + std::to_string(spots[i].second) +
                       " is " + mine.dump() + ", not " +
                       expected["samples"][i].dump();
            }
        }
    }
    if (digest_of(picture) != expected["sha256"].get<std::string>()) {
        return "pixels differ";
    }
    return "";
}

ResampleFilter filter_of(const Json& name) {
    return name.get<std::string>() == "box" ? ResampleFilter::Box
                                            : ResampleFilter::Bicubic;
}

std::optional<ResampleBox> box_of(const Json& box) {
    if (box.is_null()) return std::nullopt;
    return ResampleBox{box[0].get<double>(), box[1].get<double>(),
                       box[2].get<double>(), box[3].get<double>()};
}

PerAxis scale_of_json(const Json& scale) {
    return {scale[0].get<double>(), scale[1].get<double>()};
}

std::string title_of(const Json& entry) {
    return entry["image"].get<std::string>() + " at " +
           entry["scale"].dump() + ", " + entry["settings"].dump();
}

}  // namespace

TEST_CASE("Pillow's resize of an RGB picture is Pillow's, byte for byte",
          "[resampled][pillow]") {
    CHECK(cases()["pillow_version"] == "13.0.0");
    int pictures = 0;
    int errors = 0;
    for (const Json& entry : cases()["pillow"]) {
        Json shown = entry;
        for (const char* key : {"sha256", "samples", "offset", "length"}) {
            shown.erase(key);
        }
        INFO(shown.dump());
        const RgbImage picture = picture_of(entry["picture"]);
        const int width = entry["size"][0].get<int>();
        const int height = entry["size"][1].get<int>();
        if (entry.contains("error")) {
            std::string said;
            try {
                raster::pillow_resize(picture, width, height,
                                      filter_of(entry["filter"]),
                                      box_of(entry["box"]));
            } catch (const std::invalid_argument& error) {
                said = error.what();
            }
            CHECK(said == entry["error"].get<std::string>());
            ++errors;
            continue;
        }
        const RgbImage out =
            raster::pillow_resize(picture, width, height,
                                  filter_of(entry["filter"]),
                                  box_of(entry["box"]));
        CHECK(wrong_with(out, entry) == "");
        ++pictures;
    }
    CHECK(pictures == 50);
    CHECK(errors == 6);
}

TEST_CASE("resize_box is Pillow's BOX filter to a square",
          "[resampled][pillow]") {
    const RgbImage picture = picture_of(
        Json{{"kind", "formula"}, {"width", 50}, {"height", 40}, {"salt", 1}});
    CHECK(raster::resize_box(picture, 64) ==
          raster::pillow_resize(picture, 64, 64, ResampleFilter::Box));
    CHECK(raster::resize_box(picture, 17) ==
          raster::pillow_resize(picture, 17, 17, ResampleFilter::Box));
}

TEST_CASE("The resampled test images are the ones the oracle wrote",
          "[resampled][images]") {
    for (const Json& image : cases()["images"]) {
        const std::string name = image["recipe"]["name"].get<std::string>();
        INFO(name);
        CHECK(differences(describe(path_of(name)), image["describe"]) == "");
    }
}

TEST_CASE("A snippet's size is checked as the Python app checks it",
          "[resampled][spec]") {
    CHECK(raster::kResampleMargin == cases()["margin"].get<int>());
    for (const Json& entry : cases()["specs"]) {
        INFO(entry.dump());
        const double metres = entry["metres"].is_null()
                                  ? std::numeric_limits<double>::quiet_NaN()
                                  : entry["metres"].get<double>();
        std::string said;
        try {
            const SnippetSpec spec(metres, entry["pixels"].get<int>());
            CHECK(spec.pixels == entry["pixels"].get<int>());
        } catch (const std::invalid_argument& error) {
            said = error.what();
        }
        if (entry["error"].is_null()) {
            CHECK(said.empty());
        } else {
            CHECK(said == entry["error"].get<std::string>());
        }
    }
}

TEST_CASE("Metres a pixel and the scale are the Python app's",
          "[resampled][metres]") {
    int placed = 0;
    for (const Json& entry : cases()["metres"]) {
        const ImageEntry image = image_from_json(entry["image"]);
        INFO(image.name);
        const auto per_pixel = metres_per_pixel(image);
        if (entry["metres_per_pixel"].is_null()) {
            CHECK_FALSE(per_pixel.has_value());
        } else {
            REQUIRE(per_pixel.has_value());
            CHECK(per_pixel->x == entry["metres_per_pixel"][0].get<double>());
            CHECK(per_pixel->y == entry["metres_per_pixel"][1].get<double>());
            ++placed;
        }
        for (const Json& s : entry["scales"]) {
            INFO(s.dump());
            const auto scale = scale_of(
                image, SnippetSpec(s["metres"].get<double>(),
                                   s["pixels"].get<int>()));
            if (s["scale"].is_null()) {
                CHECK_FALSE(scale.has_value());
            } else {
                REQUIRE(scale.has_value());
                CHECK(scale->x == s["scale"][0].get<double>());
                CHECK(scale->y == s["scale"][1].get<double>());
            }
        }
    }
    CHECK(placed == 11);
}

TEST_CASE("The resampled size rounds as Python rounds",
          "[resampled][sizes]") {
    for (const Json& entry : cases()["sizes"]) {
        INFO(entry.dump());
        const ResampledSize size =
            resampled_size(entry["width"].get<int>(), entry["height"].get<int>(),
                           scale_of_json(entry["scale"]));
        CHECK(size.width == entry["size"][0].get<int>());
        CHECK(size.height == entry["size"][1].get<int>());
    }
    // Python's round() of a NaN and of an infinity.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK_THROWS_AS(resampled_size(10, 10, {nan, 1.0}), std::invalid_argument);
    CHECK_THROWS_AS(resampled_size(10, 10, {1.0, inf}), std::overflow_error);
}

TEST_CASE("A resampled image reads as the Python app reads it",
          "[resampled][read]") {
    int reads = 0;
    for (const Json& entry : cases()["resampled"]) {
        INFO(title_of(entry));
        Resampled r(path_of(entry["image"].get<std::string>()),
                    scale_of_json(entry["scale"]),
                    DisplaySettings::from_json(entry["settings"]));
        CHECK(r.width() == entry["width"].get<int>());
        CHECK(r.height() == entry["height"].get<int>());
        REQUIRE(r.out_width() == entry["out_width"].get<int>());
        REQUIRE(r.out_height() == entry["out_height"].get<int>());
        CHECK(r.fx() == entry["fx"].get<double>());
        CHECK(r.fy() == entry["fy"].get<double>());
        for (const Json& read : entry["reads"]) {
            const Json& rect = read["rect"];
            INFO("read " << rect.dump());
            const RgbImage picture =
                r.read(rect[0].get<int>(), rect[1].get<int>(),
                       rect[2].get<int>(), rect[3].get<int>());
            CHECK(wrong_with(picture, read) == "");
            ++reads;
        }
    }
    CHECK(reads == 612);
}

TEST_CASE("Chips of a resampled image are the Python app's",
          "[resampled][chips]") {
    int chips = 0;
    for (const Json& entry : cases()["resampled"]) {
        INFO(title_of(entry));
        Resampled r(path_of(entry["image"].get<std::string>()),
                    scale_of_json(entry["scale"]),
                    DisplaySettings::from_json(entry["settings"]));
        const Json& places = entry["places"];
        const auto xs = places["xs"].get<std::vector<double>>();
        const auto ys = places["ys"].get<std::vector<double>>();
        for (size_t i = 0; i < xs.size(); ++i) {
            const PerAxis at = r.to_resampled(xs[i], ys[i]);
            CHECK(at.x == places["rx"][i].get<double>());
            CHECK(at.y == places["ry"][i].get<double>());
        }
        for (const Json& sized : entry["chips"]) {
            const int size = sized["size"].get<int>();
            const std::vector<RgbImage> got = r.chips(xs, ys, size);
            REQUIRE(got.size() == sized["chips"].size());
            for (size_t i = 0; i < got.size(); ++i) {
                INFO("size " << size << ", place " << i << " ("
                             << xs[i] << ", " << ys[i] << ")");
                CHECK(wrong_with(got[i], sized["chips"][i]) == "");
                ++chips;
            }
        }
    }
    CHECK(chips > 300);
}

TEST_CASE("Original pixels are read as the Python app reads them",
          "[resampled][original]") {
    int windows = 0;
    for (const Json& entry : cases()["resampled"]) {
        if (entry["originals"].empty()) continue;
        INFO(title_of(entry));
        Resampled r(path_of(entry["image"].get<std::string>()),
                    scale_of_json(entry["scale"]),
                    DisplaySettings::from_json(entry["settings"]));
        for (const Json& original : entry["originals"]) {
            const Json& w = original["window"];
            INFO("window " << w.dump());
            const RgbImage picture =
                r.original(w[0].get<int>(), w[1].get<int>(), w[2].get<int>(),
                           w[3].get<int>());
            CHECK(wrong_with(picture, original) == "");
            ++windows;
        }
    }
    CHECK(windows == 8);
}

TEST_CASE("A resampled image refuses what it cannot do",
          "[resampled][read]") {
    const std::filesystem::path missing =
        scratch_root() / "resampled" / "not_there.tif";
    CHECK_THROWS_AS(Resampled(to_utf8(missing), PerAxis{0.5, 0.5},
                              DisplaySettings()),
                    std::runtime_error);
    Resampled r(path_of("tiny.tif"), PerAxis{2.5, 2.5}, DisplaySettings());
    CHECK_THROWS_AS(r.read(0, 0, -1, 3), std::invalid_argument);
    CHECK_THROWS_AS(r.chips({1.0, 2.0}, {1.0}, 4), std::invalid_argument);
    CHECK(r.chips({}, {}, 4).empty());
}
