#include "learn/detector_weights.h"

#include <stdexcept>
#include <string>

namespace geolabeller::learn {

static_assert(detection::kHeadHidden == kDetectorHidden,
              "the file's heads are make_head's");

DetectorHead head_of(const detection::HeadWeights& weights) {
    if (const std::string wrong = weights.shape_error(); !wrong.empty()) {
        throw std::invalid_argument(wrong);
    }
    DetectorHead head;
    head.inputs = weights.inputs;
    head.outputs = weights.outputs;
    head.weight0 = weights.layer1_weight;
    head.bias0 = weights.layer1_bias;
    head.weight3 = weights.layer2_weight;
    head.bias3 = weights.layer2_bias;
    return head;
}

detection::HeadWeights weights_of(const DetectorHead& head,
                                  std::span<const float> mean,
                                  std::span<const float> spread) {
    detection::HeadWeights out;
    out.inputs = head.inputs;
    out.outputs = head.outputs;
    out.layer1_weight = head.weight0;
    out.layer1_bias = head.bias0;
    out.layer2_weight = head.weight3;
    out.layer2_bias = head.bias3;
    out.mean.assign(mean.begin(), mean.end());
    out.std.assign(spread.begin(), spread.end());
    return out;
}

detection::HeadWeights weights_of(const Fitted& fitted) {
    return weights_of(fitted.head, fitted.mean, fitted.spread);
}

std::vector<float> probabilities(const detection::HeadWeights& weights,
                                 const float* X, size_t n) {
    return head_probabilities(head_of(weights), weights.mean, weights.std, X, n);
}

}  // namespace geolabeller::learn
