#pragma once

// The review memory: what the model called each chip, and what it became.
// The C++ counterpart of the Python app's app/model_review/ledger.py.
//
// Since Python 2.9.4 the memory lives in the review file itself, a note on
// each chip's record (review_outcomes.h); the project's labels say what is
// labelled (review_labelled.h). Until then it was kept in the project file
// (formats 5.0 to 5.2, top-level "model_review"), one record per verdict
// given in the Model Review window and imported. That list is still read,
// and written back, until its notes are moved into their review file as it
// is opened (3.0.0: "Keep them until moved").
//
// A chip is named by its image's FILE NAME, not its path: that is how the
// team's file names it, and it is what survives a project whose imagery
// was moved or passed to another machine. An entry also carries the
// image's group in the project, so two same-named images in two groups
// keep their own entries: a preference when several entries lie within
// reach, never a bar to matching.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/json.h"

namespace geolabeller {

using LabelId = std::int64_t;

// The verdict that is not a class: looked at, and nothing to label.
inline constexpr const char* kIgnore = "ignore";
// Two centres this close on the same image are the same chip.
inline constexpr double kDefaultTolerancePx = 8.0;
// The note on a chip's record in the review file.
inline constexpr const char* kOutcomeKey = "review";
// Every key outcome_to_dict may write: a note's other keys are another
// tool's, and a write keeps them (note_into).
inline constexpr std::array<const char*, 7> kNoteKeys = {
    "became", "label_id", "label_x", "label_y", "by", "at", "source"};

// A file's note on a chip, as outcome_from_record reads it.
struct ReviewNote {
    std::string became;                 // a class name, or kIgnore
    std::optional<LabelId> label_id;    // the label it made or took over
    std::string by;
    std::string at;
    // Where that label was when the note was written, at the project's
    // resolution: both or neither.
    std::optional<double> label_x;
    std::optional<double> label_y;
    // For a note moved in from a project's old memory, the name of the
    // review file the verdict was given in, as that memory had it (3.0.0).
    std::string source;

    bool operator==(const ReviewNote&) const = default;
};

// One reviewed chip (ledger.Verdict).
struct Verdict {
    std::string image;          // the image's file name, no directory
    double pixel_x = 0.0;       // centre, at the project image's resolution
    double pixel_y = 0.0;
    std::string predicted;      // what the model called it
    double score = 0.0;         // how sure it was
    std::string became;         // a class name, or kIgnore
    std::string source;         // the file it came from (its name)
    std::optional<LabelId> label_id;    // the label it made, when it made one
    std::string by;
    std::string at;
    std::string group;          // the image's group in the project
    // Where the label was when the note was written, at the project's
    // resolution: what tells the chip's label from a stranger's id.
    std::optional<double> label_x;
    std::optional<double> label_y;

    bool ignored() const { return became == kIgnore; }

    // Verdict.to_dict: the entry as projects of 5.0 to 5.2 stored it.
    Json to_dict() const;

    // Verdict.from_dict: a verdict read from a file, or nullopt for one
    // that cannot be. A text where a number belongs is read as float()
    // reads it; anything where text belongs as str() spells it. Throws
    // PythonOverflowError where Python raises OverflowError (a label id
    // that is an infinite float).
    static std::optional<Verdict> from_dict(const Json& data);

    bool operator==(const Verdict&) const = default;
};

// outcome_from_record: the note a file record carries, checked - "became"
// a class or kIgnore, stripped - and "label_x" / "label_y" when the note
// has both, finite; nullopt for none, or one that cannot be read. Throws
// PythonOverflowError for a label id that is an infinite float, as Python
// raises OverflowError.
std::optional<ReviewNote> outcome_from_record(const Json& record);

// outcome_to_dict: the note as written - what the chip became, the label
// it made or took over and where that label was, who and when; and, for a
// note moved in from a project's old memory, the name of the review file
// the verdict was given in (3.0.0).
Json outcome_to_dict(const Verdict& verdict);

// image_key: a file name as it is compared - the last path part,
// lower-cased as Python lower-cases, whichever OS wrote the path.
std::string image_key(std::string_view name_or_path);

// verdicts_from_project_data: the "model_review" entry of a project file,
// parsed; unreadable records are left out, and anything but a list is
// none. Throws PythonOverflowError as Verdict::from_dict does.
std::vector<Verdict> verdicts_from_project_data(const Json& data);

// How good an entry is for a chip: sorted, the best first - the chip's
// own group (0), then an entry of no group (1: from before groups were
// noted, any group's), then another group's (2); within those the same
// predicted class first, then the nearest.
struct LedgerGoodness {
    int own = 0;
    bool other_class = false;
    double distance = 0.0;

