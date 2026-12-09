#include "learn/detector_head.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>

#include "core/python_text.h"

namespace geolabeller::learn {

namespace {

constexpr size_t kHidden = static_cast<size_t>(kDetectorHidden);

// body(begin, end) over [0, count) in pieces, one a core at most and none
// smaller than about 64k multiplications (``work`` an item). Each item is
// worked by one piece in its own order, so the result does not depend on
// how many pieces there were.
template <class Body>
void in_pieces(size_t count, size_t work, const Body& body) {
    if (count == 0) return;
    const size_t cores =
        std::max<size_t>(1, std::thread::hardware_concurrency());
    const size_t by_work = count * std::max<size_t>(1, work) / 65536;
    const size_t pieces = std::clamp<size_t>(by_work, 1, std::min(cores, count));
    if (pieces == 1) {
        body(size_t{0}, count);
        return;
    }
    std::vector<size_t> index(pieces);
    std::iota(index.begin(), index.end(), size_t{0});
    std::for_each(std::execution::par, index.begin(), index.end(),
                  [&](size_t p) {
                      body(count * p / pieces, count * (p + 1) / pieces);
                  });
}

void check_stop(const LearnStop& stop) {
    if (stop && stop()) throw LearnCancelled();
}

// A kept unit times 1 / (1 - p): PyTorch's dropout divides its mask by
// 0.8 in 32 bits, 1.25 exactly.
float dropout_scale() {
    return static_cast<float>(1.0 / (1.0 - kDetectorDropout));
}

// The first layer's weights turned: inputs rows of kHidden, so a row's 256
// sums run along memory.
std::vector<float> turned_weight0(const DetectorHead& head) {
    const auto inputs = static_cast<size_t>(head.inputs);
    std::vector<float> out(inputs * kHidden);
    for (size_t j = 0; j < kHidden; ++j) {
        const float* row = head.weight0.data() + j * inputs;
        for (size_t k = 0; k < inputs; ++k) out[k * kHidden + j] = row[k];
    }
    return out;
}

void check_shape(const DetectorHead& head) {
    const auto inputs = static_cast<size_t>(head.inputs);
    const auto outputs = static_cast<size_t>(head.outputs);
    if (head.inputs < 1 || head.outputs < 1 ||
        head.weight0.size() != kHidden * inputs ||
        head.bias0.size() != kHidden ||
        head.weight3.size() != outputs * kHidden ||
        head.bias3.size() != outputs) {
        throw std::invalid_argument("learn::DetectorHead: misshapen");
    }
}

// The head on n rows of x: the first layer's outputs (``pre``) and its
// units after ReLU and the dropout (``hidden``) when asked for, n *
// kHidden each, and the logits (n * outputs). Each sum is worked in double
// and rounded once, the bias added before the rounding.
void run_head(const DetectorHead& head, const float* x, size_t n,
              const std::uint8_t* keep, float* pre_out, float* hidden_out,
              float* logits) {
    const auto inputs = static_cast<size_t>(head.inputs);
    const auto outputs = static_cast<size_t>(head.outputs);
    const std::vector<float> w0 = turned_weight0(head);
    const float scale = dropout_scale();
    in_pieces(n, inputs * kHidden, [&](size_t begin, size_t end) {
        std::array<double, kHidden> acc;
        std::array<float, kHidden> hidden;
        for (size_t i = begin; i < end; ++i) {
            acc.fill(0.0);
            const float* row = x + i * inputs;
            for (size_t k = 0; k < inputs; ++k) {
                const double v = row[k];
                const float* w = w0.data() + k * kHidden;
                for (size_t j = 0; j < kHidden; ++j) acc[j] += v * w[j];
            }
            for (size_t j = 0; j < kHidden; ++j) {
                const float pre = static_cast<float>(acc[j] + head.bias0[j]);
                if (pre_out != nullptr) pre_out[i * kHidden + j] = pre;
                // ReLU as PyTorch's: a NaN goes through.
                const float h = pre <= 0.0f ? 0.0f : pre;
                hidden[j] = keep == nullptr          ? h
                            : keep[i * kHidden + j] ? h * scale
                                                    : 0.0f;
            }
            if (hidden_out != nullptr) {
                std::copy(hidden.begin(), hidden.end(),
                          hidden_out + i * kHidden);
            }
            for (size_t c = 0; c < outputs; ++c) {
                const float* w = head.weight3.data() + c * kHidden;
                double sum = 0.0;
                for (size_t j = 0; j < kHidden; ++j) {
                    sum += double{hidden[j]} * w[j];
                }
                logits[i * outputs + c] =
                    static_cast<float>(sum + head.bias3[c]);
            }
        }
    });
}

void check_targets(const int* targets, size_t n, int outputs,
                   std::span<const float> alpha) {
    if (alpha.size() < static_cast<size_t>(outputs)) {
        throw std::invalid_argument(
            "learn::focal_loss: fewer weights than outputs");
    }
    for (size_t i = 0; i < n; ++i) {
        if (targets[i] < 0 || targets[i] >= outputs) {
            throw std::invalid_argument("learn::focal_loss: a target past "
                                        "the outputs");
        }
    }
}

// The focal loss of each row, summed; with ``grad``, the gradient of their
// mean by the logits. In double from the 32-bit logits.
double focal_sum(const float* logits, const int* targets, size_t n,
                 size_t outputs, std::span<const float> alpha, double gamma,
                 double* grad) {
    double total = 0.0;
    std::vector<double> e(outputs);
    for (size_t i = 0; i < n; ++i) {
        const float* z = logits + i * outputs;
        const auto t = static_cast<size_t>(targets[i]);
        const double top = *std::max_element(z, z + outputs);
        double sum = 0.0;
        for (size_t c = 0; c < outputs; ++c) {
            e[c] = std::exp(double{z[c]} - top);
            sum += e[c];
        }
        // log_softmax at the target, and its probability.
        const double log_p = (double{z[t]} - top) - std::log(sum);
        const double p = std::exp(log_p);
        const double q = 1.0 - p;
        const double a = alpha[t];
        const double focus = gamma == 0.0 ? 1.0 : std::pow(q, gamma);
        total += -a * focus * log_p;
        if (grad == nullptr) continue;
        // d/d(log p) of -a q^gamma log p, with q = 1 - exp(log p); PyTorch's
        // pow gives no gradient at all for a power of nought.
        const double slope =
            gamma == 0.0
                ? -a
                : -a * (focus -
                        gamma * std::pow(q, gamma - 1.0) * p * log_p);
        // log_softmax's own: d(log p)/dz_c = [c == t] - softmax_c.
        const double scaled = slope / static_cast<double>(n);
        for (size_t c = 0; c < outputs; ++c) {
            const double one_hot = c == t ? 1.0 : 0.0;
            grad[i * outputs + c] = scaled * (one_hot - e[c] / sum);
        }
    }
    return total;
}

// numpy's sum of a float64 array along memory: nought plus its pairwise
// sum (eight running sums in blocks of up to 128).
double numpy_pairwise(const double* a, size_t n) {
    if (n < 8) {
        double res = -0.0;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        std::array<double, 8> r;
        std::copy_n(a, 8, r.begin());
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (size_t j = 0; j < 8; ++j) r[j] += a[i + j];
        }
        double res = ((r[0] + r[1]) + (r[2] + r[3])) +
                     ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t half = n / 2;
    half -= half % 8;
    return numpy_pairwise(a, half) + numpy_pairwise(a + half, n - half);
}

// numpy's float32 standard deviation (ddof 0) of each column over
// ``rows``: the mean, the squares of the differences, their mean, and the
// square root, each rounded to 32 bits where numpy rounds it.
std::vector<float> column_std(const float* X, size_t columns,
                              std::span<const size_t> rows) {
    const std::vector<float> mean = column_mean(X, columns, rows);
    std::vector<float> sum(columns, 0.0f);
    for (const size_t r : rows) {
        const float* row = X + r * columns;
        for (size_t c = 0; c < columns; ++c) {
            const float d = row[c] - mean[c];
            const float square = d * d;
            sum[c] += square;
        }
    }
    const auto count = static_cast<double>(rows.size());
    for (float& s : sum) {
        s = std::sqrt(static_cast<float>(static_cast<double>(s) / count));
    }
    return sum;
}

// np.median of float32 numbers as a float: the middle one, or the mean of
// the middle two (their 32-bit sum halved); NaN when any is NaN.
float numpy_median(std::vector<float> values) {
    if (values.empty()) return std::numeric_limits<float>::quiet_NaN();
    for (const float v : values) {
        if (std::isnan(v)) return v;
    }
    std::sort(values.begin(), values.end());
    const size_t half = values.size() / 2;
    if (values.size() % 2 == 1) return values[half];
    const float sum = values[half - 1] + values[half];
    return static_cast<float>(static_cast<double>(sum) / 2.0);
}

}  // namespace

std::array<std::vector<float>*, 4> DetectorHead::parameters() {
    return {&weight0, &bias0, &weight3, &bias3};
}

std::array<const std::vector<float>*, 4> DetectorHead::parameters() const {
    return {&weight0, &bias0, &weight3, &bias3};
}

std::vector<std::int64_t> DetectorHead::shape(size_t which) const {
    switch (which) {
        case 0: return {kDetectorHidden, inputs};
        case 1: return {kDetectorHidden};
        case 2: return {outputs, kDetectorHidden};
        case 3: return {outputs};
        default: throw std::out_of_range("learn::DetectorHead::shape");
    }
}

void DetectorHead::logits(const float* x, size_t n, float* out) const {
    check_shape(*this);
    run_head(*this, x, n, nullptr, nullptr, nullptr, out);
}

DetectorHead make_head(int inputs, int outputs, NumpyGenerator& rng) {
    if (inputs < 1 || outputs < 1) {
        throw std::invalid_argument("learn::make_head: no inputs or outputs");
    }
    DetectorHead head;
    head.inputs = inputs;
    head.outputs = outputs;
    const auto draw = [&rng](std::vector<float>& values, size_t count,
                             int fan_in) {
        const double bound = 1.0 / std::sqrt(static_cast<double>(fan_in));
        values.resize(count);
        for (float& v : values) {
            v = static_cast<float>((rng.next_double() * 2.0 - 1.0) * bound);
        }
    };
    draw(head.weight0, kHidden * static_cast<size_t>(inputs), inputs);
    draw(head.bias0, kHidden, inputs);
    draw(head.weight3, static_cast<size_t>(outputs) * kHidden,
         kDetectorHidden);
    draw(head.bias3, static_cast<size_t>(outputs), kDetectorHidden);
    return head;
}

std::vector<float> column_mean(const float* X, size_t columns,
                               std::span<const size_t> rows) {
    // numpy reduces a C-ordered array down its rows one row at a time, in
    // 32 bits, then divides in double and rounds.
    std::vector<float> sum(columns, 0.0f);
    for (const size_t r : rows) {
        const float* row = X + r * columns;
        for (size_t c = 0; c < columns; ++c) sum[c] += row[c];
    }
    const auto count = static_cast<double>(rows.size());
    for (float& s : sum) s = static_cast<float>(static_cast<double>(s) / count);
    return sum;
}

std::vector<float> spread(const float* X, size_t columns,
                          std::span<const size_t> rows) {
    std::vector<float> out = column_std(X, columns, rows);
    const auto tiny = static_cast<float>(1e-6);
    // typical = float(np.median(std)); when that is nought (most columns
    // never vary), the median of those that do; when none does, ones + 1e-6:
    // no spread to go by, the columns left as they are.
    double typical = static_cast<double>(numpy_median(out));
    if (typical == 0.0) {
        std::vector<float> varying;
        for (const float s : out) {
            if (s > 0.0f) varying.push_back(s);
        }
        if (varying.empty()) {
            std::fill(out.begin(), out.end(), 1.0f + tiny);
            return out;
        }
        typical = static_cast<double>(numpy_median(std::move(varying)));
    }
    // floor = SPREAD_FLOOR * typical, a Python float; then
    // np.maximum(std, floor) + 1e-6 in 32 bits, as numpy 2 takes a Python
    // number beside a float32 array.
    const double floor = kSpreadFloor * typical;
    const auto floor32 = static_cast<float>(floor);
    for (float& s : out) {
        const float most = std::isnan(s) || std::isnan(floor32)
                               ? std::numeric_limits<float>::quiet_NaN()
                               : std::max(s, floor32);
        s = most + tiny;
    }
    return out;
}

std::vector<float> spread(const float* X, size_t rows, size_t columns) {
    std::vector<size_t> all(rows);
    std::iota(all.begin(), all.end(), size_t{0});
    return spread(X, columns, all);
}

std::vector<float> class_alphas(std::span<const std::int64_t> counts,
                                double hn_alpha, double beta,
                                bool background) {
    const size_t first = background && !counts.empty() ? 1 : 0;
    std::vector<double> weight;
    for (size_t i = first; i < counts.size(); ++i) {
        const double genuine = std::max(static_cast<double>(counts[i]), 1.0);
        weight.push_back((1.0 - beta) / (1.0 - std::pow(beta, genuine)));
    }
    if (!weight.empty()) {
        const double mean =
            (0.0 + numpy_pairwise(weight.data(), weight.size())) /
            static_cast<double>(weight.size());
        for (double& w : weight) w = w / mean;
    }
    std::vector<float> out;
    if (background) out.push_back(static_cast<float>(hn_alpha));
    for (const double w : weight) out.push_back(static_cast<float>(w));
    return out;
}

float focal_loss(const float* logits, const int* targets, size_t n,
                 int outputs, std::span<const float> alpha, double gamma) {
    check_targets(targets, n, outputs, alpha);
    return static_cast<float>(focal_sum(logits, targets, n,
                                        static_cast<size_t>(outputs), alpha,
                                        gamma, nullptr) /
                              static_cast<double>(n));
}

float focal_loss_gradient(const float* logits, const int* targets, size_t n,
                          int outputs, std::span<const float> alpha,
                          double gamma, float* grad) {
    check_targets(targets, n, outputs, alpha);
    const auto width = static_cast<size_t>(outputs);
    std::vector<double> g(n * width);
    const double total =
        focal_sum(logits, targets, n, width, alpha, gamma, g.data());
    for (size_t i = 0; i < g.size(); ++i) grad[i] = static_cast<float>(g[i]);
    return static_cast<float>(total / static_cast<double>(n));
}

DetectorGradients detector_gradients(const DetectorHead& head, const float* x,
                                     const int* targets, size_t n,
                                     std::span<const float> alpha,
                                     double gamma, const std::uint8_t* keep) {
    check_shape(head);
    check_targets(targets, n, head.outputs, alpha);
    const auto inputs = static_cast<size_t>(head.inputs);
    const auto outputs = static_cast<size_t>(head.outputs);
    std::vector<float> pre(n * kHidden);
    std::vector<float> hidden(n * kHidden);
    std::vector<float> logits(n * outputs);
    run_head(head, x, n, keep, pre.data(), hidden.data(), logits.data());

    DetectorGradients out;
    std::vector<double> g(n * outputs);
    out.loss = static_cast<float>(
        focal_sum(logits.data(), targets, n, outputs, alpha, gamma,
                  g.data()) /
        static_cast<double>(n));

    // The last layer: d/dW3 = g^T hidden, d/db3 = the sum of g.
    std::vector<float>& grad_w0 = out.grads[0];
    std::vector<float>& grad_b0 = out.grads[1];
    std::vector<float>& grad_w3 = out.grads[2];
    std::vector<float>& grad_b3 = out.grads[3];
    grad_w3.assign(outputs * kHidden, 0.0f);
    grad_b3.assign(outputs, 0.0f);
    std::vector<double> sums(kHidden);
    for (size_t c = 0; c < outputs; ++c) {
        std::fill(sums.begin(), sums.end(), 0.0);
        double bias = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double gc = g[i * outputs + c];
            bias += gc;
            const float* h = hidden.data() + i * kHidden;
            for (size_t j = 0; j < kHidden; ++j) sums[j] += gc * h[j];
        }
        for (size_t j = 0; j < kHidden; ++j) {
            grad_w3[c * kHidden + j] = static_cast<float>(sums[j]);
        }
        grad_b3[c] = static_cast<float>(bias);
    }

