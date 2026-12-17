// Import Ground Truth, against the Python app's app/gt_import.py and the
// menu action around it (tests/oracle/make_gt_import_fixtures.py made the
// fixtures by running that action on a stand-in window).
//
// Everything is compared exactly, sentences letter for letter, but for
// what went through PROJ: a label put by ground position passes through
// two transforms, and the Python app's PROJ and this build's are two
// builds of it. Such a pixel position is compared within a millionth of a
// pixel, and a latitude or longitude worked out from a pixel within 1e-10
// degrees (a hundredth of a millimetre).
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/duplicates.h"
#include "core/file_header.h"
#include "core/gt_import.h"
#include "core/history.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "exactly.h"
#include "json_compare.h"
#include "scratch.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using Catch::Matchers::WithinAbs;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/gt_import/";

constexpr double kPixelTolerance = 1e-6;
constexpr double kDegreeTolerance = 1e-10;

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

// -- the files an import may read, from a case's table ------------------------

HeaderReader reader_of(const Json& table) {
    std::map<std::string, FileHeader> files;
    if (table.is_object()) {
        for (const auto& [path, value] : table.items()) {
            FileHeader header;
            header.width = value["width"].get<int>();
            header.height = value["height"].get<int>();
            if (!value["affine"].is_null()) {
                header.affine = value["affine"].get<std::array<double, 6>>();
            }
            if (const Json& crs = value["crs"]; crs.is_object()) {
                if (crs.contains("epsg")) {
                    header.crs.epsg = crs["epsg"].get<int>();
                } else {
                    header.crs.wkt = crs["wkt"].get<std::string>();
                }
            }
            files[path] = header;
        }
    }
    return [files](const std::string& path) -> std::optional<FileHeader> {
        const auto found = files.find(path);
        if (found == files.end()) return std::nullopt;
        return found->second;
    };
}

// -- a case: two projects, the files, and what the Python app made of them -----

struct Case {
    const Json* expected = nullptr;
    Json current;
    Json gt;
    Json headers;
    Json headers_at_apply;
    std::string source = "gt.json";
    std::optional<LabelId> next_id;

    Project current_project() const {
        Project project = project_from_json(current);
        // A counter the file could not hold: set after the load, as the
        // oracle did.
        if (next_id) project.next_id = *next_id;
        return project;
    }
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
        made.current = one["current"];
        made.gt = one["gt"];
        if (one.contains("headers")) made.headers = one["headers"];
        made.headers_at_apply = one.contains("headers_at_apply")
                                    ? one["headers_at_apply"]
                                    : made.headers;
        if (one.contains("source")) {
            made.source = one["source"].get<std::string>();
        }
        if (one.contains("next_id")) {
            made.next_id = one["next_id"].get<LabelId>();
        }
        cases.push_back(std::move(made));
    }
    for (const Json& one : pool()["cases"]) {
        Case made;
        made.expected = &one;
        made.current = part(pool()["current"], one["pick"][0]);
        made.gt = part(pool()["gt"], one["pick"][1]);
        made.headers = pool()["headers"];
        made.headers_at_apply = made.headers;
        cases.push_back(std::move(made));
    }
    return cases;
}

// An image as its file holds it, without the fields worked out from the
// georeferencing: the fixtures leave them out too.
Json plain_image(const ImageEntry& image) {
    Json data = image_to_json(image);
    for (const char* derived :
         {"corners_wgs84", "geodesic_width_m", "geodesic_height_m"}) {
        data.erase(derived);
    }
    for (Json& label : data["labels"]) label.erase("geodesic_distance");
    return data;
}

// The whole project as it would be saved, without the label counter: an
// undo never lowers it.
Json content(const Project& project) {
    Json data = project_to_json(project);
    data.erase("_next_id");
    return data;
}

Json size_json(const std::optional<ImageSize>& size) {
    if (!size) return nullptr;
    return Json::array({size->width, size->height});
}

