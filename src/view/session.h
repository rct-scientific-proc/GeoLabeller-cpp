#pragma once

// One open project and everything done to it from the window: the images
// on the map, the mode the map is in, labelling, the cycles, undo.
//
// The window (ImGui, OpenGL) draws what the session says and hands it the
// user's input; the session itself knows nothing of either, so every rule
// of the app - what a click does in which mode, where a cycle goes next,
// what an edit changes - is tested without a window.
//
// Split over several files: session.cpp (the project and its images),
// session_labels.cpp (edits and markers), session_input.cpp (mouse and
// keys), session_cycle.cpp (modes and cycles), session_tools.cpp
// (waypoints, imports, exports, the project tools).

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/file_header.h"
#include "core/history.h"
#include "core/known_objects.h"
#include "core/project.h"
#include "core/relocate.h"
#include "core/reseat.h"
#include "core/review_import.h"
#include "core/review_rules.h"
#include "core/file_seen.h"
#include "core/gt_import.h"
#include "core/waypoint_io.h"
#include "core/settings.h"
#include "view/camera.h"
#include "view/scene.h"
#include "view/tree.h"

namespace geolabeller::view {

enum class Mode {
    Pan,
    Label,
    Cycle,
    ViewCycle,
    LabeledCycle,
    ObjectCycle,
    Waterfall,
    Ruler,
};
const char* mode_name(Mode mode);
// Stepped through one image at a time: Space next, Ctrl+Space back.
bool is_step_cycle(Mode mode);
// A left click places a label.
bool is_labelling(Mode mode);

enum class MarkerMode { Every, Dots, One };

struct Colour {
    std::uint8_t r = 0, g = 0, b = 0;
    bool operator==(const Colour&) const = default;
};
// A class's colour: by its place in the project's class list.
Colour class_colour(const Project& project, std::string_view class_name);
// The halo colour of a linked object.
Colour ring_colour(std::string_view object_id);

// One label as drawn.
struct Marker {
    LabelId id = 0;
    LayerId layer = kNoLayer;       // the layer it is drawn on, if any
    Point at;                       // where on the map
    const Label* label = nullptr;   // valid until the project next changes
    const ImageEntry* image = nullptr;
    Colour colour;
    std::optional<Colour> ring;     // linked: its object's halo
    bool on_active = false;         // on the image a cycle is showing
    bool rejected = false;
    bool dot = false;               // one of an object's other views
    bool projection = false;        // Waterfall: seen from another image
    bool measured = false;          // has a length or a width: cyan outline
    int views = 0;                  // One per object: how many it stands for
    std::string caption;            // class, size, " x3"; none on a dot
    std::string tooltip;            // group name, description, who made it
};

// What a right click asks the window to offer.
struct MenuRequest {
    enum class Kind { None, Label, Map, Waypoint };
    Kind kind = Kind::None;
    LabelId label = 0;
    std::int64_t waypoint = 0;
    Point world;                    // where on the map
    Point screen;                   // where in the view
    LayerId layer = kNoLayer;       // the image under the pointer, if any
    bool in_pixel_zone = false;
    std::uint64_t serial = 0;
};

// A drag in progress, for the window to draw.
struct Overlay {
    // The ruler: a line and what it measures.
    bool ruler = false;
    Point ruler_from, ruler_to;
    std::string ruler_text;
    // Box link: the box being dragged, in screen pixels.
    bool box = false;
    Point box_from, box_to;
    // Go to Coordinates' crosshair.
    std::optional<Point> crosshair;
};

// Where the pointer is, for the status bar.
struct Readout {
    bool valid = false;
    bool pixel = false;             // pixel zone: column and row
    double x = 0.0, y = 0.0;        // lon, lat - or column, row
    std::string layer_name;         // the image under it, or the nearest
    std::string layer_group;
    bool nearest = false;           // over no image: the nearest is named
    LayerId layer = kNoLayer;
    std::optional<Point> on_layer;  // the stored pixel under the pointer
    std::string text() const;
};

struct MouseButtons {
    static constexpr int kLeft = 0;
    static constexpr int kRight = 1;
};
struct Modifiers {
    bool shift = false;
    bool ctrl = false;
};

// Before a label moves to another image: what to ask.
struct MovePlan {
    LabelId label = 0;
    double pixel_x = 0.0, pixel_y = 0.0;
    std::optional<double> lon, lat;
    LayerId target = kNoLayer;
    bool other_image = false;
    std::optional<double> pixel_angle;      // its heading on the new image
    std::vector<std::string> lost;          // what it cannot take along
    std::string question;                   // empty: nothing to ask
};

class Session {
public:
    // ``read_header`` reads an image file's header (raster's, or a test's).
    explicit Session(Settings& settings, HeaderReader read_header = {});
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    Project& project() { return project_; }
    const Project& project() const { return project_; }
    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }
    Tree& tree() { return tree_; }
    Camera& camera() { return camera_; }
    const Camera& camera() const { return camera_; }
    EditHistory& history() { return history_; }
    Settings& settings() { return settings_; }

