#pragma once

// The Snippet Editor: one list of snippets, two ways to work on them - the
// Python app's SnippetEditor (app/snippet_editor/window.py), a window of
// its own. A normal run gives it its own OS window (ImGui's viewports), so
// it can go to a second screen; a picture keeps it inside the main one.
//
//   * the Single view - one snippet at a time, zoomable, with the tools
//     the sections own, and under it the linked row of its object's other
//     views;
//   * the Grid view - a page of snippets at once, in the list's order.
//
// On the right the snippet's class, then a column of sections, each under
// a header that switches all of it on and off. The save line at the
// bottom says where the work stands.
//
// What the list shows and how it steps is view::SnippetStrip; the Grid's
// page, picks and marks view::SnippetGrid; the Single view's zoom and
// scroll view::SingleView; the linked row view::LinkedRow; where a key
// goes view::route_snippet_key. Every value recorded goes to the Session
// as the Python main window's handler of it, one undo step each.
//
// It follows the project: when the project changes other than by an edit
// made here in place - an edit on the map, an undo, another project - its
// list is filled again, keeping the class, the filter and the snippet in
// hand. An edit made here that the list already shows (a review mark) is
// not a reason to fill it again.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <imgui.h>

#include "core/display_settings.h"
#include "core/settings.h"
#include "raster/snippet_loader.h"
#include "raster/snippet_read.h"
#include "render/picture.h"
#include "view/linked_row.h"
#include "view/session.h"
#include "view/single_view.h"
#include "view/snippet_grid.h"
#include "view/snippet_keys.h"
#include "view/snippet_masks.h"
#include "view/snippet_sections.h"
#include "view/snippet_strip.h"
#include "view/texture_cache.h"

namespace geolabeller::app {

class SnippetEditor {
public:
    // ``post`` runs work off the window's thread (its result comes back
    // through the Session's deliver); ``wake`` is called from a reader's
    // thread when a picture is ready, so a sleeping window draws it.
    using Post = std::function<void(std::function<void()>)>;
    SnippetEditor(view::Session& session, Settings& settings, bool for_picture,
                  Post post, std::function<void()> wake);
    ~SnippetEditor();
    SnippetEditor(const SnippetEditor&) = delete;
    SnippetEditor& operator=(const SnippetEditor&) = delete;

    // Labels > Snippet Editor...: shown and brought forward, on the project
    // as it is now.
    void open();
    bool is_open() const { return open_; }
    void close();
    // Once a frame, between ImGui::NewFrame() and ImGui::Render().
    void frame();
    // A picture or a read for one is still coming (a script waits on this).
    bool loading() const;
    // Something is waiting on the clock: a reject told from a double-click.
    bool animating() const;
    // Has the keyboard: the map's keys are not the map's while it does.
    bool focused() const { return open_ && focused_; }
    // The Display Settings changed: every snippet read again.
    void redraw_snippets();
    // The window is going: settings kept, readers stopped.
    void closing();
    // The snippet in hand (the Single view's), for Shift+O's start.
    std::optional<LabelId> in_hand() const;
    // A script's step, "editor:<what>": false for one it does not know.
    bool run_command(const std::string& command);

    // What the main window does for it.
    std::function<void(LabelId)> on_show_on_map;
    std::function<void(LabelId)> on_object_cycle;
    std::function<void()> on_save;
    std::function<void()> on_undo;
    std::function<void()> on_redo;
    // The save line now: what it says, and whether all is on disk.
    std::function<std::pair<std::string, bool>()> save_state;
    // The Confidence section's Suggest ratings...: the window that
    // trains on the ratings given; and why it cannot be had, once known.
    std::function<void()> on_suggest;
    std::function<std::optional<std::string>()> suggest_why;

    // The tools of the Single view, in the order they are offered: each
    // section's, then Move label, which is no section's.
    struct Tool {
        const char* id;
        const char* text;
        const char* tip;
        char letter;
        const char* owner;      // the section's key; nullptr for none
    };
    static const std::vector<Tool>& tools();

private:
    // -- following the project ---------------------------------------------------
    void follow();
    void reseat();
    // An edit made here, already shown: the list is not filled again for it.
    void own_edit();
    // ``edit`` made here and already shown - unless the list was behind
    // the project before it, when the refill it was owed still comes.
    void in_place(const std::function<void()>& edit);
    void entry_picked(const view::SnippetEntry* entry);
    void strip_rebuilt(bool chosen_anew);