    // Back through the dropout (a kept unit's gradient times its 1.25, a
    // dropped one's nought) and the ReLU (nought where it gave nought).
    const double scale = keep == nullptr ? 1.0 : dropout_scale();
    std::vector<double> back(n * kHidden, 0.0);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < kHidden; ++j) {
            const size_t at = i * kHidden + j;
            if (pre[at] <= 0.0f) continue;
            if (keep != nullptr && !keep[at]) continue;
            double sum = 0.0;
            for (size_t c = 0; c < outputs; ++c) {
                sum += g[i * outputs + c] * head.weight3[c * kHidden + j];
            }
            back[at] = sum * scale;
        }
    }

    // The first layer: d/dW0 = back^T x, d/db0 = the sum of back.
    grad_w0.assign(kHidden * inputs, 0.0f);
    grad_b0.assign(kHidden, 0.0f);
    in_pieces(kHidden, n * inputs, [&](size_t begin, size_t end) {
        std::vector<double> row_sums(inputs);
        for (size_t j = begin; j < end; ++j) {
            std::fill(row_sums.begin(), row_sums.end(), 0.0);
            double bias = 0.0;
            for (size_t i = 0; i < n; ++i) {
                const double b = back[i * kHidden + j];
                if (b == 0.0) continue;
                bias += b;
                const float* row = x + i * inputs;
                for (size_t k = 0; k < inputs; ++k) row_sums[k] += b * row[k];
            }
            float* w = grad_w0.data() + j * inputs;
            for (size_t k = 0; k < inputs; ++k) {
                w[k] = static_cast<float>(row_sums[k]);
            }
            grad_b0[j] = static_cast<float>(bias);
        }
    });
    return out;
}

