#include "learn/trunk.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <onnxruntime_cxx_api.h>

#include "core/paths.h"

namespace geolabeller::learn {

namespace {

// ImageNet's mean and spread of each channel times 255, as
// features.feature_map takes them: np.array(IMAGENET_MEAN, np.float32) *
// 255.0, so each is the 32-bit number multiplied in 32 bits.
const std::array<float, 3> kMean255 = {static_cast<float>(0.485) * 255.0f,
                                       static_cast<float>(0.456) * 255.0f,
                                       static_cast<float>(0.406) * 255.0f};
const std::array<float, 3> kStd255 = {static_cast<float>(0.229) * 255.0f,
                                      static_cast<float>(0.224) * 255.0f,
                                      static_cast<float>(0.225) * 255.0f};

// One ONNX Runtime environment for the process, made when first wanted.
Ort::Env& environment() {
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "GeoLabeller");
    return env;
}

bool is(const std::vector<int64_t>& shape,
        const std::vector<int64_t>& wanted) {
    // -1 (or any negative) is a size the network leaves open.
    if (shape.size() != wanted.size()) return false;
    for (size_t i = 0; i < shape.size(); ++i) {
        if (wanted[i] >= 0 && shape[i] != wanted[i]) return false;
    }
    return true;
}

// numpy's np.pad(..., mode="symmetric") past the end of an axis of ``n``:
// the picture mirrored with its edge repeated, again and again.
int mirrored(int i, int n) {
    const int period = 2 * n;
    int j = i % period;
    return j < n ? j : period - 1 - j;
}

}  // namespace

std::filesystem::path default_model_path() {
    return executable_dir() / "models" / "resnet18_trunk.onnx";
}

std::string runtime_version() {
    return Ort::GetVersionString();
}

void normalise_picture(const std::uint8_t* rgb, int width, int height,
                       float* out) {
    const size_t plane = static_cast<size_t>(width) * height;
    for (size_t p = 0; p < plane; ++p) {
        for (size_t c = 0; c < 3; ++c) {
            out[c * plane + p] =
                (static_cast<float>(rgb[p * 3 + c]) - kMean255[c]) /
                kStd255[c];
        }
    }
}

struct Trunk::Impl {
    // Run is safe from several threads at once, but not a const call.
    mutable Ort::Session session{nullptr};
    std::string input_name;
    std::string output_name;
};

