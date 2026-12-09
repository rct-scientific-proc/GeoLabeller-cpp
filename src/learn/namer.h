#pragma once

// The second look at a place, to name its class (the Python app's
// app/detection/classify.py and features.pooled_chips): the place's own
// snippet, enlarged to kNetPx, run through the trunk and averaged, in up
// to eight views (the snippet, its mirror, and the quarter turns of
// each); a head trained on the labels' snippets the same way names it,
// its probabilities averaged over the views.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "learn/trunk.h"

namespace geolabeller::learn {

// What the network sees of a snippet (classify.NET_PX).
inline constexpr int kNetPx = 224;
// Views the training set keeps of each label's snippet (trainingset.VIEWS).
inline constexpr int kViews = 8;
// Snippets through the network at a time (pooled_chips's batch).
inline constexpr size_t kNamerBatch = 64;

// classify._views: ``views`` (1, 2 or 8) of ``count`` square snippets of
// ``px`` pixels (red, green, blue, one after another): the snippets; then
// mirrored left to right; then for each quarter turn (np.rot90, 1 to 3)
// the turned snippets and the turned mirrors. Each view as long as
// ``chips``.
std::vector<std::vector<std::uint8_t>> chip_views(
    const std::vector<std::uint8_t>& chips, size_t count, int px, int views);

// torch.nn.functional.interpolate(mode="bilinear", align_corners=False)
// on ``planes`` planes of ``height`` x ``width`` 32-bit numbers, to
// ``out_height`` x ``out_width``, worked in 32 bits as PyTorch's CPU
// kernel works it.
std::vector<float> bilinear_resize(const float* planes, size_t count,
                                   int height, int width, int out_height,
                                   int out_width);

// features.pooled_chips: count x kTrunkFeatures, each of ``count`` square
// snippets of ``px`` pixels normalised as feature_map normalises,
// enlarged to ``net_px`` (bilinear) when that is given and differs, run
// through the trunk and averaged over the picture (ResNet18's own
// pooling), kNamerBatch at a time. ``stop`` is asked before each batch;
// LearnCancelled when it says stop.
std::vector<float> pooled_chips(const Trunk& trunk,
                                const std::vector<std::uint8_t>& chips,
                                size_t count, int px, int net_px = 0,
                                const std::function<bool()>& stop = {});

// classify.describe: one count x kTrunkFeatures description per view.
std::vector<std::vector<float>> describe_views(
    const Trunk& trunk, const std::vector<std::uint8_t>& chips, size_t count,
    int px, int views, int net_px = kNetPx,
    const std::function<bool()>& stop = {});

// A head's probabilities: rows of kTrunkFeatures numbers in, ``rows`` x
// outputs probabilities out (the head normalises the rows itself).
using HeadProbabilities =
    std::function<std::vector<float>(const std::vector<float>& rows,
                                     size_t count)>;

// Classifier.probabilities: the head's probabilities of each view's
// descriptions, averaged over the views (summed in the views' order, then
// divided), count x outputs.
std::vector<float> averaged_probabilities(
    const HeadProbabilities& head,
    const std::vector<std::vector<float>>& described, size_t count);

}  // namespace geolabeller::learn