AdamW::AdamW(const DetectorHead& head, AdamWSettings settings)
    : settings_(settings) {
    const auto params = head.parameters();
    for (size_t p = 0; p < params.size(); ++p) {
        exp_avg_[p].assign(params[p]->size(), 0.0f);
        exp_avg_sq_[p].assign(params[p]->size(), 0.0f);
    }
}

void AdamW::step(DetectorHead& head, const DetectorGradients& gradients) {
    const auto params = head.parameters();
    for (size_t p = 0; p < params.size(); ++p) {
        if (gradients.grads[p].size() != params[p]->size() ||
            exp_avg_[p].size() != params[p]->size()) {
            throw std::invalid_argument("learn::AdamW::step: misshapen");
        }
    }
    ++steps_;
    // torch.optim.AdamW is Adam with decoupled_weight_decay; its
    // single-tensor step on the CPU, operation by operation:
    //   param.mul_(1 - lr * weight_decay)
    //   exp_avg.lerp_(grad, 1 - beta1)
    //   exp_avg_sq.mul_(beta2).addcmul_(grad, grad, value=1 - beta2)
    //   denom = (exp_avg_sq.sqrt() / sqrt(1 - beta2 ** step)).add_(eps)
    //   param.addcdiv_(exp_avg, denom, value=-lr / (1 - beta1 ** step))
    // the scalars worked in double, then taken to 32 bits as PyTorch's
    // kernels take them.
    const double step = static_cast<double>(steps_);
    const auto shrink =
        static_cast<float>(1.0 - settings_.lr * settings_.weight_decay);
    const auto lerp_weight = static_cast<float>(1.0 - settings_.beta1);
    const auto beta2 = static_cast<float>(settings_.beta2);
    const auto one_minus_beta2 = static_cast<float>(1.0 - settings_.beta2);
    const double bias_correction1 = 1.0 - std::pow(settings_.beta1, step);
    const double bias_correction2 = 1.0 - std::pow(settings_.beta2, step);
    const auto step_size =
        static_cast<float>(-(settings_.lr / bias_correction1));
    const auto correction2_sqrt =
        static_cast<float>(std::pow(bias_correction2, 0.5));
    const auto eps = static_cast<float>(settings_.eps);
    const bool decay = settings_.weight_decay != 0.0;
    for (size_t p = 0; p < params.size(); ++p) {
        std::vector<float>& param = *params[p];
        const std::vector<float>& grad = gradients.grads[p];
        std::vector<float>& m = exp_avg_[p];
        std::vector<float>& v = exp_avg_sq_[p];
        for (size_t i = 0; i < param.size(); ++i) {
            if (decay) param[i] = param[i] * shrink;
            // lerp with a weight below one half: start + weight * (end -
            // start).
            m[i] = m[i] + lerp_weight * (grad[i] - m[i]);
            v[i] = v[i] * beta2;
            v[i] = v[i] + one_minus_beta2 * grad[i] * grad[i];
            const float denom = std::sqrt(v[i]) / correction2_sqrt + eps;
            param[i] = param[i] + step_size * m[i] / denom;
        }
    }
}

