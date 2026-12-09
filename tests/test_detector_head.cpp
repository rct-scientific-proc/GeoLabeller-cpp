// Find Objects' head and how it learns (learn/detector_head.h), against the
// Python app's app/detection/train.py run by tests/oracle/
// make_detector_head_fixtures.py: AdamW steps of the focal loss through
// the two-layer head with a given dropout mask, the class weights, the
// spreads, the normalisation by the train rows, the refusal and the
// probabilities. Then fit_focal's rules by their properties: it learns,
// keeps the best epoch, stops on patience and on Stop, and says so.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <regex>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/python_random.h"
#include "core/python_text.h"
#include "fixture_values.h"
#include "learn/detector_head.h"
#include "learn_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

constexpr float kTorchStep = 1e-5f;
constexpr size_t kHidden = learn::kDetectorHidden;

std::string dir() { return learn_fixtures("detector_head"); }

std::int64_t hash_at(std::int64_t i, std::int64_t salt) {
    return (i * 7919 + salt * 104729 + (i * i) % 1009) % 2003;
}

// The script's formula: whole numbers over ``scale``, exact in float32.
std::vector<float> formula(size_t n, std::int64_t salt, double scale) {
    std::vector<float> out(n);
    for (size_t k = 0; k < n; ++k) {
        const std::int64_t v = hash_at(static_cast<std::int64_t>(k), salt) - 1001;
        out[k] = static_cast<float>(static_cast<double>(v) / scale);
    }
    return out;
}

// The script's dropout mask: about four units in five kept.
std::vector<std::uint8_t> keep_mask(size_t n, std::int64_t salt) {
    std::vector<std::uint8_t> out(n);
    for (size_t k = 0; k < n; ++k) {
        out[k] = hash_at(static_cast<std::int64_t>(k), salt) % 5 != 0;
    }
    return out;
}

// The script's head_weights.
learn::DetectorHead formula_head(int inputs, int outputs, std::int64_t salt,
                                 double last_scale) {
    learn::DetectorHead head;
    head.inputs = inputs;
    head.outputs = outputs;
    head.weight0 = formula(kHidden * static_cast<size_t>(inputs), salt, 32768.0);
    head.bias0 = formula(kHidden, salt + 50, 32768.0);
    head.weight3 = formula(static_cast<size_t>(outputs) * kHidden, salt + 100,
                           last_scale);
    head.bias3 = formula(static_cast<size_t>(outputs), salt + 150, 1024.0);
    return head;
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

// The largest difference between every ``sample``-th of ``mine`` and
// ``theirs``.
float worst(const std::vector<float>& mine, const std::vector<float>& theirs,
            size_t sample = 1) {
    REQUIRE(theirs.size() == (mine.size() + sample - 1) / sample);
    float out = 0.0f;
    for (size_t i = 0; i < theirs.size(); ++i) {
        out = std::max(out, std::abs(mine[i * sample] - theirs[i]));
    }
    return out;
}

std::vector<float> floats_of(const Json& values) {
    std::vector<float> out;
    for (const Json& v : values) out.push_back(static_cast<float>(v.get<double>()));
    return out;
}

bool same_floats(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!same_number(a[i], b[i])) return false;
    }
    return true;
}

}  // namespace

