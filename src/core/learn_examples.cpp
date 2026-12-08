#include "core/learn_examples.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>

#include "core/chip_source.h"
#include "core/python_random.h"

namespace geolabeller {

std::int64_t python_round_int(double value) {
    // nearbyint rounds by the current mode, which is to nearest with ties
    // to even unless someone changed it; this does not depend on that.
    const double floor = std::floor(value);
    const double diff = value - floor;
    double rounded = floor;
    if (diff > 0.5) {
        rounded = floor + 1.0;
    } else if (diff == 0.5) {
        rounded = std::fmod(floor, 2.0) == 0.0 ? floor : floor + 1.0;
    }
    return static_cast<std::int64_t>(rounded);
}

std::string_view origin_name(ExampleOrigin origin) {
    switch (origin) {
        case ExampleOrigin::Verdict: return "verdict";
        case ExampleOrigin::Memory: return "memory";
        case ExampleOrigin::Label: return "label";
    }
    return "verdict";
}

std::string learn_class_label(std::string_view class_name) {
    return class_name == kIgnore ? std::string("Ignore")
                                 : std::string(class_name);
}

std::vector<LearnExample> gather_learn_examples(const Project& project,
                                                const std::vector<Chip>& chips,
                                                int labels_per_class,
                                                std::uint64_t seed) {
    std::vector<LearnExample> examples;
    std::set<std::tuple<std::string, std::int64_t, std::int64_t, std::string>>
        taken;
    const auto add = [&](const std::string& path, double x, double y,
                         const std::string& class_name,
                         ExampleOrigin origin) {
        if (taken.emplace(path, python_round_int(x), python_round_int(y),
                          class_name)
                .second) {
            examples.push_back({path, x, y, class_name, origin});
        }
    };

    // Labels a new verdict here outdates.
    std::unordered_set<LabelId> outdated;
    for (const Chip& chip : chips) {
        if (!chip.verdict) continue;
        add(chip.image_path, chip.pixel_x, chip.pixel_y, *chip.verdict,
            ExampleOrigin::Verdict);
        if (chip.reviewed_before() && chip.earlier->label_id) {
            outdated.insert(*chip.earlier->label_id);
        }
    }
    std::set<std::string> classes;
    for (const LearnExample& e : examples) classes.insert(e.class_name);
    for (const Chip& chip : chips) {
        // Given a new verdict here (2.8.5), or never reviewed.
        if (chip.verdict || !chip.reviewed_before()) continue;
        const std::string& became = chip.earlier->became;
        classes.insert(became);
        if (became == kIgnore || !chip.earlier->label_id) {
            add(chip.image_path, chip.source_x, chip.source_y, became,
                ExampleOrigin::Memory);
        }
    }
    classes.erase(kIgnore);
    std::set<std::string> predicted;
    for (const Chip& chip : chips) predicted.insert(chip.predicted);

    struct Place {
        std::string path;
        double x;
        double y;
    };
    // By class name: Python's sorted() of the names, which compares code
    // points - as std::string compares UTF-8 bytes.
    std::map<std::string, std::vector<Place>> pool;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            // Still of the old class until the import: with the new
            // verdict at the same spot, two answers (2.8.14).
            if (outdated.contains(label.id)) continue;
            if (classes.contains(label.class_name) ||
                !predicted.contains(label.class_name)) {
                pool[label.class_name].push_back(
                    {image->path, label.pixel_x, label.pixel_y});
            }
        }
    }
    PythonRandom rng(seed);
    const size_t cap = static_cast<size_t>(std::max(0, labels_per_class));
    for (const auto& [class_name, places] : pool) {
        if (places.size() > cap) {
            for (const size_t i : rng.sample(places.size(), cap)) {
                add(places[i].path, places[i].x, places[i].y, class_name,
                    ExampleOrigin::Label);
            }
        } else {
            for (const Place& p : places) {
                add(p.path, p.x, p.y, class_name, ExampleOrigin::Label);
            }
        }
    }
    return examples;
}

std::vector<std::pair<std::string, int>> count_learn_classes(
    const std::vector<LearnExample>& examples) {
    std::vector<std::pair<std::string, int>> counts;
    for (const LearnExample& e : examples) {
        const auto found = std::find_if(
            counts.begin(), counts.end(),
            [&](const auto& entry) { return entry.first == e.class_name; });
        if (found == counts.end()) {
            counts.emplace_back(e.class_name, 1);
        } else {
            ++found->second;
        }
    }
    return counts;
}

std::string learn_readiness(const std::vector<LearnExample>& examples) {
    auto counts = count_learn_classes(examples);
    const auto enough = std::count_if(
        counts.begin(), counts.end(),
        [](const auto& entry) { return entry.second >= kLearnMinPerClass; });
    if (enough >= kLearnMinClasses) return {};
    // most_common(): the most first, ties as they came.
    std::stable_sort(counts.begin(), counts.end(),
                     [](const auto& a, const auto& b) {
                         return a.second > b.second;
                     });
    std::string sofar;
    for (const auto& [class_name, n] : counts) {
        if (!sofar.empty()) sofar += ", ";
        sofar += std::to_string(n) + " " + learn_class_label(class_name);
    }
    return "Not enough to learn from yet: " + std::to_string(kLearnMinClasses) +
           " classes with at least " + std::to_string(kLearnMinPerClass) +
           " chips each are needed, Ignore counting as a class. So far: " +
           (sofar.empty() ? std::string("nothing") : sofar) + ".";
}

}  // namespace geolabeller
