// ResNet18's features, run by ONNX Runtime from the model file beside the
// executable, against the Python app's own (tests/oracle/
// make_learn_fixtures.py made the fixture, models/
// make_resnet18_trunk.py the model; a chip's features are the mean of
// its trunk's 2 x 2 cells).
//
// Two references, both from the Python app's Learner._features:
// - with the weights rounded to half precision, as the model file stores
//   them: the same network, so the features must agree closely (measured
//   when this was written: 1.1e-5 at worst, on features up to 14);
// - with the weights as the Python app has them: the difference is what
//   storing them at half precision costs, recorded in the fixture.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/backbone.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

// The same network: ONNX Runtime and torch sum in different orders.
constexpr float kSameNetwork = 1e-4f;

struct Fixture {
    Json cases;
    std::vector<std::uint8_t> chips;
    std::vector<float> rounded;
    std::vector<float> app;
    size_t count = 0;
};

std::vector<float> floats_of(const std::string& bytes) {
    std::vector<float> out(bytes.size() / sizeof(float));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
    return out;
}

const Fixture& fixture() {
    static const Fixture loaded = [] {
        const std::string dir = std::string(GEOLABELLER_FIXTURES) + "/learn/";
        Fixture f;
        f.cases = json_file(dir + "cases.json");
        const std::string chips = file_bytes(dir + "chips.bin");
        f.chips.assign(chips.begin(), chips.end());
        f.rounded = floats_of(file_bytes(dir + "features_rounded.bin"));
        f.app = floats_of(file_bytes(dir + "features_app.bin"));
        f.count = f.cases["count"].get<size_t>();
        return f;
    }();
    return loaded;
}

const learn::Backbone& backbone() {
    static const std::unique_ptr<learn::Backbone> loaded = [] {
        std::string error;
        auto made = learn::Backbone::load(learn::default_model_path(), &error);
        INFO(error);
        REQUIRE(made);
        return made;
    }();
    return *loaded;
}

float largest_difference(const float* a, const float* b, size_t n) {
    float largest = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        largest = std::max(largest, std::abs(a[i] - b[i]));
    }
    return largest;
}

double cosine(const float* a, const float* b, size_t n) {
    double ab = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    for (size_t i = 0; i < n; ++i) {
        ab += double{a[i]} * b[i];
        aa += double{a[i]} * a[i];
        bb += double{b[i]} * b[i];
    }
    return ab / std::sqrt(aa * bb);
}

}  // namespace

TEST_CASE("The fixture is the one written for this model file", "[learn]") {
    const Fixture& f = fixture();
    REQUIRE(f.cases["px"].get<int>() == learn::kChipPx);
    REQUIRE(f.cases["features"].get<int>() == learn::kFeatureCount);
    REQUIRE(f.chips.size() == f.count * learn::kChipBytes);
    REQUIRE(f.rounded.size() == f.count * learn::kFeatureCount);
    REQUIRE(f.app.size() == f.count * learn::kFeatureCount);
    // Made again, the model needs the fixture made again too.
    const std::string model =
        file_bytes(to_utf8(learn::default_model_path()));
    CHECK(sha256_hex(model) == f.cases["model_sha256"].get<std::string>());
    CHECK(learn::runtime_version() == "1.32.0");
}

TEST_CASE("A chip is made ready as the Python learner makes it", "[learn]") {
    // Every byte value in every channel, against Python's own arithmetic in
    // 32 bits: x / 255, less the mean, over the spread.
    const Json& cases = fixture().cases;
    const auto mean = cases["imagenet_mean"].get<std::vector<double>>();
    const auto spread = cases["imagenet_std"].get<std::vector<double>>();
    std::vector<std::uint8_t> chip(learn::kChipBytes);
    for (size_t i = 0; i < chip.size(); ++i) {
        chip[i] = static_cast<std::uint8_t>((i / 3) % 256);
    }
    std::vector<float> out(3 * learn::kChipPx * learn::kChipPx);
    learn::normalise_chip(chip.data(), out.data());
    const size_t plane = size_t{learn::kChipPx} * learn::kChipPx;
    for (size_t c = 0; c < 3; ++c) {
        for (size_t p = 0; p < 256; ++p) {
            const float value = static_cast<float>(p) / 255.0f;
            const float expected =
                (value - static_cast<float>(mean[c])) /
                static_cast<float>(spread[c]);
            REQUIRE(out[c * plane + p] == expected);
        }
    }
}

