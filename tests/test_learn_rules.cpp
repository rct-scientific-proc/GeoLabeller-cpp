// The learning's rules against the Python app's (tests/oracle/
// make_learn_rules_fixtures.py): Python's and numpy's random streams, the
// examples gathered from a review and a project, the classes, the
// hold-out split and the class weights, the report and every text the
// Results window shows.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/learn_examples.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/python_random.h"
#include "fixture_values.h"
#include "learn/chip_learner.h"
#include "learn/learn_report.h"
#include "learn_values.h"
#include "review_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

std::string dir() { return learn_fixtures("learn_rules"); }

std::string hex64(std::uint64_t value) {
    char text[17];
    std::snprintf(text, sizeof text, "%016llx",
                  static_cast<unsigned long long>(value));
    return text;
}

std::optional<std::string> text_or_none(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return value.get<std::string>();
}

}  // namespace

TEST_CASE("Python's random.Random draws as Python does", "[learn][rules]") {
    const Json data = json_file(dir() + "random.json");
    REQUIRE(data["python"].size() == 4);
    for (const Json& c : data["python"]) {
        INFO("seed " << c["seed"].dump());
        PythonRandom rng(c["seed"].get<std::uint64_t>());
        for (const Json& word : c["words"]) {
            CHECK(rng.getrandbits(32) == word.get<std::uint64_t>());
        }
        for (const Json& bits : c["bits"]) {
            INFO("bits " << bits[0].get<int>());
            CHECK(rng.getrandbits(bits[0].get<int>()) ==
                  std::stoull(bits[1].get<std::string>()));
        }
        for (const Json& s : c["samples"]) {
            INFO("sample " << s["k"].get<size_t>() << " of "
                           << s["n"].get<size_t>());
            CHECK(rng.sample(s["n"].get<size_t>(), s["k"].get<size_t>()) ==
                  s["got"].get<std::vector<size_t>>());
        }
        CHECK(rng.getrandbits(32) == c["after"].get<std::uint64_t>());
    }
}

TEST_CASE("numpy's default_rng seeds, draws and shuffles as numpy does",
          "[learn][rules]") {
    const Json data = json_file(dir() + "random.json");
    REQUIRE(data["numpy"].size() == 5);
    for (const Json& c : data["numpy"]) {
        INFO("seed " << c["seed"].get<std::string>());
        NumpyGenerator g(std::stoull(c["seed"].get<std::string>()));
        const auto [state_hi, state_lo] = g.state();
        CHECK(hex64(state_hi) + hex64(state_lo) == c["state"].get<std::string>());
        const auto [inc_hi, inc_lo] = g.increment();
        CHECK(hex64(inc_hi) + hex64(inc_lo) == c["inc"].get<std::string>());
        for (const Json& raw : c["raw"]) {
            CHECK(hex64(g.next_u64()) == raw.get<std::string>());
        }
        for (const Json& want : c["shuffles"]) {
            std::vector<std::int64_t> items(want.size());
            std::iota(items.begin(), items.end(), std::int64_t{0});
            g.shuffle(items);
            CHECK(items == want.get<std::vector<std::int64_t>>());
        }
        for (const Json& value : c["random"]) {
            CHECK(g.next_double() == value.get<double>());
        }
        std::vector<int> after(9);
        std::iota(after.begin(), after.end(), 0);
        g.shuffle(after);
        CHECK(after == c["after"].get<std::vector<int>>());
    }
}

TEST_CASE("examples are gathered from verdicts, memory and labels as the "
          "Python app gathers them", "[learn][rules]") {
    const Json data = json_file(dir() + "examples.json");
    REQUIRE(data["cases"].size() >= 12);
    std::map<std::string, Project> projects;
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const std::string file = c["project"].get<std::string>();
        if (!projects.contains(file)) {
            projects.emplace(file, load_project(from_utf8(dir() + file)));
        }
        std::vector<Chip> chips;
        for (const Json& chip : c["chips"]) chips.push_back(chip_from(chip));
        const auto got = gather_learn_examples(
            projects.at(file), chips, c["labels_per_class"].get<int>(),
            c["seed"].get<std::uint64_t>());
        REQUIRE(got.size() == c["examples"].size());
        for (size_t i = 0; i < got.size(); ++i) {
            INFO("example " << i);
            const LearnExample want = example_from(c["examples"][i]);
            CHECK(got[i].image_path == want.image_path);
            CHECK(same_number(got[i].pixel_x, want.pixel_x));
            CHECK(same_number(got[i].pixel_y, want.pixel_y));
            CHECK(got[i].class_name == want.class_name);
            CHECK(origin_name(got[i].origin) ==
                  c["examples"][i][4].get<std::string>());
        }
        CHECK(learn_readiness(got) ==
              text_or_none(c["readiness"]).value_or(""));
    }
    for (const Json& r : data["readiness"]) {
        std::vector<LearnExample> examples;
        for (const Json& cls : r["classes"]) {
            examples.push_back({"D:/survey/a.tif",
                                static_cast<double>(examples.size()), 0.0,
                                cls.get<std::string>(), ExampleOrigin::Verdict});
        }
        CHECK(learn_readiness(examples) == text_or_none(r["text"]).value_or(""));
    }
}

