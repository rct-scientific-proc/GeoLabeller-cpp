// Everything modal: questions, prompts, the list editors, Go to
// Coordinates - and the two windows that float (Display Settings, the
// shortcut reference).
//
// One dialog is up at a time, the most pressing first; one that raises
// another (the class editor asking before it deletes labels) closes
// itself and lets the other take its place.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_set>

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "app/ui.h"
#include "app/ui_parts.h"
#include "core/goto_location.h"
#include "core/paths.h"
#include "core/version.h"
#include "raster/gdal_env.h"

namespace geolabeller::app {

namespace {

std::string trimmed(const std::string& text) {
    size_t first = 0;
    size_t last = text.size();
    const auto blank = [](char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r';
    };
    while (first < last && blank(text[first])) ++first;
    while (last > first && blank(text[last - 1])) --last;
    return text.substr(first, last - first);
}

// The list as it will be kept: trimmed, no blanks, no name twice.
std::vector<std::string> cleaned(const std::vector<std::string>& items) {
    std::vector<std::string> kept;
    std::unordered_set<std::string> seen;
    for (const std::string& item : items) {
        const std::string name = trimmed(item);
        if (name.empty() || !seen.insert(name).second) continue;
        kept.push_back(name);
    }
    return kept;
}

struct ShortcutSection {
    const char* title;
    std::vector<std::pair<const char*, const char*>> rows;
};

const std::vector<ShortcutSection>& shortcut_sections() {
    static const std::vector<ShortcutSection> sections = {
        {"File Operations",
         {{"Ctrl+N", "New Project"},
          {"Ctrl+Shift+P", "Open Project"},
          {"Ctrl+S", "Save Project"},
          {"Ctrl+Shift+S", "Save Project As"},
          {"Ctrl+O", "Add Image (GeoTIFF)"},
          {"Ctrl+Shift+O", "Add Directory"},
          {"Ctrl+Q", "Exit"}}},
        {"Edit",
         {{"Ctrl+Z", "Undo the last edit (labels, flags, presets, waypoints)"},
          {"Ctrl+Y", "Redo"},
          {"Ctrl+Shift+Z", "Redo"}}},
        {"Navigation",
         {{"Mouse Wheel", "Zoom in/out"},
          {"Click + Drag", "Pan (in Pan mode)"},
          {"Right-click", "Context menu"},
          {"Ctrl+G", "Go to a latitude/longitude"},
          {"Ctrl+Shift+W", "Add waypoint by coordinates"},
          {"Ctrl+D", "Display Settings for the selected group"},
          {"Ctrl+B", "Show/hide the snippet sidebar"}}},
        {"Mode Switching",
         {{"P", "Pan mode"},
          {"L", "Label mode"},
          {"C", "Cycle mode (group-based)"},
          {"V", "View Cycle (the selected group's images on screen)"},
          {"Shift+C",
           "Labeled Cycle (the selected group's images that have labels)"},
          {"Shift+O",
           "Object Cycle (the images the linked label under the pointer is "
           "on, from its own)"},
          {"W", "Waterfall (the group one image at a time, as stored on disk)"},
          {"R", "Ruler mode"}}},
        {"Labeling (Label & Cycle modes)",
         {{"Left-click", "Place label"},
          {"Right-click label", "Label options (remove, link, describe)"},
          {"Right-click + drag", "Pan the view"},
          {"Ctrl+Left-click label", "Label options (Cycle modes)"},
          {"1-9", "Quick-switch to class 1-9"},
          {"Shift+1-9", "Description preset 1-9; again for none"},
          {"Shift+0", "No description (new labels get none)"},
          {"Right-click label > Move", "Then click its new position"},
          {"Escape", "Cancel link mode, or a move"}}},
        {"Chain Linking",
         {{"K", "Toggle chain-link (any labeling mode)"},
          {"Left-click label", "Add to chain (first click anchors)"},
          {"N", "Finish this chain, start a new one"},
          {"Escape", "Exit chain-link (links are kept)"}}},
        {"Cycle Modes (Cycle / View Cycle / Labeled Cycle / Waterfall)",
         {{"Space", "Next image (hides the one the cycle showed)"},
          {"Ctrl+Space", "Go back to previous layer"},
          {"Left-click", "Place label"},
          {"Right-click label", "Label options (remove, link, describe)"},
          {"Right-click + drag", "Pan around"},
          {"Mouse wheel", "Zoom in/out"}}},
        {"Waterfall Mode",
         {{"W", "Start on the selected group (from its bottom image)"},
          {"Space", "Next image, the whole of it framed"},
          {"Ctrl+Space", "Previous image"},
          {"Each image",
           "As its pixels are stored on disk: row 0 at the top, not turned "
           "to north-up"},
          {"Left-click",
           "Place label (lat/lon from the file's georeferencing)"}}},
        {"Measuring",
         {{"Shift + Drag", "Measure distance, without changing mode"},
          {"Escape", "Clear the measurement or the go-to marker"}}},
        {"Waypoints",
         {{"Right-click map", "Add waypoint here (georeferenced places)"},
          {"Ctrl+Shift+W", "Add waypoint by coordinate"},
          {"Right-click marker", "Go to / Rename / Remove"},
          {"Double-click in panel", "Fly to that waypoint"},
          {"Show on map", "Hide or show every waypoint marker"},
          {"Export > Waypoints (GPX)...", "Write every waypoint to a GPX file"},
          {"Export > Labels (KML)...",
           "Write every label with ground to a KML file"},
          {"File > Import Waypoints...",
           "Add the waypoints in a GPX file or another project"}}},
        {"Layer Panel",
         {{"Checkbox", "Toggle layer/group visibility"},
          {"Right-click group", "Select/Unselect, Expand/Collapse all"},
          {"Right-click layer", "Zoom to layer, Remove (deletes from project)"},
          {"Drag & Drop", "Reorder layers/groups"}}},
        {"Labeled Images Panel",
         {{"Checkbox", "Toggle image visibility (synced)"},
          {"Right-click label", "Zoom to label or layer"},
          {"Right-click group", "Select/Unselect all in group"}}},
        {"Snippet Editor",
         {{"Space",
           "Next snippet (Single view)"},
          {"Ctrl+Space",
           "Previous snippet (Single view)"},
          {"1-5",
           "Rate confidence, 1 lowest; then next, if Advance is ticked"},
          {"0",
           "Clear the confidence rating"},
          {"A",
           "Review: accept, then next (Single view)"},
          {"X",
           "Review: reject, then next"},
          {"F",
           "Review: look at again, then next"},
          {"Ctrl+1-9",
           "Label class by its place in the list (whole object)"},
          {"J",
           "Show on Map: the snippet in hand on the main window's map"},
          {"Right-click (list, linked row)",
           "Show that snippet on the map"},
          {"O / P / G / D / M / V",
           "Tool: Orient / Paint masks / Polygon / Wand / Measure / Move label"},
          {"Click (Wand)",
           "Take the connected pixels that look like this one"},
          {"Right-click (Wand)",
           "Take them out of the mask"},
          {"Drag (Wand)",
           "Right for more, left for less, before letting go"},
          {"Click (Polygon)",
           "Add a corner; double-click or Enter fills it"},
          {"Right-click (Polygon)",
           "First click: cut the shape out. After: take back a corner"},
          {"Backspace / Escape",
           "Polygon: take back a corner / give it up"},
          {"Left-drag",
           "Paint a mask, draw a heading, or measure"},
          {"[ / ]",
           "Brush smaller / larger"},
          {"H (hold)",
           "Look under the masks"},
          {"Click (Move label)",
           "Put the label there, on its own image"},
          {"Right-drag",
           "Erase the mask (Paint)"},
          {"Right-click",
           "Clear the heading (Orient) or the size (Measure)"},
          {"L / W",
           "Measure: the next line is the length / the width"},
          {"Ctrl+Enter",
           "Notes: store the description being typed"},
          {"Enter",
           "Notes: store the Group ID being typed"},
          {"Escape",
           "Notes: put back what was stored"},
          {"Shift+drag",
           "Pan the zoomed snippet"},
          {"Mouse wheel",
           "Zoom to the cursor; kept until Fit"},
          {"Double-click",
           "Open a grid cell in the Single view"},
          {"Click (Grid, Review)",
           "Reject the snippet; again takes it back"},
          {"Right-click (Grid, Review)",
           "Flag the snippet to look at again"},
          {"A (Grid, Review)",
           "Accept the rest of the page, then the next"},
          {"Ctrl+Z",
           "Undo - one history with the main window"},
          {"Ctrl+Y",
           "Redo"},
          {"Ctrl+S",
           "Save Project"}}},
        {"Keeping Labels Tidy",
         {{"Labels > Rename Class...",
           "A new name for a class on every label that has it; a name "
           "already there merges the two"},
          {"Labels > Clean Close Labels...",
           "Every two labels within a distance on one image, side by side: "
           "keep both, remove one, or both"},
          {"Left / Right", "Clean Close Labels: the previous / next pair"},
          {"K", "Clean Close Labels: keep both, then the next pair"},
          {"1 / 2 / 3",
           "Clean Close Labels: remove the left / the right / both (one undo "
           "step each)"},
          {"View > Label Markers",
           "A linked object as one marker (counting its views), the other "
           "views as dots or not drawn; or every label"},
          {"Ctrl + rest on a label",
           "Its snippet beside the cursor (View > Hover Snippet sets the "
           "size, or Off)"}}},
        {"Model Review (Labels > Model Review...)",
         {{"Ctrl+O",
           "Open a file of the model's mistakes"},
          {"Left-click chip",
           "Give it the active label"},
          {"Labels panel (left)",
           "Click a class: the active label, onto the picked chips or the cursor's; type in its box to shorten the list, Enter takes the first"},
          {"Drag a class (Labels panel)",
           "Put it under the key you want; Ignore stays on top, and the order is yours from then on"},
          {"Shift+Left-click",
           "Label every chip from the last click to this"},
          {"Ctrl+Left-click",
           "Pick a chip without labelling; a key then labels the picked"},
          {"1-9",
           "The class at that place in the list: onto the picked chips, or the chip under the cursor (then the next)"},
          {"Shift+1-9",
           "The tenth to the eighteenth class, the same way"},
          {"Show: list",
           "All, To look at, Labelled, Ignored; Reviewed before, Changed, Already in project - those three whatever the Show boxes say; one entry per labelled class"},
          {"0",
           "Ignore: looked at, nothing to label"},
          {"Arrows / Home / End",
           "Move the cursor from chip to chip; past the page's end it turns the page"},
          {"Enter",
           "The active label onto the chip under the cursor, then the next"},
          {"Space",
           "The next chip, this one left as it is"},
          {"I",
           "Ignore the rest of the page, then the next page"},
          {"R",
           "Measure: two clicks on the Details picture give the length between them, in metres by the image's georeferencing and in pixels (pixels alone without); a right-click clears"},
          {"M",
           "Show the chip in hand on its whole image, in a window: the wheel zooms, a drag pans, F fits, Escape closes"},
          {"Train on verdicts button",
           "A model learned from the verdicts suggests a class for the chips left; Suggest runs it again; Save snippets reads the chips ahead"},
          {"S",
           "Accept the suggested class: onto the picked chips, or the chip under the cursor (then the next)"},
          {"Double-click chip",
           "Put the label's centre there, on the object (it does not label)"},
          {"Auto-center button",
           "Move the picked chips' centres (or the page's) onto what stands out"},
          {"Right-click / Delete",
           "Take a verdict back, and the centre with it"},
          {"Escape / Ctrl+A",
           "Pick none / every chip on the page"},
          {"PageDown / PageUp",
           "Next / previous page of chips"},
          {"Show already in project",
           "Chips with a label on their image within Labelled within (blue frame); Details marks the labels, and ticks a new label beside them"},
          {"Show reviewed",
           "Chips the file notes as imported or ignored, shaded"},
          {"Ctrl+Enter",
           "Import to project: the labels, and each chip's note into the file"},
          {"Ctrl+Z",
           "Take back the last thing done here - a verdict, a run, a centre move; then undo in the main window's history"},
          {"Ctrl+Y",
           "Redo, likewise"},
          {"Ctrl+S",
           "Save Project"}}},
        {"Finding Objects (Labels > Find Objects...)",
         {{"Train",
           "Learn the classes from the labels: an image with any label counts as fully "
           "labelled, the rest of it as background"},
          {"Group, then Find Objects",
           "Choose a group of the Layers panel and look at its images nobody has labelled; "
           "the proposals open in Model Review"},
          {"Ignore (Model Review)",
           "Learnt as background the next time it trains"}}},
        {"Help", {{"F1", "Show this help"}}},
    };
    return sections;
}

// The F1 window's tips, under the sections.
const char* const kShortcutTips[] = {
    "Layers default to hidden when loading - expand groups and check to display",
    "Turning on a layer automatically checks its parent groups",
    "Add Directory creates a root group named after the selected folder",
    "Visibility syncs between Layer Panel and Labeled Images Panel",
};

// Items of the given heights, in their order, dealt into ``columns`` runs
// (some perhaps empty) whose tallest is as short as it can be. The first
// item of each run.
std::vector<size_t> column_starts(const std::vector<double>& heights, int columns) {
    const size_t n = heights.size();
    const size_t k = static_cast<size_t>(std::max(1, columns));
    std::vector<double> prefix(n + 1, 0.0);
    for (size_t i = 0; i < n; ++i) prefix[i + 1] = prefix[i] + heights[i];
    const double none = std::numeric_limits<double>::infinity();
    // best[c][i]: the tallest run, the first i items in c runs at their best.
    std::vector<std::vector<double>> best(k + 1, std::vector<double>(n + 1, none));
    std::vector<std::vector<size_t>> cut(k + 1, std::vector<size_t>(n + 1, 0));
    best[0][0] = 0.0;
    for (size_t c = 1; c <= k; ++c) {
        for (size_t i = 0; i <= n; ++i) {
            for (size_t j = 0; j <= i; ++j) {
                const double tallest = std::max(best[c - 1][j], prefix[i] - prefix[j]);
                if (tallest < best[c][i]) {
                    best[c][i] = tallest;
                    cut[c][i] = j;
                }
            }
        }
    }
    std::vector<size_t> starts(k, 0);
    size_t end = n;
    for (size_t c = k; c >= 1; --c) {
        starts[c - 1] = cut[c][end];
        end = cut[c][end];
    }
    return starts;
}

}  // namespace

// -- raising them ---------------------------------------------------------------------

void Ui::message(std::string title, std::string text) {
    debug(title + ": " + text);
    message_ = Message{std::move(title), std::move(text)};
}

void Ui::ask(std::string title, std::string text, std::string yes,
             std::string no, Then on_yes, Then on_no) {
    question_ = Question{std::move(title), std::move(text), std::move(yes),
                         std::move(no),    std::move(on_yes), std::move(on_no)};
}

void Ui::prompt(std::string title, std::string label, std::string initial,
                bool multiline, std::function<void(const std::string&)> ok) {
    prompt_ = Prompt{std::move(title), std::move(label), std::move(initial),
                     multiline, std::move(ok)};
}

void Ui::edit_classes() {
    ListEdit edit;
    edit.kind = ListEdit::Kind::Classes;
    edit.items = session_.project().classes;
    list_edit_ = std::move(edit);
}

void Ui::edit_descriptions() {
    ListEdit edit;
    edit.kind = ListEdit::Kind::Descriptions;
    edit.items = session_.project().descriptions;
    list_edit_ = std::move(edit);
}

void Ui::edit_mask_names() {
    ListEdit edit;
    edit.kind = ListEdit::Kind::MaskNames;
    edit.items = session_.mask_name_presets();
    list_edit_ = std::move(edit);
}

void Ui::rename_class() {
    const Project& project = session_.project();
    if (project.classes.empty()) {
        message("Rename Class",
                "The project has no classes yet; Labels > Edit Classes... "
                "adds them.");
        return;
    }
    RenameClass rename;
    const auto found = std::find(project.classes.begin(), project.classes.end(),
                                 session_.current_class());
    rename.index = found == project.classes.end()
                       ? 0
                       : static_cast<int>(found - project.classes.begin());
    rename.name = project.classes[static_cast<size_t>(rename.index)];
    rename_class_ = std::move(rename);
}

void Ui::go_to_coordinates(bool as_waypoint) {
    GoTo go;
    go.waypoint = as_waypoint;
    if (!as_waypoint) go.text = goto_last_text_;
    go.width_m = static_cast<int>(std::lround(session_.goto_width_m()));
    goto_ = std::move(go);
}

// -- drawing them ---------------------------------------------------------------------

void Ui::dialogs() {
    if (message_) {
        draw_message();
    } else if (question_) {
        draw_question();
    } else if (changed_on_disk_) {
        draw_changed_on_disk();
    } else if (unsaved_) {
        draw_unsaved();
    } else if (prompt_) {
        draw_prompt();
    } else if (export_run_) {
        draw_export_progress();
    } else if (subimage_size_) {
        draw_subimage_size();
    } else if (optimize_) {
        draw_optimize();
    } else if (h5_form_) {
        draw_h5_export();
    } else if (move_question_) {
        draw_move_question();
    } else if (report_) {
        draw_report();
    } else if (locate_) {
        draw_locate();
    } else if (remove_missing_) {
        draw_remove_missing();
    } else if (list_edit_) {
        draw_list_edit();
    } else if (rename_class_) {
        draw_rename_class();
    } else if (goto_) {
        draw_goto();
    } else if (import_options_) {
        draw_import_options();
    } else if (duplicate_review_) {
        draw_duplicate_review();
    } else if (gt_preview_) {
        draw_gt_preview();
    } else if (combine_) {
        draw_combine();
    } else if (about_open_) {
        draw_about();
    }
    draw_display();
    draw_shortcuts();
}

void Ui::draw_message() {
    const std::string title = message_->title + "###message";
    if (!begin_dialog(title.c_str())) return;
    wrapped(message_->text);
    ImGui::Spacing();
    const bool done = ImGui::Button("OK", button_size()) || escape_pressed() ||
                      ImGui::IsKeyPressed(ImGuiKey_Enter, false);
    ImGui::SetItemDefaultFocus();
    if (done) message_.reset();
    end_dialog(done);
}

void Ui::draw_question() {
    const std::string title = question_->title + "###question";
    if (!begin_dialog(title.c_str())) return;
    wrapped(question_->text);
    ImGui::Spacing();
    Then chosen;
    bool done = false;
    if (ImGui::Button(question_->yes.c_str(), button_size())) {
        chosen = question_->on_yes;
        done = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(question_->no.c_str(), button_size()) || escape_pressed()) {
        chosen = question_->on_no;
        done = true;
    }
    if (done) question_.reset();
    end_dialog(done);
    // After the question is gone: the answer may raise another.
    if (done && chosen) chosen();
}

void Ui::draw_unsaved() {
    if (!begin_dialog("Unsaved Changes")) return;
    const std::filesystem::path& file = session_.project_file();
    const std::string name =
        file.empty() ? std::string("this project") : to_utf8(file.filename());
    wrapped("Save changes to " + name + " before you " + unsaved_->action + "?");
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    wrapped("Labels, masks and other edits made since the last save will be "
            "lost if you don't save them.");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    Then then;
    int choice = 0;     // 1 save, 2 discard, 3 cancel
    if (ImGui::Button("Save", button_size())) choice = 1;
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    if (ImGui::Button("Discard", button_size())) choice = 2;
    ImGui::SameLine();
    if (ImGui::Button("Cancel", button_size()) || escape_pressed()) choice = 3;
    if (choice != 0) {
        then = std::move(unsaved_->then);
        unsaved_.reset();
    }
    end_dialog(choice != 0);
    // "Save" goes ahead only if the save happened: a Save As the user
    // cancels, or a save that fails, keeps the project open.
    if (choice == 1) save_project(std::move(then));
    if (choice == 2 && then) then();
}

// Save is about to replace the project's file, and it is not the file
// this window last read or wrote.
void Ui::draw_changed_on_disk() {
    if (!begin_dialog("Save Project###changedondisk")) return;
    wrapped(to_utf8(changed_on_disk_->file.filename()) +
            " was changed on disk since you opened it - another window or "
            "another person saved it.");
    ImGui::Spacing();
    int choice = 0;     // 1 replace, 2 save as, 3 cancel
    if (ImGui::Button("Replace it", button_size())) choice = 1;
    ImGui::SameLine();
    if (ImGui::Button("Save As...", button_size())) choice = 2;
    ImGui::SameLine();
    // Cancel is the safe answer, and the one Enter and Escape give.
    if (ImGui::Button("Cancel", button_size()) || escape_pressed() ||
        ImGui::IsKeyPressed(ImGuiKey_Enter, false)) {
        choice = 3;
    }
    ImGui::SetItemDefaultFocus();
    ChangedOnDisk asked;
    if (choice != 0) {
        asked = std::move(*changed_on_disk_);
        changed_on_disk_.reset();
    }
    end_dialog(choice != 0);
    if (choice == 1) save_to(asked.file, std::move(asked.then), true);
    if (choice == 2) save_project_as(std::move(asked.then));
}

void Ui::draw_prompt() {
    const std::string title = prompt_->title + "###prompt";
    if (!begin_dialog(title.c_str())) return;
    wrapped(prompt_->label);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool accepted = false;
    const float width = ImGui::GetFontSize() * 26.0f;
    if (prompt_->multiline) {
        accepted = ImGui::InputTextMultiline(
            "##text", &prompt_->text, ImVec2(width, ImGui::GetFontSize() * 7.0f),
            ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::TextDisabled("Ctrl+Enter stores it");
    } else {
        ImGui::SetNextItemWidth(width);
        accepted = ImGui::InputText("##text", &prompt_->text,
                                    ImGuiInputTextFlags_EnterReturnsTrue);
    }
    ImGui::Spacing();
    if (ImGui::Button("OK", button_size())) accepted = true;
    ImGui::SameLine();
    const bool cancelled =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    std::function<void(const std::string&)> ok;
    std::string text;
    if (accepted) {
        ok = std::move(prompt_->ok);
        text = prompt_->text;
    }
    const bool done = accepted || cancelled;
    if (done) prompt_.reset();
    end_dialog(done);
    if (ok) ok(text);
}

void Ui::draw_move_question() {
    if (!begin_dialog("Move Label to Another Image")) return;
    wrapped(move_question_->plan.question, 34.0f);
    ImGui::Spacing();
    ImGui::Checkbox("Warn me before moving a label to another image",
                    &move_question_->keep_warning);
    ImGui::Spacing();
    int choice = 0;
    if (ImGui::Button("Move", button_size())) choice = 1;
    ImGui::SameLine();
    if (ImGui::Button("Cancel", button_size()) || escape_pressed()) choice = 2;
    ImGui::SetItemDefaultFocus();
    if (choice == 1) {
        session_.apply_move(move_question_->plan, move_question_->keep_warning);
    } else if (choice == 2) {
        session_.cancel_move_question();
    }
    if (choice != 0) move_question_.reset();
    end_dialog(choice != 0);
}

void Ui::draw_list_edit() {
    ListEdit& edit = *list_edit_;
    const char* title = "Edit Classes###list_edit";
    const char* hint =
        "A class's place in the list is its key: 1-9. Removing a class "
        "deletes all its labels. A changed name is a class removed and "
        "another added: to rename a class and keep its labels, use Labels > "
        "Rename Class...";
    const char* add = "Add class";
    if (edit.kind == ListEdit::Kind::Descriptions) {
        title = "Edit Descriptions###list_edit";
        hint = "The active preset (the Description box, or Shift+1-9; "
               "Shift+0 for none) is applied to every newly placed label. "
               "The first nine map to Shift+1-9. Removing a preset never "
               "changes existing labels.";
        add = "Add description";
    } else if (edit.kind == ListEdit::Kind::MaskNames) {
        title = "Edit Mask Names###list_edit";
        hint = "The Snippet Editor offers these when a mask is added, and a "
               "name typed there joins the list. Renaming or removing a name "
               "never changes a mask already painted - it only changes what "
               "is offered next.";
        add = "Add name";
    }
    if (!begin_dialog(title)) return;
    wrapped(hint, 28.0f);
    ImGui::Spacing();

    const float width = ImGui::GetFontSize() * 18.0f;
    int remove = -1;
    int up = -1;
    int down = -1;
    ImGui::BeginChild("##items",
                      ImVec2(width + ImGui::GetFontSize() * 10.0f,
                             ImGui::GetFrameHeightWithSpacing() * 10.0f));
    for (int i = 0; i < static_cast<int>(edit.items.size()); ++i) {
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%2d", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(width);
        if (edit.focus == i) {
            ImGui::SetKeyboardFocusHere();
            edit.focus = -1;
        }
        ImGui::InputText("##item", &edit.items[static_cast<size_t>(i)]);
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) up = i;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == static_cast<int>(edit.items.size()));
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) down = i;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Remove")) remove = i;
        ImGui::PopID();
    }
    if (edit.items.empty()) ImGui::TextDisabled("Nothing here yet");
    ImGui::EndChild();
    if (up > 0) {
        std::swap(edit.items[static_cast<size_t>(up)],
                  edit.items[static_cast<size_t>(up) - 1]);
    }
    if (down >= 0 && down + 1 < static_cast<int>(edit.items.size())) {
        std::swap(edit.items[static_cast<size_t>(down)],
                  edit.items[static_cast<size_t>(down) + 1]);
    }
    if (remove >= 0) {
        edit.items.erase(edit.items.begin() + remove);
    }
    if (ImGui::Button(add)) {
        edit.items.emplace_back();
        edit.focus = static_cast<int>(edit.items.size()) - 1;
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    bool accepted = ImGui::Button("OK", button_size()) || script_accept();
    ImGui::SameLine();
    const bool cancelled =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    if (accepted && edit.kind == ListEdit::Kind::Classes) {
        // Not with a class of the export's own name: said, and the list
        // stays open to put right.
        const std::vector<std::string> names = cleaned(edit.items);
        if (std::find(names.begin(), names.end(), kReservedClass) !=
            names.end()) {
            message(kReservedClassTitle, reserved_class_text());
            accepted = false;
        }
    }
    end_dialog(accepted || cancelled);
    if (accepted) {
        apply_list_edit();
    } else if (cancelled) {
        list_edit_.reset();
    }
}

