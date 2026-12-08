#pragma once

// Duplicate labels on import: the C++ counterpart of the logic in the
// Python app's app/duplicates.py (its two dialogs are not here).
//
// A label brought in - by Import Ground Truth, Combine Projects or a Model
// Review import - may land on an object the project already has a label
// for: the same image, within a few pixels. What becomes of the pair is a
// setting (File > Import Options...): keep the labels already here and drop
// the new ones, which is the default; keep the new and drop the old; keep
// both; or ask, a window listing each pair for a decision by hand. The
// neighbourhood that counts as the same object, in pixels of the image, is
// a setting too.
//
// The import adds its labels first; then every new label is paired with
// the nearest label already there on its image within the distance, and
// the decision removes one of the pair or neither - inside the import's
// undo step, so the whole of it is one thing to take back.

#include <array>
#include <functional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/project.h"

namespace geolabeller {

// What becomes of a pair: the names the setting is stored under.
inline constexpr const char* kKeepOld = "keep_old";
inline constexpr const char* kKeepNew = "keep_new";
inline constexpr const char* kKeepBoth = "keep_both";
inline constexpr const char* kAskDuplicates = "ask";

struct DuplicatePolicy {
    const char* name;
    const char* text;       // as Import Options words it
};
inline constexpr std::array<DuplicatePolicy, 4> kDuplicatePolicies{{
    {kKeepOld, "Keep the labels already here; drop the new ones"},
    {kKeepNew, "Keep the new labels; drop the ones already here"},
    {kKeepBoth, "Keep both"},
    {kAskDuplicates, "Ask: a window to decide each pair by hand"},
}};

inline constexpr const char* kDefaultDuplicatePolicy = kKeepOld;
inline constexpr double kDefaultDuplicateDistancePx = 10.0;
inline constexpr double kMaxDuplicateDistancePx = 10000.0;

// The words for a policy; the name itself when it is none of the four.
std::string duplicate_policy_text(std::string_view name);

// The Import Options settings. This logic reads no settings: whoever
// keeps them fills this in and passes it.
struct DuplicateOptions {
    std::string policy = kDefaultDuplicatePolicy;
    // Pixels of the image: labels closer than this on the same image are
    // taken for the same object.
    double distance_px = kDefaultDuplicateDistancePx;

    // As a stored setting is read: a policy that is none of the four is
    // the default, and the distance is brought within 0..10000 (the
    // default when it is no number).
    DuplicateOptions checked() const;
};

// A new label on an object already labelled: the nearest label already
// here on the same image within the distance. The labels are named by id:
// settling the pairs removes labels, and a pointer would not survive it.
struct Overlap {
    std::string image_path;
    LabelId old_id = 0;             // the label already here
    LabelId new_id = 0;             // the one just imported
    double distance = 0.0;
    std::string keep = kKeepBoth;   // the decision

    // The image's file name, for a row of the review window.
    std::string image_name() const;
};

// A place on an image, in its pixels.
struct ImagePlace {
    std::string image_path;
    double x = 0.0;
    double y = 0.0;
};

// Ids of the labels within ``distance`` of any of ``places``: what an
// import may displace, named to its undo step before it runs.
std::set<LabelId> nearby_ids(const Project& project,
                             std::span<const ImagePlace> places,
                             double distance);

// For each label whose id is in ``new_ids``, the nearest label on its
// image that is not new, when within ``distance`` pixels: images in
// project order, new labels in each image's. Of two old labels as near,
// the one in the grid square met first (columns left to right, and down
// each column), and within a square the earlier on the image. A label
// whose place on the image is no number is paired with nothing, and no
// distance at all finds nothing.
std::vector<Overlap> find_overlaps(const Project& project,
                                   std::span<const LabelId> new_ids,
                                   double distance);

// Every pair decided the same way (a policy other than Ask).
void decide_overlaps(std::vector<Overlap>& overlaps, std::string_view keep);

struct RemovedDuplicates {
    std::vector<LabelId> removed_old;   // each once, in the order removed
    std::vector<LabelId> removed_new;
};

// Remove what the decisions say.
RemovedDuplicates resolve_overlaps(Project& project,
                                   const std::vector<Overlap>& overlaps);

// A clause for the import's message; empty when there were no pairs.
std::string describe_duplicates(const std::vector<LabelId>& removed_old,
                                const std::vector<LabelId>& removed_new,
                                size_t pairs);

// The window that decides each pair by hand: it sets each overlap's keep
// and returns true, or returns false when the user gave no answer.
using AskDuplicates =
    std::function<bool(std::vector<Overlap>& overlaps,
                       const std::string& old_name,
                       const std::string& new_name)>;

struct SettledDuplicates {
    std::vector<LabelId> removed_old;
    std::vector<LabelId> removed_new;
    std::string clause;                 // describe_duplicates of the above
};

// Find the pairs and apply ``options`` - or ``ask``, when the policy is to
// ask - and remove accordingly. Without an answer both of every pair are
// kept. The options are used as given: checked() is for a stored setting.
SettledDuplicates settle_duplicates(Project& project,
                                    std::span<const LabelId> new_ids,
                                    const DuplicateOptions& options = {},
                                    const AskDuplicates& ask = {},
                                    const std::string& old_name = "Already here",
                                    const std::string& new_name = "New");

}  // namespace geolabeller
