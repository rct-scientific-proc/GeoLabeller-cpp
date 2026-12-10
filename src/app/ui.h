#pragma once

// The window's interface: the map, the panels round it, the menus and the
// dialogs. It draws what the session says and hands it the user's input;
// every rule of what that input does is the session's (view/session.h).
//
// Split over several files: ui.cpp (the frame, menus, keys, files),
// ui_map.cpp (the map: input and what is drawn over the imagery),
// ui_panels.cpp (Layers, Labeled Images, Waypoints, Hard Negatives),
// ui_dialogs.cpp (everything modal), ui_repair.cpp (images that are not
// where, or what, the project recorded), ui_tidy.cpp (Import Options,
// Clean Close Labels), ui_help.cpp (the documents, the release notes,
// the debug console), ui_exchange.cpp (what goes to and from other files),
// ui_export.cpp (the exports that write pixels: Sub-images, Optimized
// GeoTIFFs), ui_hover.cpp (View > Hover Snippet).

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <imgui.h>

#include "core/close_labels.h"
#include "core/debug_log.h"
#include "core/display_settings.h"
#include "core/duplicates.h"
#include "core/notices.h"
#include "core/release_notes.h"
#include "core/settings.h"
#include "raster/display_read.h"
#include "raster/hover_snippet.h"
#include "raster/optimize_export.h"
#include "raster/snippet_read.h"
#include "raster/stretch.h"
#include "raster/subimage_export.h"
#include "raster/tile_loader.h"
#include "raster/value_probe.h"
#include "render/map_renderer.h"
#include "render/picture.h"
#include "view/h5_gather.h"
#include "view/session.h"
#include "app/confidence_window.h"
#include "app/find_objects_window.h"
#include "app/review_window.h"
#include "app/learning.h"
#include "app/snippet_editor.h"
#include "app/snippet_panel_window.h"

struct GLFWwindow;

namespace geolabeller::app {

class Ui {
public:
    Ui(GLFWwindow* window, Settings& settings, raster::TileLoader& loader,
       render::MapRenderer& renderer, view::Session& session,
       bool for_picture);

    // A project (.geolabel) or an image, from the command line.
    void open_at_start(const std::string& path);
    void open_start_file();
    // The recovery copy a crash left, offered once at start.
    void offer_recovery();
    // What the map's rulers are lettered in; none: the window's own font.
    void set_ruler_font(ImFont* font) { ruler_font_ = font; }

    // One frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();
    // Where the map is drawn this frame, in the window's pixels.
    render::Viewport map_viewport(int window_height) const;
    // After the frame is on the screen: native file dialogs, which run a
    // loop of their own.
    void after_frame();

    // The window's own close button.
    void close_requested();
    bool quit() const { return quit_; }
    // Something is still moving (a message fading, a scan): draw again
    // without waiting for an event.
    bool animating() const;
    // Imagery or headers are still being read (a script waits on this).
    bool loading() const;
    // Files and folders let go of over the window.
    void files_dropped(std::vector<std::string> paths);
    // Where a script last put the pointer, in the window's pixels (far
    // off the window until it has). A test picture is drawn with this as
    // the mouse, so that what follows the pointer - a tooltip, a menu -
    // is where the script pointed and not where the real mouse was.
    ImVec2 script_mouse() const { return script_pointer_; }
    // Whether a script is holding Ctrl down, for the same picture.
    bool script_ctrl() const { return script_ctrl_; }

    // For a test picture: one step of a script ("show:all", "mode:cycle",
    // "dialog:about"...). False for a step it does not know.
    bool run_command(const std::string& command);
    // The window is going: work on another thread that would take long
    // (an export) is told to stop where it is.
    void closing();
    // What a step asked of a menu and no menu answered to since - no such
    // menu was drawn, no such item was in it - and forgets it. Empty when
    // every step was taken up.
    std::string take_unanswered();
    // The windows drawn in the last frame - panels, dialogs, menus, tips -
    // back to front, a line each: "window <left> <top> <right> <bottom>
    // <name>", in the pixels of a picture of that frame. What a script
    // that takes pictures cuts out of them by, in place of measurements
    // that a changed dialog would leave wrong.
    std::string drawn_windows() const;

private:
    using Then = std::function<void()>;

