// Clean Close Labels, against the Python app's app/close_labels.py
// (tests/oracle/make_close_labels_fixtures.py made the fixtures).
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <tuple>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/close_labels.h"
#include "core/duplicates.h"
#include "core/hypot.h"
#include "core/project.h"
#include "core/project_io.h"
#include "exactly.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/close_labels/";

const std::string kA = "C:/survey/a.tif";
const std::string kB = "C:/survey/b.tif";

const Project& fixture(const std::string& name) {
    static std::map<std::string, Project> projects;
    auto found = projects.find(name);
    if (found == projects.end()) {
        found = projects
                    .emplace(name, project_from_json(read_json(
                                       kFixtures + name + ".geolabel")))
                    .first;
    }
    return found->second;
}

// What a test wants on an image: (path, class, x, y).
struct Wanted {
    std::string path;
    std::string class_name;
    double x = 0.0;
    double y = 0.0;
};

// tests/test_close_labels.py's _project: two images, a before b, and the
// labels in the order given. The ids are 1, 2, 3... in that order.
Project project_of(const std::vector<Wanted>& labels) {
    Project project;
    project.add_class("car");
    project.add_class("truck");
    project.add_image(kA, "a", "survey", 512, 512);
    project.add_image(kB, "b", "survey", 512, 512);
    for (const Wanted& one : labels) {
        project.add_label(one.class_name, one.x, one.y, -75.0, 42.0,
                          one.path == kA ? "a" : "b", "survey", one.path);
    }
    return project;
}

using Ids = std::vector<std::array<LabelId, 2>>;

Ids ids_of(const std::vector<ClosePair>& pairs) {
    Ids ids;
    for (const ClosePair& pair : pairs) ids.push_back(pair.ids());
    return ids;
}

// One pair as a row to compare: where, which two, how far, linked.
using Row = std::tuple<std::string, LabelId, LabelId, double, bool>;

std::vector<Row> rows_of(const std::vector<ClosePair>& pairs) {
    std::vector<Row> rows;
    for (const ClosePair& pair : pairs) {
        rows.emplace_back(pair.image_path, pair.a_id, pair.b_id,
                          pair.distance, pair.linked);
    }
    return rows;
}

// Every label against every other on its image: what the grid must find,
// in the order it must list it.
std::vector<Row> plain(const Project& project, double distance) {
    std::vector<Row> rows;
    for (const auto& image : project.images()) {
        std::vector<Row> here;
        for (const Label& a : image->labels) {
            for (const Label& b : image->labels) {
                if (a.id >= b.id) continue;
                const double d = python_hypot(a.pixel_x - b.pixel_x,
                                              a.pixel_y - b.pixel_y);
                if (d > distance) continue;
                here.emplace_back(image->path, a.id, b.id, d,
                                  !a.object_id.empty() &&
                                      a.object_id == b.object_id);
            }
        }
        std::sort(here.begin(), here.end(), [](const Row& p, const Row& q) {
            return std::tie(std::get<3>(p), std::get<1>(p), std::get<2>(p)) <
                   std::tie(std::get<3>(q), std::get<1>(q), std::get<2>(q));
        });
        rows.insert(rows.end(), here.begin(), here.end());
    }
    return rows;
}

// Labels anywhere on the images of a project, six in ten of them beside a
// label put down before: a project that was labelled twice.
Project crowded(int count, int images, double extent, unsigned seed) {
    std::mt19937_64 random(seed);
    std::uniform_real_distribution<double> anywhere(0.0, extent);
    std::uniform_real_distribution<double> beside(-12.0, 12.0);
    std::uniform_real_distribution<double> chance(0.0, 1.0);
    Project project;
    std::vector<std::vector<std::pair<double, double>>> put(images);
    for (int i = 0; i < count; ++i) {
        const int n = i % images;
        double x = anywhere(random);
        double y = anywhere(random);
        if (!put[n].empty() && chance(random) < 0.6) {
            const auto& near = put[n][random() % put[n].size()];
            x = near.first + beside(random);
            y = near.second + beside(random);
        }
        put[n].emplace_back(x, y);
        project.add_label(i % 5 == 0 ? "truck" : "car", x, y, 0.0, 0.0,
                          "image", "g",
                          "C:/imgs/" + std::to_string(n) + ".tif");
    }
    return project;
}

}  // namespace

