// ResNet18's cells - the trunk Find Objects describes places with - run
// by ONNX Runtime from models/resnet18_trunk.onnx, against the Python app's
// own (tests/oracle/make_trunk_fixtures.py: features.feature_map on
// load_trunk's network, the same half-precision weights). Within 1e-4
// (PLAN-FIND-OBJECTS.md, decision 2).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/backbone.h"
#include "learn/trunk.h"
#include "scratch.h"
#include "test_pictures.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

// ONNX Runtime and torch sum in different orders.
constexpr float kSameNetwork = 1e-4f;

std::string dir() { return std::string(GEOLABELLER_FIXTURES) + "/trunk/"; }

const Json& cases() {
    static const Json loaded = json_file(dir() + "cases.json");
    return loaded;
}

std::vector<float> floats_of(const std::string& bytes) {
    std::vector<float> out(bytes.size() / sizeof(float));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
    return out;
}

const std::shared_ptr<const learn::Trunk>& trunk() {
    static const std::shared_ptr<const learn::Trunk> loaded = [] {
        std::string error;
        auto made = learn::Trunk::load(learn::default_model_path(), &error);
        INFO(error);
        REQUIRE(made);
        return made;
    }();
    return loaded;
}

std::vector<std::uint8_t> picture(int width, int height, int seed) {
    return test_picture(width, height, seed);
}

struct Case {
    std::string name;
    int width = 0;
    int height = 0;
    int tile = 0;
    int margin = 0;
    int rows = 0;
    int columns = 0;
    std::vector<std::uint8_t> rgb;
    std::vector<float> cells;
};

Case load_case(const std::string& name) {
    const Json& c = cases()["cases"][name];
    Case out;
    out.name = name;
    out.width = c["width"].get<int>();
    out.height = c["height"].get<int>();
    out.tile = c["tile"].get<int>();
    out.margin = c["margin"].get<int>();
    out.rows = c["rows"].get<int>();
    out.columns = c["columns"].get<int>();
    out.rgb = picture(out.width, out.height, c["seed"].get<int>());
    out.cells = floats_of(file_bytes(dir() + name + ".f32"));
    return out;
}

float largest_difference(const std::vector<float>& a,
                         const std::vector<float>& b) {
    REQUIRE(a.size() == b.size());
    float largest = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        largest = std::max(largest, std::abs(a[i] - b[i]));
    }
    return largest;
}

}  // namespace

TEST_CASE("The trunk fixture is the one written for this model file",
          "[trunk]") {
    const std::string model = file_bytes(to_utf8(learn::default_model_path()));
    CHECK(sha256_hex(model) == cases()["model_sha256"].get<std::string>());
    CHECK(cases()["features"].get<int>() == learn::kTrunkFeatures);
    CHECK(cases()["cell"].get<int>() == learn::kCellPx);
    CHECK(learn::runtime_version() == "1.32.0");
}

TEST_CASE("The test pictures are the oracle's, byte for byte", "[trunk]") {
    for (const auto& [name, c] : cases()["cases"].items()) {
        INFO(name);
        const auto rgb = picture(c["width"].get<int>(), c["height"].get<int>(),
                                 c["seed"].get<int>());
        const std::string bytes(rgb.begin(), rgb.end());
        CHECK(sha256_hex(bytes) == c["picture_sha256"].get<std::string>());
    }
}

TEST_CASE("A picture is made ready as feature_map makes it, to the bit",
          "[trunk]") {
    // Every byte value in every channel, against numpy's own 32-bit
    // arithmetic: (byte - mean x 255) / (std x 255).
    const Json& expected = cases()["normalised"];
    REQUIRE(expected.size() == 256);
    std::vector<std::uint8_t> rgb(256 * 3);
    for (size_t p = 0; p < 256; ++p) {
        for (size_t c = 0; c < 3; ++c) rgb[p * 3 + c] = static_cast<std::uint8_t>(p);
    }
    // 256 pixels as a 16 x 16 picture.
    std::vector<float> out(3 * 256);
    learn::normalise_picture(rgb.data(), 16, 16, out.data());
    for (size_t p = 0; p < 256; ++p) {
        for (size_t c = 0; c < 3; ++c) {
            INFO("byte " << p << ", channel " << c);
            REQUIRE(out[c * 256 + p] ==
                    static_cast<float>(expected[p][c].get<double>()));
        }
    }
}

TEST_CASE("The trunk's cells of a picture are the Python app's", "[trunk]") {
    float worst = 0.0f;
    for (const auto& [name, unused] : cases()["cases"].items()) {
        INFO(name);
        const Case c = load_case(name);
        const learn::Cells got = learn::feature_map(
            *trunk(), c.rgb.data(), c.width, c.height, c.tile, c.margin);
        REQUIRE(got.rows == c.rows);
        REQUIRE(got.columns == c.columns);
        const float d = largest_difference(got.values, c.cells);
        CHECK(d <= kSameNetwork);
        worst = std::max(worst, d);
    }
    WARN("ResNet18's cells: " << worst << " at most from Python's");
}