    // -- hooks the window provides ------------------------------------------
    // Whether a layer's picture in memory holds data at a stored pixel.
    void set_data_at(Scene::DataAt data_at) { data_at_ = std::move(data_at); }
    // The same asked of the file, for a place no picture in memory covers.
    using DataInFile =
        std::function<bool(const Layer&, double px, double py)>;
    void set_data_in_file(DataInFile reader) {
        data_in_file_ = std::move(reader);
    }
    // Run work off the window's thread; its result comes back through
    // deliver() and is applied by pump() on the window's thread.
    using Runner = std::function<void(std::function<void()>)>;
    void set_runner(Runner runner) { runner_ = std::move(runner); }
    void deliver(std::function<void()> result);
    // Apply what background work delivered. True when anything was.
    bool pump();
    // Seconds on a steady clock, from the window each frame: messages
    // fade by it.
    void tick(double now);
    double now() const { return now_; }
    // Once per turn of the window's loop: the edits of one gesture are one
    // undo step, the next gesture's another.
    void end_turn();

    // -- what is said -------------------------------------------------------
    // The status bar's message; ``ms`` 0 stays until replaced.
    void say(std::string text, int ms = 3000);
    void clear_status();
    const std::string& status() const { return status_; }
    // A few words over the map itself, where the eyes are; it fades.
    void notice(std::string text);
    const std::string& notice_text() const { return notice_; }
    double notice_age() const { return now_ - notice_at_; }
    // What a cycle is running over, beside the mode ("Group: pass 1").
    const std::string& group_label() const { return group_label_; }
    // Counted up whenever the window has something new to draw.
    std::uint64_t revision() const { return revision_; }
    void touch() { ++revision_; }
    // Counted up with every change to the project (undo and redo too): a
    // panel that lists labels builds its rows again when it moves.
    std::uint64_t edit_serial() const { return edit_serial_; }
    // Goes up whenever the project is replaced (New, Open, a recovery).
    std::uint64_t project_epoch() const { return project_epoch_; }

    // -- the project file -----------------------------------------------------
    void new_project();
    // False with the reason in ``error``; the open project stays.
    bool open_project(const std::filesystem::path& file, std::string* error);
    bool save(std::string* error);
    bool save_as(const std::filesystem::path& file, std::string* error);
    // Has ``target`` - the open project's own file - been saved from
    // somewhere else since this session read or wrote it
    // (core/file_seen.h)? Never for another path, a new project or a
    // recovered session: those have nothing remembered to compare with.
    bool changed_on_disk(const std::filesystem::path& target);
    // The app itself just wrote ``file`` (Combine's output, a ground
    // truth export). When that is the open project's file, what is there
    // now is what this session last wrote: Save does not ask about it.
    void wrote_file(const std::filesystem::path& file);
    const std::filesystem::path& project_file() const { return file_; }
    bool has_unsaved_changes() const;
    // "survey.geolabel*" for the window's title.
    std::string title() const;
    // A copy for recovery, when there are changes it does not hold yet.
    // True when one was written.
    bool autosave();
    // Said once in a run, and then no more: the recovery copy cannot be
    // written, so a crash would lose the unsaved work.
    void recovery_not_active(const std::string& reason);
    static std::filesystem::path recovery_file(const Settings& settings);
    // The recovery copy a crash left, if any.
    std::optional<std::filesystem::path> recovery_waiting() const;
    bool open_recovery(const std::filesystem::path& file, std::string* error);
    void discard_recovery();

