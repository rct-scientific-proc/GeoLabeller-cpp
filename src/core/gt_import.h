#pragma once

// Import Ground Truth: another machine's labels, onto this machine's
// images. The logic of the Python app's app/gt_import.py and of the menu
// action around it. Its preview window is not here; every sentence the
// window and the action show is.
//
// A GT file (Export > Ground Truth, or any project file) records each
// image by its absolute path on the machine that wrote it. Here the same
// GeoTIFFs live somewhere else and were loaded with Add Directory.
// Importing finds each GT image among the images of this project and adds
// its labels there.
//
// Matching follows Locate Missing Images' rule (relocate.h), for the same
// reason - a wrong match would put every label on the wrong image:
//
// - by file name, compared without regard to case, each path read by the
//   rules of the system that wrote it;
// - verified: the size and CRS the GT recorded must agree with this
//   project's image wherever both recorded them - except that an image of
//   another size is taken to be the same picture at another resolution.
//   Only a different CRS still makes that a different file;
// - of several verified candidates one of the GT's own size is preferred
//   to one at another resolution; then the longest shared folder tail
//   wins, and a tie matches nothing;
// - one image here claimed by two GT images: neither is matched.
//
// Labels for an image at another resolution go across by ground position
// where both images are georeferenced, otherwise by the same fraction of
// the width and height; without their masks, which are the other image's
// pixels; with everything else. The pixel angle of a heading changes only
// when the two axes scale differently.
//
// Merging adds and never overwrites: a label already here (the same
// unique_id, wherever it sits) is skipped; new labels get fresh ids and
// keep their object ids; the classes they use are added in the GT's
// order; description and mask-name presets are merged; an image's
// hard-negative flag and location tag are taken only where this project's
// image has none; waypoints are not imported.
//
// The window does, around the preview:
//
//     ImportPlan plan = plan_import(project, gt, read_header);
//     // ... the preview: import_summary, import_rows, can_import ...
//     ImportOutcome outcome;
//     history.edit(project, kImportStepName, import_edit_scope(plan), [&] {
//         outcome = import_ground_truth(project, plan, source_name,
//                                       options, ask, read_header);
//     });
//     // ... outcome.message on the status bar ...

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "core/duplicates.h"
#include "core/file_header.h"
#include "core/history.h"
#include "core/project.h"

namespace geolabeller {

// -- matching ------------------------------------------------------------------

enum class MatchStatus {
    Matched,
    NotLoaded,
    Mismatch,       // the same name here, but not the same image
    Ambiguous,
};

// As the preview words a status: "Found", "Not loaded here", "Different
// file", "Ambiguous".
const char* match_status_text(MatchStatus status);
// What the preview calls a match at another resolution (its status is
// still Matched).
inline constexpr const char* kFoundOtherResolution = "Found, other resolution";

struct ImageSize {
    int width = 0;
    int height = 0;
    bool operator==(const ImageSize&) const = default;
};

// Where one GT image's labels will go, if anywhere.
struct ImageMatch {
    // Its path as the GT recorded it, which is also what names it in the
    // GT project.
    std::string gt_path;
    size_t labels = 0;              // labels it carries
    MatchStatus status = MatchStatus::NotLoaded;
    std::optional<std::string> local_path;      // set when Matched
    std::string note;               // why not, otherwise
    size_t new_labels = 0;          // of ``labels``, those not already here
    // The image here is the GT's at another resolution: the size of each.
    // Both unset for the same file.
    std::optional<ImageSize> gt_size;
    std::optional<ImageSize> local_size;
    size_t masks_left_out = 0;      // on its new labels, when rescaled

    bool rescaled() const { return gt_size.has_value(); }
    // How many of this image's pixels one GT pixel covers, across.
    double scale() const;
    // The file's name, read by the rules of the system that wrote the path.
    std::string name() const;
};

// What an import would do, worked out before anything changes. It points
// at the GT project, which must outlive it.
struct ImportPlan {
    const Project* gt = nullptr;
    std::vector<ImageMatch> matches;        // one per GT image, in its order

