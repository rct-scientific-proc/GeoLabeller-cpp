#pragma once

// The detector's two files beside the project, and what the proposals file
// remembers. The C++ of the Python app's app/detection/detections.py.
//
//     project.geolabel -> project.detections.json   the proposals, in Model
//                                                   Review's format
//                      -> project.detector.h5       the trained detector
//                                                   (raster/detector_file;
//                                                   a .detector.pt is one
//                                                   from before format 3)
//
// The proposals file is also the memory of what a person said of them:
// Model Review writes each verdict into it as a note on the proposal's
// record (review_outcomes.h). So a run adds to the file rather than
// replacing it - Find Candidates' rule (Python 2.9.4-2.10.2): a proposal
// found again takes the note of the one it replaces; an answered one not
// found again stays; and every record of an image the run did not look at
// stays as it was. Only the unanswered proposals of the images looked at
// are replaced by the run's.
//
// Training reads the notes back (read_notes): an ignored proposal is
// background at its place, and a label made from a proposal is one the
// detector found, not one a person placed - an image whose labels all came
// that way is not fully labelled.
//
// The file is written as the Python app writes it, byte for byte:
// json.dump(data, indent=1) - every character past ASCII escaped - in a
// text-mode file on Windows ("\r\n" line ends).

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"
#include "core/review_ledger.h"

namespace geolabeller::detection {

inline constexpr const char* kProposalsSuffix = ".detections.json";
inline constexpr const char* kDetectorSuffix = ".detector.h5";
// Formats 1 and 2 (PyTorch's torch.save), which only the Python app reads.
inline constexpr const char* kOldDetectorSuffix = ".detector.pt";

// "C:\p\survey.detections.json" for "C:/p/survey.geolabel": Python's
// Path.with_name(stem + suffix), its separators the system's.
std::string proposals_path(const std::string& project_path);

// Where a training keeps the detector: "C:\p\survey.detector.h5".
std::string detector_path(const std::string& project_path);

// The detector beside the project to read: detector_path's, else one kept
// before format 3 (.detector.pt), else none. Either may be a folder, as
// Path.exists() lets one through.
std::optional<std::string> kept_detector(const std::string& project_path);

// A place the detector proposes (the Python app's scan.Proposal, without
// its image): original pixels, 0 at the left edge.
struct Proposal {
    double x = 0.0;
    double y = 0.0;
    std::string class_name;
    double score = 0.0;         // how sure that something is there (0..1)
    double class_score = 0.0;   // how sure of the class, given something is
};

// The image a proposal lies on, as its record names it (train.Source's
// path and size).
struct ProposalImage {
    std::string path;
    std::int64_t width = 0;     // original pixels
    std::int64_t height = 0;
};

// record_of: the proposal as Model Review's record. ``square_px`` is the
// snippet's square in the image's own pixels: half of it ("size_px") is
// how far a re-run's proposal may lie from the one before and still be it
// (carry_over's reach).
//
//   {"image": ..., "image_width": 8192, "image_height": 6144, "x": 1812.4,
//    "y": 640.92, "class": "vessel", "score": 0.9731,
//    "class_score": 0.8812, "size_px": 37.5,
//    "description": "Detector: 97% sure something is here, 88% that it is
//                    a vessel"}
Json record_of(const Proposal& proposal, const ProposalImage& image,
               double square_px);

// What write() did.
struct Written {
    std::int64_t chips = 0;         // records in the file now
    std::int64_t kept = 0;          // answered, on images looked at, not
                                    // found again
    std::int64_t elsewhere = 0;     // on images the run did not look at
    std::string set_aside;          // the name an unreadable file was kept
                                    // under ("" when none)
    bool operator==(const Written&) const = default;
};

// aside_path: where an unreadable proposals file at ``path`` is kept -
// beside it, "<name>.unreadable.json" (".json" taken off the name first),
// then "-2", "-3"... when that is taken.
std::string aside_path(const std::string& path);

// The file's "created" and "creator". Left empty: now, in UTC
// ("2026-12-09T14:41:00Z"), and "GeoLabeller Slim <version>". The tests
// give both, to compare the bytes with the Python app's.
struct FileStamp {
    std::string created;
    std::string creator;
};

// write: the run's ``records`` (record_of's) into the file at ``path``,
// with what it keeps of the file there (keep_earlier). ``covered``: the
// paths of the images the run looked at; ``images``: the paths of the
// project's images, by which an earlier record names its image (none: the
// covered ones). The new records take the notes of the proposals they find
// again. The file is read as it stands - a verdict given while the run was
// under way is kept - and replaced whole or not at all.
//
// A file there that is not a proposals file (not UTF-8, not JSON, holding
// no list of chips, or a note that cannot be read) is not written over:
// it is moved to aside_path's name (Written::set_aside) and the run's file
// written new, as the Python app does since 2026-12-09.
//
// The file: {"created", "creator", then ``meta``'s keys (which may replace
// those two), then "chips": the run's records, then those kept}.
// ReviewFileError ("PermissionError", "OSError") when the file there
// cannot be opened (it must not pass for empty) or the new one cannot be
// written.
Written write(const std::string& path, std::vector<Json> records,
              const std::vector<std::string>& covered,
              const std::vector<std::string>& images,
              const Json& meta = Json::object(),
              double tolerance = kDefaultTolerancePx,
              const FileStamp& stamp = {});

// What the proposals file says people did with its proposals.
struct Notes {
    // The ids of the labels made from a proposal, or taken over by one.
    std::set<LabelId> imported;
    // Image path -> the places of the proposals ignored on it, at the
    // file's own coordinates.
    std::map<std::string, std::vector<std::pair<double, double>>> ignored;
    // Every note read.
    std::int64_t noted = 0;
};

// read_notes: the notes of the file at ``path``, placed on the project's
// images (``images``, their paths) that its records name. None when there
// is no file, or one that cannot be read: training does without them.
Notes read_notes(const std::string& path, const std::vector<std::string>& images);

}  // namespace geolabeller::detection