TEST_CASE("the detector head's steps are PyTorch's to 1e-5: the focal "
          "loss, its gradients and AdamW", "[learn][detector_head]") {
    const Json data = json_file(dir() + "steps.json");
    REQUIRE(data["cases"].size() == 6);
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const int inputs = c["inputs"].get<int>();
        const int outputs = c["outputs"].get<int>();
        const auto n = c["rows"].get<size_t>();
        const auto sample = c["sample"].get<size_t>();
        const double gamma = c["gamma"].get<double>();
        learn::DetectorHead head =
            formula_head(inputs, outputs, c["salt"].get<std::int64_t>(),
                         c["last_scale"].get<double>());
        const std::vector<float> alpha = floats_of(c["alpha"]);
        learn::AdamW adamw(head);
        int number = 0;
        for (const Json& step : c["steps"]) {
            INFO("step " << ++number);
            const std::vector<float> x =
                formula(n * static_cast<size_t>(inputs),
                        step["x_salt"].get<std::int64_t>(), 256.0);
            const auto labels = step["labels"].get<std::vector<int>>();
            std::vector<std::uint8_t> keep;
            if (!step["keep_salt"].is_null()) {
                keep = keep_mask(n * kHidden, step["keep_salt"].get<std::int64_t>());
                CHECK(std::count(keep.begin(), keep.end(), 1) ==
                      step["kept"].get<std::ptrdiff_t>());
            }
            const learn::DetectorGradients g = learn::detector_gradients(
                head, x.data(), labels.data(), n, alpha, gamma,
                keep.empty() ? nullptr : keep.data());
            const auto loss = static_cast<float>(step["loss"].get<double>());
            CHECK(std::abs(g.loss - loss) <=
                  kTorchStep * std::max(1.0f, std::abs(loss)));
            if (!step["grads"].is_null()) {
                for (size_t p = 0; p < 4; ++p) {
                    INFO("gradient of " << learn::DetectorHead::kStateKeys[p]);
                    CHECK(worst(g.grads[p], blob().slice(step["grads"][p]),
                                p == 0 ? sample : 1) < kTorchStep);
                }
            }
            adamw.step(head, g);
            if (!step["params"].is_null()) {
                const auto params = head.parameters();
                for (size_t p = 0; p < 4; ++p) {
                    INFO(learn::DetectorHead::kStateKeys[p] << " after the step");
                    CHECK(worst(*params[p], blob().slice(step["params"][p]),
                                p == 0 ? sample : 1) < kTorchStep);
                }
            }
        }
        CHECK(adamw.steps() == 3);
    }
}

TEST_CASE("AdamW's decay is decoupled: with no gradient a weight is only "
          "shrunk by 1 - lr * weight_decay", "[learn][detector_head]") {
    // Large weights, so the shrink of one part in ten million shows.
    learn::DetectorHead head = formula_head(4, 2, 7, 16384.0);
    for (float& w : head.weight0) w = w * 4096.0f;
    const learn::DetectorHead before = head;
    learn::AdamW adamw(head);
    learn::DetectorGradients none;
    const auto params = head.parameters();
    for (size_t p = 0; p < 4; ++p) none.grads[p].assign(params[p]->size(), 0.0f);
    adamw.step(head, none);
    adamw.step(head, none);
    // In 32 bits, as PyTorch's mul_ takes the factor.
    const auto shrink = static_cast<float>(1.0 - 1e-3 * 1e-4);
    const auto was = before.parameters();
    size_t moved = 0;
    for (size_t p = 0; p < 4; ++p) {
        for (size_t i = 0; i < params[p]->size(); ++i) {
            const float want = (*was[p])[i] * shrink * shrink;
            CHECK((*params[p])[i] == want);
            if (want != (*was[p])[i]) ++moved;
        }
    }
    CHECK(moved > 0);
}

TEST_CASE("the network and the AdamW are those fit_focal builds",
          "[learn][detector_head]") {
    const Json built = json_file(dir() + "steps.json")["built"];
    CHECK(built["layers"] == Json::array({"Linear", "ReLU", "Dropout", "Linear"}));
    CHECK(built["hidden"].get<int>() == learn::kDetectorHidden);
    CHECK(built["dropout"].get<double>() == learn::kDetectorDropout);
    const auto keys = built["state_keys"].get<std::vector<std::string>>();
    REQUIRE(keys.size() == 4);
    for (size_t p = 0; p < 4; ++p) {
        CHECK(keys[p] == learn::DetectorHead::kStateKeys[p]);
    }
    const Json& adamw = built["adamw"];
    const learn::AdamWSettings settings;
    CHECK(adamw["lr"].get<double>() == settings.lr);
    CHECK(adamw["betas"][0].get<double>() == settings.beta1);
    CHECK(adamw["betas"][1].get<double>() == settings.beta2);
    CHECK(adamw["eps"].get<double>() == settings.eps);
    CHECK(adamw["weight_decay"].get<double>() == settings.weight_decay);
    // What learn::AdamW is: decoupled decay, no AMSGrad, minimising.
    CHECK(adamw["decoupled_weight_decay"].get<bool>());
    CHECK_FALSE(adamw["amsgrad"].get<bool>());
    CHECK_FALSE(adamw["maximize"].get<bool>());
    CHECK(built["patience"].get<int>() == learn::kDetectorPatience);
    CHECK(built["gamma"].get<double>() == learn::kFocalGamma);
    CHECK(built["hn_alpha"].get<double>() == learn::kBackgroundAlpha);
    CHECK(built["class_beta"].get<double>() == learn::kClassBeta);
    CHECK(built["spread_floor"].get<double>() == learn::kSpreadFloor);
    CHECK(built["splits"] == Json::array({learn::kSplitTrain,
                                          learn::kSplitValidate,
                                          learn::kSplitTest}));
}

