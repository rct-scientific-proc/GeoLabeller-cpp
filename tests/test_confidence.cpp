// Suggest Confidence Ratings: the rules of what is learned from and rated
// (core/confidence_rules.h) and the report table, against the Python
// app's ratings.py and window.py (tests/oracle/
// make_learn_confidence_fixtures.py); the trainer (learn/
// confidence_trainer.h) with stand-ins, as the Python app's TrainerTest
// tries its own; and a real training with ResNet18 on the confidence
// layout (tests/oracle/make_learn_scene_fixtures.py), judged by what it
// gets right.
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/confidence_rules.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "fixture_values.h"
#include "learn/backbone.h"
#include "learn/confidence_trainer.h"
#include "learn_values.h"
#include "raster/chip_store.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

std::string dir() { return learn_fixtures("learn_confidence"); }

const Project& project_named(const std::string& file) {
    static std::map<std::string, std::unique_ptr<Project>> loaded;
    auto& slot = loaded[file];
    if (!slot) {
        slot = std::make_unique<Project>(load_project(from_utf8(dir() + file)));
    }
    return *slot;
}

void check_view(const ConfidenceView& view, const Json& want) {
    CHECK(view.label_id == want[0].get<LabelId>());
    CHECK(view.image_path == want[1].get<std::string>());
    CHECK(same_number(view.pixel_x, number_of(want[2])));
    CHECK(same_number(view.pixel_y, number_of(want[3])));
    CHECK(view.class_name == want[4].get<std::string>());
}

ConfidenceView view_from(const Json& want) {
    return {want[0].get<LabelId>(), want[1].get<std::string>(),
            number_of(want[2]), number_of(want[3]), want[4].get<std::string>()};
}

std::string text_of(const Json& value) {
    return value.is_null() ? std::string() : value.get<std::string>();
}

}  // namespace

TEST_CASE("what a confidence model learns from and rates is the Python "
          "app's", "[learn][confidence]") {
    const Json data = json_file(dir() + "rules.json");
    CHECK(data["min_rated"].get<int>() == kConfidenceMinRated);
    CHECK(data["min_per_rating"].get<int>() == kConfidenceMinPerRating);
    CHECK(data["min_ratings"].get<int>() == kConfidenceMinRatings);
    CHECK(data["chip_px"].get<int>() == kConfidenceChipPx);
    CHECK(data["examples_per_rating"].get<int>() == kConfidenceExamplesPerRating);
    CHECK(data["suggest_batch"].get<int>() == kConfidenceSuggestBatch);
    REQUIRE(data["cases"].size() == 12);
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const Project& project = project_named(c["project"].get<std::string>());
        ConfidenceCorrections corrections;
        for (const Json& k : c["corrections"]) {
            corrections[k[0].get<LabelId>()] = k[1].get<int>();
        }
        const RatedByClass rated = confidence_examples(project, corrections);
        REQUIRE(rated.size() == c["examples"].size());
        for (size_t i = 0; i < rated.size(); ++i) {
            const Json& want = c["examples"][i];
            CHECK(rated[i].first == want[0].get<std::string>());
            REQUIRE(rated[i].second.size() == want[1].size());
            for (size_t k = 0; k < rated[i].second.size(); ++k) {
                check_view(rated[i].second[k].view, want[1][k]);
                CHECK(rated[i].second[k].rating == want[1][k][5].get<int>());
            }
        }
        const WaitingByClass waiting = confidence_unrated(project, corrections);
        REQUIRE(waiting.size() == c["unrated"].size());
        for (size_t i = 0; i < waiting.size(); ++i) {
            const Json& want = c["unrated"][i];
            CHECK(waiting[i].first == want[0].get<std::string>());
            REQUIRE(waiting[i].second.size() == want[1].size());
            for (size_t k = 0; k < waiting[i].second.size(); ++k) {
                check_view(waiting[i].second[k], want[1][k]);
            }
        }
        const auto plans = confidence_plans(rated, waiting);
        REQUIRE(plans.size() == c["plans"].size());
        for (size_t i = 0; i < plans.size(); ++i) {
            const Json& want = c["plans"][i];
            INFO("plan " << want["class"].get<std::string>());
            CHECK(plans[i].class_name == want["class"].get<std::string>());
            std::map<int, int> counts;
            for (const Json& p : want["counts"]) counts[p[0].get<int>()] = p[1].get<int>();
            CHECK(plans[i].counts == counts);
            CHECK(plans[i].unrated == want["unrated"].get<int>());
            CHECK(plans[i].rated() == want["rated"].get<int>());
            CHECK(plans[i].learnable() == want["learnable"].get<std::vector<int>>());
            std::vector<std::pair<int, int>> left_out;
            for (const Json& p : want["left_out"]) {
                left_out.emplace_back(p[0].get<int>(), p[1].get<int>());
            }
            CHECK(plans[i].left_out() == left_out);
            CHECK(plans[i].reason() == text_of(want["reason"]));
        }
        CHECK(confidence_readiness(plans) == text_of(c["readiness"]));
        const Json& prepared = c["prepared"];
        if (prepared.contains("refused")) {
            try {
                prepare_confidence(project, corrections);
                FAIL("prepared");
            } catch (const LearnRefused& e) {
                CHECK(std::string(e.what()) == prepared["refused"].get<std::string>());
            }
        } else {
            const ConfidencePrepared made = prepare_confidence(project, corrections);
            std::vector<LabelId> ids;
            for (const ConfidenceView& v : made.views()) ids.push_back(v.label_id);
            CHECK(ids == prepared["views"].get<std::vector<LabelId>>());
            CHECK(made.n_examples() == prepared["n_examples"].get<int>());
            CHECK(made.plans.size() == plans.size());
        }
    }
}