    // -- images ---------------------------------------------------------------
    // Add image files under ``group`` (their headers are read here).
    // How many were added; ``errors`` gets a line per file that was not.
    int add_images(const std::vector<std::string>& paths,
                   std::string_view group, bool visible,
                   std::vector<std::string>* errors = nullptr);
    // Every GeoTIFF under a folder, grouped as its sub-folders are; read
    // in the background. The number of files found.
    int add_directory(const std::filesystem::path& folder);
    // A background scan under way: (done, total), or nullopt.
    std::optional<std::pair<int, int>> scan_progress() const;
    void set_layer_visible(LayerId id, bool visible);
    void set_layers_visible(const std::vector<LayerId>& ids, bool visible);
    void set_node_checked(TreeNode* node, bool checked);
    // Out of the tree, the map and the project - the images' labels with
    // them. Not undoable.
    void remove_nodes(const std::vector<TreeNode*>& nodes);
    // What removing them would take, to ask first: (images, labels).
    std::pair<int, int> removal_count(const std::vector<TreeNode*>& nodes);
    void move_node(TreeNode* node, TreeNode* new_parent,
                   std::optional<size_t> position = std::nullopt);
    void set_group_location(TreeNode* group, std::string_view location);
    const DisplaySettings& display_of(const Layer& layer) const;
    // One of the group's images that is there to read, for the Display
    // Settings window's band count and histograms; empty when it has none.
    std::string group_reference(std::string_view group_path) const;
    // A group's own settings: none (nullopt), or these - which, when they
    // are simply what the group would inherit, are no entry of its own
    // either. ``as_given`` keeps them whatever the group would inherit: a
    // window's Cancel putting back what was there.
    void set_group_display(std::string_view group_path,
                           const std::optional<DisplaySettings>& settings,
                           bool as_given = false);
    // The set a group's images are for when a classifier is trained on the
    // project - "train", "validate" or "test", or "none" for no set - kept
    // in the project by group path (core/group_splits.h). Sub-groups
    // follow unless given their own. Like a group's Display Settings it is
    // not a step of the undo history. False when nothing changed.
    bool set_group_split(std::string_view group_path, std::string_view split);
    // The images the files of which are not where the project says.
    std::vector<std::string> missing_images() const;
    const HeaderReader& header_reader() const { return read_header_; }

    // -- images that are not where, or what, the project recorded -----------
    // The records whose files are not at their paths, looked for now: a
    // drive may have been connected since the project opened.
    std::vector<const ImageEntry*> look_for_missing();
    // Whether this layer's file is there, asked of the disk for one that
    // was not there when last looked for: an image whose label is to be
    // shown is looked for at that moment, as the Python app does.
    bool there_now(Layer& layer);
    // The missing files the look after a project opened found, once, for
    // the window to offer the search for them.
    std::optional<std::vector<std::string>> take_missing_found();
    // These images and their labels out of the project, as one undo step:
    // missing is not the same as gone. (images, labels) removed.
    std::pair<int, int> remove_missing_images(
        const std::vector<std::string>& paths);
    // The images found elsewhere take their new paths; the history starts
    // again (its steps name images by their old paths). (applied, refused).
    std::pair<int, int> relocate_images(const std::vector<Resolution>& found);

    // Imagery cropped since it was labelled. Every image with a recorded
    // size; what re-seating each of ``paths`` comes to (their headers are
    // read here); and the plans applied - one undo step when labels move,
    // none when only records follow their files - with the summary said.
    std::vector<std::string> images_with_recorded_size() const;
    std::vector<ReseatPlan> plan_reseat_of(const std::vector<std::string>& paths);
    // The same for many images: their headers are read off the window's
    // thread, and ``then`` is given the plans on it.
    void plan_reseat_later(std::vector<std::string> paths,
                           std::function<void(std::vector<ReseatPlan>)> then);
    // Each applied plan counts the old review memory entries it moved
    // (ReseatPlan::memory_moved), for the report.
    void apply_reseat_plans(std::vector<ReseatPlan>& plans);
    void apply_reseat_plans(const std::vector<ReseatPlan>& plans) {
        std::vector<ReseatPlan> applied = plans;
        apply_reseat_plans(applied);
    }
    // Copies of these images' records without their labels: what a search
    // on another thread may read while the project goes on being used.
    std::vector<ImageEntry> records_of(
        const std::vector<std::string>& paths) const;
    // A look at the headers off the window's thread: the labelled images'
    // after a project opens, every image's after an accepted re-seat.
    void check_sizes(bool labelled_only);
    struct SizesChecked {
        std::vector<std::string> paths;     // files that differ from the record
        bool labelled_only = true;
    };
    std::optional<SizesChecked> take_sizes_checked();
    // Unlabelled images whose files, read for the first time, turned out
    // not to match their records: nothing to move and nothing to ask, the
    // records only need bringing up to date (apply_reseat_plans).
    std::vector<std::string> take_records_behind();