TEST_CASE("make_head starts both layers as PyTorch's Linear does, its "
          "parameters keyed as PyTorch's state", "[learn][detector_head]") {
    NumpyGenerator rng(0);
    const learn::DetectorHead head = learn::make_head(512, 3, rng);
    REQUIRE(head.weight0.size() == kHidden * 512);
    REQUIRE(head.bias0.size() == kHidden);
    REQUIRE(head.weight3.size() == 3 * kHidden);
    REQUIRE(head.bias3.size() == 3);
    CHECK(head.shape(0) == std::vector<std::int64_t>{256, 512});
    CHECK(head.shape(1) == std::vector<std::int64_t>{256});
    CHECK(head.shape(2) == std::vector<std::int64_t>{3, 256});
    CHECK(head.shape(3) == std::vector<std::int64_t>{3});
    const auto params = head.parameters();
    CHECK(params[0] == &head.weight0);
    CHECK(params[1] == &head.bias0);
    CHECK(params[2] == &head.weight3);
    CHECK(params[3] == &head.bias3);
    // Within 1 / sqrt(fan_in) and spread over it: 512 in for the first
    // layer, 256 for the second.
    const auto within = [](const std::vector<float>& values, double fan_in) {
        const auto bound = static_cast<float>(1.0 / std::sqrt(fan_in));
        const auto [low, high] = std::minmax_element(values.begin(), values.end());
        CHECK(*low >= -bound);
        CHECK(*high <= bound);
        if (values.size() >= 200) {
            CHECK(*low < -0.9f * bound);
            CHECK(*high > 0.9f * bound);
        }
    };
    within(head.weight0, 512.0);
    within(head.bias0, 512.0);
    within(head.weight3, 256.0);
    within(head.bias3, 256.0);
    // The second layer's own bound, not the first's.
    CHECK(*std::max_element(head.weight3.begin(), head.weight3.end()) >
          static_cast<float>(1.0 / std::sqrt(512.0)));
    NumpyGenerator again(0);
    const learn::DetectorHead twin = learn::make_head(512, 3, again);
    CHECK(twin.weight0 == head.weight0);
    CHECK(twin.bias3 == head.bias3);
    NumpyGenerator other(1);
    CHECK(learn::make_head(512, 3, other).weight0 != head.weight0);
}

TEST_CASE("class_alphas as the Python app's: Cui's effective numbers, "
          "the background's 0.25", "[learn][detector_head]") {
    const Json data = json_file(dir() + "rules.json");
    REQUIRE(data["class_alphas"].size() == 11);
    for (const Json& c : data["class_alphas"]) {
        const auto counts = c["counts"].get<std::vector<std::int64_t>>();
        INFO("counts " << c["counts"].dump() << ", background "
                       << c["background"].get<bool>());
        const std::vector<float> got = learn::class_alphas(
            counts, c["hn_alpha"].get<double>(), c["beta"].get<double>(),
            c["background"].get<bool>());
        CHECK(same_floats(got, floats_of(c["alphas"])));
    }
    // The defaults are the app's.
    const std::vector<std::int64_t> counts = {500, 40, 7, 0};
    CHECK(learn::class_alphas(counts) ==
          learn::class_alphas(counts, 0.25, 0.999, true));
}

namespace {

// The script's spread_input.
std::vector<float> spread_input(const std::string& kind, size_t rows,
                                size_t cols, std::int64_t salt) {
    std::vector<float> X = formula(rows * cols, salt, 64.0);
    if (kind == "resnet") {
        for (size_t r = 0; r < rows; ++r) {
            for (size_t c = 0; c < cols; ++c) {
                float& v = X[r * cols + c];
                v = std::max(v, 0.0f);
                if (c % 4 == 0) v = v / 4096.0f;
                if (c % 7 == 0) v = 0.0f;
                if (c == 5) v = 0.75f;
            }
        }
    } else if (kind == "large") {
        X = formula(rows * cols, salt, 1.0 / 16.0);
        for (float& v : X) v = v + 131072.0f;
    } else if (kind == "constant") {
        std::fill(X.begin(), X.end(), 2.5f);
    } else if (kind == "mostly") {
        for (size_t r = 0; r < rows; ++r) {
            for (size_t c = 3; c < cols; ++c) X[r * cols + c] = 0.0f;
        }
    }
    return X;
}

}  // namespace