void Ui::apply_list_edit() {
    const ListEdit edit = std::move(*list_edit_);
    list_edit_.reset();
    const std::vector<std::string> items = cleaned(edit.items);
    switch (edit.kind) {
        case ListEdit::Kind::Descriptions:
            session_.set_descriptions(items);
            return;
        case ListEdit::Kind::MaskNames:
            session_.set_mask_names(items);
            return;
        case ListEdit::Kind::Classes:
            break;
    }
    // A class taken off the list takes its labels with it: asked first.
    std::vector<std::string> removed;
    for (const std::string& name : session_.project().classes) {
        if (std::find(items.begin(), items.end(), name) == items.end()) {
            removed.push_back(name);
        }
    }
    const int labels = session_.labels_of_classes(removed);
    if (labels == 0) {
        session_.set_classes(items);
        return;
    }
    ask("Remove Classes",
        "Removing classes will delete " + std::to_string(labels) +
            " labels. Continue?",
        "Yes", "No", [this, items] { session_.set_classes(items); });
}

void Ui::draw_rename_class() {
    if (!begin_dialog("Rename Class")) return;
    const Project& project = session_.project();
    RenameClass& rename = *rename_class_;
    if (project.classes.empty()) {
        rename_class_.reset();
        end_dialog(true);
        return;
    }
    rename.index =
        std::clamp(rename.index, 0, static_cast<int>(project.classes.size()) - 1);
    const std::string old_name = project.classes[static_cast<size_t>(rename.index)];
    const float width = ImGui::GetFontSize() * 16.0f;
    wrapped("Every label of the class takes the new name, on every image. "
            "The class keeps its place in the list, and so its colour. A name "
            "the project already has merges the two classes under it.",
            26.0f);
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Class:");
    ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("##class", old_name.c_str())) {
        for (int i = 0; i < static_cast<int>(project.classes.size()); ++i) {
            const std::string& name = project.classes[static_cast<size_t>(i)];
            if (ImGui::Selectable(name.c_str(), i == rename.index)) {
                rename.index = i;
                rename.name = name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("New name:");
    ImGui::SameLine(ImGui::GetFontSize() * 6.0f);
    ImGui::SetNextItemWidth(width);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool accepted = ImGui::InputText("##name", &rename.name,
                                     ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string new_name = trimmed(rename.name);
    const int count = session_.labels_of_classes({old_name});
    ImGui::TextDisabled("%d label%s of this class", count,
                        count == 1 ? "" : "s");
    const bool usable = !new_name.empty() && new_name != old_name;
    const bool joins =
        usable && std::find(project.classes.begin(), project.classes.end(),
                            new_name) != project.classes.end();
    if (joins) {
        wrapped("'" + new_name + "' is a class already: the " + old_name +
                    " labels will join it, and the project will have one "
                    "class, " + new_name + ".",
                26.0f);
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!usable);
    if (ImGui::Button("Rename", button_size())) accepted = true;
    ImGui::EndDisabled();
    if (script_accept()) accepted = true;
    ImGui::SameLine();
    const bool cancelled =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    accepted = accepted && usable;
    if (accepted && new_name == kReservedClass) {
        // Said, and the dialog stays for another name.
        message(kReservedClassTitle, reserved_class_text());
        accepted = false;
    }
    if (accepted || cancelled) rename_class_.reset();
    end_dialog(accepted || cancelled);
    if (!accepted) return;

    const bool merges = std::find(project.classes.begin(), project.classes.end(),
                                  new_name) != project.classes.end();
    if (!merges) {
        session_.rename_class(old_name, new_name);
        return;
    }
    const int there = session_.labels_of_classes({new_name});
    ask("Merge Classes",
        "'" + new_name + "' is a class already. The " + std::to_string(count) +
            " " + old_name + (count == 1 ? " label" : " labels") +
            " will become " + new_name +
            ", beside the " + std::to_string(there) +
            " it has, and the project will have one class, " + new_name +
            ". Merge them?",
        "Yes", "No", [this, old_name, new_name] {
            session_.rename_class(old_name, new_name);
        });
}

void Ui::draw_goto() {
    GoTo& go = *goto_;
    const char* title = go.waypoint ? "Add Waypoint" : "Go to Coordinates";
    if (!begin_dialog(title)) return;
    const float width = ImGui::GetFontSize() * 22.0f;
    if (go.waypoint) {
        ImGui::TextUnformatted("Name:");
        ImGui::SetNextItemWidth(width);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputTextWithHint("##name", "(named by its number when left empty)",
                                 &go.name);
    }
    ImGui::TextUnformatted("Latitude / longitude:");
    ImGui::SetNextItemWidth(width);
    if (!go.waypoint && ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool accepted = ImGui::InputTextWithHint("##place", "40.7536, -73.9832",
                                             &go.text,
                                             ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SetItemTooltip(
        "Decimal degrees, hemisphere letters or degrees/minutes/seconds:\n"
        "  40.7536, -73.9832\n"
        "  40.7536N 73.9832W\n"
        "  40 45 12.9 N, 73 58 59.5 W");

    // What was understood, as it is typed.
    std::optional<LatLon> place;
    if (trimmed(go.text).empty()) {
        ImGui::TextUnformatted("");
    } else if (const auto parsed = parse_lat_lon(go.text)) {
        if (std::abs(parsed->lat) > kGotoMaxLatitude) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 110, 100, 255));
            wrapped("Latitude must be within 85.0511\xC2\xB0 of the equator - "
                    "the map projection has no pixels beyond it.",
                    22.0f);
            ImGui::PopStyleColor();
        } else {
            place = parsed;
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.45f, 1.0f), "%s",
                               format_lat_lon(*parsed).c_str());
        }
    } else {
        ImGui::TextColored(ImVec4(1.0f, 0.43f, 0.39f, 1.0f),
                           "Could not read a latitude and longitude here.");
    }
    if (!go.waypoint) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("View width:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        ImGui::InputInt("m##width", &go.width_m, 50, 500);
        go.width_m = std::clamp(go.width_m, 1, 1'000'000);
        ImGui::SetItemTooltip("How much ground the view covers on arrival.");
    }
    ImGui::Spacing();
    ImGui::BeginDisabled(!place);
    if (ImGui::Button(go.waypoint ? "Add" : "Go", button_size())) accepted = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancelled =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    accepted = accepted && place.has_value();
    const GoTo answered = go;
    if (accepted || cancelled) goto_.reset();
    end_dialog(accepted || cancelled);
    if (!accepted) return;
    if (answered.waypoint) {
        session_.add_waypoint(place->lat, place->lon, trimmed(answered.name));
    } else {
        goto_last_text_ = answered.text;
        session_.go_to(place->lat, place->lon, answered.width_m);
    }
}