    // -- ui.cpp ------------------------------------------------------------------
    // A menu, and an item of a right-click menu: ImGui's own, which a
    // script may also open ("menu:View/Cycling") and pick ("pick:Unlink").
    bool begin_menu(const char* label);
    bool menu_item(const char* label, const char* shortcut = nullptr,
                   bool selected = false, bool enabled = true);
    void menu_bar();
    void menu_file();
    void menu_edit();
    void menu_labels();
    void menu_mode();
    void menu_view();
    void menu_export();
    void menu_help();
    void menu_corner();
    void status_bar();
    void keys();
    void housekeeping();
    void first_layout(ImGuiID dockspace);
    void defer(Then action) { deferred_.push_back(std::move(action)); }
    void set_mode(view::Mode mode);

    void new_project();
    void open_project();
    void open_project_file(const std::string& path);
    void open_recent(const std::string& path);
    void save_project(Then then = {});
    void save_project_as(Then then = {});
    // The save itself, once the file is known. ``sure``: do not ask about
    // a file somebody else saved meanwhile.
    void save_to(const std::filesystem::path& file, Then then, bool sure);
    void draw_changed_on_disk();
    void add_images();
    void add_directory();
    void open_recovery();
    void export_kml();
    bool write_kml_file(const std::string& path, const std::string& name);
    void switch_user();
    void exit_app();
    // Ask to save first when there is something to lose; ``then`` runs
    // when it is safe to drop the open project.
    void confirm_unsaved(const std::string& action, Then then);
    // The unsaved-changes question alone (confirm_unsaved, past the
    // suggested ratings).
    void confirm_suggestions(const std::string& action, Then then);
    void confirm_saved(const std::string& action, Then then);
    std::string selected_display_group() const;

    // -- ui_map.cpp --------------------------------------------------------------
    void map_area(ImGuiID dockspace);
    void map_input();
    void map_overlays();
    void draw_rulers();
    void map_menus();
    void label_menu();
    void map_menu();
    void waypoint_menu();
    void probe_values();
    ImVec2 on_screen(const view::Point& world) const;

    // -- ui_panels.cpp -------------------------------------------------------------
    void layers_panel();
    void layer_row(const view::Tree::Row& row);
    void layer_row_menu();
    void move_nodes(view::TreeNode* dragged, view::TreeNode* onto);
    void labeled_panel();
    void rebuild_labeled_rows();
    void waypoints_panel();
    void hard_negatives_panel();
    void remove_nodes(std::vector<view::TreeNode*> nodes);
    void preload_group(view::TreeNode* group);
    void free_group(view::TreeNode* group);
    void preload_housekeeping();
    void cancel_preload();

    // -- ui_dialogs.cpp ------------------------------------------------------------
    void dialogs();
    void message(std::string title, std::string text);
    void ask(std::string title, std::string text, std::string yes,
             std::string no, Then on_yes, Then on_no = {});
    void prompt(std::string title, std::string label, std::string initial,
                bool multiline, std::function<void(const std::string&)> ok);
    void edit_classes();
    void edit_descriptions();
    void edit_mask_names();
    void rename_class();
    void go_to_coordinates(bool as_waypoint);
    void display_settings(const std::string& group);
    void draw_message();
    void draw_question();
    void draw_unsaved();
    void draw_prompt();
    void draw_list_edit();
    void draw_rename_class();
    void draw_goto();
    void draw_display();
    // -- ui_display.cpp ---------------------------------------------------------
    // Display Settings (ui_display.cpp): one group's, edited live.
    struct Display {
        std::string group;
        std::uint64_t epoch = 0;            // the project it edits
        std::uint64_t ticket = 0;           // reads for another are dropped
        std::optional<DisplaySettings> own; // the group's entry when opened
        DisplaySettings original;           // what it was drawn with then
        // One of the group's images, and what a worker read of it.
        std::string reference;
        bool reading = false;
        int band_count = 3;
        std::vector<int> palette_bands;     // bands with a colour table
        std::vector<raster::LegendEntry> legend;
        std::optional<raster::SampledValues> values;
        // What the controls say.
        bool single = false;
        int band = 1;
        std::array<int, 3> rgb{1, 2, 3};
        std::array<ChannelAdjust, 3> adjust{};
        bool palette = true;                // the colour-table tick
        bool by_range = false;
        // The stretch's boxes: the numbers in them, and the numbers in
        // use - which follow once a box is left.
        std::array<double, 2> percentiles{2.0, 98.0};
        std::array<double, 2> range{0.0, 1.0};
        std::array<double, 2> percentiles_shown{2.0, 98.0};
        std::array<double, 2> range_shown{0.0, 1.0};
        Stretch stretch;                    // the last that was a window
        // Display values of a band through a stretch, as they are read.
        struct Histogram {
            bool ready = false;
            bool read = false;
            std::array<double, 256> counts{};
        };
        using HistogramKey = std::tuple<int, int, double, double>;
        std::map<HistogramKey, Histogram> histograms;
    };
    bool display_reading() const;
    std::pair<double, double> display_suggested_range() const;
    void display_load(const DisplaySettings& settings);
    Stretch display_stretch();
    bool display_palette_in_use() const;
    DisplaySettings display_now();
    const Display::Histogram* display_histogram(int band);
    void display_auto(int index);
    void display_auto_all();
    // OK keeps what shows; anything else puts back what the group had.
    void display_finish(bool keep);
    bool draw_display_channel(int index, float width);
    bool display_command(const std::string& rest);
    void draw_move_question();
    void draw_about();

