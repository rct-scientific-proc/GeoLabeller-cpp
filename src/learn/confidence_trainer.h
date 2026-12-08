#pragma once

// Suggest Confidence Ratings, the training: a learner per class, its
// "classes" the ratings as text, kept between trainings so a second one
// reads no snippet twice. The C++ counterpart of the Trainer in the Python
// app's app/confidence_review/ratings.py (ResNet18 only); the rules of
// what is learned from are core/confidence_rules.h.
//
// run() touches nothing of the project: the ConfidencePrepared was
// gathered on the UI thread, and run() is a LearnTask job.

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/chip_source.h"
#include "core/confidence_rules.h"
#include "learn/backbone.h"
#include "learn/chip_learner.h"
#include "learn/learn_report.h"

namespace geolabeller::learn {

// What came of training one class.
struct ConfidenceClassResult {
    ClassPlan plan;
    std::optional<TrainingReport> report;   // none when not trained
    std::string failed;                     // why it could not be trained
    std::int64_t suggested = 0;

    // Of the held-out labels, the share rated within one of what the
    // person gave; NaN when nothing was held out.
    double within_one() const;
};

struct ConfidenceOutcome {
    // A class a result, by name (every plan's class).
    std::vector<ConfidenceClassResult> results;
    // label id -> suggestion.
    std::map<LabelId, ConfidenceSuggestion> suggestions;

    // "Trained 2 classes; 41 labels given a suggested rating." or "No
    // class was trained."
    std::string summary() const;
};

class ConfidenceTrainer {
public:
    // The source and the network must outlive the trainer.
    ConfidenceTrainer(ChipSource& source, const FeatureNet& net,
                      int chip_px = kConfidenceChipPx, std::uint64_t seed = 0);

    int chip_px() const { return chip_px_; }
    // The class's learner, made on first asking.
    ChipLearner& learner_for(const std::string& class_name);
    size_t learners() const { return learners_.size(); }

    // Train every class that can be, and suggest for its unrated labels.
    // Throws LearnCancelled when stopped; a class that fails on its own
    // (its snippets unreadable) is reported and the rest go on. Progress
    // texts start with the class's name: "vessel: Training: pass 3 of 47".
    ConfidenceOutcome run(const ConfidencePrepared& prepared,
                          const LearnProgress& progress = {},
                          const LearnStop& stop = {}, int epochs = kLearnDefaultEpochs);

private:
    ChipSource& source_;
    const FeatureNet& net_;
    int chip_px_;
    std::uint64_t seed_;
    std::map<std::string, std::unique_ptr<ChipLearner>> learners_;
};

// The Suggest Confidence Ratings window's report table: a class a row.
inline constexpr std::array<const char*, 8> kConfidenceReportColumns = {
    "Class", "Rated", "Ratings learned", "Held out", "Exact", "Within 1",
    "Suggested", "Note"};

// The cells' text, as the Python window fills them; columns 1-6 are
// centred, the first and the last left-aligned.
std::vector<std::array<std::string, 8>> confidence_report_rows(
    const ConfidenceOutcome& outcome);

}  // namespace geolabeller::learn