// What this build is made of, a line each: what a problem report wants,
// and what Copy puts on the clipboard.
std::vector<std::string> Ui::about_lines() const {
    static const raster::Versions versions = raster::versions();
    int glfw_major = 0;
    int glfw_minor = 0;
    int glfw_patch = 0;
    glfwGetVersion(&glfw_major, &glfw_minor, &glfw_patch);
    const auto gl_text = [](GLenum name) {
        const GLubyte* text = glGetString(name);
        return std::string(text ? reinterpret_cast<const char*>(text) : "?");
    };
    return {
        std::string("License: ") + kLicenceId,
        "GDAL " + versions.gdal + " (" +
            std::to_string(versions.drivers.size()) + " formats)",
        "PROJ " + versions.proj,
        std::string("Dear ImGui ") + IMGUI_VERSION,
        "GLFW " + std::to_string(glfw_major) + "." +
            std::to_string(glfw_minor) + "." + std::to_string(glfw_patch),
        "OpenGL " + gl_text(GL_VERSION),
        gl_text(GL_RENDERER),
        "Operating system: " + operating_system(),
        // A test picture goes into the guide: not the folder, and the
        // account, of the machine that built it.
        "Install folder: " + (for_picture_
                                  ? std::string("not shown (a test picture)")
                                  : to_utf8(executable_dir())),
        "Settings file: " + (settings_.file().empty()
                                 ? std::string("none (a test picture)")
                                 : to_utf8(settings_.file())),
    };
}