    // -- the view -------------------------------------------------------------
    void zoom_to_layer(LayerId id);
    // Zoom to Layer as a panel asks for it. In Waterfall an image of the
    // run is gone to, as Space would: framed where it lies switched off,
    // the view would show an empty rectangle. Elsewhere ``show`` turns the
    // image on first.
    void zoom_to_layer_asked(LayerId id, bool show = false);
    void zoom_to_world(const Rect& bounds);
    // ``size_m`` across on the ground; ``layer`` when the place is on one.
    void zoom_to_point(double lon, double lat, double size_m = 10.0,
                       LayerId layer = kNoLayer);
    // A layer's data rectangle was measured: frame it, if a zoom to that
    // layer is waiting on it and nothing has moved the view since.
    void layer_framed(LayerId id);
    // A read of a layer's file has finished (any read, well or not, any
    // number of times): the first time, the file is checked against the
    // project's record of it. A file that differs is drawn as it is from
    // then on, and an unlabelled image's record is brought up to date
    // (take_records_behind).
    void layer_read(LayerId id) { check_record_on_read(id); }
    // The layers a cycle wants read ahead.
    const std::vector<LayerId>& warm_layers() const { return warm_; }
    // Preload Group: layers whose whole pictures are read ahead and kept
    // in memory, shown or not, until they are let go (Free Group), leave
    // the map, or the project is replaced.
    void hold_layers(const std::vector<LayerId>& ids);
    void release_layers(const std::vector<LayerId>& ids);
    const std::vector<LayerId>& held_layers() const { return held_; }

    // -- classes and descriptions --------------------------------------------
    const std::string& current_class() const { return current_class_; }
    // The user's own choice (a key, the box).
    void choose_class(std::string_view name);
    bool choose_class_number(int number);        // 1-9
    // 0 = none. The preset already in hand switches itself off.
    bool choose_description(int number);
    int description_index() const { return description_index_; }
    std::string active_description() const;
    // The Description box itself (0 = none).
    void set_description_index(int number);
    // How many labels have one of these classes: what removing them takes.
    int labels_of_classes(const std::vector<std::string>& classes) const;
    void set_classes(const std::vector<std::string>& classes);
    // The class becomes another name; an existing name merges. How many
    // labels changed.
    int rename_class(std::string_view old_name, std::string_view new_name);
    // A class renamed: before Rename Class makes the change, and after an
    // undo or redo that renamed one class in place
    // (MainWindow._rename_verdicts_after). The Model Review window's
    // verdicts follow the name before it would take them back as a class
    // the project lost.
    std::function<void(const std::string& old_name, const std::string& new_name)>
        on_class_renamed;
    void set_descriptions(const std::vector<std::string>& descriptions);
    // The presets, with the names painted in the project's masks.
    std::vector<std::string> mask_name_presets() const;
    void set_mask_names(const std::vector<std::string>& names);
    void clear_all_labels();

    // -- the user ---------------------------------------------------------------
    std::string user() const;
    void set_user(std::string_view name);

    // -- modes ------------------------------------------------------------------
    Mode mode() const { return mode_; }
    void set_mode(Mode mode);
    bool chain_link() const { return chain_active_; }
    void set_chain_link(bool active);
    void chain_new();
    // Shift+O, or the Mode menu's Object Cycle.
    // ``in_hand``: the Snippet Editor's snippet in hand, the label to
    // start from when none is under the pointer.
    void object_cycle_key(std::optional<LabelId> in_hand = std::nullopt);
    void start_object_cycle(LabelId label);
    void cycle_next();
    void cycle_prev();
    bool stops_enabled() const;
    void set_stops_enabled(bool on);
    bool link_to_stop() const;
    void set_link_to_stop(bool on);
    MarkerMode marker_mode() const { return marker_mode_; }
    void set_marker_mode(MarkerMode mode);
    LayerId cycle_shown() const { return cycle_shown_; }
    // The image whose labels are marked as its own (a cycle's).
    LayerId active_image() const { return active_image_; }
    // (position, count), counting up from 1; nullopt outside a run.
    std::optional<std::pair<int, int>> cycle_position() const;

    // -- the mouse and the keys, in the view's own pixels --------------------
    void mouse_press(int button, double x, double y, Modifiers mods);
    void mouse_release(int button, double x, double y, Modifiers mods);
    void mouse_move(double x, double y, Modifiers mods);
    void mouse_leave();
    void wheel(double x, double y, double notches);
    // Escape: ends whichever gesture is waiting. True when it ended one.
    bool escape();
    // A pending gesture, for the cursor and the mode indicator.
    bool link_pending() const { return link_source_ != 0; }
    bool box_link_pending() const { return box_anchor_ != 0; }
    bool move_pending() const { return move_label_ != 0; }
    LabelId highlighted() const;
    const std::set<LabelId>& chain_members() const { return chain_members_; }
    const Overlay& overlay() const { return overlay_; }
    const Readout& readout() const { return readout_; }
    // The right-click menu asked for since the last call, if any.
    std::optional<MenuRequest> take_menu();
    // A move that needs a yes first, if one is waiting.
    std::optional<MovePlan> take_move_question();
    void apply_move(const MovePlan& plan, bool keep_warning = true);
    // The question answered no.
    void cancel_move_question();
    bool warn_before_cross_image_move() const;
    void set_warn_before_cross_image_move(bool on);
    void clear_ruler();
    void clear_crosshair();

