#pragma once

// The review file as the memory: what each chip became, written back into
// the model team's file on the chip's own record, under "review". The C++
// counterpart of the Python app's app/model_review/outcomes.py.
//
//     {"image": "survey_03.tif", "x": 1812.4, "y": 640.9, "class": "vessel",
//      "score": 0.97,
//      "review": {"became": "vessel", "label_id": 12,
//                 "label_x": 1820.0, "label_y": 644.5,
//                 "by": "Ryan", "at": "2026-10-27T10:00:00Z"}}
//
// "became" is a class name, or "ignore". "label_x" / "label_y" is where
// the label was when the note was written, in pixels at the project's
// resolution. The file is rewritten whole and atomically with every other
// field as it was - member order, other tools' keys, and every key of
// another tool's inside a note - so the model team's file stays theirs
// with a note per chip. It is written exactly as the Python app writes it
// (json.dump(data, indent=1, ensure_ascii=False) in a text-mode file on
// Windows): a file the two apps take turns on does not change but for the
// notes.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/json.h"
#include "core/review_ledger.h"
#include "core/review_source.h"

namespace geolabeller {

// What to write: record index -> the note's verdict, or nullopt to take a
// note away. In the order given; each index once (a Python dict).
using ReviewNotes = std::vector<std::pair<std::int64_t, std::optional<Verdict>>>;

// The chip's record as it was opened: its image's file name, x and y as
// the file wrote them, and the class the model called it.
struct RecordAnchor {
    std::string image;
    double x = 0.0;
    double y = 0.0;
    std::string predicted;
};

// _records_of: the list of records inside the decoded JSON - the list
// itself, so a change to a record is a change to ``data``. Throws
// ReviewFileError ("ValueError") as parse_candidates does.
Json& records_of(Json& data);

// note_into: the verdict's note onto the record, merged into the note it
// has: the keys GeoLabeller writes are set, or taken away where the
// verdict has none; any other key inside "review" is kept, in its place.
void note_into(Json& record, const Verdict& verdict);

// _same_record: is the record the chip's - its image the note's, by file
// name, and, with the chip's record as opened in hand (``anchor``), at the
// same spot (half a pixel) and of the same class. Without an anchor the
// image is all there is to check; without an image, not even that.
bool same_record(const Json& record, const std::optional<std::string>& image,
                 const RecordAnchor* anchor);

// write_outcomes: ``notes`` into the file at ``path``, every other field
// kept, atomically - a temporary file beside it ("<name>.tmp") renamed over
// it, and removed if the write failed: the file is whole or untouched.
// Returns how many records changed; nothing is written when none did. A
// record that is no longer the chip's (the file replaced since it was
// opened) takes no note; its index goes into ``misplaced`` when given.
//
// The file is read as Python's json.load reads it; ReviewFileError when it
// cannot be read or is not a list of chips; std::runtime_error when it
// cannot be written.
std::int64_t write_outcomes(
    const std::filesystem::path& path, const ReviewNotes& notes,
    std::vector<std::int64_t>* misplaced = nullptr,
    const std::unordered_map<std::int64_t, RecordAnchor>& anchors = {});

// The file's bytes as write_outcomes writes ``data``: Python's json.dump
// with indent=1 and ensure_ascii=False, each "\n" written as "\r\n" (the
// text-mode write on Windows).
std::string outcome_file_bytes(const Json& data);

// ``bytes`` as the whole of the file at ``path``, atomically: written to
// "<name>.tmp" beside it, then put in its place (os.replace); the
// temporary file is removed if that failed. ReviewFileError
// ("PermissionError", "OSError") in Python's words when it cannot be.
void write_file_whole(const std::filesystem::path& path,
                      const std::string& bytes);

// -- what a detector run keeps of the file it replaces --------------------------
//
// A detector's proposals file (core/detections.h) is a file of chips like
// any other, and gets the same notes. A new run carries the old file's
// notes onto the proposals it finds again (carry_over) and keeps the rest
// of what the file remembers (keep_earlier): Find Candidates' rule
// (Python 2.9.4-2.10.2), restored with the detector.

// read_records: the file's records as they are, and the notes among them
// as Verdicts at the file's own coordinates, by the record's place in the
// list (in the file's order).
struct FileRecords {
    std::vector<Json> records;
    std::vector<std::pair<std::int64_t, Verdict>> notes;

