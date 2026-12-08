#include "learn/confidence_trainer.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

#include "core/python_text.h"

namespace geolabeller::learn {

double ConfidenceClassResult::within_one() const {
    if (!report || report->held_out == 0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    int near = 0;
    for (const auto& [key, n] : report->confusion) {
        // The classes are ratings as text: always whole numbers here.
        const int truth = std::stoi(key.first);
        const int said = std::stoi(key.second);
        if (std::abs(truth - said) <= 1) near += n;
    }
    return static_cast<double>(near) / static_cast<double>(report->held_out);
}

std::string ConfidenceOutcome::summary() const {
    int trained = 0;
    for (const auto& result : results) trained += result.report ? 1 : 0;
    if (trained == 0) return "No class was trained.";
    const size_t n = suggestions.size();
    return "Trained " + std::to_string(trained) + " class" +
           (trained == 1 ? "" : "es") + "; " + std::to_string(n) + " label" +
           (n == 1 ? "" : "s") + " given a suggested rating.";
}

ConfidenceTrainer::ConfidenceTrainer(ChipSource& source, const FeatureNet& net,
                                     int chip_px, std::uint64_t seed)
    : source_(source), net_(net), chip_px_(chip_px), seed_(seed) {}

ChipLearner& ConfidenceTrainer::learner_for(const std::string& class_name) {
    auto& slot = learners_[class_name];
    if (!slot) {
        slot = std::make_unique<ChipLearner>(chip_px_, source_, net_, seed_);
    }
    return *slot;
}

ConfidenceOutcome ConfidenceTrainer::run(const ConfidencePrepared& prepared,
                                         const LearnProgress& progress,
                                         const LearnStop& stop, int epochs) {
    ConfidenceOutcome outcome;
    for (const ClassPlan& plan : prepared.plans) {
        outcome.results.push_back({plan, std::nullopt, {}, 0});
        ConfidenceClassResult& result = outcome.results.back();
        if (!plan.reason().empty()) continue;

        const std::string name = plan.class_name;
        const LearnProgress said =
            [&progress, name](const std::string& text, std::int64_t done,
                              std::int64_t total) {
                if (progress) progress(name + ": " + text, done, total);
            };
        ChipLearner& learner = learner_for(name);

        std::vector<LearnExample> examples;
        if (const auto* rated = prepared.rated_of(name)) {
            for (const RatedView& item : capped_ratings(*rated)) {
                examples.push_back({item.view.image_path, item.view.pixel_x,
                                    item.view.pixel_y,
                                    std::to_string(item.rating),
                                    ExampleOrigin::Label});
            }
        }
        try {
            result.report = learner.train(examples, said, stop, epochs);
        } catch (const LearnRefused& refused) {
            // Too few of its snippets readable.
            result.failed = refused.what();
            continue;
        }

        static const std::vector<ConfidenceView> kNone;
        const auto* waiting = prepared.waiting_of(name);
        const std::vector<ConfidenceView>& views = waiting ? *waiting : kNone;
        for (size_t start = 0; start < views.size();
             start += kConfidenceSuggestBatch) {
            if (stop && stop()) throw LearnCancelled();
            const size_t end =
                std::min(views.size(), start + kConfidenceSuggestBatch);
            std::vector<ChipPlace> places;
            places.reserve(end - start);
            for (size_t i = start; i < end; ++i) {
                places.push_back(
                    {views[i].image_path, views[i].pixel_x, views[i].pixel_y});
            }
            const auto suggested = learner.suggest(places, said, stop);
            for (size_t i = start; i < end; ++i) {
                const auto& suggestion = suggested[i - start];
                if (!suggestion) continue;
                ConfidenceSuggestion made;
                made.rating = std::stoi(suggestion->class_name);
                made.certainty = suggestion->confidence;
                for (const auto& [rating, p] : suggestion->probabilities) {
                    made.probabilities.emplace_back(std::stoi(rating), p);
                }
                outcome.suggestions[views[i].label_id] = std::move(made);
                ++result.suggested;
            }
            // Their pixels are not wanted again this session.
            learner.forget(places);
        }
        // The learner counts only its last batch.
        result.report->suggested = result.suggested;
    }
    return outcome;
}

std::vector<std::array<std::string, 8>> confidence_report_rows(
    const ConfidenceOutcome& outcome) {
    std::vector<std::array<std::string, 8>> rows;
    for (const ConfidenceClassResult& result : outcome.results) {
        const ClassPlan& plan = result.plan;
        const auto& report = result.report;
        std::string note = result.failed;
        if (note.empty()) note = plan.reason();
        if (note.empty()) {
            for (const auto& [rating, n] : plan.left_out()) {
                if (!note.empty()) note += "; ";
                note += "rating " + std::to_string(rating) + ": " +
                        std::to_string(n) + " example" + (n == 1 ? "" : "s") +
                        ", not learned";
            }
        }
        std::string exact = "-";
        std::string near = "-";
        std::string held = "-";
        if (report && report->held_out) {
            exact = python_percent(report->accuracy, 0);
            near = python_percent(result.within_one(), 0);
            held = std::to_string(report->held_out);
        }
        std::string learned = "-";
        if (report) {
            learned.clear();
            for (size_t i = 0; i < report->classes.size(); ++i) {
                if (i) learned += ", ";
                learned += report->classes[i];
            }
        }
        rows.push_back({plan.class_name, std::to_string(plan.rated()),
                        learned, held, exact, near,
                        report ? std::to_string(result.suggested) : "-", note});
    }
    return rows;
}

}  // namespace geolabeller::learn
