#pragma once

// Model Review's training window: the Python app's LearnWindow
// (app/model_review/learn_window.py), a window of its own on the desktop.
// While the work runs, what is happening - the phase, a progress bar, the
// time gone and Stop; when it is done, the report: a table per class
// (trained on, held out, right, precision, recall), the confusion matrix,
// the loss and held-out accuracy by pass, and how many chips a suggestion
// at or above the Accept threshold would take, per class, so the
// threshold can be chosen with the numbers in view.
//
// The review window owns it, feeds it, and keeps it for Results...

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "learn/learn_report.h"

namespace geolabeller::app {

class LearnResultsWindow {
public:
    static constexpr const char* kTitle = "Model Review - training";

    // Stop, pressed (the window has said "Stopping..." already).
    std::function<void()> on_stop;

    // Shown and brought forward.
    void show();
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    // Once a frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();

    // -- while it runs -----------------------------------------------------------------
    void start(const std::string& title);
    void progress(const std::string& text, std::int64_t done, std::int64_t total);
    void stopping();

    // -- what came of it -----------------------------------------------------------------
    // The work ended: the report (null for a save), the suggestions there
    // are now, and the Accept threshold; ``text`` in place of "Done.".
    void finished(const learn::TrainingReport* report,
                  const learn::KeyedSuggestions& suggestions, double threshold,
                  const std::string& text = {});
    void failed(const std::string& text);
    void set_report(const learn::TrainingReport& report);
    void set_suggestions(const learn::KeyedSuggestions& suggestions, double threshold);
    // The Accept box changed.
    void set_threshold(double threshold);

    // What it says, for pictures and tests.
    const std::string& phase() const { return phase_; }
    const std::string& threshold_text() const { return threshold_text_; }

private:
    void done_running();
    void tick();
    void curves(float height);

    bool open_ = false;
    bool raise_ = false;
    std::string phase_ = "No training yet.";
    std::optional<std::chrono::steady_clock::time_point> started_;
    std::string elapsed_;
    bool stop_enabled_ = false;
    // The bar: busy (no count yet), else done of total.
    bool busy_ = false;
    std::int64_t done_ = 0;
    std::int64_t total_ = 1;

    std::string summary_;
    std::vector<std::array<std::string, 6>> rows_;
    learn::ConfusionTable confusion_;
    std::vector<learn::PassRecord> history_;
    learn::KeyedSuggestions suggestions_;
    double threshold_ = 0.9;
    std::string threshold_text_ = learn::threshold_line({}, 0.9);
};

}  // namespace geolabeller::app