TEST_CASE("spread as the Python app's: numpy's float32 spread, floored at "
          "a tenth of the median", "[learn][detector_head]") {
    const Json data = json_file(dir() + "rules.json");
    REQUIRE(data["spread"].size() == 7);
    for (const Json& c : data["spread"]) {
        INFO(c["name"].get<std::string>());
        const auto rows = c["rows"].get<size_t>();
        const auto cols = c["cols"].get<size_t>();
        const std::vector<float> X = spread_input(
            c["kind"].get<std::string>(), rows, cols, c["salt"].get<std::int64_t>());
        const std::vector<float> got = learn::spread(X.data(), rows, cols);
        const std::vector<float> want = floats_of(c["spread"]);
        REQUIRE(got.size() == want.size());
        // numpy's own order of summing gives numpy's bits.
        CHECK(same_floats(got, want));
        for (size_t i = 0; i < got.size(); ++i) {
            CHECK(std::abs(got[i] - want[i]) <= 1e-6f * std::abs(want[i]));
        }
    }
}

TEST_CASE("fit_focal normalises by the train rows alone, as the Python "
          "app's", "[learn][detector_head]") {
    const Json c = json_file(dir() + "rules.json")["fit_normalisation"];
    const auto rows = c["rows"].get<size_t>();
    const auto cols = c["cols"].get<size_t>();
    const auto split = c["split"].get<std::vector<int>>();
    const auto labels = c["labels"].get<std::vector<int>>();
    std::vector<float> X = formula(rows * cols, c["salt"].get<std::int64_t>(), 64.0);
    const auto offset = static_cast<float>(c["offset"].get<double>());
    std::vector<size_t> train_rows;
    for (size_t r = 0; r < rows; ++r) {
        if (split[r] != learn::kSplitTrain) {
            for (size_t k = 0; k < cols; ++k) X[r * cols + k] = X[r * cols + k] + offset;
        } else {
            train_rows.push_back(r);
        }
    }
    learn::FocalFitOptions options;
    options.max_epochs = 1;
    const learn::Fitted fitted = learn::fit_focal(
        X, cols, labels, split, c["outputs"].get<int>(), options);
    CHECK(same_floats(fitted.mean, floats_of(c["mean"])));
    CHECK(same_floats(fitted.spread, floats_of(c["std"])));
    CHECK(fitted.mean == learn::column_mean(X.data(), cols, train_rows));
    CHECK(fitted.spread == learn::spread(X.data(), cols, train_rows));
    CHECK(fitted.epochs == 1);
    CHECK(fitted.best_epoch == 1);
}

TEST_CASE("fit_focal refuses a set with nothing in the training split, in "
          "the Python app's words", "[learn][detector_head]") {
    const std::string words =
        json_file(dir() + "rules.json")["refusal"].get<std::string>();
    CHECK(words == learn::kNothingToLearn);
    const std::vector<float> X = formula(12 * 4, 3, 64.0);
    const std::vector<int> y(12, 0);
    std::vector<int> split;
    for (int i = 0; i < 6; ++i) {
        split.push_back(learn::kSplitValidate);
        split.push_back(learn::kSplitTest);
    }
    try {
        (void)learn::fit_focal(X, 4, y, split, 2);
        FAIL("learnt from nothing");
    } catch (const LearnRefused& e) {
        CHECK(std::string(e.what()) == words);
    }
}

TEST_CASE("fit_focal refuses a NaN or infinity it would learn from or "
          "check on, and a loss that was never a number, in the Python "
          "app's words", "[learn][detector_head]") {
    const Json cases = json_file(dir() + "rules.json")["not_a_number"];
    REQUIRE(cases.size() == 4);
    for (const Json& c : cases) {
        INFO(c["name"].get<std::string>());
        std::vector<float> X = formula(12 * 4, 3, 64.0);
        if (!c["row"].is_null()) {
            X[c["row"].get<size_t>() * 4 + 2] =
                c["value"] == "nan" ? std::numeric_limits<float>::quiet_NaN()
                                    : std::numeric_limits<float>::infinity();
        }
        std::vector<int> y;
        std::vector<int> split;
        for (int i = 0; i < 12; ++i) y.push_back(i % 2);
        for (int i = 0; i < 3; ++i) {
            for (const int s : {learn::kSplitTrain, learn::kSplitValidate,
                                learn::kSplitTrain, learn::kSplitTest}) {
                split.push_back(s);
            }
        }
        learn::FocalFitOptions options;
        options.max_epochs = 2;
        options.alpha = std::vector<float>{
            c["weight"] == "nan" ? std::numeric_limits<float>::quiet_NaN()
                                 : 1.0f,
            1.0f};
        std::string text;
        try {
            (void)learn::fit_focal(X, 4, y, split, 2, options);
        } catch (const LearnRefused& e) {
            text = e.what();
        }
        CHECK(text == c["text"].get<std::string>());
    }
    CHECK(std::string(learn::kNotANumber) ==
          cases[0]["text"].get<std::string>());
    CHECK(std::string(learn::kLossNotANumber) ==
          cases[3]["text"].get<std::string>());
}

