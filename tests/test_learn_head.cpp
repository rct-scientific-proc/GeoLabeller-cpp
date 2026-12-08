// The head the learner trains, against PyTorch (tests/oracle/
// make_learn_head_fixtures.py): a step of Dropout(0.2), Linear(512, C),
// weighted cross-entropy and Adam (lr 1e-3, weight decay 1e-4 as L2) with
// the dropout's own mask; Suggest from given weights; and the step loop's
// rules (passes, the held-out choice, patience) with the held-out scores
// scripted as the script scripted them.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <regex>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_random.h"
#include "fixture_values.h"
#include "learn/chip_learner.h"
#include "learn/head.h"
#include "learn_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

constexpr float kTorchStep = 1e-5f;

std::string dir() { return learn_fixtures("learn_head"); }

// The script's formula: whole numbers over ``scale``, exact in float32.
std::vector<float> formula(size_t n, std::int64_t salt, double scale) {
    std::vector<float> out(n);
    for (size_t k = 0; k < n; ++k) {
        const auto i = static_cast<std::int64_t>(k);
        const std::int64_t v =
            ((i * 7919 + salt * 104729 + (i * i) % 1009) % 2003) - 1001;
        out[k] = static_cast<float>(static_cast<double>(v) / scale);
    }
    return out;
}

struct Blob {
    std::vector<float> values;
    std::vector<float> slice(const Json& at) const {
        const auto start = at[0].get<size_t>();
        const auto count = at[1].get<size_t>();
        return {values.begin() + static_cast<std::ptrdiff_t>(start),
                values.begin() + static_cast<std::ptrdiff_t>(start + count)};
    }
};

const Blob& blob() {
    static const Blob loaded = [] {
        const std::string bytes = file_bytes(dir() + "steps.bin");
        Blob b;
        b.values.resize(bytes.size() / sizeof(float));
        std::memcpy(b.values.data(), bytes.data(), b.values.size() * sizeof(float));
        return b;
    }();
    return loaded;
}

float worst(const std::vector<float>& mine, const std::vector<float>& theirs) {
    REQUIRE(mine.size() == theirs.size());
    float out = 0.0f;
    for (size_t i = 0; i < mine.size(); ++i) {
        out = std::max(out, std::abs(mine[i] - theirs[i]));
    }
    return out;
}

}  // namespace

TEST_CASE("a step of the head is PyTorch's to 1e-5", "[learn][head]") {
    const Json data = json_file(dir() + "steps.json");
    const int inputs = data["features"].get<int>();
    REQUIRE(inputs == learn::kFeatureCount);
    REQUIRE(data["cases"].size() == 4);
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const int classes = c["classes"].get<int>();
        const auto n = c["rows"].get<size_t>();
        learn::LinearHead head;
        head.inputs = inputs;
        head.classes = classes;
        head.weight = blob().slice(c["weight0"]);
        head.bias = blob().slice(c["bias0"]);
        std::vector<float> class_weights;
        for (const Json& w : c["class_weights"]) {
            class_weights.push_back(static_cast<float>(w.get<double>()));
        }
        learn::Adam adam(head);
        int step_number = 0;
        for (const Json& step : c["steps"]) {
            INFO("step " << ++step_number);
            std::vector<float> x = formula(n * static_cast<size_t>(inputs),
                                           step["x_salt"].get<std::int64_t>(),
                                           64.0);
            for (size_t r = 0; r < n; ++r) {
                for (int col = 0; col < inputs; col += 37) {
                    x[r * static_cast<size_t>(inputs) + static_cast<size_t>(col)] = 0.0f;
                }
            }
            const auto labels = step["labels"].get<std::vector<int>>();
            std::vector<std::uint8_t> keep;
            if (!step["keep"].is_null()) {
                const std::string bits = from_hex(step["keep"].get<std::string>());
                keep.resize(x.size());
                for (size_t i = 0; i < keep.size(); ++i) {
                    keep[i] = (static_cast<std::uint8_t>(bits[i / 8]) >> (i % 8)) & 1;
                }
            }
            const learn::HeadGradients g = learn::head_gradients(
                head, x.data(), labels.data(), n, class_weights,
                keep.empty() ? nullptr : keep.data());
            // The loss reaches the hundreds here: to 1e-5 of itself (the
            // last bit of a float that size).
            const float loss = static_cast<float>(step["loss"].get<double>());
            CHECK(std::abs(g.loss - loss) <=
                  kTorchStep * std::max(1.0f, std::abs(loss)));
            CHECK(worst(g.weight, blob().slice(step["grad_weight"])) < kTorchStep);
            CHECK(worst(g.bias, blob().slice(step["grad_bias"])) < kTorchStep);
            adam.step(head, g.weight, g.bias);
            CHECK(worst(head.weight, blob().slice(step["weight"])) < kTorchStep);
            CHECK(worst(head.bias, blob().slice(step["bias"])) < kTorchStep);
        }
        CHECK(adam.steps() == 3);
    }
}

