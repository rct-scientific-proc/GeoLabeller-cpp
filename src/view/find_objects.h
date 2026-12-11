#pragma once

// Labels > Find Objects..., as a model: the Python app's FindObjectsWindow
// (app/detection/window.py) with no window and no work - what the window's
// boxes hold and are held to, the settings and the training set file kept
// for the project, the classes it may learn, and the words it says. The
// window (app/find_objects_window) draws these and runs the jobs
// (view/detection_session) on a thread of its own.
//
// The words follow the Python app's; they are tested here on their own
// (Ryan, 2026-12-09: the two apps need not match exactly).

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/detection_settings.h"
#include "core/detections.h"
#include "core/detector_model.h"
#include "core/json.h"
#include "core/project.h"
#include "core/settings.h"
#include "raster/training_set.h"
#include "view/detection_session.h"
#include "view/detection_update.h"
#include "view/tree.h"

namespace geolabeller::view::findobjects {

// The app's settings: the window's choices (Settings::to_dict as JSON
// text) and, for each project, the training set file chosen for it
// ({project path: file} as JSON text).
inline constexpr const char* kSettingsKey = "detection/settings";
inline constexpr const char* kSetsKey = "detection/training_sets";

// The work the window runs, one at a time.
enum class Job { None, Train, Scan, Load, Update, Weights };

// What the window's boxes hold, each within its box's range (held()).
struct Fields {
    double metres = 30.0;           // 0.5 .. 100000, one decimal
    int pixels = 100;               // 32 .. 512
    bool second_look = true;
    int views = 8;                  // 8, 2 or 1
    int train_share = 70;           // 1 .. 100
    int validate_share = 15;        // 0 .. 100 - train_share
    double ratio = 10.0;            // 1 .. 100, whole
    int batch = 64;                 // 8 .. 4096
    int epochs = 100;               // 1 .. 1000
    int mining = 1;                 // 0 .. 5
    double threshold = 0.5;         // 0.05 .. 0.99, two decimals