TEST_CASE("the probabilities are Detector.probabilities': normalised, the "
          "head without dropout, softmax", "[learn][detector_head]") {
    const Json data = json_file(dir() + "probabilities.json");
    REQUIRE(data["cases"].size() == 2);
    for (const Json& c : data["cases"]) {
        INFO(c["name"].get<std::string>());
        const int inputs = c["inputs"].get<int>();
        const int outputs = c["outputs"].get<int>();
        const auto n = c["rows"].get<size_t>();
        const auto salt = c["salt"].get<std::int64_t>();
        const learn::DetectorHead head = formula_head(inputs, outputs, salt, 1024.0);
        const auto width = static_cast<size_t>(inputs);
        const std::vector<float> mean = formula(width, salt + 1, 64.0);
        std::vector<float> spread = formula(width, salt + 2, 256.0);
        for (float& s : spread) s = std::abs(s) + 0.5f;
        const std::vector<float> X = formula(n * width, salt + 3, 32.0);
        const std::vector<float> got =
            learn::head_probabilities(head, mean, spread, X.data(), n);
        CHECK(worst(got, floats_of(c["probabilities"])) < 1e-6f);
        learn::Fitted fitted;
        fitted.head = head;
        fitted.mean = mean;
        fitted.spread = spread;
        CHECK(fitted.probabilities(X.data(), n) == got);
    }
}

TEST_CASE("focal_loss and its gradient by the logits", "[learn][detector_head]") {
    const std::vector<float> logits = {0.5f, -1.0f, 2.0f, 0.1f,  0.2f, 0.3f,
                                       -3.0f, 4.0f, 0.0f, 1.5f, -0.5f, 0.25f};
    const std::vector<int> targets = {2, 0, 1, 1};
    const std::vector<float> alpha = {0.25f, 1.5f, 0.75f};
    std::vector<float> grad(logits.size());
    const float loss =
        learn::focal_loss_gradient(logits.data(), targets.data(), 4, 3, alpha,
                                   learn::kFocalGamma, grad.data());
    CHECK(loss == learn::focal_loss(logits.data(), targets.data(), 4, 3, alpha));
    // Row by row: -alpha[t] (1 - p_t)^2 log p_t, averaged.
    double want = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        const float* z = logits.data() + i * 3;
        double sum = 0.0;
        for (size_t c = 0; c < 3; ++c) sum += std::exp(double{z[c]});
        const double p = std::exp(double{z[targets[i]]}) / sum;
        want += -alpha[static_cast<size_t>(targets[i])] * (1 - p) * (1 - p) *
                std::log(p);
    }
    CHECK(std::abs(loss - want / 4) < 1e-6);
    // The gradient against central differences.
    for (size_t i = 0; i < logits.size(); ++i) {
        std::vector<float> up = logits;
        std::vector<float> down = logits;
        up[i] += 0.01f;
        down[i] -= 0.01f;
        const double slope =
            (double{learn::focal_loss(up.data(), targets.data(), 4, 3, alpha)} -
             learn::focal_loss(down.data(), targets.data(), 4, 3, alpha)) /
            (double{up[i]} - down[i]);
        INFO("logit " << i);
        CHECK(std::abs(grad[i] - slope) < 2e-4);
    }
    // Gamma nought: the alpha-weighted cross-entropy, averaged by rows.
    const float plain = learn::focal_loss(logits.data(), targets.data(), 4, 3,
                                          alpha, 0.0);
    double cross = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        const float* z = logits.data() + i * 3;
        double sum = 0.0;
        for (size_t c = 0; c < 3; ++c) sum += std::exp(double{z[c]});
        cross += -alpha[static_cast<size_t>(targets[i])] *
                 std::log(std::exp(double{z[targets[i]]}) / sum);
    }
    CHECK(std::abs(plain - cross / 4) < 1e-6);
    CHECK_THROWS_AS(learn::focal_loss(logits.data(), targets.data(), 4, 3,
                                      std::vector<float>{1.0f, 1.0f}),
                    std::invalid_argument);
}