    // -- labels -----------------------------------------------------------------
    const std::vector<Marker>& markers();
    // A label's own marker (not one seen from another image), if drawn.
    const Marker* marker_of(LabelId id);
    // The label drawn at a place in the view; 0 for none.
    LabelId label_at(double sx, double sy);
    LabelId label_under_pointer();
    void remove_label(LabelId id);
    // Clean Close Labels' decision: these go, as one undo step. How many
    // went (an id the project no longer has is passed over).
    int remove_close_labels(const std::vector<LabelId>& ids);
    void link_labels(LabelId first, LabelId second);
    void unlink_label(LabelId id);
    void begin_link(LabelId source);
    void begin_box_link(LabelId anchor);
    void begin_move(LabelId id);
    void set_description(LabelId id, std::string_view text);
    void set_group_id(LabelId id, std::string_view text);
    // The label alone, or - ``whole_object`` - every label of its object.
    void set_label_class(LabelId id, std::string_view class_name,
                         bool whole_object = true);

    // -- the Snippet Editor's edits (session_snippets.cpp) -----------------------
    // Each is one undo step named as the Python app names it, with the
    // label's attribution stamped for the field when the value changed.
    //
    // These labels - and only these - take the class: the Grid's picked
    // snippets ("picked"), or the linked row's All as ("of the object").
    // A name that is not a class yet becomes one, in the same step.
    void set_labels_class(const std::vector<LabelId>& ids,
                          std::string_view class_name, std::string_view which);
    // The Single view's Move label: another place on the label's own
    // image, in its pixels - the map's move found from a pixel, one undo
    // step, nothing else on the label touched.
    void move_label_in_image(LabelId id, double pixel_x, double pixel_y);
    // A length and width the Size section measured; unset clears. One label
    // at a time; reports in one turn (a size shared to the linked labels)
    // are one step.
    void set_label_size(LabelId id, std::optional<double> length_m,
                        std::optional<double> width_m);
    // The label's full new mask list. A mask unchanged since last time
    // keeps its author; a new or repainted one is the current user's.
    void set_label_masks(LabelId id, const Json& masks);
    // A drawn, carried or cleared heading. Reports in one turn (a heading
    // carried to the linked labels) are one step.
    void set_label_orientation(LabelId id, std::optional<double> px_rad,
                               std::optional<double> deg, bool derived);
    // "" clears; anything that is not a review status is ignored.
    void set_label_review(LabelId id, std::string_view status);
    void set_labels_review(const std::vector<LabelId>& ids,
                           std::string_view status);
    // 1-5, or 0 to clear; anything else is ignored. A rating by hand takes
    // away the mark of a suggested one.
    void set_label_confidence(LabelId id, int value);
    void set_labels_confidence(const std::vector<LabelId>& ids, int value);
    // Suggest Confidence Ratings' Accept: each rating onto a label not
    // rated yet; those in ``corrected`` count as by hand, the rest carry
    // the mark of a suggestion. How many were accepted.
    int accept_suggested_confidence(
        const std::vector<std::pair<LabelId, int>>& ratings,
        const std::vector<LabelId>& corrected);
    // The mask name presets after a name typed in the Masks section.
    void add_mask_name(const std::vector<std::string>& names);
    // A class typed in Model Review for what its chips show.
    void add_class(std::string_view name);
    void toggle_image_of(LabelId id);
    // Show a label: its image on, the view on it.
    void reveal_label(LabelId id);
    void toggle_hard_negative(LayerId id);

    // -- undo -------------------------------------------------------------------
    bool undo();
    bool redo();

    // -- waypoints and going places ---------------------------------------------
    std::int64_t add_waypoint(double lat, double lon, std::string_view name = {});
    void go_to_waypoint(std::int64_t id);
    void rename_waypoint(std::int64_t id, std::string_view name);
    void remove_waypoint(std::int64_t id);
    // The waypoints of a file that are new here (core/waypoint_io's
    // plan_import), added as one undo step. How many were added.
    int import_waypoints(const std::vector<FoundWaypoint>& fresh,
                         const std::string& source_name);