    // ui_repair.cpp: images that are not where, or what, the project says
    void repair_housekeeping();
    void locate_missing(const std::vector<std::string>* known = nullptr);
    void remove_missing(const std::vector<std::string>* known = nullptr);
    void reseat_labels();
    void reseat_images(std::vector<std::string> paths, bool quiet,
                       Then then = {});
    void finish_reseat(std::vector<ReseatPlan> plans, bool quiet, Then then);
    void sizes_checked(const view::Session::SizesChecked& checked);
    void locate_search(const std::string& folder);
    void locate_from_one(const std::string& old_path,
                         const std::string& chosen);
    void apply_located();
    void draw_locate();
    void draw_remove_missing();
    void draw_report();
    void draw_shortcuts();
    void apply_list_edit();

    // ui_exchange.cpp: what goes to and from other files
    void import_waypoints();
    void import_waypoints_file(const std::string& path);
    void export_waypoints();
    bool write_gpx_file(const std::string& path);
    void import_ground_truth();
    void import_ground_truth_file(const std::string& path);
    // Model Review's Import (MainWindow._import_model_review): the labels
    // as one undo step, pairs on labels already here settled by the
    // Import Options or asked about, then the window told.
    void import_model_review(std::vector<Chip> chips, std::string source);
    // The window's Open file...: the system's dialog, between frames.
    void open_review_dialog();
    void draw_gt_preview();
    void run_gt_import();
    using DuplicatesDecided =
        std::function<void(bool answered, const std::vector<Overlap>&)>;
    void review_duplicates(const Project& project,
                           std::vector<Overlap> overlaps, std::string old_name,
                           std::string new_name, double distance_px,
                           DuplicatesDecided then);
    void answer_duplicates(bool answered);
    void draw_duplicate_review();
    void combine_projects();
    void draw_combine();
    void run_combine(const std::string& first, const std::string& second,
                     const std::string& output);
    void export_ground_truth(bool labelled_only);
    bool write_ground_truth_file(const std::string& path, bool labelled_only);

    // ui_help.cpp: the Help menu's windows
    void open_document(const char* name, const std::string& title,
                       const std::string& what);
    void show_howto();
    void show_icd();
    void show_release_notes();
    void draw_release_notes();
    void show_debug_console();
    void draw_debug_console();
    void show_notices();
    void draw_notices();
    void show_licence();
    void draw_licence();
    std::vector<std::string> about_lines() const;

    // ui_tidy.cpp: Import Options, Clean Close Labels
    void edit_import_options();
    void draw_import_options();
    void clean_close_labels();
    void close_cleaner();
    void draw_cleaner();
    void draw_cleaner_picture(int side, const ImageEntry& image,
                              const Label& label, const Label& other,
                              ImVec2 corner, ImVec2 far_corner);
    bool cleaner_reading() const;
    void cleaner_find();
    void cleaner_prune();
    void cleaner_step(int by);
    void cleaner_keep();
    void cleaner_remove(int side);

