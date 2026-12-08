// The display path against the Python app's own pictures
// (tests/oracle/make_display_fixtures.py): the same files read through the
// same Display Settings must give the same bytes.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/display_settings.h"
#include "core/json.h"
#include "json_compare.h"
#include "raster/display_read.h"
#include "raster/nodata.h"
#include "raster/source.h"
#include "raster/stretch.h"
#include "raster/tile_loader.h"

using namespace geolabeller;
using geolabeller::testing::read_json;

namespace {

const std::string kFolder = std::string(GEOLABELLER_FIXTURES) + "/display/";

const Json& manifest() {
    static const Json loaded = read_json(kFolder + "manifest.json");
    return loaded;
}

const std::vector<std::uint8_t>& expected_bytes() {
    static const std::vector<std::uint8_t> bytes = [] {
        std::ifstream in(kFolder + "expected.bin", std::ios::binary);
        return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in),
                                         {});
    }();
    return bytes;
}

raster::Source& source_of(const std::string& name) {
    static std::map<std::string, std::unique_ptr<raster::Source>> open;
    auto& slot = open[name];
    if (!slot) {
        std::string error;
        slot = raster::Source::open(kFolder + name, &error);
        INFO(error);
        REQUIRE(slot);
    }
    return *slot;
}

// The stretch exactly as the fixture's Python object held it: not through
// from_json, which tidies a window (49.96 to 50.04 is no window at all).
Stretch stretch_of(const Json& data) {
    Stretch stretch;
    stretch.kind = data["kind"] == "range" ? Stretch::Kind::Range
                                           : Stretch::Kind::Percentile;
    stretch.low = data["low"];
    stretch.high = data["high"];
    return stretch;
}

// How many bytes differ, and by how much at most.
struct Difference {
    size_t count = 0;
    int largest = 0;
    size_t first = 0;
};
Difference compare(const std::uint8_t* mine, const std::uint8_t* theirs,
                   size_t size) {
    Difference difference;
    for (size_t i = 0; i < size; ++i) {
        const int d = std::abs(int(mine[i]) - int(theirs[i]));
        if (d == 0) continue;
        if (difference.count == 0) difference.first = i;
        ++difference.count;
        difference.largest = std::max(difference.largest, d);
    }
    return difference;
}

}  // namespace

TEST_CASE("A file tells data from no data the way the Python app reads it",
          "[display]") {
    for (const Json& file : manifest()["files"]) {
        const std::string name = file["name"];
        INFO(name);
        raster::Source& source = source_of(name);
        CHECK(source.width() == file["width"].get<int>());
        CHECK(source.height() == file["height"].get<int>());
        CHECK(source.bands() == file["bands"].get<int>());
        const raster::FileValidity& validity = raster::file_validity(source);
        const std::string kind = file["validity"]["kind"];
        switch (validity.kind) {
            case raster::ValidityKind::None: CHECK(kind == "none"); break;
            case raster::ValidityKind::Mask:
                CHECK(kind == "mask");
                CHECK(validity.band == file["validity"]["band"].get<int>());
                break;
            case raster::ValidityKind::Alpha:
                CHECK(kind == "alpha");
                CHECK(validity.band == file["validity"]["band"].get<int>());
                break;
            case raster::ValidityKind::NoData: {
                CHECK(kind == "nodata");
                const Json& values = file["validity"]["values"];
                REQUIRE(values.size() == validity.values.size());
                for (size_t i = 0; i < values.size(); ++i) {
                    if (values[i].is_null()) {
                        CHECK(std::isnan(validity.values[i]));
                    } else {
                        CHECK(validity.values[i] ==
                              std::stod(values[i].get<std::string>()));
                    }
                }
                break;
            }
        }
        CHECK(raster::told_from_bands(source) ==
              file["told_from_bands"].get<bool>());
    }
}

