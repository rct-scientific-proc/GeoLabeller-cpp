#pragma once

// What the proposals file (<project>.detections.json) says people did with
// Find Objects' proposals: the Python app's app/detection/detections.py,
// Notes. Model Review writes each verdict into the file as a note on the
// proposal's record, and training reads the notes back:
//
//   - an ignored proposal is background at its place;
//   - a label made from a proposal is one the detector found, not one a
//     person placed: an image whose labels all came that way is not fully
//     labelled (view/detection_update.h, is_complete).
//
// Reading the file into these (read_notes) and writing it come with the
// detection session.

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace geolabeller {

struct DetectionNotes {
    // The ids of the labels made from a proposal, or taken over from one.
    std::set<std::int64_t> imported;
    // Project image path -> the places (original pixels, x then y) of the
    // proposals ignored on it, in the file's order.
    std::map<std::string, std::vector<std::pair<double, double>>> ignored;
    // The notes read.
    std::int64_t noted = 0;
};

}  // namespace geolabeller