TEST_CASE("a suggestion stands while its label is as it was suggested for",
          "[learn][confidence]") {
    const Json data = json_file(dir() + "rules.json");
    const Json& still = data["still_open"];
    const Project& project = project_named(still["project"].get<std::string>());
    REQUIRE(still["views"].size() > 400);
    int open = 0;
    for (const Json& v : still["views"]) {
        INFO(v[0].dump());
        const bool got = confidence_still_open(project, view_from(v[0]));
        CHECK(got == v[1].get<bool>());
        open += got ? 1 : 0;
    }
    CHECK(open > 20);

    // Every way it stops standing, and back.
    Project mine = load_project(from_utf8(dir() + "conf_layout.geolabel"));
    const auto waiting = confidence_unrated(mine);
    const ConfidenceView view = waiting.front().second.front();
    REQUIRE(confidence_still_open(mine, view));
    Label* label = mine.find_label(view.label_id).label;
    REQUIRE(label != nullptr);
    label->confidence = 3;
    CHECK_FALSE(confidence_still_open(mine, view));
    label->confidence = 0;
    label->class_name = "buoy";
    CHECK_FALSE(confidence_still_open(mine, view));
    label->class_name = view.class_name;
    label->pixel_x += 9;
    CHECK_FALSE(confidence_still_open(mine, view));
    label->pixel_x -= 9;
    label->review = kReviewRejected;
    CHECK_FALSE(confidence_still_open(mine, view));
    label->review = "";
    CHECK(confidence_still_open(mine, view));
    mine.remove_label(view.label_id);
    CHECK_FALSE(confidence_still_open(mine, view));
}