    // ui_export.cpp: the exports that write pixels
    void export_subimages();
    void draw_subimage_size();
    void choose_subimage_folder(double size_m);
    void run_subimage_export(double size_m, const std::string& folder);
    void export_optimized();
    void draw_optimize();
    void run_optimize(std::vector<raster::OptimizeTask> tasks,
                      raster::OptimizeOptions options);
    void draw_export_progress();
    // Export > HDF5 Dataset (ui_h5.cpp): the form - on the whole project,
    // or on linked objects (Export Object Snippets...) - and the run.
    void export_h5(std::vector<std::string> object_ids = {});
    void draw_h5_export();
    void h5_path_changed();
    void h5_apply(const view::H5Remembered& remembered);
    void h5_apply_file(const raster::H5Settings& settings);
    void run_h5(view::H5Start start, const std::string& out_path);
    std::optional<bool> run_h5_command(const std::string& rest,
                                       const std::vector<double>& numbers);
    // nullopt: not a step of these.
    std::optional<bool> run_export_command(const std::string& verb,
                                           const std::string& rest,
                                           const std::vector<double>& numbers);

    // The Snippet Editor's save line: what it says, and whether all is on
    // disk.
    std::pair<std::string, bool> editor_save_state() const;
    // Show on Map, Cycle Object on Map: the main window to the front.
    void raise_main_window();

    // ui_hover.cpp: View > Hover Snippet
    void menu_hover_snippet();
    void load_hover_settings();
    void set_hover_size(int size_px);
    void set_hover_north_up(bool on);
    void hover_track(bool over, bool held, double x, double y);
    bool on_marker(LabelId id, double x, double y);
    void hover_fire(double x, double y);
    void hover_end();
    void draw_hover_snippet();

    GLFWwindow* window_;
    Settings& settings_;
    raster::TileLoader& loader_;
    render::MapRenderer& renderer_;
    view::Session& session_;
    bool for_picture_ = false;
    bool quit_ = false;
    std::vector<Then> deferred_;
    std::string shown_title_;

    // The map, and the area it shares with its rulers.
    ImVec2 area_pos_{0, 0};
    ImVec2 area_size_{1, 1};
    ImVec2 map_pos_{0, 0};
    ImVec2 map_size_{1, 1};
    ImFont* ruler_font_ = nullptr;
    bool map_held_[2] = {false, false};
    bool map_was_over_ = false;
    ImVec2 script_pointer_{-1e9f, -1e9f};
    bool script_ctrl_ = false;
    // A script's "spinner:on": the reading mark drawn for a picture, which
    // is otherwise taken only once nothing is being read.
    bool script_spinner_ = false;
    // A script's "accept": the dialog that is up takes it as its OK, once.
    bool script_accept_ = false;
    bool script_accept() { return std::exchange(script_accept_, false); }
    // What a script asked of the menus, taken up as they are drawn: the
    // menus to leave open (outermost first), the item of a right-click
    // menu to pick, the Layers row to right-click.
    std::vector<std::string> script_menus_;
    std::string script_pick_;
    view::TreeNode* script_row_ = nullptr;
    // How wide the menu bar's right end came out, to place it next frame.
    float corner_width_ = 0.0f;
    // Frames left of bringing the Labeled Images tab to the front, after
    // the first layout.
    int front_tab_frames_ = 0;
    // A project or an image given when the program started, until the
    // panels have their places and it is opened.
    std::optional<std::string> start_path_;
    int start_frames_ = 0;
    bool corner_moved_ = false;
    ImVec2 map_last_mouse_{-1e9f, -1e9f};
    std::optional<view::MenuRequest> menu_;     // the one open now
    bool menu_fresh_ = false;

    // The values under the cursor.
    bool pixel_values_ = true;
    struct ProbeKey {
        view::LayerId layer = view::kNoLayer;
        int px = 0, py = 0;
        int pixels_version = 0;
        bool operator==(const ProbeKey&) const = default;
    };
    std::optional<ProbeKey> probe_shown_;       // what probe_text_ is of
    std::optional<ProbeKey> probe_wanted_;
    bool probe_in_flight_ = false;
    std::string probe_text_;
    std::optional<std::array<std::uint8_t, 3>> probe_colour_;

