#include "learn/backbone.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <onnxruntime_cxx_api.h>

#include "core/paths.h"

namespace geolabeller::learn {

namespace {

constexpr size_t kPlane = size_t{kChipPx} * kChipPx;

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

// One ONNX Runtime environment for the process, made when first wanted.
Ort::Env& environment() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "GeoLabeller");
    return env;
}

bool is(const std::vector<int64_t>& shape,
        const std::vector<int64_t>& wanted) {
    // -1 (or any negative) is a size the network leaves open: the count.
    if (shape.size() != wanted.size()) return false;
    for (size_t i = 0; i < shape.size(); ++i) {
        if (wanted[i] >= 0 && shape[i] != wanted[i]) return false;
    }
    return true;
}

}  // namespace

std::filesystem::path default_model_path() {
    return executable_dir() / "models" / "resnet18_features.onnx";
}

std::string runtime_version() {
    return Ort::GetVersionString();
}

void normalise_chip(const std::uint8_t* chip, float* out) {
    for (size_t p = 0; p < kPlane; ++p) {
        for (size_t c = 0; c < 3; ++c) {
            const float value = static_cast<float>(chip[p * 3 + c]) / 255.0f;
            out[c * kPlane + p] = (value - kMean[c]) / kStd[c];
        }
    }
}

struct Backbone::Impl {
    // Run is safe from several threads at once, but not a const call.
    mutable Ort::Session session{nullptr};
    std::string input_name;
    std::string output_name;
};

Backbone::Backbone(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Backbone::~Backbone() = default;

std::unique_ptr<Backbone> Backbone::load(const std::filesystem::path& model,
                                         std::string* error) {
    const auto refuse = [&](const std::string& why) {
        if (error) *error = why;
        return std::unique_ptr<Backbone>();
    };
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(model, ignored)) {
        return refuse("No model file at " + to_utf8(model));
    }
    try {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(
            GraphOptimizationLevel::ORT_ENABLE_ALL);
        // Between batches the worker threads sleep rather than spin: the
        // window shares the machine.
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        auto impl = std::make_unique<Impl>();
        impl->session = Ort::Session(environment(), model.c_str(), options);
        Ort::Session& session = impl->session;
        if (session.GetInputCount() != 1 || session.GetOutputCount() != 1) {
            return refuse(to_utf8(model) +
                          " is not the network Model Review learns on: it "
                          "should take chips and give features");
        }
        Ort::AllocatorWithDefaultOptions allocator;
        impl->input_name = session.GetInputNameAllocated(0, allocator).get();
        impl->output_name = session.GetOutputNameAllocated(0, allocator).get();
        const auto in = session.GetInputTypeInfo(0)
                            .GetTensorTypeAndShapeInfo()
                            .GetShape();
        const auto out = session.GetOutputTypeInfo(0)
                             .GetTensorTypeAndShapeInfo()
                             .GetShape();
        if (!is(in, {-1, 3, kChipPx, kChipPx}) ||
            !is(out, {-1, kFeatureCount})) {
            return refuse(to_utf8(model) +
                          " is not the network Model Review learns on: it "
                          "should take 3 x 64 x 64 chips and give 512 "
                          "features");
        }
        return std::unique_ptr<Backbone>(new Backbone(std::move(impl)));
    } catch (const Ort::Exception& e) {
        return refuse(e.what());
    }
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
    const Ort::MemoryInfo memory =
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const char* input_names[] = {impl_->input_name.c_str()};
    const char* output_names[] = {impl_->output_name.c_str()};
    for (size_t start = 0; start < count; start += kFeatureBatch) {
        if (stop && stop()) return std::nullopt;
        const size_t n = std::min(kFeatureBatch, count - start);
        input.resize(n * 3 * kPlane);
        for (size_t i = 0; i < n; ++i) {
            normalise_chip(chips.data() + (start + i) * kChipBytes,
                           input.data() + i * 3 * kPlane);
        }
        const std::array<int64_t, 4> shape = {static_cast<int64_t>(n), 3,
                                              kChipPx, kChipPx};
        try {
            const Ort::Value tensor = Ort::Value::CreateTensor<float>(
                memory, input.data(), input.size(), shape.data(),
                shape.size());
            const std::vector<Ort::Value> result = impl_->session.Run(
                Ort::RunOptions{nullptr}, input_names, &tensor, 1,
                output_names, 1);
            const float* data = result.front().GetTensorData<float>();
            std::copy(data, data + n * kFeatureCount,
                      features.begin() +
                          static_cast<std::ptrdiff_t>(start * kFeatureCount));
        } catch (const Ort::Exception& e) {
            throw std::runtime_error(std::string("ResNet18 failed: ") +
                                     e.what());
        }
    }
    return features;
}

}  // namespace geolabeller::learn
