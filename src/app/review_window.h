#pragma once

// Labels > Model Review...: the Python app's ModelReviewWindow
// (app/model_review/window.py), a window of its own on the desktop. The
// model team's file of mistakes, a chip per mistake, in a grid a page at
// a time: a click gives a chip the active label - a class, or Ignore -
// the keys do the same without the mouse, and Import to project makes the
// labels as one undo step (Session::import_model_review, through the
// host) and writes what each chip became into the file itself.
//
// What the grid lists, in what order, picked and labelled, the window's
// own undo, the captions, the status line and the keys are
// view::ReviewGrid. This is the window: the File, Labelling and View rows
// and the Settings fold, the Labels panel, the grid of pictures (read a
// page at a time, the rows in view first), Previous / Next and Import,
// the questions, and the file - read and matched on Open, its notes
// written back after an import, a rename, or an open that moved notes in.
//
// Closing hides it, asking first about verdicts not imported: the file
// and its verdicts are there again when it is shown, as in Python.
// Another project takes it down for good (its chips were matched onto the
// old one), without asking: the host asked already (settle).
//
// Beside the grid, under the Details tick, the side parts (Phase 16):
// Details - the chip in hand read larger with its surroundings, all that
// is known of it, and Measure (R) - over the reference strip, the chips
// already given a class; Show on image (M), the chip's whole image in a
// window of its own; and the popup a chip's description gets when the
// mouse rests on it. Their models are view::ReviewDetail, ReviewReference,
// ReviewImage and review_description.h; this draws them and feeds them
// pictures.

#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "core/display_settings.h"
#include "core/review_import.h"
#include "core/review_outcomes.h"
#include "core/review_rules.h"
#include "core/review_source.h"
#include "core/settings.h"
#include "app/learn_results_window.h"
#include "app/learning.h"
#include "learn/chip_learner.h"
#include "learn/learn_task.h"
#include "raster/chip_store.h"
#include "raster/snippet_loader.h"
#include "raster/snippet_read.h"
#include "view/review_detail.h"
#include "view/review_grid.h"
#include "view/review_image.h"
#include "view/review_reference.h"
#include "view/session.h"
#include "view/texture_cache.h"

namespace geolabeller::app {

class ReviewWindow {
public:
    static constexpr const char* kTitle = "Model Review";

    // ``wake`` is called on a reader's thread when a picture is ready.
    ReviewWindow(view::Session& session, Settings& settings, Learning& learning,
                 bool for_picture, std::function<void()> wake);
    ~ReviewWindow();
    ReviewWindow(const ReviewWindow&) = delete;
    ReviewWindow& operator=(const ReviewWindow&) = delete;

    // -- told by the window ---------------------------------------------------------
    // The Open dialog, which the host runs between frames; it calls
    // open_file with what was picked.
    std::function<void()> on_open_dialog;
    // The verdicts to make labels of (MainWindow._import_model_review);
    // the host calls imported() when it is done.
    std::function<void(std::vector<Chip>, std::string)> on_import;
    // Ctrl+S, and Ctrl+Z / Ctrl+Y with nothing to take back here.
    std::function<void()> on_save;
    std::function<void()> on_undo;
    std::function<void()> on_redo;

    // Shown and brought forward (Labels > Model Review...).
    void open();
    bool is_open() const { return open_; }
    // Once a frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();
    // Has the keyboard: the map's keys are not the map's while it does.
    bool focused() const { return open_ && focused_; }
    // Pictures for the page are being read, or the Learn row's work runs.
    bool loading() const;
    // A rest on a cell or a scroll being timed: frames wanted meanwhile.
    bool animating() const;
    // The program is going (after settle): settings kept, reads stopped.
    void closing();
    // Verdicts given and not yet imported.
    int pending() const;
    // Before the project is replaced or the program closes (the host's
    // _confirm_unsaved, first): verdicts not imported are asked about -
    // "<Action> anyway?" - and ``then`` runs on Yes. At once when there
    // are none.
    void settle(const std::string& action, std::function<void()> then);
    // A class renamed in the project (Rename Class, before it is made):
    // the verdicts and the file's notes follow the name.
    void rename_verdicts(const std::string& old_name, const std::string& new_name);

    // Read and match a file of chips (open_file); false, having said why,
    // when nothing in it could be shown. ``ask``: verdicts not imported
    // are asked about first (and the open waits for the answer).
    void open_file(const std::string& path, bool ask);
    // The import the host made: the chips take their notes, the file is
    // written, and the window says so ("Imported: <summary>.").
    void imported(const VerdictImport& result, const std::string& summary);