TEST_CASE("Every kind of no data is among the test files", "[display]") {
    std::map<std::string, int> kinds;
    for (const Json& file : manifest()["files"]) {
        ++kinds[file["validity"]["kind"].get<std::string>()];
    }
    CHECK(kinds["none"] > 0);
    CHECK(kinds["mask"] > 0);
    CHECK(kinds["alpha"] > 0);
    CHECK(kinds["nodata"] > 0);
}

TEST_CASE("The quantile table of a file is the Python app's, bit for bit",
          "[display]") {
    int tables = 0;
    for (const Json& file : manifest()["files"]) {
        const std::string name = file["name"];
        INFO(name);
        raster::Source& source = source_of(name);
        const auto table = raster::band_quantiles(source);
        if (!file.contains("quantiles")) {
            CHECK(table == nullptr);        // 8-bit: never sampled
            continue;
        }
        REQUIRE(table);
        const int bands = file["quantiles"]["bands"];
        REQUIRE(static_cast<int>(table->size()) == bands);
        const size_t offset = file["quantiles"]["offset"];
        size_t different = 0;
        for (int band = 0; band < bands; ++band) {
            for (int i = 0; i < raster::kQuantiles; ++i) {
                float theirs;
                std::memcpy(&theirs,
                            expected_bytes().data() + offset +
                                (static_cast<size_t>(band) *
                                     raster::kQuantiles + i) * 4,
                            4);
                const float mine = (*table)[band][i];
                const bool same = std::isnan(theirs)
                                      ? std::isnan(mine)
                                      : mine == theirs;
                if (!same && different++ < 5) {
                    UNSCOPED_INFO("band " << band + 1 << " quantile " << i
                                          << ": " << mine << " != " << theirs);
                }
            }
        }
        CHECK(different == 0);
        ++tables;
    }
    CHECK(tables >= 8);
}

TEST_CASE("A stretch means the same lows and highs as in the Python app",
          "[display]") {
    for (const Json& file : manifest()["files"]) {
        const std::string name = file["name"];
        raster::Source& source = source_of(name);
        for (const Json& entry : file["scalings"]) {
            INFO(name << " " << entry["stretch"].dump());
            const auto scaling =
                raster::cached_band_scaling(source, stretch_of(entry["stretch"]));
            if (entry["lows"].is_null()) {
                CHECK(scaling == nullptr);
                continue;
            }
            REQUIRE(scaling);
            REQUIRE(scaling->lows.size() == entry["lows"].size());
            for (size_t i = 0; i < scaling->lows.size(); ++i) {
                CHECK(static_cast<double>(scaling->lows[i]) ==
                      std::stod(entry["lows"][i].get<std::string>()));
                CHECK(static_cast<double>(scaling->highs[i]) ==
                      std::stod(entry["highs"][i].get<std::string>()));
            }
        }
    }
}

