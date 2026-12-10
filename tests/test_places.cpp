// Describing places, the second look's descriptions, and the scan, against
// the Python app (tests/oracle/make_places_fixtures.py: features, classify
// and scan run on its own trunk). Descriptions within 1e-4; places, reads,
// bytes and the peaks of given probabilities exactly.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/chip_source.h"
#include "core/paths.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/namer.h"
#include "learn/places.h"
#include "learn/scan.h"
#include "learn/trunk.h"
#include "test_pictures.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

constexpr float kSameNetwork = 1e-4f;

std::string dir() { return std::string(GEOLABELLER_FIXTURES) + "/places/"; }

const Json& cases() {
    static const Json loaded = json_file(dir() + "cases.json");
    return loaded;
}

std::vector<float> floats(const Json& entry) {
    const std::string bytes = file_bytes(dir() + entry["file"].get<std::string>());
    std::vector<float> out(bytes.size() / sizeof(float));
    std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
    return out;
}

const learn::Trunk& trunk() {
    static const std::shared_ptr<const learn::Trunk> loaded = [] {
        std::string error;
        auto made = learn::Trunk::load(learn::default_model_path(), &error);
        INFO(error);
        REQUIRE(made);
        return made;
    }();
    return *loaded;
}

float largest_difference(const std::vector<float>& a, const std::vector<float>& b) {
    REQUIRE(a.size() == b.size());
    float largest = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        largest = std::max(largest, std::abs(a[i] - b[i]));
    }
    return largest;
}

std::string sha_of(const std::vector<std::uint8_t>& bytes) {
    return sha256_hex(std::string(bytes.begin(), bytes.end()));
}

// The oracle's picture with a black part: no data from x = 500 on.
MemoryPicture scan_picture(double fx = 1.0, double fy = 1.0) {
    const Json& c = cases()["tile_cells"];
    const int width = c["picture"][0].get<int>();
    const int height = c["picture"][1].get<int>();
    std::vector<std::uint8_t> rgb =
        test_picture(width, height, c["picture"][2].get<int>());
    const int black = c["black_from_x"].get<int>();
    for (int y = 0; y < height; ++y) {
        for (int x = black; x < width; ++x) {
            std::fill_n(rgb.begin() + (static_cast<std::ptrdiff_t>(y) * width + x) * 3,
                        3, std::uint8_t{0});
        }
    }
    return MemoryPicture(std::move(rgb), width, height, fx, fy);
}

// The oracle's FixedDetector: a softmax layer of given weights.
learn::HeadProbabilities fixed_head() {
    const Json& c = cases()["scan"];
    const std::vector<float> weight = floats(c["weight"]);
    const std::vector<float> bias = c["bias"].get<std::vector<float>>();
    const int outputs = c["outputs"].get<int>();
    return [weight, bias, outputs](const std::vector<float>& rows, size_t n) {
        std::vector<float> out(n * static_cast<size_t>(outputs));
        for (size_t i = 0; i < n; ++i) {
            const float* x = rows.data() + i * learn::kTrunkFeatures;
            float* z = out.data() + i * outputs;
            for (int o = 0; o < outputs; ++o) {
                float sum = 0.0f;
                for (int f = 0; f < learn::kTrunkFeatures; ++f) {
                    sum += x[f] * weight[static_cast<size_t>(o) * learn::kTrunkFeatures + f];
                }
                z[o] = sum + bias[static_cast<size_t>(o)];
            }
            const float top = *std::max_element(z, z + outputs);
            float total = 0.0f;
            for (int o = 0; o < outputs; ++o) {
                z[o] = std::exp(z[o] - top);
                total += z[o];
            }
            for (int o = 0; o < outputs; ++o) z[o] /= total;
        }
        return out;
    };
}

}  // namespace

TEST_CASE("The places fixture is the one written for this model file",
          "[places]") {
    const std::string model = file_bytes(to_utf8(learn::default_model_path()));
    CHECK(sha256_hex(model) == cases()["model_sha256"].get<std::string>());
}

TEST_CASE("A snippet's description is the cells it covers, weighted",
          "[places]") {
    // From the Python app's own cells: the pooling alone, all but exact.
    const Json& c = cases()["pooled_at"];
    learn::Cells cells;
    cells.values = floats(c["cells"]);
    cells.rows = c["cells"]["shape"][0].get<int>();
    cells.columns = c["cells"]["shape"][1].get<int>();
    const auto xs = c["xs"].get<std::vector<double>>();
    const auto ys = c["ys"].get<std::vector<double>>();
    for (const auto& [size, entry] : c["pooled"].items()) {
        INFO("size " << size);
        const std::vector<float> got = learn::pooled_at(cells, std::stod(size), xs, ys);
        CHECK(largest_difference(got, floats(entry)) <= 1e-6f);
    }
}

