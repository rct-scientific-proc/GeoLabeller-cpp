#pragma once

// The learner: trains a head on ResNet18's features of the chips given a
// class, then suggests a class for others. The C++ counterpart of the
// Learner in the Python app's app/model_review/learner.py, with ResNet18
// as its only backbone (the small net is not ported).
//
// How a training goes, as in the Python app:
//   1. the classes with at least kLearnMinPerClass examples, sorted by
//      name; the rest left out (choose_classes);
//   2. their chips read (from this learner's own memory, the store, or
//      the imagery); a class whose chips could not be read is left out
//      too, not learned around (choose_kept);
//   3. from kLearnHoldOutFrom chips on, a fifth of each class is held out,
//      drawn by numpy's default_rng(seed) - the same chips as the Python
//      app holds out;
//   4. the 512 features of eight views of each training chip (four turns,
//      with and without a mirror) and of each held-out chip as it is;
//   5. the head trained by steps of kLearnBatch (fit_head): enough passes
//      for kLearnMinSteps, the held-out loss reported each pass, and from
//      kLearnSelectFrom held out the best pass kept and patience applied;
//   6. the report, from the held-out chips.
//
// Not bit for bit: the head's first weights, the order of each pass and
// the dropout come from this program's own generator (numpy's PCG64 with
// the learner's seed), where the Python app uses PyTorch's. A training is
// compared with the Python app's by what it gets right.
//
// Every call may take seconds to minutes: run it on a worker (LearnTask).
// Progress is (text, done, total); a stop is heard between batches of
// features and between steps, and ends the call with LearnCancelled.

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "core/chip_source.h"
#include "core/learn_examples.h"
#include "core/python_random.h"
#include "learn/backbone.h"
#include "learn/head.h"
#include "learn/learn_report.h"

namespace geolabeller::learn {

// The ``view``-th of the eight views of a chip (0..7): ``view / 2``
// quarter turns as torch.rot90 turns the rows and columns, then mirrored
// left to right when ``view`` is odd. kChipBytes in and out.
void chip_view(const std::uint8_t* chip, int view, std::uint8_t* out);

// What a training is made of. Indices of examples are into the list given
// to choose_classes; positions are into ``kept``.
struct TrainingChoice {
    std::vector<std::pair<std::string, int>> counts;    // every class
    std::vector<std::string> classes;                   // learned, sorted
    std::vector<std::pair<std::string, int>> left_out;
    std::vector<size_t> used;       // examples of the classes first chosen
    std::vector<size_t> kept;       // read, and of a class still learned
    std::vector<int> labels;        // the class (index) of each kept
    std::vector<size_t> train;      // positions in kept, the order trained
    std::vector<size_t> held_out;   // positions in kept
    std::vector<float> class_weights;
};

// The classes that can be learned and the examples used. Throws
// LearnRefused with learn_readiness's text when fewer than two classes have
// enough examples.
TrainingChoice choose_classes(const std::vector<LearnExample>& examples);

// Given which used examples could be read (``readable``, one per entry of
// choice.used): classes left out for want of readable chips, the examples
// kept, the hold-out split by default_rng(seed) and the class weights.
// Throws LearnRefused ("Not enough chips could be read to learn from: ...")
// when fewer than two classes are left.
void choose_kept(TrainingChoice& choice,
                 const std::vector<LearnExample>& examples,
                 const std::vector<bool>& readable, std::uint64_t seed);

// The report of a training, from the held-out chips' predicted classes
// (one per choice.held_out, as class indices).
TrainingReport report_from(const TrainingChoice& choice,
                           const std::vector<int>& predicted, int best_epoch,
                           std::int64_t steps, std::vector<PassRecord> history,
                           double seconds);

// The held-out chips' loss and accuracy after a pass.
struct HeldOutScore {
    double loss = 0.0;
    double accuracy = 0.0;
};
using HeldOutScorer =
    std::function<HeldOutScore(const LinearHead& head, int pass)>;

struct HeadTrainingData {
    std::vector<float> items;           // rows of kFeatureCount (or inputs)
    std::vector<int> labels;            // one a row
    std::vector<float> held_out;        // rows, or none
    std::vector<int> held_out_labels;
    std::vector<float> class_weights;
};

struct FitOutcome {
    int best_epoch = 0;     // the pass the head is from
    int ran = 0;            // passes run
    std::int64_t steps = 0;
};

// The step loop (_fit): by steps, the held-out slice reporting each pass,
// and choosing the head only when it is big enough. ``scorer`` scores the
// held-out slice (by default the weighted loss and the accuracy of the
// head as it is); the tests script it.
FitOutcome fit_head(LinearHead& head, const HeadTrainingData& data,
                    int epochs, NumpyGenerator& rng,
                    const LearnProgress& progress, const LearnStop& stop,
                    std::vector<PassRecord>& history,
                    const HeldOutScorer& scorer = {});

class ChipLearner {
public:
    // ``chip_size``: the square read around each centre. The source and
    // the network must outlive the learner.
    ChipLearner(int chip_size, ChipSource& source, const FeatureNet& net,
                std::uint64_t seed = 0);

