// The old Model Review memory a project of formats 5.0 to 5.2 brings
// (Project::model_review), against the Python app's app/labels.py and
// app/reseat.py (tests/oracle/make_review_memory_fixtures.py made the
// fixtures): read as Python reads it and written back until Model Review
// moves it (3.0.0); renamed by Rename Class; both projects' kept by Combine
// Projects; moved by a re-seat; and put back by undo.
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/history.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/python_json.h"
#include "core/reseat.h"
#include "core/review_rules.h"
#include "core/settings.h"
#include "fixture_values.h"
#include "json_compare.h"
#include "review_values.h"
#include "scratch.h"
#include "view/session.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/review_memory/";

const Json& fixture() {
    static const Json data = read_json(kFixtures + "memory.json");
    return data;
}

Project loaded(const std::string& name) {
    return load_project(from_utf8(kFixtures + name));
}

void check_memory(const std::vector<Verdict>& memory, const Json& want) {
    REQUIRE(memory.size() == want.size());
    for (size_t i = 0; i < memory.size(); ++i) {
        INFO("entry " << i);
        check_verdict(memory[i], want[i]);
    }
}

std::optional<FileHeader> header_for(const Json& header) {
    if (header.is_null()) return std::nullopt;
    std::optional<std::array<double, 6>> affine;
    if (!header["affine"].is_null()) {
        affine = std::array<double, 6>{};
        for (size_t i = 0; i < 6; ++i) (*affine)[i] = header["affine"][i].get<double>();
    }
    CrsKey crs;
    if (!header["epsg"].is_null()) crs.epsg = header["epsg"].get<int>();
    return header_of(header["width"].get<int>(), header["height"].get<int>(), affine,
                     crs);
}

std::vector<LabelId> all_labels(const Project& project) {
    std::vector<LabelId> ids;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) ids.push_back(label.id);
    }
    return ids;
}

}  // namespace

TEST_CASE("The old review memory is read as the Python app reads it", "[review]") {
    const Json& load = fixture()["load"];
    // Good entries kept in order; text, numbers, lists and entries short
    // of a field left out; numbers given as text read as numbers.
    const Project project = loaded(load["memory"]["file"].get<std::string>());
    check_memory(project.model_review, load["memory"]["memory"]);
    REQUIRE(project.model_review.size() == 10);

    // Not a list: no memory.
    check_memory(loaded(load["notalist"]["file"].get<std::string>()).model_review,
                 load["notalist"]["memory"]);

    // An infinite label id: Python's OverflowError, which its reader
    // answers with this. (The file spells it Infinity, which json.load
    // reads and load_project's parser refuses before the memory is
    // looked at: the data is given as Python reads it.)
    const std::string file = load["overflow"]["file"].get<std::string>();
    const Json data = python_json_load(file_bytes(kFixtures + file));
    try {
        (void)project_from_json(data);
        FAIL("an infinite label id was read");
    } catch (const ProjectFileError& error) {
        CHECK(std::string(error.what()) == load["overflow"]["error"].get<std::string>());
    }
    CHECK_THROWS_AS(loaded(file), ProjectFileError);
}

std::vector<std::string> keys_of(const Json& data) {
    std::vector<std::string> keys;
    for (const auto& [key, value] : data.items()) keys.push_back(key);
    return keys;
}

TEST_CASE("The old review memory is written back until it is moved", "[review]") {
    // The memory is kept until it is moved. Until 3.0.0 it was never
    // written, and a project saved before its review file was opened lost
    // it. It took no format number of its own: the entry is where 5.2
    // wrote it.
    const Json& load = fixture()["load"];
    Project project = loaded("memory.geolabel");
    REQUIRE(project.model_review.size() == 10);
    Json data = project_to_json(project);
    CHECK(keys_of(data) == load["kept"]["keys"].get<std::vector<std::string>>());
    CHECK(data["version"] == load["kept"]["version"]);
    const std::string kept = load["kept"]["file"].get<std::string>();
    std::vector<std::string> differences;
    compare(data, read_json(kFixtures + kept), CompareOptions{}, differences);
    INFO(joined(differences));
    CHECK(differences.empty());
    check_memory(loaded(kept).model_review, load["kept"]["memory"]);

    // Through a save of its own, and a second.
    const std::filesystem::path folder = scratch_root() / "review_memory_kept";
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "kept.geolabel";
    (void)save_project(project, file);
    Project again = load_project(file);
    CHECK(again.model_review == project.model_review);
    (void)save_project(again, file);
    CHECK(load_project(file).model_review == project.model_review);

    // All of it moved: no entry at all.
    project.model_review.clear();
    CHECK(keys_of(project_to_json(project)) ==
          load["emptied"]["keys"].get<std::vector<std::string>>());
}

