#pragma once

// What Model Review learns from: the verdicts given in the window, the
// review file's notes of earlier rounds, and the project's own labels.
// The C++ counterpart of gather_examples, readiness and name_of in the
// Python app's app/model_review/learner.py.
//
// One example per place and class: the chips given a verdict here, the
// chips the file's notes say were reviewed before (an ignored one at the
// file's centre; a labelled one through its label, where the user put
// it), and the project's labels - of the classes seen in verdicts, and of
// every class that is not one the file's model predicts (its chips are
// never that: the labels of a predicted class would teach a verdict no
// chip can take) - at most ``labels_per_class`` of each, drawn at random
// by Python's own generator, so the same draw as the Python app's.

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/project.h"
#include "core/review_source.h"

namespace geolabeller {

// learner.py's limits.
inline constexpr int kLearnMinClasses = 2;
inline constexpr int kLearnMinPerClass = 5;
inline constexpr int kLearnLabelsPerClass = 500;
inline constexpr double kLearnHoldOut = 0.2;    // of each class held out
inline constexpr int kLearnHoldOutFrom = 30;    // examples; fewer, none
inline constexpr int kLearnSelectFrom = 10;     // held out; fewer, no choice
inline constexpr int kLearnDefaultEpochs = 20;
inline constexpr int kLearnMinSteps = 300;      // optimiser steps at least
inline constexpr int kLearnPatienceSteps = 120; // then: steps without gain
inline constexpr int kLearnBatch = 64;
inline constexpr int kLearnViews = 8;           // turned and mirrored views

enum class ExampleOrigin { Verdict, Memory, Label };

// "verdict", "memory" or "label", as the Python app names them.
std::string_view origin_name(ExampleOrigin origin);

struct LearnExample {
    std::string image_path;
    double pixel_x = 0.0;
    double pixel_y = 0.0;
    std::string class_name;     // a class, or kIgnore
    ExampleOrigin origin = ExampleOrigin::Verdict;
    bool operator==(const LearnExample&) const = default;
};

// name_of: "Ignore" for kIgnore, any other class as it is.
std::string learn_class_label(std::string_view class_name);

// gather_examples: everything there is to learn from, in the Python app's
// order (verdicts in chip order, then notes, then the labels class by
// class in name order).
std::vector<LearnExample> gather_learn_examples(
    const Project& project, const std::vector<Chip>& chips,
    int labels_per_class = kLearnLabelsPerClass, std::uint64_t seed = 0);

// Classes and how many examples each, in the order a class first appears
// (a Counter's order).
std::vector<std::pair<std::string, int>> count_learn_classes(
    const std::vector<LearnExample>& examples);

// readiness: why training cannot start yet, word for word; empty when it
// can.
std::string learn_readiness(const std::vector<LearnExample>& examples);

}  // namespace geolabeller
