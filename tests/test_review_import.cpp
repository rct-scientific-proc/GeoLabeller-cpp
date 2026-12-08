// Model Review's verdicts into the project, and the chips labelled
// already, against the Python app's app/model_review/importer.py and
// labelled.py (tests/oracle/make_review_import_fixtures.py made the
// fixtures).
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/json.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/review_import.h"
#include "core/review_labelled.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "core/tool_settings.h"
#include "fixture_values.h"
#include "json_compare.h"
#include "review_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/review_import/";

const Json& fixture(const std::string& name) {
    static std::map<std::string, Json> files;
    auto found = files.find(name);
    if (found == files.end()) {
        found = files.emplace(name, read_json(kFixtures + name)).first;
    }
    return found->second;
}

Project project_named(const std::string& name) {
    return project_from_json(read_json(kFixtures + name));
}

std::optional<LabelId> optional_id(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return value.get<LabelId>();
}

std::vector<Chip> chips_from(const Json& list) {
    std::vector<Chip> chips;
    for (const Json& one : list) chips.push_back(chip_from(one));
    return chips;
}

void check_result(const VerdictImport& result, const Json& want) {
    CHECK(result.labels_added == want["labels_added"].get<std::int64_t>());
    CHECK(result.ignored == want["ignored"].get<std::int64_t>());
    CHECK(result.skipped == want["skipped"].get<std::int64_t>());
    std::vector<std::pair<std::string, std::int64_t>> classes;
    for (const Json& one : want["classes"]) {
        classes.emplace_back(one[0].get<std::string>(), one[1].get<std::int64_t>());
    }
    CHECK(result.classes == classes);
    CHECK(result.label_ids == want["label_ids"].get<std::vector<LabelId>>());
    CHECK(result.labels_changed == want["labels_changed"].get<std::int64_t>());
    CHECK(result.labels_removed == want["labels_removed"].get<std::int64_t>());
    CHECK(result.labels_moved == want["labels_moved"].get<std::int64_t>());
    CHECK(result.adopted == want["adopted"].get<std::int64_t>());
    CHECK(result.as_new == want["as_new"].get<std::int64_t>());
    CHECK(result.changed_ids == want["changed_ids"].get<std::vector<LabelId>>());
    CHECK(result.removed_ids == want["removed_ids"].get<std::vector<LabelId>>());
    CHECK(result.as_new_ids == want["as_new_ids"].get<std::vector<LabelId>>());
    REQUIRE(result.outcomes.size() == want["outcomes"].size());
    for (size_t i = 0; i < result.outcomes.size(); ++i) {
        INFO("outcome " << i);
        CHECK(result.outcomes[i].first == want["outcomes"][i][0].get<std::int64_t>());
        check_verdict(result.outcomes[i].second, want["outcomes"][i][1]);
    }
    CHECK(result.summary("round3.json") == want["summary"].get<std::string>());
    CHECK(result.summary("") == want["summary_unnamed"].get<std::string>());
}

}  // namespace

TEST_CASE("The labels near a place are Python's, nearest first", "[review]") {
    const Json& cases = fixture("labelled.json");
    const Project project = project_named(cases["project"].get<std::string>());
    REQUIRE(cases["near"].size() == 300);
    for (const Json& one : cases["near"]) {
        const LabelIndex index(project, one["radius"].get<double>());
        INFO(one.dump());
        check_near(index.near(one["path"].get<std::string>(), one["x"].get<double>(),
                              one["y"].get<double>(), optional_id(one["exclude"])),
                   one["found"]);
    }
    for (const Json& one : cases["near_labels"]) {
        INFO(one.dump());
        check_near(near_labels(project, one["path"].get<std::string>(),
                               one["x"].get<double>(), one["y"].get<double>(),
                               one["radius"].get<double>(), optional_id(one["exclude"])),
                   one["found"]);
    }
}

TEST_CASE("Chips are marked labelled already as Python marks them", "[review]") {
    const Json& want = fixture("labelled.json")["mark_near"];
    Project project = project_named(want["project"].get<std::string>());
    std::vector<Chip> chips = chips_from(want["chips"]);
    for (size_t step = 0; step < want["steps"].size(); ++step) {
        INFO("step " << step);
        if (step == 1) project.remove_label(want["geo_a"].get<LabelId>());
        if (step == 2) {
            const ImageEntry* image = project.image("D:/survey/b/plain.tif");
            REQUIRE(image != nullptr);
            project.add_label("rock", 299.0, 300.0, 0.0, 0.0, image->name, image->group,
                              image->path);
        }
        const Json& expected = want["steps"][step];
        CHECK(mark_near(chips, project, 10.0) == expected["changed"].get<bool>());
        for (size_t i = 0; i < chips.size(); ++i) {
            INFO("chip " << i);
            check_near(chips[i].near, expected["near"][i]);
            CHECK(chips[i].labelled_already() == expected["labelled"][i].get<bool>());
        }
    }
}

TEST_CASE("The Import Options distance is the labelled-already distance", "[review]") {
    Settings settings;
    CHECK(default_distance(settings) == import_options(settings).distance_px);
    remember_import_options(settings, {"keep_both", 4.25});
    CHECK(default_distance(settings) == 4.25);
}

TEST_CASE("Verdicts go into the project as Python's import puts them", "[review]") {
    const Json& all = fixture("import.json");
    REQUIRE(all["cases"].size() == 3);
    for (const Json& one : all["cases"]) {
        INFO(one["name"].get<std::string>());
        Project project = project_named(all["project"].get<std::string>());
        const std::vector<Chip> chips = chips_from(one["chips"]);
        const VerdictImport result =
            apply_verdicts(project, chips, "round3.json", one["stamp"]);
        check_result(result, one["result"]);
        Json mine = project_to_json(project);
        const Json theirs = read_json(kFixtures + one["after"].get<std::string>());
        CompareOptions options;
        options.skip_identifiers = true;
        std::vector<std::string> differences;
        compare(mine, theirs, options, differences);
        INFO(joined(differences));
        CHECK(differences.empty());
    }
}

TEST_CASE("An imported label's description is Python's", "[review]") {
    const Json& all = fixture("import.json");
    for (const Json& one : all["description_for"]) {
        const Chip chip = chip_from(one[0]);
        CHECK(description_for(chip, one[1].get<std::string>()) ==
              one[2].get<std::string>());
    }
    for (const Json& one : all["describe"]) {
        INFO(one.dump());
        Label label;
        label.description = one[0].get<std::string>();
        describe_label(label, one[1].get<std::string>());
        CHECK(label.description == one[2].get<std::string>());
    }
}
