#include "app/ui.h"

// What goes between this project and other files: waypoints (GPX, or the
// waypoints of another project), another machine's ground truth, two
// projects combined into a third, and the ground truth export.

#include <array>
#include <cfloat>
#include <cstdio>

#include <imgui_stdlib.h>

#include "app/file_dialogs.h"
#include "app/ui_parts.h"
#include "core/combine.h"
#include "core/gt_export.h"
#include "core/gt_import.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/tool_settings.h"
#include "core/version.h"
#include "core/waypoint_io.h"

namespace geolabeller::app {

namespace {

constexpr const char* kProjectDirKey = "recent/project_dir";
constexpr const char* kExportDirKey = "recent/export_dir";
constexpr const char* kDuplicatesTitle = "Possible duplicate labels";
constexpr const char* kCombineTitle = "Combine Projects";

constexpr ImGuiTableFlags kListFlags =
    ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
    ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
constexpr ImGuiTableColumnFlags kFitted = ImGuiTableColumnFlags_WidthFixed;
constexpr ImGuiTableColumnFlags kShared = ImGuiTableColumnFlags_WidthStretch;

// A name in small letters, as a button says it. Letters outside ASCII are
// left as they are.
std::string lowered(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return text;
}

// "vessel at (412, 96)": a label as a row of the review names it.
std::string label_in_words(const Project& project, LabelId id) {
    const ImageEntry* image = project.image_of_label(id);
    const Label* label = image != nullptr ? image->find(id) : nullptr;
    if (label == nullptr) return "(gone)";
    char place[64];
    std::snprintf(place, sizeof place, " at (%.0f, %.0f)", label->pixel_x,
                  label->pixel_y);
    return label->class_name + place;
}

std::string folder_of(const std::string& path) {
    return to_utf8(from_utf8(path).parent_path());
}

std::string name_of(const std::string& path) {
    return to_utf8(from_utf8(path).filename());
}

bool ends_with_extension(const std::string& path, std::string_view extension) {
    if (path.size() < extension.size()) return false;
    for (size_t i = 0; i < extension.size(); ++i) {
        const char a = path[path.size() - extension.size() + i];
        const char lower = a >= 'A' && a <= 'Z' ? static_cast<char>(a + 32) : a;
        if (lower != extension[i]) return false;
    }
    return true;
}

}  // namespace

// -- waypoints --------------------------------------------------------------------

void Ui::import_waypoints() {
    defer([this] {
        const auto path = ask_open_file(
            window_,
            {{"Waypoint files", "gpx,geolabel,json"},
             {"GPX files", "gpx"},
             {"GeoLabeller projects", "geolabel,json"}},
            settings_.text(kProjectDirKey));
        if (!path) return;
        settings_.set_text(kProjectDirKey, folder_of(*path));
        import_waypoints_file(*path);
    });
}

// Only what is new is added: a waypoint already in the project at that
// place, under that name (or unnamed in the file), is left as it is - so
// a file imported twice adds nothing the second time.
void Ui::import_waypoints_file(const std::string& path) {
    WaypointsRead read;
    try {
        read = read_waypoints(from_utf8(path));
    } catch (const WaypointFileError& problem) {
        message("Import Waypoints", problem.what());
        return;
    }
    WaypointImportPlan plan = plan_import(session_.project(), read.found);
    const std::string name = name_of(path);
    std::vector<std::string> notes;
    if (plan.already > 0) {
        notes.push_back(std::to_string(plan.already) +
                        " already in this project");
    }
    if (read.skipped > 0) {
        notes.push_back(std::to_string(read.skipped) +
                        (read.skipped == 1 ? " entry" : " entries") +
                        " without a usable position");
    }
    std::string left_out;
    for (size_t i = 0; i < notes.size(); ++i) {
        if (i != 0) left_out += ", ";
        left_out += notes[i];
    }
    if (plan.fresh.empty()) {
        message("Import Waypoints",
                read.found.empty() && read.skipped == 0
                    ? name + " holds no waypoints."
                    : "Nothing new in " + name + ": " + left_out + ".");
        return;
    }
    std::string question = "Add " + std::to_string(plan.fresh.size()) +
                           " waypoint(s) from " + name + "?";
    if (!notes.empty()) question += "\n\nLeft out: " + left_out + ".";
    ask("Import Waypoints", question, "Yes", "No",
        [this, path, name, fresh = std::move(plan.fresh),
         already = plan.already, skipped = read.skipped] {
            const int added = session_.import_waypoints(fresh, name);
            debug("waypoints imported: " + std::to_string(added) + " from " +
                  path + " (" + std::to_string(already) + " already here, " +
                  std::to_string(skipped) + " skipped)");
        });
}

void Ui::export_waypoints() {
    if (session_.project().waypoints.empty()) {
        message("Export Waypoints", "No waypoints to export.");
        return;
    }
    defer([this] {
        auto path = ask_save_file(window_, {{"GPX Files", "gpx"}},
                                  settings_.text(kExportDirKey),
                                  std::string("waypoints") + kGpxExtension);
        if (!path) return;
        settings_.set_text(kExportDirKey, folder_of(*path));
        if (!ends_with_extension(*path, kGpxExtension)) *path += kGpxExtension;
        write_gpx_file(*path);
    });
}

bool Ui::write_gpx_file(const std::string& path) {
    int count = 0;
    try {
        count = write_gpx(from_utf8(path), session_.project().waypoints);
    } catch (const std::exception& problem) {
        message("Export Waypoints",
                "Could not write " + path + ":\n" + problem.what());
        return false;
    }
    debug("waypoints exported: " + std::to_string(count) + " to " + path);
    session_.say("Exported " + std::to_string(count) + " waypoint(s) to " + path,
                 5000);
    return true;
}

// -- Import Ground Truth ----------------------------------------------------------

void Ui::import_ground_truth() {
    if (session_.project().image_count() == 0) {
        message(kImportTitle, import_no_images_text());
        return;
    }
    defer([this] {
        const auto path = ask_open_file(
            window_, {{"Ground Truth or Project", "json,geolabel"}},
            settings_.text(kProjectDirKey));
        if (!path) return;
        settings_.set_text(kProjectDirKey, folder_of(*path));
        import_ground_truth_file(*path);
    });
}

// The file read and matched to the images here; nothing changes until the
// preview's Import.
void Ui::import_ground_truth_file(const std::string& path) {
    if (session_.project().image_count() == 0) {
        message(kImportTitle, import_no_images_text());
        return;
    }
    const std::string name = name_of(path);
    GtPreview preview;
    preview.name = name;
    try {
        preview.gt = std::make_shared<Project>(load_project(from_utf8(path)));
    } catch (const std::exception& problem) {
        debug("GT import could not read " + path + ": " + problem.what());
        message(kImportTitle, import_unreadable_text(name, problem.what()));
        return;
    }
    if (preview.gt->label_count() == 0) {
        message(kImportTitle, import_no_labels_text(name));
        return;
    }
    preview.plan = plan_import(session_.project(), *preview.gt,
                               session_.header_reader());
    preview.summary = import_summary(preview.plan, name);
    preview.rows = import_rows(preview.plan);
    preview.can_import = can_import(preview.plan, session_.project());
    gt_preview_ = std::move(preview);
}

void Ui::draw_gt_preview() {
    if (!begin_dialog(kImportTitle)) return;
    GtPreview& preview = *gt_preview_;
    const float em = ImGui::GetFontSize();
    wrapped(preview.summary, 56.0f);
    ImGui::Spacing();

    if (ImGui::BeginTable("##images", 4, kListFlags,
                          ImVec2(em * 56.0f, em * 16.0f))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(kImportColumns[0], kFitted);
        ImGui::TableSetupColumn(kImportColumns[1], kFitted);
        ImGui::TableSetupColumn(kImportColumns[2], kFitted);
        ImGui::TableSetupColumn(kImportColumns[3], kShared);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(preview.rows.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd;
                 ++index) {
                const ImportRow& row = preview.rows[static_cast<size_t>(index)];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(row.image.c_str());
                ImGui::SetItemTooltip("%s", row.image_tooltip.c_str());
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(row.result.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(row.labels.c_str());
                ImGui::TableSetColumnIndex(3);
                path_text(row.where);
            }
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::BeginDisabled(!preview.can_import);
    const bool go = ImGui::Button(kImportButton, button_size()) ||
                    (preview.can_import &&
                     ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    ImGui::SetItemDefaultFocus();
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    end_dialog(go || cancel);
    if (go) {
        run_gt_import();
    } else if (cancel) {
        gt_preview_.reset();
    }
}

// The preview's Import: the labels added, those that landed on labels
// already here settled as File > Import Options... says - by hand, in a
// window of its own, when it says to ask.
void Ui::run_gt_import() {
    if (!gt_preview_) return;
    const GtPreview preview = std::move(*gt_preview_);
    gt_preview_.reset();
    const DuplicateOptions options = geolabeller::import_options(settings_);
    view::Session::GroundTruthImported done =
        session_.import_ground_truth(preview.plan, preview.name, options);
    const ImportResult& result = done.outcome.result;
    debug("ground truth imported from " + preview.name + ": " +
          std::to_string(result.labels_added) + " labels onto " +
          std::to_string(result.images) + " images, " +
          std::to_string(done.asked.size()) + " pairs to decide");
    if (done.asked.empty()) {
        session_.say(done.outcome.message, 12000);
        return;
    }
    review_duplicates(
        session_.project(), std::move(done.asked), "Already here", preview.name,
        options.distance_px,
        [this, result, both_kept = done.outcome.message, name = preview.name,
         step = done.step](bool answered, const std::vector<Overlap>& overlaps) {
            if (!answered) {
                session_.say(both_kept, 12000);
                return;
            }
            const SettledDuplicates settled =
                session_.settle_imported(overlaps, step);
            session_.say(import_message(result, name, settled.clause), 12000);
        });
}

// Model Review's Import: MainWindow._import_model_review. The labels as
// one undo step; the new ones on labels already here settled as File >
// Import Options... says, or in a window of its own; then the review
// window takes its notes and says what was done, and so does the status
// bar.
void Ui::import_model_review(std::vector<Chip> chips, std::string source) {
    const DuplicateOptions options = geolabeller::import_options(settings_);
    view::Session::ReviewImported done =
        session_.import_model_review(chips, source, options);
    debug("model review imported from " + source + ": " +
          std::to_string(done.result.label_ids.size()) + " labels made or changed, " +
          std::to_string(done.asked.size()) + " pairs to decide");
    const auto finish = [this, source](const VerdictImport& result,
                                       const std::string& clause) {
        const std::string summary = result.summary(source) + clause;
        review_->imported(result, summary);
        session_.say("Model review: " + summary, 12000);
    };
    if (done.asked.empty()) {
        finish(done.result, done.settled.clause);
        return;
    }
    review_duplicates(
        session_.project(), std::move(done.asked), "Already here", source,
        options.distance_px,
        [this, finish, result = std::move(done.result), both_kept = done.settled.clause,
         step = done.step](bool answered, const std::vector<Overlap>& overlaps) mutable {
            if (!answered) {
                finish(result, both_kept);
                return;
            }
            const SettledDuplicates settled =
                session_.settle_imported(overlaps, step, kReviewImportStepName);
            // A note names the label kept, not a duplicate removed (3.0.0).
            name_kept_labels(result, session_.project(), overlaps, settled.removed_new);
            finish(result, settled.clause);
        });
}

// -- Possible duplicate labels ----------------------------------------------------

// ``project`` still holds both labels of every pair; ``then`` is told
// what was decided, or that nothing was (both of every pair stay).
void Ui::review_duplicates(const Project& project, std::vector<Overlap> overlaps,
                           std::string old_name, std::string new_name,
                           double distance_px, DuplicatesDecided then) {
    DuplicateReview review;
    review.rows.reserve(overlaps.size());
    for (const Overlap& overlap : overlaps) {
        DuplicateReview::Row row;
        row.image = overlap.image_name();
        row.old_label = label_in_words(project, overlap.old_id);
        row.new_label = label_in_words(project, overlap.new_id);
        char distance[32];
        std::snprintf(distance, sizeof distance, "%.1f", overlap.distance);
        row.distance = distance;
        review.rows.push_back(std::move(row));
    }
    char within[32];
    std::snprintf(within, sizeof within, "%g", distance_px);
    const size_t count = overlaps.size();
    review.note = std::to_string(count) + " new label" +
                  (count == 1 ? "" : "s") + " landed within " + within +
                  " px of a label already here on the same image. Choose "
                  "what to keep for each; File > Import Options... sets the "
                  "distance and a standing answer.";
    review.overlaps = std::move(overlaps);
    review.old_name = std::move(old_name);
    review.new_name = std::move(new_name);
    review.then = std::move(then);
    duplicate_review_ = std::move(review);
}

void Ui::answer_duplicates(bool answered) {
    if (!duplicate_review_) return;
    const DuplicateReview review = std::move(*duplicate_review_);
    duplicate_review_.reset();
    if (review.then) review.then(answered, review.overlaps);
}

void Ui::draw_duplicate_review() {
    if (!begin_dialog(kDuplicatesTitle)) return;
    DuplicateReview& review = *duplicate_review_;
    const float em = ImGui::GetFontSize();
    wrapped(review.note, 60.0f);
    ImGui::Spacing();

    // What a row may keep, in the order its box lists them.
    const std::array<const char*, 3> kept{kKeepBoth, kKeepOld, kKeepNew};
    const std::array<std::string, 3> words{"Both", review.old_name,
                                           review.new_name};
    const auto set_all = [&](const char* keep) {
        for (Overlap& overlap : review.overlaps) overlap.keep = keep;
    };

    if (ImGui::BeginTable("##pairs", 5, kListFlags,
                          ImVec2(em * 60.0f, em * 18.0f))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Image", kShared);
        ImGui::TableSetupColumn((review.old_name + "##old").c_str(), kShared);
        ImGui::TableSetupColumn((review.new_name + "##new").c_str(), kShared);
        ImGui::TableSetupColumn("Distance (px)", kFitted);
        ImGui::TableSetupColumn("Keep", kFitted, em * 12.0f);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(review.rows.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd;
                 ++index) {
                const DuplicateReview::Row& row =
                    review.rows[static_cast<size_t>(index)];
                Overlap& overlap = review.overlaps[static_cast<size_t>(index)];
                ImGui::PushID(index);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                path_text(row.image);
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(row.old_label.c_str());
                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(row.new_label.c_str());
                ImGui::TableSetColumnIndex(3);
                ImGui::TextUnformatted(row.distance.c_str());
                ImGui::TableSetColumnIndex(4);
                size_t current = 0;
                for (size_t i = 0; i < kept.size(); ++i) {
                    if (overlap.keep == kept[i]) current = i;
                }
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##keep", words[current].c_str())) {
                    for (size_t i = 0; i < kept.size(); ++i) {
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Selectable(words[i].c_str(), i == current)) {
                            overlap.keep = kept[i];
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (ImGui::Button(("All: " + lowered(review.old_name) + "##old").c_str())) {
        set_all(kKeepOld);
    }
    ImGui::SameLine();
    if (ImGui::Button(("All: " + lowered(review.new_name) + "##new").c_str())) {
        set_all(kKeepNew);
    }
    ImGui::SameLine();
    if (ImGui::Button("All: both")) set_all(kKeepBoth);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const bool ok = ImGui::Button("OK", button_size());
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    // Cancel keeps both of every pair; what was imported stays.
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    end_dialog(ok || cancel);
    if (ok || cancel) answer_duplicates(ok);
}

// -- Combine Projects -------------------------------------------------------------

void Ui::combine_projects() { combine_ = CombineForm{}; }

// The Python app asks for the three files one after another, each under
// a caption of its own. The file windows used here have no caption to
// say which is being asked for, so the three are on one form.
void Ui::draw_combine() {
    if (!begin_dialog(kCombineTitle)) return;
    CombineForm& form = *combine_;
    const float em = ImGui::GetFontSize();
    wrapped("Two project files merged into a third. The project that is "
            "open is not changed.",
            44.0f);
    ImGui::Spacing();

    // ``which``: 0 the first project, 1 the second, 2 where to save.
    const auto row = [&](const char* label, int which) {
        std::string& path = which == 0   ? form.first
                            : which == 1 ? form.second
                                         : form.output;
        ImGui::PushID(which);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);
        ImGui::SameLine(em * 11.0f);
        ImGui::SetNextItemWidth(em * 28.0f);
        ImGui::InputText("##path", &path);
        ImGui::SameLine();
        if (ImGui::Button("Browse...")) {
            defer([this, which] {
                const std::vector<FileFilter> filters{
                    {"GeoLabeller Project", "geolabel"}};
                const std::string folder = settings_.text(kProjectDirKey);
                const auto chosen =
                    which == 2 ? ask_save_file(window_, filters, folder, "")
                               : ask_open_file(window_, filters, folder);
                if (!chosen || !combine_) return;
                settings_.set_text(kProjectDirKey, folder_of(*chosen));
                if (which == 0) {
                    combine_->first = *chosen;
                } else if (which == 1) {
                    combine_->second = *chosen;
                } else {
                    combine_->output = combined_file_name(*chosen);
                }
            });
        }
        ImGui::PopID();
    };
    row("First project", 0);
    row("Second project", 1);
    row("Save combined as", 2);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const bool ready =
        !form.first.empty() && !form.second.empty() && !form.output.empty();
    ImGui::BeginDisabled(!ready);
    const bool go = ImGui::Button("Combine", button_size());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    end_dialog(go || cancel);
    if (go) {
        const CombineForm chosen = std::move(form);
        combine_.reset();
        run_combine(chosen.first, chosen.second,
                    combined_file_name(chosen.output));
    } else if (cancel) {
        combine_.reset();
    }
}

// Both read, merged, the second's labels that landed on the first's
// settled as File > Import Options... says, and the result saved.
void Ui::run_combine(const std::string& first, const std::string& second,
                     const std::string& output) {
    const DuplicateOptions options = geolabeller::import_options(settings_);
    const std::string first_name = name_of(first);
    const std::string second_name = name_of(second);
    auto combined = std::make_shared<CombinedProjects>();
    std::vector<Overlap> asked;
    try {
        const Project one = load_project(from_utf8(first));
        const Project two = load_project(from_utf8(second));
        // A window cannot be waited for here: the pairs are taken down,
        // both of each kept, and decided before anything is saved.
        *combined = combine_and_settle(
            one, two, first_name, second_name, options,
            [&](std::vector<Overlap>& overlaps, const std::string&,
                const std::string&) {
                asked = overlaps;
                return false;
            });
    } catch (const std::exception& problem) {
        debug(std::string("combine failed: ") + problem.what());
        message(kCombineErrorTitle, combine_failed_text(problem.what()));
        return;
    }
    const auto finish = [this, combined, output](const std::string& clause) {
        try {
            geolabeller::save_project(combined->project, from_utf8(output));
        } catch (const std::exception& problem) {
            debug(std::string("combine failed: ") + problem.what());
            message(kCombineErrorTitle, combine_failed_text(problem.what()));
            return;
        }
        session_.wrote_file(from_utf8(output));
        const std::string output_name = name_of(output);
        debug("projects combined into " + output);
        message(kCombinedTitle,
                combined_summary(*combined, clause, output_name));
        session_.say(combined_status(output_name), 5000);
    };
    if (asked.empty()) {
        finish(combined->duplicates.clause);
        return;
    }
    review_duplicates(
        combined->project, std::move(asked), first_name, second_name,
        options.distance_px,
        [combined, finish, both_kept = combined->duplicates.clause](
            bool answered, const std::vector<Overlap>& overlaps) {
            if (!answered) {
                finish(both_kept);
                return;
            }
            const RemovedDuplicates removed =
                resolve_overlaps(combined->project, overlaps);
            finish(describe_duplicates(removed.removed_old, removed.removed_new,
                                       overlaps.size()));
        });
}

// -- the ground truth export ------------------------------------------------------

void Ui::export_ground_truth(bool labelled_only) {
    if (session_.project().label_count() == 0) {
        message(kExportTitle, no_labels_to_export_text());
        return;
    }
    defer([this, labelled_only] {
        const auto path = ask_save_file(window_, {{"JSON Files", "json"}},
                                        settings_.text(kExportDirKey), "");
        if (!path) return;
        settings_.set_text(kExportDirKey, folder_of(*path));
        write_ground_truth_file(ground_truth_file_name(*path), labelled_only);
    });
}

bool Ui::write_ground_truth_file(const std::string& path, bool labelled_only) {
    GroundTruthExport done;
    try {
        done = write_ground_truth(session_.project(), path, labelled_only);
    } catch (const std::exception& problem) {
        message(kExportErrorTitle, export_failed_text(problem.what()));
        return false;
    }
    if (!done.written) {
        message(kExportTitle, done.message);
        return false;
    }
    session_.wrote_file(from_utf8(path));
    debug("ground truth exported: " + std::to_string(done.labels) +
          " labels of " + std::to_string(done.images) + " images to " + path);
    session_.say(done.message, 3000);
    return true;
}

}  // namespace geolabeller::app