std::vector<float> head_probabilities(const DetectorHead& head,
                                      std::span<const float> mean,
                                      std::span<const float> spread,
                                      const float* X, size_t n) {
    check_shape(head);
    const auto inputs = static_cast<size_t>(head.inputs);
    const auto outputs = static_cast<size_t>(head.outputs);
    if (mean.size() != inputs || spread.size() != inputs) {
        throw std::invalid_argument(
            "learn::head_probabilities: mean or spread misshapen");
    }
    std::vector<float> out(n * outputs);
    constexpr size_t kChunk = 1024;
    std::vector<float> rows;
    for (size_t start = 0; start < n; start += kChunk) {
        const size_t count = std::min(kChunk, n - start);
        rows.resize(count * inputs);
        for (size_t r = 0; r < count; ++r) {
            const float* from = X + (start + r) * inputs;
            float* to = rows.data() + r * inputs;
            for (size_t k = 0; k < inputs; ++k) {
                to[k] = (from[k] - mean[k]) / spread[k];
            }
        }
        run_head(head, rows.data(), count, nullptr, nullptr, nullptr,
                 out.data() + start * outputs);
    }
    // softmax of each row, from its maximum.
    std::vector<double> e(outputs);
    for (size_t i = 0; i < n; ++i) {
        float* row = out.data() + i * outputs;
        const double top = *std::max_element(row, row + outputs);
        double total = 0.0;
        for (size_t c = 0; c < outputs; ++c) {
            e[c] = std::exp(double{row[c]} - top);
            total += e[c];
        }
        for (size_t c = 0; c < outputs; ++c) {
            row[c] = static_cast<float>(e[c] / total);
        }
    }
    return out;
}