TEST_CASE("a training step is the gradients then Adam's step",
          "[learn][head]") {
    const Json data = json_file(dir() + "steps.json");
    const Json& c = data["cases"][0];
    learn::LinearHead head;
    head.inputs = learn::kFeatureCount;
    head.classes = c["classes"].get<int>();
    head.weight = blob().slice(c["weight0"]);
    head.bias = blob().slice(c["bias0"]);
    learn::LinearHead twin = head;
    std::vector<float> class_weights;
    for (const Json& w : c["class_weights"]) {
        class_weights.push_back(static_cast<float>(w.get<double>()));
    }
    const auto n = c["rows"].get<size_t>();
    const std::vector<float> x = formula(n * learn::kFeatureCount, 10, 64.0);
    const auto labels = c["steps"][0]["labels"].get<std::vector<int>>();
    learn::Adam adam(head);
    learn::Adam adam_twin(twin);
    const float loss = learn::head_train_step(head, adam, x.data(),
                                              labels.data(), n, class_weights);
    const auto g = learn::head_gradients(twin, x.data(), labels.data(), n,
                                         class_weights);
    adam_twin.step(twin, g.weight, g.bias);
    CHECK(loss == g.loss);
    CHECK(head.weight == twin.weight);
    CHECK(head.bias == twin.bias);
}

namespace {

// Chips whose red is the place's x; unreadable where int(x) % 7 == 3, as
// the script's store said.
class RedSource : public ChipSource {
public:
    std::vector<std::optional<ChipBytes>> fetch(
        const std::vector<ChipPlace>& places, int, const LearnProgress&,
        const LearnStop&) override {
        std::vector<std::optional<ChipBytes>> out;
        for (const ChipPlace& place : places) {
            const int x = static_cast<int>(place.pixel_x);
            if (x % 7 == 3) {
                out.emplace_back();
                continue;
            }
            ChipBytes chip(learn::kChipBytes, 0);
            for (size_t i = 0; i < chip.size(); i += 3) {
                chip[i] = static_cast<std::uint8_t>(x);
            }
            out.push_back(std::move(chip));
        }
        return out;
    }
};

// Row ``red`` of the given features for each chip.
class RowNet : public learn::FeatureNet {
public:
    std::vector<float> rows;
    std::optional<std::vector<float>> features(
        std::span<const std::uint8_t> chips,
        const std::function<bool()>&) const override {
        const size_t n = chips.size() / learn::kChipBytes;
        std::vector<float> out;
        for (size_t i = 0; i < n; ++i) {
            const size_t row = chips[i * learn::kChipBytes];
            out.insert(out.end(),
                       rows.begin() + static_cast<std::ptrdiff_t>(row * learn::kFeatureCount),
                       rows.begin() + static_cast<std::ptrdiff_t>((row + 1) * learn::kFeatureCount));
        }
        return out;
    }
};

}  // namespace