void Ui::draw_about() {
    if (!begin_dialog("About GeoLabeller")) return;
    if (about_fresh_) {
        about_fresh_ = false;
        about_copied_ = false;
    }
    const std::string title = geolabeller::app_title();
    const std::vector<std::string> lines = about_lines();
    ImGui::TextUnformatted(title.c_str());
    // The notices the licence asks a program to show: whose it is, that
    // there is no warranty, and where the licence and the source are.
    ImGui::TextUnformatted(kCopyright);
    for (const char* line : kLegalNotice) ImGui::TextUnformatted(line);
    ImGui::TextUnformatted("Source code:");
    ImGui::SameLine();
    ImGui::TextLinkOpenURL(kSourceUrl);
    ImGui::Separator();
    // Not wrapped text: a window that sizes itself to its content has no
    // width to wrap to on its first frame, and is placed by that frame.
    for (const std::string& line : lines) ImGui::TextUnformatted(line.c_str());
    ImGui::Separator();
    if (ImGui::Button("Copy", button_size())) {
        std::string all = title + '\n';
        for (const std::string& line : lines) all += line + '\n';
        ImGui::SetClipboardText(all.c_str());
        about_copied_ = true;
    }
    ImGui::SetItemTooltip(
        "Copy these lines, to paste into a problem report");
    ImGui::SameLine();
    bool done = false;
    if (ImGui::Button("License...")) {
        done = true;
        show_licence();
    }
    ImGui::SetItemTooltip("Read the GNU General Public License, version 3");
    ImGui::SameLine();
    if (ImGui::Button("Third-Party Notices...")) {
        // Its own window, which this one would sit in front of.
        done = true;
        show_notices();
    }
    ImGui::SetItemTooltip(
        "The libraries this program is built from, and their licences");
    ImGui::SameLine();
    done |= ImGui::Button("Close", button_size()) || escape_pressed();
    if (about_copied_) {
        ImGui::SameLine();
        ImGui::TextDisabled("Copied to the clipboard.");
    }
    if (done) about_open_ = false;
    end_dialog(done);
}