    bool operator==(const LedgerGoodness&) const = default;
    bool operator<(const LedgerGoodness& other) const;
};

struct LedgerMatch {
    LedgerGoodness goodness;
    size_t index = 0;           // the entry's place in the verdicts given
    const Verdict* verdict = nullptr;
};

// The verdicts, bucketed by image and position, so the one on a chip is
// found in constant time whatever the size of the memory (LedgerIndex).
//
// Buckets are ``tolerance`` pixels square: every centre within
// ``tolerance`` of a chip lies in its bucket or one of the eight around
// it. The verdicts are not copied: they must outlive the index.
class LedgerIndex {
public:
    explicit LedgerIndex(const std::vector<Verdict>& verdicts,
                         double tolerance = kDefaultTolerancePx);

    size_t size() const { return count_; }
    double tolerance() const { return tolerance_; }

    // Every entry within the tolerance of this chip, the best first (see
    // LedgerGoodness); entries of equal goodness in the order met:
    // buckets column by column, left to right, down each column, and a
    // bucket's entries in the order given. ``predicted`` and ``group``
    // unset are Python's None.
    std::vector<LedgerMatch> candidates(
        std::string_view image, double pixel_x, double pixel_y,
        const std::optional<std::string>& predicted = std::nullopt,
        const std::optional<std::string>& group = std::nullopt) const;

    // The best of them, or none.
    std::optional<LedgerMatch> rank(
        std::string_view image, double pixel_x, double pixel_y,
        const std::optional<std::string>& predicted = std::nullopt,
        const std::optional<std::string>& group = std::nullopt) const;

    // The earlier verdict on this chip: the same image by file name, the
    // best entry within the tolerance; null when there is none.
    const Verdict* find(
        std::string_view image, double pixel_x, double pixel_y,
        const std::optional<std::string>& predicted = std::nullopt,
        const std::optional<std::string>& group = std::nullopt) const;

    // within(): every entry within ``radius`` of this place on this image
    // - any radius, not only the tolerance (a negative one or NaN is 0) -
    // leaving out entries of another group when ``group`` is given. For a
    // detector run's carrying of notes (carry_over). As indices into the
    // verdicts, in the order Python meets them: buckets column by column,
    // left to right, down each column, a bucket's entries in the order
    // given.
    std::vector<size_t> within(
        std::string_view image, double pixel_x, double pixel_y, double radius,
        const std::optional<std::string>& group = std::nullopt) const;

private:
    struct Bucket {
        std::string image;
        std::int64_t column = 0;
        std::int64_t row = 0;
        bool operator==(const Bucket&) const = default;
    };
    struct BucketHash {
        size_t operator()(const Bucket& bucket) const noexcept;
    };

    const std::vector<Verdict>* verdicts_;
    double tolerance_;
    double cell_;
    size_t count_ = 0;
    std::unordered_map<Bucket, std::vector<size_t>, BucketHash> buckets_;
};

// find_verdict: one lookup; for many, build a LedgerIndex once.
const Verdict* find_verdict(
    const std::vector<Verdict>& verdicts, std::string_view image,
    double pixel_x, double pixel_y, double tolerance = kDefaultTolerancePx,
    const std::optional<std::string>& predicted = std::nullopt,
    const std::optional<std::string>& group = std::nullopt);

// A whole number of grid squares as an integer, for a value that came out
// of python_floordiv. Python's are unbounded; here one past any image a
// file could hold stays put, with room left to step to the square beside
// it, and NaN is square 0.
std::int64_t review_square(double whole);

}  // namespace geolabeller