namespace {

struct SplitCase {
    std::vector<LearnExample> examples;
    std::vector<bool> readable;     // per used, once the classes are chosen
};

std::set<PlaceKey> unreadable_of(const Json& c) {
    std::set<PlaceKey> out;
    for (const Json& k : c["unreadable"]) {
        out.insert({k[0].get<std::string>(), k[1].get<std::int64_t>(),
                    k[2].get<std::int64_t>()});
    }
    return out;
}

std::vector<learn::PassRecord> fixed_history() {
    return {{1, 7, 1.25, 1.5, 0.25}, {2, 14, 0.75, 1.0, 0.5}};
}

}  // namespace

TEST_CASE("the classes, the hold-out split, the weights and the report are "
          "the Python app's", "[learn][rules]") {
    const Json data = json_file(dir() + "split.json");
    CHECK(data["hold_out_from"].get<int>() == kLearnHoldOutFrom);
    CHECK(data["min_per_class"].get<int>() == kLearnMinPerClass);
    int refused = 0;
    int split = 0;
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        std::vector<LearnExample> examples;
        for (const Json& e : c["examples"]) examples.push_back(example_from(e));
        const auto unreadable = unreadable_of(c);
        const auto seed = c["seed"].get<std::uint64_t>();
        learn::TrainingChoice choice;
        try {
            choice = learn::choose_classes(examples);
            std::vector<bool> readable;
            for (const size_t i : choice.used) {
                readable.push_back(!unreadable.contains(place_key(
                    {examples[i].image_path, examples[i].pixel_x,
                     examples[i].pixel_y})));
            }
            learn::choose_kept(choice, examples, readable, seed);
        } catch (const LearnRefused& e) {
            REQUIRE(c.contains("refused"));
            CHECK(std::string(e.what()) == c["refused"].get<std::string>());
            ++refused;
            continue;
        }
        REQUIRE_FALSE(c.contains("refused"));
        ++split;
        // Trained on: every view of each training chip, view by view.
        std::vector<size_t> items;
        std::vector<int> labels;
        for (int v = 0; v < kLearnViews; ++v) {
            for (const size_t p : choice.train) {
                items.push_back(choice.kept[p]);
                labels.push_back(choice.labels[p]);
            }
        }
        CHECK(items == c["items"].get<std::vector<size_t>>());
        CHECK(labels == c["labels"].get<std::vector<int>>());
        std::vector<size_t> val;
        std::vector<int> val_y;
        for (const size_t p : choice.held_out) {
            val.push_back(choice.kept[p]);
            val_y.push_back(choice.labels[p]);
        }
        CHECK(val == c["val"].get<std::vector<size_t>>());
        CHECK(val_y == c["val_y"].get<std::vector<int>>());
        REQUIRE(choice.class_weights.size() == c["weights"].size());
        for (size_t i = 0; i < choice.class_weights.size(); ++i) {
            CHECK(choice.class_weights[i] ==
                  static_cast<float>(c["weights"][i].get<double>()));
        }

        // The report, from the predictions the script gave.
        const Json& want = c["report"];
        std::map<size_t, int> said;
        for (const Json& p : want["predicted"]) {
            said[p[0].get<size_t>()] = p[1].get<int>();
        }
        std::vector<int> predicted;
        for (const size_t example : val) predicted.push_back(said.at(example));
        const learn::TrainingReport report = learn::report_from(
            choice, predicted, 2, 14, fixed_history(), 12.5);
        CHECK(report.classes == want["classes"].get<std::vector<std::string>>());
        std::vector<std::pair<std::string, int>> counts;
        for (const Json& p : want["counts"]) {
            counts.emplace_back(p[0].get<std::string>(), p[1].get<int>());
        }
        CHECK(report.counts == counts);
        std::vector<std::pair<std::string, int>> left_out;
        for (const Json& p : want["left_out"]) {
            left_out.emplace_back(p[0].get<std::string>(), p[1].get<int>());
        }
        CHECK(report.left_out == left_out);
        CHECK(report.held_out == want["held_out"].get<int>());
        CHECK(same_number(report.accuracy, number_of(want["accuracy"])));
        REQUIRE(want["per_class"].size() == report.classes.size());
        for (size_t i = 0; i < report.classes.size(); ++i) {
            CHECK(want["per_class"][i][0].get<std::string>() == report.classes[i]);
            CHECK(report.per_class[i].first == want["per_class"][i][1][0].get<int>());
            CHECK(report.per_class[i].second == want["per_class"][i][1][1].get<int>());
        }
        std::map<std::pair<std::string, std::string>, int> confusion;
        for (const Json& t : want["confusion"]) {
            confusion[{t[0].get<std::string>(), t[1].get<std::string>()}] =
                t[2].get<int>();
        }
        CHECK(report.confusion == confusion);
        CHECK(report.epochs == want["epochs"].get<int>());
        CHECK(report.steps == want["steps"].get<std::int64_t>());
        CHECK(report.seconds == want["seconds"].get<double>());
        CHECK(report.device == want["device"].get<std::string>());
        CHECK(report.summary() == want["summary"].get<std::string>());
        const auto pr = report.precision_recall();
        REQUIRE(pr.size() == want["precision_recall"].size());
        for (size_t i = 0; i < pr.size(); ++i) {
            CHECK(want["precision_recall"][i][0].get<std::string>() ==
                  report.classes[i]);
            CHECK(same_number(pr[i].first,
                              number_of(want["precision_recall"][i][1])));
            CHECK(same_number(pr[i].second,
                              number_of(want["precision_recall"][i][2])));
        }
        const auto cells = learn::results_table(report);
        REQUIRE(cells.size() == want["cells"].size());
        for (size_t r = 0; r < cells.size(); ++r) {
            for (size_t col = 0; col < 6; ++col) {
                CHECK(cells[r][col] == want["cells"][r][col].get<std::string>());
            }
        }
        const auto table = learn::confusion_table(report);
        CHECK(table.names ==
              want["confusion_headers"].get<std::vector<std::string>>());
        REQUIRE(table.counts.size() == want["confusion_cells"].size());
        for (size_t r = 0; r < table.counts.size(); ++r) {
            for (size_t col = 0; col < table.counts[r].size(); ++col) {
                CHECK(std::to_string(table.counts[r][col]) ==
                      want["confusion_cells"][r][col].get<std::string>());
            }
        }
    }
    CHECK(refused == 3);
    CHECK(split >= 11);
}

