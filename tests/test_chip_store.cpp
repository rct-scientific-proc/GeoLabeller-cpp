// The chips the learning reads, and the store that keeps them (raster/
// chip_store.h), against the Python app's snippet_store.py and learner.py
// (tests/oracle/make_learn_rules_fixtures.py, make_learn_scene_fixtures.py):
// the eight views of a chip, Pillow's box filter down to 64 px, the
// store's file names and keys, the chips themselves to the byte, and how
// the store reads, saves, stops and forgets.
#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/display_settings.h"
#include "core/paths.h"
#include "core/sha256.h"
#include "fixture_values.h"
#include "learn/chip_learner.h"
#include "learn_values.h"
#include "raster/chip_store.h"
#include "raster/snippet_loader.h"
#include "raster_fixture.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

std::string rules_dir() { return learn_fixtures("learn_rules"); }

// The oracle's chip_formula.
raster::RgbImage chip_formula(int h, int w, int salt) {
    raster::RgbImage out;
    out.width = w;
    out.height = h;
    out.rgb.resize(static_cast<size_t>(h) * w * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 3; ++c) {
                out.rgb[(static_cast<size_t>(y) * w + x) * 3 + c] =
                    static_cast<std::uint8_t>(
                        (x * 31 + y * 17 + c * 59 + (x * y) % 23 + (x ^ y) +
                         salt * 7) %
                        256);
            }
        }
    }
    return out;
}

