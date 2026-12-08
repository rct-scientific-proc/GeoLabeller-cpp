#include "learn/learn_report.h"

#include <algorithm>

#include "core/learn_examples.h"
#include "core/python_text.h"

namespace geolabeller::learn {

int TrainingReport::confusion_of(const std::string& truth,
                                 const std::string& said) const {
    const auto found = confusion.find({truth, said});
    return found == confusion.end() ? 0 : found->second;
}

int TrainingReport::trained_on(const std::string& class_name) const {
    for (const auto& [name, n] : counts) {
        if (name == class_name) return n;
    }
    return 0;
}

std::vector<std::pair<double, double>> TrainingReport::precision_recall()
    const {
    std::vector<std::pair<double, double>> out;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (const std::string& c : classes) {
        int true_c = 0;
        int said_c = 0;
        for (const auto& [key, n] : confusion) {
            if (key.first == c) true_c += n;
            if (key.second == c) said_c += n;
        }
        const int right = confusion_of(c, c);
        out.emplace_back(said_c ? static_cast<double>(right) / said_c : nan,
                         true_c ? static_cast<double>(right) / true_c : nan);
    }
    return out;
}

std::string TrainingReport::summary() const {
    // The most trained-on first, ties in the classes' order.
    auto sorted = counts;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const auto& a, const auto& b) {
                         return a.second > b.second;
                     });
    std::string trained;
    int total = 0;
    for (const auto& [c, n] : sorted) {
        if (!trained.empty()) trained += ", ";
        trained += std::to_string(n) + " " + learn_class_label(c);
        total += n;
    }
    // BACKBONES' name for ResNet18 is "ResNet18, pretrained"; the summary
    // takes what comes before the comma.
    const std::string which = backbone == "resnet18" ? "ResNet18" : backbone;
    std::string text = "Trained " + which + " on " + std::to_string(total) +
                       " chips (" + trained + ") in " +
                       python_fixed(seconds, 0) + " s on " + device + ", " +
                       std::to_string(steps) + " steps";
    if (held_out) {
        std::string each;
        for (size_t i = 0; i < classes.size() && i < per_class.size(); ++i) {
            const auto [right, t] = per_class[i];
            if (!t) continue;
            if (!each.empty()) each += ", ";
            each += learn_class_label(classes[i]) + " " +
                    std::to_string(right) + "/" + std::to_string(t);
        }
        text += "; held-out accuracy " + python_percent(accuracy, 0) +
                " on " + std::to_string(held_out) + " (" + each + ")";
    } else {
        text += "; nothing held out (fewer than " +
                std::to_string(kLearnHoldOutFrom) + " chips)";
    }
    if (!left_out.empty()) {
        text += "; too few to learn: ";
        bool first = true;
        for (const auto& [c, n] : left_out) {
            if (!first) text += ", ";
            first = false;
            text += std::to_string(n) + " " + learn_class_label(c);
        }
    }
    if (suggested) {
        text += "; " + std::to_string(suggested) + " chips given a suggestion";
    }
    return text + ".";
}

std::string ClassSuggestion::describe() const {
    std::string text =
        learn_class_label(class_name) + " " + python_fixed(confidence, 2);
    std::vector<std::pair<std::string, double>> rest;
    for (const auto& entry : probabilities) {
        if (entry.first != class_name) rest.push_back(entry);
    }
    std::stable_sort(rest.begin(), rest.end(),
                     [](const auto& a, const auto& b) {
                         return a.second > b.second;
                     });
    if (!rest.empty()) {
        text += " (";
        for (size_t i = 0; i < rest.size(); ++i) {
            if (i) text += ", ";
            text += learn_class_label(rest[i].first) + " " +
                    python_fixed(rest[i].second, 2);
        }
        text += ")";
    }
    return text;
}

std::vector<std::array<std::string, 6>> results_table(
    const TrainingReport& report) {
    std::vector<std::array<std::string, 6>> rows;
    const auto pr = report.precision_recall();
    for (size_t i = 0; i < report.classes.size(); ++i) {
        const std::string& c = report.classes[i];
        const auto [right, total] =
            i < report.per_class.size() ? report.per_class[i]
                                        : std::pair<int, int>{0, 0};
        const double precision = pr[i].first;
        const double recall = pr[i].second;
        rows.push_back({learn_class_label(c),
                        std::to_string(report.trained_on(c)),
                        std::to_string(total),
                        total ? std::to_string(right) : std::string("-"),
                        std::isnan(precision) ? std::string("-")
                                              : python_percent(precision, 0),
                        std::isnan(recall) ? std::string("-")
                                           : python_percent(recall, 0)});
    }
    return rows;
}