TEST_CASE("Moving the old memory out is a change to the project", "[review][session]") {
    // What the review window does once the file holds the notes
    // (Session::drop_review_memory): the title says so, and closing asks.
    Settings settings;
    view::Session session(settings, [](const std::string&) {
        return std::optional<FileHeader>();
    });
    std::string error;
    REQUIRE(session.open_project(std::filesystem::path(kFixtures) / "memory.geolabel", &error));
    session.end_turn();
    REQUIRE_FALSE(session.has_unsaved_changes());
    const std::vector<Verdict> before = session.project().model_review;
    REQUIRE(before.size() == 10);

    // Nothing the file holds: nothing goes, nothing changed.
    MigratedMemory nothing;
    nothing.moving = {{3, 1}};
    CHECK(session.drop_review_memory(nothing, false) == 0);
    CHECK_FALSE(session.has_unsaved_changes());

    // Held already, and moved and written: those go.
    MigratedMemory migrated;
    migrated.held = {4};
    migrated.moving = {{7, 0}, {2, 2}};
    CHECK(session.drop_review_memory(migrated, true) == 3);
    const std::vector<Verdict>& after = session.project().model_review;
    REQUIRE(after.size() == 7);
    CHECK(after[0] == before[1]);
    CHECK(after[1] == before[3]);
    CHECK(after[2] == before[5]);
    CHECK(session.has_unsaved_changes());
    CHECK(session.title().ends_with("*"));
}

TEST_CASE("Rename Class renames what the memory's chips became", "[review]") {
    Project project = loaded("memory.geolabel");
    for (const Json& step : fixture()["rename"]) {
        const std::string old_name = step["old"].get<std::string>();
        const std::string new_name = step["new"].get<std::string>();
        INFO(old_name << " -> " << new_name);
        CHECK(project.rename_class(old_name, new_name) == step["count"].get<int>());
        CHECK(project.classes == step["classes"].get<std::vector<std::string>>());
        check_memory(project.model_review, step["memory"]);
    }
}

TEST_CASE("Combine Projects keeps both memories, the second's label ids shifted",
          "[review]") {
    const Json& want = fixture()["combine"];
    const Project first = loaded(want["first"].get<std::string>());
    const Project second = loaded(want["second"].get<std::string>());
    const std::vector<Verdict> first_before = first.model_review;
    const Project combined = combine_projects(first, second);
    check_memory(combined.model_review, want["memory"]);
    // Neither project changed.
    CHECK(first.model_review == first_before);
    check_memory(second.model_review, want["second_memory"]);
}

TEST_CASE("A re-seat moves the image's memory with it, as the Python app does",
          "[review]") {
    const Json& cases = fixture()["reseat"];
    REQUIRE(cases.size() == 7);
    for (const Json& one : cases) {
        INFO(one["name"].get<std::string>());
        Project project = loaded("memory.geolabel");
        const ImageEntry* image = project.image(one["path"].get<std::string>());
        REQUIRE(image != nullptr);
        ReseatPlan plan = plan_reseat(*image, header_for(one["header"]));
        if (one["decline"].get<bool>()) plan.decline();
        CHECK(std::string(reseat_kind_name(plan.kind)) == one["kind"].get<std::string>());
        plan.memory_moved = apply_reseat(project, plan);
        CHECK(plan.memory_moved == one["memory_moved"].get<std::int64_t>());
        CHECK(plan.describe() == one["describe"].get<std::string>());
        check_memory(project.model_review, one["memory"]);
    }
}

TEST_CASE("Undo puts the old memory back after a rename and a re-seat",
          "[review][history]") {
    Project project = loaded("memory.geolabel");
    const std::vector<Verdict> opened = project.model_review;
    EditHistory history;

    history.edit(project, "Rename class",
                 {.labels = all_labels(project),
                  .lists = {ProjectList::Classes, ProjectList::ModelReview}},
                 [&] { project.rename_class("vessel", "ship"); });
    const std::vector<Verdict> renamed = project.model_review;
    REQUIRE(renamed != opened);
    REQUIRE(history.undo(project));
    CHECK(project.model_review == opened);
    REQUIRE(history.redo(project));
    CHECK(project.model_review == renamed);

    const Json& shift = fixture()["reseat"][0];
    REQUIRE(shift["name"] == "shift");
    const std::string path = shift["path"].get<std::string>();
    const ImageEntry* image = project.image(path);
    REQUIRE(image != nullptr);
    const ReseatPlan plan = plan_reseat(*image, header_for(shift["header"]));
    std::vector<LabelId> labels;
    for (const Label& label : image->labels) labels.push_back(label.id);
    history.edit(project, "Re-seat labels",
                 {.labels = labels, .images = {path}, .lists = {ProjectList::ModelReview}},
                 [&] { (void)apply_reseat(project, plan); });
    const std::vector<Verdict> moved = project.model_review;
    REQUIRE(moved != renamed);
    REQUIRE(history.undo(project));
    CHECK(project.model_review == renamed);
    REQUIRE(history.undo(project));
    CHECK(project.model_review == opened);
    REQUIRE(history.redo(project));
    REQUIRE(history.redo(project));
    CHECK(project.model_review == moved);

    // A step that does not name the list does not touch it on undo.
    history.edit(project, "Remove label", {.labels = {labels.front()}},
                 [&] { project.remove_label(labels.front()); });
    project.model_review.clear();
    REQUIRE(history.undo(project));
    CHECK(project.model_review.empty());
}