Json matches_json(const ImportPlan& plan) {
    Json out = Json::array();
    for (const ImageMatch& match : plan.matches) {
        Json one = Json::array();
        one.push_back(match.gt_path);
        one.push_back(match.labels);
        one.push_back(match_status_text(match.status));
        one.push_back(match.local_path ? Json(*match.local_path) : Json());
        one.push_back(match.note);
        one.push_back(match.new_labels);
        one.push_back(size_json(match.gt_size));
        one.push_back(size_json(match.local_size));
        one.push_back(match.masks_left_out);
        one.push_back(match.name());
        one.push_back(match.scale());
        out.push_back(std::move(one));
    }
    return out;
}

Json rows_json(const std::vector<ImportRow>& rows) {
    Json out = Json::array();
    for (const ImportRow& row : rows) {
        out.push_back(Json::array({row.image, row.result, row.labels,
                                   row.where, row.image_tooltip}));
    }
    return out;
}

Json result_json(const ImportResult& result) {
    return Json::array({result.images, result.labels_added, result.duplicates,
                        result.left_out, result.classes_added,
                        result.rescaled_images, result.masks_left_out,
                        result.label_ids});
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

void check_optional(const std::optional<double>& mine, const Json& theirs,
                    double tolerance) {
    if (theirs.is_null()) {
        CHECK_FALSE(mine.has_value());
        return;
    }
    REQUIRE(mine.has_value());
    if (tolerance == 0.0) {
        CHECK_THAT(*mine, IsExactly(theirs.get<double>()));
    } else {
        CHECK_THAT(*mine, WithinAbs(theirs.get<double>(), tolerance));
    }
}

// Where apply_import put each label: [id, x, y, lat, lon, pixel angle,
// how], how being 0 for a label copied as it is, 1 for one put by
// fraction of the image, 2 for one put by ground position.
void check_placed(Project& project, const Json& placed) {
    for (const Json& one : placed) {
        const LabelId id = one[0].get<LabelId>();
        INFO("label " << id);
        const Project::Found found = project.find_label(id);
        REQUIRE(found);
        const int how = one[6].get<int>();
        const Label& label = *found.label;
        if (how == 2) {
            CHECK_THAT(label.pixel_x,
                       WithinAbs(one[1].get<double>(), kPixelTolerance));
            CHECK_THAT(label.pixel_y,
                       WithinAbs(one[2].get<double>(), kPixelTolerance));
        } else {
            CHECK_THAT(label.pixel_x, IsExactly(one[1].get<double>()));
            CHECK_THAT(label.pixel_y, IsExactly(one[2].get<double>()));
        }
        const double degrees = how == 0 ? 0.0 : kDegreeTolerance;
        check_optional(label.lat, one[3], degrees);
        check_optional(label.lon, one[4], degrees);
        check_optional(label.orientation_px_rad, one[5], 0.0);
    }
}

// Pixel positions that went through PROJ, brought to the Python app's
// where they are within the tolerance, so that the comparison after sees
// only real differences.
void soften(Json& mine, const Json& theirs, const std::set<LabelId>& by_ground) {
    if (!mine["labels"].is_array() || !theirs["labels"].is_array() ||
        mine["labels"].size() != theirs["labels"].size()) {
        return;
    }
    const double width =
        std::max(1.0, theirs["original_width"].get<double>());
    const double height =
        std::max(1.0, theirs["original_height"].get<double>());
    for (size_t i = 0; i < mine["labels"].size(); ++i) {
        Json& label = mine["labels"][i];
        const Json& other = theirs["labels"][i];
        if (label["id"] != other["id"] ||
            by_ground.count(label["id"].get<LabelId>()) == 0) {
            continue;
        }
        if (std::abs(label["pixel_x"].get<double>() -
                     other["pixel_x"].get<double>()) * width <=
            kPixelTolerance) {
            label["pixel_x"] = other["pixel_x"];
        }
        if (std::abs(label["pixel_y"].get<double>() -
                     other["pixel_y"].get<double>()) * height <=
            kPixelTolerance) {
            label["pixel_y"] = other["pixel_y"];
        }
    }
}

std::set<LabelId> put_by_ground(const Json& placed) {
    std::set<LabelId> ids;
    for (const Json& one : placed) {
        if (one[6].get<int>() == 2) ids.insert(one[0].get<LabelId>());
    }
    return ids;
}

Json lists_json(const std::vector<ProjectList>& lists) {
    Json out = Json::array();
    for (const ProjectList list : lists) {
        switch (list) {
            case ProjectList::Classes: out.push_back("classes"); break;
            case ProjectList::Descriptions: out.push_back("descriptions"); break;
            case ProjectList::MaskNames: out.push_back("mask_names"); break;
            case ProjectList::Waypoints: out.push_back("waypoints"); break;
            case ProjectList::NextWaypointId:
                out.push_back("next_waypoint_id");
                break;
            // An import has no business with it: named, so that one which
            // touched it would differ from the Python app's list.
            case ProjectList::ModelReview: out.push_back("model_review"); break;
        }
    }
    return out;
}

// The record of an image an import can change, for telling whether it did.
Json record_json(const ImageEntry& image) {
    Json data = plain_image(image);
    data.erase("labels");
    return data;
}

std::filesystem::path scratch_file(const std::string& name) {
    const std::filesystem::path folder =
        scratch_root() / "gt-import";
    std::filesystem::create_directories(folder);
    return folder / from_utf8(name);
}

}  // namespace