    // Import Ground Truth's last step (core/gt_import.h): the plan's
    // labels added and those that landed on labels already here settled
    // by ``options``, as one undo step. When the policy is to ask, both
    // of every pair are kept for now and the pairs come back in
    // ``asked``, for the window that decides them: settle_imported takes
    // its answers. The status bar is left to the caller
    // (ImportOutcome::message), whose sentence an answer changes.
    struct GroundTruthImported {
        ImportOutcome outcome;
        std::vector<Overlap> asked;
        std::uint64_t step = 0;         // for settle_imported
    };
    GroundTruthImported import_ground_truth(const ImportPlan& plan,
                                            const std::string& source_name,
                                            const DuplicateOptions& options);
    // The answers to ``asked`` carried out, in the undo step of the
    // import that asked (``step_name``: the import's own step name).
    SettledDuplicates settle_imported(const std::vector<Overlap>& answers,
                                      std::uint64_t step,
                                      const char* step_name = kImportStepName);

    // Model Review's Import (core/review_import.h): the chips' verdicts
    // as labels, and the new labels that landed on labels already here
    // settled by ``options``, as one undo step, kReviewImportStepName.
    // As with Import Ground Truth, the pairs of an Ask policy come back in
    // ``asked`` with both of each kept, for settle_imported(answers, step,
    // kReviewImportStepName) - whose caller then names in the notes the
    // labels kept (name_kept_labels, core/review_import.h), as this does
    // for a standing answer. A label asked for beside one already there
    // is never a duplicate of it. The message ("Model review: " + the
    // result's summary + the clause) is left to the caller.
    struct ReviewImported {
        VerdictImport result;
        SettledDuplicates settled;
        std::vector<Overlap> asked;
        std::uint64_t step = 0;         // for settle_imported
    };
    ReviewImported import_model_review(const std::vector<Chip>& chips,
                                       const std::string& source,
                                       const DuplicateOptions& options);
    // Model Review opened a file and moved the project's old memory into
    // it (core/review_rules.h): the entries the file now holds go from the
    // project (drop_moved_memory), which has then changed - not an undo
    // step, as in Python (memory_moved -> _mark_unsaved). How many went.
    size_t drop_review_memory(const MigratedMemory& migrated, bool written);
    // ``width_m`` across the view on the ground; 0 = as last time.
    void go_to(double lat, double lon, double width_m = 0.0);
    double goto_width_m() const { return goto_width_m_; }
    // Where a place given by latitude and longitude is drawn.
    Point place_of(double lat, double lon) const;
    // The panel's "Show on map"; Waterfall hides them whatever it says.
    bool waypoints_shown() const { return waypoints_shown_; }
    void set_waypoints_shown(bool shown);
    bool waypoints_hidden() const {
        return scene_.stacked() || !waypoints_shown_;
    }
    // The waypoint drawn at a place in the view; 0 for none.
    std::int64_t waypoint_at(double sx, double sy) const;
    void select_layers_in_view(bool select);

    // Marker size on screen, pixels.
    static constexpr double kMarkerPixels = 10.0;
    static constexpr double kDotFactor = 0.4;
    static constexpr double kRingFactor = 1.9;
    static constexpr int kRightDragPixels = 4;
    static constexpr int kStopPixels = 192;

private:
    friend struct SessionTestAccess;

    // session.cpp
    void reset_for_project();
    void layers_from_project();
    Layer* add_layer_for(ImageEntry& image, bool visible);
    // Flag the layers whose files are not there; `opened` for the look a
    // project gets when it is opened, which goes on to find them.
    void look_for_files(std::vector<std::pair<LayerId, std::string>> to_check,
                        bool opened);
    void edited();
    void forget_layer(LayerId id);
    std::string digest() const;
    void sync_layers_with_project();

    // session_repair.cpp
    void missing_looked_for(std::vector<std::string> missing);
    void layer_relocated(const std::string& old_path,
                         const std::string& new_path);

    // session_labels.cpp
    void rebuild_markers();
    std::optional<Point> marker_place(const ImageEntry& image,
                                      const Label& label, const Layer* layer,
                                      bool& follows_image) const;
    bool record(std::string_view name, const EditScope& scope,
                const std::function<void()>& change);
    std::vector<LabelId> object_ids_of(std::initializer_list<LabelId> ids);
    void stamp(Label& label, std::string_view what);
    void after_history(const Step& step, std::string_view verb);
    struct PointOnLayer {
        double px = 0.0, py = 0.0;
        std::optional<double> lon, lat;
        bool inside = false;
    };
    void place_label(const Layer& layer, const PointOnLayer& at);
    MovePlan plan_move(LabelId id, const Layer& target,
                       const PointOnLayer& at);
    void end_gestures_without_a_label();
    void bring_into_view(LabelId id);
    void refresh_class_box();