TEST_CASE("the pieces: capped ratings, describe, within one, the summary, "
          "valid ratings and the report table", "[learn][confidence]") {
    const Json data = json_file(dir() + "pieces.json");
    for (const Json& c : data["capped"]) {
        std::vector<RatedView> rated;
        for (const Json& r : c["ratings"]) {
            RatedView item;
            item.view.label_id = static_cast<LabelId>(rated.size());
            item.rating = r.get<int>();
            rated.push_back(item);
        }
        INFO(rated.size() << " capped at " << c["limit"].get<int>());
        std::vector<LabelId> kept;
        for (const RatedView& r : capped_ratings(rated, c["limit"].get<int>())) {
            kept.push_back(r.view.label_id);
        }
        CHECK(kept == c["kept"].get<std::vector<LabelId>>());
    }
    for (const Json& d : data["describe"]) {
        ConfidenceSuggestion s;
        s.rating = d["rating"].get<int>();
        s.certainty = d["certainty"].get<double>();
        for (const Json& p : d["probabilities"]) {
            s.probabilities.emplace_back(p[0].get<int>(), p[1].get<double>());
        }
        CHECK(s.describe() == d["text"].get<std::string>());
    }
    const auto report_from = [](const Json& want) {
        std::optional<learn::TrainingReport> report;
        if (want.is_null()) return report;
        report.emplace();
        report->classes = want["classes"].get<std::vector<std::string>>();
        report->held_out = want["held_out"].get<int>();
        report->accuracy = number_of(want["accuracy"]);
        for (const Json& t : want["confusion"]) {
            report->confusion[{t[0].get<std::string>(), t[1].get<std::string>()}] =
                t[2].get<int>();
        }
        return report;
    };
    for (const Json& w : data["within_one"]) {
        learn::ConfidenceClassResult result;
        result.report = report_from(w["report"]);
        CHECK(same_number(result.within_one(), number_of(w["within_one"])));
    }
    REQUIRE(data["outcomes"].size() == 4);
    for (const Json& o : data["outcomes"]) {
        learn::ConfidenceOutcome outcome;
        for (const Json& r : o["outcome"]["results"]) {
            learn::ConfidenceClassResult result;
            result.plan.class_name = r["class"].get<std::string>();
            for (const Json& p : r["counts"]) {
                result.plan.counts[p[0].get<int>()] = p[1].get<int>();
            }
            result.plan.unrated = r["unrated"].get<int>();
            result.report = report_from(r["report"]);
            result.failed = r["failed"].get<std::string>();
            result.suggested = r["suggested"].get<std::int64_t>();
            outcome.results.push_back(std::move(result));
        }
        for (int i = 0; i < o["outcome"]["suggestions"].get<int>(); ++i) {
            outcome.suggestions[i] = {};
        }
        CHECK(outcome.summary() == o["summary"].get<std::string>());
        const auto rows = learn::confidence_report_rows(outcome);
        REQUIRE(rows.size() == o["table"].size());
        for (size_t r = 0; r < rows.size(); ++r) {
            for (size_t col = 0; col < 8; ++col) {
                INFO("row " << r << ", column " << col);
                CHECK(rows[r][col] == o["table"][r][col][0].get<std::string>());
                // Centred: the columns between the name and the note.
                CHECK(o["table"][r][col][1].get<bool>() == (col > 0 && col < 7));
            }
        }
    }
    CHECK(learn::kConfidenceReportColumns.size() == 8);
    for (const Json& v : data["valid_rating"]) {
        INFO(v[0].dump());
        CHECK(valid_rating(v[0]) == v[1].get<bool>());
    }
}

// -- the trainer, with stand-ins -----------------------------------------------

namespace {

// confidence_fixture.LABELS: vessel 20 rated 5 (clear), 15 rated 2
// (faint), 3 rated 3, 8 unrated clear and 8 faint; buoy 6 rated 4 and 4
// unrated. ``extra`` more unrated vessels after them.
struct Layout {
    Project project;
    std::vector<std::tuple<std::string, int, double>> made;     // by id - 1
    std::string path;
};

Layout layout(const std::string& path, int extra = 0, int more_fives = 0) {
    Layout out;
    out.path = path;
    std::vector<std::tuple<std::string, int, double>> labels;
    for (int i = 0; i < 20 + more_fives; ++i) labels.emplace_back("vessel", 5, 1.0);
    for (int i = 0; i < 15; ++i) labels.emplace_back("vessel", 2, 0.12);
    for (int i = 0; i < 3; ++i) labels.emplace_back("vessel", 3, 0.5);
    for (int i = 0; i < 8; ++i) labels.emplace_back("vessel", 0, 1.0);
    for (int i = 0; i < 8; ++i) labels.emplace_back("vessel", 0, 0.12);
    for (int i = 0; i < 6; ++i) labels.emplace_back("buoy", 4, 0.8);
    for (int i = 0; i < 4; ++i) labels.emplace_back("buoy", 0, 0.8);
    for (int i = 0; i < extra; ++i) {
        labels.emplace_back("vessel", 0, i % 2 ? 0.12 : 1.0);
    }
    for (size_t i = 0; i < labels.size(); ++i) {
        const auto& [cls, rating, _strength] = labels[i];
        const double x = static_cast<double>(i % 10 * 224 + 112);
        const double y = static_cast<double>(i / 10 * 224 + 112);
        Label& label = out.project.add_label(cls, x, y, -75.0 + i * 1e-5, 42.0,
                                             "survey.tif", "", path);
        label.confidence = rating;
    }
    out.made = labels;
    return out;
}

std::vector<LabelId> ids_of(const Layout& l, const std::string& cls, int rating) {
    std::vector<LabelId> out;
    for (size_t i = 0; i < l.made.size(); ++i) {
        if (std::get<0>(l.made[i]) == cls && std::get<1>(l.made[i]) == rating) {
            out.push_back(static_cast<LabelId>(i + 1));
        }
    }
    return out;
}

// Chips as bright as the blob at their place: a clear one bright, a faint
// one dim. Places by their label's centre.
class BlobSource : public ChipSource {
public:
    std::map<PlaceKey, double> strength;
    std::set<PlaceKey> unreadable;
    std::string unreadable_path;
    std::vector<size_t> asked;
    std::function<bool()> stop_after;