    std::vector<const ImageMatch*> matched() const;
    size_t new_labels() const;
    size_t duplicate_labels() const;
    size_t left_out_labels() const;
    // Matched images that are at another resolution here.
    std::vector<const ImageMatch*> rescaled() const;
    size_t masks_left_out() const;
    // Matched images that would gain a flag or a location tag.
    size_t image_updates(const Project& current) const;
};

// Match every GT image to an image of ``current``. Changes nothing.
// ``read_header`` is asked only about an image here that has no size and
// no CRS on record; without a reader no such file can be read.
ImportPlan plan_import(const Project& current, const Project& gt,
                       const HeaderReader& read_header = {});

// -- merging --------------------------------------------------------------------

struct ImportResult {
    size_t images = 0;              // matched images
    size_t labels_added = 0;
    size_t duplicates = 0;          // labels already here, skipped
    size_t left_out = 0;            // labels on images not matched
    std::vector<std::string> classes_added;
    size_t rescaled_images = 0;     // matched at another resolution
    size_t masks_left_out = 0;      // painted at the GT's resolution
    std::vector<LabelId> label_ids;         // the labels added, in order

    // What else changed, for whoever redraws: the images whose record
    // gained a flag, a location, or the size and georeferencing read from
    // the file; and whether the preset lists differ from before. (The
    // Python app's result has none of these three.)
    std::vector<std::string> images_changed;
    bool descriptions_changed = false;
    bool mask_names_changed = false;
};

// Add the plan's labels to ``current``. The GT is left as it was. A match
// whose image is no longer in either project is passed over and counted
// nowhere. ``read_header`` as for plan_import: an image matched on what
// its file says is given that size and georeferencing.
ImportResult apply_import(Project& current, const ImportPlan& plan,
                          const HeaderReader& read_header = {});

// What the import may change, for EditHistory::edit: every label (settling
// duplicates may remove ones already here), the matched images' records,
// and the class, description and mask-name lists.
EditScope import_edit_scope(const ImportPlan& plan);

struct ImportOutcome {
    ImportResult result;
    SettledDuplicates duplicates;
    std::string message;            // for the status bar
};

// The whole action after the preview: the labels added, then those that
// landed on labels already here settled by ``options`` (File > Import
// Options...; ``ask`` when the policy is to ask), and the status message.
// ``source_name`` is the GT file's name.
ImportOutcome import_ground_truth(Project& current, const ImportPlan& plan,
                                  const std::string& source_name,
                                  const DuplicateOptions& options = {},
                                  const AskDuplicates& ask = {},
                                  const HeaderReader& read_header = {});

// -- what the action and its preview say ----------------------------------------

inline constexpr const char* kImportTitle = "Import Ground Truth";
// The undo step's name.
inline constexpr const char* kImportStepName = "Import ground truth";
inline constexpr const char* kImportFileFilter =
    "Ground Truth or Project (*.json *.geolabel);;All Files (*)";
// The preview's accept button, enabled when can_import.
inline constexpr const char* kImportButton = "Import";
inline constexpr std::array<const char*, 4> kImportColumns{
    "Image", "Result", "Labels", "Here / why not"};

// The project has no images to match against.
std::string import_no_images_text();
// The file could not be read; ``why`` is the reader's own sentence.
std::string import_unreadable_text(const std::string& source_name,
                                   const std::string& why);
// The file was read and carries no label.
std::string import_no_labels_text(const std::string& source_name);

// The preview's paragraph, one sentence a line.
std::string import_summary(const ImportPlan& plan,
                           const std::string& source_name);

// One row of the preview per GT image, in the plan's order.
struct ImportRow {
    std::string image;
    std::string result;
    std::string labels;
    std::string where;              // also that cell's tooltip
    std::string image_tooltip;
    bool operator==(const ImportRow&) const = default;
};
std::vector<ImportRow> import_rows(const ImportPlan& plan);

// Is there anything to import: a new label, or an image that would gain a
// flag or a location tag?
bool can_import(const ImportPlan& plan, const Project& current);

// The status message; ``duplicates_clause`` is SettledDuplicates::clause.
std::string import_message(const ImportResult& result,
                           const std::string& source_name,
                           const std::string& duplicates_clause = {});

}  // namespace geolabeller