    // A picture's steps, "review:<what>": "open", "close", "file:<path>",
    // "page:next|prev", "click:<key>[,ctrl|,shift]", "right:<key>",
    // "double:<key>[,<x>,<y>]", "hover:<key>", "key:<name>" (a letter, a
    // digit, Enter, Escape, Delete, Left/Right/Up/Down, Home, End,
    // PageUp/PageDown, Space; "ctrl+" or "shift+" before it), "active:<n>"
    // (the New label box's entry; -1 Ignore), "predicted:<n>", "show:<n>",
    // "score:<value>", "chip:<px>", "columns:<n>", "per_page:<n>",
    // "reviewed:on|off", "labelled:on|off", "labelled_px:<n>",
    // "mark:on|off", "labels:on|off", "settings:on|off", "filter:<text>",
    // "panel:<row>", "addclass:<name>", "auto", "ignore_rest", "import",
    // "answer:yes|no|ok" (the question showing), "select:<key>,...";
    // the Learn rows: "learn:on|off", "train", "suggest", "save_snippets",
    // "clear_snippets", "results[:close]", "stop", "accept", "accept_page",
    // "order:<n>", "suggested:<n>", "accept_floor:<value>"; the side parts:
    // "details:on|off", "dividers:<px>,<share>" (the right column's width and
    // Details' share of its height, as dragged), "context:<n>", "measure" (R),
    // "measure_at:<col>,<row>"
    // (a left click on Details' picture, in its pixels), "measure_clear" (a
    // right click), "as_new:on|off", "image" (M), "image:close",
    // "image:zoom:<z>", "refclass:<n>", "refcolumns:<n>", "popup:<key>" (the
    // pointer resting on that chip: its description's popup).
    bool run_command(const std::string& command);

    const view::ReviewGrid& model() const { return *model_; }
    const view::ReviewDetail& detail() const { return detail_; }
    const view::ReviewReference& reference() const { return reference_; }
    const view::ReviewImage& image_window_model() const { return image_; }

private:
    // A chip's picture, and the frame of the image it shows.
    struct Tile {
        raster::Picture picture;
        int x0 = 0;                 // the source pixel at its top left
        int y0 = 0;
        bool failed = false;
        bool fresh = false;         // for the chip's centre as it is now
    };
    // A question the window waits on: an information box (OK), or Yes / No.
    struct Question {
        std::string title;
        std::string text;
        bool yes_no = false;
        bool yes_default = false;
        std::function<void()> on_yes;
        std::function<void()> on_no;
    };

    void restore_settings();
    void save_settings();
    void make_model();
    void hide();
    void ask_close();
    void follow();
    void sync_classes();
    void say(const std::string& text);
    void ask(Question question);

    // -- the file ----------------------------------------------------------------------
    void read_file(const std::string& path);
    bool write_notes(ReviewNotes& notes, bool quiet);
    void note_places(const MigratedMemory& migrated,
                     const std::unordered_map<std::int64_t,
                                              std::pair<std::optional<double>,
                                                        std::optional<double>>>& places);
    void start_import();
    // Open file... / Ctrl+O: verdicts not imported asked about first.
    void open_dialog();

    // -- learning: the verdicts taught to a model, to sort what is left -------------------
    bool working() const { return train_task_ || suggest_task_ || save_task_; }
    // The store, reading snippets as the map draws them (from a copy).
    raster::ChipStore& ready_store();
    std::vector<learn::KeyedPlace> places_to_look_at() const;
    learn::KeyedSuggestions keyed_suggestions() const;
    void train();
    void suggest();
    void save_snippets();
    void clear_snippets();
    void show_results();
    LearnResultsWindow& results_window();
    // The task is set: the row and the training window say so.
    void start_work(const char* kind, const std::string& title);
    void stop_work();
    // Once a frame, shown or not: progress passed on, a finished task taken.
    void poll_work();
    void work_failed(const std::string& text);
    // Another project: the work stopped and waited for, the model let go.
    void drop_learning();

    // -- the page's pictures ------------------------------------------------------------
    DisplaySettings display_for(const std::string& image_path) const;
    int cell_px() const;
    void sync_tiles();
    // After calls into the grid: the side parts follow it (the reloads
    // taken once, for the tiles too), and their reads are asked for.
    void follow_parts();
    void request_page();
    void take_pictures();
    std::optional<std::array<double, 2>> centre_on(const Chip& chip, const Tile& tile) const;
    view::ReviewCentreFound find_centre_of(const Chip& chip) const;

    // -- the side parts ---------------------------------------------------------------
    // The Details tick.
    void set_details(bool on);
    // M, or Details' button.
    void show_on_image();
    // What a key did that is the window's to finish (the file's Open, the
    // project's undo, Measure, Show on image...).
    void key_done(view::ReviewKey result);
    // The pictures the side parts asked for, as they arrive.
    void take_part_pictures();
    // Details' height besides its picture, in a panel this wide.
    float details_words_height(float width) const;
    void details_panel(float height);
    void detail_view(float height);
    void reference_panel(float height);
    // The chip's description beside the pointer resting on it at ``at``.
    void description_popup(view::ChipKey key, ImVec2 at);
    void image_window();
    void image_view();

    // -- drawing --------------------------------------------------------------------------
    float titled(const char* title);   // where the row's controls start
    void file_row();
    void labelling_row();
    void view_row();
    void settings_row();
    void learn_rows();
    void labels_panel(float height);
    void grid(float width, float height);
    void cell(const view::ReviewCell& cell, ImVec2 corner, float px);
    void bottom_row();
    void question();
    void keys();
    void add_class_box();

