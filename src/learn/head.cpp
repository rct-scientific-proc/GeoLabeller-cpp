#include "learn/head.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace geolabeller::learn {

LinearHead LinearHead::initial(int inputs, int classes, NumpyGenerator& rng) {
    LinearHead head;
    head.inputs = inputs;
    head.classes = classes;
    const double bound = 1.0 / std::sqrt(static_cast<double>(inputs));
    head.weight.resize(static_cast<size_t>(inputs) * classes);
    for (float& w : head.weight) {
        w = static_cast<float>((rng.next_double() * 2.0 - 1.0) * bound);
    }
    head.bias.resize(static_cast<size_t>(classes));
    for (float& b : head.bias) {
        b = static_cast<float>((rng.next_double() * 2.0 - 1.0) * bound);
    }
    return head;
}

void LinearHead::logits(const float* x, size_t n, float* out) const {
    for (size_t i = 0; i < n; ++i) {
        const float* row = x + i * static_cast<size_t>(inputs);
        for (int c = 0; c < classes; ++c) {
            const float* w = weight.data() + static_cast<size_t>(c) * inputs;
            // Summed in double, rounded once: PyTorch's float sums come in
            // an order of their own; this is as near the exact sum as any.
            double sum = 0.0;
            for (int k = 0; k < inputs; ++k) sum += double{row[k]} * w[k];
            out[i * static_cast<size_t>(classes) + static_cast<size_t>(c)] =
                static_cast<float>(sum + bias[static_cast<size_t>(c)]);
        }
    }
}

void softmax_rows(float* logits, size_t n, int classes) {
    for (size_t i = 0; i < n; ++i) {
        float* row = logits + i * static_cast<size_t>(classes);
        const float top = *std::max_element(row, row + classes);
        double total = 0.0;
        for (int c = 0; c < classes; ++c) {
            row[c] = std::exp(row[c] - top);
            total += row[c];
        }
        for (int c = 0; c < classes; ++c) {
            row[c] = static_cast<float>(row[c] / total);
        }
    }
}

int argmax_row(const float* row, int classes) {
    int best = 0;
    for (int c = 1; c < classes; ++c) {
        if (row[c] > row[best]) best = c;
    }
    return best;
}

namespace {

// -log softmax(row)[label], from the row's own maximum.
double negative_log_likelihood(const float* row, int classes, int label) {
    const float top = *std::max_element(row, row + classes);
    double total = 0.0;
    for (int c = 0; c < classes; ++c) total += std::exp(double{row[c]} - top);
    return std::log(total) - (double{row[label]} - top);
}

}  // namespace

float weighted_cross_entropy(const float* logits, const int* labels,
                             size_t n, int classes,
                             const std::vector<float>& class_weights) {
    double sum = 0.0;
    double weights = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double w = class_weights[static_cast<size_t>(labels[i])];
        sum += w * negative_log_likelihood(
                       logits + i * static_cast<size_t>(classes), classes,
                       labels[i]);
        weights += w;
    }
    if (weights == 0.0) return std::numeric_limits<float>::quiet_NaN();
    return static_cast<float>(sum / weights);
}

HeadGradients head_gradients(const LinearHead& head, const float* x,
                             const int* labels, size_t n,
                             const std::vector<float>& class_weights,
                             const std::uint8_t* keep) {
    const size_t inputs = static_cast<size_t>(head.inputs);
    const size_t classes = static_cast<size_t>(head.classes);
    // The dropout's output: a kept feature times 1 / 0.8 in 32 bits, as
    // PyTorch scales it; a dropped one zero.
    const float scale = static_cast<float>(1.0 / (1.0 - kHeadDropout));
    std::vector<float> dropped;
    const float* input = x;
    if (keep != nullptr) {
        dropped.resize(n * inputs);
        for (size_t i = 0; i < n * inputs; ++i) {
            dropped[i] = keep[i] ? x[i] * scale : 0.0f;
        }
        input = dropped.data();
    }
    std::vector<float> logits(n * classes);
    head.logits(input, n, logits.data());

    HeadGradients out;
    out.loss = weighted_cross_entropy(logits.data(), labels, n, head.classes,
                                      class_weights);
    double total_weight = 0.0;
    for (size_t i = 0; i < n; ++i) {
        total_weight += class_weights[static_cast<size_t>(labels[i])];
    }
    // d loss / d logits: (softmax - one-hot) times the row's weight over
    // the total weight.
    std::vector<float> grad_logits = logits;
    softmax_rows(grad_logits.data(), n, head.classes);
    for (size_t i = 0; i < n; ++i) {
        const double w =
            class_weights[static_cast<size_t>(labels[i])] / total_weight;
        float* row = grad_logits.data() + i * classes;
        for (size_t c = 0; c < classes; ++c) {
            const double one_hot =
                static_cast<int>(c) == labels[i] ? 1.0 : 0.0;
            row[c] = static_cast<float>((row[c] - one_hot) * w);
        }
    }
    out.weight.assign(classes * inputs, 0.0f);
    out.bias.assign(classes, 0.0f);
    std::vector<double> sums(inputs);
    for (size_t c = 0; c < classes; ++c) {
        std::fill(sums.begin(), sums.end(), 0.0);
        double bias_sum = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double g = grad_logits[i * classes + c];
            if (g == 0.0) continue;
            const float* row = input + i * inputs;
            for (size_t k = 0; k < inputs; ++k) sums[k] += g * row[k];
            bias_sum += g;
        }
        for (size_t k = 0; k < inputs; ++k) {
            out.weight[c * inputs + k] = static_cast<float>(sums[k]);
        }
        out.bias[c] = static_cast<float>(bias_sum);
    }
    return out;
}