    // session_input.cpp
    PointOnLayer point_on_layer(const Layer& layer, const Point& world) const;
    LayerId layer_at(const Point& world) const;
    bool draws_data_at(const Layer& layer, const Point& world) const;
    const Layer* move_target(LabelId id, const Point& world) const;
    void move_click(double sx, double sy);
    void update_readout(double sx, double sy);
    void show_label_menu(double sx, double sy);
    void show_map_menu(double sx, double sy);
    void ruler_begin(double sx, double sy);
    void ruler_update(double sx, double sy);
    void end_link(std::string message = {});
    void end_box_link(std::string message = {});
    void end_move(std::string message = {});
    void chain_click(LabelId id);
    void apply_box_link();

    // session_cycle.cpp
    void start_step_cycle(Mode mode, LayerId start_at = kNoLayer);
    void start_cycle();
    void start_labeled_cycle();
    void start_object_cycle_mode();
    void start_view_cycle();
    void start_waterfall(LayerId start_at);
    LayerId cycle_image() const;
    void leave_waterfall(Mode mode, LayerId focus);
    void stack_waterfall(const std::vector<LayerId>& ids);
    void unstack_waterfall();
    bool waterfall_go_to(LayerId id);
    bool repeat_starts_a_new_cycle(Mode mode) const;
    void suspend_cycle();
    std::optional<int> parked_index(const std::vector<LayerId>& layers,
                                    Mode mode);
    std::pair<const char*, const char*> cycle_scope() const;
    void show_cycle_status(const char* prefix = nullptr);
    void cycle_show(LayerId id);
    void cycle_zoom_to(LayerId id);
    const ObjectIndex& known_objects();
    bool on_data(const Layer& layer, const KnownObject& object, double x,
                 double y);
    std::vector<Stop> stops_for(LayerId id);
    std::vector<Stop> stops_as_stored(const Layer& layer);
    std::optional<double> map_metres_per_unit(const Layer& layer) const;
    double stop_floor(const Layer& layer) const;
    void go_to_stop(LayerId id = kNoLayer);
    const Stop* current_stop();
    bool classes_as_found(const KnownObject& object);
    std::optional<int> whole_view_index() const;
    bool at_whole_view() const;
    int last_stop_index() const;
    void follow_object_class(const KnownObject& object);
    void restore_own_class();
    void learn_stop_zoom();
    bool step_stop(int step);
    std::string stop_status() const;
    void link_to_stop_object(LabelId label, std::string_view image_path);
    std::vector<std::pair<LayerId, std::string>> covering_layers(
        const std::string& object_id);
    void prefetch_cycle_neighbours();
    std::vector<LayerId> labeled_layers(const std::vector<LayerId>& group);
    struct ObjectStops {
        std::vector<LayerId> layers;
        std::unordered_map<LayerId, std::optional<LabelId>> views;
        int missing = 0;
    };
    ObjectStops object_cycle_stops(const std::string& object_id);
    std::string object_cycle_title(const std::string& object_id, size_t count,
                                   int missing) const;
    bool refresh_object_cycle();
    std::optional<std::pair<std::vector<LayerId>, int>> resume_view_cycle(
        const std::vector<LayerId>& group,
        const std::unordered_set<LayerId>& on_screen);
    bool view_cycle_runs_again() const;
    void restart_from_the_top();
    void forget_cycled_layer(LayerId id);
    void settle_cycle_after_removal();
    void forget_cycle();
    void set_class_by_cycle(std::string_view name);
    void set_active_image(LayerId id);

    Settings& settings_;
    HeaderReader read_header_;
    Project project_;
    Scene scene_;
    Tree tree_;
    Camera camera_;
    EditHistory history_;
    std::filesystem::path file_;
    // The project's file as last read or written here.
    std::optional<FileSeen> file_seen_;

    Scene::DataAt data_at_;
    DataInFile data_in_file_;
    Runner runner_;
    std::mutex inbox_lock_;
    std::vector<std::function<void()>> inbox_;
    double now_ = 0.0;
    std::uint64_t revision_ = 0;

    // What was saved, and when the history was there: has anything changed?
    std::string saved_digest_;
    EditHistory::Position saved_position_{};
    // Counted up with every change to the project, undo and redo too.
    std::uint64_t edit_serial_ = 0;
    mutable std::optional<bool> unsaved_cache_;
    mutable std::uint64_t unsaved_serial_ = 0;
    bool changed_outside_history_ = false;
    std::uint64_t autosaved_serial_ = 0;
    bool recovery_warned_ = false;
    bool recovered_ = false;