TEST_CASE("A tile's cells are read round it, on the whole picture's grid",
          "[places]") {
    const Json& c = cases()["tile_cells"];
    MemoryPicture picture = scan_picture();
    for (const Json& entry : c["tiles"]) {
        const auto rect = entry["rect"].get<std::vector<double>>();
        INFO("rect " << rect[0] << ", " << rect[1]);
        const std::optional<learn::Tile> tile =
            learn::tile_cells(trunk(), picture, rect[0], rect[1], rect[2],
                              rect[3], c["size"].get<double>(), true);
        REQUIRE(tile.has_value() == !entry["none"].get<bool>());
        if (!tile) continue;
        CHECK(tile->ox == entry["ox"].get<int>());
        CHECK(tile->oy == entry["oy"].get<int>());
        CHECK(tile->cells.rows == entry["rows"].get<int>());
        CHECK(tile->cells.columns == entry["columns"].get<int>());
        CHECK(sha_of(tile->rgb) == entry["rgb_sha256"].get<std::string>());
        const std::vector<float> expected = floats(entry["cells"]);
        size_t k = 0;
        for (const Json& at : entry["sampled"]) {
            const float* got = tile->cells.at(at[0].get<int>(), at[1].get<int>());
            for (int f = 0; f < learn::kTrunkFeatures; ++f) {
                CHECK(std::abs(got[f] - expected[k * learn::kTrunkFeatures + f]) <=
                      kSameNetwork);
            }
            ++k;
        }
    }
}

TEST_CASE("Places are read in squares shared by those inside", "[places]") {
    const Json& c = cases()["read_places"];
    MemoryPicture picture = scan_picture();
    const auto xs = c["xs"].get<std::vector<double>>();
    const auto ys = c["ys"].get<std::vector<double>>();
    const learn::Places got =
        learn::read_places(trunk(), picture, xs, ys, c["size"].get<int>());
    const auto read = c["read"].get<std::vector<bool>>();
    CHECK(got.read == read);
    CHECK(sha_of(got.chips) == c["chips_sha256"].get<std::string>());
    CHECK(largest_difference(got.described, floats(c["described"])) <= kSameNetwork);
    // Two places close together share one read.
    const int reads = picture.reads;
    CHECK(reads < static_cast<int>(xs.size()));
    // A stop is heard before a square.
    MemoryPicture again = scan_picture();
    CHECK_THROWS_AS(learn::read_places(trunk(), again, xs, ys, 100, 512.0,
                                       [] { return true; }),
                    LearnCancelled);
}

TEST_CASE("The eight views of a snippet are numpy's", "[places]") {
    const Json& c = cases()["views"];
    std::vector<std::uint8_t> chips;
    for (const Json& made : c["chips"]) {
        const auto one = test_picture(made[0].get<int>(), made[1].get<int>(),
                                      made[2].get<int>());
        chips.insert(chips.end(), one.begin(), one.end());
    }
    const auto views = learn::chip_views(chips, 3, 100, 8);
    REQUIRE(views.size() == 8);
    for (size_t v = 0; v < views.size(); ++v) {
        INFO("view " << v);
        CHECK(sha_of(views[v]) == c["sha256"][v].get<std::string>());
    }
    CHECK(learn::chip_views(chips, 3, 100, 1).size() == 1);
    CHECK(learn::chip_views(chips, 3, 100, 2).size() == 2);
}

TEST_CASE("A snippet is enlarged as PyTorch enlarges it", "[places]") {
    const Json& c = cases()["bilinear"];
    const std::vector<float> planes = floats(c["planes"]);
    const std::vector<float> got =
        learn::bilinear_resize(planes.data(), 2, 7, 5, 11, 13);
    CHECK(largest_difference(got, floats(c["out"])) <= 1e-6f);
    // A 100 px snippet to 224, its first plane.
    const auto chip = test_picture(100, 100, cases()["views"]["chips"][0][2].get<int>());
    std::vector<float> ready(3 * 100 * 100);
    learn::normalise_picture(chip.data(), 100, 100, ready.data());
    const std::vector<float> big = learn::bilinear_resize(ready.data(), 1, 100, 100, 224, 224);
    CHECK(largest_difference(big, floats(c["chip_224"])) <= 1e-6f);
}