void Ui::draw_shortcuts() {
    if (!shortcuts_open_) {
        shortcuts_to_end_ = false;
        return;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    // Up to four columns of 26 em each, as the screen allows: with the
    // Snippet Editor's and Model Review's sections, three scroll.
    ImGui::SetNextWindowSize(ImVec2(std::min(viewport->WorkSize.x * 0.92f,
                                             ImGui::GetFontSize() * 108.0f),
                                    viewport->WorkSize.y * 0.86f),
                             ImGuiCond_Appearing);
    if (!ImGui::Begin("Keyboard Shortcuts", &shortcuts_open_,
                      ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        escape_pressed()) {
        shortcuts_open_ = false;
    }
    // Dealt into as many columns as the window is wide enough for, the tips
    // last, balanced by height: wide and short, not narrow and tall. A
    // section's height is that of its rows as they will wrap, not their
    // count: the Model Review rows take two and three lines each.
    const std::vector<ShortcutSection>& sections = shortcut_sections();
    const float column_width = ImGui::GetFontSize() * 26.0f;
    const int columns = std::clamp(
        static_cast<int>(ImGui::GetContentRegionAvail().x / column_width), 1, 4);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float column_px = ImGui::GetContentRegionAvail().x / static_cast<float>(columns) -
                            style.CellPadding.x * 2.0f;
    const float tip_wrap = std::max(ImGui::GetFontSize() * 4.0f,
                                    column_px - ImGui::GetTreeNodeToLabelSpacing());
    std::vector<double> heights;
    for (const ShortcutSection& section : sections) {
        float keys = 0.0f;
        for (const auto& [key, what] : section.rows) {
            keys = std::max(keys, ImGui::CalcTextSize(key).x);
        }
        const float wrap = std::max(ImGui::GetFontSize() * 4.0f,
                                    column_px - keys - style.CellPadding.x * 4.0f);
        double height = ImGui::GetFrameHeightWithSpacing() * 2.0;   // title, spacing
        for (const auto& [key, what] : section.rows) {
            height += ImGui::CalcTextSize(what, nullptr, false, wrap).y +
                      style.CellPadding.y * 2.0f;
        }
        heights.push_back(height);
    }
    double tips = ImGui::GetFrameHeightWithSpacing();
    for (const char* tip : kShortcutTips) {
        tips += ImGui::CalcTextSize(tip, nullptr, false, tip_wrap).y + style.ItemSpacing.y;
    }
    heights.push_back(tips);
    const std::vector<size_t> starts = column_starts(heights, columns);
    if (ImGui::BeginTable("##shortcut_columns", columns,
                          ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        size_t column = 0;
        for (size_t s = 0; s <= sections.size(); ++s) {
            while (column + 1 < starts.size() && s >= starts[column + 1]) {
                ImGui::TableNextColumn();
                ++column;
            }
            if (s == sections.size()) {
                ImGui::SeparatorText("Tips");
                for (const char* tip : kShortcutTips) {
                    ImGui::Bullet();
                    ImGui::TextWrapped("%s", tip);
                }
                break;
            }
            const ShortcutSection& section = sections[s];
            ImGui::SeparatorText(section.title);
            if (ImGui::BeginTable(section.title, 2,
                                  ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("keys");
                ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                for (const auto& [keys, what] : section.rows) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(keys);
                    ImGui::TableNextColumn();
                    ImGui::PushStyleColor(
                        ImGuiCol_Text,
                        ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    ImGui::TextWrapped("%s", what);
                    ImGui::PopStyleColor();
                }
                ImGui::EndTable();
            }
            ImGui::Spacing();
        }
        ImGui::EndTable();
    }
    // Every frame while it is open: the first frames are still laying the
    // list out, and its end moves.
    if (shortcuts_to_end_) ImGui::SetScrollY(ImGui::GetScrollMaxY());
    ImGui::End();
}

}  // namespace geolabeller::app
