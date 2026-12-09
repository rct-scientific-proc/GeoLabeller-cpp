#include "view/h5_gather.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <set>

#include "core/json.h"
#include "core/python_json.h"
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

// -- the memory, kept in the settings --------------------------------------------

namespace {

bool python_number(const Json& value) {
    return value.is_number() &&
           (!value.is_number_float() || std::isfinite(value.get<double>()));
}

// An int as Python holds it, into the dialog's int: one past its range is
// pinned to the range (the spin boxes then pin it to theirs).
int pinned_int(const Json& value) {
    if (value.is_number_unsigned()) {
        const auto held = value.get<std::uint64_t>();
        return held > static_cast<std::uint64_t>(INT_MAX)
                   ? INT_MAX
                   : static_cast<int>(held);
    }
    const auto held = value.get<std::int64_t>();
    return static_cast<int>(std::clamp<std::int64_t>(held, INT_MIN, INT_MAX));
}

}  // namespace

std::string h5_remembered_text(const H5Remembered& remembered) {
    // dict(options, out_path=out_path) in the dialog's order; an object
    // export's three scope settings popped and put back after out_path.
    const raster::H5Options& options = remembered.options;
    const bool on_objects = !options.object_ids.empty();
    Json out = Json::object();
    out["height"] = options.height;
    out["width"] = options.width;
    out["overlap"] = options.overlap;
    out["channels"] = options.channels;
    out["pixel_dtype"] = options.pixel_dtype;
    out["split_value"] = options.split_value;
    out["chunk"] = options.chunk;
    out["positive_offset"] = options.positive_offset;
    out["compression"] = options.compression.empty()
                             ? Json(nullptr)
                             : Json(options.compression);
    const auto scopes = [&] {
        if (remembered.examples_scope) {
            out["examples_scope"] = *remembered.examples_scope;
        }
        if (remembered.negatives_scope) {
            out["negatives_scope"] = *remembered.negatives_scope;
        }
    };
    if (!on_objects) scopes();
    out["object_ids"] = options.object_ids;
    if (!on_objects && remembered.split_negatives) {
        out["split_negatives"] = *remembered.split_negatives;
    }
    out["negative_ratio"] = Json::array({options.negative_ratio[0],
                                         options.negative_ratio[1],
                                         options.negative_ratio[2]});
    out["out_path"] = remembered.out_path;
    if (on_objects) {
        scopes();
        if (remembered.split_negatives) {
            out["split_negatives"] = *remembered.split_negatives;
        }
    }
    return dump_python(out, std::nullopt, true);
}

std::optional<H5Remembered> h5_remembered_from_text(const std::string& text) {
    if (text.empty()) return std::nullopt;
    Json data;
    try {
        data = python_json_load(text);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (!data.is_object()) return std::nullopt;
    H5Remembered out;
    raster::H5Options& options = out.options;
    bool any = false;
    for (const auto& [key, value] : data.items()) {
        bool taken = true;
        if (key == "height" || key == "width" || key == "channels" ||
            key == "split_value" || key == "chunk" ||
            key == "positive_offset") {
            // isinstance(value, int), a bool not counted.
            taken = value.is_number_integer();
            if (taken) {
                const int held = pinned_int(value);
                if (key == "height") options.height = held;
                if (key == "width") options.width = held;
                if (key == "channels") options.channels = held;
                if (key == "split_value") options.split_value = held;
                if (key == "chunk") options.chunk = held;
                if (key == "positive_offset") options.positive_offset = held;
            }
        } else if (key == "overlap") {
            taken = python_number(value);
            if (taken) options.overlap = value.get<double>();
        } else if (key == "pixel_dtype" || key == "examples_scope" ||
                   key == "negatives_scope" || key == "out_path") {
            taken = value.is_string();
            if (taken) {
                const auto held = value.get<std::string>();
                if (key == "pixel_dtype") options.pixel_dtype = held;
                if (key == "examples_scope") out.examples_scope = held;
                if (key == "negatives_scope") out.negatives_scope = held;
                if (key == "out_path") out.out_path = held;
            }
        } else if (key == "compression") {
            taken = value.is_null() || value.is_string();
            if (taken) {
                options.compression =
                    value.is_null() ? std::string() : value.get<std::string>();
            }
        } else if (key == "split_negatives") {
            taken = value.is_boolean();
            if (taken) out.split_negatives = value.get<bool>();
        } else if (key == "negative_ratio") {
            taken = value.is_array() && value.size() == 3 &&
                    std::all_of(value.begin(), value.end(), python_number);
            if (taken) {
                for (size_t i = 0; i < 3; ++i) {
                    options.negative_ratio[i] = value[i].get<double>();
                }
            }
        } else if (key == "object_ids") {
            taken = value.is_array() &&
                    std::all_of(value.begin(), value.end(),
                                [](const Json& id) { return id.is_string(); });
            if (taken) {
                options.object_ids.clear();
                for (const Json& id : value) {
                    options.object_ids.push_back(id.get<std::string>());
                }
            }
        } else {
            taken = false;
        }
        any = any || taken;
    }
    if (!any) return std::nullopt;
    return out;
}

std::optional<H5Remembered> h5_remembered_in(const Settings& settings) {
    return h5_remembered_from_text(settings.text(kH5LastOptionsKey));
}

void h5_remember(Settings& settings, const H5Remembered& remembered) {
    settings.set_text(kH5LastOptionsKey, h5_remembered_text(remembered));
}

std::string h5_progress_text(int index, int total, std::int64_t samples) {
    return "Image " + std::to_string(index + 1) + "/" +
           std::to_string(total) + "  (" + python_grouped(samples) +
           " snippets so far)";
}

std::string h5_listed_problems(
    const std::vector<std::pair<std::string, std::string>>& problems,
    size_t limit) {
    std::string out;
    const auto line = [&](const std::string& text) {
        if (!out.empty()) out += "\n";
        out += text;
    };
    const size_t shown = std::min(problems.size(), limit);
    for (size_t i = 0; i < shown; ++i) {
        line("- " + raster::pypath::base_name(problems[i].first) + ": " +
             problems[i].second);
    }
    if (problems.size() > limit) {
        line("...and " +
             python_grouped(static_cast<std::int64_t>(problems.size() - limit)) +
             " more.");
    }
    return out;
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
    const bool skipped = !result.skipped_masks.empty();
    if (skipped) {
        text += "\n\n" + std::to_string(result.skipped_masks.size()) +
                " unreadable mask(s) of labels not exported were left out:\n" +
                h5_listed_problems(result.skipped_masks);
    }
    const bool errors = !result.errors.empty();
    if (errors) {
        text += "\n\n" + std::to_string(result.errors.size()) +
                " image error(s):\n" + h5_listed_problems(result.errors);
    }
    finished.notice = {text, errors || skipped};
    finished.status = "HDF5 dataset: " + python_grouped(result.total) +
                      " samples";
    return finished;
}

}  // namespace geolabeller::view
