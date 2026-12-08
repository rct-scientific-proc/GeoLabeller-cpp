#include "learn/learn_task.h"

namespace geolabeller::learn {

namespace {

KeyedSuggestions suggest_for(ChipLearner& learner,
                             const std::vector<KeyedPlace>& places,
                             const LearnProgress& progress,
                             const LearnStop& stop) {
    std::vector<ChipPlace> only;
    only.reserve(places.size());
    for (const KeyedPlace& p : places) only.push_back(p.place);
    auto suggestions = learner.suggest(only, progress, stop);
    KeyedSuggestions out;
    for (size_t i = 0; i < places.size() && i < suggestions.size(); ++i) {
        if (suggestions[i]) {
            out.emplace_back(places[i].key, std::move(*suggestions[i]));
        }
    }
    return out;
}

}  // namespace

LearnTask<TrainOutcome>::Job train_job(ChipLearner& learner,
                                       std::vector<LearnExample> examples,
                                       std::vector<KeyedPlace> places) {
    return [&learner, examples = std::move(examples),
            places = std::move(places)](const LearnProgress& progress,
                                        const LearnStop& stop) {
        learner.train(examples, progress, stop);
        TrainOutcome outcome;
        outcome.suggestions = suggest_for(learner, places, progress, stop);
        // The report as suggesting left it (how many were suggested for).
        outcome.report = *learner.report();
        return outcome;
    };
}

LearnTask<KeyedSuggestions>::Job suggest_job(ChipLearner& learner,
                                             std::vector<KeyedPlace> places) {
    return [&learner, places = std::move(places)](
               const LearnProgress& progress, const LearnStop& stop) {
        return suggest_for(learner, places, progress, stop);
    };
}

LearnTask<std::int64_t>::Job save_job(ChipSource& store,
                                      std::vector<ChipPlace> places,
                                      int chip_size) {
    return [&store, places = std::move(places), chip_size](
               const LearnProgress& progress, const LearnStop& stop) {
        const auto chips = store.fetch(places, chip_size, progress, stop);
        std::int64_t read = 0;
        for (const auto& chip : chips) read += chip.has_value() ? 1 : 0;
        return read;
    };
}

}  // namespace geolabeller::learn