TEST_CASE("The class filters and snippet sizes are the Python app's",
          "[close_labels]") {
    const Json texts = read_json(kFixtures + "texts.json");
    REQUIRE(texts["class_filters"].size() == kClassFilters.size());
    for (size_t i = 0; i < kClassFilters.size(); ++i) {
        CHECK(texts["class_filters"][i][0].get<std::string>() ==
              kClassFilters[i].name);
        CHECK(texts["class_filters"][i][1].get<std::string>() ==
              kClassFilters[i].text);
    }
    CHECK(std::string(kAnyClasses) == "any");
    CHECK(std::string(kSameClass) == "same");
    CHECK(std::string(kDifferentClasses) == "different");
    CHECK(texts["chip_sizes"].get<std::vector<int>>() ==
          std::vector<int>(kCloseLabelChipSizes.begin(),
                           kCloseLabelChipSizes.end()));
    CHECK(texts["default_chip_px"].get<int>() == kDefaultCloseLabelChipPx);
    CHECK(describe_close_pairs({}) == texts["no_pairs"].get<std::string>());

    REQUIRE(texts["image_name"].size() > 8);
    for (const Json& one : texts["image_name"]) {
        ClosePair pair;
        pair.image_path = one[0].get<std::string>();
        CAPTURE(pair.image_path);
        CHECK(pair.image_name() == one[1].get<std::string>());
    }
}

TEST_CASE("The settings start, and are read back, as the Python app's are",
          "[close_labels]") {
    const Json texts = read_json(kFixtures + "texts.json");
    const auto check = [](const CloseLabelOptions& got, const Json& want,
                          size_t from) {
        CHECK_THAT(got.distance_px, IsExactly(want[from].get<double>()));
        CHECK(got.classes == want[from + 1].get<std::string>());
        CHECK(got.include_linked == want[from + 2].get<bool>());
        CHECK(got.chip_px == want[from + 3].get<int>());
    };
    // Nothing stored anywhere.
    check(CloseLabelOptions{}, texts["nothing_stored"], 0);
    check(close_label_defaults(DuplicateOptions{}), texts["nothing_stored"],
          0);
    check(CloseLabelOptions{}.checked(), texts["nothing_stored"], 0);

    // Nothing of its own stored: the distance is the Import Options one.
    REQUIRE(texts["starts"].size() == 5);
    for (const Json& one : texts["starts"]) {
        DuplicateOptions import_options;
        import_options.distance_px = one[0].get<double>();
        CAPTURE(import_options.distance_px);
        check(close_label_defaults(import_options), one, 1);
    }

    REQUIRE(texts["stored"].size() > 150);
    size_t changed = 0;
    for (const Json& one : texts["stored"]) {
        CloseLabelOptions stored;
        stored.distance_px = one[0].get<double>();
        stored.classes = one[1].get<std::string>();
        stored.chip_px = one[2].get<int>();
        CAPTURE(stored.distance_px, stored.classes, stored.chip_px);
        const CloseLabelOptions read = stored.checked();
        check(read, one, 3);
        if (read.distance_px != stored.distance_px ||
            read.classes != stored.classes ||
            read.chip_px != stored.chip_px) {
            ++changed;
        }
    }
    CHECK(changed > 100);

    // The switch is kept as it is, and no number at all is the default
    // distance.
    CloseLabelOptions odd;
    odd.include_linked = false;
    odd.distance_px = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(odd.checked().include_linked);
    CHECK(odd.checked().distance_px == kDefaultDuplicateDistancePx);
    odd.distance_px = std::numeric_limits<double>::infinity();
    CHECK(odd.checked().distance_px == kMaxDuplicateDistancePx);
}