    // notes.get(index): the note of the record at ``index``, or null.
    const Verdict* note_at(std::int64_t index) const;
};

// A missing file, one that is not JSON or not UTF-8, or one that is not a
// file of chips reads as no records and no notes; one that is there and
// cannot be opened (a folder, no rights) throws ReviewFileError
// ("PermissionError", "OSError"): to its writer it must not pass for
// empty. With ``strict``, one that is there and is not a file of chips
// (not UTF-8, not JSON, no list of chips, a note that cannot be read)
// throws NotAFileOfChips: a detector run keeps it aside rather than write
// over it.
class NotAFileOfChips : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
FileRecords read_records(const std::filesystem::path& path, bool strict = false);

// os.replace(source, target): MoveFileExW with MOVEFILE_REPLACE_EXISTING,
// as Python calls it; ReviewFileError ("PermissionError", "OSError") in
// Python's words when it fails.
void replace_file_or_throw(const std::filesystem::path& source,
                           const std::filesystem::path& target);

// verdict_of: the Verdict a record's note makes, placed at (pixel_x,
// pixel_y) on ``image``. The candidate must have a note.
Verdict verdict_of(const Candidate& candidate, double pixel_x, double pixel_y,
                   const std::string& image, const std::string& group);

// carry_over: each of ``records`` (objects with image, x, y) given the note
// of the nearest of ``previous`` within reach on the same image - the
// tolerance, or half the record's "size_px" if that is more - each note
// once; how many got one. A record written with its note already takes
// the nearest note in reach first, merged in (note_into). The indices of
// the notes that went to a record go into ``found_again`` when given. A
// record that is not an object is passed by; std::invalid_argument for
// one without a number at "x" or "y".
std::int64_t carry_over(std::vector<Json>& records,
                        const std::vector<Verdict>& previous, double tolerance,
                        std::vector<size_t>* found_again = nullptr);

// _named_among: which of ``paths`` (the project's images) a record names
// by what it writes - the path itself (separators and letter case aside),
// else by file name, among several of one name by the longest shared
// folder tail; none when that does not tell them apart. Each spelling is
// worked out once.
class ImageNamer {
public:
    explicit ImageNamer(const std::vector<std::string>& paths);
    std::optional<std::string> operator()(const std::string& written);

private:
    std::vector<std::pair<std::string, std::string>> exact_;  // spelled, path
    std::unordered_map<std::string, size_t> exact_at_;
    std::unordered_map<std::string, std::vector<std::string>> by_name_;
    std::unordered_map<std::string, std::optional<std::string>> known_;
};

// keep_earlier's answer: the earlier records to write after the run's own,
// in the file's order; how many are answers not found again, and how many
// lie on images the run did not look at.
struct KeptRecords {
    std::vector<Json> kept;
    std::int64_t answers = 0;
    std::int64_t elsewhere = 0;
};

// keep_earlier: what a detector run leaves of the file it replaces,
// besides its own ``records`` (which take the notes they find again:
// carry_over). Of the ``earlier`` records with their ``notes``
// (read_records): on an image the run looked at (``covered``, paths), one
// with a note stays unless a new record found the spot again, and one
// without goes; on any other image every record stays. ``images``: the
// project's images' paths, by which a record names its image.
KeptRecords keep_earlier(std::vector<Json>& records, const FileRecords& earlier,
                         const std::vector<std::string>& covered,
                         const std::vector<std::string>& images,
                         double tolerance);

}  // namespace geolabeller