    explicit BlobSource(const Layout& l) {
        for (const auto& image : l.project.images()) {
            for (const Label& label : image->labels) {
                strength[place_key({image->path, label.pixel_x, label.pixel_y})] =
                    std::get<2>(l.made[static_cast<size_t>(label.id - 1)]);
            }
        }
    }

    std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int, const LearnProgress&,
        const LearnStop& stop) override {
        if (stop && stop()) throw LearnCancelled();
        asked.push_back(places.size());
        std::vector<std::optional<ChipBytes>> out;
        for (const ChipPlace& place : places) {
            const PlaceKey key = place_key(place);
            if (unreadable.contains(key) || place.image_path == unreadable_path ||
                !strength.contains(key)) {
                out.emplace_back();
                continue;
            }
            ChipBytes chip(learn::kChipBytes,
                           static_cast<std::uint8_t>(30 + 200 * strength.at(key)));
            out.push_back(std::move(chip));
        }
        return out;
    }
};

// Every feature how bright a chip is, about nought: enough to tell a
// clear blob from a faint one.
class BrightNet : public learn::FeatureNet {
public:
    std::optional<std::vector<float>> features(
        std::span<const std::uint8_t> chips,
        const std::function<bool()>& stop) const override {
        if (stop && stop()) return std::nullopt;
        const size_t n = chips.size() / learn::kChipBytes;
        std::vector<float> out(n * learn::kFeatureCount);
        for (size_t i = 0; i < n; ++i) {
            const float bright =
                static_cast<float>(chips[i * learn::kChipBytes]) / 255.0f - 0.5f;
            std::fill_n(out.begin() + static_cast<std::ptrdiff_t>(i * learn::kFeatureCount),
                        learn::kFeatureCount, bright);
        }
        return out;
    }
};

}  // namespace

