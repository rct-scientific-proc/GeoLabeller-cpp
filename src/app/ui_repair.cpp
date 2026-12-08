// Images that are not where, or not what, the project recorded: Locate
// Missing Images, Remove Missing Images and Re-seat Labels to Imagery,
// with what is offered by itself after a project opens.

#include <algorithm>
#include <set>

#include <imgui.h>

#include "app/file_dialogs.h"
#include "app/ui.h"
#include "app/ui_parts.h"
#include "core/paths.h"
#include "core/relocate.h"
#include "core/reseat.h"

namespace geolabeller::app {

namespace {

constexpr const char* kLocateTitle = "Locate Missing Images";
constexpr const char* kRemoveTitle = "Remove Missing Images";
constexpr const char* kReseatTitle = "Re-seat Labels to Imagery";
constexpr const char* kNothingMissing =
    "Every image path in this project resolves on this machine.";

// A list in a dialog: the name column as wide as its names, the long
// ones (paths, results) sharing what is left - cut short, the whole of
// each in its tooltip - and every column the user's to drag wider.
constexpr ImGuiTableFlags kListFlags =
    ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
    ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable;
constexpr ImGuiTableColumnFlags kFitted = ImGuiTableColumnFlags_WidthFixed;
constexpr ImGuiTableColumnFlags kShared = ImGuiTableColumnFlags_WidthStretch;

ImVec2 list_size() {
    return ImVec2(ImGui::GetFontSize() * 46.0f, ImGui::GetFontSize() * 16.0f);
}

}  // namespace

// -- what the session found by itself ----------------------------------------------

void Ui::repair_housekeeping() {
    // After a project opens: its missing images are offered a search, and
    // files cropped since they were labelled a re-seat.
    if (auto missing = session_.take_missing_found()) locate_missing(&*missing);
    if (auto checked = session_.take_sizes_checked()) sizes_checked(*checked);
    // An unlabelled image whose file, read for the first time, is not what
    // its record says: the record follows the file, said on the status bar.
    if (!reseat_running_) {
        std::vector<std::string> behind = session_.take_records_behind();
        if (!behind.empty()) reseat_images(std::move(behind), true);
    }
}

// -- Locate Missing Images ---------------------------------------------------------

void Ui::locate_missing(const std::vector<std::string>* known) {
    Locate locate;
    if (known != nullptr) {
        for (const std::string& path : *known) {
            if (session_.project().has_image(path)) locate.paths.push_back(path);
        }
    } else {
        for (const ImageEntry* image : session_.look_for_missing()) {
            locate.paths.push_back(image->path);
        }
    }
    if (locate.paths.empty()) {
        message(kLocateTitle, kNothingMissing);
        return;
    }
    locate_ = std::move(locate);
}

void Ui::locate_search(const std::string& folder) {
    if (!locate_ || locate_->search) return;
    auto progress = std::make_shared<LocateProgress>();
    locate_->search = progress;
    auto records = std::make_shared<std::vector<ImageEntry>>(
        session_.records_of(locate_->paths));
    loader_.post([this, progress, records, folder,
                  read = session_.header_reader()] {
        std::vector<const ImageEntry*> images;
        for (const ImageEntry& record : *records) images.push_back(&record);
        const BasenameIndex index = build_basename_index(
            folder, wanted_names(images),
            [&progress](size_t seen, size_t hits) {
                progress->first = seen;
                progress->second = hits;
            });
        progress->first = 0;
        progress->second = images.size();
        progress->phase = 1;
        std::vector<Resolution> results = match_missing(
            images, index, header_verifier(read),
            [&progress](size_t done, size_t total) {
                progress->first = done;
                progress->second = total;
            });
        session_.deliver([this, progress, results = std::move(results)] {
            if (!locate_ || locate_->search != progress) return;
            locate_->search.reset();
            locate_->status.clear();
            locate_->results.clear();
            for (const Resolution& result : results) {
                locate_->results[result.old_path] = result;
            }
            locate_->found =
                static_cast<int>(found_resolutions(results).size());
        });
    });
}

void Ui::locate_from_one(const std::string& old_path,
                         const std::string& chosen) {
    if (!locate_ || locate_->search) return;
    auto progress = std::make_shared<LocateProgress>();
    progress->phase = 2;
    progress->second = locate_->paths.size();
    locate_->search = progress;
    auto records = std::make_shared<std::vector<ImageEntry>>(
        session_.records_of(locate_->paths));
    loader_.post([this, progress, records, old_path, chosen,
                  read = session_.header_reader()] {
        std::vector<const ImageEntry*> images;
        for (const ImageEntry& record : *records) images.push_back(&record);
        std::vector<Resolution> results = relocate_by_prefix(
            images, old_path, chosen, header_verifier(read), 100,
            [&progress](size_t done, size_t total) {
                progress->first = done;
                progress->second = total;
            });
        session_.deliver([this, progress, results = std::move(results)] {
            if (!locate_ || locate_->search != progress) return;
            locate_->search.reset();
            locate_->status.clear();
            locate_->results.clear();
            for (const Resolution& result : results) {
                locate_->results[result.old_path] = result;
            }
            locate_->found =
                static_cast<int>(found_resolutions(results).size());
        });
    });
}

void Ui::draw_locate() {
    if (!begin_dialog(kLocateTitle)) return;
    Locate& locate = *locate_;
    const bool busy = locate.search != nullptr;
    wrapped(locate_intro(locate.paths.size()), 46.0f);
    ImGui::Spacing();

    if (ImGui::BeginTable("##missing", 3, kListFlags, list_size())) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Image", kFitted);
        ImGui::TableSetupColumn("Recorded path", kShared);
        ImGui::TableSetupColumn("Result", kShared);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(locate.paths.size()));
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd;
                 ++row) {
                const std::string& path =
                    locate.paths[static_cast<size_t>(row)];
                ImGui::PushID(row);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (ImGui::Selectable(parse_path(path).name().c_str(),
                                      locate.selected == row,
                                      ImGuiSelectableFlags_SpanAllColumns)) {
                    locate.selected = row;
                }
                ImGui::TableSetColumnIndex(1);
                path_text(path);
                ImGui::TableSetColumnIndex(2);
                const auto result = locate.results.find(path);
                if (result == locate.results.end()) {
                    ImGui::TextDisabled("missing");
                } else {
                    ImGui::TextUnformatted(
                        result_text(result->second).c_str());
                    const std::string tip = result_tooltip(result->second);
                    if (!tip.empty()) ImGui::SetItemTooltip("%s", tip.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (busy) {
        const LocateProgress& progress = *locate.search;
        const size_t first = progress.first;
        const size_t second = progress.second;
        switch (progress.phase.load()) {
            case 0: locate.status = searching_status(first, second); break;
            case 1: locate.status = verifying_status(first, second); break;
            default: locate.status = applying_status(first, second); break;
        }
    }
    ImGui::TextDisabled("%s", locate.status.empty() ? " "
                                                    : locate.status.c_str());

    ImGui::BeginDisabled(busy);
    if (ImGui::Button("Search a folder...")) {
        defer([this] {
            const auto folder =
                ask_folder(window_, settings_.text("recent/image_dir"));
            if (folder) locate_search(*folder);
        });
    }
    ImGui::SetItemTooltip(
        "Walk a directory once and match the missing images by filename.");
    ImGui::SameLine();
    if (ImGui::Button("Locate one file...")) {
        const std::string old_path = locate.paths[static_cast<size_t>(
            std::clamp(locate.selected, 0,
                       static_cast<int>(locate.paths.size()) - 1))];
        session_.say("New location of " + parse_path(old_path).name(), 0);
        defer([this, old_path] {
            const auto chosen = ask_open_file(
                window_, {{"Imagery", "tif,tiff"}},
                settings_.text("recent/image_dir"));
            session_.clear_status();
            if (chosen) locate_from_one(old_path, *chosen);
        });
    }
    ImGui::SetItemTooltip(
        "Point at the new location of any one missing image; the path "
        "difference is applied to all of them.");
    ImGui::SameLine();
    const char* remove_text = "Remove From Project...";
    const float right = ImGui::GetWindowContentRegionMax().x -
                        ImGui::CalcTextSize(remove_text).x -
                        ImGui::GetStyle().FramePadding.x * 2.0f;
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    const bool to_removal = ImGui::Button(remove_text);
    ImGui::SetItemTooltip(
        "These images are not coming back: choose which to take out of the "
        "project, with their labels.");
    ImGui::EndDisabled();

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    ImGui::BeginDisabled(busy || locate.found == 0);
    const bool apply =
        ImGui::Button((apply_caption(static_cast<size_t>(locate.found)) +
                       "###apply")
                          .c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    // A search under way is left to finish into nothing.
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();

    if (apply) {
        end_dialog(true);
        apply_located();
        return;
    }
    if (cancel || to_removal) {
        const std::vector<std::string> paths = locate.paths;
        locate_.reset();
        end_dialog(true);
        if (to_removal) remove_missing(&paths);
        return;
    }
    end_dialog(false);
}

void Ui::apply_located() {
    if (!locate_) return;
    // In the list's order.
    std::vector<Resolution> results;
    for (const std::string& path : locate_->paths) {
        const auto result = locate_->results.find(path);
        if (result != locate_->results.end()) {
            results.push_back(result->second);
        }
    }
    locate_.reset();
    session_.relocate_images(found_resolutions(results));
}

// -- Remove Missing Images ---------------------------------------------------------

void Ui::remove_missing(const std::vector<std::string>* known) {
    std::vector<const ImageEntry*> missing;
    if (known != nullptr) {
        for (const std::string& path : *known) {
            if (const ImageEntry* image = session_.project().image(path)) {
                missing.push_back(image);
            }
        }
    } else {
        missing = session_.look_for_missing();
    }
    if (missing.empty()) {
        message(kRemoveTitle, kNothingMissing);
        return;
    }
    RemoveMissing dialog;
    dialog.project_images = session_.project().image_count();
    for (const ImageEntry* image : missing) {
        dialog.rows.push_back({image->path, parse_path(image->path).name(),
                               static_cast<int>(image->labels.size()), true});
    }
    remove_missing_ = std::move(dialog);
}

void Ui::draw_remove_missing() {
    if (!begin_dialog(kRemoveTitle)) return;
    RemoveMissing& dialog = *remove_missing_;
    wrapped(remove_intro(dialog.rows.size()), 46.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(230, 160, 40, 255));
    wrapped(remove_warning(dialog.rows.size(), dialog.project_images), 46.0f);
    ImGui::PopStyleColor();
    ImGui::Spacing();

    if (ImGui::BeginTable("##missing", 3, kListFlags, list_size())) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Image", kFitted);
        ImGui::TableSetupColumn("Labels", kFitted);
        ImGui::TableSetupColumn("Recorded path", kShared);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(dialog.rows.size()));
        while (clipper.Step()) {
            for (int index = clipper.DisplayStart; index < clipper.DisplayEnd;
                 ++index) {
                RemoveMissing::Row& row =
                    dialog.rows[static_cast<size_t>(index)];
                ImGui::PushID(index);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::Checkbox(row.name.c_str(), &row.ticked);
                ImGui::TableSetColumnIndex(1);
                ImGui::Text("%d", row.labels);
                ImGui::TableSetColumnIndex(2);
                path_text(row.path);
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }

    if (ImGui::Button("Tick All")) {
        for (auto& row : dialog.rows) row.ticked = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Untick All")) {
        for (auto& row : dialog.rows) row.ticked = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Only Those With Labels")) {
        for (auto& row : dialog.rows) row.ticked = row.labels > 0;
    }
    ImGui::SetItemTooltip(
        "Tick the images that have labels and untick the rest.");

    RemovalCounts counts;
    for (const auto& row : dialog.rows) {
        if (!row.ticked) continue;
        ++counts.images;
        counts.labels += static_cast<size_t>(row.labels);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    // Cancel first: it is the safe answer.
    const bool cancel = ImGui::Button("Cancel", button_size()) ||
                        escape_pressed() ||
                        ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    ImGui::BeginDisabled(counts.images == 0);
    const bool remove =
        ImGui::Button((remove_caption(counts) + "###remove").c_str());
    ImGui::EndDisabled();

    if (remove || cancel) {
        std::vector<std::string> chosen;
        if (remove && !cancel) {
            for (const auto& row : dialog.rows) {
                if (row.ticked) chosen.push_back(row.path);
            }
        }
        remove_missing_.reset();
        end_dialog(true);
        if (!chosen.empty()) session_.remove_missing_images(chosen);
        return;
    }
    end_dialog(false);
}

// -- Re-seat Labels to Imagery -----------------------------------------------------

void Ui::reseat_labels() {
    std::vector<std::string> paths = session_.images_with_recorded_size();
    if (paths.empty()) {
        report_ = Report{kReseatTitle, "", "No images to check."};
        return;
    }
    reseat_images(std::move(paths), false);
}

void Ui::reseat_images(std::vector<std::string> paths, bool quiet, Then then) {
    if (reseat_running_) return;
    reseat_running_ = true;
    if (paths.size() > 20) session_.say("Reading image headers...", 0);
    session_.plan_reseat_later(
        std::move(paths),
        [this, quiet, then = std::move(then)](std::vector<ReseatPlan> plans) {
            reseat_running_ = false;
            // The question is for labels and masks; an unlabelled image's
            // record follows its file without one.
            std::vector<ReseatPlan> regrids;
            for (const ReseatPlan& plan : plans) {
                if (plan.kind == ReseatKind::Regrid &&
                    (!plan.moves.empty() || !plan.dropped.empty())) {
                    regrids.push_back(plan);
                }
            }
            if (regrids.empty()) {
                finish_reseat(std::move(plans), quiet, then);
                return;
            }
            auto kept = std::make_shared<std::vector<ReseatPlan>>(
                std::move(plans));
            ask(kReseatTitle, reseat_regrid_question(regrids), "Yes", "No",
                [this, kept, quiet, then] {
                    finish_reseat(std::move(*kept), quiet, then);
                },
                [this, kept, quiet, then] {
                    for (ReseatPlan& plan : *kept) {
                        if (plan.kind == ReseatKind::Regrid &&
                            (!plan.moves.empty() || !plan.dropped.empty())) {
                            plan.decline();
                        }
                    }
                    finish_reseat(std::move(*kept), quiet, then);
                });
        });
}

void Ui::finish_reseat(std::vector<ReseatPlan> plans, bool quiet, Then then) {
    session_.apply_reseat_plans(plans);
    // Quiet or not, an image that could not be re-seated is explained in
    // front of the user.
    const bool unknown =
        std::any_of(plans.begin(), plans.end(), [](const ReseatPlan& plan) {
            return plan.kind == ReseatKind::Unknown;
        });
    if (!quiet || unknown) {
        report_ = Report{kReseatTitle, reseat_summary(plans),
                         reseat_report(plans)};
    }
    if (then) then();
}

void Ui::sizes_checked(const view::Session::SizesChecked& checked) {
    const Project& project = session_.project();
    if (checked.paths.empty()) {
        if (!checked.labelled_only) {
            session_.say("Every other image matches the project's record",
                         6000);
        }
        return;
    }
    std::vector<std::string> labelled;
    std::vector<std::string> rest;
    for (const std::string& path : checked.paths) {
        const ImageEntry* image = project.image(path);
        if (image == nullptr) continue;
        (image->labels.empty() ? rest : labelled).push_back(path);
    }
    if (labelled.empty() || !checked.labelled_only) {
        // Nothing to move, or the sweep after an accepted re-seat: the
        // records brought up to date with the files, said on the status
        // bar, no question.
        if (!rest.empty()) reseat_images(std::move(rest), true);
        return;
    }
    // What Yes would do, by how much where a look at a few of the files
    // can say.
    std::vector<ReseatPlan> looked;
    if (labelled.size() <= static_cast<size_t>(kReseatOfferLooks)) {
        looked = session_.plan_reseat_of(labelled);
    }
    ask(kReseatTitle,
        reseat_offer_question(checked.paths.size(), labelled.size(), looked),
        "Yes", "No",
        [this, paths = checked.paths] {
            reseat_images(paths, false, [this] {
                // A set of files cropped together: every other image's
                // record brought up to date too.
                session_.say(
                    "Checking every image against the project's record...",
                    10000);
                session_.check_sizes(false);
            });
        },
        [this] {
            session_.say("Labels not re-seated - File > Re-seat Labels to "
                         "Imagery... any time",
                         8000);
        });
}

void Ui::draw_report() {
    const std::string title = report_->title + "###report";
    if (!begin_dialog(title.c_str())) return;
    if (!report_->headline.empty()) {
        wrapped(report_->headline, 46.0f);
        ImGui::Spacing();
    }
    const float width = ImGui::GetFontSize() * 46.0f;
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const int lines = 1 + static_cast<int>(std::count(
                              report_->text.begin(), report_->text.end(), '\n'));
    const float height = std::min(line * static_cast<float>(lines + 1),
                                  ImGui::GetFontSize() * 22.0f);
    if (ImGui::BeginChild("##report", ImVec2(width, height),
                          ImGuiChildFlags_None,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::TextUnformatted(report_->text.c_str());
    }
    ImGui::EndChild();
    ImGui::Spacing();
    const bool done = ImGui::Button("OK", button_size()) || escape_pressed() ||
                      ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    ImGui::SetItemDefaultFocus();
    if (done) report_.reset();
    end_dialog(done);
}

}  // namespace geolabeller::app
