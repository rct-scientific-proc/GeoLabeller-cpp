#pragma once

// A trained detector as the two apps keep it (the Python app's
// app/detection/model.py's Model), in plain numbers: raster/detector_file
// reads and writes it, and learn/detector_weights turns its heads into the
// learning's own (learn::DetectorHead) and back. Neither library includes
// the other's headers, so the detector passes between them as this.
//
// It holds the two small heads - the detector's, and the second look's
// when it was trained with one - each with the mean and spread its inputs
// are normalised by; the figures they were trained with; their scores on
// the training set's test split; the training set they learnt from; and a
// fingerprint of what that was, so the window can say when the labels
// have changed since. ResNet18 itself is not in it.
//
// The figures are kept as the JSON the file holds, in their order, so a
// file of either app is written back with everything it said.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/json.h"
#include "core/snippet_spec.h"

namespace geolabeller::detection {

// The hidden layer of every head: Linear(inputs, 256), ReLU, Dropout,
// Linear(256, outputs) (train.make_head).
inline constexpr int kHeadHidden = 256;

// One head and its normalisation, as float32 numbers row after row. The
// keys are PyTorch's state: "0.weight", "0.bias", "3.weight", "3.bias".
struct HeadWeights {
    int inputs = 0;                     // 512 for ResNet18's descriptions
    int outputs = 0;
    std::vector<float> layer1_weight;   // kHeadHidden rows of inputs
    std::vector<float> layer1_bias;     // kHeadHidden
    std::vector<float> layer2_weight;   // outputs rows of kHeadHidden
    std::vector<float> layer2_bias;     // outputs
    std::vector<float> mean;            // inputs
    std::vector<float> std;             // inputs: the spread they are
                                        // divided by

    // "" when every part has the size inputs and outputs give it, else
    // what is wrong ("layer2_bias: 3 values for 4 outputs").
    std::string shape_error() const;
    bool operator==(const HeadWeights&) const = default;
};

// The second look: a classifier of the object classes (no background),
// asked of ``views`` turns of a proposal's snippet enlarged to ``net_px``.
struct NamerWeights {
    std::vector<std::string> classes;
    HeadWeights head;
    std::int64_t views = 8;
    std::int64_t net_px = 224;
    bool operator==(const NamerWeights&) const = default;
};

struct DetectorModel {
    // The square of ground, in metres, and the snippet size in pixels.
    double metres = 0.0;
    std::int64_t pixels = 0;
    // The object classes; the detector's output 0 is the background, its
    // output k class k - 1.
    std::vector<std::string> classes;
    HeadWeights detector;
    // detector.report: epochs, best_epoch, validation_loss, labels,
    // hard_negatives, mined, split.
    Json report = Json::object();
    std::optional<NamerWeights> namer;
    Json settings = Json::object();     // detection::Settings::to_dict
    std::string signature;              // of what it learned from
    Json check = nullptr;               // format 1's held-back check
    Json counts = Json::object();       // images, labels, ...
    std::string trained_at;             // "2026-12-09T14:41:00Z"
    // On the test split: {"detector": detector_scores, "namer": ...}, or
    // none.
    std::optional<Json> scores;
    std::string training_set;           // the file it learnt from
    // As the file said them (what is written is this app's own).
    std::string creator;
    std::string network;

    // std::invalid_argument for a size that is not above zero.
    SnippetSpec spec() const;
};

}  // namespace geolabeller::detection