TEST_CASE("a model per class that can be learned, suggesting for its "
          "unrated labels", "[learn][confidence]") {
    Layout l = layout("D:/survey/conf.tif");
    BlobSource source(l);
    BrightNet net;
    learn::ConfidenceTrainer trainer(source, net);
    CHECK(trainer.chip_px() == kConfidenceChipPx);
    std::vector<std::string> said;
    const learn::ConfidenceOutcome outcome = trainer.run(
        prepare_confidence(l.project),
        [&](const std::string& text, std::int64_t, std::int64_t) {
            said.push_back(text);
        });
    CHECK(trainer.learners() == 1);                 // vessel alone
    REQUIRE(outcome.results.size() == 2);
    const learn::ConfidenceClassResult& buoy = outcome.results[0];
    const learn::ConfidenceClassResult& vessel = outcome.results[1];
    CHECK(buoy.plan.class_name == "buoy");
    CHECK_FALSE(buoy.report.has_value());
    CHECK(buoy.suggested == 0);
    CHECK(vessel.plan.class_name == "vessel");
    REQUIRE(vessel.report.has_value());
    // Trained on every rating given; 3 has too few and is left out.
    CHECK(vessel.report->classes == std::vector<std::string>{"2", "5"});
    CHECK(vessel.report->left_out ==
          std::vector<std::pair<std::string, int>>{{"3", 3}});
    int trained_on = 0;
    for (const auto& [_c, n] : vessel.report->counts) trained_on += n;
    CHECK(trained_on + vessel.report->held_out == 35);
    CHECK(vessel.suggested == 16);
    CHECK(vessel.report->suggested == 16);
    std::vector<LabelId> got;
    for (const auto& [id, s] : outcome.suggestions) {
        got.push_back(id);
        CHECK((s.rating == 2 || s.rating == 5));
        REQUIRE(s.probabilities.size() == 2);
        CHECK(s.probabilities[0].first == 2);
        CHECK(s.probabilities[1].first == 5);
        // The learner's suggestion is right: bright is 5, dim is 2.
        const double strength = std::get<2>(l.made[static_cast<size_t>(id - 1)]);
        CHECK(s.rating == (strength > 0.5 ? 5 : 2));
    }
    CHECK(got == ids_of(l, "vessel", 0));
    REQUIRE_FALSE(said.empty());
    for (const std::string& text : said) CHECK(text.starts_with("vessel: "));
    CHECK(std::find(said.begin(), said.end(), "vessel: Suggesting") != said.end());
    CHECK(outcome.summary() ==
          "Trained 1 class; 16 labels given a suggested rating.");
    // The suggested labels' pixels are let go; the rated ones are kept for
    // the next training.
    CHECK(trainer.learner_for("vessel").pixels_held() == 35);

    // A second training keeps the class's learner, and reads nothing again.
    const size_t asked = source.asked.size();
    trainer.run(prepare_confidence(l.project));
    CHECK(trainer.learners() == 1);
    CHECK(source.asked.size() == asked + 1);        // the unrated, again
}

TEST_CASE("a class that cannot be read is said, and the rest go on; a "
          "snippet that cannot be read gets no suggestion", "[learn][confidence]") {
    Layout l = layout("D:/survey/conf.tif");
    BlobSource source(l);
    source.unreadable_path = l.path;
    BrightNet net;
    learn::ConfidenceTrainer trainer(source, net);
    const auto outcome = trainer.run(prepare_confidence(l.project));
    CHECK(outcome.results[1].failed.starts_with("Not enough chips could be read"));
    CHECK(outcome.suggestions.empty());
    CHECK(outcome.summary() == "No class was trained.");
    const auto rows = learn::confidence_report_rows(outcome);
    CHECK(rows[1][7] == outcome.results[1].failed);

    BlobSource some(l);
    const LabelId first = ids_of(l, "vessel", 0).front();
    const Label* label = l.project.image_of_label(first)->find(first);
    some.unreadable.insert(place_key({l.path, label->pixel_x, label->pixel_y}));
    learn::ConfidenceTrainer again(some, net);
    const auto partly = again.run(prepare_confidence(l.project));
    CHECK_FALSE(partly.suggestions.contains(first));
    CHECK(partly.results[1].suggested == 15);
    CHECK(partly.suggestions.size() == 15);
}

TEST_CASE("suggestions are made a batch at a time, a stop heard between "
          "batches", "[learn][confidence]") {
    Layout l = layout("D:/survey/conf.tif", 2000);
    BlobSource source(l);
    BrightNet net;
    {
        learn::ConfidenceTrainer trainer(source, net);
        const auto outcome = trainer.run(prepare_confidence(l.project));
        // Training read the 35 rated 2 or 5 (3 has too few to be read), then
        // three batches of the 2,016.
        CHECK(source.asked == std::vector<size_t>{35, 1000, 1000, 16});
        CHECK(outcome.suggestions.size() == 2016);
        CHECK(outcome.results[1].suggested == 2016);
        CHECK(outcome.results[1].report->suggested == 2016);
        CHECK(trainer.learner_for("vessel").pixels_held() == 35);
    }
    source.asked.clear();
    learn::ConfidenceTrainer trainer(source, net);
    CHECK_THROWS_AS(trainer.run(prepare_confidence(l.project), {},
                                [&] { return source.asked.size() >= 2; }),
                    LearnCancelled);
    CHECK(source.asked == std::vector<size_t>{35, 1000});
}