TEST_CASE("The ground truth fixtures hold the cases the oracle wrote",
          "[gt_import]") {
    CHECK(hand_cases().size() == 12);
    CHECK(pool()["cases"].size() == 40);
    CHECK(texts()["plans"].size() == 23);
    CHECK(texts()["messages"].size() == 60);
}

TEST_CASE("A plan matches each image of the ground truth as the Python app "
          "does, and changes nothing",
          "[gt_import]") {
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        INFO(expected["name"].get<std::string>());
        const Project current = one.current_project();
        const Project gt = project_from_json(one.gt);
        const Json current_before = project_to_json(current);
        const Json gt_before = project_to_json(gt);

        const ImportPlan plan = plan_import(current, gt, reader_of(one.headers));
        CHECK(matches_json(plan) == expected["plan"]["matches"]);
        const Json counts = Json::array(
            {plan.new_labels(), plan.duplicate_labels(),
             plan.left_out_labels(), plan.rescaled().size(),
             plan.masks_left_out(), plan.image_updates(current)});
        CHECK(counts == expected["plan"]["counts"]);
        CHECK(plan.gt == &gt);

        CHECK(project_to_json(current) == current_before);
        CHECK(project_to_json(gt) == gt_before);
    }
}

TEST_CASE("The preview says of a plan what the Python app's window says",
          "[gt_import]") {
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        INFO(expected["name"].get<std::string>());
        const Project current = one.current_project();
        const Project gt = project_from_json(one.gt);
        const ImportPlan plan = plan_import(current, gt, reader_of(one.headers));
        CHECK(import_summary(plan, one.source) ==
              expected["summary"].get<std::string>());
        CHECK(rows_json(import_rows(plan)) == expected["rows"]);
        CHECK(can_import(plan, current) == expected["can_import"].get<bool>());
    }
}

