// Whole trainings with ResNet18 (the model file beside the executable) on
// the scenes of the Python app's test_model_review_learner.py, as recipes
// (tests/oracle/make_learn_scene_fixtures.py): judged by what they get
// right, in a band around the Python app's own run - the first weights,
// the order and the dropout are this program's own. Then the learner's
// refusals, stops and store, and the worker the windows run it on.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_text.h"
#include "core/review_ledger.h"
#include "fixture_values.h"
#include "learn/backbone.h"
#include "learn/chip_learner.h"
#include "learn/learn_task.h"
#include "learn_values.h"
#include "raster/chip_store.h"
#include "raster/snippet_loader.h"
#include "raster_fixture.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

constexpr int kCell = 64;

const learn::Backbone& resnet() {
    static const std::unique_ptr<learn::Backbone> loaded = [] {
        std::string error;
        auto made = learn::Backbone::load(learn::default_model_path(), &error);
        INFO(error);
        REQUIRE(made);
        return made;
    }();
    return *loaded;
}

struct Place {
    double x;
    double y;
    std::string kind;
};

std::vector<Place> places_of(const char* key) {
    std::vector<Place> out;
    for (const Json& p : learn_scenes()[key]) {
        out.push_back({p[0].get<double>(), p[1].get<double>(),
                       p[2].get<std::string>()});
    }
    return out;
}

std::vector<LearnExample> examples_of(const std::vector<Place>& places,
                                      const std::string& path) {
    std::vector<LearnExample> out;
    for (const Place& p : places) {
        out.push_back({path, p.x, p.y, p.kind, ExampleOrigin::Verdict});
    }
    return out;
}

std::vector<Place> only(const std::vector<Place>& places,
                        const std::string& kind, size_t count = 1000) {
    std::vector<Place> out;
    for (const Place& p : places) {
        if (p.kind == kind && out.size() < count) out.push_back(p);
    }
    return out;
}

std::vector<Place> except(const std::vector<Place>& places,
                          const std::string& kind) {
    std::vector<Place> out;
    for (const Place& p : places) {
        if (p.kind != kind) out.push_back(p);
    }
    return out;
}

template <class... Lists>
std::vector<Place> joined(const Lists&... lists) {
    std::vector<Place> out;
    (out.insert(out.end(), lists.begin(), lists.end()), ...);
    return out;
}

std::vector<ChipPlace> chip_places(const std::vector<Place>& places,
                                   const std::string& path) {
    std::vector<ChipPlace> out;
    for (const Place& p : places) out.push_back({path, p.x, p.y});
    return out;
}

int right_of(const std::vector<std::optional<learn::ClassSuggestion>>& said,
             const std::vector<Place>& places) {
    int right = 0;
    for (size_t i = 0; i < said.size(); ++i) {
        right += said[i] && said[i]->class_name == places[i].kind ? 1 : 0;
    }
    return right;
}

std::string gone_image() {
    return work_folder("learn_training/missing") + "/gone.tif";
}

}  // namespace

