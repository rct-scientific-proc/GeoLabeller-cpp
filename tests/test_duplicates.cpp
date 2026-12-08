// Duplicate labels on import, against the Python app's app/duplicates.py
// (tests/oracle/make_duplicates_fixtures.py made the fixtures).
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <random>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "core/duplicates.h"
#include "core/hypot.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "exactly.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/duplicates/";

// The project of a case as the file has it, read afresh each time:
// settling removes labels.
Project fresh(const std::string& name) {
    static std::map<std::string, Json> files;
    auto found = files.find(name);
    if (found == files.end()) {
        found = files.emplace(name, read_json(kFixtures + name + ".geolabel"))
                    .first;
    }
    return project_from_json(found->second);
}

const Json& cases() {
    static const Json all = read_json(kFixtures + "cases.json")["cases"];
    return all;
}

std::vector<LabelId> ids_from(const Json& list) {
    return list.get<std::vector<LabelId>>();
}

std::vector<std::vector<LabelId>> ids_by_image(const Project& project) {
    std::vector<std::vector<LabelId>> ids;
    for (const auto& image : project.images()) {
        ids.emplace_back();
        for (const Label& label : image->labels) ids.back().push_back(label.id);
    }
    return ids;
}

// What settling must leave: every label that was there and was not
// removed, on its image, in its place in the order.
void check_left(const Project& settled, const std::string& name,
                const SettledDuplicates& result) {
    const Project before = fresh(name);
    std::unordered_set<LabelId> gone(result.removed_old.begin(),
                                     result.removed_old.end());
    gone.insert(result.removed_new.begin(), result.removed_new.end());
    std::vector<std::vector<LabelId>> want = ids_by_image(before);
    for (std::vector<LabelId>& ids : want) {
        std::erase_if(ids, [&](LabelId id) { return gone.contains(id); });
    }
    CHECK(ids_by_image(settled) == want);
    CHECK(settled.label_count() + gone.size() == before.label_count());
}

void check_settled(const SettledDuplicates& result, const Json& want) {
    CHECK(result.removed_old == ids_from(want["removed_old"]));
    CHECK(result.removed_new == ids_from(want["removed_new"]));
    CHECK(result.clause == want["clause"].get<std::string>());
}

std::string keep_for(char letter) {
    switch (letter) {
        case 'o': return kKeepOld;
        case 'n': return kKeepNew;
        case 'b': return kKeepBoth;
        default: return "nonsense";
    }
}

// Old labels anywhere on one image, then as many new ones, six in ten of
// them beside an old label: an import onto a labelled image.
struct Imported {
    Project project;
    std::vector<LabelId> new_ids;
};

Imported imported(int old_count, int new_count, double extent,
                  unsigned seed) {
    std::mt19937_64 random(seed);
    std::uniform_real_distribution<double> anywhere(0.0, extent);
    std::uniform_real_distribution<double> beside(-15.0, 15.0);
    std::uniform_real_distribution<double> chance(0.0, 1.0);
    Imported made;
    const std::string path = "C:/imgs/a.tif";
    std::vector<std::pair<double, double>> olds;
    for (int i = 0; i < old_count; ++i) {
        olds.emplace_back(anywhere(random), anywhere(random));
        made.project.add_label("ship", olds.back().first, olds.back().second,
                               0.0, 0.0, "a", "g", path);
    }
    for (int i = 0; i < new_count; ++i) {
        double x = anywhere(random);
        double y = anywhere(random);
        if (!olds.empty() && chance(random) < 0.6) {
            const auto& old = olds[random() % olds.size()];
            x = old.first + beside(random);
            y = old.second + beside(random);
        }
        made.new_ids.push_back(
            made.project.add_label("ship", x, y, 0.0, 0.0, "a", "g", path).id);
    }
    return made;
}

}  // namespace