TEST_CASE("A picture of whole cells is run as it is", "[trunk]") {
    const Case c = load_case("whole_cells");
    const learn::Cells got = trunk()->cells(c.rgb.data(), c.width, c.height);
    REQUIRE(got.rows == c.rows);
    REQUIRE(got.columns == c.columns);
    CHECK(largest_difference(got.values, c.cells) <= kSameNetwork);
    // And is what feature_map gives for it: one tile, nothing mirrored.
    const learn::Cells mapped =
        learn::feature_map(*trunk(), c.rgb.data(), c.width, c.height);
    CHECK(mapped.values == got.values);
}

TEST_CASE("A tile's edge is not the picture's", "[trunk]") {
    // Across the seam at 2048 px the cells are the picture's, not a tile
    // edge's: run without tiles, they agree with the tiled ones.
    const Case c = load_case("seam");
    const learn::Cells whole = learn::feature_map(
        *trunk(), c.rgb.data(), c.width, c.height, 4096, 0);
    const learn::Cells tiled =
        learn::feature_map(*trunk(), c.rgb.data(), c.width, c.height);
    REQUIRE(whole.values.size() == tiled.values.size());
    // The margin is 4 cells; the network sees 32 px further than a cell,
    // so not exactly equal, but close by the seam.
    float near_seam = 0.0f;
    for (int row = 0; row < c.rows; ++row) {
        for (int column = 60; column < 68; ++column) {
            const float* a = whole.at(row, column);
            const float* b = tiled.at(row, column);
            for (int f = 0; f < learn::kTrunkFeatures; ++f) {
                near_seam = std::max(near_seam, std::abs(a[f] - b[f]));
            }
        }
    }
    CHECK(near_seam < 0.5f);
    CHECK(largest_difference(tiled.values, c.cells) <= kSameNetwork);
    // A tile with no margin at all differs at the seam: the check above
    // would see a mistake in the margin.
    const learn::Cells bare = learn::feature_map(
        *trunk(), c.rgb.data(), c.width, c.height, 2048, 0);
    CHECK(largest_difference(bare.values, c.cells) > kSameNetwork);
}

TEST_CASE("Model Review's chip features are the mean of its four cells",
          "[trunk]") {
    const Case c = load_case("chip");
    REQUIRE(c.rows == 2);
    REQUIRE(c.columns == 2);
    learn::Backbone backbone(trunk());
    const std::span<const std::uint8_t> chip(c.rgb);
    const auto features = backbone.features(chip);
    REQUIRE(features);
    REQUIRE(features->size() == size_t{learn::kFeatureCount});
    // Model Review normalises its chips its own way (byte / 255 first),
    // so the numbers differ from feature_map's in the last places.
    float worst = 0.0f;
    for (int f = 0; f < learn::kTrunkFeatures; ++f) {
        float sum = 0.0f;
        for (int k = 0; k < 4; ++k) sum += c.cells[k * learn::kTrunkFeatures + f];
        worst = std::max(worst, std::abs((*features)[f] - sum / 4.0f));
    }
    CHECK(worst <= kSameNetwork);
}

TEST_CASE("Cells are of whole cells; the network takes any size", "[trunk]") {
    std::vector<std::uint8_t> rgb(40 * 32 * 3, 100);
    CHECK_THROWS_AS(trunk()->cells(rgb.data(), 40, 32), std::invalid_argument);
    // The network itself takes any size, rounding each halving up.
    std::vector<float> ready(3 * 32 * 40);
    CHECK(trunk()->run(ready.data(), 1, 40, 32).size() ==
          size_t{learn::kTrunkFeatures} * 2 * 1);
    CHECK_THROWS_AS(trunk()->run(ready.data(), 1, 0, 32),
                    std::invalid_argument);
    CHECK_THROWS_AS(learn::feature_map(*trunk(), rgb.data(), 0, 32),
                    std::invalid_argument);
}

TEST_CASE("A file that is not the trunk is refused", "[trunk]") {
    std::string error;
    const auto missing = scratch_root() / "trunk" / "absent.onnx";
    CHECK_FALSE(learn::Trunk::load(missing, &error));
    CHECK(error.rfind("No model file at ", 0) == 0);
    const auto junk = scratch_root() / "trunk" / "junk.onnx";
    std::filesystem::create_directories(junk.parent_path());
    std::ofstream(junk, std::ios::binary) << "not a network";
    error.clear();
    CHECK_FALSE(learn::Trunk::load(junk, &error));
    CHECK_FALSE(error.empty());
}