    view::Session& session_;
    Settings& settings_;
    Learning& learning_;
    bool for_picture_ = false;
    std::unique_ptr<view::ReviewGrid> model_;
    raster::SnippetLoader loader_;
    view::TextureCache textures_;

    bool open_ = false;
    bool raise_ = false;
    bool focused_ = false;
    std::uint64_t seen_serial_ = 0;
    std::uint64_t seen_epoch_ = 0;
    std::uint64_t seen_labels_ = 0;     // labels_fingerprint
    std::vector<std::string> seen_classes_;
    std::vector<view::Colour> seen_colours_;

    // The file.
    std::string path_;                  // where its notes are written
    std::string file_text_ = "No file open";
    std::string title_ = kTitle;
    bool write_failed_ = false;         // said once a file
    bool misplaced_said_ = false;       // likewise
    bool quiet_write_ = false;          // the write an open makes
    // Handed to the host and not yet imported(): the project changes
    // under the chips, which wait for their notes before looking again.
    bool importing_ = false;

    // The settings the model does not hold.
    bool mark_ = true;
    bool labels_panel_ = true;
    bool more_ = false;
    bool learn_ = false;                // the Learn rows unfolded
    int tolerance_ = 8;

    // Learning.
    std::unique_ptr<raster::ChipStore> store_;
    std::unique_ptr<learn::ChipLearner> learner_;
    std::unique_ptr<learn::LearnTask<learn::TrainOutcome>> train_task_;
    std::unique_ptr<learn::LearnTask<learn::KeyedSuggestions>> suggest_task_;
    std::unique_ptr<learn::LearnTask<std::int64_t>> save_task_;
    std::string work_kind_;
    int chips_gen_ = 0;                 // bumped by each file opened
    int work_gen_ = 0;                  // the file the work began for
    std::string learn_progress_;
    learn::TaskProgress passed_;        // the progress last passed on
    std::optional<learn::TrainingReport> learn_report_;
    std::unique_ptr<LearnResultsWindow> results_;

    // The grid.
    std::uint64_t seen_rebuilds_ = 0;
    int requested_px_ = 0;              // the chip size the page was read at
    std::unordered_map<view::ChipKey, Tile> tiles_;
    float scroll_y_ = 0.0f;
    float view_width_ = 0.0f;
    float view_height_ = 0.0f;
    float cell_pitch_ = 0.0f;
    double scrolled_at_ = -1.0;         // a scroll settles before a re-order
    bool to_top_ = false;
    std::optional<view::ChipKey> scroll_to_;
    std::optional<view::ChipKey> pressed_;     // and how it was pressed
    bool press_right_ = false;
    bool press_ctrl_ = false;
    bool press_shift_ = false;
    std::optional<view::ChipKey> hover_key_;
    double hover_since_ = 0.0;
    bool hover_told_ = false;
    bool parked_ = false;               // a fresh page under a resting pointer

    // The side parts.
    view::ReviewDetail detail_;
    view::ReviewReference reference_;
    view::ReviewImage image_;
    raster::SnippetLoader detail_loader_;       // Details' picture, the newest wins
    raster::SnippetLoader reference_loader_;    // the strip's, a set at a time
    raster::Picture detail_picture_;
    std::vector<raster::Picture> reference_pictures_;
    // The image window's reads, each on a thread of its own, and the
    // pictures it keeps (as the model's kept(), by image and look).
    struct OverviewRead {
        std::string path;
        DisplaySettings display;
        std::future<std::optional<raster::ImageOverview>> result;
    };
    std::vector<OverviewRead> overview_reads_;
    struct OverviewPicture {
        std::string path;
        DisplaySettings display;
        raster::Picture picture;
    };
    std::vector<OverviewPicture> overview_pictures_;
    std::function<void()> wake_;
    // The dividers: the Details column's width (in Python's pixels) and
    // Details' share of the column's height.
    float right_width_ = 300.0f;
    float details_share_ = 0.6f;
    // Details' picture as last drawn: what a script's measure_at measures by.
    ImVec2 detail_view_size_{0.0f, 0.0f};
    // The image window: shown on its own; screen pixels per picture pixel,
    // and the picture's top-left corner within the view.
    bool image_raise_ = false;
    float image_zoom_ = 1.0f;
    ImVec2 image_offset_{0.0f, 0.0f};
    bool image_fit_due_ = false;
    bool image_bring_due_ = false;
    std::optional<float> script_zoom_;
    // The description popup: taken down by a click, the wheel or a key
    // until the pointer moves to another chip.
    bool popup_dismissed_ = false;
    std::optional<view::ChipKey> script_popup_;

    // The questions, the first showing.
    std::vector<Question> questions_;
    bool question_open_ = false;
    int script_answer_ = 0;             // 1 yes / OK, 2 no
    // The Add class box.
    bool add_class_open_ = false;
    bool add_class_focus_ = false;
    std::string add_class_text_;
    std::string panel_filter_edit_;
};

}  // namespace geolabeller::app