TEST_CASE("The import policies and their words are the Python app's",
          "[duplicates]") {
    const Json texts = read_json(kFixtures + "texts.json");
    REQUIRE(texts["policies"].size() == kDuplicatePolicies.size());
    for (size_t i = 0; i < kDuplicatePolicies.size(); ++i) {
        CHECK(texts["policies"][i][0].get<std::string>() ==
              kDuplicatePolicies[i].name);
        CHECK(texts["policies"][i][1].get<std::string>() ==
              kDuplicatePolicies[i].text);
    }
    CHECK(texts["default_policy"].get<std::string>() ==
          kDefaultDuplicatePolicy);
    CHECK(texts["default_distance_px"].get<double>() ==
          kDefaultDuplicateDistancePx);
    const DuplicateOptions nothing_stored;
    CHECK(nothing_stored.policy ==
          texts["nothing_stored"][0].get<std::string>());
    CHECK(nothing_stored.distance_px ==
          texts["nothing_stored"][1].get<double>());

    for (const Json& one : texts["policy_text"]) {
        CHECK(duplicate_policy_text(one[0].get<std::string>()) ==
              one[1].get<std::string>());
    }
}

TEST_CASE("What an import did about duplicates is said in Python's words",
          "[duplicates]") {
    const Json texts = read_json(kFixtures + "texts.json");
    REQUIRE(texts["describe"].size() > 100);
    for (const Json& one : texts["describe"]) {
        const std::vector<LabelId> removed_old(one[0].get<size_t>(), 1);
        const std::vector<LabelId> removed_new(one[1].get<size_t>(), 1);
        CAPTURE(removed_old.size(), removed_new.size(),
                one[2].get<size_t>());
        CHECK(describe_duplicates(removed_old, removed_new,
                                  one[2].get<size_t>()) ==
              one[3].get<std::string>());
    }
    REQUIRE(texts["image_name"].size() > 8);
    for (const Json& one : texts["image_name"]) {
        Overlap overlap;
        overlap.image_path = one[0].get<std::string>();
        CAPTURE(overlap.image_path);
        CHECK(overlap.image_name() == one[1].get<std::string>());
    }
}

TEST_CASE("Stored import options are read as the Python app reads them",
          "[duplicates]") {
    const Json texts = read_json(kFixtures + "texts.json");
    REQUIRE(texts["stored"].size() > 50);
    for (const Json& one : texts["stored"]) {
        DuplicateOptions stored;
        stored.policy = one[0].get<std::string>();
        stored.distance_px = one[1].get<double>();
        CAPTURE(stored.policy, stored.distance_px);
        const DuplicateOptions read = stored.checked();
        CHECK(read.policy == one[2].get<std::string>());
        CHECK_THAT(read.distance_px, IsExactly(one[3].get<double>()));
    }
    // No number at all: the default (the Python app would carry it on and
    // fail at the next import).
    DuplicateOptions broken;
    broken.distance_px = std::numeric_limits<double>::quiet_NaN();
    CHECK(broken.checked().distance_px == kDefaultDuplicateDistancePx);
    broken.distance_px = std::numeric_limits<double>::infinity();
    CHECK(broken.checked().distance_px == kMaxDuplicateDistancePx);
}

TEST_CASE("Each new label is paired with the nearest label already here",
          "[duplicates]") {
    REQUIRE(cases().size() > 60);
    size_t number = 0;
    size_t pairs = 0;
    for (const Json& one : cases()) {
        const std::string name = one["project"].get<std::string>();
        const double distance = one["distance"].get<double>();
        CAPTURE(number++, name, distance);
        const Project project = fresh(name);
        const std::vector<LabelId> new_ids = ids_from(one["new_ids"]);
        const std::vector<Overlap> overlaps =
            find_overlaps(project, new_ids, distance);
        REQUIRE(overlaps.size() == one["overlaps"].size());
        for (size_t i = 0; i < overlaps.size(); ++i) {
            const Json& want = one["overlaps"][i];
            CAPTURE(i, overlaps[i].old_id, overlaps[i].new_id);
            CHECK(overlaps[i].image_path ==
                  project.images()[want[0].get<size_t>()]->path);
            CHECK(overlaps[i].old_id == want[1].get<LabelId>());
            CHECK(overlaps[i].new_id == want[2].get<LabelId>());
            CHECK_THAT(overlaps[i].distance,
                       IsExactly(want[3].get<double>()));
            CHECK(overlaps[i].keep == kKeepBoth);
        }
        pairs += overlaps.size();
    }
    CHECK(pairs > 1500);
}

