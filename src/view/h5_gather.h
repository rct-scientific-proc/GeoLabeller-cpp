#pragma once

// Export > HDF5 Dataset, the main window's part (the Python app's
// MainWindow._export_h5 and the helpers round it): what the dialog is
// told about the layers, how its two scope axes become one request per
// image, what an export remembers for the next dialog, and what is said
// when it ends. Pure functions of the project and of the layers loaded;
// the dialog itself and the thread are the window's.
//
// The flow, as the Python app runs it:
//   1. h5_refusal(): a class named hard_negative, or no layers, stops it
//      before the dialog opens.
//   2. The dialog opens with h5_counts(), h5_selection() (an export opened
//      on linked objects) and the last export's memory; it shows
//      h5_estimate() as its settings change.
//   3. h5_prepare() turns its options into the images, the run's options
//      and the memory for the next dialog - or says there is nothing in
//      the scope chosen.
//   4. raster::run_h5_export() on a thread, h5_progress_text() as it goes,
//      h5_finished_message() when it is done.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/project.h"
#include "core/settings.h"
#include "raster/h5_export.h"
#include "raster/h5_plan.h"

namespace geolabeller::view {

class Scene;

// One loaded layer as the export sees it.
struct LayerInfo {
    std::string path;
    bool visible = false;
};

// The layers loaded, in the order they were added, with whether each is
// shown. A layer whose file was missing is not loaded as far as the export
// is concerned (the Python app never made a layer of it).
std::vector<LayerInfo> h5_layer_infos(const Scene& scene);

// -- what the dialog is told ----------------------------------------------------

// The labels of ``path`` the export can use: of a class the project has,
// and not rejected in review. Copies.
std::vector<Label> h5_labels_for(const Project& project,
                                 const std::string& path);

// How many labels on these images were left out for being rejected in
// review (those of a class the project no longer has are not counted).
std::int64_t h5_rejected_on(const Project& project,
                            const std::vector<std::string>& paths);

// How many loaded images each scope option covers, and how many labelled
// images are not loaded at all (their labels cannot be written).
struct H5Counts {
    std::int64_t unloaded_labelled = 0;
    std::int64_t all = 0;
    std::int64_t visible = 0;
    std::int64_t labelled_all = 0;
    std::int64_t labelled_visible = 0;
    std::int64_t flagged_all = 0;
    std::int64_t flagged_visible = 0;
};
H5Counts h5_counts(const Project& project,
                   const std::vector<LayerInfo>& layers);

// The linked objects an export was opened on: the images they were
// labelled in (loaded, of those shown, and not loaded) and how their
// labels are classed, in the order the classes are first met.
struct H5Selection {
    std::vector<std::string> ids;
    std::int64_t instances = 0;
    std::int64_t instances_visible = 0;
    std::int64_t instances_unloaded = 0;
    std::vector<std::pair<std::string, std::int64_t>> classes;
};
// nullopt for no ids: the whole-project export.
std::optional<H5Selection> h5_selection(
    const Project& project, const std::vector<LayerInfo>& layers,
    const std::vector<std::string>& object_ids);

// The two scope axes as one request per image (raster::kExamples*,
// raster::kNegatives*): which labels each image gives as examples, and
// whether the hard-negative window slides over it. Every image taking
// part carries all its labels as ``protect``. Images that give nothing are
// left out.
std::vector<raster::ExportImage> h5_images_for(
    const Project& project, const std::vector<LayerInfo>& layers,
    const std::string& examples_scope, const std::string& negatives_scope,
    const std::vector<std::string>& object_ids);

// What the dialog's options would write, without a file read; nullopt
// when it cannot be worked out (the dialog then shows nothing).
std::optional<raster::Estimate> h5_estimate(
    const Project& project, const std::vector<LayerInfo>& layers,
    const raster::H5Options& options);

// -- before and after the dialog ------------------------------------------------

inline constexpr const char* kH5Title = "HDF5 Export";
inline constexpr const char* kH5DialogTitle = "Export HDF5 Dataset";
inline constexpr const char* kH5NoLayers = "No layers are loaded to export.";
inline constexpr const char* kH5NoImages = "No images in the selected scope.";

// A message box: its words, and whether it is a warning (else
// information).
struct H5Notice {
    std::string text;
    bool warning = false;
    bool empty() const { return text.empty(); }
};

// Why the export cannot start before the dialog opens: a class named
// hard_negative (a warning), or no layers loaded; empty when it can.
H5Notice h5_refusal(const Project& project,
                    const std::vector<LayerInfo>& layers);

// What one export leaves for the next dialog to open with (Python's
// _h5_last_options), kept in the settings under kH5LastOptionsKey so a
// restart remembers it too (3.0.0; it was kept for the session only). An
// export opened on linked objects leaves the three scope settings as the
// last whole-project export left them - unset when there was none - so
// the next whole-project dialog does not open on "this object, no
// negatives".
struct H5Remembered {
    // Every option of the export, but its examples_scope, negatives_scope
    // and split_negatives are not read: the three below stand for them.
    raster::H5Options options;
    std::string out_path;
    std::optional<std::string> examples_scope;
    std::optional<std::string> negatives_scope;
    std::optional<bool> split_negatives;
};

// The settings key the memory is kept under: the Python app's, so the
// settings import brings it across.
inline constexpr const char* kH5LastOptionsKey = "h5_export/last_options";

// The memory as the text kept in the settings: a JSON object in the
// Python app's keys, spelt as its json.dumps spells it.
std::string h5_remembered_text(const H5Remembered& remembered);

// The memory a stored text holds (Python's parse_last_options): each
// option of the type the dialog takes, anything else - text that is no
// JSON object, a key not known, a value of the wrong type - left out, and
// an option left out takes the dialog's own default (H5Options'). nullopt
// when the text holds no option at all.
std::optional<H5Remembered> h5_remembered_from_text(const std::string& text);

// The memory ``settings`` keep (Python's load_last_options), and keeping
// one there (save_last_options).
std::optional<H5Remembered> h5_remembered_in(const Settings& settings);
void h5_remember(Settings& settings, const H5Remembered& remembered);

// The export the dialog's Export starts.
struct H5Start {
    // kH5NoImages when the scopes chose no image: nothing else is filled
    // in, and the memory is left as it was.
    std::string refusal;
    std::vector<raster::ExportImage> images;
    // The dialog's options with the file's class list added: the
    // project's classes, hard_negative last.
    raster::H5Options options;
    // Labels rejected in review on the images exported, for the message
    // at the end.
    std::int64_t rejected = 0;
    H5Remembered remembered;
};

// ``options`` and ``out_path`` as the dialog gives them; ``object_ids``
// non-empty when the dialog was opened on linked objects; ``previous`` the
// last export's memory, if any.
H5Start h5_prepare(const Project& project,
                   const std::vector<LayerInfo>& layers,
                   const raster::H5Options& options,
                   const std::string& out_path,
                   const std::vector<std::string>& object_ids,
                   const std::optional<H5Remembered>& previous);

// -- while it runs, and after ---------------------------------------------------

inline constexpr const char* kH5ProgressTitle = "Exporting HDF5 Dataset";
inline constexpr const char* kH5Preparing = "Preparing HDF5 export...";

// "Image 3/10  (1,234 snippets so far)" for image ``index`` (0-based).
std::string h5_progress_text(int index, int total, std::int64_t samples);

// (path, why) pairs as the finished message lists them: a line each for
// the first ``limit``, then how many more there were (Python's
// listed_problems; it used to stop at five with no word of the rest).
inline constexpr size_t kH5ListedProblems = 5;
std::string h5_listed_problems(
    const std::vector<std::pair<std::string, std::string>>& problems,
    size_t limit = kH5ListedProblems);

// The message box at the end and the status bar's note ("" for none):
// what was written, cancelled or not, the windows held back, the
// rejected labels left out, the negatives' split, the classes the file
// gained or dropped, the unreadable masks of labels not exported that
// were left out, and the image errors (a warning when there are either).
struct H5Finished {
    H5Notice notice;
    std::string status;
};
H5Finished h5_finished_message(const raster::H5ExportResult& result,
                               std::int64_t rejected);

}  // namespace geolabeller::view
