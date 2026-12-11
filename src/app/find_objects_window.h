#pragma once

// Labels > Find Objects...: the Python app's FindObjectsWindow (app/
// detection/window.py), a window of its own on the desktop.
//
// Three steps, each a row of drop-downs (2026-12-11, Ryan: "more towards a
// modern drop down menu based UI"); a drop-down shows what it is set to and
// opens the boxes that set it. What to look for: Square (the square of
// ground it looks at and the snippet size it is resampled to), Classes
// (those it learns: kMinLabels labels each, any left out) and Second look
// (off, or its views). Train the detector: the card - what it was trained
// on and how it scored, By class opening each class's figures - Train,
// Weights (Load / Save Weights...), Training set (the file: Choose..., Use
// the Default, Update Now) and Options (the split, the hard negatives a
// label, batch, epochs and mining rounds), with a line under them saying
// the file and the options in use, or what is wrong with the file. Find
// objects: the threshold; Group, the group of the Layers tree to look in,
// chosen from a list of the tree's groups (2026-12-11, Ryan: "a drop down
// that shows the tree level groups and the user selects one there"; it
// opens at the group the Layers panel has selected, which is what a run
// looked in until then); and Find Objects, the run over that group's
// images nobody has labelled, whose proposals go into
// <project>.detections.json beside the project and open in Model Review.
// Nothing goes into the project until a person accepts it there.
//
// What the boxes hold and the words said are view::findobjects; the work
// (view/detection_session's jobs) runs on a thread of its own with
// progress and Stop. The detector kept beside the project is read when the
// window opens; another project closes the window.

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "app/learning.h"
#include "core/detector_model.h"
#include "core/settings.h"
#include "learn/learn_task.h"
#include "view/detection_session.h"
#include "view/find_objects.h"
#include "view/session.h"

struct GLFWwindow;

namespace geolabeller::app {

class FindObjectsWindow {
public:
    static constexpr const char* kTitle = "Find Objects";

    FindObjectsWindow(view::Session& session, Settings& settings, Learning& learning,
                      GLFWwindow* window, bool for_picture);
    ~FindObjectsWindow();
    FindObjectsWindow(const FindObjectsWindow&) = delete;
    FindObjectsWindow& operator=(const FindObjectsWindow&) = delete;

    // A run's proposals file, to open in Model Review.
    std::function<void(const std::string&)> on_open_review;

    // Shown and brought forward.
    void open();
    bool is_open() const { return open_; }
    // Once a frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();
    bool focused() const { return open_ && focused_; }
    // Work is running.
    bool loading() const { return task_ != nullptr; }
    // The program is going: settings kept, the work stopped.
    void closing();

    // A picture's steps, "find:<what>": "open", "close", "train",
    // "update", "group:<its path in the tree>" (the group to look in,
    // chosen), "run" (in the chosen group), "review", "stop",
    // "drop:<name>" (a drop-down opened: square, classes, look, weights,
    // set, options, by_class or group; none closes the one open),
    // "metres:<m>", "pixels:<px>", "class:<name>=on|off",
    // "second_look:on|off", "views:<n>", "split:<train>,<validate>",
    // "ratio:<n>", "batch:<n>", "epochs:<n>", "mining:<n>",
    // "threshold:<value>", "set:<path>" (Choose...), "default_set",
    // "save_weights:<path>", "load_weights:<path>", "height:<px>" (the
    // window made that tall, as by dragging its edge).
    bool run_command(const std::string& command);

private:
    struct Loaded {                 // a detector read from a file
        detection::DetectorModel model;
        std::string path;
    };
    using Outcome = std::variant<detection::TrainResult, detection::UpdateResult,
                                 detection::ScanResult, Loaded>;

    Settings& store() { return for_picture_ ? memory_ : settings_; }
    const Settings& store() const { return for_picture_ ? memory_ : settings_; }
    std::string project_path() const;
    detection::Notes notes() const;
    detection::Settings settings() const;
    void save_settings();
    void close_now();
    void follow();
    void refresh();
    void refill_classes();
    void show_set();
    void show_model();
    bool can_learn() const;

