#pragma once

// What came of a training, and what the windows show of it: the report
// (learner.py's Report), a suggestion (learner.py's Suggestion), and the
// Results window's pieces (learn_window.py): the table a class a row, the
// confusion matrix, the curves by pass and the threshold line. No drawing
// here: the window draws what these say, where they say it.

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace geolabeller::learn {

// One pass of training, as the history records it.
struct PassRecord {
    int pass = 0;
    std::int64_t step = 0;
    double loss = 0.0;                  // the pass's mean training loss
    std::optional<double> val_loss;     // on the held-out chips, if any
    std::optional<double> val_acc;
};

struct TrainingReport {
    std::vector<std::string> classes;   // learned, sorted by name
    // Training examples per class, in the classes' order.
    std::vector<std::pair<std::string, int>> counts;
    // Classes with too few to learn, then those whose chips could not be
    // read: (class, its examples), in that order.
    std::vector<std::pair<std::string, int>> left_out;
    int held_out = 0;
    double accuracy = std::numeric_limits<double>::quiet_NaN();
    // (right, total) of the held-out chips of each class, classes' order.
    std::vector<std::pair<int, int>> per_class;
    // (true class, what the model said) -> held-out chips.
    std::map<std::pair<std::string, std::string>, int> confusion;
    int epochs = 0;                     // the pass the model is from
    double seconds = 0.0;
    std::string device = "cpu";
    std::string backbone = "resnet18";
    std::int64_t steps = 0;
    std::vector<PassRecord> history;
    std::int64_t suggested = 0;         // chips given a suggestion after

    int confusion_of(const std::string& truth, const std::string& said) const;
    int trained_on(const std::string& class_name) const;

    // (precision, recall) on the held-out slice, a class a pair in the
    // classes' order; NaN where undefined.
    std::vector<std::pair<double, double>> precision_recall() const;

    // "Trained ResNet18 on 52 chips (18 disc, 17 bar, 17 Ignore) in 12 s
    // on cpu, 14 steps; held-out accuracy 75% on 12 (...)." - word for
    // word as the Python app says it.
    std::string summary() const;
};

struct ClassSuggestion {
    std::string class_name;
    double confidence = 0.0;
    // class -> probability, in the learner's classes' order.
    std::vector<std::pair<std::string, double>> probabilities;

    // "rock 0.91 (Ignore 0.07, shadow 0.02)".
    std::string describe() const;
};

// Suggestions by the key the caller gave each place, in the places' order
// (the Python app's dict).
using KeyedSuggestions = std::vector<std::pair<std::int64_t, ClassSuggestion>>;

// -- the Results window -----------------------------------------------------------

inline constexpr std::array<const char*, 6> kResultsColumns = {
    "Class", "Trained on", "Held out", "Right", "Precision", "Recall"};

// A row a class, the cells' text: name, trained on, held out, right ("-"
// when none held out), precision and recall as "75%" ("-" when
// undefined). The first column is left-aligned, the others centred.
std::vector<std::array<std::string, 6>> results_table(
    const TrainingReport& report);

// Rows: the held-out chips' true class; columns: what the model said.
struct ConfusionTable {
    std::vector<std::string> names;             // the classes as shown
    std::vector<std::vector<int>> counts;       // [true][said]
};
ConfusionTable confusion_table(const TrainingReport& report);

inline constexpr const char* kConfusionTip =
    "Rows: the true class of the held-out chips. Columns: what the model "
    "said.";

// "3,120 of 4,800 suggestions at or above 0.90: rock 1,900, Ignore
// 1,220." - what Accept would take, over every page; "No suggestions yet."
// for none.
std::string threshold_line(const KeyedSuggestions& suggestions,
                           double threshold);

// The curves of loss and held-out accuracy by pass, laid out as the
// Python app's CurveView lays them out in a widget of this size.
struct CurveRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    double right() const { return x + width; }
    double bottom() const { return y + height; }
};
enum class CurveAlign { Left, Right, Centre };
struct CurveText {
    CurveRect rect;
    CurveAlign align = CurveAlign::Left;
    std::string text;
};
struct CurveSeries {
    std::array<std::uint8_t, 3> colour{};       // drawn 2 px wide
    std::vector<std::array<double, 2>> points;  // joined by lines
};
struct CurvePlot {
    std::array<std::uint8_t, 3> background{30, 30, 30};
    std::array<std::uint8_t, 3> grid{70, 70, 70};       // the frame, 1 px
    std::array<std::uint8_t, 3> text_colour{200, 200, 200};
    CurveRect frame;
    // Loss (orange), held-out loss (blue), held-out accuracy (green), each
    // only when it has two points or more.
    std::vector<CurveSeries> series;
    // The scale's top and zero, and the legend - or, with fewer than two
    // passes, the one message in the middle of the widget.
    std::vector<CurveText> texts;
};
// The widget is never shorter than this (CurveView's minimum height): a
// window lays the curves out at its own size, this tall at least.
inline constexpr double kCurveMinHeight = 140.0;
CurvePlot curve_plot(const std::vector<PassRecord>& history, double width,
                     double height);

}  // namespace geolabeller::learn