TEST_CASE("a training reads the chips and works out the features the "
          "Python app does", "[learn][rules]") {
    // The same cases through ChipLearner::train, with chips that say which
    // place they are and features that say it back: what it is shown and
    // what the report says of the split (its training is its own).
    const Json data = json_file(dir() + "split.json");
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        std::vector<LearnExample> examples;
        for (const Json& e : c["examples"]) examples.push_back(example_from(e));
        PlaceSource source;
        source.unreadable = unreadable_of(c);
        PlaceNet net;
        learn::ChipLearner learner(64, source, net,
                                   c["seed"].get<std::uint64_t>());
        std::vector<std::pair<std::string, std::int64_t>> features_said;
        const LearnProgress progress = [&](const std::string& text,
                                           std::int64_t, std::int64_t total) {
            if (text.starts_with("Features") &&
                (features_said.empty() || features_said.back().first != text)) {
                features_said.emplace_back(text, total);
            }
        };
        if (c.contains("refused")) {
            try {
                learner.train(examples, progress, {}, 1);
                FAIL("trained");
            } catch (const LearnRefused& e) {
                CHECK(std::string(e.what()) == c["refused"].get<std::string>());
            }
            CHECK_FALSE(learner.trained());
            continue;
        }
        const learn::TrainingReport report =
            learner.train(examples, progress, {}, 1);
        REQUIRE(features_said.size() == c["features_said"].size());
        for (size_t i = 0; i < features_said.size(); ++i) {
            CHECK(features_said[i].first ==
                  c["features_said"][i][0].get<std::string>());
            CHECK(features_said[i].second ==
                  c["features_said"][i][1].get<std::int64_t>());
        }
        const Json& want = c["report"];
        CHECK(report.classes == want["classes"].get<std::vector<std::string>>());
        CHECK(report.held_out == want["held_out"].get<int>());
        std::vector<std::pair<std::string, int>> counts;
        for (const Json& p : want["counts"]) {
            counts.emplace_back(p[0].get<std::string>(), p[1].get<int>());
        }
        CHECK(report.counts == counts);
        CHECK(report.left_out.size() == want["left_out"].size());
        CHECK(learner.trained());
        CHECK(learner.classes() == report.classes);
        CHECK(report.steps >= kLearnMinSteps);
    }
}

