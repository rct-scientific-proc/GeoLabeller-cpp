#include "core/detector_model.h"

#include <limits>
#include <stdexcept>

namespace geolabeller::detection {

std::string HeadWeights::shape_error() const {
    const auto wrong = [](const char* name, size_t held, size_t wanted,
                          const std::string& of) {
        return std::string(name) + ": " + std::to_string(held) + " values for " + of +
               " (" + std::to_string(wanted) + " wanted)";
    };
    if (inputs <= 0 || outputs <= 0) {
        return "a head needs inputs and outputs";
    }
    const auto in = static_cast<size_t>(inputs);
    const auto out = static_cast<size_t>(outputs);
    const auto hidden = static_cast<size_t>(kHeadHidden);
    if (layer1_weight.size() != hidden * in) {
        return wrong("layer1_weight", layer1_weight.size(), hidden * in,
                     std::to_string(kHeadHidden) + " x " + std::to_string(inputs));
    }
    if (layer1_bias.size() != hidden) {
        return wrong("layer1_bias", layer1_bias.size(), hidden,
                     std::to_string(kHeadHidden));
    }
    if (layer2_weight.size() != out * hidden) {
        return wrong("layer2_weight", layer2_weight.size(), out * hidden,
                     std::to_string(outputs) + " x " + std::to_string(kHeadHidden));
    }
    if (layer2_bias.size() != out) {
        return wrong("layer2_bias", layer2_bias.size(), out,
                     std::to_string(outputs) + " outputs");
    }
    if (mean.size() != in) {
        return wrong("mean", mean.size(), in, std::to_string(inputs) + " inputs");
    }
    if (std.size() != in) {
        return wrong("std", std.size(), in, std::to_string(inputs) + " inputs");
    }
    return "";
}

SnippetSpec DetectorModel::spec() const {
    if (pixels > std::numeric_limits<int>::max()) {
        throw std::invalid_argument("a snippet size past what an int holds");
    }
    return SnippetSpec(metres, static_cast<int>(pixels > 0 ? pixels : 0));
}

}  // namespace geolabeller::detection