TEST_CASE("A window is drawn to the very bytes the Python app draws",
          "[display]") {
    size_t cases = 0, drawn = 0, empty = 0;
    for (const Json& entry : manifest()["cases"]) {
        const std::string name = entry["file"];
        raster::Source& source = source_of(name);
        const raster::Window window{entry["window"][0], entry["window"][1],
                                    entry["window"][2], entry["window"][3]};
        const int out_w = entry["out"][0];
        const int out_h = entry["out"][1];
        const DisplaySettings settings =
            DisplaySettings::from_json(entry["settings"]);
        INFO(name << " window " << entry["window"].dump() << " at "
                  << entry["out"].dump() << " " << entry["settings"].dump());

        raster::Pixels pixels;
        std::string error;
        const raster::ReadResult result = raster::read_display(
            source, window, out_w, out_h, settings, pixels, &error);
        INFO(error);
        REQUIRE(result != raster::ReadResult::Failed);
        ++cases;
        const bool expect_empty = entry["result"] == "empty";
        CHECK((result == raster::ReadResult::Empty) == expect_empty);
        const size_t size = static_cast<size_t>(out_w) * out_h * 4;
        REQUIRE(pixels.rgba.size() == size);
        const size_t offset = entry["offset"];
        const Difference difference =
            compare(pixels.rgba.data(), expected_bytes().data() + offset,
                    size);
        if (difference.count) {
            const size_t pixel = difference.first / 4;
            UNSCOPED_INFO(difference.count
                          << " bytes differ, by up to " << difference.largest
                          << "; first at pixel (" << pixel % out_w << ", "
                          << pixel / out_w << ") channel "
                          << difference.first % 4);
        }
        CHECK(difference.count == 0);
        if (expect_empty) {
            ++empty;
            continue;
        }
        ++drawn;

        // Where the picture's data is, for framing it.
        const auto fraction = raster::data_fraction(pixels);
        if (entry["fraction"].is_null()) {
            CHECK_FALSE(fraction);
        } else {
            REQUIRE(fraction);
            CHECK(fraction->left ==
                  std::stod(entry["fraction"][0].get<std::string>()));
            CHECK(fraction->top ==
                  std::stod(entry["fraction"][1].get<std::string>()));
            CHECK(fraction->right ==
                  std::stod(entry["fraction"][2].get<std::string>()));
            CHECK(fraction->bottom ==
                  std::stod(entry["fraction"][3].get<std::string>()));
        }
    }
    CHECK(cases > 500);
    CHECK(drawn > 400);
    CHECK(empty > 20);
}

TEST_CASE("The colour table, its legend and the histograms match",
          "[display]") {
    int with_table = 0;
    for (const Json& file : manifest()["files"]) {
        const std::string name = file["name"];
        INFO(name);
        raster::Source& source = source_of(name);
        const auto table = raster::colour_table(source, 1);
        if (file["colour_table"].is_null()) {
            CHECK(table == nullptr);
        } else {
            REQUIRE(table);
            ++with_table;
            REQUIRE(table->size() == file["colour_table"].size());
            for (size_t i = 0; i < table->size(); ++i) {
                for (int c = 0; c < 3; ++c) {
                    CHECK((*table)[i][c] ==
                          file["colour_table"][i][c].get<int>());
                }
            }
        }
        const auto legend = raster::colour_table_legend(source, 1);
        REQUIRE(legend.size() == file["legend"].size());
        for (size_t i = 0; i < legend.size(); ++i) {
            CHECK(legend[i].value == file["legend"][i][0].get<int>());
            for (int c = 0; c < 3; ++c) {
                CHECK(legend[i].colour[c] ==
                      file["legend"][i][1][c].get<int>());
            }
            CHECK(legend[i].share == file["legend"][i][2].get<double>());
        }
        const auto scaling = raster::cached_band_scaling(source, Stretch{});
        for (size_t band = 0; band < file["histograms"].size(); ++band) {
            const auto counts = raster::band_histogram(
                source, static_cast<int>(band) + 1, scaling.get());
            for (int i = 0; i < 256; ++i) {
                if (counts[i] != file["histograms"][band][i].get<double>()) {
                    FAIL_CHECK("histogram of band " << band + 1 << " at " << i
                                                    << ": " << counts[i]);
                    break;
                }
            }
        }
    }
    CHECK(with_table >= 1);
}

TEST_CASE("What a file's values look like is said in the same words",
          "[display]") {
    for (const Json& file : manifest()["files"]) {
        const std::string name = file["name"];
        INFO(name);
        const raster::SampledValues values =
            raster::sampled_values(source_of(name));
        CHECK(values.describe() ==
              file["sampled"]["describe"].get<std::string>());
        const auto suggested = values.suggested_range();
        CHECK(suggested.first == file["sampled"]["suggested"][0].get<double>());
        CHECK(suggested.second ==
              file["sampled"]["suggested"][1].get<double>());
    }
}