TEST_CASE("The labels near the places an import names are Python's",
          "[duplicates]") {
    size_t number = 0;
    size_t named = 0;
    for (const Json& one : cases()) {
        const std::string name = one["project"].get<std::string>();
        const double distance = one["distance"].get<double>();
        CAPTURE(number++, name, distance);
        const Project project = fresh(name);
        std::vector<ImagePlace> places;
        for (const Json& place : one["places"]) {
            places.push_back({place[0].get<std::string>(),
                              place[1].get<double>(), place[2].get<double>()});
        }
        const std::set<LabelId> near = nearby_ids(project, places, distance);
        CHECK(std::vector<LabelId>(near.begin(), near.end()) ==
              ids_from(one["nearby"]));
        named += near.size();
    }
    CHECK(named > 300);
}

TEST_CASE("Each policy removes what it removes in the Python app",
          "[duplicates]") {
    const std::string policy = GENERATE(
        std::string("keep_old"), std::string("keep_new"),
        std::string("keep_both"), std::string("whatever"));
    CAPTURE(policy);
    size_t number = 0;
    size_t removed = 0;
    for (const Json& one : cases()) {
        const std::string name = one["project"].get<std::string>();
        CAPTURE(number++, name, one["distance"].get<double>());
        Project project = fresh(name);
        const SettledDuplicates result = settle_duplicates(
            project, ids_from(one["new_ids"]),
            {policy, one["distance"].get<double>()});
        check_settled(result, one[policy]);
        check_left(project, name, result);
        removed += result.removed_old.size() + result.removed_new.size();
    }
    if (policy == kKeepOld || policy == kKeepNew) {
        CHECK(removed > 1000);
    } else {
        CHECK(removed == 0);
    }
}

TEST_CASE("Asked, each pair goes the way its answer says; no answer keeps "
          "both",
          "[duplicates]") {
    size_t number = 0;
    size_t removed = 0;
    for (const Json& one : cases()) {
        const std::string name = one["project"].get<std::string>();
        const double distance = one["distance"].get<double>();
        CAPTURE(number++, name, distance);
        const std::vector<LabelId> new_ids = ids_from(one["new_ids"]);
        const std::string decisions = one["decisions"].get<std::string>();
        const DuplicateOptions ask{kAskDuplicates, distance};
        const auto answer = [&](std::vector<Overlap>& overlaps) {
            REQUIRE(overlaps.size() == decisions.size());
            for (size_t i = 0; i < overlaps.size(); ++i) {
                overlaps[i].keep = keep_for(decisions[i]);
            }
        };

        Project nobody = fresh(name);
        const SettledDuplicates unasked =
            settle_duplicates(nobody, new_ids, ask);
        check_settled(unasked, one["ask_nobody"]);
        check_left(nobody, name, unasked);

        Project decided = fresh(name);
        const SettledDuplicates answered = settle_duplicates(
            decided, new_ids, ask,
            [&](std::vector<Overlap>& overlaps, const std::string&,
                const std::string&) {
                answer(overlaps);
                return true;
            });
        check_settled(answered, one["ask_decided"]);
        check_left(decided, name, answered);
        removed += answered.removed_old.size() + answered.removed_new.size();

        // Answers given and the window then cancelled: none of them count.
        Project cancelled = fresh(name);
        const SettledDuplicates dropped = settle_duplicates(
            cancelled, new_ids, ask,
            [&](std::vector<Overlap>& overlaps, const std::string&,
                const std::string&) {
                answer(overlaps);
                return false;
            });
        check_settled(dropped, one["ask_cancelled"]);
        check_left(cancelled, name, dropped);
    }
    CHECK(removed > 500);
}

