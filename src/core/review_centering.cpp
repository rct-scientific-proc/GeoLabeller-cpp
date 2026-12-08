#include "core/review_centering.h"

#include <algorithm>
#include <cmath>

#include "core/hypot.h"

namespace geolabeller {

namespace {

// numpy's pairwise_sum for float32: below 8 values one running sum; up to
// 128, eight running sums joined in pairs; above, the two halves (the
// first a multiple of 8 long) each summed so.
float pairwise_sum(const float* a, size_t n) {
    if (n < 8) {
        float res = -0.0f;
        for (size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= 128) {
        float r[8];
        for (size_t j = 0; j < 8; ++j) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) {
            for (size_t j = 0; j < 8; ++j) r[j] += a[i + j];
        }
        const float left = (r[0] + r[1]) + (r[2] + r[3]);
        const float right = (r[4] + r[5]) + (r[6] + r[7]);
        float res = left + right;
        for (; i < n; ++i) res += a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    const float first = pairwise_sum(a, n2);
    const float second = pairwise_sum(a + n2, n - n2);
    return first + second;
}

// min(max(value, 0.0), high) with Python's max and min.
double clamped(double value, double high) {
    const double low = 0.0 > value ? 0.0 : value;
    return high < low ? high : low;
}

}  // namespace

float numpy_sum(std::span<const float> values) {
    // The reduction starts from add's identity, 0, and adds the pairwise
    // sum of every value to it.
    const float sum = pairwise_sum(values.data(), values.size());
    return 0.0f + sum;
}

float numpy_median(std::vector<float> values) {
    if (values.empty()) return std::nanf("");
    const size_t half = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(half),
                     values.end());
    const float upper = values[half];
    if (values.size() % 2 == 1) return upper;
    const float lower = *std::max_element(
        values.begin(), values.begin() + static_cast<std::ptrdiff_t>(half));
    // mean() of the two: their float32 sum, halved.
    const float sum = lower + upper;
    return static_cast<float>(static_cast<double>(sum) / 2.0);
}

std::vector<float> smoothed(const GreyChip& gray) {
    const int width = gray.width;
    const int height = gray.height;
    std::vector<float> out(static_cast<size_t>(width) * static_cast<size_t>(height),
                           0.0f);
    if (out.empty()) return out;
    // np.pad(gray, 1, mode="edge"): the picture with its border repeated.
    const auto padded = [&](int row, int column) {
        row = std::clamp(row - 1, 0, height - 1);
        column = std::clamp(column - 1, 0, width - 1);
        return gray.pixels[static_cast<size_t>(row) * static_cast<size_t>(width) +
                           static_cast<size_t>(column)];
    };
    for (int dy = 0; dy < 3; ++dy) {
        for (int dx = 0; dx < 3; ++dx) {
            for (int row = 0; row < height; ++row) {
                for (int column = 0; column < width; ++column) {
                    out[static_cast<size_t>(row) * static_cast<size_t>(width) +
                        static_cast<size_t>(column)] +=
                        padded(row + dy, column + dx);
                }
            }
        }
    }
    for (float& value : out) value = value / 9.0f;
    return out;
}

std::vector<float> anomaly_weights(const GreyChip& gray) {
    std::vector<float> smooth = smoothed(gray);
    if (smooth.empty()) return smooth;
    const auto background = static_cast<float>(numpy_median(smooth));
    std::vector<float> deviation(smooth.size());
    for (size_t i = 0; i < smooth.size(); ++i) {
        deviation[i] = std::fabs(smooth[i] - background);
    }
    double sigma = static_cast<double>(numpy_median(deviation)) * 1.4826;
    sigma = 1e-3 > sigma ? 1e-3 : sigma;
    const auto sigma32 = static_cast<float>(sigma);
    const auto forgiven = static_cast<float>(kForgivenSigma);
    std::vector<float> weights(deviation.size());
    for (size_t i = 0; i < deviation.size(); ++i) {
        const float sigmas = deviation[i] / sigma32;
        const float beyond = sigmas - forgiven;
        weights[i] = beyond < 0.0f ? 0.0f : beyond;     // np.clip(.., 0.0, None)
    }
    return weights;
}

std::optional<std::array<double, 2>> find_centre(const GreyChip& gray,
                                                 std::array<double, 2> start,
                                                 double radius) {
    const std::vector<float> weights = anomaly_weights(gray);
    if (weights.empty() ||
        std::none_of(weights.begin(), weights.end(),
                     [](float w) { return w > 0.0f; })) {
        return std::nullopt;
    }
    const int width = gray.width;
    const int height = gray.height;
    double x = clamped(start[0], width - 1.0);
    double y = clamped(start[1], height - 1.0);
    radius = 1.0 > radius ? 1.0 : radius;
    const auto reach = static_cast<float>(radius * radius);

    std::vector<float> local(weights.size());
    std::vector<float> moments(weights.size());
    std::vector<bool> within(weights.size());
    double mass = 0.0;
    for (int step = 0; step < kMaxCentreSteps; ++step) {
        // inside = (cols - x)**2 + (rows - y)**2 <= radius * radius, in
        // float32 as numpy has it.
        const auto x32 = static_cast<float>(x);
        const auto y32 = static_cast<float>(y);
        for (int row = 0; row < height; ++row) {
            const float down = static_cast<float>(row) - y32;
            const float down2 = down * down;
            for (int column = 0; column < width; ++column) {
                const size_t i = static_cast<size_t>(row) * static_cast<size_t>(width) +
                                 static_cast<size_t>(column);
                const float across = static_cast<float>(column) - x32;
                const float across2 = across * across;
                const float distance2 = across2 + down2;
                within[i] = distance2 <= reach;
                local[i] = weights[i] * (within[i] ? 1.0f : 0.0f);
            }
        }
        const float mass32 = numpy_sum(local);
        mass = mass32;
        if (mass <= 0.0) return std::nullopt;
        for (size_t i = 0; i < local.size(); ++i) {
            moments[i] = local[i] * static_cast<float>(i % static_cast<size_t>(width));
        }
        const float nx = numpy_sum(moments) / mass32;
        for (size_t i = 0; i < local.size(); ++i) {
            moments[i] = local[i] * static_cast<float>(i / static_cast<size_t>(width));
        }
        const float ny = numpy_sum(moments) / mass32;
        const double moved = python_hypot(nx - x, ny - y);
        x = nx;
        y = ny;
        if (moved < kSettledPx) break;
    }
    float peak = 0.0f;
    for (size_t i = 0; i < weights.size(); ++i) {
        const float weight = weights[i] * (within[i] ? 1.0f : 0.0f);
        peak = std::max(peak, weight);
    }
    if (mass < kMinMass || static_cast<double>(peak) < kMinPeak) {
        return std::nullopt;
    }
    return std::array<double, 2>{x, y};
}

}  // namespace geolabeller