TEST_CASE("ResNet18's features and a head learn bars from discs from water, "
          "and suggest", "[learn][training]") {
    const Json& python = learn_scenes()["scene_run"];
    const std::string train = scene_image("train");
    const std::string test = scene_image("test");
    const auto train_places = places_of("train_places");
    const auto test_places = places_of("test_places");
    raster::ChipStore store(work_folder("learn_training/scene"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    std::vector<std::tuple<std::string, std::int64_t, std::int64_t>> steps;
    const learn::TrainingReport report = learner.train(
        examples_of(train_places, train),
        [&](const std::string& t, std::int64_t d, std::int64_t n) {
            steps.emplace_back(t, d, n);
        });
    INFO(report.summary());
    INFO("the Python app: " << python["report"]["summary"].get<std::string>());
    CHECK(report.classes == std::vector<std::string>{"bar", "disc", kIgnore});
    int trained_on = 0;
    for (const auto& [_c, n] : report.counts) trained_on += n;
    CHECK(trained_on + report.held_out == 64);
    // The split is the Python app's, chip for chip; so are the steps.
    CHECK(report.held_out == python["report"]["held_out"].get<int>());
    CHECK(report.steps == python["report"]["steps"].get<std::int64_t>());
    std::vector<std::pair<std::string, int>> counts;
    for (const Json& p : python["report"]["counts"]) {
        counts.emplace_back(p[0].get<std::string>(), p[1].get<int>());
    }
    CHECK(report.counts == counts);
    // What it learned: the Python app's test asks 0.9 held out, and 58 of
    // the other scene's 64 right; the Python app itself did as well as
    // the fixture says.
    CHECK(report.accuracy >= 0.9);
    CHECK(report.accuracy >= python["report"]["accuracy"].get<double>() - 0.1);
    CHECK(report.epochs >= 1);
    CHECK(report.epochs <= static_cast<int>(report.history.size()));
    CHECK(report.backbone == "resnet18");
    const auto said_has = [&](const std::string& start, bool total) {
        for (const auto& [t, _d, n] : steps) {
            if (t.starts_with(start) && (!total || n > 0)) return true;
        }
        return false;
    };
    CHECK(said_has("Training: pass", true));
    CHECK(said_has("Reading chips", false));
    CHECK(said_has("Features, view 8 of 8", true));
    CHECK(said_has("Features, held out", true));
    REQUIRE(report.history.size() >= 2);
    CHECK(report.history.back().val_acc.has_value());
    CHECK(report.summary().starts_with("Trained ResNet18 on 52 chips ("));
    CHECK(report.summary().find("held-out accuracy") != std::string::npos);
    CHECK(report.precision_recall().size() == report.classes.size());

    const auto suggestions = learner.suggest(chip_places(test_places, test));
    const int right = right_of(suggestions, test_places);
    INFO(right << " of 64 right; the Python app "
               << python["right"].get<int>());
    CHECK(right >= 58);
    CHECK(right >= python["right"].get<int>() - 6);
    CHECK(learner.report()->suggested == 64);
    const learn::ClassSuggestion* best = nullptr;
    for (const auto& s : suggestions) {
        REQUIRE(s.has_value());
        if (best == nullptr || s->confidence > best->confidence) best = &*s;
    }
    double total = 0.0;
    for (const auto& [name, p] : best->probabilities) {
        total += p;
        if (name == best->class_name) CHECK(p == best->confidence);
    }
    CHECK(std::abs(total - 1.0) < 1e-4);
    const std::string described = best->describe();
    CHECK(described.starts_with(learn_class_label(best->class_name) + " " +
                                python_fixed(best->confidence, 2) + " ("));
    CHECK(std::count(described.begin(), described.end(), ',') == 1);
}

TEST_CASE("too few to learn is refused, and a thin class left out",
          "[learn][training]") {
    const std::string train = scene_image("train");
    const auto places = places_of("train_places");
    raster::ChipStore store(work_folder("learn_training/thin"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    try {
        learner.train(examples_of(only(places, "bar", 6), train), {}, {}, 1);
        FAIL("trained");
    } catch (const LearnRefused& e) {
        CHECK(std::string(e.what()).starts_with("Not enough to learn from yet"));
    }
    const auto report = learner.train(
        examples_of(joined(only(places, "bar", 8), only(places, kIgnore, 8),
                           only(places, "disc", 2)),
                    train),
        {}, {}, 1);
    CHECK(report.classes == std::vector<std::string>{"bar", kIgnore});
    CHECK(report.left_out ==
          std::vector<std::pair<std::string, int>>{{"disc", 2}});
    CHECK(report.summary().find("too few to learn: 2 disc") != std::string::npos);
}

TEST_CASE("a few chips are all trained on, nothing held out",
          "[learn][training]") {
    const std::string train = scene_image("train");
    const std::string test = scene_image("test");
    const auto places = places_of("train_places");
    raster::ChipStore store(work_folder("learn_training/few"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    const auto report = learner.train(examples_of(
        joined(only(places, "bar", 5), only(places, kIgnore, 6)), train));
    CHECK(report.held_out == 0);
    CHECK(std::isnan(report.accuracy));
    int trained_on = 0;
    for (const auto& [_c, n] : report.counts) trained_on += n;
    CHECK(trained_on == 11);
    CHECK(report.summary().find("nothing held out (fewer than 30 chips)") !=
          std::string::npos);
    CHECK(report.epochs >= 100);        // trained to the end
    const auto rest = except(places_of("test_places"), "disc");
    const auto out = learner.suggest(chip_places(rest, test));
    const int right = right_of(out, rest);
    INFO(right << " of " << rest.size());
    CHECK(right >= static_cast<int>(0.8 * static_cast<double>(rest.size())));
}

TEST_CASE("a class whose chips cannot be read is left out, not learned "
          "around", "[learn][training]") {
    const std::string train = scene_image("train");
    const auto places = places_of("train_places");
    raster::ChipStore store(work_folder("learn_training/gone"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    auto examples = examples_of(except(places, "disc"), train);
    for (const auto& e : examples_of(only(places, "disc"), gone_image())) {
        examples.push_back(e);
    }
    const auto report = learner.train(examples, {}, {}, 1);
    CHECK(report.classes == std::vector<std::string>{"bar", kIgnore});
    CHECK(report.left_out ==
          std::vector<std::pair<std::string, int>>{{"disc", 22}});

    auto bars_only = examples_of(only(places, "bar"), train);
    for (const auto& e : examples_of(only(places, kIgnore), gone_image())) {
        bars_only.push_back(e);
    }
    learn::ChipLearner again(kCell, store, resnet(), 0);
    try {
        again.train(bars_only, {}, {}, 1);
        FAIL("trained");
    } catch (const LearnRefused& e) {
        const std::string text = e.what();
        CHECK(text.starts_with("Not enough chips could be read"));
        CHECK(text.find("0 of 21 Ignore") != std::string::npos);
    }
}

TEST_CASE("stopping stops before a chip is read, and leaves nothing "
          "learned", "[learn][training]") {
    const std::string train = scene_image("train");
    raster::ChipStore store(work_folder("learn_training/stop"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    CHECK_THROWS_AS(learner.train(examples_of(places_of("train_places"), train),
                                  {}, [] { return true; }),
                    LearnCancelled);
    CHECK_FALSE(learner.trained());
    CHECK(learner.pixels_held() == 0);
    CHECK(store.count() == 0);
    CHECK_THROWS_AS(learner.suggest({{train, 32.0, 32.0}}), std::logic_error);
}

TEST_CASE("a stop is heard between batches of features and between steps",
          "[learn][training]") {
    PlaceSource source;
    PlaceNet net;
    std::vector<LearnExample> examples;
    for (int i = 0; i < 200; ++i) {
        examples.push_back({"D:/a.tif", static_cast<double>(i), 0.0,
                            i % 2 ? "rock" : "shadow", ExampleOrigin::Verdict});
    }
    // Stopped once the network has seen a batch: during the features.
    {
        learn::ChipLearner learner(kCell, source, net, 0);
        net.seen = 0;
        CHECK_THROWS_AS(learner.train(examples, {}, [&] { return net.seen > 0; }),
                        LearnCancelled);
        CHECK(net.seen == static_cast<std::int64_t>(learn::kFeatureBatch));
        CHECK_FALSE(learner.trained());
    }
    // Stopped once a pass is over (twenty steps a pass): at the next step.
    {
        learn::ChipLearner learner(kCell, source, net, 0);
        std::int64_t steps_said = 0;
        CHECK_THROWS_AS(
            learner.train(examples,
                          [&](const std::string& t, std::int64_t done,
                              std::int64_t) {
                              if (t.starts_with("Training")) steps_said = done;
                          },
                          [&] { return steps_said >= 20; }),
            LearnCancelled);
        CHECK(steps_said == 20);
        CHECK_FALSE(learner.trained());
    }
    // A trained learner stopped keeps its head.
    learn::ChipLearner learner(kCell, source, net, 0);
    learner.train(examples);
    const learn::LinearHead before = *learner.head();
    CHECK_THROWS_AS(learner.train(examples, {}, [] { return true; }),
                    LearnCancelled);
    REQUIRE(learner.trained());
    CHECK(learner.head()->weight == before.weight);
}

TEST_CASE("the second time, the pixels come from the store",
          "[learn][training]") {
    const std::string train = scene_image("train");
    const std::string root = work_folder("learn_training/second");
    raster::ChipStore store(root);
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    learner.train(examples_of(places_of("train_places"), train), {}, {}, 1);
    CHECK(store.count() == 64);
    int reads = 0;
    raster::ChipStore again_store(
        root, {},
        [&](const std::string&, const std::vector<std::pair<double, double>>&,
            int, const DisplaySettings&) {
            ++reads;
            return std::vector<std::optional<raster::RgbImage>>{};
        });
    learn::ChipLearner again(kCell, again_store, resnet(), 0);
    again.train(examples_of(places_of("train_places"), train), {}, {}, 1);
    CHECK(reads == 0);
}

TEST_CASE("the same examples and seed train the same head", "[learn][training]") {
    PlaceSource source;
    PlaceNet net;
    std::vector<LearnExample> examples;
    for (int i = 0; i < 90; ++i) {
        examples.push_back({"D:/a.tif", static_cast<double>(i), 0.0,
                            i % 3 == 0 ? "rock" : "shadow",
                            ExampleOrigin::Verdict});
    }
    learn::ChipLearner a(kCell, source, net, 4);
    learn::ChipLearner b(kCell, source, net, 4);
    learn::ChipLearner c(kCell, source, net, 5);
    a.train(examples);
    b.train(examples);
    c.train(examples);
    CHECK(a.head()->weight == b.head()->weight);
    CHECK(a.report()->history.back().loss == b.report()->history.back().loss);
    CHECK(a.head()->weight != c.head()->weight);
}

// -- the worker ------------------------------------------------------------------

TEST_CASE("the worker reports progress, then the report and the "
          "suggestions", "[learn][training][task]") {
    const std::string train = scene_image("train");
    const std::string test = scene_image("test");
    raster::ChipStore store(work_folder("learn_training/task"));
    learn::ChipLearner learner(kCell, store, resnet(), 0);
    std::vector<learn::KeyedPlace> places;
    for (const Place& p : places_of("test_places")) {
        places.push_back({static_cast<std::int64_t>(places.size()),
                          {test, p.x, p.y}});
    }
    learn::LearnTask<learn::TrainOutcome> task(learn::train_job(
        learner, examples_of(places_of("train_places"), train), places));
    task.wait();
    CHECK(task.finished());
    CHECK(task.failure() == "");
    REQUIRE(task.result().has_value());
    const learn::TrainOutcome& outcome = *task.result();
    CHECK(outcome.report.accuracy >= 0.9);
    CHECK(outcome.report.suggested == 64);
    std::vector<std::int64_t> keys;
    for (const auto& [key, _s] : outcome.suggestions) keys.push_back(key);
    std::vector<std::int64_t> all(64);
    std::iota(all.begin(), all.end(), std::int64_t{0});
    CHECK(keys == all);
    bool training = false;
    bool suggesting = false;
    for (const auto& p : task.said()) {
        training = training || p.text.find("Training: pass") != std::string::npos;
        suggesting = suggesting || p.text.find("Suggesting") != std::string::npos;
    }
    CHECK(training);
    CHECK(suggesting);
    CHECK(task.progress().text == "Suggesting");

    // Suggesting again with the head as it is.
    learn::LearnTask<learn::KeyedSuggestions> again(
        learn::suggest_job(learner, {places[3], places[1]}));
    again.wait();
    REQUIRE(again.result().has_value());
    REQUIRE(again.result()->size() == 2);
    CHECK((*again.result())[0].first == 3);
    CHECK((*again.result())[1].first == 1);
}

TEST_CASE("too little is said, not thrown", "[learn][training][task]") {
    PlaceSource source;
    PlaceNet net;
    learn::ChipLearner learner(kCell, source, net, 0);
    learn::LearnTask<learn::TrainOutcome> task(learn::train_job(learner, {}, {}));
    task.wait();
    CHECK_FALSE(task.result().has_value());
    CHECK(task.failure().starts_with("Not enough to learn from yet"));
}

TEST_CASE("saving snippets counts them", "[learn][training][task]") {
    const std::string train = scene_image("train");
    raster::ChipStore store(work_folder("learn_training/save"));
    std::vector<ChipPlace> places;
    for (const Place& p : places_of("train_places")) {
        if (places.size() < 10) places.push_back({train, p.x, p.y});
    }
    places.push_back({gone_image(), 1.0, 1.0});     // unreadable
    learn::LearnTask<std::int64_t> task(learn::save_job(store, places, kCell));
    task.wait();
    REQUIRE(task.result().has_value());
    CHECK(*task.result() == 10);
    CHECK(store.count() == 10);
}

TEST_CASE("a stopped worker says so, a failing one says why, and one let go "
          "is stopped", "[learn][training][task]") {
    std::atomic<bool> started{false};
    learn::LearnTask<int> stopped(
        [&](const LearnProgress& progress, const LearnStop& stop) -> int {
            for (int i = 0;; ++i) {
                if (stop()) throw LearnCancelled();
                progress("Working", i, 0);
                // Started once it has said something: a stop asked for
                // before the first word left the text empty (a flake).
                started = true;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
    while (!started) std::this_thread::yield();
    CHECK_FALSE(stopped.finished());
    stopped.stop();
    CHECK(stopped.stopping());
    stopped.wait();
    CHECK(stopped.finished());
    CHECK(stopped.failure() == "Stopped.");
    CHECK_FALSE(stopped.result().has_value());
    CHECK(stopped.progress().text == "Working");

    learn::LearnTask<int> failing(
        [](const LearnProgress&, const LearnStop&) -> int {
            throw std::runtime_error("the disk went away");
        });
    failing.wait();
    CHECK(failing.failure() == "Failed: the disk went away");

    std::atomic<bool> heard{false};
    {
        learn::LearnTask<int> let_go(
            [&](const LearnProgress&, const LearnStop& stop) -> int {
                while (!stop()) std::this_thread::yield();
                heard = true;
                throw LearnCancelled();
            });
    }
    CHECK(heard);
}