TEST_CASE("Ask hands the pairs over under the names the import gives",
          "[duplicates]") {
    // tests/test_duplicates.py, PairingTest
    Project project;
    project.add_label("car", 100.0, 100.0, -75.0, 42.0, "a", "survey",
                      "C:/survey/a.tif");
    const LabelId added = project
                              .add_label("car", 102.0, 102.0, -75.0, 42.0,
                                         "a", "survey", "C:/survey/a.tif")
                              .id;
    const std::vector<LabelId> new_ids = {added};
    std::vector<std::pair<std::string, std::string>> seen;
    const AskDuplicates keep_the_old = [&](std::vector<Overlap>& overlaps,
                                           const std::string& old_name,
                                           const std::string& new_name) {
        seen.emplace_back(old_name, new_name);
        overlaps[0].keep = kKeepOld;
        return true;
    };
    const DuplicateOptions ask{kAskDuplicates, 10.0};
    const SettledDuplicates named = settle_duplicates(
        project, new_ids, ask, keep_the_old, "Mine", "Theirs");
    CHECK(named.removed_new == new_ids);
    CHECK(named.removed_old.empty());
    CHECK(project.label_count() == 1);

    // Nothing left to pair: nobody is asked.
    const SettledDuplicates again =
        settle_duplicates(project, new_ids, ask, keep_the_old);
    CHECK(again.clause.empty());
    CHECK(seen == std::vector<std::pair<std::string, std::string>>{
                      {"Mine", "Theirs"}});

    const LabelId second = project
                               .add_label("car", 101.0, 100.0, -75.0, 42.0,
                                          "a", "survey", "C:/survey/a.tif")
                               .id;
    const std::vector<LabelId> newer = {second};
    settle_duplicates(project, newer, ask, keep_the_old);
    REQUIRE(seen.size() == 2);
    CHECK(seen[1] == std::pair<std::string, std::string>{"Already here",
                                                         "New"});

    // The default options: the nearer than 10 px new label is dropped.
    const LabelId third = project
                              .add_label("car", 107.0, 100.0, -75.0, 42.0,
                                         "a", "survey", "C:/survey/a.tif")
                              .id;
    const std::vector<LabelId> newest = {third};
    const SettledDuplicates by_default = settle_duplicates(project, newest);
    CHECK(by_default.removed_new == newest);
    CHECK(by_default.clause ==
          "; 1 duplicate dropped, keeping the labels already here");
}

TEST_CASE("A settled import leaves the file the Python app leaves",
          "[duplicates]") {
    const std::string policy =
        GENERATE(std::string("keep_old"), std::string("keep_new"));
    CAPTURE(policy);
    // The first case is the survey's whole import at 10 px.
    const Json& whole = cases()[0];
    REQUIRE(whole["project"].get<std::string>() == "survey");
    REQUIRE(whole["distance"].get<double>() == 10.0);
    Project project = fresh("survey");
    settle_duplicates(project, ids_from(whole["new_ids"]), {policy, 10.0});

    const std::string file = kFixtures + "survey." + policy + ".geolabel";
    Json mine = project_to_json(project);
    const Json theirs = read_json(file);
    std::vector<std::string> differences;
    compare(mine, theirs, CompareOptions{}, differences);
    INFO(joined(differences));
    REQUIRE(differences.empty());
    CHECK(dump_as_python(mine) == read_text(file));
    // A label that went is gone from its object too.
    for (const Json& removed : whole[policy]["removed_new"]) {
        CHECK_FALSE(project.find_label(removed.get<LabelId>()));
    }
    for (const Json& removed : whole[policy]["removed_old"]) {
        CHECK_FALSE(project.find_label(removed.get<LabelId>()));
    }
}