TEST_CASE("Suggest gives the class, its probability and every class's, as "
          "the Python app does from the same head", "[learn][head]") {
    const Json data = json_file(dir() + "suggest.json");
    REQUIRE(data["cases"].size() == 3);
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const auto classes = c["classes"].get<std::vector<std::string>>();
        const int n_classes = static_cast<int>(classes.size());
        const auto salt = c["weight_salt"].get<std::int64_t>();
        const auto n = c["rows"].get<size_t>();
        learn::LinearHead head;
        head.inputs = learn::kFeatureCount;
        head.classes = n_classes;
        head.weight = formula(static_cast<size_t>(n_classes) * learn::kFeatureCount,
                              salt, 2048.0);
        head.bias = formula(static_cast<size_t>(n_classes), salt + 50, 256.0);
        RedSource source;
        RowNet net;
        net.rows = formula(n * learn::kFeatureCount, salt * 10, 128.0);
        for (float& v : net.rows) v = std::abs(v);
        learn::ChipLearner learner(64, source, net);
        CHECK_THROWS_AS(learner.suggest({{"D:/a.tif", 1.0, 1.0}}),
                        std::logic_error);
        learner.set_head(head, classes);
        std::vector<ChipPlace> places;
        for (size_t i = 0; i < n; ++i) {
            places.push_back({"D:/a.tif", static_cast<double>(i), 1.0});
        }
        const auto got = learner.suggest(places);
        REQUIRE(got.size() == c["suggestions"].size());
        for (size_t i = 0; i < got.size(); ++i) {
            INFO("place " << i);
            const Json& want = c["suggestions"][i];
            REQUIRE(got[i].has_value() == !want.is_null());
            if (!got[i]) continue;
            CHECK(got[i]->class_name == want["class_name"].get<std::string>());
            CHECK(std::abs(got[i]->confidence - want["confidence"].get<double>()) <
                  1e-6);
            REQUIRE(got[i]->probabilities.size() == want["probabilities"].size());
            for (size_t k = 0; k < got[i]->probabilities.size(); ++k) {
                CHECK(got[i]->probabilities[k].first ==
                      want["probabilities"][k][0].get<std::string>());
                CHECK(std::abs(got[i]->probabilities[k].second -
                               want["probabilities"][k][1].get<double>()) < 1e-6);
            }
            CHECK(got[i]->describe() == want["describe"].get<std::string>());
        }
    }
}