    // Each value held to its box's range and decimals, as a spin box
    // holds what it is given (an unknown number of views is 8).
    void hold();
    int test_share() const { return 100 - train_share - validate_share; }
    // "15 % test"
    std::string test_text() const;
    // The training options in a line, under the buttons that set them:
    // "split 70 / 15 / 15 · 10x negatives · batch 64 · 100 epochs · mining 1"
    std::string options_text() const;
    // What the Square drop-down shows: "30 m at 100 px"
    std::string square_text() const;
    // What the Second look drop-down shows: "Off", or its views - "8 views"
    std::string look_text() const;
};

// The views the second look may take, and how its drop-down says each.
struct ViewChoice {
    int views;
    const char* text;
};
inline constexpr ViewChoice kViewChoices[] = {
    {8, "8 views - any angle (overhead imagery)"},
    {2, "2 views - upright, and mirrored"},
    {1, "1 view - as it is"},
};

// The Classes drop-down names the classes it learns while their names are
// no longer than this, and the detector's card while no longer than that;
// longer, they are counted.
inline constexpr std::size_t kClassesFit = 24;
inline constexpr std::size_t kCardClassesFit = 40;

// -- the settings kept ---------------------------------------------------------

// What was kept (kSettingsKey), or the defaults when there is none or it
// cannot be read.
geolabeller::detection::Settings stored_settings(const Settings& app);
// Keep ``settings`` (json.dumps of to_dict).
void save_settings(Settings& app, const geolabeller::detection::Settings& settings);
// The boxes as the kept settings fill them.
Fields fields_of(const geolabeller::detection::Settings& stored);

// -- the classes -------------------------------------------------------------------

// A row of the class list: a class with kMinLabels labels can be ticked;
// one with fewer is greyed, saying how many it needs.
struct ClassRow {
    std::string name;
    std::int64_t count = 0;
    bool teachable = false;
    bool ticked = false;
    std::string text;           // "boat (12 labels)", "buoy (3 labels; needs 10)"
};
// The project's classes in class_order's order, ticked unless
// ``left_out`` names them.
std::vector<ClassRow> class_rows(const Project& project,
                                 const std::vector<std::string>& left_out);
// What the Classes drop-down shows: the classes it learns by name while
// the names fit (and ``by_name``), else how many of those that can be
// learnt - "3 of 4"; "None" with none ticked, "None yet" while no class
// has the labels to be learnt.
std::string classes_text(const std::vector<ClassRow>& rows, bool by_name = true);

// The settings the boxes and the class list say. A teachable class not
// ticked is left out; a class the kept settings left out that the list
// does not show stays left out, for later. The seed is the kept one.
geolabeller::detection::Settings settings_of(const Fields& fields, const std::vector<ClassRow>& rows,
                                const geolabeller::detection::Settings& stored);

// -- the training set file ---------------------------------------------------------

// project path -> the training set file chosen for it.
std::map<std::string, std::string> chosen_sets(const Settings& app);
// Keep ``set_path`` as the project's file ("" goes back to the default).
void choose_set(Settings& app, const std::string& project_path,
                const std::string& set_path);
// The project's file: the one chosen for it, else the default beside it
// for the square (trainingset::default_path).
std::string training_set_path(const Settings& app, const std::string& project_path,
                              double metres, int pixels);

// What the training set row says: the file's name ("(default)" after it
// unless chosen), and what it holds - or why it cannot be used.
struct SetTexts {
    std::string name;
    std::string label;
    // The file cannot be trained into as the boxes stand: it is not a
    // training set, or it holds another square.
    bool problem = false;
};
SetTexts set_texts(const Settings& app, const std::string& project_path,
                   double metres, int pixels);
// The line under Train: the training set's file and the options in use,
// or what is wrong with the file.
std::string train_line(const SetTexts& set, const Fields& fields);
// What a training set holds, in a line: "Holds 12 labels (boat 12); 150
// hard negatives (140 background, 8 mistakes, 2 ignored); split 100 / 30
// / 32; 4.2 MB."
std::string describe_held(const raster::trainingset::FileInfo& info);
// What an update did, in a sentence (no full stop): "Added 15 labels, 150
// background; 2 no longer right set aside".
std::string describe_applied(const view::detection::Applied& applied);

// -- the detector -----------------------------------------------------------------------

// What the square is on the labelled images, and what the labels'
// measured lengths suggest for it ("" when neither is known).
std::string hint(const Project& project, double metres, int pixels);

// Where the detector stands: the project is not saved yet (nowhere to keep
// one), none is trained, one is trained on the labels and settings as they
// are, or the labels or settings have changed since.
enum class DetectorState { Unsaved, Untrained, Trained, OutOfDate };

// One of the test split's scores, as the card shows it: "Average
// precision" "0.93", "Found" "94%"; "-" where the file has none.
struct ScoreFigure {
    std::string name;
    std::string value;
    const char* tip = "";
};
// A class's scores on the test split: its labels there, the share found,
// and the share of what was called this class that was.
struct ClassFigures {
    std::string name;
    std::string labels;
    std::string found;
    std::string precision;
};

// The window's detector card: its state, when and on what it was trained,
// what to do next, and how it scored on the test split.
struct DetectorCard {
    DetectorState state = DetectorState::Untrained;
    std::string headline;       // "Trained", "Out of date", "Not trained yet", "Not saved"
    std::string when;           // "2026-12-09 10:00 UTC"
    // "12 labels from 1 image · boat · 10 m square at 64 px · second look"
    std::string details;
    // Its classes' names, where details only counts them (kCardClassesFit).
    std::string class_names;
    std::string note;           // what to do next, or ""
    // "Test split: 90 labels and 900 hard negatives, proposing at 0.50"
    std::string scored_on;
    std::vector<ScoreFigure> figures;
    std::vector<ClassFigures> classes;      // with two classes or more
};
// The card for ``model`` (none: nullptr). A file's scores are read as
// they are: a figure it lacks is "-", never an error.
DetectorCard detector_card(const geolabeller::detection::DetectorModel* model, bool saved,
                           bool changed);
// The labels or settings have changed since ``model`` was trained.
bool labels_changed(const geolabeller::detection::DetectorModel& model, const Project& project,
                    const geolabeller::detection::Settings& settings, const geolabeller::detection::Notes& notes);

// -- the group to look in -----------------------------------------------------------------

// Step 3's Group drop-down (2026-12-11, Ryan: "a drop down that shows the
// tree level groups and the user selects one there"): the Layers tree's
// groups in a list, one of them chosen, and Find Objects looking in it.
//
// It names the chosen group by its path in the tree while the path is no
// longer than this; its list shows this many rows, more scroll.
inline constexpr std::size_t kGroupFit = 28;
inline constexpr std::size_t kGroupRows = 10;
inline constexpr const char* kNoGroup = "Choose a group";

// What the drop-down shows: kNoGroup with none chosen; the group by its
// path in the tree while that fits; else by its name - after dots where
// it is inside another - cut in the middle where the name alone is too
// long (a folder's name often ends in what tells it from the next).
std::string group_text(const Tree::GroupRow* row);
// A group's images, in its row of the list: "12 images", "no images".
std::string images_text(int count);
// The group at ``path`` as the tree has it now: nullopt when it is gone,
// or holds no images (one that cannot be chosen).
std::optional<Tree::GroupRow> group_row(const Tree& tree, const std::string& path);
// What the drop-down opens at: the group selected in the Layers panel -
// what a run looked in before there was a list - or the tree's only group
// with images; else none, to be chosen.
std::optional<Tree::GroupRow> start_group(const Tree& tree);
// The project's images under a group, its groups' included, top to bottom.
std::vector<const ImageEntry*> group_images(const Tree& tree, const Scene& scene,
                                            const Project& project, const TreeNode* group);
// What Find Objects says when it cannot run.
inline constexpr const char* kChooseGroup = "Choose the group to look in first.";
std::string group_gone_text(const std::string& path);
std::string group_empty_text(const std::string& path);

// -- what a training or an update starts from --------------------------------------------

struct Gathered {
    view::detection::Facts facts;
    std::vector<std::string> classes;
    std::string set_path;
};
// What a training or an update reads, or why it cannot (``refusal``).
struct Gather {
    std::optional<Gathered> gathered;
    std::string refusal;
};
Gather gather(const Project& project, const geolabeller::detection::Settings& settings,
              const geolabeller::detection::Notes& notes, const std::string& set_path);

// -- the words of the work ---------------------------------------------------------------

std::string training_text(size_t images, std::int64_t no_ground);
std::string trained_text(double seconds, const std::string& kept_as,
                         const view::detection::Applied& applied, std::int64_t mined);
std::string updated_text(double seconds, const view::detection::Applied& applied);
// The name Save Weights... offers: "<project>-<metres>m-<pixels>px.h5"
// beside the project.
std::string weights_path(const std::string& project_path, double metres, std::int64_t pixels);
std::string loaded_weights_text(const std::string& picked_name,
                                const geolabeller::detection::DetectorModel& model,
                                const std::string& kept_as);
std::string nothing_to_look_at(const std::string& what, std::int64_t no_ground);
std::string looking_at(size_t images, const std::string& what);
std::string ran_text(const geolabeller::detection::ScanResult& result, const geolabeller::detection::Written& written,
                     std::int64_t no_ground);
// A job's failure, said with what it was: "Training: Stopped."
std::string failed_text(Job job, const std::string& why);
// What a run's proposals file says of the detector that found them.
Json run_meta(const geolabeller::detection::DetectorModel& model, double threshold);

}  // namespace geolabeller::view::findobjects