TEST_CASE("The labels of a plan are added where and as the Python app adds "
          "them",
          "[gt_import]") {
    WINDOWS_MATHS();
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        const Project gt = project_from_json(one.gt);
        const Json gt_before = project_to_json(gt);
        // The result does not depend on Import Options: the first run's.
        const Json& run = expected["runs"][0];
        INFO(expected["name"].get<std::string>());

        Project current = one.current_project();
        const ImportPlan plan = plan_import(current, gt, reader_of(one.headers));
        std::map<std::string, Json> records;
        for (const auto& image : current.images()) {
            records[image->path] = record_json(*image);
        }
        const std::vector<std::string> descriptions = current.descriptions;
        const std::vector<std::string> mask_names = current.mask_names;

        const ImportResult result =
            apply_import(current, plan, reader_of(one.headers_at_apply));
        CHECK(result_json(result) == run["result"]);
        check_placed(current, run["placed"]);
        CHECK(project_to_json(gt) == gt_before);

        // What the result says changed beside the labels is what did.
        std::vector<std::string> changed;
        for (const auto& image : current.images()) {
            if (record_json(*image) != records[image->path]) {
                changed.push_back(image->path);
            }
        }
        std::vector<std::string> reported = result.images_changed;
        std::sort(changed.begin(), changed.end());
        std::sort(reported.begin(), reported.end());
        CHECK(reported == changed);
        CHECK(result.descriptions_changed ==
              (current.descriptions != descriptions));
        CHECK(result.mask_names_changed == (current.mask_names != mask_names));

        // Every id is in use once, and the counter is past them all.
        std::set<LabelId> ids;
        size_t labels = 0;
        for (const auto& image : current.images()) {
            for (const Label& label : image->labels) {
                ids.insert(label.id);
                ++labels;
                CHECK(label.id < current.next_id);
                CHECK(current.image_of_label(label.id) == image.get());
            }
        }
        CHECK(ids.size() == labels);
    }
}

TEST_CASE("The whole import - labels, duplicates settled, message - leaves "
          "the project the Python app leaves, and is one step to undo",
          "[gt_import]") {
    WINDOWS_MATHS();
    size_t steps = 0;
    size_t asked_times = 0;
    for (const Case& one : all_cases()) {
        const Json& expected = *one.expected;
        const Project gt = project_from_json(one.gt);
        for (const Json& run : expected["runs"]) {
            INFO(expected["name"].get<std::string>()
                 << " / " << run["policy"].get<std::string>() << " within "
                 << run["distance"].get<double>());
            Project current = one.current_project();
            const ImportPlan plan =
                plan_import(current, gt, reader_of(one.headers));

            // What the window gives the undo step.
            const EditScope scope = import_edit_scope(plan);
            const Json& recorded = run["recorded"];
            CHECK(recorded["name"] == kImportStepName);
            CHECK(scope.all_labels == recorded["all_labels"].get<bool>());
            CHECK(Json(scope.images) == recorded["images"]);
            CHECK(lists_json(scope.lists) == recorded["lists"]);
            CHECK(scope.labels.empty());
            CHECK_FALSE(scope.coalesce.has_value());

            const Json before = content(current);
            std::map<std::string, Json> untouched;
            for (const auto& image : current.images()) {
                untouched[image->path] = plain_image(*image);
            }
            for (const std::string& path : scope.images) untouched.erase(path);

            Json asked;
            ImportOutcome outcome;
            EditHistory history;
            const bool stepped = history.edit(
                current, kImportStepName, scope, [&] {
                    outcome = import_ground_truth(
                        current, plan, one.source, options_of(run),
                        asker(run["answers"], asked),
                        reader_of(one.headers_at_apply));
                });

            CHECK(result_json(outcome.result) == run["result"]);
            CHECK(Json(outcome.duplicates.removed_old) == run["removed"][0]);
            CHECK(Json(outcome.duplicates.removed_new) == run["removed"][1]);
            CHECK(outcome.duplicates.clause == run["clause"].get<std::string>());
            CHECK(outcome.message == run["message"].get<std::string>());
            CHECK(asked == run["asked"]);
            if (!asked.is_null()) ++asked_times;

            // The images the import may touch, as the Python app left them.
            const Json& after = run["after"];
            const std::set<LabelId> by_ground = put_by_ground(run["placed"]);
            REQUIRE(after["images"].size() ==
                    std::set<std::string>(scope.images.begin(),
                                          scope.images.end()).size());
            for (const Json& theirs : after["images"]) {
                const std::string path = theirs["path"].get<std::string>();
                const ImageEntry* image = current.image(path);
                REQUIRE(image != nullptr);
                Json mine = plain_image(*image);
                soften(mine, theirs, by_ground);
                std::vector<std::string> differences;
                compare(mine, theirs, CompareOptions{}, differences, path);
                INFO(joined(differences));
                CHECK(differences.empty());
            }
            CHECK(Json(current.classes) == after["classes"]);
            CHECK(Json(current.descriptions) == after["descriptions"]);
            CHECK(Json(current.mask_names) == after["mask_names"]);
            CHECK(current.next_id == after["next_id"].get<LabelId>());
            // And no other image.
            for (const auto& [path, was] : untouched) {
                INFO(path);
                REQUIRE(current.image(path) != nullptr);
                CHECK(plain_image(*current.image(path)) == was);
            }
            CHECK(current.waypoints.empty());

            // One step: undone, the project is what it was; redone, what
            // the import made of it.
            const Json imported = project_to_json(current);
            const Json imported_content = content(current);
            CHECK(stepped == (imported_content != before));
            if (!stepped) {
                CHECK_FALSE(history.can_undo());
                continue;
            }
            ++steps;
            CHECK(history.undo_name() == kImportStepName);
            REQUIRE(history.undo(current) != nullptr);
            CHECK(content(current) == before);
            CHECK(current.next_id == imported["_next_id"].get<LabelId>());
            REQUIRE(history.redo(current) != nullptr);
            CHECK(project_to_json(current) == imported);
            REQUIRE(history.undo(current) != nullptr);
            CHECK(content(current) == before);
        }
    }
    // The cases do exercise the step and the window that asks.
    CHECK(steps > 40);
    CHECK(asked_times >= 3);
}