    int chip_size() const { return chip_size_; }
    bool trained() const { return head_.has_value(); }
    const std::vector<std::string>& classes() const { return classes_; }
    const std::optional<TrainingReport>& report() const { return report_; }
    const LinearHead* head() const { return head_ ? &*head_ : nullptr; }
    // A head trained elsewhere (the tests give one).
    void set_head(LinearHead head, std::vector<std::string> classes);

    // Pixels for the places, nullopt where unreadable: from this learner's
    // memory, else the source (which saves them); an unreadable chip is
    // asked for again next time.
    std::vector<std::optional<ChipBytes>> read(
        const std::vector<ChipPlace>& places, const LearnProgress& progress,
        const LearnStop& stop);
    // Let go of these places' pixels (the store still has them).
    void forget(const std::vector<ChipPlace>& places);
    void forget_all() { pixels_.clear(); }
    size_t pixels_held() const { return pixels_.size(); }

    // Train on the examples; the report says what came of it. Throws
    // LearnRefused when there is too little to learn from, LearnCancelled
    // when stopped (nothing learned: a trained learner keeps its old head).
    TrainingReport train(const std::vector<LearnExample>& examples,
                         const LearnProgress& progress = {},
                         const LearnStop& stop = {},
                         int epochs = kLearnDefaultEpochs);

    // A suggestion per place, nullopt where the chip could not be read.
    // Throws std::logic_error("Train first.") before a training.
    std::vector<std::optional<ClassSuggestion>> suggest(
        const std::vector<ChipPlace>& places,
        const LearnProgress& progress = {}, const LearnStop& stop = {});

private:
    using Key = std::tuple<std::string, std::int64_t, std::int64_t>;
    static Key key_of(const ChipPlace& place);
    // read(), the pixels left where they are held: null where unreadable.
    // Good until the places are forgotten.
    std::vector<const ChipBytes*> chips_for(
        const std::vector<ChipPlace>& places, const LearnProgress& progress,
        const LearnStop& stop);
    // The features of the chips seen in ``view``: kFeatureCount numbers a
    // chip, in batches of kFeatureBatch with ``what`` said between them.
    std::vector<float> features(const std::vector<const ChipBytes*>& chips,
                                int view, const LearnProgress& progress,
                                const LearnStop& stop,
                                const std::string& what) const;

    int chip_size_;
    ChipSource& source_;
    const FeatureNet& net_;
    std::uint64_t seed_;
    std::map<Key, ChipBytes> pixels_;
    std::optional<LinearHead> head_;
    std::vector<std::string> classes_;
    std::optional<TrainingReport> report_;
};

}  // namespace geolabeller::learn