    // -- the window -----------------------------------------------------------------
    void toolbar();
    void strip_pane(float width, float height);
    void single_pane(float width, float height);
    void tool_row();
    void view_row();
    void canvas_area(float width, float height);
    void linked_row_pane(float width);
    void grid_pane(float width, float height);
    void grid_cell(LabelId id, float side);
    void section_column(float width, float height);
    void section_panel(const std::string& key);
    void notes_panel();
    void orientation_panel();
    void size_panel();
    void confidence_panel();
    void review_panel();
    void masks_panel();
    void mask_message();
    void remove_dialog();
    void canvas_overlays(ImDrawList* draw, ImVec2 origin, float scale);
    // The masks over the snippet and the brush's outline (under the
    // context shading); the shape being clicked out (over it).
    void draw_masks(ImDrawList* draw, ImVec2 origin, float scale);
    void draw_polygon(ImDrawList* draw, ImVec2 origin, float scale);
    // The pointer over the canvas, handed to the masks' tools.
    void mask_pointer(bool on_canvas, bool ready, ImVec2 origin, double scale);
    void class_box();
    void footer();
    void map_menu(LabelId id);
    bool splitter(const char* id, float* size, float lowest, float highest,
                  float height, bool grows_left);
    void keys();

    // -- what it does -----------------------------------------------------------------
    void set_view(bool single);
    void set_tool(const std::string& tool);
    bool tool_enabled(const Tool& tool) const;
    void apply_sections();
    std::vector<std::string> sections_on() const;
    void show_class();
    void change_class(const std::string& name);
    void class_at(int index);
    void pick_linked(LabelId id);
    void show_on_map(std::optional<LabelId> id = std::nullopt);
    void object_cycle(LabelId id);
    void request_save();
    void set_snippet_size(int size);
    void set_context(bool on);
    void set_context_factor(int factor);
    bool context_on() const;
    int context_factor() const;
    void move_label_to(double x, double y);
    void save_settings();
    void restore_settings();

    // -- the sections ---------------------------------------------------------------------
    void wire_sections();
    void wire_masks();
    bool section_on(const char* key) const;
    // Where an image lies on the ground, read from its file once.
    const ImageEntry* geo_of(const std::string& path);
    // The corner in the image of the window the Single view shows for
    // ``entry``: the snippet's, or the context window's.
    std::array<int, 2> shown_corner(const view::SnippetEntry& entry);
    // The Single view's snippet, as read: its corner in the image.
    std::array<int, 2> window_corner() const;
    // Delete, or Remove label: at once, or asked first.
    void remove_in_hand();
    // A key for the sections on; true when one took it.
    bool section_key(char letter, bool delete_key);

    // -- pictures -------------------------------------------------------------------------
    void take_pictures();
    void request_thumbnail(LabelId id);
    void request_cells();
    unsigned texture_of(const raster::Picture& picture);
    DisplaySettings display_for(const view::SnippetEntry& entry) const;

    // -- the Single view's snippet ---------------------------------------------------------
    void show_entry(const view::SnippetEntry* entry);
    // The snippet as shown, brightness and contrast applied; the Wand
    // told of it too unless ``tell_masks`` is false (a new read, which
    // show() gives it).
    std::optional<raster::RgbImage> apply_adjust(bool tell_masks = true);

    static constexpr int kThumbPx = 96;

    view::Session& session_;
    Settings& settings_;
    bool for_picture_ = false;
    Post post_;
    bool open_ = false;
    bool raise_ = false;
    bool focused_ = false;
    std::uint64_t seen_serial_ = ~std::uint64_t{0};
    std::uint64_t seen_epoch_ = ~std::uint64_t{0};

