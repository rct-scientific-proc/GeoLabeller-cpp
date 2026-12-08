#pragma once

// Stand-ins and readers for the learning tests (tests/oracle/
// make_learn_*_fixtures.py wrote what they compare with): chips that say
// which place they are, a network that reads that back as its features,
// and the fixtures' examples.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include "core/chip_source.h"
#include "core/json.h"
#include "core/learn_examples.h"
#include "fixture_values.h"
#include "learn/backbone.h"
#include "raster_fixture.h"

namespace geolabeller::testing {

inline std::string learn_fixtures(const std::string& folder) {
    return std::string(GEOLABELLER_FIXTURES) + "/" + folder + "/";
}

// The scenes of tests/oracle/make_learn_scene_fixtures.py.
inline const Json& learn_scenes() {
    static const Json data =
        json_file(learn_fixtures("learn_scene") + "scenes.json");
    return data;
}

// The scene's image ("train", "test" or "confidence") written from its
// recipe, once a run; its path.
inline std::string scene_image(const std::string& which) {
    static std::mutex lock;
    static std::map<std::string, std::string> made;
    std::lock_guard hold(lock);
    if (!made.contains(which)) {
        made[which] = write_image(learn_scenes()["recipes"][which],
                                  work_folder("learn_scene/images"));
    }
    return made[which];
}

// [path, x, y, class, origin] as the scripts write an example.
inline LearnExample example_from(const Json& e) {
    LearnExample out;
    out.image_path = e[0].get<std::string>();
    out.pixel_x = number_of(e[1]);
    out.pixel_y = number_of(e[2]);
    out.class_name = e[3].get<std::string>();
    const std::string origin = e[4].get<std::string>();
    out.origin = origin == "label"    ? ExampleOrigin::Label
                 : origin == "memory" ? ExampleOrigin::Memory
                                      : ExampleOrigin::Verdict;
    return out;
}

using PlaceKey = std::tuple<std::string, std::int64_t, std::int64_t>;

inline PlaceKey place_key(const ChipPlace& place) {
    return {place.image_path, python_round_int(place.pixel_x),
            python_round_int(place.pixel_y)};
}

// The oracle's FakeStore: every pixel of a chip is its place's number
// (low byte in red, high in green), the places numbered as first asked
// for; nothing for the unreadable. Counts what it is asked.
class PlaceSource : public ChipSource {
public:
    std::set<PlaceKey> unreadable;
    std::map<PlaceKey, int> ids;
    std::vector<size_t> asked;      // places per fetch
    std::function<void()> on_fetch;

    std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int /*chip_size*/,
        const LearnProgress& progress, const LearnStop& stop) override {
        if (stop && stop()) throw LearnCancelled();
        asked.push_back(places.size());
        if (on_fetch) on_fetch();
        std::vector<std::optional<ChipBytes>> out;
        for (const ChipPlace& place : places) {
            const PlaceKey key = place_key(place);
            if (unreadable.contains(key)) {
                out.emplace_back();
                continue;
            }
            const auto [it, _made] =
                ids.emplace(key, static_cast<int>(ids.size()));
            ChipBytes chip(learn::kChipBytes, 0);
            for (size_t i = 0; i < chip.size(); i += 3) {
                chip[i] = static_cast<std::uint8_t>(it->second % 256);
                chip[i + 1] = static_cast<std::uint8_t>(it->second / 256);
            }
            out.push_back(std::move(chip));
        }
        if (progress) {
            progress("Reading chips", static_cast<std::int64_t>(places.size()),
                     static_cast<std::int64_t>(places.size()));
        }
        return out;
    }

    // The place numbered ``id``.
    std::optional<PlaceKey> place_of(int id) const {
        for (const auto& [key, n] : ids) {
            if (n == id) return key;
        }
        return std::nullopt;
    }
};

// Features that say which place a chip is (its first pixel's number, as
// PlaceSource made it) and, in feature 1, how bright its red is overall;
// the rest nought. Counts the chips it is shown.
class PlaceNet : public learn::FeatureNet {
public:
    mutable std::atomic<std::int64_t> seen{0};

    std::optional<std::vector<float>> features(
        std::span<const std::uint8_t> chips,
        const std::function<bool()>& stop) const override {
        if (stop && stop()) return std::nullopt;
        const size_t n = chips.size() / learn::kChipBytes;
        seen += static_cast<std::int64_t>(n);
        std::vector<float> out(n * learn::kFeatureCount, 0.0f);
        for (size_t i = 0; i < n; ++i) {
            const std::uint8_t* chip = chips.data() + i * learn::kChipBytes;
            out[i * learn::kFeatureCount] =
                static_cast<float>(chip[0] + 256 * chip[1]);
            out[i * learn::kFeatureCount + 1] =
                static_cast<float>(chip[0]) / 255.0f;
        }
        return out;
    }
};

}  // namespace geolabeller::testing
