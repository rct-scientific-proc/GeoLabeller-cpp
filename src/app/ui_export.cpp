#include "app/ui.h"

// The exports that write pixels: Export > Sub-images (a small GeoTIFF
// around every label) and Export > Optimized GeoTIFFs (a tiled copy with
// overviews of every loaded image). What each writes, and every sentence
// said about it, is the raster library's (raster/subimage_export.h,
// raster/optimize_export.h); here are the forms, the worker the export
// runs on, and the window that shows how far it has got.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

#include <imgui_stdlib.h>

#include "app/file_dialogs.h"
#include "app/ui_parts.h"
#include "core/debug_log.h"

namespace geolabeller::app {

using view::LayerId;

namespace {

constexpr const char* kExportDirKey = "recent/export_dir";
// The sub-image export's progress window: the Python app leaves its title
// to the system, which puts the program's name there.
constexpr const char* kSubimageProgressTitle = "Export Sub-images";

// The preview of the folders and files an optimized export would make.
void draw_preview(const std::vector<raster::PreviewNode>& nodes) {
    for (const raster::PreviewNode& node : nodes) {
        if (node.folder) {
            const bool open = ImGui::TreeNodeEx(
                node.text.c_str(), ImGuiTreeNodeFlags_DefaultOpen |
                                       ImGuiTreeNodeFlags_SpanAvailWidth);
            if (open) {
                draw_preview(node.children);
                ImGui::TreePop();
            }
            continue;
        }
        ImGui::TreeNodeEx(node.text.c_str(),
                          ImGuiTreeNodeFlags_Leaf |
                              ImGuiTreeNodeFlags_NoTreePushOnOpen |
                              ImGuiTreeNodeFlags_SpanAvailWidth);
        if (!node.tooltip.empty()) {
            ImGui::SetItemTooltip("%s", node.tooltip.c_str());
        }
    }
}

// A label, then its box a fixed way in: the form's rows line up.
void form_label(const char* text) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(ImGui::GetFontSize() * 11.0f);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
}

}  // namespace

void Ui::closing() {
    snippet_editor_->closing();
    snippet_panel_->closing();
    confidence_->closing();
    review_->closing();
    find_objects_->closing();
    if (export_run_) {
        export_run_->cancel = true;
        export_run_->hold = false;
    }
}

// -- Export > Sub-images ----------------------------------------------------------

void Ui::export_subimages() {
    namespace text = raster::subimage_text;
    if (raster::subimage_label_count(session_.project()) == 0) {
        message(text::kNoLabelsTitle, text::kNoLabels);
        return;
    }
    subimage_size_ = SubimageSize{};
}

void Ui::draw_subimage_size() {
    namespace text = raster::subimage_text;
    if (!begin_dialog(text::kSizeTitle)) return;
    SubimageSize& asked = *subimage_size_;
    wrapped(text::kSizeLabel);
    if (asked.fresh) {
        ImGui::SetKeyboardFocusHere();
        asked.fresh = false;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.0f);
    ImGui::InputDouble("##size", &asked.size_m, 1.0, 10.0, "%.2f");
    ImGui::Spacing();
    const bool ok =
        ImGui::Button("OK", button_size()) ||
        ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    // Within what the box takes, to two decimals, as the box would hold
    // it.
    double size_m = asked.size_m;
    if (!(size_m >= text::kSizeMin)) size_m = text::kSizeMin;     // a NaN too
    if (size_m > text::kSizeMax) size_m = text::kSizeMax;
    size_m = std::round(size_m * 100.0) / 100.0;
    const bool done = ok || cancel;
    if (done) subimage_size_.reset();
    end_dialog(done);
    if (ok) choose_subimage_folder(size_m);
}

void Ui::choose_subimage_folder(double size_m) {
    defer([this, size_m] {
        const auto folder = ask_folder(window_, settings_.text(kExportDirKey));
        if (!folder) return;
        settings_.set_text(kExportDirKey, *folder);
        run_subimage_export(size_m, *folder);
    });
}

void Ui::run_subimage_export(double size_m, const std::string& folder) {
    if (export_run_) return;
    // The worker reads a copy - the labelled images as they are now - so
    // the project can go on being used, and saved, under the export.
    auto snapshot = std::make_shared<Project>();
    for (const auto& image : session_.project().images()) {
        if (image->labels.empty()) continue;
        snapshot->insert_image(std::make_unique<ImageEntry>(*image));
    }
    auto run = std::make_shared<ExportRun>();
    run->title = kSubimageProgressTitle;
    run->text = raster::subimage_text::kProgress;
    run->total = raster::subimage_label_count(*snapshot);
    run->hold = export_hold_;
    export_run_ = run;
    debug("sub-images: " + std::to_string(run->total.load()) + " labels, " +
          std::to_string(size_m) + " m, to " + folder);
    loader_.post(
        [this, run, snapshot, size_m, folder] {
            while (run->hold && !run->cancel) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            raster::SubimageResult result = raster::export_subimages(
                *snapshot, size_m, folder, [&run](int index, int) {
                    run->at = index;
                    return !run->cancel.load();
                });
            session_.deliver([this, run, folder, result = std::move(result)] {
                run->finished = [this, folder, result] {
                    const std::string said =
                        raster::subimage_summary_text(result, folder);
                    debug("sub-images: " + std::to_string(result.exported) +
                          " written, " + std::to_string(result.errors.size()) +
                          " errors" + (result.cancelled ? ", cancelled" : ""));
                    message(raster::subimage_summary_title(result), said);
                    if (!raster::subimage_summary_is_warning(result)) {
                        session_.say(said.substr(0, said.find('\n')), 5000);
                    }
                };
                session_.touch();
            });
        },
        true);
}

