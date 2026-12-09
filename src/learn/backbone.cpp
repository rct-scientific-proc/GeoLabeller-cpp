#include "learn/backbone.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace geolabeller::learn {

namespace {

constexpr size_t kPlane = size_t{kChipPx} * kChipPx;
// The trunk's cells of one chip: 2 x 2.
constexpr size_t kChipCells = kPlane / (size_t{kCellPx} * kCellPx);
static_assert(kChipPx % kCellPx == 0 && kFeatureCount == kTrunkFeatures);

// ImageNet's mean and spread of each channel (learner.IMAGENET_MEAN and
// IMAGENET_STD). Python's numbers are doubles made 32-bit by torch.tensor:
// taken the same way here, not as float literals, which round once
// instead of twice and could differ in the last place.
const std::array<float, 3> kMean = {static_cast<float>(0.485),
                                    static_cast<float>(0.456),
                                    static_cast<float>(0.406)};
const std::array<float, 3> kStd = {static_cast<float>(0.229),
                                   static_cast<float>(0.224),
                                   static_cast<float>(0.225)};

}  // namespace

void normalise_chip(const std::uint8_t* chip, float* out) {
    for (size_t p = 0; p < kPlane; ++p) {
        for (size_t c = 0; c < 3; ++c) {
            const float value = static_cast<float>(chip[p * 3 + c]) / 255.0f;
            out[c * kPlane + p] = (value - kMean[c]) / kStd[c];
        }
    }
}

Backbone::Backbone(std::shared_ptr<const Trunk> trunk)
    : trunk_(std::move(trunk)) {
    if (!trunk_) {
        throw std::invalid_argument("learn::Backbone: no trunk");
    }
}

Backbone::~Backbone() = default;

std::unique_ptr<Backbone> Backbone::load(const std::filesystem::path& model,
                                         std::string* error) {
    std::shared_ptr<const Trunk> trunk = Trunk::load(model, error);
    if (!trunk) return nullptr;
    return std::make_unique<Backbone>(std::move(trunk));
}

std::optional<std::vector<float>> Backbone::features(
    std::span<const std::uint8_t> chips,
    const std::function<bool()>& stop) const {
    if (chips.size() % kChipBytes != 0) {
        throw std::invalid_argument(
            "learn::Backbone::features: not a whole number of chips");
    }
    const size_t count = chips.size() / kChipBytes;
    std::vector<float> features(count * kFeatureCount);
    std::vector<float> input;
    for (size_t start = 0; start < count; start += kFeatureBatch) {
        if (stop && stop()) return std::nullopt;
        const size_t n = std::min(kFeatureBatch, count - start);
        input.resize(n * 3 * kPlane);
        for (size_t i = 0; i < n; ++i) {
            normalise_chip(chips.data() + (start + i) * kChipBytes,
                           input.data() + i * 3 * kPlane);
        }
        // (n, 512, 2, 2): each feature the mean of its chip's four cells,
        // the network's global pooling.
        const std::vector<float> cells =
            trunk_->run(input.data(), n, kChipPx, kChipPx);
        float* out = features.data() + start * kFeatureCount;
        for (size_t i = 0; i < n * kFeatureCount; ++i) {
            const float* four = cells.data() + i * kChipCells;
            float sum = 0.0f;
            for (size_t k = 0; k < kChipCells; ++k) sum += four[k];
            out[i] = sum / static_cast<float>(kChipCells);
        }
    }
    return features;
}

}  // namespace geolabeller::learn
