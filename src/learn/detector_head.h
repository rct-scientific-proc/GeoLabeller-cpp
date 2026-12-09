#pragma once

// What Find Objects learns: the C++ of the Python app's
// app/detection/train.py. A small head on ResNet18's 512 numbers a place -
// Linear(inputs, 256), ReLU, Dropout(0.2), Linear(256, outputs), output 0
// the background - learnt with the focal loss and AdamW, epoch by epoch,
// the epoch with the best validation loss kept.
//
// Pure arithmetic: no ONNX Runtime here, but it lives with the rest of the
// learning.
//
// Worked in 32-bit floats in PyTorch's order where PyTorch rounds (the
// dropout's 1.25, AdamW's update), the sums in double and rounded once,
// so one step from given weights, a given batch and a given dropout mask
// comes out as PyTorch's (tests/oracle/make_detector_head_fixtures.py; the
// test allows 1e-5). The random draws - the first weights, each epoch's
// order, the dropout - are this program's own (numpy's PCG64 from the
// seed), not PyTorch's numbers.
//
// The means and spreads are numpy's float32 to the bit for two features
// or more (numpy sums down the rows one at a time; one feature alone it
// sums pairwise, which this does not copy).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "core/chip_source.h"
#include "core/python_random.h"

namespace geolabeller::learn {

// The training set's splits (trainingset.py's TRAIN, VALIDATE, TEST).
inline constexpr int kSplitTrain = 0;
inline constexpr int kSplitValidate = 1;
inline constexpr int kSplitTest = 2;

inline constexpr int kDetectorHidden = 256;
inline constexpr double kDetectorDropout = 0.2;
inline constexpr double kSpreadFloor = 0.1;         // SPREAD_FLOOR
inline constexpr double kFocalGamma = 2.0;          // GAMMA
inline constexpr double kBackgroundAlpha = 0.25;    // HN_ALPHA
inline constexpr double kClassBeta = 0.999;         // CLASS_BETA
inline constexpr int kDetectorPatience = 10;        // PATIENCE
inline constexpr double kDetectorLearningRate = 1e-3;
inline constexpr double kDetectorWeightDecay = 1e-4;

// fit_focal's word when no row is in the training split, as Python's
// ValueError says it.
inline constexpr std::string_view kNothingToLearn =
    "nothing in the training split to learn from";
// ... when a row it learns from or checks on is NaN or infinite,
inline constexpr std::string_view kNotANumber =
    "a description to learn from is not a number (NaN or infinity): the "
    "training set is damaged";
// ... and when no epoch's loss was a number.
inline constexpr std::string_view kLossNotANumber =
    "the training went wrong: its loss was not a number in any epoch";

// make_head's network: Sequential(Linear(inputs, 256), ReLU(),
// Dropout(0.2), Linear(256, outputs)). Its parameters are PyTorch's state,
// key for key: "0.weight" (256 rows of inputs), "0.bias", "3.weight"
// (outputs rows of 256), "3.bias".
struct DetectorHead {
    int inputs = 0;
    int outputs = 0;
    std::vector<float> weight0;
    std::vector<float> bias0;
    std::vector<float> weight3;
    std::vector<float> bias3;

    static constexpr std::array<std::string_view, 4> kStateKeys = {
        "0.weight", "0.bias", "3.weight", "3.bias"};

    // The four in kStateKeys' order.
    std::array<std::vector<float>*, 4> parameters();
    std::array<const std::vector<float>*, 4> parameters() const;
    // The shape of parameter ``which`` (0..3) as PyTorch has it.
    std::vector<std::int64_t> shape(size_t which) const;