Trunk::Trunk(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Trunk::~Trunk() = default;

std::shared_ptr<const Trunk> Trunk::load(const std::filesystem::path& model,
                                         std::string* error) {
    const auto refuse = [&](const std::string& why) {
        if (error) *error = why;
        return std::shared_ptr<const Trunk>();
    };
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(model, ignored)) {
        return refuse("No model file at " + to_utf8(model));
    }
    const std::string not_it =
        to_utf8(model) +
        " is not GeoLabeller's ResNet18: it should take pictures (3 x "
        "height x width) and give 512 numbers for each 32 x 32 cell";
    try {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(
            GraphOptimizationLevel::ORT_ENABLE_ALL);
        // Between runs the worker threads sleep rather than spin: the
        // window shares the machine.
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        auto impl = std::make_unique<Impl>();
        impl->session = Ort::Session(environment(), model.c_str(), options);
        Ort::Session& session = impl->session;
        if (session.GetInputCount() != 1 || session.GetOutputCount() != 1) {
            return refuse(not_it);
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
        if (!is(in, {-1, 3, -1, -1}) || !is(out, {-1, kTrunkFeatures, -1, -1})) {
            return refuse(not_it);
        }
        return std::shared_ptr<const Trunk>(new Trunk(std::move(impl)));
    } catch (const Ort::Exception& e) {
        return refuse(e.what());
    }
}

std::vector<float> Trunk::run(const float* pictures, size_t count, int height,
                              int width) const {
    if (height <= 0 || width <= 0) {
        throw std::invalid_argument("learn::Trunk::run: an empty picture");
    }
    // Each of the five halvings rounds up: ceil(size / 32) cells.
    const size_t rows = static_cast<size_t>((height + kCellPx - 1) / kCellPx);
    const size_t columns = static_cast<size_t>((width + kCellPx - 1) / kCellPx);
    const size_t size = count * 3 * static_cast<size_t>(height) * width;
    std::vector<float> out(count * kTrunkFeatures * rows * columns);
    if (count == 0) return out;
    const Ort::MemoryInfo memory =
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const char* input_names[] = {impl_->input_name.c_str()};
    const char* output_names[] = {impl_->output_name.c_str()};
    const std::array<int64_t, 4> shape = {static_cast<int64_t>(count), 3,
                                          height, width};
    try {
        // ONNX Runtime does not write to an input: the cast only meets
        // its signature.
        const Ort::Value tensor = Ort::Value::CreateTensor<float>(
            memory, const_cast<float*>(pictures), size, shape.data(),
            shape.size());
        const std::vector<Ort::Value> result = impl_->session.Run(
            Ort::RunOptions{nullptr}, input_names, &tensor, 1, output_names,
            1);
        const auto got =
            result.front().GetTensorTypeAndShapeInfo().GetShape();
        if (!is(got, {static_cast<int64_t>(count), kTrunkFeatures,
                      static_cast<int64_t>(rows),
                      static_cast<int64_t>(columns)})) {
            throw std::runtime_error("ResNet18 gave cells of another size");
        }
        const float* data = result.front().GetTensorData<float>();
        std::copy(data, data + out.size(), out.begin());
    } catch (const Ort::Exception& e) {
        throw std::runtime_error(std::string("ResNet18 failed: ") + e.what());
    }
    return out;
}

Cells Trunk::cells(const std::uint8_t* rgb, int width, int height) const {
    if (height <= 0 || width <= 0 || height % kCellPx || width % kCellPx) {
        throw std::invalid_argument(
            "learn::Trunk::cells: a picture must be a whole number of 32 px "
            "cells each way");
    }
    std::vector<float> ready(3 * static_cast<size_t>(width) * height);
    normalise_picture(rgb, width, height, ready.data());
    const std::vector<float> planes = run(ready.data(), 1, height, width);
    Cells out;
    out.rows = height / kCellPx;
    out.columns = width / kCellPx;
    const size_t plane = static_cast<size_t>(out.rows) * out.columns;
    out.values.resize(plane * kTrunkFeatures);
    // (512, rows, columns) to (rows, columns, 512).
    for (size_t f = 0; f < kTrunkFeatures; ++f) {
        const float* from = planes.data() + f * plane;
        for (size_t p = 0; p < plane; ++p) {
            out.values[p * kTrunkFeatures + f] = from[p];
        }
    }
    return out;
}

Cells feature_map(const Trunk& trunk, const std::uint8_t* rgb, int width,
                  int height, int tile, int margin) {
    if (width <= 0 || height <= 0) {
        throw std::invalid_argument("learn::feature_map: an empty picture");
    }
    const int h = (height + kCellPx - 1) / kCellPx;
    const int w = (width + kCellPx - 1) / kCellPx;
    const int full_w = w * kCellPx;
    const int full_h = h * kCellPx;
    // The bottom and right mirrored out to a whole cell.
    std::vector<std::uint8_t> padded;
    const std::uint8_t* picture = rgb;
    if (full_w != width || full_h != height) {
        padded.resize(static_cast<size_t>(full_w) * full_h * 3);
        for (int y = 0; y < full_h; ++y) {
            const int sy = mirrored(y, height);
            for (int x = 0; x < full_w; ++x) {
                const int sx = mirrored(x, width);
                const std::uint8_t* from =
                    rgb + (static_cast<size_t>(sy) * width + sx) * 3;
                std::uint8_t* to =
                    padded.data() + (static_cast<size_t>(y) * full_w + x) * 3;
                to[0] = from[0];
                to[1] = from[1];
                to[2] = from[2];
            }
        }
        picture = padded.data();
    }
    Cells out;
    out.rows = h;
    out.columns = w;
    out.values.resize(static_cast<size_t>(h) * w * kTrunkFeatures);
    const int step = std::max(1, tile / kCellPx);
    const int extra = margin / kCellPx;
    std::vector<std::uint8_t> crop;
    for (int cy0 = 0; cy0 < h; cy0 += step) {
        for (int cx0 = 0; cx0 < w; cx0 += step) {
            const int cy1 = std::min(h, cy0 + step);
            const int cx1 = std::min(w, cx0 + step);
            const int ay0 = std::max(0, cy0 - extra);
            const int ax0 = std::max(0, cx0 - extra);
            const int ay1 = std::min(h, cy1 + extra);
            const int ax1 = std::min(w, cx1 + extra);
            const int crop_w = (ax1 - ax0) * kCellPx;
            const int crop_h = (ay1 - ay0) * kCellPx;
            crop.resize(static_cast<size_t>(crop_w) * crop_h * 3);
            for (int y = 0; y < crop_h; ++y) {
                const std::uint8_t* from =
                    picture + ((static_cast<size_t>(ay0) * kCellPx + y) *
                                   full_w +
                               static_cast<size_t>(ax0) * kCellPx) *
                                  3;
                std::copy(from, from + static_cast<size_t>(crop_w) * 3,
                          crop.data() + static_cast<size_t>(y) * crop_w * 3);
            }
            const Cells part = trunk.cells(crop.data(), crop_w, crop_h);
            for (int cy = cy0; cy < cy1; ++cy) {
                for (int cx = cx0; cx < cx1; ++cx) {
                    const float* from = part.at(cy - ay0, cx - ax0);
                    std::copy(from, from + kTrunkFeatures,
                              out.values.begin() +
                                  static_cast<std::ptrdiff_t>(
                                      (static_cast<size_t>(cy) * w + cx) *
                                      kTrunkFeatures));
                }
            }
        }
    }
    return out;
}

}  // namespace geolabeller::learn