// -- fit_focal by its properties --------------------------------------------

namespace {

struct Synthetic {
    std::vector<float> X;
    std::vector<int> y;
    std::vector<int> split;
    size_t columns = 0;
};

// Rows of ``columns`` uniform numbers in [-1, 1), label r % outputs; a
// row's own label's column raised by ``signal`` (0: nothing to learn).
// Fourteen in twenty train, three validate, three test.
Synthetic synthetic(size_t rows, size_t columns, int outputs, double signal,
                    std::uint64_t seed) {
    Synthetic s;
    s.columns = columns;
    NumpyGenerator rng(seed);
    for (size_t r = 0; r < rows; ++r) {
        const int label = static_cast<int>(r % static_cast<size_t>(outputs));
        for (size_t c = 0; c < columns; ++c) {
            double v = rng.next_double() * 2.0 - 1.0;
            if (static_cast<int>(c) == label) v += signal;
            s.X.push_back(static_cast<float>(v));
        }
        s.y.push_back(label);
        const size_t part = r % 20;
        s.split.push_back(part < 14   ? learn::kSplitTrain
                          : part < 17 ? learn::kSplitValidate
                                      : learn::kSplitTest);
    }
    return s;
}

// Labels drawn at random: nothing to learn, so the head overfits the train
// rows and the validation loss turns up.
Synthetic noise_labels(size_t rows, size_t columns, int outputs,
                       std::uint64_t seed) {
    Synthetic s = synthetic(rows, columns, outputs, 0.0, seed);
    NumpyGenerator rng(seed + 100);
    for (int& label : s.y) {
        label = static_cast<int>(rng.interval(static_cast<std::uint64_t>(outputs - 1)));
    }
    return s;
}

std::vector<size_t> rows_in(const Synthetic& s, int split) {
    std::vector<size_t> out;
    for (size_t r = 0; r < s.y.size(); ++r) {
        if (s.split[r] == split) out.push_back(r);
    }
    return out;
}

// The focal loss of ``fitted`` on ``rows``, worked from outside: the rows
// normalised by its mean and spread, the head's logits, the train rows'
// class weights.
double loss_on(const learn::Fitted& fitted, const Synthetic& s,
               const std::vector<size_t>& rows, int outputs) {
    std::vector<float> x;
    std::vector<int> labels;
    for (const size_t r : rows) {
        for (size_t k = 0; k < s.columns; ++k) {
            x.push_back((s.X[r * s.columns + k] - fitted.mean[k]) / fitted.spread[k]);
        }
        labels.push_back(s.y[r]);
    }
    std::vector<std::int64_t> counts(static_cast<size_t>(outputs), 0);
    for (const size_t r : rows_in(s, learn::kSplitTrain)) {
        ++counts[static_cast<size_t>(s.y[r])];
    }
    std::vector<float> logits(rows.size() * static_cast<size_t>(outputs));
    fitted.head.logits(x.data(), rows.size(), logits.data());
    return learn::focal_loss(logits.data(), labels.data(), rows.size(), outputs,
                             learn::class_alphas(counts));
}

struct Said {
    std::vector<std::string> texts;
    std::vector<std::int64_t> done;
    std::vector<std::int64_t> total;
    LearnProgress progress() {
        return [this](const std::string& text, std::int64_t d, std::int64_t t) {
            texts.push_back(text);
            done.push_back(d);
            total.push_back(t);
        };
    }
};

}  // namespace

TEST_CASE("fit_focal learns a separable set", "[learn][detector_head]") {
    const Synthetic s = synthetic(600, 16, 3, 3.0, 7);
    learn::FocalFitOptions options;
    options.batch = 32;
    options.max_epochs = 40;
    const learn::Fitted fitted =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    CHECK(fitted.head.inputs == 16);
    CHECK(fitted.head.outputs == 3);
    CHECK(fitted.best_epoch >= 1);
    CHECK(fitted.best_epoch <= fitted.epochs);
    CHECK(std::isfinite(fitted.loss));
    const std::vector<size_t> test = rows_in(s, learn::kSplitTest);
    std::vector<float> X;
    for (const size_t r : test) {
        X.insert(X.end(), s.X.begin() + static_cast<std::ptrdiff_t>(r * s.columns),
                 s.X.begin() + static_cast<std::ptrdiff_t>((r + 1) * s.columns));
    }
    const std::vector<float> p = fitted.probabilities(X.data(), test.size());
    size_t right = 0;
    for (size_t i = 0; i < test.size(); ++i) {
        const float* row = p.data() + i * 3;
        CHECK(std::abs(row[0] + row[1] + row[2] - 1.0f) < 1e-5f);
        const auto said = std::max_element(row, row + 3) - row;
        if (said == s.y[test[i]]) ++right;
    }
    CHECK(static_cast<double>(right) / static_cast<double>(test.size()) >= 0.95);
    // The validation loss it kept is low: far under a guess's.
    CHECK(fitted.loss < 0.05);
}

