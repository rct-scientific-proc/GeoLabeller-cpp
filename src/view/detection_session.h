#pragma once

// Training and running the detector on a project: the C++ of the Python
// app's app/detection/session.py. Here so far: the rows of the training
// set a fit learns from (taught_in, choose_rows). The settings and the
// project's rules are core/detection_settings.h, the scores
// core/detection_scores.h.
//
// choose_rows draws its hard negatives as the Python app does, from numpy's
// Generator: the same seed takes the same rows.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/detection_settings.h"
#include "core/json.h"
#include "core/python_random.h"
#include "raster/training_set.h"

namespace geolabeller::detection {

// The rows of the training set a fit learns from, by row index.
struct Chosen {
    std::vector<std::int64_t> rows;
    std::vector<std::int64_t> y;        // 0 background, 1.. the classes
    std::vector<std::int64_t> split;    // 0 train, 1 validate, 2 test
    std::vector<std::string> classes;

    // {"train": {"labels", "hard_negatives"}, "validate": ..., "test": ...}
    Json counts() const;
};

// taught_in: the classes taught - kMinLabels label rows or more in the
// file (not removed), not left out - in ``order`` (the project's), then
// the file's others sorted by name.
std::vector<std::string> taught_in(const raster::trainingset::Table& table,
                                   const Settings& settings,
                                   const std::vector<std::string>& order);

// choose_rows: every active label row of ``classes``; and, split by split,
// hard negatives up to floor(``ratio`` times that split's labels): the
// ignored places first (the user's own word), then the detector's mistakes
// up to half of what is left, then background, either kind taking up what
// the other leaves. A kind with more rows than wanted gives a random
// choice of them (numpy's choice without replacement, from ``rng``). In
// row order. std::invalid_argument for a NaN ratio, as Python cannot
// floor one.
Chosen choose_rows(const raster::trainingset::Table& table,
                   const std::vector<std::string>& classes, double ratio,
                   NumpyGenerator& rng);

}  // namespace geolabeller::detection