    // The outputs for ``n`` rows of ``inputs`` numbers, as the head is in
    // eval mode (no dropout): ``out`` holds n * outputs.
    void logits(const float* x, size_t n, float* out) const;
};

// torch.nn.Linear's start for both layers: every weight and bias drawn
// evenly within 1 / sqrt(fan_in) of zero (inputs for the first layer, 256
// for the second), in PyTorch's order: 0.weight, 0.bias, 3.weight, 3.bias.
DetectorHead make_head(int inputs, int outputs, NumpyGenerator& rng);

// Each column's mean over ``rows`` of X (``columns`` numbers a row), as
// numpy's X[rows].mean(axis=0) of float32.
std::vector<float> column_mean(const float* X, size_t columns,
                               std::span<const size_t> rows);

// spread(): each column's standard deviation (numpy's, ddof 0, float32)
// over ``rows`` of X, never under kSpreadFloor of the median one (of the
// median of those above nought when that is nought), plus 1e-6; all
// 1 + 1e-6 when no column varies.
std::vector<float> spread(const float* X, size_t columns,
                          std::span<const size_t> rows);
// ... over every row of an X of ``rows`` rows.
std::vector<float> spread(const float* X, size_t rows, size_t columns);

// class_alphas(): the focal loss's weight of each output. The background
// (output 0, when ``background``) ``hn_alpha``; each class by its
// effective number of examples, (1 - beta) / (1 - beta^n) with n at least
// one, scaled so the classes' weights average 1. In doubles, returned as
// floats.
std::vector<float> class_alphas(std::span<const std::int64_t> counts,
                                double hn_alpha = kBackgroundAlpha,
                                double beta = kClassBeta,
                                bool background = true);

// focal_loss(): -alpha[y] (1 - p_y)^gamma log p_y, averaged over the n
// rows of ``logits`` (``outputs`` a row).
float focal_loss(const float* logits, const int* targets, size_t n,
                 int outputs, std::span<const float> alpha,
                 double gamma = kFocalGamma);
// ... and its gradient by the logits, into ``grad`` (n * outputs).
float focal_loss_gradient(const float* logits, const int* targets, size_t n,
                          int outputs, std::span<const float> alpha,
                          double gamma, float* grad);

struct DetectorGradients {
    float loss = 0.0f;
    // As the head's parameters, in kStateKeys' order.
    std::array<std::vector<float>, 4> grads;
};

// The focal loss of a batch through the head and its gradients by the
// four parameters. ``keep``, when given, is the dropout's choice for each
// of the n * 256 hidden units (1 = kept): a kept unit is scaled by
// 1 / (1 - kDetectorDropout) in 32 bits, as PyTorch's dropout scales it.
// None given = eval mode, no dropout.
DetectorGradients detector_gradients(const DetectorHead& head, const float* x,
                                     const int* targets, size_t n,
                                     std::span<const float> alpha,
                                     double gamma = kFocalGamma,
                                     const std::uint8_t* keep = nullptr);

struct AdamWSettings {
    double lr = kDetectorLearningRate;
    double beta1 = 0.9;
    double beta2 = 0.999;
    double eps = 1e-8;
    double weight_decay = kDetectorWeightDecay;
};

// torch.optim.AdamW: each parameter first shrunk by 1 - lr * weight_decay
// (decoupled: the decay is not in the moments), then Adam's update with
// its bias corrections, operation by operation as PyTorch's single-tensor
// step does it on the CPU.
class AdamW {
public:
    explicit AdamW(const DetectorHead& head, AdamWSettings settings = {});

    void step(DetectorHead& head, const DetectorGradients& gradients);
    std::int64_t steps() const { return steps_; }
    const AdamWSettings& settings() const { return settings_; }

private:
    AdamWSettings settings_;
    std::int64_t steps_ = 0;
    std::array<std::vector<float>, 4> exp_avg_;
    std::array<std::vector<float>, 4> exp_avg_sq_;
};

// Detector.probabilities: (X - mean) / spread in 32 bits, the head in eval
// mode, softmax: n rows of outputs.
std::vector<float> head_probabilities(const DetectorHead& head,
                                      std::span<const float> mean,
                                      std::span<const float> spread,
                                      const float* X, size_t n);

struct FocalFitOptions {
    int batch = 64;
    int max_epochs = 100;
    int patience = kDetectorPatience;
    std::uint64_t seed = 0;
    // The focal loss's weights; none = class_alphas of the train rows'
    // counts.
    std::optional<std::vector<float>> alpha;
    double gamma = kFocalGamma;
};

// What fit_focal returns.
struct Fitted {
    DetectorHead head;          // the best epoch's
    std::vector<float> mean;    // of the train rows
    std::vector<float> spread;  // their spread() (Python's std)
    int epochs = 0;             // run
    int best_epoch = 0;         // the one kept
    double loss = 0.0;          // its validation loss (training's, without)

    std::vector<float> probabilities(const float* X, size_t n) const {
        return head_probabilities(head, mean, spread, X, n);
    }
};

// fit_focal(): a head learnt on the rows of X (``columns`` numbers a row)
// whose ``split`` is kSplitTrain, normalised by those rows' mean and
// spread. Each epoch the train rows in a fresh random order, in batches of
// ``batch``, an AdamW step each with dropout; then the focal loss of the
// validation rows (the train rows when there are none) in eval mode. The
// head of the epoch whose loss beat the best by 1e-6 is kept, and learning
// stops after ``patience`` epochs without one.
//
// Progress after each epoch: "Learning: epoch N, validation loss 0.1234"
// with (N, max_epochs), max_epochs at least 1. ``stop`` is asked before
// each batch (the Python app asks before each epoch); a stop throws
// LearnCancelled. Throws LearnRefused(kNothingToLearn) when no row is in
// the training split, LearnRefused(kNotANumber) when a row it learns from
// or checks on is NaN or infinite, LearnRefused(kLossNotANumber) when no
// epoch's loss was a number.
Fitted fit_focal(std::span<const float> X, size_t columns,
                 std::span<const int> y, std::span<const int> split,
                 int outputs, const FocalFitOptions& options = {},
                 const LearnProgress& progress = {},
                 const LearnStop& stop = {});

}  // namespace geolabeller::learn