    // Layers the renderer may hold pictures of.
    std::uint64_t swept_scene_ = ~std::uint64_t{0};
    std::unordered_set<view::LayerId> known_layers_;

    // Autosave.
    std::uint64_t autosave_serial_ = 0;
    bool autosave_pending_ = false;
    double edit_seen_at_ = 0.0;         // the latest edit not yet copied
    double autosave_first_ = 0.0;       // the first of them
    bool reset_layout_ = false;

    // The Layers panel.
    view::TreeNode* menu_node_ = nullptr;       // the row a menu is open on
    bool row_menu_fresh_ = false;
    // What a row asked for, done once the rows are all drawn: the list
    // they are drawn from must not change under the loop.
    std::vector<Then> after_rows_;

    // The Labeled Images panel.
    struct LabeledRow {
        bool object = false;
        std::string object_id;
        LabelId label = 0;
        view::LayerId layer = view::kNoLayer;
        std::string text;
        std::string tooltip;
        int count = 0;              // object rows: how many labels
        size_t first = 0, last = 0; // object rows: its labels' rows
    };
    std::vector<LabeledRow> labeled_rows_;
    std::vector<size_t> labeled_visible_;       // rows in sight
    std::uint64_t labeled_serial_ = ~std::uint64_t{0};
    std::unordered_set<std::string> labeled_folded_;
    bool labeled_fold_changed_ = true;
    LabelId labeled_selected_ = 0;

    // The Waypoints panel.
    std::int64_t waypoint_selected_ = 0;

    // -- modal state ---------------------------------------------------------------
    struct Message {
        std::string title, text;
        bool fresh = true;
    };
    std::optional<Message> message_;
    struct Question {
        std::string title, text, yes, no;
        Then on_yes, on_no;
        bool fresh = true;
    };
    std::optional<Question> question_;
    struct Unsaved {
        std::string action;
        Then then;
        bool fresh = true;
    };
    std::optional<Unsaved> unsaved_;
    // Save is about to replace a file saved from somewhere else.
    struct ChangedOnDisk {
        std::filesystem::path file;
        Then then;
    };
    std::optional<ChangedOnDisk> changed_on_disk_;
    struct Prompt {
        std::string title, label;
        std::string text;
        bool multiline = false;
        std::function<void(const std::string&)> ok;
        bool fresh = true;
    };
    std::optional<Prompt> prompt_;
    struct ListEdit {
        enum class Kind { Classes, Descriptions, MaskNames };
        Kind kind = Kind::Classes;
        std::vector<std::string> items;
        int focus = -1;
        bool fresh = true;
    };
    std::optional<ListEdit> list_edit_;
    struct RenameClass {
        int index = 0;
        std::string name;
        bool fresh = true;
    };
    std::optional<RenameClass> rename_class_;
    struct GoTo {
        bool waypoint = false;
        std::string text;
        std::string name;
        int width_m = 200;
        bool fresh = true;
    };
    std::optional<GoTo> goto_;
    std::string goto_last_text_;
    std::optional<Display> display_;
    std::uint64_t display_tickets_ = 0;
    struct MoveQuestion {
        view::MovePlan plan;
        bool keep_warning = true;
        bool fresh = true;
    };
    std::optional<MoveQuestion> move_question_;
    bool about_open_ = false;

