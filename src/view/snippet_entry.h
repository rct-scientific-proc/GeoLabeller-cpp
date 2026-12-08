#pragma once

// A label as the Snippet Editor holds it - the Python app's
// MainWindow._label_entry - and what "done" means for each section that
// has a worklist (the Worklist constants of its section modules).
//
// The editor edits its entries in place as a section records a value, and
// hands the same value to the Session, which records it in the project as
// one undo step. A re-seat builds every entry again from the project.

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/json.h"
#include "core/project.h"

namespace geolabeller::view {

struct SnippetEntry {
    LabelId label_id = 0;
    std::string image_path;
    std::string image_name;
    std::string group;              // the folder the image was loaded from
    double pixel_x = 0.0;           // in the image's pixels
    double pixel_y = 0.0;
    std::string class_name;
    bool linked = false;            // its object has other labels
    std::string object_id;
    std::string group_id;
    std::string description;
    // The label's ground position, else its image's for it; none without.
    std::optional<double> lon;
    std::optional<double> lat;
    std::optional<double> orientation_px_rad;
    std::optional<double> orientation_deg;
    bool orientation_derived = false;
    int confidence = 0;
    std::string review;
    std::optional<double> length_m;
    std::optional<double> width_m;
    Json masks = Json::array();
    // The image's full size when the project knows it: (width, height).
    std::optional<std::array<int, 2>> image_size;
};

// One label's entry; every label's, image by image as the project holds
// them (the strip puts them in its own order).
SnippetEntry snippet_entry(const Project& project, const ImageEntry& image,
                           const Label& label);
std::vector<SnippetEntry> snippet_entries(const Project& project);

// "12.3×4.1 m", with ? for the half not measured; "" for neither.
std::string size_text(std::optional<double> length_m,
                      std::optional<double> width_m);

// What "done" means for a section's pair on the Show filter, and how a
// snippet shows it on its caption.
struct Worklist {
    std::string key;                // the section's: "orientation"...
    std::string needs;              // "Needs masks"
    std::string done;               // "Masked"
    bool (*is_done)(const SnippetEntry&) = nullptr;
    std::string (*badge)(const SnippetEntry&) = nullptr;
    // The line under an empty list, Needs and Done.
    std::string nothing_left;
    std::string none_done;
};

// The worklist of a section, by its key; nullptr for a section without
// one (Notes) or a key that is no section's.
const Worklist* worklist_of(std::string_view section_key);

// The sections, in the order the window offers them.
inline constexpr std::array<const char*, 6> kSectionKeys = {
    "notes", "orientation", "masks", "size", "confidence", "review"};

}  // namespace geolabeller::view
