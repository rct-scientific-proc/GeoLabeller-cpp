#pragma once

// The part of the learner that learns: dropout and one linear layer on
// ResNet18's 512 features, trained by weighted cross-entropy and Adam -
// the head the Python app puts on its frozen network
// (app/model_review/learner.py: Dropout(0.2), Linear(512, classes),
// CrossEntropyLoss(weight=...), Adam(lr=1e-3, weight_decay=1e-4)).
//
// Worked in 32-bit floats in PyTorch's order of operations, so one step
// from given weights and a given batch comes out as PyTorch's does (the
// test allows 1e-5). Adam's weight decay is PyTorch's Adam's: the weights
// times the decay added to the gradient (L2), not AdamW's shrinking of
// the weights.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/python_random.h"

namespace geolabeller::learn {

// What the dropout drops, of each feature, while training.
inline constexpr double kHeadDropout = 0.2;

struct LinearHead {
    int inputs = 0;
    int classes = 0;
    std::vector<float> weight;      // classes rows of inputs
    std::vector<float> bias;        // one a class

    // torch.nn.Linear's start: every weight and bias drawn evenly within
    // 1 / sqrt(inputs) of zero (PyTorch's own draws differ).
    static LinearHead initial(int inputs, int classes, NumpyGenerator& rng);

    // The head's outputs for ``n`` rows of ``inputs`` features: ``out``
    // holds n * classes. No dropout: the head as it suggests.
    void logits(const float* x, size_t n, float* out) const;
};

struct AdamSettings {
    double lr = 1e-3;
    double beta1 = 0.9;
    double beta2 = 0.999;
    double eps = 1e-8;
    double weight_decay = 1e-4;
};

class Adam {
public:
    explicit Adam(const LinearHead& head, AdamSettings settings = {});

    // One update of ``head`` from these gradients (as long as its weight
    // and bias).
    void step(LinearHead& head, const std::vector<float>& grad_weight,
              const std::vector<float>& grad_bias);
    std::int64_t steps() const { return steps_; }

private:
    void update(std::vector<float>& param, const std::vector<float>& grad,
                std::vector<float>& exp_avg, std::vector<float>& exp_avg_sq);

    AdamSettings settings_;
    std::int64_t steps_ = 0;
    std::vector<float> m_weight_, v_weight_, m_bias_, v_bias_;
};

// CrossEntropyLoss(weight=class_weights) with its mean: over the rows,
// each row's -log softmax at its label times its label's weight, summed,
// over the sum of those weights.
float weighted_cross_entropy(const float* logits, const int* labels,
                             size_t n, int classes,
                             const std::vector<float>& class_weights);

struct HeadGradients {
    float loss = 0.0f;
    std::vector<float> weight;
    std::vector<float> bias;
};

// The loss of a batch and its gradients. ``keep``, when given, is the
// dropout's choice for each of the n * inputs features (1 = kept): a kept
// feature is scaled by 1 / (1 - kHeadDropout), as PyTorch's dropout
// scales it; none given = no dropout.
HeadGradients head_gradients(const LinearHead& head, const float* x,
                             const int* labels, size_t n,
                             const std::vector<float>& class_weights,
                             const std::uint8_t* keep = nullptr);

// head_gradients then Adam's step; the batch's loss.
float head_train_step(LinearHead& head, Adam& adam, const float* x,
                      const int* labels, size_t n,
                      const std::vector<float>& class_weights,
                      const std::uint8_t* keep = nullptr);

// softmax of each row of logits, in place.
void softmax_rows(float* logits, size_t n, int classes);

// The first class with the largest output (PyTorch's argmax).
int argmax_row(const float* row, int classes);

}  // namespace geolabeller::learn