TEST_CASE("the step loop runs, chooses and stops as the Python app's _fit",
          "[learn][head]") {
    const Json data = json_file(dir() + "fit.json");
    CHECK(data["min_steps"].get<int>() == kLearnMinSteps);
    CHECK(data["patience"].get<int>() == kLearnPatienceSteps);
    CHECK(data["batch"].get<int>() == kLearnBatch);
    CHECK(data["select_from"].get<int>() == kLearnSelectFrom);
    REQUIRE(data["cases"].size() == 7);
    const std::regex loss_number("loss [0-9]+\\.[0-9]{3}");
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const auto n_items = c["n_items"].get<size_t>();
        const auto n_val = c["n_val"].get<size_t>();
        const int classes = c["classes"].get<int>();
        learn::HeadTrainingData d;
        d.items = formula(n_items * 8, 3, 64.0);
        for (size_t i = 0; i < n_items; ++i) {
            d.labels.push_back(static_cast<int>(i % static_cast<size_t>(classes)));
        }
        d.held_out = formula(n_val * 8, 4, 64.0);
        for (size_t i = 0; i < n_val; ++i) {
            d.held_out_labels.push_back(static_cast<int>(i % static_cast<size_t>(classes)));
        }
        d.class_weights.assign(static_cast<size_t>(classes), 1.0f);
        NumpyGenerator rng(0);
        learn::LinearHead head = learn::LinearHead::initial(8, classes, rng);
        std::vector<learn::LinearHead> snapshots;
        const auto val_losses = c["val_losses"].get<std::vector<double>>();
        const learn::HeldOutScorer scorer = [&](const learn::LinearHead& h,
                                                int pass) {
            snapshots.push_back(h);
            const size_t right = static_cast<size_t>(pass) % (n_val + 1);
            return learn::HeldOutScore{
                val_losses.at(static_cast<size_t>(pass - 1)),
                static_cast<double>(static_cast<float>(right) /
                                    static_cast<float>(n_val))};
        };
        std::vector<std::tuple<std::string, std::int64_t, std::int64_t>> said;
        std::vector<learn::PassRecord> history;
        const learn::FitOutcome out = learn::fit_head(
            head, d, c["epochs"].get<int>(), rng,
            [&](const std::string& text, std::int64_t done, std::int64_t total) {
                said.emplace_back(std::regex_replace(text, loss_number, "loss #"),
                                  done, total);
            },
            {}, history, scorer);
        CHECK(out.best_epoch == c["best_epoch"].get<int>());
        CHECK(out.ran == c["ran"].get<int>());
        CHECK(out.steps == c["steps"].get<std::int64_t>());
        REQUIRE(history.size() == c["history"].size());
        for (size_t i = 0; i < history.size(); ++i) {
            const Json& want = c["history"][i];
            CHECK(history[i].pass == want["pass"].get<int>());
            CHECK(history[i].step == want["step"].get<std::int64_t>());
            CHECK(same_number(history[i].val_loss, optional_number(want["val_loss"])));
            CHECK(same_number(history[i].val_acc, optional_number(want["val_acc"])));
            CHECK(std::isfinite(history[i].loss));
        }
        REQUIRE(said.size() == c["progress"].size());
        for (size_t i = 0; i < said.size(); ++i) {
            const Json& want = c["progress"][i];
            CHECK(std::get<0>(said[i]) ==
                  std::regex_replace(want[0].get<std::string>(), loss_number,
                                     "loss #"));
            CHECK(std::get<1>(said[i]) == want[1].get<std::int64_t>());
            CHECK(std::get<2>(said[i]) == want[2].get<std::int64_t>());
        }
        // The head it ends with: the pass the Python app ended with.
        if (c["ended_with"].is_null()) {
            CHECK(snapshots.empty());
        } else {
            const auto ended = c["ended_with"].get<size_t>();
            REQUIRE(ended <= snapshots.size());
            CHECK(head.weight == snapshots[ended - 1].weight);
            CHECK(head.bias == snapshots[ended - 1].bias);
        }
    }
}

TEST_CASE("the step loop hears a stop between steps", "[learn][head]") {
    learn::HeadTrainingData d;
    d.items = formula(200 * 8, 3, 64.0);
    for (int i = 0; i < 200; ++i) d.labels.push_back(i % 2);
    d.class_weights = {1.0f, 1.0f};
    NumpyGenerator rng(0);
    learn::LinearHead head = learn::LinearHead::initial(8, 2, rng);
    const learn::LinearHead first = head;
    int asked = 0;
    std::vector<learn::PassRecord> history;
    // Four steps a pass: stopped at the sixth step, in the second pass.
    CHECK_THROWS_AS(learn::fit_head(head, d, 20, rng, {},
                                    [&] { return ++asked > 5; }, history),
                    LearnCancelled);
    CHECK(asked == 6);
    CHECK(history.size() == 1);
    CHECK(head.weight != first.weight);
}

TEST_CASE("the head starts as PyTorch's Linear does, uniform within "
          "1/sqrt(inputs)", "[learn][head]") {
    NumpyGenerator rng(0);
    const learn::LinearHead head = learn::LinearHead::initial(512, 3, rng);
    REQUIRE(head.weight.size() == 3 * 512);
    REQUIRE(head.bias.size() == 3);
    const float bound = 1.0f / std::sqrt(512.0f);
    float low = 1.0f;
    float high = -1.0f;
    for (const float w : head.weight) {
        CHECK(std::abs(w) <= bound);
        low = std::min(low, w);
        high = std::max(high, w);
    }
    for (const float b : head.bias) CHECK(std::abs(b) <= bound);
    // Spread over the range, not stuck at a value.
    CHECK(low < -0.9f * bound);
    CHECK(high > 0.9f * bound);
    NumpyGenerator again(0);
    CHECK(learn::LinearHead::initial(512, 3, again).weight == head.weight);
}