TEST_CASE("ResNet18 says of each chip what the Python app's says", "[learn]") {
    const Fixture& f = fixture();
    const auto features = backbone().features(f.chips);
    REQUIRE(features);
    REQUIRE(features->size() == f.rounded.size());
    float worst_same = 0.0f;
    float worst_app = 0.0f;
    double least_cosine = 1.0;
    for (size_t i = 0; i < f.count; ++i) {
        INFO("chip " << i);
        const float* got = features->data() + i * learn::kFeatureCount;
        const float* same =
            f.rounded.data() + i * learn::kFeatureCount;
        const float* app = f.app.data() + i * learn::kFeatureCount;
        const float d = largest_difference(got, same, learn::kFeatureCount);
        CHECK(d <= kSameNetwork);
        worst_same = std::max(worst_same, d);
        worst_app = std::max(
            worst_app, largest_difference(got, app, learn::kFeatureCount));
        least_cosine =
            std::min(least_cosine, cosine(got, app, learn::kFeatureCount));
    }
    // Against the Python app's own weights: no further from them than the
    // rounding was when the fixture was written, give or take the
    // runtime's own sums.
    const Json& cost = f.cases["half_precision_cost"];
    CHECK(worst_app <= cost["max_abs"].get<float>() + kSameNetwork);
    CHECK(least_cosine >= cost["min_cosine"].get<double>() - 1e-6);
    WARN("ResNet18: " << worst_same << " at most from Python with the same "
         "weights; " << worst_app << " from its own, cosine at least "
         << least_cosine);
}

TEST_CASE("A chip's features do not depend on the chips beside it",
          "[learn]") {
    // Run in batches of kFeatureBatch, and alone: the same numbers, for
    // every chip - the first and last of a batch included, and those of
    // the short batch at the end.
    const Fixture& f = fixture();
    const size_t count = learn::kFeatureBatch + 7;
    std::vector<std::uint8_t> many;
    while (many.size() < count * learn::kChipBytes) {
        many.insert(many.end(), f.chips.begin(), f.chips.end());
    }
    many.resize(count * learn::kChipBytes);
    const auto together = backbone().features(many);
    REQUIRE(together);
    REQUIRE(together->size() == count * learn::kFeatureCount);
    for (size_t i = 0; i < count; ++i) {
        INFO("chip " << i);
        const auto alone = backbone().features(
            std::span(many).subspan(i * learn::kChipBytes, learn::kChipBytes));
        REQUIRE(alone);
        CHECK(largest_difference(alone->data(),
                                 together->data() + i * learn::kFeatureCount,
                                 learn::kFeatureCount) <= kSameNetwork);
    }
}

TEST_CASE("A stop is heard between batches", "[learn]") {
    const Fixture& f = fixture();
    int asked = 0;
    CHECK_FALSE(backbone().features(f.chips, [&] { return ++asked > 0; }));
    CHECK(asked == 1);
    const auto none = backbone().features({});
    REQUIRE(none);
    CHECK(none->empty());
    CHECK_THROWS_AS(backbone().features(std::span(f.chips).first(10)),
                    std::invalid_argument);
}

TEST_CASE("A model that is not there, or not ResNet18, is refused",
          "[learn]") {
    std::string error;
    CHECK_FALSE(learn::Backbone::load("no such model.onnx", &error));
    CHECK(error.starts_with("No model file at "));

    // Something that is not a network at all.
    const auto junk = std::filesystem::path(GEOLABELLER_FIXTURES) /
                      "learn" / "cases.json";
    error.clear();
    CHECK_FALSE(learn::Backbone::load(junk, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("How fast ResNet18 runs on this machine", "[.timing][learn]") {
    // Not run by default: geolabeller_tests "[.timing]".
    const Fixture& f = fixture();
    std::vector<std::uint8_t> many;
    while (many.size() < 1024 * learn::kChipBytes) {
        many.insert(many.end(), f.chips.begin(), f.chips.end());
    }
    many.resize(1024 * learn::kChipBytes);
    const auto t0 = std::chrono::steady_clock::now();
    std::string error;
    const auto fresh = learn::Backbone::load(learn::default_model_path(),
                                             &error);
    REQUIRE(fresh);
    const auto t1 = std::chrono::steady_clock::now();
    REQUIRE(fresh->features(many));
    const auto t2 = std::chrono::steady_clock::now();
    const double load_ms =
        std::chrono::duration<double, std::milli>(t1 - t0).count();
    const double per_chip =
        std::chrono::duration<double, std::milli>(t2 - t1).count() / 1024;
    WARN("model loaded in " << load_ms << " ms; " << per_chip
         << " ms a chip over 1,024 chips");
}