TEST_CASE("The close pairs of a project are Python's, in Python's order",
          "[close_labels]") {
    const Json all = read_json(kFixtures + "cases.json")["cases"];
    REQUIRE(all.size() > 60);
    size_t number = 0;
    size_t listed = 0;
    size_t linked = 0;
    size_t as_close = 0;
    for (const Json& one : all) {
        const std::string name = one["project"].get<std::string>();
        const double distance = one["distance"].get<double>();
        CAPTURE(number++, name, distance, one["classes"].dump(),
                one["include_linked"].dump());
        const Project& project = fixture(name);
        // A null is the argument left to its default.
        std::vector<ClosePair> pairs;
        if (one["classes"].is_null() && one["include_linked"].is_null()) {
            pairs = find_close_pairs(project, distance);
        } else if (one["include_linked"].is_null()) {
            pairs = find_close_pairs(project, distance,
                                     one["classes"].get<std::string>());
        } else {
            pairs = find_close_pairs(
                project, distance,
                one["classes"].is_null() ? std::string(kAnyClasses)
                                         : one["classes"].get<std::string>(),
                one["include_linked"].get<bool>());
        }
        REQUIRE(pairs.size() == one["pairs"].size());
        for (size_t i = 0; i < pairs.size(); ++i) {
            const Json& want = one["pairs"][i];
            CAPTURE(i, pairs[i].a_id, pairs[i].b_id);
            CHECK(pairs[i].image_path ==
                  project.images()[want[0].get<size_t>()]->path);
            CHECK(pairs[i].a_id == want[1].get<LabelId>());
            CHECK(pairs[i].b_id == want[2].get<LabelId>());
            CHECK_THAT(pairs[i].distance, IsExactly(want[3].get<double>()));
            CHECK(pairs[i].linked == want[4].get<bool>());
            CHECK(pairs[i].ids() ==
                  std::array<LabelId, 2>{pairs[i].a_id, pairs[i].b_id});
            if (pairs[i].linked) ++linked;
            if (i > 0 && pairs[i].image_path == pairs[i - 1].image_path &&
                pairs[i].distance == pairs[i - 1].distance) {
                ++as_close;
            }
        }
        CHECK(describe_close_pairs(pairs) ==
              one["describe"].get<std::string>());
        listed += pairs.size();
    }
    // The cases tell: pairs as close as each other, where only the ids
    // decide the order, are most of them.
    CHECK(listed > 3000);
    CHECK(linked > 30);
    CHECK(as_close > 1000);
}

TEST_CASE("Two labels within the distance on one image are a pair",
          "[close_labels]") {
    // tests/test_close_labels.py, PairsTest
    const Project project = project_of({{kA, "car", 100, 100},
                                        {kA, "car", 106, 108},  // 10 px off
                                        {kA, "car", 300, 300},
                                        {kB, "car", 100, 100}});
    const std::vector<ClosePair> pairs = find_close_pairs(project, 10.0);
    REQUIRE(pairs.size() == 1);
    CHECK(pairs[0].ids() == std::array<LabelId, 2>{1, 2});
    CHECK(pairs[0].distance == 10.0);
    CHECK(pairs[0].image_path == kA);
    CHECK(pairs[0].image_name() == "a.tif");
    CHECK_FALSE(pairs[0].linked);
    // beyond the distance
    CHECK(find_close_pairs(project, 9.9).empty());
    CHECK(describe_close_pairs(pairs) == "1 pair on 1 image.");
}

TEST_CASE("Three close labels are three pairs, the closest first",
          "[close_labels]") {
    const Project project = project_of(
        {{kA, "car", 100, 100}, {kA, "car", 103, 100}, {kA, "car", 108, 100}});
    const std::vector<ClosePair> pairs = find_close_pairs(project, 10.0);
    CHECK(ids_of(pairs) == Ids{{1, 2}, {2, 3}, {1, 3}});
    REQUIRE(pairs.size() == 3);
    CHECK(pairs[0].distance == 3.0);
    CHECK(pairs[1].distance == 5.0);
    CHECK(pairs[2].distance == 8.0);
    CHECK(describe_close_pairs(pairs) == "3 pairs on 1 image.");
}