ConfusionTable confusion_table(const TrainingReport& report) {
    ConfusionTable table;
    for (const std::string& c : report.classes) {
        table.names.push_back(learn_class_label(c));
    }
    for (const std::string& truth : report.classes) {
        std::vector<int> row;
        for (const std::string& said : report.classes) {
            row.push_back(report.confusion_of(truth, said));
        }
        table.counts.push_back(std::move(row));
    }
    return table;
}

std::string threshold_line(const KeyedSuggestions& suggestions,
                           double threshold) {
    if (suggestions.empty()) return "No suggestions yet.";
    // A Counter: classes as they first come, then most_common().
    std::vector<std::pair<std::string, std::int64_t>> taken;
    std::int64_t n = 0;
    for (const auto& [_key, s] : suggestions) {
        if (!(s.confidence >= threshold)) continue;
        ++n;
        const auto found = std::find_if(
            taken.begin(), taken.end(),
            [&](const auto& entry) { return entry.first == s.class_name; });
        if (found == taken.end()) {
            taken.emplace_back(s.class_name, 1);
        } else {
            ++found->second;
        }
    }
    std::stable_sort(taken.begin(), taken.end(),
                     [](const auto& a, const auto& b) {
                         return a.second > b.second;
                     });
    std::string text = python_grouped(n) + " of " +
                       python_grouped(static_cast<std::int64_t>(
                           suggestions.size())) +
                       " suggestions at or above " +
                       python_fixed(threshold, 2);
    if (!taken.empty()) {
        text += ": ";
        for (size_t i = 0; i < taken.size(); ++i) {
            if (i) text += ", ";
            text += learn_class_label(taken[i].first) + " " +
                    python_grouped(taken[i].second);
        }
    }
    return text + ".";
}

CurvePlot curve_plot(const std::vector<PassRecord>& history, double width,
                     double height) {
    CurvePlot plot;
    constexpr double margin = 28.0;
    plot.frame = {margin, 8.0, std::max(10.0, width - margin - 8.0),
                  std::max(10.0, height - 8.0 - 18.0)};
    const CurveRect& frame = plot.frame;
    const std::vector<PassRecord>& rows = history;
    if (rows.size() < 2) {
        plot.texts.push_back({{0.0, 0.0, width, height},
                              CurveAlign::Centre,
                              rows.empty() ? "No training yet" : "One pass"});
        return plot;
    }
    double top = rows.front().loss;
    for (const PassRecord& r : rows) {
        top = std::max(top, r.loss);
        if (r.val_loss) top = std::max(top, *r.val_loss);
    }
    if (top == 0.0) top = 1.0;              // max(losses) or 1.0
    const double n = static_cast<double>(rows.size());
    const auto point = [&](size_t i, double value, double scale) {
        const double x = frame.x + frame.width * static_cast<double>(i) /
                                       (n - 1.0);
        const double y = frame.bottom() -
                         frame.height * std::min(1.0, value / scale);
        return std::array<double, 2>{x, y};
    };
    const auto add_series = [&](std::array<std::uint8_t, 3> colour,
                                auto value_of, double scale) {
        CurveSeries series{colour, {}};
        for (size_t i = 0; i < rows.size(); ++i) {
            const std::optional<double> value = value_of(rows[i]);
            if (value) series.points.push_back(point(i, *value, scale));
        }
        if (series.points.size() >= 2) plot.series.push_back(std::move(series));
    };
    add_series({230, 120, 60},
               [](const PassRecord& r) { return std::optional<double>(r.loss); },
               top);
    add_series({60, 140, 230},
               [](const PassRecord& r) { return r.val_loss; }, top);
    add_series({90, 200, 110},
               [](const PassRecord& r) { return r.val_acc; }, 1.0);
    plot.texts.push_back({{0.0, frame.y - 6.0, margin - 4.0, 14.0},
                          CurveAlign::Right, python_fixed(top, 2)});
    plot.texts.push_back({{0.0, frame.bottom() - 8.0, margin - 4.0, 14.0},
                          CurveAlign::Right, "0"});
    plot.texts.push_back(
        {{frame.x, frame.bottom() + 2.0, frame.width, 16.0},
         CurveAlign::Left,
         "passes 1-" + std::to_string(rows.back().pass) +
             ": loss (orange), held-out loss (blue), held-out accuracy "
             "(green, 0-1)"});
    return plot;
}

}  // namespace geolabeller::learn
