#pragma once

// Finding the object in a chip, for Model Review's Auto-center. The C++
// counterpart of the Python app's app/model_review/centering.py.
//
// The model team's centre is where their classifier's window sat, not
// where the clutter is; a label put there sits beside the object. This
// offers a first guess by machine, to be looked at, not trusted.
//
// The method is mean shift towards contrast: a chip's background is its
// median grey; every pixel's weight is how far it stands from that, in
// robust standard deviations (the median absolute deviation), with the
// first two deviations forgiven so plain texture weighs nothing. From the
// chip's centre, the weighted mean of the pixels within a radius is taken,
// the window moves there, and again, until it settles - on the nearest
// patch of anything that stands out, bright or dark. Nothing standing out
// is the honest answer nullopt, and the centre is left alone.
//
// The arithmetic is numpy's as the Python app runs it: float32 throughout
// (numpy 2 casts a Python float to the array's float32), sums in numpy's
// pairwise order, medians as numpy takes them. So the answers are the
// Python app's to the bit, not merely close.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace geolabeller {

// Weights are deviations from the background beyond this many, so that
// ordinary texture (within about two sigma) carries no weight at all.
inline constexpr double kForgivenSigma = 2.0;
// Something is there only if some pixel within reach stands this far out
// (after the smoothing, which halves pixel noise).
inline constexpr double kMinPeak = 3.0;
// And carries at least this much weight in all: a few real pixels.
inline constexpr double kMinMass = 20.0;
inline constexpr int kMaxCentreSteps = 30;
inline constexpr double kSettledPx = 0.25;

// A chip as one band of grey, row by row: ``width`` x ``height`` values.
// Any pixel type is first made float32, as np.asarray(gray, float32) does.
struct GreyChip {
    std::span<const float> pixels;
    int width = 0;
    int height = 0;
};

// _smoothed: a 3 x 3 box blur, edges repeated: pixel noise averaged down
// before anything is judged by it.
std::vector<float> smoothed(const GreyChip& gray);

// anomaly_weights: how much each pixel stands out from the chip's
// background, in robust sigmas beyond the forgiven two; zero for ordinary
// texture.
std::vector<float> anomaly_weights(const GreyChip& gray);

// find_centre: where the object nearest ``start`` (column, row) is, within
// the chip: (column, row), or nullopt when nothing stands out. ``radius``
// is the mean shift window in pixels - a quarter of the chip suits a chip
// framed around one object. An empty chip has nothing in it.
std::optional<std::array<double, 2>> find_centre(const GreyChip& gray,
                                                 std::array<double, 2> start,
                                                 double radius);

// numpy's sum of float32 values (np.add.reduce over a contiguous array):
// pairwise, in blocks of 128 with eight running sums.
float numpy_sum(std::span<const float> values);

// np.median of float32 values: the middle one, or the mean of the middle
// two taken in float32.
float numpy_median(std::vector<float> values);

}  // namespace geolabeller
