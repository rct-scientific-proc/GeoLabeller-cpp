// Combine Projects, against the Python app's labels.combine_projects and
// the menu action around it (tests/oracle/make_combine_fixtures.py made
// the fixtures by running that action on a stand-in window).
//
// The merge is project_io.h's combine_projects, which copies each image as
// it is where the Python app copies it through its file form: the cases
// here show the two make the same project of projects read from files.
//
// Everything is compared exactly, sentences letter for letter, but for the
// latitude and longitude a label without a ground position is given from
// its image's georeferencing: those go through PROJ, of which the Python
// app's and this build's are two builds, and are compared within 1e-10
// degrees (json_compare.h).
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/combine.h"
#include "core/duplicates.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "json_compare.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/combine/";

const Json& hand_cases() {
    static const Json file = read_json(kFixtures + "cases.json");
    return file["cases"];
}

const Json& pool() {
    static const Json file = read_json(kFixtures + "pool.json");
    return file;
}

const Json& texts() {
    static const Json file = read_json(kFixtures + "texts.json");
    return file;
}

struct Case {
    const Json* expected = nullptr;
    Json first;
    Json second;
    std::string first_name = "first.geolabel";
    std::string second_name = "second.geolabel";
};

Json part(const Json& project, const Json& picked) {
    Json out = project;
    out["images"] = Json::array();
    for (const Json& index : picked) {
        out["images"].push_back(project["images"][index.get<size_t>()]);
    }
    return out;
}

std::vector<Case> all_cases() {
    std::vector<Case> cases;
    for (const Json& one : hand_cases()) {
        Case made;
        made.expected = &one;
        made.first = one["first"];
        made.second = one["second"];
        if (one.contains("first_name")) {
            made.first_name = one["first_name"].get<std::string>();
        }
        if (one.contains("second_name")) {
            made.second_name = one["second_name"].get<std::string>();
        }
        cases.push_back(std::move(made));
    }
    for (const Json& one : pool()["cases"]) {
        Case made;
        made.expected = &one;
        made.first = part(pool()["first"], one["pick"][0]);
        made.second = part(pool()["second"], one["pick"][1]);
        cases.push_back(std::move(made));
    }
    return cases;
}

// Project data without the fields worked out from the georeferencing: the
// fixtures leave them out too.
Json plain(Json data) {
    for (Json& image : data["images"]) {
        for (const char* derived :
             {"corners_wgs84", "geodesic_width_m", "geodesic_height_m"}) {
            image.erase(derived);
        }
        for (Json& label : image["labels"]) label.erase("geodesic_distance");
    }
    return data;
}

Json labels_by_image(const Project& project) {
    Json out = Json::array();
    for (const auto& image : project.images()) {
        Json ids = Json::array();
        for (const Label& label : image->labels) ids.push_back(label.id);
        out.push_back(Json::array({image->path, ids}));
    }
    return out;
}

DuplicateOptions options_of(const Json& run) {
    DuplicateOptions options;
    options.policy = run["policy"].get<std::string>();
    options.distance_px = run["distance"].get<double>();
    return options;
}

// The window that decides each pair, answering as the oracle's did, and
// noting what it was shown.
AskDuplicates asker(const Json& answers, Json& asked) {
    return [&answers, &asked](std::vector<Overlap>& overlaps,
                              const std::string& old_name,
                              const std::string& new_name) {
        Json pairs = Json::array();
        for (const Overlap& overlap : overlaps) {
            pairs.push_back(Json::array(
                {overlap.image_path, overlap.old_id, overlap.new_id}));
        }
        asked = Json::array({old_name, new_name, pairs});
        if (!answers.is_array()) return false;
        for (size_t i = 0; i < overlaps.size(); ++i) {
            overlaps[i].keep = answers[i % answers.size()].get<std::string>();
        }
        return true;
    };
}

std::filesystem::path scratch_folder(const std::string& name) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "geolabeller-tests-combine" /
        from_utf8(name);
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
}

void write_file(const std::filesystem::path& file, const Json& data) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << data.dump();
}

}  // namespace

TEST_CASE("The combine fixtures hold the cases the oracle wrote", "[combine]") {
    CHECK(hand_cases().size() == 7);
    CHECK(pool()["cases"].size() == 8);
    CHECK(texts()["refused"].size() == 3);
}

TEST_CASE("Two projects are merged as the Python app merges them, and "
          "neither is changed",
          "[combine]") {
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        INFO(expected["name"].get<std::string>());
        const Project first = project_from_json(one.first);
        const Project second = project_from_json(one.second);
        const Json first_before = project_to_json(first);
        const Json second_before = project_to_json(second);

        const Project merged = combine_projects(first, second);
        Json mine = plain(project_to_json(merged));
        std::vector<std::string> differences;
        compare(mine, expected["merged"], CompareOptions{}, differences);
        INFO(joined(differences));
        CHECK(differences.empty());

        CHECK(project_to_json(first) == first_before);
        CHECK(project_to_json(second) == second_before);

        // Every label can be found by its id, and the counter is past
        // them all.
        std::set<LabelId> ids;
        for (const auto& image : merged.images()) {
            for (const Label& label : image->labels) {
                ids.insert(label.id);
                CHECK(label.id < merged.next_id);
                CHECK(merged.image_of_label(label.id) == image.get());
            }
        }
        CHECK(ids.size() == merged.label_count());
        CHECK(merged.label_count() ==
              first.label_count() + second.label_count());
    }
}

