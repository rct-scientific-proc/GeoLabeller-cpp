#include "view/h5_gather.h"

#include <algorithm>
#include <set>

#include "core/python_text.h"
#include "raster/python_paths.h"
#include "view/scene.h"

namespace geolabeller::view {

namespace {

bool has_class(const Project& project, const std::string& name) {
    return std::find(project.classes.begin(), project.classes.end(), name) !=
           project.classes.end();
}

bool flagged(const Project& project, const std::string& path) {
    const ImageEntry* image = project.image(path);
    return image != nullptr && image->hard_negative_source;
}

bool usable(const Project& project, const Label& label) {
    return has_class(project, label.class_name) &&
           label.review != kReviewRejected;
}

bool any_usable(const Project& project, const std::string& path) {
    const ImageEntry* image = project.image(path);
    if (image == nullptr) return false;
    return std::any_of(image->labels.begin(), image->labels.end(),
                       [&](const Label& label) {
                           return usable(project, label);
                       });
}

}  // namespace

std::vector<LayerInfo> h5_layer_infos(const Scene& scene) {
    std::vector<LayerInfo> layers;
    for (const LayerId id : scene.order()) {
        const Layer* layer = scene.get(id);
        if (layer == nullptr || layer->missing) continue;
        layers.push_back({layer->path, layer->visible});
    }
    return layers;
}

std::vector<Label> h5_labels_for(const Project& project,
                                 const std::string& path) {
    std::vector<Label> labels;
    const ImageEntry* image = project.image(path);
    if (image == nullptr) return labels;
    for (const Label& label : image->labels) {
        if (usable(project, label)) labels.push_back(label);
    }
    return labels;
}

std::int64_t h5_rejected_on(const Project& project,
                            const std::vector<std::string>& paths) {
    std::int64_t rejected = 0;
    for (const std::string& path : paths) {
        const ImageEntry* image = project.image(path);
        if (image == nullptr) continue;
        for (const Label& label : image->labels) {
            if (label.review == kReviewRejected &&
                has_class(project, label.class_name)) {
                ++rejected;
            }
        }
    }
    return rejected;
}

H5Counts h5_counts(const Project& project,
                   const std::vector<LayerInfo>& layers) {
    H5Counts counts;
    std::set<std::string> loaded;
    for (const LayerInfo& layer : layers) loaded.insert(layer.path);
    for (const auto& image : project.images()) {
        if (!loaded.count(image->path) && any_usable(project, image->path)) {
            ++counts.unloaded_labelled;
        }
    }
    for (const LayerInfo& layer : layers) {
        const bool labelled = any_usable(project, layer.path);
        const bool is_flagged = flagged(project, layer.path);
        ++counts.all;
        counts.labelled_all += labelled;
        counts.flagged_all += is_flagged;
        if (!layer.visible) continue;
        ++counts.visible;
        counts.labelled_visible += labelled;
        counts.flagged_visible += is_flagged;
    }
    return counts;
}

std::optional<H5Selection> h5_selection(
    const Project& project, const std::vector<LayerInfo>& layers,
    const std::vector<std::string>& object_ids) {
    if (object_ids.empty()) return std::nullopt;
    const std::set<std::string> wanted(object_ids.begin(), object_ids.end());
    std::set<std::string> loaded;
    std::set<std::string> shown;
    for (const LayerInfo& layer : layers) {
        loaded.insert(layer.path);
        if (layer.visible) shown.insert(layer.path);
    }
    H5Selection selection;
    selection.ids = object_ids;
    for (const auto& image : project.images()) {
        const bool any_here = std::any_of(
            image->labels.begin(), image->labels.end(),
            [&](const Label& label) { return wanted.count(label.object_id); });
        if (!loaded.count(image->path)) {
            // Labelled there too, but not on the canvas: the export cannot
            // reach it, and says so.
            if (any_here) ++selection.instances_unloaded;
            continue;
        }
        if (!any_here) continue;
        ++selection.instances;
        if (shown.count(image->path)) ++selection.instances_visible;
        for (const Label& label : image->labels) {
            if (!wanted.count(label.object_id)) continue;
            auto found = std::find_if(
                selection.classes.begin(), selection.classes.end(),
                [&](const auto& entry) {
                    return entry.first == label.class_name;
                });
            if (found == selection.classes.end()) {
                selection.classes.emplace_back(label.class_name, 1);
            } else {
                ++found->second;
            }
        }
    }
    return selection;
}

std::vector<raster::ExportImage> h5_images_for(
    const Project& project, const std::vector<LayerInfo>& layers,
    const std::string& examples_scope, const std::string& negatives_scope,
    const std::vector<std::string>& object_ids) {
    const std::set<std::string> wanted(object_ids.begin(), object_ids.end());
    std::vector<raster::ExportImage> images;
    for (const LayerInfo& layer : layers) {
        const std::vector<Label> labels = h5_labels_for(project, layer.path);
        std::vector<Label> examples;
        if (examples_scope == raster::kExamplesAll) {
            examples = labels;
        } else if (examples_scope == raster::kExamplesVisible) {
            if (layer.visible) examples = labels;
        } else if (examples_scope == raster::kExamplesObject ||
                   examples_scope == raster::kExamplesObjectVisible) {
            const bool here = examples_scope == raster::kExamplesObject ||
                              layer.visible;
            for (const Label& label : labels) {
                if (here && wanted.count(label.object_id)) {
                    examples.push_back(label);
                }
            }
        }

        bool slide = false;
        if (negatives_scope == raster::kNegativesAll) {
            slide = true;
        } else if (negatives_scope == raster::kNegativesVisible) {
            slide = layer.visible;
        } else if (negatives_scope == raster::kNegativesFlagged) {
            slide = flagged(project, layer.path);
        } else if (negatives_scope == raster::kNegativesSame) {
            slide = !examples.empty();
        }

        if (examples.empty() && !slide) continue;
        const ImageEntry* image = project.image(layer.path);
        raster::ExportImage request;
        request.path = layer.path;
        request.labels = std::move(examples);
        request.examples_only = !slide;
        if (image != nullptr) {
            request.location = image->location;
            request.protect = image->labels;
            request.src_width = image->original_width;
            request.src_height = image->original_height;
        }
        images.push_back(std::move(request));
    }
    return images;
}

std::optional<raster::Estimate> h5_estimate(
    const Project& project, const std::vector<LayerInfo>& layers,
    const raster::H5Options& options) {
    const auto images =
        h5_images_for(project, layers, options.examples_scope,
                      options.negatives_scope, options.object_ids);
    return raster::estimate_export(
        images, options.width, options.height, options.overlap,
        options.channels, options.positive_offset, options.pixel_dtype,
        &project.classes);
}

H5Notice h5_refusal(const Project& project,
                    const std::vector<LayerInfo>& layers) {
    // The class editor refuses the name, but a project written before it
    // did (or edited by hand) may carry it: the file would hold two
    // classes of that name.
    if (has_class(project, raster::kHardNegative)) {
        return {std::string("A label class is named '") +
                    raster::kHardNegative +
                    "', which the export reserves for its sliding-window "
                    "negatives - the dataset would contain two classes with "
                    "that name.\n\nRename the class (Edit Classes), or flag "
                    "whole images as hard negative sources instead.",
                true};
    }
    if (layers.empty()) return {kH5NoLayers, false};
    return {};
}

H5Start h5_prepare(const Project& project,
                   const std::vector<LayerInfo>& layers,
                   const raster::H5Options& options,
                   const std::string& out_path,
                   const std::vector<std::string>& object_ids,
                   const std::optional<H5Remembered>& previous) {
    H5Start start;
    start.images =
        h5_images_for(project, layers, options.examples_scope,
                      options.negatives_scope, options.object_ids);
    if (start.images.empty()) {
        start.refusal = kH5NoImages;
        return start;
    }
    H5Remembered& memory = start.remembered;
    memory.options = options;
    memory.out_path = out_path;
    if (object_ids.empty()) {
        memory.examples_scope = options.examples_scope;
        memory.negatives_scope = options.negatives_scope;
        memory.split_negatives = options.split_negatives;
    } else if (previous) {
        // An object export's own pair is not what the next whole-project
        // dialog should open with.
        memory.examples_scope = previous->examples_scope;
        memory.negatives_scope = previous->negatives_scope;
        memory.split_negatives = previous->split_negatives;
    }
    std::vector<std::string> paths;
    for (const raster::ExportImage& image : start.images) {
        paths.push_back(image.path);
    }
    start.rejected = h5_rejected_on(project, paths);
    start.options = options;
    start.options.classes = project.classes;
    start.options.classes.push_back(raster::kHardNegative);
    return start;
}

std::string h5_progress_text(int index, int total, std::int64_t samples) {
    return "Image " + std::to_string(index + 1) + "/" +
           std::to_string(total) + "  (" + python_grouped(samples) +
           " snippets so far)";
}

H5Finished h5_finished_message(const raster::H5ExportResult& result,
                               std::int64_t rejected) {
    H5Finished finished;
    if (result.failed()) {
        finished.notice = {"Export failed:\n\n" + result.error, true};
        return finished;
    }
    std::string text = "Wrote " + python_grouped(result.total) +
                       " samples to\n" + result.path;
    if (result.cancelled) text = "Export cancelled. " + text;
    if (result.excluded) {
        text += "\n\n" + python_grouped(result.excluded) +
                " window(s) withheld from the hard negatives for "
                "overlapping an example.";
    }
    if (rejected) {
        text += "\n\n" + python_grouped(rejected) +
                " label(s) rejected in review were left out.";
    }
    if (result.split_negatives) {
        const auto& counts = result.negative_counts;
        text += "\n\nHard negatives split " + python_grouped(counts[0]) +
                " train / " + python_grouped(counts[1]) + " validate / " +
                python_grouped(counts[2]) + " test.";
    }
    const auto joined = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) {
            if (!out.empty()) out += ", ";
            out += name;
        }
        return out;
    };
    if (!result.added_classes.empty()) {
        text += "\n\nThe file's class list gained " +
                joined(result.added_classes) +
                "; its existing labels were re-indexed to match.";
    }
    if (!result.dropped_classes.empty()) {
        text += "\n\nUnused class(es) dropped from the file's class list: " +
                joined(result.dropped_classes) + ".";
    }
    const bool errors = !result.errors.empty();
    if (errors) {
        text += "\n\n" + std::to_string(result.errors.size()) +
                " image error(s):";
        const size_t shown = std::min<size_t>(result.errors.size(), 5);
        for (size_t i = 0; i < shown; ++i) {
            text += "\n- " + raster::pypath::base_name(result.errors[i].first) +
                    ": " + result.errors[i].second;
        }
    }
    finished.notice = {text, errors};
    finished.status = "HDF5 dataset: " + python_grouped(result.total) +
                      " samples";
    return finished;
}

}  // namespace geolabeller::view