Adam::Adam(const LinearHead& head, AdamSettings settings)
    : settings_(settings),
      m_weight_(head.weight.size(), 0.0f),
      v_weight_(head.weight.size(), 0.0f),
      m_bias_(head.bias.size(), 0.0f),
      v_bias_(head.bias.size(), 0.0f) {}

void Adam::update(std::vector<float>& param, const std::vector<float>& grad,
                  std::vector<float>& exp_avg,
                  std::vector<float>& exp_avg_sq) {
    // torch.optim.Adam's single-tensor step, operation by operation:
    //   grad = grad + weight_decay * param
    //   exp_avg.lerp_(grad, 1 - beta1)
    //   exp_avg_sq.mul_(beta2).addcmul_(grad, grad, value=1 - beta2)
    //   denom = exp_avg_sq.sqrt() / sqrt(1 - beta2 ** step) + eps
    //   param.addcdiv_(exp_avg, denom, value=-lr / (1 - beta1 ** step))
    // the scalars worked in double, then taken to 32 bits as PyTorch's
    // kernels take them.
    const double step = static_cast<double>(steps_);
    const float decay = static_cast<float>(settings_.weight_decay);
    const float lerp_weight = static_cast<float>(1.0 - settings_.beta1);
    const float beta2 = static_cast<float>(settings_.beta2);
    const float one_minus_beta2 = static_cast<float>(1.0 - settings_.beta2);
    const double bias_correction1 = 1.0 - std::pow(settings_.beta1, step);
    const double bias_correction2 = 1.0 - std::pow(settings_.beta2, step);
    const float step_size =
        static_cast<float>(-(settings_.lr / bias_correction1));
    const float correction2_sqrt =
        static_cast<float>(std::pow(bias_correction2, 0.5));
    const float eps = static_cast<float>(settings_.eps);
    for (size_t i = 0; i < param.size(); ++i) {
        const float g = grad[i] + decay * param[i];
        // lerp with a weight below one half: start + weight * (end - start)
        exp_avg[i] = exp_avg[i] + lerp_weight * (g - exp_avg[i]);
        exp_avg_sq[i] = exp_avg_sq[i] * beta2;
        exp_avg_sq[i] = exp_avg_sq[i] + one_minus_beta2 * g * g;
        const float denom = std::sqrt(exp_avg_sq[i]) / correction2_sqrt + eps;
        param[i] = param[i] + step_size * exp_avg[i] / denom;
    }
}

void Adam::step(LinearHead& head, const std::vector<float>& grad_weight,
                const std::vector<float>& grad_bias) {
    if (grad_weight.size() != head.weight.size() ||
        grad_bias.size() != head.bias.size()) {
        throw std::invalid_argument("learn::Adam::step: gradients misshapen");
    }
    ++steps_;
    update(head.weight, grad_weight, m_weight_, v_weight_);
    update(head.bias, grad_bias, m_bias_, v_bias_);
}

float head_train_step(LinearHead& head, Adam& adam, const float* x,
                      const int* labels, size_t n,
                      const std::vector<float>& class_weights,
                      const std::uint8_t* keep) {
    HeadGradients grads =
        head_gradients(head, x, labels, n, class_weights, keep);
    adam.step(head, grads.weight, grads.bias);
    return grads.loss;
}

}  // namespace geolabeller::learn
