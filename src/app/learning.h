#pragma once

// The network the learning windows train on - models/resnet18_trunk.onnx
// beside the program - loaded once, on a thread of its own, the first time
// a window asks for it, and kept for the rest of the run. The C++
// counterpart of the Python app's learner.checked() / available(), which
// look for PyTorch: here the model file is what can be missing.

#include <memory>
#include <optional>
#include <string>

#include "learn/backbone.h"
#include "learn/learn_task.h"

namespace geolabeller::app {

class Learning {
public:
    Learning() = default;
    ~Learning();
    Learning(const Learning&) = delete;
    Learning& operator=(const Learning&) = delete;

    // Start loading it, unless it is loaded, loading or known missing.
    void probe();
    // Once a frame: a load that has finished is taken in.
    void poll();
    // Being loaded.
    bool probing() const { return task_ != nullptr; }

    // Loaded: the network, for as long as this lives; else null.
    const learn::FeatureNet* net() const { return net_.get(); }
    // Loaded: the trunk under it (Find Objects scans with it); else null.
    std::shared_ptr<const learn::Trunk> trunk() const {
        return net_ ? net_->trunk() : nullptr;
    }
    // What the windows say of it: "Loading the model...", "ResNet18 on the
    // CPU (ONNX Runtime 1.32.0)", or why it cannot be had.
    std::string text() const;
    // Known not to be had: why (Suggest ratings... is greyed, saying so).
    std::optional<std::string> why_not() const;

private:
    struct Loaded {
        std::shared_ptr<learn::Backbone> net;
        std::string why;
    };
    std::unique_ptr<learn::LearnTask<Loaded>> task_;
    std::shared_ptr<learn::Backbone> net_;
    std::optional<std::string> why_not_;
};

}  // namespace geolabeller::app
