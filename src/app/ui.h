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
// the debug console), ui_exchange.cpp (what goes to and from other files).

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <imgui.h>

#include "core/close_labels.h"
#include "core/debug_log.h"
#include "core/display_settings.h"
#include "core/duplicates.h"
#include "core/notices.h"
#include "core/release_notes.h"
#include "core/settings.h"
#include "raster/tile_loader.h"
#include "raster/value_probe.h"
#include "render/map_renderer.h"
#include "view/session.h"

struct GLFWwindow;

namespace geolabeller::app {

class Ui {
public:
    Ui(GLFWwindow* window, Settings& settings, raster::TileLoader& loader,
       render::MapRenderer& renderer, view::Session& session,
       bool for_picture);

    // A project (.geolabel) or an image, from the command line.
    void open_at_start(const std::string& path);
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

    // For a test picture: one step of a script ("show:all", "mode:cycle",
    // "dialog:about"...). False for a step it does not know.
    bool run_command(const std::string& command);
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
    std::vector<std::string> about_lines() const;

    // ui_tidy.cpp: Import Options, Clean Close Labels
    void edit_import_options();
    void draw_import_options();
    void clean_close_labels();
    void close_cleaner();
    void draw_cleaner();
    void draw_cleaner_picture(int side, const Label& label, const Label& other,
                              ImVec2 corner, ImVec2 far_corner);
    void cleaner_find();
    void cleaner_prune();
    void cleaner_step(int by);
    void cleaner_keep();
    void cleaner_remove(int side);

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
    struct Display {
        std::string group;
        DisplaySettings settings;
        DisplaySettings before;
        bool had_own = false;
        bool fresh = true;
    };
    std::optional<Display> display_;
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
    // Clean Close Labels: a window beside the map, not a dialog.
    struct Cleaner {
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
    // Preload Group: the pictures still being read ahead.
    struct Preloading {
        std::vector<view::LayerId> waiting;
        size_t total = 0;
    };
    std::optional<Preloading> preloading_;
    bool about_fresh_ = false;
    bool about_copied_ = false;
    bool shortcuts_open_ = false;
};

}  // namespace geolabeller::app