TEST_CASE("fit_focal returns the best epoch's head and stops after "
          "patience epochs without a better one", "[learn][detector_head]") {
    const Synthetic s = noise_labels(200, 12, 3, 11);
    const std::vector<size_t> validate = rows_in(s, learn::kSplitValidate);
    for (const int patience : {3, 7}) {
        INFO("patience " << patience);
        learn::FocalFitOptions options;
        options.batch = 16;
        options.max_epochs = 300;
        options.patience = patience;
        Said said;
        const learn::Fitted fitted = learn::fit_focal(
            s.X, s.columns, s.y, s.split, 3, options, said.progress());
        // Overfitting turned the validation loss up: stopped early, as
        // many epochs after the best as the patience.
        CHECK(fitted.epochs < options.max_epochs);
        CHECK(fitted.epochs == fitted.best_epoch + patience);
        CHECK(fitted.best_epoch > 1);
        // The head it returns is the best epoch's: its validation loss is
        // the one kept, and the last epoch's was worse.
        CHECK(loss_on(fitted, s, validate, 3) == fitted.loss);
        REQUIRE(said.texts.size() == static_cast<size_t>(fitted.epochs));
        CHECK(said.texts[static_cast<size_t>(fitted.best_epoch - 1)] ==
              "Learning: epoch " + std::to_string(fitted.best_epoch) +
                  ", validation loss " + python_fixed(fitted.loss, 4));
        const std::regex number("validation loss ([0-9.]+)$");
        std::smatch m;
        REQUIRE(std::regex_search(said.texts.back(), m, number));
        CHECK(std::stod(m[1].str()) > fitted.loss);
    }
    // Patience never runs out: every epoch is run.
    learn::FocalFitOptions options;
    options.batch = 16;
    options.max_epochs = 12;
    options.patience = 1000;
    const learn::Fitted all =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    CHECK(all.epochs == 12);
    CHECK(loss_on(all, s, validate, 3) == all.loss);
}

TEST_CASE("fit_focal's mean, spread and class weights come from the train "
          "rows alone", "[learn][detector_head]") {
    Synthetic s = synthetic(300, 8, 3, 3.0, 5);
    // Validate and test rows far off, and mostly of class 1.
    for (size_t r = 0; r < s.y.size(); ++r) {
        if (s.split[r] == learn::kSplitTrain) continue;
        for (size_t k = 0; k < s.columns; ++k) s.X[r * s.columns + k] += 500.0f;
        if (r % 2 == 0) s.y[r] = 1;
    }
    const std::vector<size_t> train = rows_in(s, learn::kSplitTrain);
    learn::FocalFitOptions options;
    options.max_epochs = 3;
    const learn::Fitted fitted =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    CHECK(fitted.mean == learn::column_mean(s.X.data(), s.columns, train));
    CHECK(fitted.spread == learn::spread(s.X.data(), s.columns, train));
    for (const float m : fitted.mean) CHECK(std::abs(m) < 2.0f);

    // The class weights are class_alphas of the train rows' counts: given
    // those, the same head; given all the rows' counts, another.
    std::vector<std::int64_t> train_counts(3, 0);
    std::vector<std::int64_t> all_counts(3, 0);
    for (size_t r = 0; r < s.y.size(); ++r) {
        ++all_counts[static_cast<size_t>(s.y[r])];
        if (s.split[r] == learn::kSplitTrain) ++train_counts[static_cast<size_t>(s.y[r])];
    }
    REQUIRE(learn::class_alphas(train_counts) != learn::class_alphas(all_counts));
    learn::FocalFitOptions given = options;
    given.alpha = learn::class_alphas(train_counts);
    const learn::Fitted same =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 3, given);
    CHECK(same.head.weight0 == fitted.head.weight0);
    CHECK(same.head.bias3 == fitted.head.bias3);
    CHECK(same.loss == fitted.loss);
    given.alpha = learn::class_alphas(all_counts);
    const learn::Fitted other =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 3, given);
    CHECK(other.head.weight3 != fitted.head.weight3);
}