TEST_CASE("The second look describes each view as the Python app does",
          "[places]") {
    const Json& c = cases()["describe"];
    const Json& made = cases()["views"]["chips"];
    std::vector<std::uint8_t> chips;
    for (int i = 0; i < 3; ++i) {
        const auto one = test_picture(100, 100, made[i][2].get<int>());
        chips.insert(chips.end(), one.begin(), one.end());
    }
    // Without enlarging: the trunk's cells of each snippet, averaged.
    const std::vector<float> plain = learn::pooled_chips(trunk(), chips, 3, 100);
    CHECK(largest_difference(plain, floats(c["plain"])) <= kSameNetwork);
    // Two snippets, eight views, enlarged to 224 px.
    const std::vector<std::uint8_t> two(chips.begin(), chips.begin() + 2 * 100 * 100 * 3);
    const auto described = learn::describe_views(trunk(), two, 2, 100,
                                                 c["views"].get<int>(),
                                                 c["net_px"].get<int>());
    REQUIRE(described.size() == 8);
    std::vector<float> all;
    for (const auto& view : described) all.insert(all.end(), view.begin(), view.end());
    const float d = largest_difference(all, floats(c["described"]));
    CHECK(d <= kSameNetwork);
    WARN("The second look's descriptions: " << d << " at most from Python's");
}

TEST_CASE("Probabilities averaged over the views", "[places]") {
    const learn::HeadProbabilities head = [](const std::vector<float>& rows, size_t n) {
        std::vector<float> out(n * 2);
        for (size_t i = 0; i < n; ++i) {
            out[i * 2] = rows[i * learn::kTrunkFeatures];
            out[i * 2 + 1] = 1.0f - rows[i * learn::kTrunkFeatures];
        }
        return out;
    };
    std::vector<float> a(learn::kTrunkFeatures, 0.25f);
    std::vector<float> b(learn::kTrunkFeatures, 0.75f);
    const auto p = learn::averaged_probabilities(head, {a, b}, 1);
    CHECK(p == std::vector<float>{0.5f, 0.5f});
}

TEST_CASE("The scan's tiles and grid are the Python app's", "[scan]") {
    const Json& c = cases()["scan"];
    CHECK(learn::default_step(c["pixels"].get<int>()) == c["step"].get<double>());
    CHECK(learn::default_step(12) == 4.0);
    const auto rects = learn::tile_rects(1000, 600, c["core"].get<int>());
    REQUIRE(rects.size() == c["rects"].size());
    for (size_t i = 0; i < rects.size(); ++i) {
        CHECK(std::vector<int>(rects[i].begin(), rects[i].end()) ==
              c["rects"][i].get<std::vector<int>>());
    }
    CHECK(learn::tile_rects(10, 10).size() == 1);
    const learn::GridAxes axes = learn::grid_axes(1000, 600, c["step"].get<double>());
    CHECK(axes.xs == c["xs"].get<std::vector<double>>());
    CHECK(axes.ys == c["ys"].get<std::vector<double>>());
    const Json& arange = c["arange"];
    for (size_t i = 0; i < arange["cases"].size(); ++i) {
        const auto made = arange["cases"][i].get<std::vector<double>>();
        INFO("arange " << i);
        CHECK(learn::numpy_arange(made[0], made[1], made[2]) ==
              arange["values"][i].get<std::vector<double>>());
    }
}

TEST_CASE("The peaks of given probabilities are the Python app's, exactly",
          "[scan]") {
    const Json& c = cases()["scan"];
    const auto xs = c["xs"].get<std::vector<double>>();
    const auto ys = c["ys"].get<std::vector<double>>();
    learn::Probabilities probs;
    probs.rows = static_cast<int>(ys.size());
    probs.columns = static_cast<int>(xs.size());
    probs.outputs = c["outputs"].get<int>();
    probs.values = floats(c["probs"]);
    for (const auto& [threshold, expected] : c["peaks"].items()) {
        INFO("threshold " << threshold);
        const auto got = learn::peaks(xs, ys, probs, std::stod(threshold), 50.0);
        REQUIRE(got.size() == expected.size());
        for (size_t i = 0; i < got.size(); ++i) {
            INFO("peak " << i);
            CHECK(got[i].x == expected[i][0].get<double>());
            CHECK(got[i].y == expected[i][1].get<double>());
            CHECK(got[i].score == expected[i][2].get<double>());
            CHECK(got[i].best == expected[i][3].get<int>());
            CHECK(got[i].class_score == expected[i][4].get<double>());
        }
    }
}

TEST_CASE("A grid of no places has no peaks", "[scan]") {
    // 2026-12-10: the Python app crashed on an image narrower than half a
    // step; the C++ must keep answering none.
    for (const auto& [rows, columns] :
         std::vector<std::pair<int, int>>{{0, 5}, {5, 0}, {0, 0}}) {
        learn::Probabilities probs;
        probs.rows = rows;
        probs.columns = columns;
        probs.outputs = 3;
        std::vector<double> xs(static_cast<size_t>(columns), 1.0);
        std::vector<double> ys(static_cast<size_t>(rows), 1.0);
        CHECK(learn::peaks(xs, ys, probs, 0.5, 40.0).empty());
    }
}

