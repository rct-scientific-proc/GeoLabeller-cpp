#include "view/snippet_entry.h"

#include "core/numbers.h"

namespace geolabeller::view {

SnippetEntry snippet_entry(const Project& project, const ImageEntry& image,
                           const Label& label) {
    // MainWindow._label_entry.
    SnippetEntry entry;
    entry.label_id = label.id;
    entry.image_path = image.path;
    entry.image_name = image.name;
    entry.group = image.group;
    entry.pixel_x = label.pixel_x;
    entry.pixel_y = label.pixel_y;
    entry.class_name = label.class_name;
    entry.linked = project.object_size(label.object_id) > 1;
    entry.object_id = label.object_id;
    entry.group_id = label.group_id;
    entry.description = label.description;
    if (label.lat && label.lon) {
        entry.lat = label.lat;
        entry.lon = label.lon;
    } else if (const auto ground = image.ground_of(label)) {
        // No ground position of its own: by the image, as the map draws it.
        entry.lat = ground->lat;
        entry.lon = ground->lon;
    }
    entry.orientation_px_rad = label.orientation_px_rad;
    entry.orientation_deg = label.orientation_deg;
    entry.orientation_derived = label.orientation_derived;
    entry.confidence = label.confidence;
    entry.review = label.review;
    entry.length_m = label.length_m;
    entry.width_m = label.width_m;
    entry.masks = label.masks.is_array() ? label.masks : Json::array();
    if (image.original_width > 0 && image.original_height > 0) {
        entry.image_size =
            std::array<int, 2>{image.original_width, image.original_height};
    }
    return entry;
}

std::vector<SnippetEntry> snippet_entries(const Project& project) {
    std::vector<SnippetEntry> entries;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            entries.push_back(snippet_entry(project, *image, label));
        }
    }
    return entries;
}

std::string size_text(std::optional<double> length_m,
                      std::optional<double> width_m) {
    if (!length_m && !width_m) return "";
    const std::string length = length_m ? fixed(*length_m, 1) : "?";
    const std::string width = width_m ? fixed(*width_m, 1) : "?";
    return length + "\xC3\x97" + width + " m";
}

namespace {

int rating(const SnippetEntry& entry) {
    return valid_confidence(Json(entry.confidence));
}

std::string status(const SnippetEntry& entry) {
    return valid_review(Json(entry.review));
}

bool oriented(const SnippetEntry& entry) {
    return entry.orientation_px_rad.has_value();
}

std::string orientation_badge(const SnippetEntry& entry) {
    return oriented(entry) ? "  [oriented]" : "";
}

bool masked(const SnippetEntry& entry) {
    return entry.masks.is_array() && !entry.masks.empty();
}

std::string mask_badge(const SnippetEntry& entry) {
    const size_t n = entry.masks.is_array() ? entry.masks.size() : 0;
    if (n == 0) return "";
    return "  [" + std::to_string(n) + " mask" + (n > 1 ? "s" : "") + "]";
}

bool sized(const SnippetEntry& entry) {
    return entry.length_m.has_value() && entry.width_m.has_value();
}

std::string size_badge(const SnippetEntry& entry) {
    const std::string text = size_text(entry.length_m, entry.width_m);
    return text.empty() ? "" : "  [" + text + "]";
}

bool rated(const SnippetEntry& entry) { return rating(entry) != 0; }

std::string confidence_badge(const SnippetEntry& entry) {
    const int value = rating(entry);
    return value ? "  [" + std::to_string(value) + "/5]" : "";
}

bool reviewed(const SnippetEntry& entry) {
    const std::string value = status(entry);
    return value == kReviewAccepted || value == kReviewRejected;
}

std::string review_badge(const SnippetEntry& entry) {
    const std::string value = status(entry);
    if (value == kReviewAccepted) return "  [\xE2\x9C\x93]";   // CHECK MARK
    if (value == kReviewRejected) return "  [\xE2\x9C\x97]";   // BALLOT X
    if (value == kReviewRecheck) return "  [?]";
    return "";
}

const Worklist kWorklists[] = {
    {"orientation", "Needs orientation", "Oriented", oriented,
     orientation_badge,
     "Every snippet here has an orientation. Nothing left to do.",
     "No snippet here has an orientation yet."},
    {"masks", "Needs masks", "Masked", masked, mask_badge,
     "All of these snippets have a mask. Nothing left to do.",
     "No snippet here has a mask yet."},
    {"size", "Needs size", "Sized", sized, size_badge,
     "Every snippet here has a length and a width. Nothing left to do.",
     "No snippet here has been measured yet."},
    {"confidence", "Needs confidence", "Rated", rated, confidence_badge,
     "Every snippet here is rated. Nothing left to do.",
     "No snippet here is rated yet."},
    {"review", "Needs review", "Reviewed", reviewed, review_badge,
     "Every snippet here is reviewed. Nothing left to do.",
     "No snippet here is reviewed yet."},
};

}  // namespace

const Worklist* worklist_of(std::string_view section_key) {
    for (const Worklist& worklist : kWorklists) {
        if (worklist.key == section_key) return &worklist;
    }
    return nullptr;
}

}  // namespace geolabeller::view
