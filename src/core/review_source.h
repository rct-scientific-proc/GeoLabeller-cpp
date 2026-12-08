#pragma once

// The model team's file of mistakes, read and matched onto the project.
// The C++ counterpart of the Python app's app/model_review/source.py.
//
// The file: a JSON list, one record per chip -
//
//     {"image": "survey_03.tif", "image_width": 8192, "image_height": 6144,
//      "x": 1812.4, "y": 640.9, "class": "vessel", "score": 0.97}
//
// ``image`` is the file's name, in any directory or none: it is matched to
// the project's images by name. ``x`` and ``y`` are the chip's centre in
// decimal pixels of an image ``image_width`` by ``image_height``; the
// project's image may be the same picture at another resolution, and the
// centre is scaled across by the ratio of the sizes. Without a stated
// size the centre is taken at the image's own. ``class`` is what the model
// called it, ``score`` how sure it was, 0..1. A few spellings are accepted
// for a field (``file`` for ``image``, ``confidence`` for ``score``, ...)
// and a {"chips": [...]} wrapper is read like the bare list.
//
// What is kept and what is not:
//   - a record whose class is not one of the project's classes is dropped;
//   - a record whose image is not in the project is rejected; the rest of
//     the file still loads;
//   - a name the project holds twice (the same file in two groups) is
//     matched by the longest shared folder tail when the record gives a
//     directory, and rejected as ambiguous when it does not.

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/json.h"
#include "core/project.h"
#include "core/review_ledger.h"

namespace geolabeller {

// The spellings a field may have, first found first (source.py's _*_KEYS).
inline constexpr std::array<const char*, 5> kReviewImageKeys = {
    "image", "file", "filename", "path", "image_path"};
inline constexpr std::array<const char*, 4> kReviewXKeys = {
    "x", "pixel_x", "col", "column"};
inline constexpr std::array<const char*, 3> kReviewYKeys = {
    "y", "pixel_y", "row"};
inline constexpr std::array<const char*, 3> kReviewWidthKeys = {
    "image_width", "width", "w"};
inline constexpr std::array<const char*, 3> kReviewHeightKeys = {
    "image_height", "height", "h"};
inline constexpr std::array<const char*, 5> kReviewClassKeys = {
    "class", "predicted", "class_name", "label", "prediction"};
inline constexpr std::array<const char*, 5> kReviewScoreKeys = {
    "score", "confidence", "probability", "prob", "p"};
// What the file says of the chip in words: the first of these holding a
// non-empty string - a null or empty one does not hide a later key.
inline constexpr std::array<const char*, 4> kReviewDescriptionKeys = {
    "description", "note", "comment", "reason"};
// The names a list of records may be held under in an object.
inline constexpr std::array<const char*, 5> kReviewListKeys = {
    "chips", "items", "records", "mistakes", "predictions"};

// A review file could not be read. python_type() is the name of the
// exception Python raises for it ("JSONDecodeError", "ValueError",
// "UnicodeDecodeError", "FileNotFoundError", "PermissionError", "OSError",
// "OverflowError"); what() is its text. The window says them as
// f"{type(exc).__name__}: {exc}".
class ReviewFileError : public std::runtime_error {
public:
    ReviewFileError(std::string python_type, const std::string& text)
        : std::runtime_error(text), python_type_(std::move(python_type)) {}
    const std::string& python_type() const { return python_type_; }

private:
    std::string python_type_;
};

// One chip as the file gives it.
struct Candidate {
    std::int64_t index = 0;     // its place in the file
    std::string image;          // as written: a name, or a path (stripped)
    double x = 0.0;
    double y = 0.0;
    // A stated size: a whole number above zero, or 0 for a value that
    // rounds to it, or unset. Kept as a float holding a whole number:
    // Python's int is unbounded and the value came from a float.
    std::optional<double> image_width;
    std::optional<double> image_height;
    std::string predicted;
    double score = 0.0;
    std::optional<ReviewNote> review;   // the record's note
    std::string description;            // the file's words on it

    // The file name the record gives, as Path(...).name has it on Windows.
    std::string name() const;
};

// A label within the distance of a chip (labelled.py's Near; it lives here
// beside the Chip that holds a list of them).
struct Near {
    LabelId label_id = 0;
    std::string class_name;
    double pixel_x = 0.0;
    double pixel_y = 0.0;
    double distance = 0.0;

    // "vessel, 3 px off".
    std::string describe() const;
    bool operator==(const Near&) const = default;
};

// A candidate matched onto one of the project's images.
//
// ``pixel_x`` / ``pixel_y`` is where the label will go: the file's centre
// until the user re-centres the chip on the object. ``source_x`` /
// ``source_y`` is the centre as the file gave it, which is what a note
// records and the next round is matched by.
struct Chip {
    std::int64_t key = 0;       // the candidate's index: the grid's id
    std::string image_path;     // the project's key for the image
    std::string image_name;     // its file name
    std::string group;
    double pixel_x = 0.0;       // centre at the project image's resolution
    double pixel_y = 0.0;
    std::string predicted;
    double score = 0.0;
    bool rescaled = false;      // the file stated another size
    std::optional<std::string> verdict;     // a class, kIgnore, or not yet
    std::optional<Verdict> earlier;         // the file's note: reviewed before
    bool label_gone = false;    // ...but the label it names is gone
    // Labels already on the image within the distance, nearest first - the
    // chip's own label, the note's, left out.
    std::vector<Near> near;
    // A verdict on a chip labelled already goes onto that label; this asks
    // for a new label beside it instead.
    bool as_new = false;
    int image_width = 0;        // the image's size, for the chip's frame
    int image_height = 0;
    double source_x = 0.0;      // the centre as the file gave it
    double source_y = 0.0;
    double file_x = 0.0;        // ...as written, in the file's own pixels:
    double file_y = 0.0;        // what tells its record apart
    std::string description;    // the file's words on it
    double anchor_x = 0.0;      // the centre as the project has it: its
    double anchor_y = 0.0;      // label's, else the file's
    // The label the chip is seated on, by id: a note's label is tested
    // against the note's own position when taken, and once held is
    // followed wherever the map moves it.
    std::optional<LabelId> held;