TEST_CASE("fit_focal without validation rows judges by the train rows",
          "[learn][detector_head]") {
    Synthetic s = synthetic(120, 6, 2, 2.0, 9);
    for (int& part : s.split) {
        if (part == learn::kSplitValidate) part = learn::kSplitTest;
    }
    learn::FocalFitOptions options;
    options.max_epochs = 5;
    const learn::Fitted fitted =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 2, options);
    CHECK(loss_on(fitted, s, rows_in(s, learn::kSplitTrain), 2) == fitted.loss);
}

TEST_CASE("fit_focal hears Stop before each batch", "[learn][detector_head]") {
    // 100 rows, 70 of them train: seven batches of ten an epoch.
    const Synthetic s = synthetic(100, 6, 2, 2.0, 3);
    learn::FocalFitOptions options;
    options.batch = 10;
    options.max_epochs = 5;
    int asked = 0;
    Said said;
    CHECK_THROWS_AS(learn::fit_focal(s.X, s.columns, s.y, s.split, 2, options,
                                     said.progress(), [&] { return true; }),
                    LearnCancelled);
    CHECK(said.texts.empty());
    // Stopped at the third batch of the second epoch.
    CHECK_THROWS_AS(learn::fit_focal(s.X, s.columns, s.y, s.split, 2, options,
                                     said.progress(),
                                     [&] { return ++asked == 10; }),
                    LearnCancelled);
    CHECK(asked == 10);
    CHECK(said.texts.size() == 1);
    // Never stopped: asked before every batch of every epoch.
    asked = 0;
    const learn::Fitted fitted =
        learn::fit_focal(s.X, s.columns, s.y, s.split, 2, options, {},
                         [&] { return ++asked < 0; });
    CHECK(asked == 7 * fitted.epochs);
}

TEST_CASE("fit_focal says each epoch's validation loss as the Python app "
          "does", "[learn][detector_head]") {
    const Synthetic s = synthetic(90, 5, 3, 2.0, 4);
    learn::FocalFitOptions options;
    options.max_epochs = 6;
    options.patience = 100;
    Said said;
    const learn::Fitted fitted = learn::fit_focal(
        s.X, s.columns, s.y, s.split, 3, options, said.progress());
    CHECK(fitted.epochs == 6);
    REQUIRE(said.texts.size() == 6);
    const std::regex shape("Learning: epoch ([0-9]+), validation loss [0-9]+\\.[0-9]{4}");
    for (size_t i = 0; i < said.texts.size(); ++i) {
        INFO(said.texts[i]);
        std::smatch m;
        REQUIRE(std::regex_match(said.texts[i], m, shape));
        CHECK(m[1].str() == std::to_string(i + 1));
        CHECK(said.done[i] == static_cast<std::int64_t>(i + 1));
        CHECK(said.total[i] == 6);
    }
    // No epochs asked for: one is run, and said as one of one.
    options.max_epochs = 0;
    Said once;
    const learn::Fitted one = learn::fit_focal(s.X, s.columns, s.y, s.split, 3,
                                               options, once.progress());
    CHECK(one.epochs == 1);
    CHECK(one.best_epoch == 1);
    REQUIRE(once.texts.size() == 1);
    CHECK(once.done[0] == 1);
    CHECK(once.total[0] == 1);
}

TEST_CASE("fit_focal is the same from the same seed, and refuses labels "
          "past its outputs", "[learn][detector_head]") {
    const Synthetic s = synthetic(80, 6, 3, 2.0, 2);
    learn::FocalFitOptions options;
    options.max_epochs = 3;
    const learn::Fitted a = learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    const learn::Fitted b = learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    CHECK(a.head.weight0 == b.head.weight0);
    CHECK(a.loss == b.loss);
    options.seed = 1;
    const learn::Fitted c = learn::fit_focal(s.X, s.columns, s.y, s.split, 3, options);
    CHECK(c.head.weight0 != a.head.weight0);
    CHECK_THROWS_AS(learn::fit_focal(s.X, s.columns, s.y, s.split, 2, options),
                    std::invalid_argument);
    CHECK_THROWS_AS(learn::fit_focal(s.X, s.columns + 1, s.y, s.split, 3, options),
                    std::invalid_argument);
}