TEST_CASE("A snippet is framed around its label and kept inside the image",
          "[display]") {
    CHECK(raster::centered_window(100.4, 50.6, 64, 64, 1000, 800) ==
          std::array<int, 2>{68, 19});
    // Half-way rounds to the even pixel, as Python's round does.
    CHECK(raster::centered_window(0.5, 1.5, 2, 2, 10, 10) ==
          std::array<int, 2>{0, 1});
    CHECK(raster::centered_window(2.5, 3.5, 2, 2, 10, 10) ==
          std::array<int, 2>{1, 3});
    // Shifted, never cropped, at an edge.
    CHECK(raster::centered_window(3.0, 797.0, 64, 64, 1000, 800) ==
          std::array<int, 2>{0, 736});
    // An image smaller than the snippet gives what there is.
    CHECK(raster::snippet_frame(10.0, 10.0, 64, 40, 30) ==
          raster::Window{0, 0, 40, 30});
}

TEST_CASE("The loader reads what is wanted and nothing twice", "[display]") {
    std::atomic<int> woken{0};
    raster::TileLoader loader(3, [&] { ++woken; });
    std::vector<raster::TileRequest> requests;
    std::map<std::uint64_t, const Json*> by_id;
    std::uint64_t id = 1;
    for (const Json& entry : manifest()["cases"]) {
        if (id > 120) break;
        raster::TileRequest request;
        request.id = id;
        request.path = kFolder + entry["file"].get<std::string>();
        request.window = {entry["window"][0], entry["window"][1],
                          entry["window"][2], entry["window"][3]};
        request.out_width = entry["out"][0];
        request.out_height = entry["out"][1];
        request.settings = DisplaySettings::from_json(entry["settings"]);
        request.want_fraction = true;
        by_id[id] = &entry;
        requests.push_back(std::move(request));
        ++id;
    }
    // One more that cannot be read.
    raster::TileRequest missing;
    missing.id = 9999;
    missing.path = kFolder + "no-such-file.tif";
    missing.window = {0, 0, 4, 4};
    missing.out_width = missing.out_height = 4;
    requests.push_back(missing);

    loader.want(requests);
    // Asking again for the same things starts nothing a second time.
    loader.want(requests);

    std::map<std::uint64_t, raster::TileResult> results;
    for (int spins = 0; spins < 4000 && results.size() < requests.size();
         ++spins) {
        for (raster::TileResult& result : loader.take_results()) {
            CHECK(results.count(result.id) == 0);
            results[result.id] = std::move(result);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(results.size() == requests.size());
    CHECK(loader.idle());
    CHECK(woken >= static_cast<int>(requests.size()));
    CHECK(results[9999].result == raster::ReadResult::Failed);
    CHECK_FALSE(results[9999].error.empty());

    for (const auto& [request_id, entry] : by_id) {
        const raster::TileResult& result = results[request_id];
        INFO((*entry)["file"].dump() << " " << (*entry)["window"].dump());
        if ((*entry)["result"] == "empty") {
            CHECK(result.result == raster::ReadResult::Empty);
            continue;
        }
        REQUIRE(result.result == raster::ReadResult::Drawn);
        const size_t offset = (*entry)["offset"];
        CHECK(compare(result.pixels.rgba.data(),
                      expected_bytes().data() + offset,
                      result.pixels.rgba.size())
                  .count == 0);
        CHECK(result.fraction.has_value() ==
              !(*entry)["fraction"].is_null());
    }
}

TEST_CASE("A job posted to the loader runs off this thread", "[display]") {
    raster::TileLoader loader(2);
    std::atomic<int> ran{0};
    const std::thread::id here = std::this_thread::get_id();
    std::atomic<bool> elsewhere{true};
    for (int i = 0; i < 20; ++i) {
        loader.post(
            [&] {
                if (std::this_thread::get_id() == here) elsewhere = false;
                ++ran;
            },
            i % 2 == 0);
    }
    for (int spins = 0; spins < 2000 && ran < 20; ++spins) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(ran == 20);
    CHECK(elsewhere);
}
