#include "core/confidence_rules.h"

#include <algorithm>
#include <set>

#include "core/chip_source.h"
#include "core/python_text.h"

namespace geolabeller {

namespace {

bool wanted(const Label& label) { return label.review != kReviewRejected; }

int rating_of(const Label& label) {
    return label.confidence >= kConfidenceLowest &&
                   label.confidence <= kConfidenceHighest
               ? label.confidence
               : 0;
}

ConfidenceView view_of(const ImageEntry& image, const Label& label) {
    return {label.id, image.path, label.pixel_x, label.pixel_y,
            label.class_name};
}

template <class T>
std::vector<T>& entry_for(std::vector<std::pair<std::string, std::vector<T>>>& by_class,
                          const std::string& name) {
    for (auto& [key, list] : by_class) {
        if (key == name) return list;
    }
    by_class.emplace_back(name, std::vector<T>{});
    return by_class.back().second;
}

template <class T>
const std::vector<T>* find_entry(
    const std::vector<std::pair<std::string, std::vector<T>>>& by_class,
    const std::string& name) {
    for (const auto& [key, list] : by_class) {
        if (key == name) return &list;
    }
    return nullptr;
}

}  // namespace

RatedByClass confidence_examples(const Project& project,
                                 const ConfidenceCorrections& corrections) {
    RatedByClass found;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            if (!wanted(label)) continue;
            int rating = 0;
            const auto corrected = corrections.find(label.id);
            if (corrected != corrections.end()) {
                rating = corrected->second;
            } else {
                rating = rating_of(label);
                if (rating == 0 || (label.attribution.is_object() &&
                                    label.attribution.contains(kSuggestedKey))) {
                    continue;
                }
            }
            entry_for(found, label.class_name)
                .push_back({view_of(*image, label), rating});
        }
    }
    return found;
}

WaitingByClass confidence_unrated(const Project& project,
                                  const ConfidenceCorrections& corrections) {
    WaitingByClass found;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            if (wanted(label) && !corrections.contains(label.id) &&
                rating_of(label) == 0) {
                entry_for(found, label.class_name)
                    .push_back(view_of(*image, label));
            }
        }
    }
    return found;
}

int ClassPlan::rated() const {
    int total = 0;
    for (const auto& [_rating, n] : counts) total += n;
    return total;
}

std::vector<int> ClassPlan::learnable() const {
    std::vector<int> out;
    for (const auto& [rating, n] : counts) {
        if (n >= kConfidenceMinPerRating) out.push_back(rating);
    }
    return out;
}

std::vector<std::pair<int, int>> ClassPlan::left_out() const {
    std::vector<std::pair<int, int>> out;
    for (const auto& [rating, n] : counts) {
        if (n < kConfidenceMinPerRating) out.emplace_back(rating, n);
    }
    return out;
}

std::string ClassPlan::reason() const {
    const int n = rated();
    if (n < kConfidenceMinRated) {
        return std::to_string(n) + " rated label" + (n == 1 ? "" : "s") +
               "; " + std::to_string(kConfidenceMinRated) + " needed";
    }
    if (static_cast<int>(learnable().size()) < kConfidenceMinRatings) {
        std::string have;
        for (const auto& [rating, count] : counts) {
            if (!have.empty()) have += ", ";
            have += std::to_string(count) + " rated " + std::to_string(rating);
        }
        return "needs " + std::to_string(kConfidenceMinRatings) +
               " ratings with " + std::to_string(kConfidenceMinPerRating) +
               " examples each (" + have + ")";
    }
    return {};
}

std::vector<ClassPlan> confidence_plans(const RatedByClass& rated,
                                        const WaitingByClass& waiting) {
    std::set<std::string> names;
    for (const auto& [name, _list] : rated) names.insert(name);
    for (const auto& [name, _list] : waiting) names.insert(name);
    std::vector<ClassPlan> plans;
    for (const std::string& name : names) {
        ClassPlan plan;
        plan.class_name = name;
        if (const auto* list = find_entry(rated, name)) {
            for (const RatedView& r : *list) ++plan.counts[r.rating];
        }
        if (const auto* list = find_entry(waiting, name)) {
            plan.unrated = static_cast<int>(list->size());
        }
        plans.push_back(std::move(plan));
    }
    return plans;
}