TEST_CASE("The class filters keep the pairs of one class, or of two",
          "[close_labels]") {
    const Project project = project_of({{kA, "car", 100, 100},
                                        {kA, "car", 102, 100},
                                        {kA, "truck", 100, 102}});
    CHECK(ids_of(find_close_pairs(project, 10.0, kSameClass)) ==
          Ids{{1, 2}});
    CHECK(ids_of(find_close_pairs(project, 10.0, kDifferentClasses)) ==
          Ids{{1, 3}, {2, 3}});
    CHECK(find_close_pairs(project, 10.0).size() == 3);
    CHECK(find_close_pairs(project, 10.0, kAnyClasses).size() == 3);
    // A filter that is none of the three filters nothing.
    CHECK(find_close_pairs(project, 10.0, "bogus").size() == 3);
}

TEST_CASE("A linked pair is flagged and can be left out", "[close_labels]") {
    Project project = project_of(
        {{kA, "car", 100, 100}, {kA, "car", 102, 100}, {kA, "car", 104, 100}});
    project.link_labels(1, 2);
    const std::vector<ClosePair> pairs = find_close_pairs(project, 10.0);
    CHECK(ids_of(pairs) == Ids{{1, 2}, {2, 3}, {1, 3}});
    REQUIRE(pairs.size() == 3);
    CHECK(pairs[0].linked);
    CHECK_FALSE(pairs[1].linked);
    CHECK_FALSE(pairs[2].linked);
    CHECK(ids_of(find_close_pairs(project, 10.0, kAnyClasses, false)) ==
          Ids{{2, 3}, {1, 3}});
    CHECK(describe_close_pairs(pairs) ==
          "3 pairs on 1 image, 1 of them one linked object.");

    // Two labels of no object at all (a file made by other hands) are not
    // one object.
    project.find_label(2).label->object_id.clear();
    project.find_label(3).label->object_id.clear();
    const std::vector<ClosePair> loose = find_close_pairs(project, 10.0);
    CHECK(ids_of(loose) == Ids{{1, 2}, {2, 3}, {1, 3}});
    for (const ClosePair& pair : loose) {
        CHECK_FALSE(pair.linked);
    }
    CHECK(find_close_pairs(project, 10.0, kAnyClasses, false).size() == 3);
    CHECK(describe_close_pairs(loose) == "3 pairs on 1 image.");
}

TEST_CASE("Distance zero finds only labels at one spot", "[close_labels]") {
    const Project project = project_of({{kA, "car", 100, 100},
                                        {kA, "car", 100, 100},
                                        {kA, "car", 100.4, 100}});
    CHECK(ids_of(find_close_pairs(project, 0.0)) == Ids{{1, 2}});
    // Less than nothing, and no number at all, are zero.
    CHECK(ids_of(find_close_pairs(project, -5.0)) == Ids{{1, 2}});
    CHECK(ids_of(find_close_pairs(
              project, std::numeric_limits<double>::quiet_NaN())) ==
          Ids{{1, 2}});
    // And no limit is every two labels on the image.
    CHECK(find_close_pairs(project, std::numeric_limits<double>::infinity())
              .size() == 3);
}

TEST_CASE("Close pairs come image by image in project order",
          "[close_labels]") {
    Project project = project_of({{kB, "car", 10, 10},
                                  {kB, "car", 12, 10},
                                  {kA, "car", 10, 10},
                                  {kA, "car", 11, 10}});
    const std::vector<ClosePair> pairs = find_close_pairs(project, 5.0);
    CHECK(ids_of(pairs) == Ids{{3, 4}, {1, 2}});
    CHECK(describe_close_pairs(pairs) == "2 pairs on 2 images.");
    project.link_labels(1, 2);
    project.link_labels(3, 4);
    CHECK(describe_close_pairs(find_close_pairs(project, 5.0)) ==
          "2 pairs on 2 images, 2 of them one linked object.");
    // Linked across images is one object and no pair: a pair is on one
    // image.
    project.link_labels(1, 3);
    CHECK(find_close_pairs(project, 5.0).size() == 2);
    CHECK(find_close_pairs(project, 5.0, kAnyClasses, false).empty());
}

