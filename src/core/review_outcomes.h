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

}  // namespace geolabeller