TEST_CASE("The second project's labels that sit on the first's are settled "
          "by Import Options, and the summary says so",
          "[combine]") {
    size_t asked_times = 0;
    size_t removed = 0;
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        const Project first = project_from_json(one.first);
        const Project second = project_from_json(one.second);
        for (const Json& run : expected["runs"]) {
            INFO(expected["name"].get<std::string>()
                 << " / " << run["policy"].get<std::string>() << " within "
                 << run["distance"].get<double>());
            Json asked;
            const CombinedProjects combined = combine_and_settle(
                first, second, one.first_name, one.second_name,
                options_of(run), asker(run["answers"], asked));

            CHECK(Json(combined.second_ids) == run["second_ids"]);
            CHECK(Json(combined.duplicates.removed_old) == run["removed"][0]);
            CHECK(Json(combined.duplicates.removed_new) == run["removed"][1]);
            CHECK(combined.duplicates.clause ==
                  run["clause"].get<std::string>());
            CHECK(asked == run["asked"]);
            CHECK(run["names"] ==
                  Json::array({one.first_name, one.second_name}));
            CHECK(labels_by_image(combined.project) == run["labels"]);
            if (!asked.is_null()) ++asked_times;
            removed += combined.duplicates.removed_old.size() +
                       combined.duplicates.removed_new.size();

            const std::string saved_as = run["saved_as"].get<std::string>();
            CHECK(combined_file_name(run["output"].get<std::string>()) ==
                  saved_as);
            CHECK(combined_summary(combined.project,
                                   combined.duplicates.clause, saved_as) ==
                  run["summary"].get<std::string>());
            CHECK(combined_status(saved_as) ==
                  run["status"].get<std::string>());
        }
    }
    // The cases do exercise the removal and the window that asks.
    CHECK(asked_times >= 4);
    CHECK(removed > 30);
}

TEST_CASE("The action reads two files and saves the file the Python app "
          "saves",
          "[combine]") {
    size_t saved = 0;
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        const Json& run = expected["runs"][0];
        if (!run.contains("saved")) continue;
        INFO(expected["name"].get<std::string>());
        const std::filesystem::path folder = scratch_folder("action");
        const std::filesystem::path first_file =
            folder / from_utf8(one.first_name);
        const std::filesystem::path second_file =
            folder / from_utf8(one.second_name);
        write_file(first_file, one.first);
        write_file(second_file, one.second);
        const std::filesystem::path output = folder / from_utf8(
            combined_file_name(run["output"].get<std::string>()));

        Json asked;
        const CombineOutcome outcome = combine_project_files(
            first_file, second_file, output, options_of(run),
            asker(run["answers"], asked));
        CHECK(outcome.summary == run["summary"].get<std::string>());
        CHECK(outcome.status == run["status"].get<std::string>());

        Json mine = plain(read_json(to_utf8(output)));
        std::vector<std::string> differences;
        compare(mine, run["saved"], CompareOptions{}, differences);
        INFO(joined(differences));
        CHECK(differences.empty());
        // What was saved is the project handed back.
        CHECK(read_json(to_utf8(output)) ==
              project_to_json(outcome.combined.project));
        ++saved;
        std::filesystem::remove_all(folder);
    }
    CHECK(saved == hand_cases().size());
}

TEST_CASE("The combine action's captions are the Python app's, and so is "
          "what it says of a file it cannot read",
          "[combine]") {
    const Json& all = texts();
    CHECK(all["captions"] ==
          Json::array({kCombineFirstCaption, kCombineSecondCaption,
                       kCombineSaveCaption}));
    CHECK(all["filters"] ==
          Json::array({kCombineOpenFilter, kCombineSaveFilter}));
    CHECK(all["title"] == kCombinedTitle);

    for (const Json& one : all["refused"]) {
        INFO(one["text"].get<std::string>());
        const std::filesystem::path folder = scratch_folder("refused");
        write_file(folder / "first.geolabel", one["first"]);
        write_file(folder / "second.geolabel", one["second"]);
        const std::filesystem::path output = folder / "combined.geolabel";
        std::string why;
        try {
            combine_project_files(folder / "first.geolabel",
                                  folder / "second.geolabel", output);
        } catch (const ProjectFileError& error) {
            why = error.what();
        }
        CHECK(one["title"] == kCombineErrorTitle);
        CHECK(combine_failed_text(why) == one["text"].get<std::string>());
        CHECK_FALSE(std::filesystem::exists(output));
        std::filesystem::remove_all(folder);
    }
}