TEST_CASE("A label with no place on its image is close to nothing",
          "[close_labels]") {
    // The Python app stops with an error on such a label; here the rest
    // of the image is still searched.
    const double nowhere = std::numeric_limits<double>::quiet_NaN();
    const double far = std::numeric_limits<double>::infinity();
    const Project project = project_of({{kA, "car", 100, 100},
                                        {kA, "car", nowhere, 100},
                                        {kA, "car", 101, 100},
                                        {kA, "car", 100, far},
                                        {kA, "car", 100, -far}});
    CHECK(ids_of(find_close_pairs(project, 10.0)) == Ids{{1, 3}});
    CHECK(ids_of(find_close_pairs(project, far)) == Ids{{1, 3}});
}

TEST_CASE("The grid of squares finds what comparing every label with every "
          "other finds",
          "[close_labels]") {
    // tests/test_close_labels.py: four hundred labels anywhere on two
    // images, and here some of them on one spot.
    std::mt19937_64 random(7);
    std::uniform_real_distribution<double> anywhere(0.0, 500.0);
    std::vector<Wanted> labels;
    for (int i = 0; i < 400; ++i) {
        labels.push_back({i % 3 ? kA : kB, i % 4 ? "car" : "truck",
                          anywhere(random), anywhere(random)});
        if (i % 50 == 49) labels.push_back(labels[labels.size() - 10]);
    }
    Project project = project_of(labels);
    for (LabelId id = 1; id + 31 < 400; id += 37) {
        project.link_labels(id, id + 30);
    }
    size_t most = 0;
    for (const double distance : {0.0, 3.0, 12.5, 40.0, 0.4, 800.0}) {
        CAPTURE(distance);
        const std::vector<Row> found =
            rows_of(find_close_pairs(project, distance));
        // Compared as a whole: a list of thousands that differs would
        // otherwise be printed pair by pair.
        const bool as_plain = found == plain(project, distance);
        CHECK(as_plain);
        if (distance == 0.0) {
            CHECK(found.size() >= 8);
        }
        most = std::max(most, found.size());
    }
    // 800 px is past both images' corners: every two labels of each.
    const size_t on_a = project.image(kA)->labels.size();
    const size_t on_b = project.image(kB)->labels.size();
    CHECK(most == on_a * (on_a - 1) / 2 + on_b * (on_b - 1) / 2);
}

TEST_CASE("Twenty thousand labels are searched for close pairs in well "
          "under a second",
          "[close_labels]") {
    // On forty images, and - the worst there is - all on one.
    const Project spread = crowded(20000, 40, 4000.0, 11);
    const Project heaped = crowded(20000, 1, 8000.0, 12);
    REQUIRE(spread.label_count() == 20000);
    REQUIRE(heaped.label_count() == 20000);

    const auto started = std::chrono::steady_clock::now();
    const std::vector<ClosePair> on_many = find_close_pairs(spread, 10.0);
    const std::vector<ClosePair> on_one = find_close_pairs(heaped, 10.0);
    const std::vector<ClosePair> same =
        find_close_pairs(heaped, 10.0, kSameClass, false);
    const std::chrono::duration<double> took =
        std::chrono::steady_clock::now() - started;

    CHECK(on_many.size() > 4000);
    CHECK(on_one.size() > 4000);
    CHECK(same.size() < on_one.size());
    // Every label against every other on one image is two hundred million
    // distances, seconds of them; the nine squares round a label hold a
    // handful.
    CHECK(took.count() < 1.0);
}