    std::string status_;
    double status_until_ = 0.0;     // 0 = until replaced
    std::string notice_;
    double notice_at_ = -1e9;
    std::string group_label_;

    // Background header scan.
    struct Scan;
    std::shared_ptr<Scan> scan_;

    // The view.
    struct FrameWaiting {
        LayerId layer = kNoLayer;
        Camera camera;
    };
    std::optional<FrameWaiting> frame_waiting_;
    std::vector<LayerId> warm_;
    std::vector<LayerId> held_;

    // The Class and Description boxes.
    std::string current_class_;
    std::string own_class_;
    bool class_switched_ = false;
    int description_index_ = 0;

    // Markers.
    std::vector<Marker> markers_;
    bool markers_stale_ = true;
    std::uint64_t markers_scene_ = 0;
    std::unordered_map<std::string, Colour> ring_cache_;
    MarkerMode marker_mode_ = MarkerMode::Every;
    LayerId active_image_ = kNoLayer;
    std::unordered_map<std::string, LabelId> preferred_;

    // The mouse.
    Mode mode_ = Mode::Pan;
    Point pointer_{};
    bool pointer_inside_ = false;
    // What the readout was worked out against.
    Rect readout_view_{};
    std::uint64_t readout_scene_ = 0;
    bool pan_active_ = false;
    Point pan_last_{};
    bool right_pan_ = false;        // a right drag that may yet be a click
    bool right_moved_ = false;
    Point right_start_{};
    bool ruler_dragging_ = false;
    Point ruler_start_{};
    LabelId link_source_ = 0;
    bool chain_active_ = false;
    LabelId chain_anchor_ = 0;
    std::set<LabelId> chain_members_;
    LabelId box_anchor_ = 0;
    bool box_dragging_ = false;
    LabelId move_label_ = 0;
    Overlay overlay_;
    Readout readout_;
    std::optional<MenuRequest> menu_;
    std::uint64_t menu_serial_ = 0;
    std::optional<MovePlan> move_question_;

    // Cycles.
    std::optional<Mode> cycle_mode_;
    std::vector<LayerId> cycle_layers_;
    std::vector<LayerId> cycle_group_;
    int cycle_index_ = -1;
    bool cycle_at_end_ = false;
    std::optional<Rect> cycle_end_view_;
    int cycle_direction_ = -1;
    LayerId cycle_shown_ = kNoLayer;
    std::unordered_set<LayerId> cycle_turned_on_;
    std::map<Mode, std::pair<std::vector<LayerId>, int>> cycle_parked_;
    bool cycle_current_removed_ = false;
    std::vector<LayerId> waterfall_group_;
    std::vector<LayerId> waterfall_hid_;

    // Stops at objects other images labelled.
    std::vector<Stop> stops_;
    int stop_index_ = -1;
    std::optional<double> stop_zoom_;
    std::optional<double> stop_scale_set_;
    // (layer, object) a detour left; no object = the whole-image look.
    std::optional<std::pair<LayerId, std::optional<std::string>>> stop_resume_;
    std::optional<ObjectIndex> object_index_;
    std::uint64_t object_index_serial_ = 0;
    std::uint64_t object_index_epoch_ = 0;
    std::uint64_t project_epoch_ = 0;
    std::map<std::pair<LayerId, std::string>, bool> stop_data_;
    struct Covering {
        std::string object_id;
        double x = 0.0, y = 0.0;
        size_t layers = 0;
        std::vector<std::pair<LayerId, std::string>> found;
    };
    std::optional<Covering> covering_;

    // Object Cycle.
    std::string object_cycle_object_;
    std::optional<LabelId> object_cycle_start_;
    std::unordered_map<LayerId, std::optional<LabelId>> object_cycle_views_;

    // What the looks after a project opened found, until the window asks.
    std::optional<std::vector<std::string>> missing_found_;
    std::optional<SizesChecked> sizes_checked_;
    void check_record_on_read(LayerId id);
    void follow_file(LayerId id, const std::string& path,
                     const FileHeader& header);
    std::vector<std::string> records_behind_;
    std::unordered_set<LayerId> records_looked_at_;
    // Layers whose files are not as the project recorded them, with what
    // the files say: they are drawn by their files.
    std::unordered_map<LayerId, FileHeader> file_headers_;
    // The newest look at the sizes; an older one still running gives up.
    std::shared_ptr<std::atomic<std::uint64_t>> size_check_ =
        std::make_shared<std::atomic<std::uint64_t>>(0);

    // Waypoints and Go to Coordinates.
    bool waypoints_shown_ = true;
    double goto_width_m_ = 200.0;
};

}  // namespace geolabeller::view
