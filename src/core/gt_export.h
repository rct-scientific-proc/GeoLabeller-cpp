#pragma once

// Export > Ground Truth, and Export > Ground Truth (Labeled Only): the
// project written as a JSON file for whoever trains on the labels. The
// logic of the two menu actions of the Python app, with what they say.
//
// The file is a project file under another name: the same fields, the
// derived ones (corners, geodesic sizes and distances) included. Labeled
// Only leaves out the images that carry no label; everything else, the
// counters too, is written as it stands.

#include <cstddef>
#include <string>
#include <string_view>

#include "core/json.h"
#include "core/project.h"

namespace geolabeller {

inline constexpr const char* kExportGroundTruthCaption = "Export Ground Truth";
inline constexpr const char* kExportLabelledOnlyCaption =
    "Export Ground Truth (Labeled Only)";
inline constexpr const char* kExportFileFilter = "JSON Files (*.json)";
// The title of the box that says there is nothing to export.
inline constexpr const char* kExportTitle = "Export";
inline constexpr const char* kExportErrorTitle = "Error";

// Said instead of asking for a file, when the project has no label.
std::string no_labels_to_export_text();
// Said when no image carries a label.
std::string no_labelled_images_text();
// The error box; ``why`` is what the failure says of itself.
std::string export_failed_text(const std::string& why);
// The status bar's line after an export of everything, and after one of
// the labelled images only. ``file_path`` is the path as chosen.
std::string exported_status(size_t labels, const std::string& file_path);
std::string exported_labelled_status(size_t labels, size_t images,
                                     const std::string& file_path);

// The chosen path, with ".json" added unless it ends so.
std::string ground_truth_file_name(std::string_view chosen);

// What the export writes: the project as Save writes it, without the
// unlabelled images when ``labelled_only``.
Json ground_truth_json(const Project& project, bool labelled_only);

struct GroundTruthExport {
    bool written = false;
    size_t labels = 0;
    size_t images = 0;              // the images written
    // Not written: the sentence for the box titled kExportTitle. Written:
    // the status bar's line.
    std::string message;
};

// Write the export to ``file_path`` (UTF-8, used as given:
// ground_truth_file_name is the caller's to apply), the bytes the Python
// app writes. Nothing is written for a project without labels. Throws
// std::runtime_error when the file cannot be written; the window shows
// export_failed_text(what()).
GroundTruthExport write_ground_truth(const Project& project,
                                     const std::string& file_path,
                                     bool labelled_only);

}  // namespace geolabeller