TEST_CASE("a rating's examples are capped evenly", "[learn][confidence]") {
    // 520 rated 5: 500 of them learned from, taken evenly.
    Layout l = layout("D:/survey/conf.tif", 0, 500);
    BlobSource source(l);
    BrightNet net;
    learn::ConfidenceTrainer trainer(source, net);
    const auto outcome = trainer.run(prepare_confidence(l.project));
    const auto& report = *outcome.results[1].report;
    std::map<std::string, int> seen;
    for (const auto& [c, n] : report.counts) seen[c] += n;
    int held_fives = 0;
    for (const auto& [key, n] : report.confusion) {
        if (key.first == "5") held_fives += n;
    }
    CHECK(seen["5"] + held_fives == 500);
    CHECK(report.left_out == std::vector<std::pair<std::string, int>>{{"3", 3}});
    // Read: the capped examples of the ratings learned.
    CHECK(source.asked.front() == 500 + 15);
}

TEST_CASE("a stop ends it", "[learn][confidence]") {
    Layout l = layout("D:/survey/conf.tif");
    BlobSource source(l);
    BrightNet net;
    learn::ConfidenceTrainer trainer(source, net);
    CHECK_THROWS_AS(trainer.run(prepare_confidence(l.project), {},
                                [] { return true; }),
                    LearnCancelled);
}

// -- a real training -------------------------------------------------------------

TEST_CASE("ResNet18 learns the confidence layout: a clear blob a 5, a faint "
          "one a 2", "[learn][confidence][training]") {
    const Json& scenes = learn_scenes();
    const Json& python = scenes["confidence_run"];
    const std::string path = scene_image("confidence");
    Project project;
    std::vector<double> strength;
    for (const Json& label : scenes["confidence_labels"]) {
        Label& made = project.add_label(
            label[0].get<std::string>(), label[3].get<double>(),
            label[4].get<double>(), std::nullopt, std::nullopt, "survey.tif",
            "", path);
        made.confidence = label[1].get<int>();
        strength.push_back(label[2].get<double>());
    }
    std::string error;
    const auto net = learn::Backbone::load(learn::default_model_path(), &error);
    INFO(error);
    REQUIRE(net);
    raster::ChipStore store(work_folder("learn_confidence/store"));
    learn::ConfidenceTrainer trainer(store, *net);
    const learn::ConfidenceOutcome outcome =
        trainer.run(prepare_confidence(project));
    INFO(outcome.summary() << "; the Python app: "
                           << python["summary"].get<std::string>());
    std::vector<LabelId> unrated_vessels;
    for (size_t i = 0; i < strength.size(); ++i) {
        const Json& label = scenes["confidence_labels"][i];
        if (label[0] == "vessel" && label[1] == 0) {
            unrated_vessels.push_back(static_cast<LabelId>(i + 1));
        }
    }
    std::vector<LabelId> suggested;
    std::vector<LabelId> wrong;
    for (const auto& [id, s] : outcome.suggestions) {
        suggested.push_back(id);
        CHECK(s.rating != 3);   // too few examples: never suggested
        if (s.rating != (strength[static_cast<size_t>(id - 1)] > 0.5 ? 5 : 2)) {
            wrong.push_back(id);
        }
    }
    CHECK(suggested == unrated_vessels);
    // The Python app's own test allows one wrong; it got the fixture's.
    CHECK(wrong.size() <= 1);
    CHECK(wrong.size() <= python["wrong"].size() + 1);
    REQUIRE(outcome.results.size() == 2);
    const auto& vessel = outcome.results[1];
    REQUIRE(vessel.report.has_value());
    CHECK(vessel.report->classes == std::vector<std::string>{"2", "5"});
    CHECK(vessel.report->held_out > 0);
    CHECK(vessel.report->held_out ==
          python["results"][1]["report"]["held_out"].get<int>());
    CHECK(vessel.within_one() >= vessel.report->accuracy);
    CHECK(vessel.report->accuracy >= 0.8);
    CHECK_FALSE(outcome.results[0].report.has_value());
    CHECK(outcome.summary() == python["summary"].get<std::string>());
}