namespace {

// The rows of X at ``rows``, normalised: (X - mean) / spread in 32 bits.
std::vector<float> normalised_rows(const float* X, size_t columns,
                                   std::span<const size_t> rows,
                                   const std::vector<float>& mean,
                                   const std::vector<float>& spread) {
    std::vector<float> out(rows.size() * columns);
    for (size_t r = 0; r < rows.size(); ++r) {
        const float* from = X + rows[r] * columns;
        float* to = out.data() + r * columns;
        for (size_t k = 0; k < columns; ++k) {
            to[k] = (from[k] - mean[k]) / spread[k];
        }
    }
    return out;
}

// The focal loss of the head in eval mode on n normalised rows, as a
// Python float of PyTorch's 32-bit mean. Stop is heard between pieces.
double eval_loss(const DetectorHead& head, const std::vector<float>& x,
                 const std::vector<int>& labels, std::span<const float> alpha,
                 double gamma, const LearnStop& stop) {
    const auto inputs = static_cast<size_t>(head.inputs);
    const auto outputs = static_cast<size_t>(head.outputs);
    const size_t n = labels.size();
    constexpr size_t kChunk = 4096;
    std::vector<float> logits;
    double total = 0.0;
    for (size_t start = 0; start < n; start += kChunk) {
        if (start > 0) check_stop(stop);
        const size_t count = std::min(kChunk, n - start);
        logits.resize(count * outputs);
        run_head(head, x.data() + start * inputs, count, nullptr, nullptr,
                 nullptr, logits.data());
        total += focal_sum(logits.data(), labels.data() + start, count,
                           outputs, alpha, gamma, nullptr);
    }
    return static_cast<double>(
        static_cast<float>(total / static_cast<double>(n)));
}

}  // namespace

