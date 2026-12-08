#pragma once

// Suggest Confidence Ratings: which labels a confidence model learns from,
// which it rates, and whether a class can be learned. The C++ counterpart
// of the rules in the Python app's app/confidence_review/ratings.py (the
// training itself is learn/confidence_trainer.h).
//
// A label's confidence is 1-5 from a person, or unset. Per class, a model
// learns from the labels people rated and suggests a rating for those
// nobody has: a class of its own each, because what makes a labeller sure
// of a vessel is not what makes them sure of a buoy.
//
// What is learned from: ratings a person gave - typed in the Snippet
// Editor, or corrected in the suggestions window. NOT ratings accepted in
// bulk from an earlier round of suggestions (they carry kSuggestedKey):
// the model would be trained on its own guesses, and grow surer without
// growing righter. Rejected labels are neither learned from nor rated.
//
// The rules (Ryan, 2026-11-24): a class needs kConfidenceMinRated rated
// labels; a rating is learned only from kConfidenceMinPerRating examples
// of it; and there must be two ratings to tell apart. Every view is rated
// from its own snippet.

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"
#include "core/learn_examples.h"
#include "core/project.h"

namespace geolabeller {

inline constexpr int kConfidenceMinRated = 30;              // a class needs
inline constexpr int kConfidenceMinPerRating = kLearnMinPerClass;   // 5
inline constexpr int kConfidenceMinRatings = kLearnMinClasses;      // 2
inline constexpr int kConfidenceChipPx = 224;   // source pixels read
// Bounds on what is held at once (2.11.1): a rating's examples are capped
// (taken evenly through them), and suggestions are made a batch at a time.
inline constexpr int kConfidenceExamplesPerRating = 500;
inline constexpr int kConfidenceSuggestBatch = 1000;
inline constexpr int kConfidenceLowest = 1;
inline constexpr int kConfidenceHighest = 5;

// One label, as much of it as rating it needs.
struct ConfidenceView {
    LabelId label_id = 0;
    std::string image_path;
    double pixel_x = 0.0;
    double pixel_y = 0.0;
    std::string class_name;
    bool operator==(const ConfidenceView&) const = default;
};

struct RatedView {
    ConfidenceView view;
    int rating = 0;
    bool operator==(const RatedView&) const = default;
};

// class -> its labels, the classes in the order the project first gives
// one (a dict's order).
using RatedByClass = std::vector<std::pair<std::string, std::vector<RatedView>>>;
using WaitingByClass =
    std::vector<std::pair<std::string, std::vector<ConfidenceView>>>;
// Ratings given in the suggestions window: label id -> rating.
using ConfidenceCorrections = std::map<LabelId, int>;

// examples(): what there is to learn from. A correction counts as a
// rating given by hand, whatever the label holds.
RatedByClass confidence_examples(const Project& project,
                                 const ConfidenceCorrections& corrections = {});
// unrated(): the labels nobody has rated, to suggest for.
WaitingByClass confidence_unrated(
    const Project& project, const ConfidenceCorrections& corrections = {});

// Whether a class can be learned, and from what.
struct ClassPlan {
    std::string class_name;
    std::map<int, int> counts;      // rating -> rated labels
    int unrated = 0;

    int rated() const;
    // The ratings with examples enough, lowest first.
    std::vector<int> learnable() const;
    // rating -> how many examples it has, for those too few.
    std::vector<std::pair<int, int>> left_out() const;
    // Why the class is not learned ("29 rated labels; 30 needed"), or
    // empty when it is.
    std::string reason() const;
};

// plans(): a plan for every class with a rated or an unrated label, by
// name.
std::vector<ClassPlan> confidence_plans(const RatedByClass& rated,
                                        const WaitingByClass& waiting);

// readiness(): why nothing can be trained yet, or empty when a class can.
std::string confidence_readiness(const std::vector<ClassPlan>& plans);

// capped(): at most ``per_rating`` examples of a rating, taken evenly
// through them (so no image or stretch of the survey is all that is
// learned from), the ratings lowest first.
std::vector<RatedView> capped_ratings(
    const std::vector<RatedView>& rated,
    int per_rating = kConfidenceExamplesPerRating);

// What a training runs on, gathered from the project at one moment.
struct ConfidencePrepared {
    RatedByClass rated;
    WaitingByClass waiting;
    std::vector<ClassPlan> plans;

    // Every label waiting for a rating, in the waiting order.
    std::vector<ConfidenceView> views() const;
    // Rated labels of the classes that can be learned.
    int n_examples() const;
    const std::vector<RatedView>* rated_of(const std::string& name) const;
    const std::vector<ConfidenceView>* waiting_of(const std::string& name) const;
};

// prepare(): throws LearnRefused, with confidence_readiness's text, when
// no class can be learned yet.
ConfidencePrepared prepare_confidence(
    const Project& project, const ConfidenceCorrections& corrections = {});

// still_open(): whether a suggestion made for ``view`` still stands: its
// label is there, the same class at the same place (to the whole pixel),
// not rejected, and nobody has rated it.
bool confidence_still_open(const Project& project, const ConfidenceView& view);

// valid_rating(): a whole number 1-5 (not true, not 2.0, not "3").
bool valid_rating(const Json& value);

struct ConfidenceSuggestion {
    int rating = 0;
    double certainty = 0.0;     // the model's probability of it
    // rating -> probability, in the model's order (lowest rating first).
    std::vector<std::pair<int, double>> probabilities;

    // "4 of 5, 0.62 sure (3: 0.30, 5: 0.08)".
    std::string describe() const;
};

}  // namespace geolabeller
