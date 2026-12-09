#pragma once

// A detector file's heads (core/detector_model.h, which raster/
// detector_file reads and writes) as the learning's own (learn/
// detector_head.h), and back: the one place the two meet, since raster and
// learn do not include each other.

#include <span>
#include <vector>

#include "core/detector_model.h"
#include "learn/detector_head.h"

namespace geolabeller::learn {

// The head in ``weights``, without its normalisation. std::invalid_argument
// for weights whose sizes do not fit (HeadWeights::shape_error).
DetectorHead head_of(const detection::HeadWeights& weights);

// ``head`` with the mean and spread its inputs are normalised by.
detection::HeadWeights weights_of(const DetectorHead& head,
                                  std::span<const float> mean,
                                  std::span<const float> spread);

// What fit_focal learnt, as a file keeps it.
detection::HeadWeights weights_of(const Fitted& fitted);

// Detector.probabilities (and the second look's for one view):
// head_probabilities of ``n`` rows of X with the weights' own head and
// normalisation.
std::vector<float> probabilities(const detection::HeadWeights& weights,
                                 const float* X, size_t n);

}  // namespace geolabeller::learn