std::string sha_of(const std::vector<std::uint8_t>& bytes) {
    return sha256_hex(std::string_view(
        reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

std::string extension_less(const std::string& name) {
    return name.substr(0, name.rfind('.'));
}

// read_label_snippets, counting the centres of each call.
struct CountingReader {
    std::shared_ptr<std::mutex> lock = std::make_shared<std::mutex>();
    std::shared_ptr<std::vector<size_t>> calls =
        std::make_shared<std::vector<size_t>>();

    raster::SnippetBatchReader reader() const {
        return [lock = lock, calls = calls](
                   const std::string& path,
                   const std::vector<std::pair<double, double>>& centres,
                   int size, const DisplaySettings& settings) {
            {
                std::lock_guard hold(*lock);
                calls->push_back(centres.size());
            }
            return raster::read_label_snippets(path, centres, size, settings);
        };
    }
    std::vector<size_t> seen() const {
        std::lock_guard hold(*lock);
        return *calls;
    }
};

std::vector<ChipPlace> scene_places(const std::string& which,
                                    const std::string& places_key,
                                    size_t count) {
    const std::string path = scene_image(which);
    std::vector<ChipPlace> out;
    for (const Json& p : learn_scenes()[places_key]) {
        if (out.size() == count) break;
        out.push_back({path, p[0].get<double>(), p[1].get<double>()});
    }
    return out;
}

}  // namespace

TEST_CASE("the eight views of a chip are the Python app's", "[learn][store]") {
    const Json data = json_file(rules_dir() + "pixels.json");
    const raster::RgbImage chip = chip_formula(64, 64, 0);
    REQUIRE(data["views"].size() == 8);
    std::vector<std::uint8_t> view(learn::kChipBytes);
    for (int v = 0; v < 8; ++v) {
        INFO("view " << v);
        learn::chip_view(chip.rgb.data(), v, view.data());
        CHECK(sha_of(view) == data["views"][static_cast<size_t>(v)].get<std::string>());
    }
}

TEST_CASE("a chip is scaled to 64 px as Pillow's box filter scales it",
          "[learn][store]") {
    const Json data = json_file(rules_dir() + "pixels.json");
    REQUIRE(data["resized"].size() == 22);
    for (const Json& r : data["resized"]) {
        const int h = r["height"].get<int>();
        const int w = r["width"].get<int>();
        INFO(h << " x " << w);
        const raster::RgbImage scaled =
            raster::resize_box(chip_formula(h, w, r["salt"].get<int>()), 64);
        CHECK(scaled.width == 64);
        CHECK(scaled.height == 64);
        CHECK(sha_of(scaled.rgb) == r["sha256"].get<std::string>());
        if (r.contains("bytes")) {
            const std::string want = from_hex(r["bytes"].get<std::string>());
            CHECK(std::string(scaled.rgb.begin(), scaled.rgb.end()) == want);
        }
    }
}

TEST_CASE("the store's files are named and its chips keyed as the Python "
          "app's", "[learn][store]") {
    WINDOWS_PATHS();
    const Json data = json_file(rules_dir() + "pixels.json");
    CHECK(data["pixel_rule"].get<int>() == raster::kChipStorePixelRule);
    REQUIRE(data["files"].size() == 60);
    for (const Json& f : data["files"]) {
        INFO(f["path"].get<std::string>() << " at " << f["chip_size"].get<int>()
                                          << ", " << f["settings"].get<std::string>());
        const DisplaySettings settings =
            DisplaySettings::from_json(f["display"]);
        CHECK(settings.to_json() == f["display"]);
        const std::string mine = raster::ChipStore::file_name(
            f["path"].get<std::string>(), f["chip_size"].get<int>(), settings);
        // Our own files, the Python app's name for them.
        CHECK(mine.ends_with(".chips"));
        CHECK(extension_less(mine) ==
              extension_less(f["file"].get<std::string>()));
    }
    for (const Json& k : data["keys"]) {
        INFO(k[0].get<double>());
        CHECK(python_round_int(k[0].get<double>()) == k[1].get<std::int64_t>());
    }
    // The settings found for an image choose its file.
    raster::ChipStore store(work_folder("chip_store/names"),
                            [](const std::string& path) {
                                DisplaySettings s;
                                if (path.ends_with("b.tif")) {
                                    s.channels[0].gamma = 2.5;
                                }
                                return s;
                            });
    CHECK(store.file_for("D:/survey/a.tif", 64).filename() ==
          from_utf8(raster::ChipStore::file_name("D:/survey/a.tif", 64, {})));
    CHECK(store.file_for("D:/survey/b.tif", 64).filename() !=
          from_utf8(raster::ChipStore::file_name("D:/survey/b.tif", 64, {})));
    CHECK(store.file_for("D:/survey/a.tif", 128) != store.file_for("D:/survey/a.tif", 96));
    CHECK(store.file_for("D:/survey/a.tif", 128) == store.file_for("D:/survey/a.tif", 128));
}

TEST_CASE("the scenes are written as the oracle wrote them", "[learn][store]") {
    for (const char* which : {"train", "test", "confidence"}) {
        INFO(which);
        const Json& recipe = learn_scenes()["recipes"][which];
        const Json& want = learn_scenes()["described"][recipe["name"].get<std::string>()];
        CHECK(differences(describe(scene_image(which)), want) == "");
    }
}

TEST_CASE("the store's chips are the Python app's to the byte",
          "[learn][store]") {
    const Json& chips = learn_scenes()["chips"];
    raster::ChipStore store(work_folder("chip_store/bytes"));
    for (const auto& [which, key, size] :
         {std::tuple<const char*, const char*, int>{"train", "scene", 64},
          {"confidence", "confidence", 224}}) {
        INFO(which);
        const std::string path = scene_image(which);
        std::vector<ChipPlace> places;
        for (const Json& c : chips[key]) {
            places.push_back({path, c[0].get<double>(), c[1].get<double>()});
        }
        const auto got = store.fetch(places, size, {}, {});
        REQUIRE(got.size() == places.size());
        for (size_t i = 0; i < got.size(); ++i) {
            INFO("chip " << i << " at " << places[i].pixel_x << ", "
                         << places[i].pixel_y);
            const Json& want = chips[key][i][2];
            REQUIRE(got[i].has_value() == !want.is_null());
            if (got[i]) {
                CHECK(got[i]->size() == learn::kChipBytes);
                CHECK(sha_of(*got[i]) == want.get<std::string>());
            }
        }
        // And from the file, the second time.
        const auto again = store.fetch(places, size, {}, {});
        CHECK(again == got);
    }
}

TEST_CASE("chips are read once, scaled and saved", "[learn][store]") {
    CountingReader counting;
    raster::ChipStore store(work_folder("chip_store/once"), {},
                            counting.reader());
    CHECK(store.count() == 0);
    CHECK(store.describe().starts_with("No snippets saved yet ("));
    const auto places = scene_places("train", "train_places", 6);
    std::vector<std::tuple<std::string, std::int64_t, std::int64_t>> steps;
    const auto first = store.fetch(
        places, 128,
        [&](const std::string& text, std::int64_t done, std::int64_t total) {
            steps.emplace_back(text, done, total);
        },
        {});
    CHECK(counting.seen() == std::vector<size_t>{6});
    REQUIRE(first.size() == 6);
    for (const auto& chip : first) {
        REQUIRE(chip.has_value());
        CHECK(chip->size() == learn::kChipBytes);
    }
    REQUIRE_FALSE(steps.empty());
    CHECK(std::get<1>(steps.back()) == 6);
    CHECK(std::get<2>(steps.back()) == 6);
    CHECK(std::get<0>(steps.back()) == "Reading chips (6 of 6 new from train.tif)");
    CHECK(store.count() == 6);
    CHECK(store.chips_read() == 6);
    auto more = places;
    more.push_back({places[0].image_path, 3.0, 3.0});
    const auto again = store.fetch(more, 128, {}, {});
    CHECK(counting.seen() == std::vector<size_t>{6, 1});   // only the new chip
    for (size_t i = 0; i < first.size(); ++i) CHECK(again[i] == first[i]);
    CHECK(store.count() == 7);
    CHECK(store.describe().starts_with("7 snippets saved, 0.1 MB, in "));
    const auto files = store.files();
    REQUIRE(files.size() == 1);
    const raster::StoredChips stored = raster::read_chip_file(files[0]);
    REQUIRE(stored.centres.size() == 7);
    CHECK(std::is_sorted(stored.centres.begin(), stored.centres.end()));
    CHECK(stored.centres.front() == std::pair<std::int32_t, std::int32_t>{3, 3});
    // Centres that round alike are the same chip.
    const auto near = store.fetch({{places[0].image_path, places[0].pixel_x + 0.4,
                                    places[0].pixel_y - 0.4}},
                                  128, {}, {});
    CHECK(counting.seen().size() == 2);
    CHECK(near[0] == first[0]);
    CHECK(store.clear() == 1);
    CHECK(store.count() == 0);
    CHECK(store.files().empty());
}

TEST_CASE("an unreadable chip is nothing, saved nowhere, and asked for "
          "again", "[learn][store]") {
    raster::ChipStore store(work_folder("chip_store/unreadable"));
    const std::string gone = work_folder("chip_store/missing") + "/none.tif";
    const auto out = store.fetch({{gone, 1.0, 1.0}}, 64, {}, {});
    REQUIRE(out.size() == 1);
    CHECK_FALSE(out[0].has_value());
    CHECK(store.count() == 0);

    // The learner asks for it again next time, not remembering it as
    // unreadable for good.
    PlaceSource source;
    source.unreadable.insert({gone, 1, 1});
    PlaceNet net;
    learn::ChipLearner learner(64, source, net);
    CHECK_FALSE(learner.read({{gone, 1.0, 1.0}}, {}, {})[0].has_value());
    CHECK_FALSE(learner.read({{gone, 1.0, 1.0}}, {}, {})[0].has_value());
    CHECK(source.asked == std::vector<size_t>{1, 1});
    // A readable one is held, and not asked for again until forgotten.
    CHECK(learner.read({{"D:/a.tif", 5.0, 5.0}}, {}, {})[0].has_value());
    CHECK(learner.read({{"D:/a.tif", 5.2, 4.9}}, {}, {})[0].has_value());
    CHECK(source.asked == std::vector<size_t>{1, 1, 1});
    CHECK(learner.pixels_held() == 1);
    learner.forget({{"D:/a.tif", 5.0, 5.0}});
    CHECK(learner.pixels_held() == 0);
    CHECK(learner.read({{"D:/a.tif", 5.0, 5.0}}, {}, {})[0].has_value());
    CHECK(source.asked.size() == 4);
}

TEST_CASE("a stop is heeded, and nothing is saved half-way", "[learn][store]") {
    raster::ChipStore store(work_folder("chip_store/stop"));
    const auto places = scene_places("train", "train_places", 6);
    CHECK_THROWS_AS(store.fetch(places, 64, {}, [] { return true; }),
                    LearnCancelled);
    CHECK(store.count() == 0);

    // Between chunks too: more places of one image than a chunk, stopped
    // once the first chunk is read.
    CountingReader counting;
    raster::ChipStore chunked(work_folder("chip_store/chunks"), {},
                              counting.reader());
    std::vector<ChipPlace> many;
    for (size_t i = 0; i < raster::kChipStoreChunk + 50; ++i) {
        many.push_back({places[0].image_path, 10.0 + static_cast<double>(i % 400),
                        10.0 + static_cast<double>(i / 400)});
    }
    CHECK_THROWS_AS(chunked.fetch(many, 64, {},
                                  [&] { return !counting.seen().empty(); }),
                    LearnCancelled);
    CHECK(counting.seen() == std::vector<size_t>{raster::kChipStoreChunk});
    CHECK(chunked.count() == 0);
    // Unstopped, both chunks are read and saved.
    const auto all = chunked.fetch(many, 64, {}, {});
    CHECK(counting.seen() == std::vector<size_t>{raster::kChipStoreChunk,
                                                 raster::kChipStoreChunk, 50});
    CHECK(chunked.count() == static_cast<std::int64_t>(many.size()));
    CHECK(all.size() == many.size());
}

TEST_CASE("many images are read side by side, each into its own file, the "
          "answers in the places' order", "[learn][store]") {
    raster::ChipStore together(work_folder("chip_store/together"));
    raster::ChipStore apart(work_folder("chip_store/apart"));
    const auto train = scene_places("train", "train_places", 64);
    const auto test = scene_places("test", "test_places", 64);
    std::vector<ChipPlace> mixed;
    for (size_t i = 0; i < 64; ++i) {
        mixed.push_back(train[i]);
        mixed.push_back(test[i]);
    }
    const std::string missing = work_folder("chip_store/missing") + "/gone.tif";
    mixed.push_back({missing, 3.0, 3.0});
    const auto got = together.fetch(mixed, 64, {}, {});
    const auto from_train = apart.fetch(train, 64, {}, {});
    const auto from_test = apart.fetch(test, 64, {}, {});
    REQUIRE(got.size() == 129);
    for (size_t i = 0; i < 64; ++i) {
        CHECK(got[2 * i] == from_train[i]);
        CHECK(got[2 * i + 1] == from_test[i]);
    }
    CHECK_FALSE(got.back().has_value());
    CHECK(together.files().size() == 2);
    CHECK(together.count() == 128);
    CHECK(together.size_bytes() > 128 * learn::kChipBytes);
}