TEST_CASE("Peaks kept by their squares are those every kept one would keep",
          "[scan]") {
    // 2026-12-10: the places kept are filed by the square of side
    // ``spacing`` they are in, instead of each new one looked at against
    // every one kept. Peaks at no spacing, thinned by the old rule, are the
    // peaks at the spacing.
    std::uint64_t state = 12345;
    const auto next = [&]() {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return static_cast<double>(state >> 11) / 9007199254740992.0;
    };
    for (int trial = 0; trial < 20; ++trial) {
        const int size = 5 + static_cast<int>(next() * 55);
        learn::Probabilities probs;
        probs.rows = size;
        probs.columns = size;
        probs.outputs = 3;
        for (int i = 0; i < size * size; ++i) {
            const double a = next() + 1e-3;
            const double b = next() + 1e-3;
            const double c = next() + 1e-3;
            const double sum = a + b + c;
            probs.values.push_back(static_cast<float>(a / sum));
            probs.values.push_back(static_cast<float>(b / sum));
            probs.values.push_back(static_cast<float>(c / sum));
        }
        std::vector<double> xs, ys;
        const double x0 = next() * 100.0 - 50.0;
        const double y0 = next() * 100.0 - 50.0;
        for (int i = 0; i < size; ++i) {
            xs.push_back(x0 + 7.0 * i);
            ys.push_back(y0 + 7.0 * i);
        }
        const double spacings[] = {0.0, 3.0, 7.0, 15.5, 40.0};
        const double spacing = spacings[trial % 5];
        INFO("trial " << trial << " spacing " << spacing);
        const std::vector<learn::Peak> every = learn::peaks(xs, ys, probs, 0.3, 0.0);
        std::vector<learn::Peak> kept;
        for (const learn::Peak& p : every) {
            const bool near = std::any_of(kept.begin(), kept.end(), [&](const learn::Peak& k) {
                return (p.x - k.x) * (p.x - k.x) + (p.y - k.y) * (p.y - k.y) <
                       spacing * spacing;
            });
            if (!near) kept.push_back(p);
        }
        const std::vector<learn::Peak> got = learn::peaks(xs, ys, probs, 0.3, spacing);
        REQUIRE(got.size() == kept.size());
        for (size_t i = 0; i < got.size(); ++i) {
            CHECK(got[i].x == kept[i].x);
            CHECK(got[i].y == kept[i].y);
            CHECK(got[i].score == kept[i].score);
        }
    }
}

TEST_CASE("A whole picture scanned gives the Python app's grid and objects",
          "[scan]") {
    const Json& c = cases()["scan"];
    MemoryPicture picture = scan_picture();
    const learn::HeadProbabilities head = fixed_head();
    const int outputs = c["outputs"].get<int>();
    std::vector<std::pair<size_t, size_t>> told;
    const learn::ScanGrid grid = learn::grid_probabilities(
        trunk(), picture, head, outputs, c["pixels"].get<int>(),
        c["step"].get<double>(), {},
        [&](size_t done, size_t total) { told.emplace_back(done, total); },
        c["core"].get<int>());
    const float d = largest_difference(grid.probs.values, floats(c["probs"]));
    CHECK(d <= kSameNetwork);
    WARN("Grid probabilities: " << d << " at most from Python's");
    REQUIRE(!told.empty());
    CHECK(told.back() == std::make_pair(c["rects"].size(), c["rects"].size()));
    // In original pixels, on a picture resampled by other factors.
    const Json& f = c["find_objects"];
    MemoryPicture scaled = scan_picture(f["fx"].get<double>(), f["fy"].get<double>());
    const auto found = learn::find_objects(trunk(), scaled, head, outputs,
                                           c["pixels"].get<int>(),
                                           f["threshold"].get<double>());
    const std::vector<std::string> classes = {"boat", "buoy", "rock"};
    REQUIRE(found.size() == f["found"].size());
    for (size_t i = 0; i < found.size(); ++i) {
        INFO("object " << i);
        const Json& e = f["found"][i];
        CHECK(std::abs(found[i].x - e[0].get<double>()) < 1e-3);
        CHECK(std::abs(found[i].y - e[1].get<double>()) < 1e-3);
        CHECK(std::abs(found[i].score - e[2].get<double>()) < kSameNetwork);
        CHECK(classes[static_cast<size_t>(found[i].best)] == e[3].get<std::string>());
        CHECK(std::abs(found[i].class_score - e[4].get<double>()) < 1e-3);
    }
    // A stop is heard before a tile.
    MemoryPicture again = scan_picture();
    CHECK_THROWS_AS(learn::grid_probabilities(trunk(), again, head, outputs, 100,
                                              16.0, [] { return true; }),
                    LearnCancelled);
}