    // -- the work ---------------------------------------------------------------------
    bool start(view::findobjects::Job job, learn::LearnTask<Outcome>::Job work);
    void poll_work();
    void stop_work();
    void load_model(const std::string& path, view::findobjects::Job job);
    void train();
    void update_training_set();
    void run_group();
    void open_in_review();
    void choose_training_set(const std::string& picked);
    void default_training_set();
    void save_weights(const std::string& picked);
    void took_train(detection::TrainResult& result);
    void took_update(detection::UpdateResult& result);
    void took_scan(detection::ScanResult& result);
    void took_load(Loaded& loaded);

    // -- drawing ------------------------------------------------------------------------
    // Three steps, top to bottom: what to look for, the detector and its
    // training, and the run; then the work's progress and what it said.
    // A drop-down, by its name in a picture's "drop:<name>": ``preview``
    // in a box with an arrow - drawn as a button where it holds things to
    // do (``menu``) - which opens what it holds under it. True while it
    // is open: draw what it holds, then end_drop().
    bool begin_drop(const char* name, const std::string& preview, const char* tip, bool menu);
    void end_drop();
    void draw_target();
    void draw_training();
    void draw_card();
    void draw_options();
    void draw_finding();
    // What the Group drop-down opens: the tree's groups, one to choose.
    void draw_groups();
    // The tree changed: the chosen group as it is now, or none if it went.
    void check_group();
    void draw_bottom();
    // The window's height after a frame that measured ``need``, the height
    // with all of the steps in view, at ``height``.
    void fit_height(float height, float need);
    // A box's value changed: held to its range; the hint and the training
    // set's line again if it was the square; the detector's card again.
    void fields_changed(bool square);

    view::Session& session_;
    Settings& settings_;
    Settings memory_;               // a picture's settings: nobody's
    Learning& learning_;
    GLFWwindow* window_;
    bool for_picture_ = false;

    bool open_ = false;
    bool raise_ = false;
    bool focused_ = false;
    // The steps scroll in a pane of their own when the window is shorter
    // than they are; the work's bar, what it said and Close stay at its
    // foot (asked for 2026-12-10: on a small screen the window ran off its
    // foot). For a few frames after it opens
    // it is fitted to what it holds (while that settles), no taller than
    // the screen; while all the steps are in view it grows with them, but
    // a window the user made shorter than them is left so. Sizes asked for
    // are set the next frame.
    int fit_frames_ = 0;
    bool in_view_ = true;
    bool sized_ = false;            // its size was set this frame
    float height_seen_ = 0.0f;      // its height the frame before
    float width_seen_ = 0.0f;
    float user_height_ = 0.0f;      // a picture's find:height
    float chrome_ = 0.0f;           // its title bar and padding
    float foot_height_ = 0.0f;      // the foot under the steps
    float want_width_ = 0.0f;
    float want_height_ = 0.0f;
    // Placed in the middle of the main window the first time it is sized;
    // fitted past the foot of the room, it is lifted (once, where a fit
    // put it there) so that all of it shows.
    bool placed_ = false;
    bool lift_ = false;
    float lift_x_ = 0.0f;
    float lift_y_ = 0.0f;
    // The widest of the steps' rows, measured as they are drawn: the
    // window is kept that wide.
    float least_row_ = 0.0f;
    // The drop-down a picture's step asked for ("none": closed); the one
    // open this frame, and the frame before.
    std::string drop_ask_;
    std::string drop_now_;
    std::string drop_was_;
    std::uint64_t seen_serial_ = 0;
    std::uint64_t seen_epoch_ = 0;
    // The group to look in (none: to be chosen), and the tree it was
    // last checked against.
    std::optional<view::Tree::GroupRow> group_;
    std::uint64_t seen_tree_ = 0;

    view::findobjects::Fields fields_;
    std::vector<view::findobjects::ClassRow> rows_;
    std::string hint_;
    view::findobjects::SetTexts set_;
    view::findobjects::DetectorCard card_;
    std::string status_;

    std::optional<detection::DetectorModel> model_;
    std::string model_for_;         // the project path it was read for
    bool model_asked_ = false;      // the kept detector has been asked for

    std::unique_ptr<learn::LearnTask<Outcome>> task_;
    view::findobjects::Job job_ = view::findobjects::Job::None;
    bool stopping_ = false;
    // What the work in hand was started for.
    std::string job_project_;
    std::string job_target_;        // the detector file, or the weights picked
    std::int64_t job_no_ground_ = 0;
    double job_threshold_ = 0.5;
};

}  // namespace geolabeller::app