TEST_CASE("The grid finds what comparing every label with every other "
          "finds",
          "[duplicates]") {
    // tests/test_audit_duplicates_scale.py
    const double distance = 10.0;
    const Imported made = imported(300, 300, 4000.0, 1);
    const ImageEntry& image = *made.project.images()[0];
    const std::unordered_set<LabelId> fresh_ids(made.new_ids.begin(),
                                                made.new_ids.end());

    // (new id, distance to the nearest old label) where within reach.
    std::vector<std::pair<LabelId, double>> plain;
    for (const Label& label : image.labels) {
        if (!fresh_ids.contains(label.id)) continue;
        double nearest = std::numeric_limits<double>::infinity();
        for (const Label& old : image.labels) {
            if (fresh_ids.contains(old.id)) continue;
            nearest = std::min(nearest,
                               python_hypot(old.pixel_x - label.pixel_x,
                                            old.pixel_y - label.pixel_y));
        }
        if (nearest <= distance) plain.emplace_back(label.id, nearest);
    }
    std::vector<std::pair<LabelId, double>> found;
    for (const Overlap& overlap :
         find_overlaps(made.project, made.new_ids, distance)) {
        found.emplace_back(overlap.new_id, overlap.distance);
        const Label* old = image.find(overlap.old_id);
        const Label* added = image.find(overlap.new_id);
        REQUIRE(old != nullptr);
        REQUIRE(added != nullptr);
        CHECK_FALSE(fresh_ids.contains(overlap.old_id));
        CHECK(python_hypot(old->pixel_x - added->pixel_x,
                           old->pixel_y - added->pixel_y) ==
              overlap.distance);
    }
    CHECK(found.size() > 30);
    CHECK(found == plain);

    std::vector<ImagePlace> places;
    for (size_t i = 0; i < image.labels.size(); i += 7) {
        places.push_back({image.path, image.labels[i].pixel_x + 3.5,
                          image.labels[i].pixel_y - 6.25});
    }
    places.push_back({"C:/imgs/missing.tif", 1.0, 1.0});
    std::set<LabelId> near;
    for (const Label& label : image.labels) {
        for (const ImagePlace& place : places) {
            if (place.image_path == image.path &&
                python_hypot(label.pixel_x - place.x,
                             label.pixel_y - place.y) <= distance) {
                near.insert(label.id);
            }
        }
    }
    CHECK(near.size() > 50);
    CHECK(nearby_ids(made.project, places, distance) == near);
}

TEST_CASE("A label with no place on its image is no duplicate and hides "
          "none",
          "[duplicates]") {
    // The Python app stops with an error on such a label; here the rest
    // are still paired.
    const double nowhere = std::numeric_limits<double>::quiet_NaN();
    const double far = std::numeric_limits<double>::infinity();
    const std::string path = "C:/survey/a.tif";
    Project project;
    const auto put = [&](double x, double y) {
        return project.add_label("car", x, y, -75.0, 42.0, "a", "survey", path)
            .id;
    };
    put(nowhere, 100.0);                    // met first, and no nearer
    const LabelId old = put(100.0, 100.0);
    put(100.0, far);
    const std::vector<LabelId> new_ids = {put(103.0, 100.0),
                                          put(nowhere, nowhere),
                                          put(-far, 100.0)};
    for (const double distance : {10.0, far}) {
        CAPTURE(distance);
        const std::vector<Overlap> overlaps =
            find_overlaps(project, new_ids, distance);
        REQUIRE(overlaps.size() == 1);
        CHECK(overlaps[0].old_id == old);
        CHECK(overlaps[0].new_id == new_ids[0]);
        CHECK(overlaps[0].distance == 3.0);
    }
    const std::vector<ImagePlace> places = {{path, 100.0, 101.0},
                                            {path, nowhere, 100.0},
                                            {path, 100.0, far}};
    CHECK(nearby_ids(project, places, 10.0) ==
          std::set<LabelId>{old, new_ids[0]});
    // No distance at all finds nothing.
    CHECK(find_overlaps(project, new_ids, nowhere).empty());
    CHECK(nearby_ids(project, places, nowhere).empty());
}

TEST_CASE("Twenty thousand labels on one image are paired in well under "
          "a second",
          "[duplicates]") {
    const double distance = 10.0;
    const Imported made = imported(10000, 10000, 8000.0, 4);

    const auto started = std::chrono::steady_clock::now();
    const std::vector<Overlap> overlaps =
        find_overlaps(made.project, made.new_ids, distance);
    std::chrono::duration<double> took =
        std::chrono::steady_clock::now() - started;

    // Where each paired new label is: the places its import would name.
    std::unordered_set<LabelId> paired;
    for (const Overlap& overlap : overlaps) paired.insert(overlap.new_id);
    std::vector<ImagePlace> places;
    for (const Label& label : made.project.images()[0]->labels) {
        if (paired.contains(label.id)) {
            places.push_back({"C:/imgs/a.tif", label.pixel_x, label.pixel_y});
        }
    }
    const auto named = std::chrono::steady_clock::now();
    const std::set<LabelId> near =
        nearby_ids(made.project, places, distance);
    took += std::chrono::steady_clock::now() - named;

    CHECK(overlaps.size() > 2000);
    CHECK(near.size() >= overlaps.size());
    // Every new label against every old is a hundred million distances,
    // seconds of them; the squares around each new label hold a handful.
    CHECK(took.count() < 1.0);
}