Fitted fit_focal(std::span<const float> X, size_t columns,
                 std::span<const int> y, std::span<const int> split,
                 int outputs, const FocalFitOptions& options,
                 const LearnProgress& progress, const LearnStop& stop) {
    const size_t rows = y.size();
    if (columns == 0 || X.size() != rows * columns || split.size() != rows ||
        outputs < 1) {
        throw std::invalid_argument("learn::fit_focal: misshapen");
    }
    std::vector<size_t> train_rows;
    std::vector<size_t> check_rows;
    for (size_t r = 0; r < rows; ++r) {
        if (split[r] == kSplitTrain) train_rows.push_back(r);
        if (split[r] == kSplitValidate) check_rows.push_back(r);
    }
    if (train_rows.empty()) throw LearnRefused(std::string(kNothingToLearn));
    if (check_rows.empty()) check_rows = train_rows;
    for (const std::vector<size_t>* list : {&train_rows, &check_rows}) {
        for (const size_t r : *list) {
            if (y[r] < 0 || y[r] >= outputs) {
                throw std::invalid_argument(
                    "learn::fit_focal: a label past the outputs");
            }
            const float* row = X.data() + r * columns;
            for (size_t c = 0; c < columns; ++c) {
                if (!std::isfinite(row[c])) {
                    throw LearnRefused(std::string(kNotANumber));
                }
            }
        }
    }

    Fitted out;
    out.mean = column_mean(X.data(), columns, train_rows);
    out.spread = spread(X.data(), columns, train_rows);
    // Only the rows it learns from and checks on are needed normalised.
    const std::vector<float> train_x =
        normalised_rows(X.data(), columns, train_rows, out.mean, out.spread);
    const bool check_is_train = check_rows == train_rows;
    const std::vector<float> check_x =
        check_is_train ? std::vector<float>{}
                       : normalised_rows(X.data(), columns, check_rows,
                                         out.mean, out.spread);
    std::vector<int> train_y;
    for (const size_t r : train_rows) train_y.push_back(y[r]);
    std::vector<int> check_y;
    for (const size_t r : check_rows) check_y.push_back(y[r]);

    std::vector<float> alpha;
    if (options.alpha) {
        alpha = *options.alpha;
    } else {
        std::vector<std::int64_t> counts(static_cast<size_t>(outputs), 0);
        for (const int label : train_y) ++counts[static_cast<size_t>(label)];
        alpha = class_alphas(counts);
    }
    if (alpha.size() < static_cast<size_t>(outputs)) {
        throw std::invalid_argument(
            "learn::fit_focal: fewer weights than outputs");
    }

    NumpyGenerator rng(options.seed);
    DetectorHead head = make_head(static_cast<int>(columns), outputs, rng);
    AdamW optimiser(head);
    const size_t batch = static_cast<size_t>(std::max(1, options.batch));
    const size_t n_train = train_rows.size();
    // Kept with probability 1 - kDetectorDropout.
    const auto keep_below = static_cast<std::uint32_t>(
        (1.0 - kDetectorDropout) * 4294967296.0);

    double best = std::numeric_limits<double>::infinity();
    std::optional<DetectorHead> best_head;
    int waited = 0;
    std::vector<size_t> order(n_train);
    std::vector<float> batch_x;
    std::vector<int> batch_y;
    std::vector<std::uint8_t> keep;
    const int runs = std::max(1, options.max_epochs);
    for (int epoch = 0; epoch < runs; ++epoch) {
        std::iota(order.begin(), order.end(), size_t{0});
        rng.shuffle(order);
        for (size_t start = 0; start < n_train; start += batch) {
            // Heard before each batch; the first is the Python app's
            // between epochs.
            check_stop(stop);
            const size_t n = std::min(batch, n_train - start);
            batch_x.resize(n * columns);
            batch_y.resize(n);
            for (size_t r = 0; r < n; ++r) {
                const size_t at = order[start + r];
                std::copy_n(train_x.data() + at * columns, columns,
                            batch_x.data() + r * columns);
                batch_y[r] = train_y[at];
            }
            keep.resize(n * kHidden);
            for (std::uint8_t& k : keep) k = rng.next_u32() < keep_below;
            const DetectorGradients grads =
                detector_gradients(head, batch_x.data(), batch_y.data(), n,
                                   alpha, options.gamma, keep.data());
            optimiser.step(head, grads);
        }
        const double loss =
            eval_loss(head, check_is_train ? train_x : check_x, check_y,
                      alpha, options.gamma, stop);
        out.epochs = epoch + 1;
        if (progress) {
            progress("Learning: epoch " + std::to_string(out.epochs) +
                         ", validation loss " + python_fixed(loss, 4),
                     out.epochs, runs);
        }
        if (loss < best - 1e-6) {
            best = loss;
            out.best_epoch = out.epochs;
            waited = 0;
            best_head = head;
        } else {
            ++waited;
            if (waited >= options.patience) break;
        }
    }
    // No epoch gave a loss to keep (a NaN every time).
    if (!best_head) throw LearnRefused(std::string(kLossNotANumber));
    out.head = std::move(*best_head);
    out.loss = best;
    return out;
}

}  // namespace geolabeller::learn
