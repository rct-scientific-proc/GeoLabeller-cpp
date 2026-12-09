#pragma once

// How good a detector is: its scores on the training set's test split
// (the Python app's app/detection/session.py: average_precision,
// detector_scores, namer_scores, scores_summary), and its proposals
// against objects whose places are known (app/detection/evaluate.py, all
// of it: the CIFAR test set is scored with these).
//
// Worked as numpy works them, so the numbers - and the line the window
// shows - are the Python app's to the digit: the detector's probabilities
// are 32-bit floats, and "something is here" is 1 - the background's, in
// 32 bits; a threshold is compared in 32 bits too (numpy turns the Python
// float into the array's type); precision and recall are doubles, and the
// area under their curve is summed in numpy's pairwise order. Each score
// written is Python's round(value, 4), or null (None) where it divides by
// nothing.
//
// The scores are kept as JSON, as the detector file keeps them (and as a
// file of either app gives them back), in the Python app's key order.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/json.h"

namespace geolabeller::detection {

// average_precision: the area under the precision-recall curve of
// ``scores`` (most sure first; equal scores in their order) for ``truth``,
// precision made non-increasing from the end. 0.0 when nothing is true.
double average_precision(std::span<const float> scores,
                         const std::vector<bool>& truth);

// _ratio: round(a / b, 4), or null for b of 0.
Json score_ratio(std::int64_t a, std::int64_t b);

// detector_scores: the detector on test rows. ``probs`` holds a row of
// ``outputs`` probabilities for each of ``y`` (0 background, 1.. the
// classes), output 0 the background's. Of the labels, how many it is sure
// of (1 - background at least ``threshold``) and names right (the likeliest
// class after the background; the first of equals); of the hard negatives,
// how many it takes for objects; the average precision of "something is
// here"; and per class, precision and recall:
//
//   {"threshold", "labels", "hard_negatives", "recall", "precision",
//    "false_alarms", "class_right", "average_precision",
//    "classes": {name: {"labels", "recall", "precision"}}}
//
// std::invalid_argument when ``probs`` is not y.size() rows of ``outputs``.
Json detector_scores(std::span<const float> probs, size_t outputs,
                     std::span<const std::int64_t> y,
                     const std::vector<std::string>& classes, double threshold);

// namer_scores: the second look on the test labels (``y`` from 0, a row of
// classes.size()... ``outputs`` probabilities each): how often it names
// the class, overall and per class.
//
//   {"labels", "right", "classes": {name: {"labels", "right"}}}
Json namer_scores(std::span<const float> probs, size_t outputs,
                  std::span<const std::int64_t> y,
                  const std::vector<std::string>& classes);

// scores_summary: one line of the test split's scores for the window, from
// {"detector": detector_scores, "namer": namer_scores or null} - "" when
// there are none:
//
//   "On the test split (120 labels, 1200 hard negatives) at 0.50: found
//    93% of the labels (precision 81%) and took 2% of the hard negatives
//    for objects; average precision 0.95; class right 88% (71% with the
//    second look)"
//
// Written as Python's f-string writes it, from whatever the JSON holds (a
// file's scores are read as they are); std::out_of_range where a key the
// line needs is missing, as Python raises KeyError.
std::string scores_summary(const Json& scores);

// -- proposals against known objects (evaluate.py) --------------------------------

// An object whose place is known.
struct Known {
    std::string image;          // the image's name
    double x = 0.0;             // original pixels
    double y = 0.0;
    std::string class_name;
    double radius = 0.0;        // original pixels within which it is found
    bool decoy = false;         // a known thing that is not one of the classes
};

// A proposal as match() needs it: its image's name, place, class and how
// sure it is.
struct Proposed {
    std::string image;
    double x = 0.0;
    double y = 0.0;
    std::string class_name;
    double score = 0.0;
};

// One proposal's record.
struct MatchRecord {
    std::string image;
    double score = 0.0;
    bool hit = false;                       // it found an object
    bool class_right = false;               // ...and named its class
    std::optional<std::string> class_name;  // the object's class, if found
    bool decoy = false;                     // a false alarm on a decoy

    // {"image", "score", "hit", "class_right", "class", "decoy"}
    Json to_json() const;
};

// match: one record per proposal, image by image (by name), each image's
// surest first (equal scores in the order given). A proposal finds the
// nearest object within its radius that no surer proposal found; every
// other is a false alarm, one within a decoy's radius counted apart.
std::vector<MatchRecord> match(const std::vector<Proposed>& proposals,
                               const std::vector<Known>& known);

// One threshold's row of summary().
struct ThresholdRow {
    double threshold = 0.0;
    std::int64_t proposals = 0;
    std::int64_t found = 0;
    double recall = 0.0;
    double precision = 0.0;
    double false_per_image = 0.0;
    std::int64_t false_on_decoys = 0;
    double class_right = 0.0;
};

struct Summary {
    std::int64_t objects = 0;
    std::int64_t images = 0;
    double average_precision = 0.0;
    std::vector<ThresholdRow> rows;

    // {"objects", "images", "average_precision", "rows": [{"threshold",
    // "proposals", "found", "recall", "precision", "false_per_image",
    // "false_on_decoys", "class_right"}]}
    Json to_json() const;
};

// summary: the average precision over every threshold (precision made
// non-increasing), and at each of ``thresholds``: proposals, objects found,
// recall, precision, false alarms per image (of them on decoys), class
// right among those found.
Summary summary(const std::vector<MatchRecord>& records,
                const std::vector<Known>& known, std::int64_t images,
                const std::vector<double>& thresholds = {0.3, 0.5, 0.7, 0.9});

// per_class_recall: of each class's objects (by name, sorted), the share
// found at ``threshold`` or above.
std::vector<std::pair<std::string, double>> per_class_recall(
    const std::vector<MatchRecord>& records, const std::vector<Known>& known,
    double threshold);

}  // namespace geolabeller::detection