TEST_CASE("Asked for a decision with no window to ask, both of every pair "
          "are kept",
          "[gt_import]") {
    const Json& one = hand_cases().back();
    REQUIRE(one["runs"].size() == 8);
    const Json& kept_both = one["runs"][2];
    REQUIRE(kept_both["policy"] == kKeepBoth);
    Project current = project_from_json(one["current"]);
    const Project gt = project_from_json(one["gt"]);
    const ImportPlan plan = plan_import(current, gt);
    DuplicateOptions options;
    options.policy = kAskDuplicates;
    const ImportOutcome outcome = import_ground_truth(
        current, plan, one["source"].get<std::string>(), options);
    CHECK(outcome.duplicates.removed_old.empty());
    CHECK(outcome.duplicates.removed_new.empty());
    CHECK(outcome.message == kept_both["message"].get<std::string>());
}

TEST_CASE("A plan outlived by its images imports what is still there",
          "[gt_import]") {
    const Json& one = hand_cases()[1];
    Project current = project_from_json(one["current"]);
    const Project gt = project_from_json(one["gt"]);
    const ImportPlan plan = plan_import(current, gt);
    REQUIRE(plan.matched().size() == 3);
    const std::string gone = *plan.matched()[0]->local_path;
    const size_t on_gone = plan.matched()[0]->new_labels;
    REQUIRE(on_gone > 0);
    const size_t labels = current.label_count() -
                          current.image(gone)->labels.size();
    current.remove_image(gone);

    CHECK(plan.image_updates(current) <= 2);
    const ImportResult result = apply_import(current, plan);
    CHECK(result.images == 2);
    CHECK(result.labels_added == plan.new_labels() - on_gone - 1);
    CHECK(current.label_count() == labels + result.labels_added);
    CHECK_FALSE(current.has_image(gone));
}

