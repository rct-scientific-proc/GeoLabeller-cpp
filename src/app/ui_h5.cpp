#include "app/ui.h"

// Export > HDF5 Dataset: the Python app's H5ExportDialog and
// MainWindow._export_h5 (app/h5_export.py, main_window.py). The project's
// side - counts, scopes, what an export remembers, the messages - is
// view/h5_gather; the file is raster/h5_export. Here: the form, and the
// run on a worker with its progress window.

#include <algorithm>
#include <cfloat>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <thread>

#include <imgui_stdlib.h>

#include "app/file_dialogs.h"
#include "app/ui_parts.h"
#include "core/debug_log.h"
#include "core/paths.h"

namespace geolabeller::app {

namespace {

constexpr const char* kExportDirKey = "recent/export_dir";
constexpr ImU32 kRed = IM_COL32(0xcc, 0x00, 0x00, 255);
constexpr ImU32 kBlue = IM_COL32(0x33, 0x88, 0xee, 255);   // #0066cc, lifted
                                                           // for a dark theme
constexpr double kEstimateWait = 0.15;     // the count waits for a pause

constexpr const char* kIntro =
    "Extract H x W pixel snippets from the images with a sliding window "
    "and write the HDF5 CNN dataset. Snippets containing a label become "
    "genuine examples; all others are hard negatives. Existing files are "
    "appended to.";
constexpr const char* kGuard =
    "Labelled ground is never written as a hard negative, whichever images "
    "are slid.";
constexpr const char* kFormatTip =
    "uint8 stores display-stretched bytes (each raster's 2-98 percentile "
    "window). float32 stores one grayscale channel of NATIVE-scale values: "
    "float imagery (sonar dB, elevation) passes through unchanged, so the "
    "same physical value reads the same in every image, and integer imagery "
    "is divided by its full range (uint8 by 255) to land in 0-1. float16 is "
    "the same at half precision - three significant figures, nothing beyond "
    "+-65504 - in half the file. (New files only.)";
constexpr const char* kOffsetCheckTip =
    "When on, every label yields the centred snippet plus eight more shifted "
    "by the offset below - up, down, left, right and the diagonals - so the "
    "object appears at nine known positions. When off, only the centred "
    "snippet is exported.";
constexpr const char* kOffsetTip =
    "Shift distance for the eight offset copies. Hard negatives that would "
    "overlap any example crop are left out.";
constexpr const char* kSplitTip =
    "Which set this batch's snippets belong to. Hard negatives take this "
    "too, unless they are split by the ratio below.";
constexpr const char* kChunkTip =
    "HDF5 samples per chunk. 1 = fastest shuffled reads during training; "
    "larger favours sequential reads. (New files only.)";
constexpr const char* kCompressionTip =
    "Compression for the images dataset. None = fastest random reads. (New "
    "files only.)";
constexpr const char* kSplitNegativesTip =
    "Share each image's hard negatives out over all three sets in the ratio "
    "below, instead of putting them all in the batch's split. Labelled "
    "snippets are unaffected. Quotas are per image, so every image is "
    "represented in every set.";

// One radio of a scope axis: its value, words, tooltip and whether it can
// be chosen.
struct ScopeOption {
    const char* value;
    std::string text;
    const char* tip;
    bool enabled;
};

std::vector<ScopeOption> example_options(const view::H5Counts& n,
                                         const std::optional<view::H5Selection>& selection) {
    std::vector<ScopeOption> options;
    if (selection) {
        options.push_back(
            {raster::kExamplesObject,
             "The selected object - every image it appears in (" +
                 std::to_string(selection->instances) + ")",
             "Export the true-positive snippets for this object alone, from every "
             "image it was labelled in.",
             true});
        options.push_back(
            {raster::kExamplesObjectVisible,
             "The selected object - only layers toggled on (" +
                 std::to_string(selection->instances_visible) + ")",
             "The same, restricted to the images currently toggled on in the "
             "viewer.",
             selection->instances_visible > 0});
    }
    options.push_back({raster::kExamplesVisible,
                       "Layers toggled on, with labels (" +
                           std::to_string(n.labelled_visible) + ")",
                       "Every label on the images toggled on in the viewer.",
                       n.labelled_visible > 0});
    options.push_back({raster::kExamplesAll,
                       "All loaded layers, with labels (" +
                           std::to_string(n.labelled_all) + ")",
                       "Every label in the project's loaded imagery, visible or not.",
                       n.labelled_all > 0});
    options.push_back({raster::kExamplesNone, "Nothing - hard negatives only",
                       "Write no examples at all: just the sliding-window negatives "
                       "chosen below, which is how a set is topped up with negatives "
                       "from a new area.",
                       true});
    return options;
}

std::vector<ScopeOption> negative_options(const view::H5Counts& n) {
    return {
        {raster::kNegativesNone, "Nothing - true positives only",
         "No sliding window runs; the file gets example crops alone.", true},
        {raster::kNegativesSame, "Only the images that contribute examples",
         "Slide the same images the examples came from, and no others - so the "
         "export contains no image made up entirely of negatives.",
         true},
        {raster::kNegativesVisible, "Layers toggled on (" + std::to_string(n.visible) + ")",
         "Slide every image toggled on in the viewer, labelled or not.", n.visible > 0},
        {raster::kNegativesFlagged,
         "Flagged hard-negative sources only (" + std::to_string(n.flagged_all) + ")",
         "Only the images flagged as hard-negative sources (right click an image "
         "on the canvas): confusers with no true positives.",
         n.flagged_all > 0},
        {raster::kNegativesAll, "All loaded layers (" + std::to_string(n.all) + ")",
         "Slide every loaded image.", n.all > 0},
    };
}

// _select_value: ``wanted`` when it can be chosen, else the first that can.
void select_value(std::string& chosen, const std::vector<ScopeOption>& options,
                  const std::string& wanted) {
    for (const ScopeOption& option : options) {
        if (option.value == wanted && option.enabled) {
            chosen = option.value;
            return;
        }
    }
    for (const ScopeOption& option : options) {
        if (option.enabled) {
            chosen = option.value;
            return;
        }
    }
}

template <class Value>
std::optional<int> index_of(const raster::Choices<Value>& choices, const Value& value) {
    for (size_t i = 0; i < choices.size(); ++i) {
        if (choices[i].second == value) return static_cast<int>(i);
    }
    return std::nullopt;
}

template <class Value>
bool choice_combo(const char* id, const raster::Choices<Value>& choices, int& index) {
    bool changed = false;
    const int at = std::clamp(index, 0, static_cast<int>(choices.size()) - 1);
    if (ImGui::BeginCombo(id, choices[static_cast<size_t>(at)].first)) {
        for (size_t i = 0; i < choices.size(); ++i) {
            if (ImGui::Selectable(choices[i].first, static_cast<int>(i) == at)) {
                changed = static_cast<int>(i) != index;
                index = static_cast<int>(i);
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool is_float_index(int format) {
    const auto& formats = raster::pixel_format_choices();
    return raster::is_float_format(
        formats[static_cast<size_t>(std::clamp(format, 0, static_cast<int>(formats.size()) - 1))]
            .second);
}

// float storage is always single-channel grey (_on_pixel_format_changed).
void follow_format(int format, int& channels) {
    if (!is_float_index(format)) return;
    if (const auto one = index_of(raster::channel_choices(), 1)) channels = *one;
}

void label_at(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(ImGui::GetFontSize() * 11.0f);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
}

std::string trimmed(const std::string& text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

}  // namespace

// -- the form ---------------------------------------------------------------------------------

void Ui::export_h5(std::vector<std::string> object_ids) {
    // _export_h5: refused before the dialog for a class the export
    // reserves, or nothing loaded.
    object_ids.erase(std::remove(object_ids.begin(), object_ids.end(), std::string()),
                     object_ids.end());
    const Project& project = session_.project();
    H5Form form;
    form.layers = view::h5_layer_infos(session_.scene());
    const view::H5Notice refused = view::h5_refusal(project, form.layers);
    if (!refused.empty()) {
        message(view::kH5Title, refused.text);
        return;
    }
    form.counts = view::h5_counts(project, form.layers);
    form.selection = view::h5_selection(project, form.layers, object_ids);
    if (form.selection) {
        // _selection_summary and the banner.
        const view::H5Selection& selection = *form.selection;
        std::vector<std::pair<std::string, std::int64_t>> classes = selection.classes;
        std::sort(classes.begin(), classes.end());
        std::string spread;
        for (const auto& [name, count] : classes) {
            if (!spread.empty()) spread += ", ";
            spread += name + " x" + std::to_string(count);
        }
        const std::string who = selection.ids.size() == 1
                                    ? "Object " + selection.ids[0].substr(0, 8) + "..."
                                    : std::to_string(selection.ids.size()) + " objects";
        form.banner = who + "   seen in " + std::to_string(selection.instances) +
                      " image(s)   " + spread;
        if (selection.classes.size() > 1) {
            form.banner += "\nThese views do not agree on a class. Each snippet is written "
                           "under its own label's class.";
        }
        if (selection.instances_unloaded > 0) {
            form.unreachable = std::to_string(selection.instances_unloaded) +
                               " image(s) this object was labelled in are not loaded, and "
                               "cannot be exported. Load them (or relocate their files) to "
                               "include those views.";
        }
    } else if (form.counts.unloaded_labelled > 0) {
        form.unreachable = std::to_string(form.counts.unloaded_labelled) +
                           " labelled image(s) are not loaded and cannot be exported, "
                           "whichever scope is chosen. Their labels will be missing from "
                           "the file.";
    }
    // The opening pair: on an object, its true positives alone; from the
    // menu, every labelled image exported and every image slid.
    const auto examples = example_options(form.counts, form.selection);
    const auto negatives = negative_options(form.counts);
    select_value(form.examples, examples,
                 form.selection ? raster::kExamplesObject : raster::kExamplesAll);
    select_value(form.negatives, negatives,
                 form.selection ? raster::kNegativesNone : raster::kNegativesAll);
    h5_form_ = std::move(form);
    // The last export's settings, then its file's own, which win. Read
    // from the settings the first time: a restart remembers them too.
    if (!h5_last_) {
        h5_last_ = view::h5_remembered_in(settings_);
    }
    if (h5_last_) {
        h5_apply(*h5_last_);
        h5_form_->path = h5_last_->out_path;
    }
    h5_path_changed();
}

void Ui::h5_apply(const view::H5Remembered& remembered) {
    // _apply_settings with the caller's defaults.
    H5Form& form = *h5_form_;
    const raster::H5Options& options = remembered.options;
    form.height = std::clamp(options.height, 1, 8192);
    form.width = std::clamp(options.width, 1, 8192);
    form.chunk = std::clamp(options.chunk, 1, 8192);
    form.offset_on = options.positive_offset > 0;
    if (options.positive_offset > 0) form.offset = std::clamp(options.positive_offset, 1, 4096);
    form.overlap = std::clamp(static_cast<int>(std::lround(options.overlap * 100.0)), 0, 95);
    if (remembered.split_negatives) form.split_negatives = *remembered.split_negatives;
    // The remembered axes, when they still apply - never on a dialog
    // opened on an object, which keeps its own pair.
    if (!form.selection) {
        if (remembered.examples_scope) {
            const std::string& wanted = *remembered.examples_scope;
            if (wanted == raster::kExamplesVisible || wanted == raster::kExamplesAll ||
                wanted == raster::kExamplesNone) {
                select_value(form.examples, example_options(form.counts, form.selection), wanted);
            }
        }
        if (remembered.negatives_scope && !remembered.negatives_scope->empty()) {
            select_value(form.negatives, negative_options(form.counts),
                         *remembered.negatives_scope);
        }
    }
    for (size_t i = 0; i < 3; ++i) {
        form.ratio[i] =
            std::clamp(static_cast<int>(std::lround(options.negative_ratio[i] * 100.0)), 0, 100);
    }
    if (const auto at = index_of(raster::channel_choices(), options.channels)) form.channels = *at;
    if (const auto at = index_of(raster::split_choices(), options.split_value)) form.split = *at;
    if (const auto at = index_of(raster::compression_choices(), options.compression)) {
        form.compression = *at;
    }
    if (const auto at = index_of(raster::pixel_format_choices(), options.pixel_dtype)) {
        form.format = *at;
        follow_format(form.format, form.channels);
    }
}

void Ui::h5_apply_file(const raster::H5Settings& settings) {
    // _apply_settings with an existing dataset's own settings.
    H5Form& form = *h5_form_;
    if (settings.height > 0) form.height = std::clamp(settings.height, 1, 8192);
    if (settings.width > 0) form.width = std::clamp(settings.width, 1, 8192);
    if (settings.chunk > 0) form.chunk = std::clamp(settings.chunk, 1, 8192);
    if (settings.positive_offset) {
        // 0: the file was built without the eight offset copies.
        form.offset_on = *settings.positive_offset > 0;
        if (*settings.positive_offset > 0) {
            form.offset = static_cast<int>(std::clamp<std::int64_t>(*settings.positive_offset, 1, 4096));
        }
    }
    if (settings.overlap) {
        form.overlap = std::clamp(static_cast<int>(std::lround(*settings.overlap * 100.0)), 0, 95);
    }
    if (settings.split_negatives) form.split_negatives = *settings.split_negatives;
    if (settings.negative_ratio && settings.negative_ratio->size() == 3) {
        for (size_t i = 0; i < 3; ++i) {
            form.ratio[i] = std::clamp(
                static_cast<int>(std::lround((*settings.negative_ratio)[i] * 100.0)), 0, 100);
        }
    }
    if (const auto at = index_of(raster::channel_choices(), settings.channels)) form.channels = *at;
    if (const auto at = index_of(raster::compression_choices(), settings.compression)) {
        form.compression = *at;
    }
    if (const auto at = index_of(raster::pixel_format_choices(), settings.pixel_dtype)) {
        form.format = *at;
        follow_format(form.format, form.channels);
    }
}

void Ui::h5_path_changed() {
    // _on_out_path_changed: an existing dataset's settings taken, and the
    // ones fixed at its creation locked; one the writer cannot grow
    // refused in the writer's words.
    H5Form& form = *h5_form_;
    const std::string text = trimmed(form.path);
    const std::optional<raster::H5Settings> settings =
        text.empty() ? std::nullopt : raster::read_settings(text);
    form.refusal = settings ? settings->refusal : std::string();
    if (settings && form.refusal.empty()) {
        h5_apply_file(*settings);
        form.locked = true;
        form.note_red = false;
        form.note =
            "Existing dataset - snippets will be appended using its snippet size, "
            "channels, object radius and storage settings.";
        return;
    }
    form.locked = false;
    follow_format(form.format, form.channels);
    if (!form.refusal.empty()) {
        form.note_red = true;
        form.note = form.refusal;
        return;
    }
    form.note_red = false;
    // An existing file is appended to; one of no bytes is written as new.
    form.note = raster::existing_file_note(text);
}

void Ui::draw_h5_export() {
    // Taller than a small screen: it scrolls rather than lose its buttons.
    ImGui::SetNextWindowSizeConstraints(
        ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetMainViewport()->Size.y * 0.95f));
    if (!begin_dialog(view::kH5DialogTitle)) return;
    H5Form& form = *h5_form_;
    const float em = ImGui::GetFontSize();
    const Project& project = session_.project();
    wrapped(kIntro, 34.0f);
    if (!form.banner.empty()) {
        ImGui::Spacing();
        wrapped(form.banner, 34.0f);
    }

    // The two axes.
    const auto examples = example_options(form.counts, form.selection);
    const auto negatives = negative_options(form.counts);
    const auto radios = [&](const char* id, const std::vector<ScopeOption>& options,
                            std::string& chosen) {
        ImGui::PushID(id);
        for (const ScopeOption& option : options) {
            ImGui::BeginDisabled(!option.enabled);
            if (ImGui::RadioButton(option.text.c_str(), chosen == option.value)) {
                chosen = option.value;
            }
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", option.tip);
        }
        ImGui::PopID();
    };
    ImGui::SeparatorText("Examples (gt=true) from");
    radios("examples", examples, form.examples);
    ImGui::SeparatorText("Hard negatives (gt=false) from");
    radios("negatives", negatives, form.negatives);
    wrapped(kGuard, 34.0f);

    // The snippets.
    ImGui::SeparatorText("Snippet options");
    ImGui::BeginDisabled(form.locked);
    label_at("Snippet height (px):");
    ImGui::InputInt("##height", &form.height);
    form.height = std::clamp(form.height, 1, 8192);
    label_at("Snippet width (px):");
    ImGui::InputInt("##width", &form.width);
    form.width = std::clamp(form.width, 1, 8192);
    ImGui::EndDisabled();
    label_at("Overlap:");
    ImGui::SliderInt("##overlap", &form.overlap, 0, 95, "%d %%");
    form.overlap = std::clamp(form.overlap, 0, 95);
    ImGui::BeginDisabled(form.locked || is_float_index(form.format));
    label_at("Channels:");
    choice_combo("##channels", raster::channel_choices(), form.channels);
    ImGui::EndDisabled();
    ImGui::BeginDisabled(form.locked);
    label_at("Pixel format:");
    if (choice_combo("##format", raster::pixel_format_choices(), form.format)) {
        follow_format(form.format, form.channels);
    }
    ImGui::SetItemTooltip("%s", kFormatTip);
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::SameLine(em * 11.0f);
    ImGui::Checkbox("Add 8 offset copies of each example", &form.offset_on);
    ImGui::SetItemTooltip("%s", kOffsetCheckTip);
    ImGui::BeginDisabled(!form.offset_on);
    label_at("Example offset:");
    ImGui::InputInt("##offset", &form.offset);
    form.offset = std::clamp(form.offset, 1, 4096);
    ImGui::SetItemTooltip("%s", kOffsetTip);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    // Past half the snippet the label falls outside its own offset crops.
    const int limit = std::min(form.height, form.width) / 2;
    const bool offset_ok = !form.offset_on || form.offset < limit;
    if (!offset_ok) {
        ImGui::PushStyleColor(ImGuiCol_Text, kRed);
        wrapped("Offset must be under half the snippet (" + std::to_string(limit) +
                    " px), or the object falls outside its own examples.",
                34.0f);
        ImGui::PopStyleColor();
    }
    label_at("Split (this batch):");
    choice_combo("##split", raster::split_choices(), form.split);
    ImGui::SetItemTooltip("%s", kSplitTip);
    ImGui::BeginDisabled(form.locked);
    label_at("Chunk (samples):");
    ImGui::InputInt("##chunk", &form.chunk);
    form.chunk = std::clamp(form.chunk, 1, 8192);
    ImGui::SetItemTooltip("%s", kChunkTip);
    label_at("Image compression:");
    choice_combo("##compression", raster::compression_choices(), form.compression);
    ImGui::SetItemTooltip("%s", kCompressionTip);
    ImGui::EndDisabled();

    // The hard negatives' split, which matters only when there are any.
    const bool writes_negatives = form.negatives != raster::kNegativesNone;
    ImGui::SeparatorText("Hard negatives");
    ImGui::BeginDisabled(!writes_negatives);
    ImGui::Checkbox("Split hard negatives across train / validate / test", &form.split_negatives);
    ImGui::SetItemTooltip("%s", kSplitNegativesTip);
    ImGui::BeginDisabled(!form.split_negatives);
    static constexpr const char* kShares[3] = {"Train:", "Validate:", "Test:"};
    for (size_t i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(kShares[i]);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 6.0f);
        ImGui::PushID(static_cast<int>(i));
        ImGui::InputInt("##share", &form.ratio[i]);
        ImGui::PopID();
        form.ratio[i] = std::clamp(form.ratio[i], 0, 100);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    const int total = form.ratio[0] + form.ratio[1] + form.ratio[2];
    const bool ratio_ok = !writes_negatives || !form.split_negatives || total == 100;
    if (!ratio_ok) {
        ImGui::PushStyleColor(ImGuiCol_Text, kRed);
        ImGui::Text("The three shares must add up to 100%% (currently %d%%).", total);
        ImGui::PopStyleColor();
    }

    // The file.
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Output .h5:");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 24.0f);
    if (ImGui::InputTextWithHint("##out", "dataset.h5 (existing file is appended)", &form.path)) {
        h5_path_changed();
    }
    ImGui::SameLine();
    if (ImGui::Button("Browse...")) {
        defer([this] {
            if (!h5_form_) return;
            const std::string current = trimmed(h5_form_->path);
            std::string folder = settings_.text(kExportDirKey);
            std::string name = "dataset.h5";
            if (!current.empty()) {
                const std::filesystem::path at = from_utf8(current);
                if (at.has_parent_path()) folder = to_utf8(at.parent_path());
                if (at.has_filename()) name = to_utf8(at.filename());
            }
            auto chosen = ask_save_file(window_, {{"HDF5", "h5,hdf5"}}, folder, name);
            if (!chosen || !h5_form_) return;
            const std::string end = lower(*chosen);
            const auto ends_with = [&end](const std::string& suffix) {
                return end.size() >= suffix.size() &&
                       end.compare(end.size() - suffix.size(), suffix.size(), suffix) == 0;
            };
            if (!ends_with(".h5") && !ends_with(".hdf5")) *chosen += ".h5";
            settings_.set_text(kExportDirKey, to_utf8(from_utf8(*chosen).parent_path()));
            h5_form_->path = *chosen;
            h5_path_changed();
        });
    }
    if (!form.note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, form.note_red ? kRed : kBlue);
        wrapped(form.note, 34.0f);
        ImGui::PopStyleColor();
    }
    if (!form.unreachable.empty()) wrapped(form.unreachable, 34.0f);

    // What the settings would write: counted once the changes pause.
    raster::H5Options options;
    options.height = form.height;
    options.width = form.width;
    options.overlap = form.overlap / 100.0;
    options.channels = raster::channel_choices()[static_cast<size_t>(form.channels)].second;
    options.pixel_dtype =
        raster::pixel_format_choices()[static_cast<size_t>(form.format)].second;
    options.split_value = raster::split_choices()[static_cast<size_t>(form.split)].second;
    options.chunk = form.chunk;
    options.positive_offset = form.offset_on ? form.offset : 0;
    options.compression =
        raster::compression_choices()[static_cast<size_t>(form.compression)].second;
    options.examples_scope = form.examples;
    options.negatives_scope = form.negatives;
    if (form.selection) options.object_ids = form.selection->ids;
    options.split_negatives = form.split_negatives && writes_negatives;
    for (size_t i = 0; i < 3; ++i) options.negative_ratio[i] = form.ratio[i] / 100.0;
    const std::string key = form.examples + "|" + form.negatives + "|" +
                            std::to_string(form.height) + "|" + std::to_string(form.width) +
                            "|" + std::to_string(form.overlap) + "|" +
                            std::to_string(options.positive_offset) + "|" +
                            std::to_string(options.channels) + "|" + options.pixel_dtype;
    const double now = ImGui::GetTime();
    if (key != form.estimate_key) {
        // The first count at once; later ones after a pause.
        form.estimate_due = form.estimate_key.empty() ? now : now + kEstimateWait;
        form.estimate_key = key;
    }
    if (form.estimate_due >= 0.0 && now >= form.estimate_due) {
        form.estimate_due = -1.0;
        const auto estimate = view::h5_estimate(project, form.layers, options);
        form.estimate = estimate ? raster::format_estimate(*estimate) : std::string();
    }
    if (!form.estimate.empty()) {
        ImGui::Spacing();
        wrapped(form.estimate, 34.0f);
    }

    ImGui::Spacing();
    const bool writes_anything = form.examples != raster::kExamplesNone || writes_negatives;
    const bool can_export = !trimmed(form.path).empty() && ratio_ok && offset_ok &&
                            writes_anything && form.refusal.empty();
    ImGui::BeginDisabled(!can_export);
    bool go = ImGui::Button("Export", button_size());
    ImGui::EndDisabled();
    if (script_h5_export_) {
        go = go || can_export;
        script_h5_export_ = false;
    }
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", button_size()) || escape_pressed();
    end_dialog(go || cancel);
    if (go) {
        const std::string out_path = trimmed(form.path);
        const std::vector<std::string> ids =
            form.selection ? form.selection->ids : std::vector<std::string>{};
        view::H5Start start =
            view::h5_prepare(project, form.layers, options, out_path, ids, h5_last_);
        h5_form_.reset();
        if (!start.refusal.empty()) {
            message(view::kH5Title, start.refusal);
            return;
        }
        h5_last_ = start.remembered;
        view::h5_remember(settings_, *h5_last_);
        run_h5(std::move(start), out_path);
    } else if (cancel) {
        h5_form_.reset();
    }
}

// -- the run ------------------------------------------------------------------------------------

void Ui::run_h5(view::H5Start start, const std::string& out_path) {
    if (export_run_) return;
    auto run = std::make_shared<ExportRun>();
    run->title = view::kH5ProgressTitle;
    run->text = view::kH5Preparing;
    run->total = static_cast<int>(start.images.size());
    run->hold = export_hold_;
    export_run_ = run;
    debug("HDF5 export: " + std::to_string(start.images.size()) + " images to " + out_path);
    auto job = std::make_shared<view::H5Start>(std::move(start));
    loader_.post(
        [this, run, job, out_path] {
            while (run->hold && !run->cancel) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            raster::H5ExportResult result = raster::run_h5_export(
                out_path, job->images, job->options,
                [&run](int index, int total, std::int64_t samples) {
                    {
                        std::lock_guard lock(run->lock);
                        run->text = view::h5_progress_text(index, total, samples);
                    }
                    run->at = index;
                },
                [&run] { return run->cancel.load(); });
            const std::int64_t rejected = job->rejected;
            session_.deliver([this, run, rejected, result = std::move(result)] {
                run->at = run->total.load();
                run->finished = [this, rejected, result] {
                    const view::H5Finished done = view::h5_finished_message(result, rejected);
                    debug("HDF5 export: " + std::to_string(result.total) + " samples" +
                          (result.cancelled ? ", cancelled" : "") +
                          (result.failed() ? ", failed: " + result.error : std::string()));
                    if (!done.notice.empty()) message(view::kH5Title, done.notice.text);
                    if (!done.status.empty()) session_.say(done.status, 5000);
                };
                session_.touch();
            });
        },
        true);
}

// -- a script's steps ---------------------------------------------------------------------------

std::optional<bool> Ui::run_h5_command(const std::string& rest,
                                       const std::vector<double>& numbers) {
    // "h5:open", "h5:object:<label id>", then the form's fields:
    // "h5:path:<file>", "h5:examples:<scope>", "h5:negatives:<scope>",
    // "h5:height:<n>", "h5:width:<n>", "h5:overlap:<n>", "h5:channels:<i>",
    // "h5:format:<i>", "h5:split:<i>", "h5:chunk:<n>", "h5:offset:<n|off>",
    // "h5:compression:<i>", "h5:splitneg:on|off", "h5:ratio:<a>,<b>,<c>",
    // and "h5:export" / "h5:cancel" (its buttons).
    const size_t colon = rest.find(':');
    const std::string what = rest.substr(0, colon);
    const std::string value = colon == std::string::npos ? std::string() : rest.substr(colon + 1);
    (void)numbers;      // of the whole step: the value's own are read here
    std::vector<double> values;
    for (size_t at = 0; at <= value.size();) {
        const size_t comma = std::min(value.find(',', at), value.size());
        char* end = nullptr;
        const std::string part = value.substr(at, comma - at);
        const double read = std::strtod(part.c_str(), &end);
        if (!part.empty() && end == part.c_str() + part.size()) values.push_back(read);
        at = comma + 1;
    }
    const int number = values.empty() ? 0 : static_cast<int>(values[0]);
    if (what == "open") {
        export_h5();
        return true;
    }
    if (what == "object") {
        const auto found = session_.project().find_label(number);
        if (!found) return false;
        export_h5({found.label->object_id});
        return true;
    }
    if (!h5_form_) return false;
    H5Form& form = *h5_form_;
    if (what == "path") {
        form.path = value;
        h5_path_changed();
    } else if (what == "examples") {
        form.examples = value;
    } else if (what == "negatives") {
        form.negatives = value;
    } else if (what == "height") {
        form.height = number;
    } else if (what == "width") {
        form.width = number;
    } else if (what == "overlap") {
        form.overlap = number;
    } else if (what == "channels") {
        form.channels = number;
    } else if (what == "format") {
        form.format = number;
        follow_format(form.format, form.channels);
    } else if (what == "split") {
        form.split = number;
    } else if (what == "chunk") {
        form.chunk = number;
    } else if (what == "offset") {
        form.offset_on = value != "off";
        if (form.offset_on) form.offset = number;
    } else if (what == "compression") {
        form.compression = number;
    } else if (what == "splitneg") {
        form.split_negatives = value == "on";
    } else if (what == "ratio") {
        if (values.size() < 3) return false;
        for (size_t i = 0; i < 3; ++i) form.ratio[i] = static_cast<int>(values[i]);
    } else if (what == "cancel") {
        h5_form_.reset();
    } else if (what == "export") {
        script_h5_export_ = true;
    } else {
        return false;
    }
    return true;
}

}  // namespace geolabeller::app