    view::SnippetStrip strip_;
    view::SnippetGrid grid_;
    view::LinkedRow linked_;
    view::SingleView view_;
    // path -> the image as its file says (nullopt: it would not open).
    std::unordered_map<std::string, std::optional<ImageEntry>> geo_cache_;
    view::SnippetSections sections_;
    // The Masks section and its tools: Paint, Polygon, Wand.
    view::SnippetMasks masks_;
    render::Picture mask_overlay_;
    std::uint64_t mask_revision_ = ~std::uint64_t{0};
    // The pointer was over the canvas; buttons pressed on it, not let go.
    bool mask_over_ = false;
    std::array<bool, 3> mask_held_{};
    // The mask names last given it, to give them again only when the
    // project's change.
    std::optional<std::vector<std::string>> mask_presets_;
    // A box to show: Fill Enclosed found nothing (title, text).
    std::optional<std::pair<std::string, std::string>> mask_box_;
    bool mask_box_open_ = false;
    raster::SnippetLoader thumbs_;      // the list's and the linked row's
    raster::SnippetLoader cells_;       // the Grid's
    view::TextureCache textures_;
    std::unordered_map<LabelId, raster::Picture> thumb_pictures_;
    std::set<LabelId> thumb_asked_;
    std::uint64_t linked_generation_ = 0;
    std::unordered_map<LabelId, raster::Picture> cell_pictures_;
    std::vector<LabelId> cells_asked_;
    std::uint64_t cells_display_ = 0;   // the Display Settings asked under

    // The views, the panes, the tools.
    bool single_ = true;
    std::string tool_ = "paint";
    std::map<std::string, bool> sections_shown_;
    std::vector<std::string> classes_;
    std::string class_text_;            // the Label class box
    bool class_typing_ = false;
    bool class_linked_ = true;
    std::string grid_class_text_;       // the Grid's "Class for the picked"
    float strip_width_ = 260.0f;
    float column_width_ = 260.0f;
    bool scroll_to_current_ = false;
    std::optional<LabelId> menu_for_;   // a row's right-click menu
    bool menu_fresh_ = false;

    // The Single view's snippet: what was read, and how it is shown.
    struct Shown {
        LabelId id = 0;                 // the label shown; 0 none
        std::uint64_t ticket = 0;       // of the read asked for last
        bool reading = false;
        bool unreadable = false;
        raster::Window window;          // the window shown, in the image
        std::optional<raster::RgbImage> source;     // as read
        render::Picture picture;        // with brightness and contrast
    };
    Shown shown_;
    std::uint64_t tickets_ = 0;
    int snippet_size_ = view::kSnippetPx;
    bool context_ = false;
    int context_factor_ = view::kDefaultContextFactor;
    int brightness_ = 0;
    int contrast_ = 0;
    bool point_shown_ = true;
    int size_edit_ = view::kSnippetPx;  // the Snippet box, being typed in
    bool size_active_ = false;
    // A pan under way: where the pointer was, on the screen.
    std::optional<ImVec2> pan_from_;
    // A line being drawn with Orient or Measure, in canvas pixels.
    std::optional<ImVec2> line_start_;
    ImVec2 line_now_{0.0f, 0.0f};
    // Remove label asked about: the question, until it is answered.
    std::optional<LabelId> remove_asked_;
    std::string remove_question_;
    bool remove_open_ = false;
    // Where the canvas's viewport was drawn last, on the screen.
    ImVec2 viewport_corner_{0.0f, 0.0f};

    // The Grid: a press being judged a click or a drag, per cell.
    struct Press {
        LabelId id = 0;
        ImVec2 at{0.0f, 0.0f};
        ImVec2 local{0.0f, 0.0f};   // in the cell, in its snippet pixels
        bool ctrl = false;
        bool shift = false;
        bool armed = false;     // Review mode: a left press to mark
        bool drags = false;     // Orient mode: a heading being drawn
    };
    std::optional<Press> press_;
    std::optional<LabelId> drag_cell_;

    // The save line, worked out when what it says of can have changed.
    struct SaveKey {
        std::uint64_t serial = 0;
        std::uint64_t epoch = 0;
        bool unsaved = false;
        std::string file;
        bool operator==(const SaveKey&) const = default;
    };
    std::optional<SaveKey> save_key_;
    std::string save_text_;
    bool saved_ = true;

    // Keys: whether a text field or a number box had them last frame.
    bool text_active_ = false;
    bool number_active_ = false;
};

}  // namespace geolabeller::app