TEST_CASE("A preview is worded as the Python app words it, whatever the "
          "plan holds",
          "[gt_import]") {
    for (const Json& one : texts()["plans"]) {
        ImportPlan plan;
        for (const Json& data : one["matches"]) {
            ImageMatch match;
            match.gt_path = data[0].get<std::string>();
            match.labels = data[1].get<size_t>();
            const std::string status = data[2].get<std::string>();
            for (const MatchStatus known :
                 {MatchStatus::Matched, MatchStatus::NotLoaded,
                  MatchStatus::Mismatch, MatchStatus::Ambiguous}) {
                if (status == match_status_text(known)) match.status = known;
            }
            REQUIRE(status == match_status_text(match.status));
            if (!data[3].is_null()) match.local_path = data[3].get<std::string>();
            match.note = data[4].get<std::string>();
            match.new_labels = data[5].get<size_t>();
            if (!data[6].is_null()) {
                match.gt_size = ImageSize{data[6][0].get<int>(),
                                          data[6][1].get<int>()};
                match.local_size = ImageSize{data[7][0].get<int>(),
                                             data[7][1].get<int>()};
            }
            match.masks_left_out = data[8].get<size_t>();
            plan.matches.push_back(std::move(match));
        }
        const std::string source = one["source"].get<std::string>();
        INFO(one["matches"].dump());
        CHECK(import_summary(plan, source) == one["summary"].get<std::string>());
        CHECK(rows_json(import_rows(plan)) == one["rows"]);
    }
}

TEST_CASE("The status message is worded as the Python app words it",
          "[gt_import]") {
    for (const Json& one : texts()["messages"]) {
        ImportResult result;
        result.labels_added = one[0].get<size_t>();
        result.images = one[1].get<size_t>();
        result.duplicates = one[2].get<size_t>();
        result.left_out = one[3].get<size_t>();
        result.rescaled_images = one[4].get<size_t>();
        result.masks_left_out = one[5].get<size_t>();
        INFO(one.dump());
        CHECK(import_message(result, one[7].get<std::string>(),
                             one[6].get<std::string>()) ==
              one[8].get<std::string>());
    }
}

TEST_CASE("The action's titles, captions and refusals are the Python app's",
          "[gt_import]") {
    const Json& all = texts();
    CHECK(all["title"] == kImportTitle);
    CHECK(all["file_caption"] == kImportTitle);
    CHECK(all["file_filter"] == kImportFileFilter);
    CHECK(all["button"] == kImportButton);
    CHECK(all["columns"] == Json(kImportColumns));
    CHECK(all["statuses"] ==
          Json::array({match_status_text(MatchStatus::Matched),
                       match_status_text(MatchStatus::NotLoaded),
                       match_status_text(MatchStatus::Mismatch),
                       match_status_text(MatchStatus::Ambiguous)}));
    CHECK(all["rescaled"] == kFoundOtherResolution);

    CHECK(all["no_images"][0] == kImportTitle);
    CHECK(all["no_images"][1] == import_no_images_text());
    CHECK(all["no_labels"][1] == kImportTitle);
    CHECK(all["no_labels"][2] ==
          import_no_labels_text(all["no_labels"][0].get<std::string>()));
    for (const Json& one : all["unreadable"]) {
        CHECK(import_unreadable_text(one[0].get<std::string>(),
                                     one[1].get<std::string>()) ==
              one[2].get<std::string>());
    }
}

TEST_CASE("A file the reader refuses is refused in the Python app's words",
          "[gt_import]") {
    for (const Json& one : texts()["refused"]) {
        const std::string name = one["name"].get<std::string>();
        INFO(name);
        const std::filesystem::path file = scratch_file(name);
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << one["file"].dump();
        }
        std::string why;
        try {
            load_project(file);
        } catch (const ProjectFileError& error) {
            why = error.what();
        }
        CHECK(one["title"] == kImportTitle);
        CHECK(import_unreadable_text(name, why) ==
              one["text"].get<std::string>());
        std::filesystem::remove(file);
    }
}
