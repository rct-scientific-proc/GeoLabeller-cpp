#pragma once

// Labels > Suggest Confidence Ratings... (and the Snippet Editor's Suggest
// ratings...): the Python app's SuggestWindow (app/confidence_review/
// window.py), a window of its own on the desktop, large, because the work
// is looking at many snippets at once.
//
// Train learns a model per class from the ratings people gave and suggests
// a rating for every label without one (learn::ConfidenceTrainer, on a
// thread of its own). The grid shows those labels - what is shown, in what
// order, picked and corrected is view::ConfidenceSuggest. Pick snippets
// (click, Shift-click, Ctrl-click, drag a box) and press 1-5: that rating
// is the user's, a correction; Train again learns from the corrections too.
// Nothing is in the project until it is accepted, through
// Session::accept_suggested_confidence, as one undo step. Closing with
// corrections not accepted asks whether to keep them, and so does a new
// project or leaving the program (settle).
//
// The one model, ResNet18 (Ryan, 2026-12-08: no Model box), comes from
// Learning; the snippets it learns from are read into the C++ app's own
// chip store.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "app/learning.h"
#include "core/display_settings.h"
#include "core/settings.h"
#include "learn/confidence_trainer.h"
#include "learn/learn_task.h"
#include "raster/chip_store.h"
#include "raster/snippet_loader.h"
#include "view/confidence_suggest.h"
#include "view/session.h"
#include "view/texture_cache.h"

namespace geolabeller::app {

class ConfidenceWindow {
public:
    static constexpr const char* kTitle = "Suggested Confidence Ratings";
    static constexpr int kIconPx = 128;        // a snippet on screen

    // ``wake`` is called on a reader's thread when a picture is ready.
    ConfidenceWindow(view::Session& session, Settings& settings, Learning& learning,
                     bool for_picture, std::function<void()> wake);
    ~ConfidenceWindow();
    ConfidenceWindow(const ConfidenceWindow&) = delete;
    ConfidenceWindow& operator=(const ConfidenceWindow&) = delete;

    // Shown and brought forward.
    void open();
    bool is_open() const { return open_; }
    // Once a frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();
    // Has the keyboard: the map's keys are not the map's while it does.
    bool focused() const { return open_ && focused_; }
    // Pictures for the page are being read, or a training runs.
    bool loading() const;
    // The program is going (after settle): settings kept, the work stopped.
    void closing();
    // Corrections made and not accepted.
    int pending() const { return model_.pending(); }
    // Before the project is replaced or the program closes: corrections
    // not accepted are asked about, as on closing the window - Save writes
    // them, Discard drops them - and ``then`` runs, unless the answer is
    // Cancel. At once when there are none.
    void settle(std::function<void()> then);

    // A picture's steps, "suggest:<what>": "open", "close", "train",
    // "class:<n>", "show:<n>", "order:<n>", "page:<n>", "pick:<row>,<row>...",
    // "key:<1-5, 0 or A>", "accept:page|sure", "threshold:<value>",
    // "answer:save|discard|cancel" (the question about corrections).
    bool run_command(const std::string& command);

    const view::ConfidenceSuggest& model() const { return model_; }

private:
    // What changes what a snippet shows.
    using TileKey = std::tuple<std::string, long long, long long, DisplaySettings>;
    struct Tile {
        TileKey key;
        raster::Picture picture;
        bool failed = false;
    };
    // A question about corrections not accepted: on closing the window, or
    // before ``then`` (settle).
    struct Question {
        bool closing = false;
        std::function<void()> then;
    };

    void restore_settings();
    void save_settings();
    // Closed: what it held is gone with it (the Python window is deleted).
    void close_now();
    void ask_close();
    void follow();

    // -- training ---------------------------------------------------------------------
    void train();
    void stop_work();
    void poll_work();

    // -- the page's pictures --------------------------------------------------------------
    DisplaySettings display_for(const std::string& image_path) const;
    void sync_tiles();
    void take_pictures();

    // -- accepting ------------------------------------------------------------------------
    void request(const std::vector<LabelId>& ids);

    // -- drawing ----------------------------------------------------------------------------
    void train_row();
    void view_row();
    void grid(float height);
    void cell(LabelId id, ImVec2 corner, ImVec2 size);
    void accept_row();
    void report_table();
    void question();
    void keys();
    void click(LabelId id, bool ctrl, bool shift);

    view::Session& session_;
    Settings& settings_;
    Learning& learning_;
    bool for_picture_ = false;
    view::ConfidenceSuggest model_;
    raster::SnippetLoader loader_;
    view::TextureCache textures_;

    bool open_ = false;
    bool raise_ = false;
    bool focused_ = false;
    std::uint64_t seen_serial_ = 0;
    std::uint64_t seen_epoch_ = 0;

    // The training: the chips it reads, its learners (kept between
    // trainings, so a second one reads no snippet twice) and the run.
    std::unique_ptr<raster::ChipStore> store_;
    std::unique_ptr<learn::ConfidenceTrainer> trainer_;
    std::shared_ptr<const ConfidencePrepared> prepared_;
    std::unique_ptr<learn::LearnTask<learn::ConfidenceOutcome>> task_;
    std::string working_title_;
    bool stopping_ = false;
    std::vector<std::array<std::string, 8>> report_;

    std::vector<LabelId> page_;
    std::unordered_map<LabelId, Tile> tiles_;
    std::optional<LabelId> anchor_;
    // A box being dragged over the grid: where it started, and what was
    // picked before it (kept with Ctrl).
    std::optional<ImVec2> band_from_;
    std::set<LabelId> band_base_;
    bool band_ctrl_ = false;
    std::optional<LabelId> pressed_;
    std::map<LabelId, std::pair<ImVec2, ImVec2>> cell_rects_;

    std::optional<Question> question_;
    bool question_open_ = false;
    int script_answer_ = 0;     // a script's answer to the question
    double threshold_edit_ = view::ConfidenceSuggest::kDefaultAccept;
};

}  // namespace geolabeller::app