    // A search for missing images, running on a worker.
    struct LocateProgress {
        std::atomic<int> phase{0};      // 0 walking the folder, 1 verifying,
                                        // 2 applying one file's new place
        std::atomic<size_t> first{0};
        std::atomic<size_t> second{0};
    };
    struct Locate {
        std::vector<std::string> paths;         // as recorded
        std::map<std::string, Resolution> results;
        int found = 0;
        int selected = 0;
        std::string status;
        std::shared_ptr<LocateProgress> search;
    };
    std::optional<Locate> locate_;
    struct RemoveMissing {
        struct Row {
            std::string path;
            std::string name;
            int labels = 0;
            bool ticked = true;
        };
        std::vector<Row> rows;
        size_t project_images = 0;
    };
    std::optional<RemoveMissing> remove_missing_;
    // A report long enough to want a window that scrolls.
    struct Report {
        std::string title;
        std::string headline;
        std::string text;
    };
    std::optional<Report> report_;
    bool reseat_running_ = false;
    struct ImportOptionsEdit {
        DuplicateOptions options;
    };
    std::optional<ImportOptionsEdit> import_options_;
    // Import Ground Truth: what the file would bring in, shown before
    // anything changes.
    struct GtPreview {
        std::string name;                   // the file's
        std::shared_ptr<Project> gt;        // the plan points at it
        ImportPlan plan;
        std::string summary;
        std::vector<ImportRow> rows;
        bool can_import = false;
    };
    std::optional<GtPreview> gt_preview_;
    // "Possible duplicate labels": each pair, and what to keep of it.
    struct DuplicateReview {
        struct Row {
            std::string image;
            std::string old_label;
            std::string new_label;
            std::string distance;
        };
        std::vector<Overlap> overlaps;
        std::vector<Row> rows;
        std::string old_name;
        std::string new_name;
        std::string note;
        DuplicatesDecided then;
    };
    std::optional<DuplicateReview> duplicate_review_;
    // Combine Projects: the two files and where their sum is saved.
    struct CombineForm {
        std::string first;
        std::string second;
        std::string output;
    };
    std::optional<CombineForm> combine_;
    // Export > Sub-images: the size asked for before the folder.
    struct SubimageSize {
        double size_m = raster::subimage_text::kSizeDefault;
        bool fresh = true;
    };
    std::optional<SubimageSize> subimage_size_;
    // Export > Optimized GeoTIFFs: the form.
    struct OptimizeForm {
        std::vector<raster::OptimizeLayer> layers;
        std::vector<raster::PreviewNode> preview;
        std::string heading;
        std::string output;
        std::string overviews;
        int resampling = 0;
        int compression = 0;
        int blocksize = raster::kDefaultBlockSize;
        bool overwrite = false;
    };
    std::optional<OptimizeForm> optimize_;
    // An export running on a worker, shared with it: where it has got to,
    // and the word to stop.
    struct ExportRun {
        std::string title;
        std::mutex lock;
        std::string text;               // under ``lock``
        std::atomic<int> at{0};
        std::atomic<int> total{0};
        std::atomic<bool> cancel{false};
        // A script's: wait before the first file, the window up.
        std::atomic<bool> hold{false};
        // What to say when it has ended; set once it has, on the window's
        // thread.
        Then finished;
    };
    std::shared_ptr<ExportRun> export_run_;
    // Export > HDF5 Dataset: the form (Python's H5ExportDialog).
    struct H5Form {
        std::vector<view::LayerInfo> layers;
        view::H5Counts counts;
        std::optional<view::H5Selection> selection;
        std::string banner;             // the object(s) it was opened on
        std::string unreachable;        // labels no scope can reach
        std::string examples;           // raster::kExamples*
        std::string negatives;          // raster::kNegatives*
        int height = 64;
        int width = 64;
        int overlap = 50;               // percent
        int channels = 0;               // indices into the choice lists
        int format = 0;
        int split = 0;
        int compression = 0;
        int chunk = 1;
        bool offset_on = true;
        int offset = raster::kDefaultPositiveOffset;
        bool split_negatives = false;
        std::array<int, 3> ratio = {70, 15, 15};
        std::string path;
        std::string refusal;            // why the file cannot take an append
        std::string note;               // under the path
        bool note_red = false;
        bool locked = false;            // an existing dataset's settings
        std::string estimate;
        std::string estimate_key;       // the settings it was counted for
        double estimate_due = -1.0;     // a count asked for, at this time
    };
    std::optional<H5Form> h5_form_;
    // What the last export leaves the next form (_h5_last_options): read
    // from the settings when the first form opens, written back after each
    // export.
    std::optional<view::H5Remembered> h5_last_;
    bool script_h5_export_ = false;     // a script's Export, next frame
    bool export_hold_ = false;

