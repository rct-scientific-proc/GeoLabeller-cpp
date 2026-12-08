#include "core/gt_export.h"

#include <utility>

#include "core/paths.h"
#include "core/project_io.h"

namespace geolabeller {

namespace {

bool ends_with(std::string_view text, std::string_view ending) {
    return text.size() >= ending.size() &&
           text.substr(text.size() - ending.size()) == ending;
}

}  // namespace

std::string no_labels_to_export_text() { return "No labels to export."; }

std::string no_labelled_images_text() {
    return "No labeled images to export.";
}

std::string export_failed_text(const std::string& why) {
    return "Failed to export ground truth: " + why;
}

std::string exported_status(size_t labels, const std::string& file_path) {
    return "Exported " + std::to_string(labels) + " labels to " + file_path;
}

std::string exported_labelled_status(size_t labels, size_t images,
                                     const std::string& file_path) {
    return "Exported " + std::to_string(labels) + " labels from " +
           std::to_string(images) + " images to " + file_path;
}

std::string ground_truth_file_name(std::string_view chosen) {
    std::string name(chosen);
    if (!ends_with(chosen, ".json")) name += ".json";
    return name;
}

Json ground_truth_json(const Project& project, bool labelled_only) {
    Json data = project_to_json(project);
    if (!labelled_only) return data;
    Json images = Json::array();
    for (Json& image : data["images"]) {
        if (!image["labels"].empty()) images.push_back(std::move(image));
    }
    data["images"] = std::move(images);
    return data;
}

GroundTruthExport write_ground_truth(const Project& project,
                                     const std::string& file_path,
                                     bool labelled_only) {
    GroundTruthExport out;
    if (project.label_count() == 0) {
        out.message = no_labels_to_export_text();
        return out;
    }
    const Json data = ground_truth_json(project, labelled_only);
    for (const Json& image : data["images"]) {
        ++out.images;
        out.labels += image["labels"].size();
    }
    if (labelled_only && out.images == 0) {
        out.message = no_labelled_images_text();
        return out;
    }
    write_json_file(data, from_utf8(file_path), true);
    out.written = true;
    out.message = labelled_only
                      ? exported_labelled_status(out.labels, out.images,
                                                 file_path)
                      : exported_status(out.labels, file_path);
    return out;
}

}  // namespace geolabeller
