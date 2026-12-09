// Model Review's Import as one undo step (Session::import_model_review)
// against the Python app's MainWindow._import_model_review: the labels,
// the pairs asked about, the duplicates removed, the notes as the import
// leaves them (a chip whose new label went as a duplicate names the label
// kept, 3.0.0), the status message and the project after, then one Undo
// back to the project before and one Redo on to the project after
// (tests/oracle/make_review_import_step_fixtures.py made the fixture).
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/duplicates.h"
#include "core/json.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/review_import.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "json_compare.h"
#include "review_values.h"
#include "view/session.h"

using namespace geolabeller;
using namespace geolabeller::testing;
using geolabeller::view::Session;

namespace {

const std::string kFixtures =
    std::string(GEOLABELLER_FIXTURES) + "/review_import/";

// Every "at" made "AT": the stamps' clocks differ.
Json without_clock(const Json& value) {
    if (value.is_object()) {
        Json out = Json::object();
        for (const auto& [key, item] : value.items()) {
            out[key] = key == "at" ? Json("AT") : without_clock(item);
        }
        return out;
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) out.push_back(without_clock(item));
        return out;
    }
    return value;
}

// The differences between the session's project and Python's file.
std::string differences_from(const Project& project, const Json& theirs) {
    Json mine = without_clock(project_to_json(project));
    CompareOptions options;
    options.skip_identifiers = true;
    std::vector<std::string> differences;
    compare(mine, without_clock(theirs), options, differences);
    return joined(differences);
}

std::vector<Chip> chips_from(const Json& list) {
    std::vector<Chip> chips;
    for (const Json& one : list) chips.push_back(chip_from(one));
    return chips;
}

std::vector<LabelId> ids(const Json& list) {
    return list.get<std::vector<LabelId>>();
}

void check_outcomes(const VerdictImport& result, const Json& want) {
    REQUIRE(result.outcomes.size() == want.size());
    for (size_t i = 0; i < result.outcomes.size(); ++i) {
        INFO("note " << i);
        CHECK(result.outcomes[i].first == want[i][0].get<std::int64_t>());
        CHECK(result.outcomes[i].second.became == want[i][1]["became"].get<std::string>());
        check_id(result.outcomes[i].second.label_id, want[i][1]["label_id"]);
        CHECK(result.outcomes[i].second.by == want[i][1]["by"].get<std::string>());
    }
}

}  // namespace

TEST_CASE("Model Review's import is Python's and one undo step",
          "[review][session]") {
    const Json all = read_json(kFixtures + "step.json");
    const std::filesystem::path file =
        std::filesystem::path(kFixtures) / all["project"].get<std::string>();
    const std::string source = all["source"].get<std::string>();
    REQUIRE(all["cases"].size() == 28);
    int asked = 0;
    int answered = 0;
    for (size_t n = 0; n < all["cases"].size(); ++n) {
        const Json& one = all["cases"][n];
        INFO("case " << n << ", " << one["policy"].get<std::string>()
                     << " at " << one["distance"].get<double>());
        Settings settings;
        Session session(settings, [](const std::string&) {
            return std::optional<FileHeader>();
        });
        std::string error;
        REQUIRE(session.open_project(file, &error));
        session.set_user(one["stamp"].is_null()
                             ? std::string()
                             : one["stamp"]["by"].get<std::string>());
        session.end_turn();
        const Json before = project_to_json(session.project());

        DuplicateOptions options;
        options.policy = one["policy"].get<std::string>();
        options.distance_px = one["distance"].get<double>();
        const Session::ReviewImported done = session.import_model_review(
            chips_from(one["chips"]), source, options);
        session.end_turn();

        const Json& result = one["result"];
        CHECK(done.result.label_ids == ids(result["label_ids"]));
        CHECK(done.result.changed_ids == ids(result["changed_ids"]));
        CHECK(done.result.removed_ids == ids(result["removed_ids"]));
        CHECK(done.result.as_new_ids == ids(result["as_new_ids"]));
        CHECK(done.result.summary(source) == result["summary"].get<std::string>());

        // The pairs a window was asked about; both of each kept meanwhile.
        if (one["asked"].is_null()) {
            CHECK(done.asked.empty());
        } else {
            ++asked;
            const Json& pairs = one["asked"][2];
            REQUIRE(done.asked.size() == pairs.size());
            for (size_t i = 0; i < pairs.size(); ++i) {
                CHECK(done.asked[i].image_path == pairs[i][0].get<std::string>());
                CHECK(done.asked[i].old_id == pairs[i][1].get<LabelId>());
                CHECK(done.asked[i].new_id == pairs[i][2].get<LabelId>());
            }
        }
        SettledDuplicates settled = done.settled;
        VerdictImport noted = done.result;
        if (!done.asked.empty() && one["answers"].is_array()) {
            // The answers come turns later, from the window: until then
            // the notes are apply_verdicts' own.
            ++answered;
            CHECK(settled.removed_old.empty());
            CHECK(settled.removed_new.empty());
            check_outcomes(noted, result["outcomes"]);
            std::vector<Overlap> answers = done.asked;
            const Json& keeps = one["answers"];
            for (size_t i = 0; i < answers.size(); ++i) {
                answers[i].keep = keeps[i % keeps.size()].get<std::string>();
            }
            settled = session.settle_imported(answers, done.step,
                                              kReviewImportStepName);
            // ...and then name the labels kept, as Ui::import_model_review.
            name_kept_labels(noted, session.project(), answers, settled.removed_new);
            session.end_turn();
        }
        // A standing answer: named in the step itself.
        check_outcomes(noted, one["noted"]);
        CHECK(settled.removed_old == ids(one["removed"][0]));
        CHECK(settled.removed_new == ids(one["removed"][1]));
        CHECK(settled.clause == one["clause"].get<std::string>());
        CHECK("Model review: " + done.result.summary(source) + settled.clause ==
              one["message"].get<std::string>());
        CHECK(differences_from(session.project(), one["after"]).empty());

        // One step, whatever was asked, takes back the import...
        CHECK(session.history().undo_name() == kReviewImportStepName);
        REQUIRE(session.undo());
        // ...all but the label id counter, which only ever rises.
        Json undone = project_to_json(session.project());
        CHECK(undone["_next_id"] == one["after"]["_next_id"]);
        undone["_next_id"] = before["_next_id"];
        CHECK(undone == before);
        CHECK_FALSE(session.history().can_undo());
        REQUIRE(session.redo());
        CHECK(differences_from(session.project(), one["after"]).empty());
    }
    // Both ways through the window were taken.
    CHECK(asked > answered);
    CHECK(answered > 0);
}