TEST_CASE("class names, suggestions and the threshold line read as the "
          "Python app's", "[learn][rules]") {
    const Json data = json_file(dir() + "texts.json");
    for (const Json& n : data["name_of"]) {
        CHECK(learn_class_label(n[0].get<std::string>()) ==
              n[1].get<std::string>());
    }
    for (const Json& d : data["describe"]) {
        learn::ClassSuggestion s;
        s.class_name = d["class_name"].get<std::string>();
        s.confidence = d["confidence"].get<double>();
        for (const Json& p : d["probabilities"]) {
            s.probabilities.emplace_back(p[0].get<std::string>(),
                                         p[1].get<double>());
        }
        CHECK(s.describe() == d["text"].get<std::string>());
    }
    REQUIRE(data["threshold_line"].size() == 5);
    for (const Json& line : data["threshold_line"]) {
        learn::KeyedSuggestions suggestions;
        for (const Json& s : line["suggestions"]) {
            learn::ClassSuggestion made;
            made.class_name = s[1].get<std::string>();
            made.confidence = s[2].get<double>();
            suggestions.emplace_back(s[0].get<std::int64_t>(), made);
        }
        for (const Json& t : line["thresholds"]) {
            INFO("threshold " << t[0].get<double>());
            CHECK(learn::threshold_line(suggestions, t[0].get<double>()) ==
                  t[1].get<std::string>());
        }
    }
}

namespace {

// The calls CurveView makes for a plot, in the oracle's words.
Json calls_of(const learn::CurvePlot& plot, double width, double height) {
    Json calls = Json::array();
    const auto pen = [&](const std::array<std::uint8_t, 3>& c) {
        calls.push_back(Json::array({"pen", c[0], c[1], c[2]}));
    };
    calls.push_back(Json::array({"fill", 0, 0, width, height}));
    pen(plot.grid);
    calls.push_back(Json::array({"rect", plot.frame.x, plot.frame.y,
                                 plot.frame.width, plot.frame.height}));
    for (const learn::CurveSeries& series : plot.series) {
        pen(series.colour);
        for (size_t i = 0; i + 1 < series.points.size(); ++i) {
            calls.push_back(Json::array(
                {"line", series.points[i][0], series.points[i][1],
                 series.points[i + 1][0], series.points[i + 1][1]}));
        }
    }
    pen(plot.text_colour);
    for (const learn::CurveText& text : plot.texts) {
        const int flags = text.align == learn::CurveAlign::Centre  ? 132
                          : text.align == learn::CurveAlign::Right ? 2
                                                                   : 1;
        calls.push_back(Json::array({"text", text.rect.x, text.rect.y,
                                     text.rect.width, text.rect.height, flags,
                                     text.text}));
    }
    return calls;
}

}  // namespace

TEST_CASE("the curves are laid out as the Python app's CurveView draws them",
          "[learn][rules]") {
    const Json data = json_file(dir() + "curves.json");
    REQUIRE(data["cases"].size() >= 20);
    for (const Json& c : data["cases"]) {
        std::vector<learn::PassRecord> history;
        for (const Json& row : c["history"]) {
            history.push_back({row["pass"].get<int>(),
                               row["step"].get<std::int64_t>(),
                               row["loss"].get<double>(),
                               optional_number(row["val_loss"]),
                               optional_number(row["val_acc"])});
        }
        // The widget as it was laid out: asked for this size, never
        // shorter than its minimum height.
        const double width = c["width"].get<double>();
        const double height =
            std::max(c["height"].get<double>(), learn::kCurveMinHeight);
        CHECK(c["calls"][0][3].get<double>() == width);
        CHECK(c["calls"][0][4].get<double>() == height);
        INFO(history.size() << " passes in " << width << " x " << height);
        const Json mine = calls_of(learn::curve_plot(history, width, height),
                                   width, height);
        const Json& theirs = c["calls"];
        REQUIRE(mine.size() == theirs.size());
        for (size_t i = 0; i < mine.size(); ++i) {
            INFO("call " << i << ": " << theirs[i].dump());
            REQUIRE(mine[i].size() == theirs[i].size());
            CHECK(mine[i][0] == theirs[i][0]);
            for (size_t k = 1; k < mine[i].size(); ++k) {
                if (mine[i][k].is_string()) {
                    CHECK(mine[i][k] == theirs[i][k]);
                } else {
                    CHECK(std::abs(mine[i][k].get<double>() -
                                   theirs[i][k].get<double>()) < 1e-9);
                }
            }
        }
    }
}