// -- Export > Optimized GeoTIFFs --------------------------------------------------

void Ui::export_optimized() {
    namespace text = raster::optimize_text;
    // Every loaded image, in the order of the Layers panel. An image
    // whose file is not there is not loaded: there is nothing to copy.
    std::vector<raster::OptimizeLayer> layers;
    const view::Scene& scene = session_.scene();
    for (const LayerId id : session_.tree().layer_order()) {
        const view::Layer* layer = scene.get(id);
        if (layer == nullptr || layer->missing) continue;
        layers.push_back(raster::OptimizeLayer{layer->path, layer->group});
    }
    if (layers.empty()) {
        message(text::kBoxTitle, text::kNoLayers);
        return;
    }
    OptimizeForm form;
    form.preview = raster::optimize_preview(layers);
    form.heading = raster::optimize_structure_heading(layers.size());
    form.overviews = raster::default_overviews_text();
    form.layers = std::move(layers);
    optimize_ = std::move(form);
}

void Ui::draw_optimize() {
    namespace text = raster::optimize_text;
    if (!begin_dialog(text::kDialogTitle)) return;
    OptimizeForm& form = *optimize_;
    const float em = ImGui::GetFontSize();
    wrapped(text::kIntro, 42.0f);
    ImGui::Spacing();

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text::kOutputDirectory);
    ImGui::SameLine(em * 11.0f);
    ImGui::SetNextItemWidth(em * 26.0f);
    ImGui::InputTextWithHint("##output", text::kOutputPlaceholder,
                             &form.output);
    ImGui::SameLine();
    if (ImGui::Button(text::kBrowse)) {
        defer([this] {
            if (!optimize_) return;
            const auto folder = ask_folder(
                window_, raster::optimize_output_dir(optimize_->output));
            if (folder && optimize_) optimize_->output = *folder;
        });
    }

    ImGui::SeparatorText(text::kOptions);
    form_label(text::kPyramidLevels);
    ImGui::InputText("##levels", &form.overviews);
    ImGui::SetItemTooltip(
        "How many times smaller each overview is than the image: whole "
        "numbers above 1");
    form_label(text::kResampling);
    if (ImGui::BeginCombo("##resampling",
                          raster::kResamplingChoices[form.resampling].label)) {
        for (int i = 0; i < static_cast<int>(std::size(raster::kResamplingChoices));
             ++i) {
            if (ImGui::Selectable(raster::kResamplingChoices[i].label,
                                  i == form.resampling)) {
                form.resampling = i;
            }
        }
        ImGui::EndCombo();
    }
    form_label(text::kCompression);
    if (ImGui::BeginCombo("##compression",
                          raster::kCompressionChoices[form.compression].label)) {
        for (int i = 0;
             i < static_cast<int>(std::size(raster::kCompressionChoices)); ++i) {
            if (ImGui::Selectable(raster::kCompressionChoices[i].label,
                                  i == form.compression)) {
                form.compression = i;
            }
        }
        ImGui::EndCombo();
    }
    form_label(text::kBlockSize);
    if (ImGui::BeginCombo("##blocksize",
                          std::to_string(form.blocksize).c_str())) {
        for (const int size : raster::kBlockSizeChoices) {
            if (ImGui::Selectable(std::to_string(size).c_str(),
                                  size == form.blocksize)) {
                form.blocksize = size;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::SameLine(em * 11.0f);
    ImGui::Checkbox(text::kOverwrite, &form.overwrite);

    ImGui::Spacing();
    ImGui::TextUnformatted(form.heading.c_str());
    if (ImGui::BeginChild("##preview", ImVec2(em * 42.0f, em * 13.0f),
                          ImGuiChildFlags_Borders)) {
        draw_preview(form.preview);
    }
    ImGui::EndChild();

    ImGui::Spacing();
    const std::string output = raster::optimize_output_dir(form.output);
    ImGui::BeginDisabled(output.empty());
    const bool go = ImGui::Button(text::kCreate, button_size());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button(text::kCancel, button_size()) || escape_pressed();
    end_dialog(go || cancel);
    if (go) {
        raster::OptimizeOptions options;
        options.overviews = raster::parse_overviews(form.overviews);
        options.resampling = raster::kResamplingChoices[form.resampling].value;
        options.compress = raster::kCompressionChoices[form.compression].value;
        options.blocksize = form.blocksize;
        options.overwrite = form.overwrite;
        std::vector<raster::OptimizeTask> tasks =
            raster::optimize_tasks(form.layers, output);
        optimize_.reset();
        run_optimize(std::move(tasks), std::move(options));
    } else if (cancel) {
        optimize_.reset();
    }
}

void Ui::run_optimize(std::vector<raster::OptimizeTask> tasks,
                      raster::OptimizeOptions options) {
    if (export_run_) return;
    auto run = std::make_shared<ExportRun>();
    run->title = raster::optimize_text::kProgressTitle;
    run->text = raster::optimize_text::kPreparing;
    run->total = static_cast<int>(tasks.size());
    run->hold = export_hold_;
    export_run_ = run;
    debug("optimized GeoTIFFs: " + std::to_string(tasks.size()) + " images");
    loader_.post(
        [this, run, tasks = std::move(tasks), options = std::move(options)] {
            while (run->hold && !run->cancel) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            raster::OptimizeSummary summary = raster::optimize_all(
                tasks, options,
                [&run](int index, int total, const std::string& name) {
                    {
                        std::lock_guard lock(run->lock);
                        run->text =
                            raster::optimize_progress_text(index, total, name);
                    }
                    run->at = index;
                },
                [&run] { return run->cancel.load(); });
            session_.deliver([this, run, summary = std::move(summary)] {
                run->finished = [this, summary] {
                    debug("optimized GeoTIFFs: " +
                          raster::optimize_status_text(summary));
                    message(raster::optimize_text::kBoxTitle,
                            raster::optimize_summary_text(summary));
                    session_.say(raster::optimize_status_text(summary), 5000);
                };
                session_.touch();
            });
        },
        true);
}

// -- an export under way ----------------------------------------------------------

void Ui::draw_export_progress() {
    ExportRun& run = *export_run_;
    const std::string title = run.title + "###export";
    if (!begin_dialog(title.c_str())) return;
    const float width = ImGui::GetFontSize() * 28.0f;
    std::string text;
    {
        std::lock_guard lock(run.lock);
        text = run.text;
    }
    // One line, whatever the file is called: its end is what tells one
    // image from the next.
    ImGui::BeginChild("##what", ImVec2(width, ImGui::GetTextLineHeight()));
    path_text(text);
    ImGui::EndChild();
    const int total = run.total;
    const int at = std::min(run.at.load(), total);
    ImGui::ProgressBar(
        total > 0 ? static_cast<float>(at) / static_cast<float>(total) : 0.0f,
        ImVec2(width, 0.0f));
    ImGui::Spacing();
    const bool stopping = run.cancel;
    ImGui::BeginDisabled(stopping);
    if (ImGui::Button(stopping ? "Cancelling..." : "Cancel", button_size()) ||
        (!stopping && escape_pressed())) {
        run.cancel = true;
    }
    ImGui::EndDisabled();
    const bool done = static_cast<bool>(run.finished);
    end_dialog(done);
    if (done) {
        const Then finished = std::move(run.finished);
        export_run_.reset();
        finished();
    }
}

// -- a script's steps -------------------------------------------------------------

std::optional<bool> Ui::run_export_command(const std::string& verb,
                                           const std::string& rest,
                                           const std::vector<double>& numbers) {
    if (verb == "dialog" && rest == "subimages") {
        export_subimages();
        return true;
    }
    if (verb == "dialog" && rest == "optimize") {
        export_optimized();
        return true;
    }
    if (verb == "h5") return run_h5_command(rest, numbers);
    if (verb == "subimages") {
        // <metres>|<folder>: the export itself, the two questions answered.
        const size_t bar = rest.find('|');
        if (bar == std::string::npos || numbers.empty()) return false;
        if (raster::subimage_label_count(session_.project()) == 0) {
            export_subimages();     // says there is nothing to export
            return true;
        }
        run_subimage_export(numbers[0], rest.substr(bar + 1));
        return true;
    }
    if (verb == "optimizeoutput") {
        // The form's folder, typed.
        if (!optimize_) return false;
        optimize_->output = rest;
        return true;
    }
    if (verb == "optimize") {
        // <folder>, or <folder>|overwrite: the form filled in and Create
        // pressed, the other choices as the form starts with them.
        export_optimized();
        if (!optimize_) return true;        // nothing loaded: said so
        const size_t bar = rest.find('|');
        raster::OptimizeOptions options;
        options.overviews = raster::parse_overviews(optimize_->overviews);
        options.overwrite =
            bar != std::string::npos && rest.substr(bar + 1) == "overwrite";
        std::vector<raster::OptimizeTask> tasks = raster::optimize_tasks(
            optimize_->layers, raster::optimize_output_dir(rest.substr(0, bar)));
        optimize_.reset();
        run_optimize(std::move(tasks), std::move(options));
        return true;
    }
    if (verb == "export") {
        // hold: the next export waits before its first file, its progress
        // window up; release lets it go; cancel is the window's button.
        if (rest == "hold") {
            export_hold_ = true;
        } else if (rest == "release") {
            export_hold_ = false;
            if (export_run_) export_run_->hold = false;
        } else if (rest == "cancel") {
            if (!export_run_) return false;
            export_run_->cancel = true;
        } else {
            return false;
        }
        return true;
    }
    return std::nullopt;
}

}  // namespace geolabeller::app