    // View > Hover Snippet: a label's snippet beside the cursor while
    // Ctrl is held and the pointer rests on its marker.
    struct Hover {
        int size_px = raster::kDefaultHoverPx;  // 0: off
        bool north_up = true;
        ImVec2 rest_at{-1e9f, -1e9f};   // where the pointer last was
        double rest_since = 0.0;        // ...and since when
        bool timing = false;            // a rest is being waited out
        bool fired = false;             // this rest has been looked at
        LabelId shown = 0;              // the label rested on
        std::uint64_t ticket = 0;       // of the read asked for last
        bool reading = false;
        render::Picture picture;        // of ``shown``, once read
        std::string caption;
    };
    Hover hover_;

    // Clean Close Labels: a window beside the map, not a dialog.
    struct Cleaner {
        // One of the two pictures: what it is of, and the picture.
        struct Shot {
            std::string path;
            LabelId id = 0;
            double x = 0.0, y = 0.0;                // the label
            double other_x = 0.0, other_y = 0.0;    // the pair's other
            int size = 0;
            int pixels_version = 0;
            bool operator==(const Shot&) const = default;
        };
        struct Side {
            std::optional<Shot> of;
            enum class State { Reading, Ready, Failed } state = State::Reading;
            render::Picture picture;
            // The label and the other, as fractions of the picture.
            float at[2] = {0.5f, 0.5f};
            float other[2] = {-1.0f, -1.0f};
            std::uint64_t ticket = 0;
        };
        Side sides[2];
        std::uint64_t tickets = 0;
        CloseLabelOptions options;
        std::vector<ClosePair> pairs;
        int index = 0;
        std::set<std::array<LabelId, 2>> kept;
        std::string status;
        std::uint64_t checked_at = 0;   // the edits the pairs were read at
        std::uint64_t epoch = 0;        // the project they are of
        bool raise = true;
        bool focused = false;
    };
    std::optional<Cleaner> cleaner_;
    struct ReleaseNotes {
        std::string path;
        std::vector<Release> releases;
        int selected = 0;
        int scroll_to = -1;
        bool raise = true;
    };
    std::optional<ReleaseNotes> release_notes_;
    struct DebugConsole {
        std::vector<std::string> lines;
        std::uint64_t serial = ~std::uint64_t{0};
        bool auto_scroll = true;
        bool to_end = true;
        bool raise = true;
    };
    std::optional<DebugConsole> debug_console_;
    // About > Third-Party Notices.
    struct Notices {
        std::string folder;
        std::vector<Notice> texts;
        int selected = 0;
        bool to_top = true;
        bool raise = true;
    };
    std::optional<Notices> notices_;
    // About > License...: the program's own licence, LICENSE.txt in docs/
    // beside it (the Python app's About has the same button).
    struct Licence {
        std::string file;
        std::vector<std::string> lines;     // none: the file is not there
        bool raise = true;
    };
    std::optional<Licence> licence_;
    // Preload Group: the pictures still being read ahead.
    struct Preloading {
        std::vector<view::LayerId> waiting;
        size_t total = 0;
        std::vector<std::string> failed;    // file names, as they fail
    };
    std::optional<Preloading> preloading_;
    // Layers whose failed read was said, with the pixels it was a read of:
    // said again only when they are read again (Free Group, a relocation).
    std::unordered_map<view::LayerId, int> load_failed_said_;
    bool about_fresh_ = false;
    bool about_copied_ = false;
    bool shortcuts_open_ = false;
    bool shortcuts_to_end_ = false;     // a picture's "dialog:shortcuts:end"
    // Labels > Snippet Editor...: a window of its own.
    std::unique_ptr<SnippetEditor> snippet_editor_;
    // View > Snippet Panel: a window of the dock space.
    std::unique_ptr<SnippetPanelWindow> snippet_panel_;
    // The network the learning windows train on, loaded when first asked
    // for; it outlives them.
    std::unique_ptr<Learning> learning_;
    // Labels > Suggest Confidence Ratings...: a window of its own.
    std::unique_ptr<ConfidenceWindow> confidence_;
    std::unique_ptr<ReviewWindow> review_;
    // Labels > Find Objects...: a window of its own.
    std::unique_ptr<FindObjectsWindow> find_objects_;
};

}  // namespace geolabeller::app