    // Has the file a note on the chip that still stands: ignored, or a
    // label that is still there.
    bool reviewed_before() const { return earlier.has_value() && !label_gone; }
    // Is there a label on the image within the distance that is not the
    // chip's own.
    bool labelled_already() const { return !reviewed_before() && !near.empty(); }
    // The nearest such label, or null.
    const Near* nearest() const { return near.empty() ? nullptr : &near.front(); }
    bool moved() const {
        return pixel_x != source_x || pixel_y != source_y;
    }
    bool moved_since_import() const {
        return pixel_x != anchor_x || pixel_y != anchor_y;
    }
    // The centre as it stands is what the project now has.
    void settle() {
        anchor_x = pixel_x;
        anchor_y = pixel_y;
    }
    // The project has the chip here - its label's place: the centre and
    // the anchor both.
    void seat(double x, double y) {
        recenter(x, y);
        settle();
    }
    // The project has the chip here, and a move staged from its old place
    // stays staged: the anchor alone.
    void anchor_at(double x, double y) {
        anchor_x = x;
        anchor_y = y;
    }
    // The project has nothing of the chip: the file's centre is the anchor
    // again, no label held. A move staged here stays.
    void unseat() {
        anchor_x = source_x;
        anchor_y = source_y;
        held.reset();
    }
    // How far the centre has been moved from the file's, in pixels.
    double offset() const;
    // Put the centre - where the label will go - here, inside the image.
    void recenter(double x, double y);
    // The centre back to where the project has it: its label's, when one
    // was imported, else the file's.
    void restore_centre() {
        pixel_x = anchor_x;
        pixel_y = anchor_y;
    }
};

// What a file came to, once matched. The counts by name are sorted by
// name, as everything that shows them sorts them.
struct MatchReport {
    std::int64_t total = 0;         // well-formed records
    std::int64_t malformed = 0;     // records that could not be read
    std::int64_t matched = 0;
    std::int64_t duplicates = 0;    // the same chip given twice in the file
    std::map<std::string, std::int64_t> unknown_class;  // class -> n
    std::map<std::string, std::int64_t> no_image;       // name -> n
    std::map<std::string, std::int64_t> ambiguous;      // name -> n
    std::map<std::string, std::int64_t> unreadable;     // name -> n

    std::int64_t rejected() const;
    std::int64_t dropped() const;
    // "12 chips matched; 3 of a class the project does not have (car);
    // ..." - word for word as the Python app says it.
    std::string summary() const;
};

// (width, height) read from the raster's header, or nullopt. The window
// passes the raster library's reader; core reads no pixels.
using ReviewSizeReader =
    std::function<std::optional<std::pair<int, int>>(const std::string& path)>;

struct ParsedCandidates {
    std::vector<Candidate> candidates;
    std::int64_t malformed = 0;
};

// parse_candidates: the chips in the decoded JSON - a list of records, or
// an object holding one under a known name. Throws ReviewFileError
// ("ValueError") for anything else, and ("OverflowError") where a note's
// label id is an infinite float.
ParsedCandidates parse_candidates(const Json& data);

// A review file's JSON, read as Python's json.load reads a file opened as
// UTF-8 text (core/python_json.h); ReviewFileError, in Python's words,
// when it cannot be opened or is not JSON.
Json load_review_file(const std::filesystem::path& path);

// read_candidates: parse_candidates of load_review_file.
ParsedCandidates read_candidates(const std::filesystem::path& path);

struct MatchedChips {
    std::vector<Chip> chips;
    MatchReport report;
};

// match_candidates: every candidate the project can take, placed on its
// image at that image's resolution. ``size_of`` reads a raster's size when
// the project did not record it; the size read is recorded on the image,
// as Add Directory would have (the project is changed). Without a reader
// such an image's chips are "unreadable".
MatchedChips match_candidates(const std::vector<Candidate>& candidates,
                              Project& project, std::int64_t malformed = 0,
                              const ReviewSizeReader& size_of = {});

// _tail_overlap: how many folder names, counted from the file inward, the
// two paths share (compared lower-cased).
int review_tail_overlap(std::string_view local_path, std::string_view given);

// called: what the file said of the chip, in a few words: "model: vessel
// 0.97".
std::string called(const Chip& chip);

// by_class: the chips by predicted class, each list from most to least
// sure (ties in the file's order), the classes in the order their surest
// chip comes.
std::vector<std::pair<std::string, std::vector<const Chip*>>> by_class(
    const std::vector<Chip>& chips);

// A file name as Path(text.replace("\\", "/")).name gives it on Windows.
std::string windows_file_name(std::string_view text);

}  // namespace geolabeller