std::string confidence_readiness(const std::vector<ClassPlan>& plans) {
    for (const ClassPlan& plan : plans) {
        if (plan.reason().empty()) return {};
    }
    if (plans.empty()) return "There are no labels to learn from.";
    std::string each;
    for (const ClassPlan& plan : plans) {
        if (!each.empty()) each += "; ";
        each += plan.class_name + ": " + plan.reason();
    }
    return "No class can be learned yet - a class needs " +
           std::to_string(kConfidenceMinRated) + " rated labels, and " +
           std::to_string(kConfidenceMinRatings) + " ratings with " +
           std::to_string(kConfidenceMinPerRating) + " examples each. " +
           each + ".";
}

std::vector<RatedView> capped_ratings(const std::vector<RatedView>& rated,
                                      int per_rating) {
    std::map<int, std::vector<const RatedView*>> by_rating;
    for (const RatedView& item : rated) by_rating[item.rating].push_back(&item);
    std::vector<RatedView> kept;
    const size_t limit = static_cast<size_t>(std::max(0, per_rating));
    for (const auto& [_rating, items] : by_rating) {
        if (items.size() > limit) {
            const double step = static_cast<double>(items.size()) /
                                static_cast<double>(limit);
            for (size_t i = 0; i < limit; ++i) {
                kept.push_back(*items[static_cast<size_t>(
                    static_cast<double>(i) * step)]);
            }
        } else {
            for (const RatedView* item : items) kept.push_back(*item);
        }
    }
    return kept;
}

std::vector<ConfidenceView> ConfidencePrepared::views() const {
    std::vector<ConfidenceView> out;
    for (const auto& [_name, list] : waiting) {
        out.insert(out.end(), list.begin(), list.end());
    }
    return out;
}

int ConfidencePrepared::n_examples() const {
    int total = 0;
    for (const ClassPlan& plan : plans) {
        if (plan.reason().empty()) total += plan.rated();
    }
    return total;
}

const std::vector<RatedView>* ConfidencePrepared::rated_of(
    const std::string& name) const {
    return find_entry(rated, name);
}

const std::vector<ConfidenceView>* ConfidencePrepared::waiting_of(
    const std::string& name) const {
    return find_entry(waiting, name);
}

ConfidencePrepared prepare_confidence(const Project& project,
                                      const ConfidenceCorrections& corrections) {
    ConfidencePrepared prepared;
    prepared.rated = confidence_examples(project, corrections);
    prepared.waiting = confidence_unrated(project, corrections);
    prepared.plans = confidence_plans(prepared.rated, prepared.waiting);
    const std::string why = confidence_readiness(prepared.plans);
    if (!why.empty()) throw LearnRefused(why);
    return prepared;
}

bool confidence_still_open(const Project& project,
                           const ConfidenceView& view) {
    const ImageEntry* image = project.image_of_label(view.label_id);
    if (image == nullptr) return false;
    const Label* label = image->find(view.label_id);
    return label != nullptr && label->class_name == view.class_name &&
           rating_of(*label) == 0 && label->review != kReviewRejected &&
           python_round_int(label->pixel_x) == python_round_int(view.pixel_x) &&
           python_round_int(label->pixel_y) == python_round_int(view.pixel_y);
}

bool valid_rating(const Json& value) {
    if (!value.is_number_integer() && !value.is_number_unsigned()) {
        return false;
    }
    const auto rating = value.get<std::int64_t>();
    return rating >= kConfidenceLowest && rating <= kConfidenceHighest;
}

std::string ConfidenceSuggestion::describe() const {
    std::vector<std::pair<int, double>> rest;
    for (const auto& entry : probabilities) {
        if (entry.first != rating) rest.push_back(entry);
    }
    std::stable_sort(rest.begin(), rest.end(),
                     [](const auto& a, const auto& b) {
                         return a.second > b.second;
                     });
    std::string text = std::to_string(rating) + " of " +
                       std::to_string(kConfidenceHighest) + ", " +
                       python_fixed(certainty, 2) + " sure";
    if (!rest.empty()) {
        text += " (";
        for (size_t i = 0; i < rest.size(); ++i) {
            if (i) text += ", ";
            text += std::to_string(rest[i].first) + ": " +
                    python_fixed(rest[i].second, 2);
        }
        text += ")";
    }
    return text;
}

}  // namespace geolabeller
