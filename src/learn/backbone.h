#pragma once

// ResNet18 as Model Review learns on it: ImageNet's network without its
// last layer, frozen, turning a chip into 512 numbers. A small layer
// trained on those numbers is what learns; this part never changes.
//
// The network runs in ONNX Runtime, from models/resnet18_features.onnx
// beside the executable. models/make_resnet18_features.py made that file
// from the Python app's own network (app/model_review/learner.py,
// _resnet18), with its weights stored at half precision; ONNX Runtime
// widens them when it loads the file and runs the network in 32 bits.
//
// This library is the only code that touches ONNX Runtime, as raster is
// the only code that touches GDAL.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace geolabeller::learn {

// A chip is seen at this size, as in the Python app (snippet_store.INPUT_PX).
inline constexpr int kChipPx = 64;
// Bytes of one chip: kChipPx rows of kChipPx pixels, red, green, blue.
inline constexpr size_t kChipBytes = size_t{kChipPx} * kChipPx * 3;
// What the network says of a chip.
inline constexpr int kFeatureCount = 512;
// Chips through the network at a time (learner.FEATURE_BATCH): between
// two batches, a stop is heard.
inline constexpr size_t kFeatureBatch = 64;

// <exe folder>/models/resnet18_features.onnx.
std::filesystem::path default_model_path();

// ONNX Runtime's version, "1.32.0".
std::string runtime_version();

// A chip as the network takes it, from its bytes: three planes (red, green,
// blue), each value (byte / 255 - mean) / std with ImageNet's mean and std,
// worked in 32 bits in the order the Python learner works it, so the
// numbers are the same to the bit. ``out`` holds 3 * kChipPx * kChipPx.
void normalise_chip(const std::uint8_t* chip, float* out);

// What turns chips into features, for the learner: ResNet18 in the app,
// a stand-in in the tests.
class FeatureNet {
public:
    virtual ~FeatureNet() = default;
    // The features of the chips, kChipBytes each one after another:
    // kFeatureCount numbers a chip, in the chips' order. ``stop`` is asked
    // before each batch; nothing comes back when it says stop.
    virtual std::optional<std::vector<float>> features(
        std::span<const std::uint8_t> chips,
        const std::function<bool()>& stop) const = 0;
};

class Backbone : public FeatureNet {
public:
    // Null, and why in ``error``, when the file cannot be loaded or is not
    // a network that takes chips and gives kFeatureCount numbers.
    static std::unique_ptr<Backbone> load(const std::filesystem::path& model,
                                          std::string* error = nullptr);
    ~Backbone() override;
    Backbone(const Backbone&) = delete;
    Backbone& operator=(const Backbone&) = delete;

    // The features of the chips, kChipBytes each one after another:
    // kFeatureCount numbers a chip, in the chips' order. ``stop`` is asked
    // before each batch; nothing comes back when it says stop. Throws
    // std::runtime_error when the network fails.
    std::optional<std::vector<float>> features(
        std::span<const std::uint8_t> chips,
        const std::function<bool()>& stop = {}) const override;

private:
    struct Impl;
    explicit Backbone(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace geolabeller::learn
