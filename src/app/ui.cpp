#include "app/ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <string_view>
#include <system_error>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui_internal.h>     // DockBuilder, side bars, the modal on top

#include "app/file_dialogs.h"
#include "app/timing.h"
#include "core/kml_export.h"
#include "core/paths.h"
#include "core/tool_settings.h"
#include "core/version.h"

namespace geolabeller::app {

using view::LayerId;
using view::Mode;

namespace {

constexpr const char* kProjectDirKey = "recent/project_dir";
constexpr const char* kImageDirKey = "recent/image_dir";
constexpr const char* kExportDirKey = "recent/export_dir";
constexpr const char* kReviewDirKey = "recent/review_dir";
constexpr const char* kPixelValuesKey = "view/pixel_values";
constexpr double kAutosaveQuiet = 5.0;      // seconds after the last edit
constexpr double kAutosaveLatest = 60.0;    // ...and never later than this
constexpr size_t kRecoveryKept = 5;         // declined copies set aside
constexpr int kStartFrames = 3;             // before a file given at start opens

std::string folder_of(const std::string& path) {
    return to_utf8(from_utf8(path).parent_path());
}

bool has_extension(const std::string& path, const char* extension) {
    std::string found = to_utf8(from_utf8(path).extension());
    std::transform(found.begin(), found.end(), found.begin(), [](char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return found == extension;
}

std::string thousands(int value) {
    std::string digits = std::to_string(value);
    for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
        digits.insert(static_cast<size_t>(at), ",");
    }
    return digits;
}

}  // namespace

Ui::Ui(GLFWwindow* window, Settings& settings, raster::TileLoader& loader,
       render::MapRenderer& renderer, view::Session& session, bool for_picture)
    : window_(window),
      settings_(settings),
      loader_(loader),
      renderer_(renderer),
      session_(session),
      for_picture_(for_picture) {
    session_.set_runner(
        [this](std::function<void()> job) { loader_.post(std::move(job)); });
    session_.set_data_at(
        [this](const view::Layer& layer, double px, double py) {
            return renderer_.data_at(layer, px, py);
        });
    session_.set_data_in_file(
        [this](const view::Layer& layer, double px, double py) {
            const auto probe = raster::read_values(layer.path, px, py,
                                                   session_.display_of(layer));
            return probe && probe->any_data();
        });
    pixel_values_ = settings_.flag(kPixelValuesKey, true);
    load_hover_settings();
    autosave_serial_ = session_.edit_serial();
    snippet_editor_ = std::make_unique<SnippetEditor>(
        session_, settings_, for_picture_,
        [this](std::function<void()> job) { loader_.post(std::move(job), true); },
        [] { glfwPostEmptyEvent(); });
    SnippetEditor& editor = *snippet_editor_;
    editor.on_show_on_map = [this](LabelId id) {
        // Zoom to Label, then the map to the front: the editor is often
        // over it, and the reveal is no use unseen.
        session_.reveal_label(id);
        raise_main_window();
    };
    editor.on_object_cycle = [this](LabelId id) {
        session_.start_object_cycle(id);
        raise_main_window();
    };
    editor.on_save = [this] { save_project(); };
    editor.on_undo = [this] { session_.undo(); };
    editor.on_redo = [this] { session_.redo(); };
    editor.save_state = [this] { return editor_save_state(); };
    snippet_panel_ = std::make_unique<SnippetPanelWindow>(
        session_, [] { glfwPostEmptyEvent(); });
    snippet_panel_->on_reveal = [this](LabelId id) {
        // MainWindow._reveal_label; the map to the front, should the
        // panel have been taken out of it.
        session_.reveal_label(id);
        raise_main_window();
    };
    learning_ = std::make_unique<Learning>();
    confidence_ = std::make_unique<ConfidenceWindow>(
        session_, settings_, *learning_, for_picture_, [] { glfwPostEmptyEvent(); });
    editor.on_suggest = [this] { confidence_->open(); };
    editor.suggest_why = [this] { return learning_->why_not(); };
    review_ = std::make_unique<ReviewWindow>(session_, settings_, *learning_, for_picture_,
                                             [] { glfwPostEmptyEvent(); });
    review_->on_open_dialog = [this] { open_review_dialog(); };
    find_objects_ = std::make_unique<FindObjectsWindow>(session_, settings_, *learning_,
                                                        window_, for_picture_);
    find_objects_->group_images = [this] {
        // MainWindow._selected_group_images: the selected group's project
        // images, sub-groups included, each once.
        std::vector<const ImageEntry*> out;
        std::set<const ImageEntry*> seen;
        for (const LayerId id : session_.tree().layers_in_selected_group()) {
            const view::Layer* layer = session_.scene().get(id);
            if (layer == nullptr) continue;
            const ImageEntry* image = session_.project().image(layer->path);
            if (image != nullptr && seen.insert(image).second) out.push_back(image);
        }
        return out;
    };
    find_objects_->on_open_review = [this](const std::string& path) {
        review_->open();
        review_->open_file(path, true);
    };
    review_->on_import = [this](std::vector<Chip> chips, std::string source) {
        import_model_review(std::move(chips), std::move(source));
    };
    review_->on_save = [this] { save_project(); };
    review_->on_undo = [this] { session_.undo(); };
    review_->on_redo = [this] { session_.redo(); };
    // A class renamed, or a rename undone: the window's verdicts follow.
    session_.on_class_renamed = [this](const std::string& old_name,
                                       const std::string& new_name) {
        review_->rename_verdicts(old_name, new_name);
    };
}

std::pair<std::string, bool> Ui::editor_save_state() const {
    // MainWindow._push_save_state.
    const std::filesystem::path& file = session_.project_file();
    const std::string name = file.empty() ? std::string() : to_utf8(file.filename());
    if (session_.has_unsaved_changes()) {
        const std::string where = !name.empty()
                                      ? "not yet saved to " + name
                                      : std::string("not yet saved - this project "
                                                    "has no file yet");
        return {"\xE2\x9C\x93 Your changes stored in the project, " + where +
                    ". Press Ctrl+S or Save Project to write it to disk.",
                false};
    }
    if (!name.empty()) {
        const std::time_t now = std::time(nullptr);
        std::tm when{};
        localtime_s(&when, &now);
        char at[16];
        std::strftime(at, sizeof at, "%H:%M:%S", &when);
        return {"\xE2\x9C\x93 All changes saved to " + name + " at " + at + ".",
                true};
    }
    return {"Nothing to save yet.", true};
}

void Ui::raise_main_window() {
    if (glfwGetWindowAttrib(window_, GLFW_ICONIFIED)) glfwRestoreWindow(window_);
    glfwFocusWindow(window_);
    ImGui::SetWindowFocus(nullptr);
}

void Ui::open_at_start(const std::string& path) {
    // Not yet: the view an open fits is the map's, and until the panels
    // have their places the map has no size of its own. Opened at once,
    // an image was fitted to the whole window and shown with its edges
    // cut off.
    start_path_ = path;
    start_frames_ = 0;
}

void Ui::open_start_file() {
    const std::string path = *std::exchange(start_path_, std::nullopt);
    const auto started = std::chrono::steady_clock::now();
    if (has_extension(path, ".geolabel") || has_extension(path, ".json")) {
        open_project_file(path);
    } else {
        std::vector<std::string> errors;
        session_.add_images({path}, "", true, &errors);
        if (!errors.empty()) message("Add Image", errors.front());
        autosave_serial_ = session_.edit_serial();
    }
    if (timing::enabled()) {
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - started;
        std::fprintf(stderr, "%-28s took       %8.0f ms\n", "open",
                     took.count());
    }
}

void Ui::offer_recovery() {
    const auto waiting = session_.recovery_waiting();
    if (!waiting) return;
    const std::filesystem::path file = *waiting;
    std::error_code error;
    const auto written = std::filesystem::last_write_time(file, error);
    double minutes = 0.0;
    if (!error) {
        const auto age = std::filesystem::file_time_type::clock::now() - written;
        minutes = std::chrono::duration<double>(age).count() / 60.0;
    }
    char text[320];
    std::snprintf(text, sizeof text,
                  "GeoLabeller appears to have closed unexpectedly.\n\n"
                  "A recovery file was found from %.0f minutes ago.\n\n"
                  "Would you like to restore your previous session?",
                  std::max(0.0, minutes));
    ask("Recover Previous Session", text, "Yes", "No",
        [this, file] {
            std::string problem;
            if (!session_.open_recovery(file, &problem)) {
                message("Recover Previous Session",
                        "The recovery copy could not be opened:\n" + problem);
            }
        },
        [this, file] {
            // Declined is not thrown away: set aside under a dated name,
            // the few latest kept, for File > Open Recovery...
            const std::time_t now = std::time(nullptr);
            std::tm when{};
            localtime_s(&when, &now);
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &when);
            const std::filesystem::path folder = file.parent_path();
            const std::filesystem::path kept =
                folder / (std::string("recovery-") + stamp + ".geolabel");
            std::error_code failed;
            std::filesystem::rename(file, kept, failed);
            std::filesystem::path note = file;
            note += ".about";
            std::filesystem::path kept_note = kept;
            kept_note += ".about";
            std::error_code ignored;
            std::filesystem::rename(note, kept_note, ignored);
            if (failed) {
                session_.discard_recovery();
                return;
            }
            std::vector<std::filesystem::path> old;
            for (const auto& entry :
                 std::filesystem::directory_iterator(folder, ignored)) {
                const std::string name = to_utf8(entry.path().filename());
                if (name.rfind("recovery-", 0) == 0 &&
                    entry.path().extension() == ".geolabel") {
                    old.push_back(entry.path());
                }
            }
            std::sort(old.begin(), old.end());
            while (old.size() > kRecoveryKept) {
                std::filesystem::remove(old.front(), ignored);
                std::filesystem::path gone = old.front();
                gone += ".about";
                std::filesystem::remove(gone, ignored);
                old.erase(old.begin());
            }
            session_.say("The recovery copy is kept as " +
                             to_utf8(kept.filename()) +
                             " - File > Open Recovery... opens it",
                         15000);
        });
}

// -- the frame ----------------------------------------------------------------------

void Ui::frame() {
    {
        const timing::Scope part("tick");
        session_.tick(ImGui::GetTime());
        housekeeping();
    }
    {
        const timing::Scope part("bars");
        menu_bar();
        status_bar();
    }

    const ImGuiID dockspace = ImGui::GetID("GeoLabellerDock");
    if (reset_layout_) {
        ImGui::DockBuilderRemoveNode(dockspace);
        reset_layout_ = false;
    }
    first_layout(dockspace);
    snippet_panel_->place(dockspace);
    // The map is what lies behind the panels: the middle of the dock
    // space is left empty and see-through, and the imagery is drawn there
    // before any of ImGui's own drawing.
    ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport(),
                                 ImGuiDockNodeFlags_PassthruCentralNode |
                                     ImGuiDockNodeFlags_NoDockingOverCentralNode);
    map_area(dockspace);
    if (start_path_ && ++start_frames_ >= kStartFrames) open_start_file();

    {
        const timing::Scope part("layers");
        layers_panel();
    }
    {
        const timing::Scope part("labeled");
        labeled_panel();
    }
    {
        const timing::Scope part("lists");
        waypoints_panel();
        hard_negatives_panel();
    }
    {
        const timing::Scope part("snippets");
        snippet_panel_->frame();
    }
    if (front_tab_frames_ > 0 && --front_tab_frames_ == 0) {
        // In front, and then no panel holding the keyboard.
        ImGui::SetWindowFocus(nullptr);
    }
    draw_cleaner();
    snippet_editor_->frame();
    learning_->poll();
    confidence_->frame();
    review_->frame();
    find_objects_->frame();
    draw_release_notes();
    draw_notices();
    draw_licence();
    draw_debug_console();

    {
        const timing::Scope part("input");
        keys();
        map_input();
        map_menus();
    }
    {
        const timing::Scope part("overlays");
        map_overlays();
    }
    dialogs();
    draw_hover_snippet();

    // The edits of one frame are one gesture: one undo step.
    const timing::Scope part("turn");
    session_.end_turn();
}

void Ui::first_layout(ImGuiID dockspace) {
    // Until the user has arranged the panels their own way (kept in the
    // layout file): the layers down the left, the lists below them.
    if (ImGui::DockBuilderGetNode(dockspace) != nullptr) return;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGuiID left = 0;
    ImGuiID rest = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.24f, &left, &rest);
    ImGuiID lists = 0;
    ImGuiID layers = 0;
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.38f, &lists, &layers);
    ImGui::DockBuilderDockWindow("Layers", layers);
    ImGui::DockBuilderDockWindow("Labeled Images", lists);
    ImGui::DockBuilderDockWindow("Waypoints", lists);
    ImGui::DockBuilderDockWindow("Hard Negatives", lists);
    ImGui::DockBuilderFinish(dockspace);
    // Of the three lists, the labelled images are the tab in front.
    front_tab_frames_ = 3;
}

void Ui::housekeeping() {
    // Pictures that finished reading, and what background work found.
    std::vector<LayerId> framed;
    std::vector<LayerId> read;
    std::vector<render::MapRenderer::Failure> failed;
    renderer_.collect(session_.scene(), &framed, &read, &failed);
    for (const LayerId id : framed) session_.layer_framed(id);
    for (const LayerId id : read) session_.layer_read(id);
    for (const render::MapRenderer::Failure& failure : failed) {
        // Why a layer stays blank - once a layer, not once a tile. A file
        // that only differs from its record was read past its edge: it is
        // drawn as it is from here on, and that has its own word.
        const view::Layer* layer = session_.scene().get(failure.layer);
        if (layer == nullptr ||
            layer->pixels_version != failure.pixels_version) {
            continue;
        }
        const auto said = load_failed_said_.find(failure.layer);
        if (said != load_failed_said_.end() &&
            said->second == failure.pixels_version) {
            continue;
        }
        load_failed_said_[failure.layer] = failure.pixels_version;
        session_.say("Could not load " +
                         to_utf8(from_utf8(layer->path).filename()) + ": " +
                         failure.error +
                         ". Use Locate Missing Images, or Free Group to retry.",
                     12000);
    }
    session_.pump();
    repair_housekeeping();
    preload_housekeeping();

    // A layer that left the map takes its pictures with it.
    const view::Scene& scene = session_.scene();
    if (scene.version() != swept_scene_) {
        swept_scene_ = scene.version();
        std::unordered_set<LayerId> now(scene.order().begin(),
                                        scene.order().end());
        for (const LayerId id : known_layers_) {
            if (now.count(id) == 0) renderer_.forget(id);
        }
        known_layers_ = std::move(now);
    }

    // The recovery copy: a little after the edits stop, and however long
    // they go on, within a minute of the first.
    const double now = ImGui::GetTime();
    if (session_.edit_serial() != autosave_serial_) {
        autosave_serial_ = session_.edit_serial();
        edit_seen_at_ = now;
        if (!autosave_pending_) autosave_first_ = now;
        autosave_pending_ = true;
    }
    if (autosave_pending_ && (now - edit_seen_at_ >= kAutosaveQuiet ||
                              now - autosave_first_ >= kAutosaveLatest)) {
        autosave_pending_ = false;
        session_.autosave();
    }

    // As the Python app's "GeoLabeller v3.0.0 - project.geolabel".
    const std::string title = geolabeller::app_title() + " - " + session_.title();
    if (title != shown_title_) {
        glfwSetWindowTitle(window_, title.c_str());
        shown_title_ = title;
    }
}

bool Ui::animating() const {
    return start_path_.has_value() || session_.notice_age() < 3.0 ||
           session_.scan_progress().has_value() ||
           renderer_.waiting() || !loader_.idle() || !deferred_.empty() ||
           map_held_[0] || map_held_[1] || probe_in_flight_ ||
           corner_moved_ || reseat_running_ || (locate_ && locate_->search) ||
           export_run_ || (h5_form_ && h5_form_->estimate_due >= 0.0) || hover_.timing ||
           hover_.reading || cleaner_reading() ||
           display_reading() || snippet_editor_->animating() ||
           snippet_editor_->loading() || snippet_panel_->loading() ||
           confidence_->loading() || review_->loading() || review_->animating() ||
           find_objects_->loading() || learning_->probing();
}

bool Ui::loading() const {
    return start_path_.has_value() || session_.scan_progress().has_value() ||
           renderer_.waiting() ||
           !loader_.idle() || !deferred_.empty() || probe_in_flight_ ||
           reseat_running_ || (locate_ && locate_->search) ||
           (export_run_ && !export_run_->hold) || hover_.timing ||
           hover_.reading || cleaner_reading() || display_reading() ||
           snippet_editor_->loading() || snippet_panel_->loading() ||
           confidence_->loading() || review_->loading() || find_objects_->loading() ||
           learning_->probing();
}

void Ui::files_dropped(std::vector<std::string> paths) {
    // A project is opened (after asking about unsaved work); folders and
    // images are added.
    std::vector<std::string> images;
    for (const std::string& path : paths) {
        std::error_code error;
        if (std::filesystem::is_directory(from_utf8(path), error)) {
            session_.add_directory(from_utf8(path));
        } else if (has_extension(path, ".geolabel")) {
            confirm_unsaved("open another project",
                            [this, path] { open_project_file(path); });
            return;
        } else if (has_extension(path, ".tif") || has_extension(path, ".tiff")) {
            images.push_back(path);
        }
    }
    if (images.empty()) return;
    std::vector<std::string> errors;
    session_.add_images(images, "", true, &errors);
    if (!errors.empty()) message("Add Image", errors.front());
}

render::Viewport Ui::map_viewport(int window_height) const {
    // ImGui's places are the desktop's; the map is drawn in the main
    // window's own pixels.
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    render::Viewport viewport;
    viewport.x = static_cast<int>(map_pos_.x - origin.x);
    viewport.y = static_cast<int>(map_pos_.y - origin.y);
    viewport.width = std::max(1, static_cast<int>(map_size_.x));
    viewport.height = std::max(1, static_cast<int>(map_size_.y));
    viewport.window_height = window_height;
    return viewport;
}

void Ui::after_frame() {
    // Taken first: an action may defer another (Save As, then Open).
    std::vector<Then> actions;
    actions.swap(deferred_);
    for (const Then& action : actions) action();
}

void Ui::close_requested() { exit_app(); }

// -- menus ------------------------------------------------------------------------------

bool Ui::begin_menu(const char* label) {
    // The next menu a script wants left open, opened as it is drawn.
    if (!script_menus_.empty() && script_menus_.front() == label) {
        script_menus_.erase(script_menus_.begin());
        ImGui::OpenPopup(label);
    }
    return ImGui::BeginMenu(label);
}

bool Ui::menu_item(const char* label, const char* shortcut, bool selected,
                   bool enabled) {
    const bool clicked = ImGui::MenuItem(label, shortcut, selected, enabled);
    if (script_pick_.empty() || !enabled) return clicked;
    // A script picks an item by its words, without the name some carry
    // after them ("Unselect layer  (pass_1)").
    const std::string_view text(label);
    if (text.substr(0, text.find("  (")) != script_pick_) return clicked;
    script_pick_.clear();
    ImGui::CloseCurrentPopup();
    return true;
}

std::string Ui::take_unanswered() {
    std::string left;
    if (!script_menus_.empty()) left = "menu:" + script_menus_.front();
    if (!script_pick_.empty()) left = "pick:" + script_pick_;
    if (script_row_ != nullptr) left = "rowmenu:" + script_row_->name;
    script_menus_.clear();
    script_pick_.clear();
    script_row_ = nullptr;
    return left;
}

std::string Ui::drawn_windows() const {
    std::string lines;
    const ImGuiContext& context = *ImGui::GetCurrentContext();
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    // In the main window's pixels, as the picture is.
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    for (const ImGuiWindow* window : context.Windows) {     // back to front
        if (!window->Active || window->Hidden) continue;
        // Not the scrolled regions inside a window; a docked panel and a
        // menu inside a menu are children to ImGui and windows to the eye.
        if ((window->Flags & ImGuiWindowFlags_ChildWindow) != 0 &&
            (window->Flags & ImGuiWindowFlags_ChildMenu) == 0 &&
            !window->DockIsActive) {
            continue;
        }
        char line[512];
        std::snprintf(
            line, sizeof line, "window %d %d %d %d %s\n",
            static_cast<int>(std::floor((window->Pos.x - origin.x) * scale.x)),
            static_cast<int>(std::floor((window->Pos.y - origin.y) * scale.y)),
            static_cast<int>(
                std::ceil((window->Pos.x - origin.x + window->Size.x) * scale.x)),
            static_cast<int>(
                std::ceil((window->Pos.y - origin.y + window->Size.y) * scale.y)),
            window->Name);
        lines += line;
    }
    return lines;
}

void Ui::menu_bar() {
    if (!ImGui::BeginMainMenuBar()) return;
    menu_file();
    menu_edit();
    menu_labels();
    menu_mode();
    menu_view();
    menu_export();
    menu_help();
    menu_corner();
    ImGui::EndMainMenuBar();
}

void Ui::menu_file() {
    if (!begin_menu("File")) return;
    if (ImGui::MenuItem("New Project", "Ctrl+N")) new_project();
    if (ImGui::MenuItem("Open Project...", "Ctrl+Shift+P")) open_project();
    if (begin_menu("Open Recent")) {
        const std::vector<std::string> recent = recent_projects(settings_);
        if (recent.empty()) {
            ImGui::MenuItem("(none)", nullptr, false, false);
        }
        for (size_t i = 0; i < recent.size(); ++i) {
            const std::string& path = recent[i];
            const std::string text =
                std::to_string(i + 1) + "  " +
                to_utf8(from_utf8(path).filename()) + "##recent" +
                std::to_string(i);
            if (ImGui::MenuItem(text.c_str())) {
                confirm_unsaved("open another project",
                                [this, path] { open_recent(path); });
            }
            ImGui::SetItemTooltip("%s", path.c_str());
        }
        if (!recent.empty()) {
            ImGui::Separator();
            if (ImGui::MenuItem("Clear List")) clear_recent_projects(settings_);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Save Project", "Ctrl+S")) save_project();
    if (ImGui::MenuItem("Save Project As...", "Ctrl+Shift+S")) {
        save_project_as();
    }
    if (ImGui::MenuItem("Locate Missing Images...")) locate_missing();
    ImGui::SetItemTooltip(
        "Find this project's images on this machine when the recorded "
        "paths came from another one");
    if (ImGui::MenuItem("Remove Missing Images...")) remove_missing();
    ImGui::SetItemTooltip(
        "Take images that cannot be found out of the project, with their "
        "labels");
    if (ImGui::MenuItem("Re-seat Labels to Imagery...")) reseat_labels();
    ImGui::SetItemTooltip(
        "Put the labels right on imagery whose files were cropped since "
        "they were labelled - by the georeferencing, one undo step");
    if (ImGui::MenuItem("Open Recovery...")) open_recovery();
    ImGui::SetItemTooltip(
        "Open a recovery copy as an unsaved session: one set aside when "
        "its offer was declined");
    ImGui::Separator();
    if (ImGui::MenuItem("Add GeoTIFF...", "Ctrl+O")) add_images();
    if (ImGui::MenuItem("Add Directory...", "Ctrl+Shift+O")) add_directory();
    ImGui::Separator();
    if (ImGui::MenuItem("Combine Projects...")) combine_projects();
    ImGui::SetItemTooltip(
        "Merge two project files into a third; the open project is not "
        "changed");
    if (ImGui::MenuItem("Import Ground Truth...")) import_ground_truth();
    ImGui::SetItemTooltip(
        "Add the labels from a GT file made on another computer, matched "
        "to the images loaded here by filename");
    if (ImGui::MenuItem("Import Waypoints...")) import_waypoints();
    ImGui::SetItemTooltip(
        "Add the waypoints in a GPX file or another GeoLabeller project");
    if (ImGui::MenuItem("Import Options...")) edit_import_options();
    ImGui::SetItemTooltip(
        "What becomes of an imported label that lands on a label already "
        "here: keep the old, the new, both, or ask");
    ImGui::Separator();
    if (ImGui::MenuItem("Switch User...")) switch_user();
    ImGui::SetItemTooltip(
        "Set the user name your labels, masks, ratings and reviews record");
    ImGui::Separator();
    if (ImGui::MenuItem("Exit", "Ctrl+Q")) exit_app();
    ImGui::EndMenu();
}

void Ui::menu_edit() {
    if (!begin_menu("Edit")) return;
    // The items name the step they would take.
    const EditHistory& history = session_.history();
    const std::string undo = history.undo_name();
    const std::string redo = history.redo_name();
    if (ImGui::MenuItem(undo.empty() ? "Undo" : ("Undo " + undo).c_str(),
                        "Ctrl+Z", false, history.can_undo())) {
        session_.undo();
    }
    if (ImGui::MenuItem(redo.empty() ? "Redo" : ("Redo " + redo).c_str(),
                        "Ctrl+Y", false, history.can_redo())) {
        session_.redo();
    }
    ImGui::EndMenu();
}

void Ui::menu_labels() {
    if (!begin_menu("Labels")) return;
    if (ImGui::MenuItem("Edit Classes...")) edit_classes();
    if (ImGui::MenuItem("Rename Class...")) rename_class();
    ImGui::SetItemTooltip(
        "Give a class a new name on every label that has it, keeping the "
        "labels");
    if (ImGui::MenuItem("Edit Descriptions...")) edit_descriptions();
    ImGui::SetItemTooltip(
        "Preset descriptions applied to newly placed labels (Shift+1-9 to "
        "switch, Shift+0 for none)");
    if (ImGui::MenuItem("Edit Mask Names...")) edit_mask_names();
    ImGui::SetItemTooltip(
        "Preset mask names offered by the Snippet Editor when a mask is "
        "added");
    if (ImGui::MenuItem("Snippet Editor...")) snippet_editor_->open();
    ImGui::SetItemTooltip(
        "Orient snippets and paint their masks - one window for everything "
        "recorded per snippet");
    if (ImGui::MenuItem("Model Review...")) review_->open();
    ImGui::SetItemTooltip(
        "The model team's mistakes, looked at and labelled: chips from a JSON "
        "file, imported as labels");
    if (ImGui::MenuItem("Find Objects...")) find_objects_->open();
    ImGui::SetItemTooltip(
        "Train a detector on the project's labels and run it on the images "
        "nobody has labelled; its proposals open in Model Review");
    ImGui::Separator();
    bool warn = session_.warn_before_cross_image_move();
    if (ImGui::MenuItem("Warn Before Moving a Label to Another Image", nullptr,
                        &warn)) {
        session_.set_warn_before_cross_image_move(warn);
    }
    ImGui::SetItemTooltip(
        "Ask before a moved label lands on a different image from the one "
        "it was on");
    if (ImGui::MenuItem("Clean Close Labels...")) clean_close_labels();
    ImGui::SetItemTooltip(
        "Look at every two labels within a distance of each other on one "
        "image, side by side, and remove one, both or neither");
    // A model per class learned from the ratings people gave, to suggest
    // one for the labels nobody rated.
    if (ImGui::MenuItem("Suggest Confidence Ratings...")) confidence_->open();
    ImGui::SetItemTooltip(
        "Train on the confidence ratings given so far and suggest a rating for "
        "every label without one - to correct, then accept");
    ImGui::Separator();
    if (ImGui::MenuItem("Clear All Labels")) {
        const int count = static_cast<int>(session_.project().label_count());
        if (count == 0) {
            session_.say("There are no labels to clear", 3000);
        } else {
            ask("Clear Labels",
                "Delete all " + thousands(count) + " labels?", "Yes", "No",
                [this] { session_.clear_all_labels(); });
        }
    }
    ImGui::EndMenu();
}

void Ui::set_mode(Mode mode) { session_.set_mode(mode); }

void Ui::menu_mode() {
    if (!begin_menu("Mode")) return;
    const Mode mode = session_.mode();
    if (ImGui::MenuItem("Pan", "P", mode == Mode::Pan)) set_mode(Mode::Pan);
    if (ImGui::MenuItem("Label", "L", mode == Mode::Label)) {
        set_mode(Mode::Label);
    }
    if (ImGui::MenuItem("Cycle", "C", mode == Mode::Cycle)) {
        set_mode(Mode::Cycle);
    }
    if (ImGui::MenuItem("View Cycle", "V", mode == Mode::ViewCycle)) {
        set_mode(Mode::ViewCycle);
    }
    if (ImGui::MenuItem("Labeled Cycle", "Shift+C",
                        mode == Mode::LabeledCycle)) {
        set_mode(Mode::LabeledCycle);
    }
    ImGui::SetItemTooltip(
        "Labeled Cycle (Shift+C): step through the selected group's images "
        "that have labels.\nSpace = next, Ctrl+Space = previous.");
    if (ImGui::MenuItem("Object Cycle", "Shift+O", mode == Mode::ObjectCycle)) {
        session_.object_cycle_key(snippet_editor_->in_hand());
    }
    ImGui::SetItemTooltip(
        "Object Cycle (Shift+O): step through the images one linked object "
        "is on, starting at the label under the mouse pointer; or "
        "right-click a linked label > Cycle This Object's Images.\n"
        "Space = next, Ctrl+Space = previous.");
    if (ImGui::MenuItem("Waterfall", "W", mode == Mode::Waterfall)) {
        set_mode(Mode::Waterfall);
    }
    ImGui::SetItemTooltip(
        "Waterfall (W): step through a bottom-level group's images one at "
        "a time, each as its pixels are stored on disk (not turned to "
        "north-up), the whole image framed.\n"
        "Space = next, Ctrl+Space = previous.");
    if (ImGui::MenuItem("Ruler", "R", mode == Mode::Ruler)) {
        set_mode(Mode::Ruler);
    }
    ImGui::SetItemTooltip(
        "Ruler mode: left-drag measures, right-drag pans (R).\n"
        "Shift+drag measures from any mode without leaving it.");
    // Not a mode but a switch that works in several: below the line.
    ImGui::Separator();
    if (ImGui::MenuItem("Chain Link", "K", session_.chain_link())) {
        session_.set_chain_link(!session_.chain_link());
    }
    ImGui::SetItemTooltip(
        "Chain link (K): click labels to link them all into one object.\n"
        "N starts a new chain, Esc finishes. Works in any labeling mode.");
    ImGui::EndMenu();
}

std::string Ui::selected_display_group() const {
    const view::Tree& tree = session_.tree();
    if (tree.selected_group() == nullptr) return {};
    return tree.selected_project_group();
}

void Ui::menu_view() {
    if (!begin_menu("View")) return;
    if (ImGui::MenuItem("Go to Coordinates...", "Ctrl+G")) {
        go_to_coordinates(false);
    }
    if (ImGui::MenuItem("Add Waypoint...", "Ctrl+Shift+W")) {
        go_to_coordinates(true);
    }
    ImGui::SetItemTooltip("Save a named latitude/longitude to return to later");
    if (ImGui::MenuItem("Display Settings...", "Ctrl+D")) {
        display_settings(selected_display_group());
    }
    ImGui::SetItemTooltip(
        "Choose the bands the selected group is drawn with, and their "
        "brightness, contrast and gamma");
    bool snippets = snippet_panel_->is_open();
    if (ImGui::MenuItem("Snippet Panel", "Ctrl+B", &snippets)) {
        snippet_panel_->set_open(snippets);
    }
    ImGui::SetItemTooltip(
        "A column of every label's snippet, framed exactly as the exports "
        "write them");
    if (ImGui::MenuItem("Pixel Values in Status Bar", nullptr, &pixel_values_)) {
        settings_.set_flag(kPixelValuesKey, pixel_values_);
        probe_text_.clear();
        probe_shown_.reset();
    }
    ImGui::SetItemTooltip(
        "Show every band's value under the cursor on the status bar - and, "
        "through a colour table, the value's colour");

    if (begin_menu("Label Markers")) {
        const view::MarkerMode mode = session_.marker_mode();
        if (ImGui::MenuItem("Every Label", nullptr,
                            mode == view::MarkerMode::Every)) {
            session_.set_marker_mode(view::MarkerMode::Every);
        }
        ImGui::SetItemTooltip("Every label as its own marker, linked or not");
        if (ImGui::MenuItem("One per Object, the Rest as Dots", nullptr,
                            mode == view::MarkerMode::Dots)) {
            session_.set_marker_mode(view::MarkerMode::Dots);
        }
        ImGui::SetItemTooltip(
            "A linked object is one marker, counting its views; its other "
            "labels are small dots, still there to click");
        if (ImGui::MenuItem("One per Object", nullptr,
                            mode == view::MarkerMode::One)) {
            session_.set_marker_mode(view::MarkerMode::One);
        }
        ImGui::SetItemTooltip(
            "A linked object is one marker, counting its views; its other "
            "labels are not drawn until their image is the one shown, or "
            "one is picked from a panel");
        ImGui::EndMenu();
    }
    menu_hover_snippet();
    if (begin_menu("Cycling")) {
        bool stops = session_.stops_enabled();
        if (ImGui::MenuItem("Stop at Objects Labelled on Other Images", nullptr,
                            &stops)) {
            session_.set_stops_enabled(stops);
        }
        ImGui::SetItemTooltip(
            "Cycle, View Cycle, Labeled Cycle and Waterfall stop at each "
            "object other images' labels put on the image and not labelled "
            "on it yet, zoomed to it with the Class box on its class, then "
            "show the whole image before the next; Object Cycle also visits "
            "the images that cover its object");
        bool link = session_.link_to_stop();
        if (ImGui::MenuItem("Link a New Label to the Stop's Object", nullptr,
                            &link, stops)) {
            session_.set_link_to_stop(link);
        }
        ImGui::SetItemTooltip(
            "A label placed at a stop, of the object's class, is linked to "
            "that object - Ctrl+Z undoes the link and keeps the label");
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Clear Coordinate Marker")) {
        session_.clear_crosshair();
        session_.say("Cleared the coordinate marker", 3000);
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Reset Panel Layout")) reset_layout_ = true;
    ImGui::EndMenu();
}

void Ui::menu_export() {
    if (!begin_menu("Export")) return;
    if (ImGui::MenuItem("Ground Truth...")) export_ground_truth(false);
    ImGui::SetItemTooltip(
        "Write the project's images and labels to a JSON file another "
        "computer can import");
    if (ImGui::MenuItem("Ground Truth (Labeled Only)...")) {
        export_ground_truth(true);
    }
    ImGui::SetItemTooltip(
        "The same file, without the images that carry no label");
    if (ImGui::MenuItem("Labels (KML)...")) export_kml();
    ImGui::SetItemTooltip(
        "Write every label with ground to a KML file for Google Earth or a "
        "GIS");
    if (ImGui::MenuItem("Sub-images...")) export_subimages();
    ImGui::SetItemTooltip(
        "Write a small GeoTIFF around every label, cut from the label's own "
        "image with its pixels untouched, in a folder per class");
    if (ImGui::MenuItem("Waypoints (GPX)...")) export_waypoints();
    ImGui::SetItemTooltip(
        "Write every waypoint to a GPX file for another user or tool");
    ImGui::Separator();
    if (ImGui::MenuItem("Optimized GeoTIFFs...")) export_optimized();
    ImGui::SetItemTooltip(
        "Write a tiled copy with pyramid overviews of every loaded image, "
        "in folders that mirror the layer groups: such copies draw faster");
    if (ImGui::MenuItem("HDF5 Dataset...")) export_h5();
    ImGui::SetItemTooltip(
        "Write H x W snippets of the labels, and hard negatives slid from "
        "the imagery, to an HDF5 file for training a CNN");
    ImGui::EndMenu();
}

void Ui::menu_help() {
    if (!begin_menu("Help")) return;
    if (ImGui::MenuItem("Keyboard Shortcuts...", "F1")) shortcuts_open_ = true;
    if (ImGui::MenuItem("How-To")) show_howto();
    ImGui::SetItemTooltip("Open the user's guide in your PDF reader");
    if (ImGui::MenuItem("ICD")) show_icd();
    ImGui::SetItemTooltip(
        "Open the Interface Control Document (the project file's format) "
        "in your PDF reader");
    if (ImGui::MenuItem("Release Notes")) show_release_notes();
    ImGui::SetItemTooltip("What changed in each release");
    if (ImGui::MenuItem("About")) {
        about_open_ = true;
        about_fresh_ = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Debug Console", "F12")) show_debug_console();
    ImGui::SetItemTooltip("Show a live log of what the program is doing");
    ImGui::EndMenu();
}

void Ui::menu_corner() {
    // The menu bar's right end: which mode the map is in, and the Class
    // and Description boxes.
    const ImGuiStyle& style = ImGui::GetStyle();
    std::string mode = view::mode_name(session_.mode());
    if (session_.chain_link()) mode += " + Chain Link";
    const std::string& group = session_.group_label();
    const float box = ImGui::GetFontSize() * 10.0f;
    const float gap = style.ItemSpacing.x;
    float width = ImGui::CalcTextSize("Mode: ").x +
                  ImGui::CalcTextSize(mode.c_str()).x + gap * 2.0f +
                  ImGui::CalcTextSize("Class:").x + gap + box + gap * 2.0f +
                  ImGui::CalcTextSize("Description:").x + gap + box +
                  style.WindowPadding.x;
    if (!group.empty()) {
        width += ImGui::CalcTextSize(group.c_str()).x + gap * 2.0f;
    }
    // As wide as it was drawn last frame, once that is known: the sum
    // above is a first guess that does not count every gap.
    if (corner_width_ > 0.0f) width = corner_width_;
    const float start = ImGui::GetWindowWidth() - width;
    if (start > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(start);
    const float began = ImGui::GetCursorPosX();

    ImGui::TextDisabled("Mode:");
    ImGui::TextUnformatted(mode.c_str());
    ImGui::SetItemTooltip(
        "The map's mode - change it in the Mode menu, or by its key");
    if (!group.empty()) {
        ImGui::Dummy(ImVec2(gap, 0));
        ImGui::TextDisabled("%s", group.c_str());
    }
    ImGui::Dummy(ImVec2(gap, 0));

    const Project& project = session_.project();
    ImGui::TextUnformatted("Class:");
    ImGui::SetNextItemWidth(box);
    if (ImGui::BeginCombo("##class", session_.current_class().c_str())) {
        for (size_t i = 0; i < project.classes.size(); ++i) {
            const std::string& name = project.classes[i];
            const std::string text =
                (i < 9 ? std::to_string(i + 1) + "  " : std::string("    ")) +
                name + "##class" + std::to_string(i);
            const view::Colour colour = view::class_colour(project, name);
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  IM_COL32(colour.r, colour.g, colour.b, 255));
            // Picked from the list even when it is the class shown already
            // (a cycle's stop chose it): the user's from then on.
            if (ImGui::Selectable(text.c_str(),
                                  name == session_.current_class())) {
                session_.choose_class(name);
            }
            ImGui::PopStyleColor();
        }
        if (project.classes.empty()) {
            ImGui::TextDisabled("Labels > Edit Classes... adds them");
        }
        ImGui::EndCombo();
    }
    ImGui::Dummy(ImVec2(gap, 0));

    ImGui::TextUnformatted("Description:");
    ImGui::SetNextItemWidth(box);
    const std::string active = session_.active_description();
    if (ImGui::BeginCombo("##description",
                          active.empty() ? "(none)" : active.c_str())) {
        if (ImGui::Selectable("(none)", session_.description_index() == 0)) {
            session_.set_description_index(0);
        }
        for (size_t i = 0; i < project.descriptions.size(); ++i) {
            const std::string text =
                (i < 9 ? std::to_string(i + 1) + "  " : std::string("    ")) +
                project.descriptions[i] + "##description" + std::to_string(i);
            const int number = static_cast<int>(i) + 1;
            if (ImGui::Selectable(text.c_str(),
                                  session_.description_index() == number)) {
                session_.set_description_index(number);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip(
        "Applied to every label you place (Shift+1-9 to switch, Shift+0 for "
        "none). Edit the presets under Labels > Edit Descriptions...");
    const float drawn = ImGui::GetCursorPosX() - began - gap +
                        style.WindowPadding.x;
    // Drawn once more when it changed (another mode's name, a group
    // named), so the frame left on the screen has it in its place.
    corner_moved_ = drawn != corner_width_;
    corner_width_ = drawn;
}

// -- the status bar -------------------------------------------------------------------

void Ui::status_bar() {
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##status", ImGui::GetMainViewport(),
                                    ImGuiDir_Down, ImGui::GetFrameHeight(),
                                    flags)) {
        if (ImGui::BeginMenuBar()) {
            // A scan under way is said until it is done; then whatever
            // the session last had to say.
            if (const auto scan = session_.scan_progress()) {
                ImGui::Text("Reading image headers: %s of %s",
                            thousands(scan->first).c_str(),
                            thousands(scan->second).c_str());
            } else if (preloading_) {
                ImGui::Text("Preloading %s of %s",
                            thousands(static_cast<int>(
                                          preloading_->total -
                                          preloading_->waiting.size()))
                                .c_str(),
                            thousands(static_cast<int>(preloading_->total))
                                .c_str());
                if (ImGui::SmallButton("Cancel")) cancel_preload();
                ImGui::SetItemTooltip(
                    "Stop reading ahead. What is read already stays in "
                    "memory.");
            } else {
                ImGui::TextUnformatted(session_.status().c_str());
            }

            // The right end: where the pointer is, what is under it, who
            // is working.
            const std::string user = session_.user();
            const std::string who =
                user.empty() ? "User: not set" : "User: " + user;
            std::string where = session_.readout().text();
            const bool values = pixel_values_ && !probe_text_.empty() &&
                                session_.readout().valid;
            if (values) where += "  |  " + probe_text_;
            const ImGuiStyle& style = ImGui::GetStyle();
            const float swatch =
                values && probe_colour_ ? ImGui::GetFontSize() + style.ItemSpacing.x
                                        : 0.0f;
            const float width = ImGui::CalcTextSize(where.c_str()).x + swatch +
                                ImGui::CalcTextSize(who.c_str()).x +
                                style.ItemSpacing.x * 4.0f +
                                style.WindowPadding.x;
            const float start = ImGui::GetWindowWidth() - width;
            if (start > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(start);
            ImGui::TextUnformatted(where.c_str());
            if (swatch > 0.0f) {
                const auto& c = *probe_colour_;
                const float side = ImGui::GetFontSize();
                ImGui::ColorButton("##value_colour",
                                   ImVec4(c[0] / 255.0f, c[1] / 255.0f,
                                          c[2] / 255.0f, 1.0f),
                                   ImGuiColorEditFlags_NoTooltip |
                                       ImGuiColorEditFlags_NoBorder,
                                   ImVec2(side, side));
            }
            ImGui::Dummy(ImVec2(style.ItemSpacing.x, 0));
            ImGui::TextDisabled("%s", who.c_str());
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
}

// -- keys -------------------------------------------------------------------------------

void Ui::keys() {
    const ImGuiIO& io = ImGui::GetIO();
    // A dialog has the keyboard to itself; so has the Snippet Editor, a
    // window of its own, while it is the one in front.
    if (ImGui::GetTopMostPopupModal() != nullptr) return;
    if (snippet_editor_->focused()) return;
    if (confidence_->focused()) return;
    if (review_->focused()) return;
    if (find_objects_->focused()) return;

    const ImGuiInputFlags global = ImGuiInputFlags_RouteGlobal;
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_N, global)) new_project();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, global)) {
        open_project();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) save_project();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S, global)) {
        save_project_as();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, global)) add_images();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_O, global)) {
        add_directory();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Q, global)) exit_app();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, global)) session_.undo();
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, global) ||
        ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, global)) {
        session_.redo();
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_G, global)) {
        go_to_coordinates(false);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_W, global)) {
        go_to_coordinates(true);
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, global)) {
        display_settings(selected_display_group());
    }
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_B, global)) {
        snippet_panel_->set_open(!snippet_panel_->is_open());
    }
    if (ImGui::Shortcut(ImGuiKey_F1, global)) shortcuts_open_ = true;
    if (ImGui::Shortcut(ImGuiKey_F12, global)) show_debug_console();

    // The plain keys are the map's - unless something is being typed, or
    // a window with keys of its own has them.
    if (io.WantTextInput) return;
    if (cleaner_ && cleaner_->focused) return;
    const auto pressed = [](ImGuiKey key, bool repeat = false) {
        return ImGui::IsKeyPressed(key, repeat);
    };

    // Space steps a cycle whatever has the focus; held, it keeps going.
    if (view::is_step_cycle(session_.mode()) && pressed(ImGuiKey_Space, true) &&
        !io.KeyAlt) {
        if (io.KeyCtrl) {
            session_.cycle_prev();
        } else {
            session_.cycle_next();
        }
    }
    // Escape closes an open menu first (ImGui's doing); otherwise it ends
    // whichever gesture is waiting.
    if (pressed(ImGuiKey_Escape) &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId |
                                    ImGuiPopupFlags_AnyPopupLevel)) {
        session_.escape();
    }
    if (io.KeyCtrl || io.KeyAlt || io.KeySuper) return;

    static const ImGuiKey kDigits[10] = {
        ImGuiKey_0, ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4,
        ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8, ImGuiKey_9};
    if (io.KeyShift) {
        if (pressed(ImGuiKey_C)) set_mode(Mode::LabeledCycle);
        if (pressed(ImGuiKey_O)) session_.object_cycle_key(snippet_editor_->in_hand());
        // Shift+1-9 switch the description preset; Shift+0 clears it.
        for (int number = 0; number <= 9; ++number) {
            if (pressed(kDigits[number])) session_.choose_description(number);
        }
        return;
    }
    if (pressed(ImGuiKey_P)) set_mode(Mode::Pan);
    if (pressed(ImGuiKey_L)) set_mode(Mode::Label);
    if (pressed(ImGuiKey_C)) set_mode(Mode::Cycle);
    if (pressed(ImGuiKey_V)) set_mode(Mode::ViewCycle);
    if (pressed(ImGuiKey_W)) set_mode(Mode::Waterfall);
    if (pressed(ImGuiKey_R)) set_mode(Mode::Ruler);
    if (pressed(ImGuiKey_K)) session_.set_chain_link(!session_.chain_link());
    if (pressed(ImGuiKey_N) && session_.chain_link()) session_.chain_new();
    for (int number = 1; number <= 9; ++number) {
        if (pressed(kDigits[number])) session_.choose_class_number(number);
    }
}

// -- files ------------------------------------------------------------------------------

void Ui::confirm_unsaved(const std::string& action, Then then) {
    // The suggested-ratings window's corrections first: not in the project
    // until accepted, and once saved, in the project the question below
    // asks about (MainWindow._confirm_unsaved, 2.11.1).
    // The Model Review window's verdicts before that: they never dirty
    // the project (MainWindow._confirm_unsaved, 2.9.11).
    if (review_->pending() > 0) {
        review_->settle(action, [this, action, then = std::move(then)]() mutable {
            confirm_suggestions(action, std::move(then));
        });
        return;
    }
    confirm_suggestions(action, std::move(then));
}

void Ui::confirm_suggestions(const std::string& action, Then then) {
    if (confidence_->pending() > 0) {
        confidence_->settle([this, action, then = std::move(then)]() mutable {
            confirm_saved(action, std::move(then));
        });
        return;
    }
    confirm_saved(action, std::move(then));
}

void Ui::confirm_saved(const std::string& action, Then then) {
    if (!session_.has_unsaved_changes()) {
        then();
        return;
    }
    unsaved_ = Unsaved{action, std::move(then)};
}

void Ui::new_project() {
    confirm_unsaved("start a new project", [this] {
        session_.new_project();
        autosave_serial_ = session_.edit_serial();
    });
}

void Ui::open_project() {
    confirm_unsaved("open another project", [this] {
        defer([this] {
            const auto path = ask_open_file(
                window_, {{"GeoLabeller projects", "geolabel,json"}},
                settings_.text(kProjectDirKey));
            if (path) open_project_file(*path);
        });
    });
}

void Ui::open_review_dialog() {
    // ModelReviewWindow.open_dialog: the window asked about its verdicts
    // already.
    defer([this] {
        const auto path = ask_open_file(window_, {{"JSON", "json"}},
                                        settings_.text(kReviewDirKey));
        if (!path) return;
        settings_.set_text(kReviewDirKey, folder_of(*path));
        review_->open_file(*path, false);
    });
}

void Ui::open_recent(const std::string& path) {
    std::error_code error;
    if (!std::filesystem::exists(from_utf8(path), error)) {
        // Moved, renamed, or on a share that is not mounted today.
        forget_project(settings_, path);
        message("Open Recent",
                to_utf8(from_utf8(path).filename()) + " is no longer at:\n" +
                    path + "\n\nIt has been taken off the recent list.");
        return;
    }
    open_project_file(path);
}

void Ui::open_project_file(const std::string& path) {
    std::string problem;
    if (!session_.open_project(from_utf8(path), &problem)) {
        std::error_code error;
        if (!std::filesystem::exists(from_utf8(path), error)) {
            forget_project(settings_, path);
        }
        message("Open Project", "Failed to open project:\n" + problem);
        return;
    }
    settings_.set_text(kProjectDirKey, folder_of(path));
    autosave_serial_ = session_.edit_serial();
    autosave_pending_ = false;
    debug("Opened project " + path + ": " +
          std::to_string(session_.project().images().size()) + " images, " +
          std::to_string(session_.project().label_count()) + " labels");
}

void Ui::save_project(Then then) {
    if (session_.project_file().empty()) {
        save_project_as(std::move(then));
        return;
    }
    save_to(session_.project_file(), std::move(then), false);
}

void Ui::save_to(const std::filesystem::path& file, Then then, bool sure) {
    if (!sure && session_.changed_on_disk(file)) {
        // Another window, or another person, saved it since it was
        // opened here: replacing it is the user's to decide.
        changed_on_disk_ = ChangedOnDisk{file, std::move(then)};
        return;
    }
    std::string problem;
    if (!session_.save_as(file, &problem)) {
        message("Save Project", "Failed to save project:\n" + problem);
        return;
    }
    autosave_pending_ = false;
    debug("Saved project " + to_utf8(file));
    if (then) then();
}

void Ui::save_project_as(Then then) {
    defer([this, then = std::move(then)] {
        const std::filesystem::path& current = session_.project_file();
        const std::string folder = current.empty()
                                       ? settings_.text(kProjectDirKey)
                                       : to_utf8(current.parent_path());
        const std::string name = current.empty()
                                     ? std::string("project.geolabel")
                                     : to_utf8(current.filename());
        auto path = ask_save_file(
            window_, {{"GeoLabeller projects", "geolabel"}}, folder, name);
        if (!path) return;
        if (!has_extension(*path, ".geolabel") &&
            !has_extension(*path, ".json")) {
            *path += ".geolabel";
        }
        settings_.set_text(kProjectDirKey, folder_of(*path));
        save_to(from_utf8(*path), then, false);
    });
}

void Ui::add_images() {
    defer([this] {
        const std::vector<std::string> paths = ask_open_files(
            window_, {{"GeoTIFF", "tif,tiff"}}, settings_.text(kImageDirKey));
        if (paths.empty()) return;
        settings_.set_text(kImageDirKey, folder_of(paths.front()));
        // At the top of the tree, in no group, as the Python app adds
        // them; a folder's images go into the group named after it.
        std::vector<std::string> errors;
        session_.add_images(paths, "", true, &errors);
        if (!errors.empty()) {
            std::string text;
            for (size_t i = 0; i < errors.size() && i < 12; ++i) {
                text += errors[i] + "\n";
            }
            if (errors.size() > 12) {
                text += "...and " + std::to_string(errors.size() - 12) + " more";
            }
            message("Add Image", text);
        }
    });
}

void Ui::add_directory() {
    defer([this] {
        const auto folder = ask_folder(window_, settings_.text(kImageDirKey));
        if (!folder) return;
        settings_.set_text(kImageDirKey, *folder);
        session_.add_directory(from_utf8(*folder));
    });
}

void Ui::open_recovery() {
    confirm_unsaved("open a recovery copy", [this] {
        defer([this] {
            const std::filesystem::path waiting =
                view::Session::recovery_file(settings_);
            const auto path = ask_open_file(
                window_, {{"Recovery copies", "geolabel"}},
                waiting.empty() ? std::string()
                                : to_utf8(waiting.parent_path()));
            if (!path) return;
            std::string problem;
            if (!session_.open_recovery(from_utf8(*path), &problem)) {
                message("Open Recovery",
                        "The recovery copy could not be opened:\n" + problem);
            }
        });
    });
}

void Ui::export_kml() {
    if (session_.project().label_count() == 0) {
        message("Export Labels", "No labels to export.");
        return;
    }
    defer([this] {
        const std::filesystem::path& file = session_.project_file();
        const std::string stem =
            file.empty() ? std::string() : to_utf8(file.stem());
        auto path = ask_save_file(window_, {{"KML Files", "kml"}},
                                  settings_.text(kExportDirKey),
                                  (stem.empty() ? std::string("labels") : stem) +
                                      kKmlExtension);
        if (!path) return;
        settings_.set_text(kExportDirKey, folder_of(*path));
        if (!has_extension(*path, kKmlExtension)) *path += kKmlExtension;
        write_kml_file(*path, stem);
    });
}

bool Ui::write_kml_file(const std::string& path, const std::string& name) {
    const Project& project = session_.project();
    KmlOptions options;
    for (const std::string& class_name : project.classes) {
        const view::Colour colour = view::class_colour(project, class_name);
        char text[16];
        std::snprintf(text, sizeof text, "#%02x%02x%02x", colour.r, colour.g,
                      colour.b);
        options.colours[class_name] = text;
    }
    options.name = name;
    try {
        const KmlReport report = write_kml(from_utf8(path), project, options);
        session_.say("Exported " + report.summary() + " to " + path, 8000);
    } catch (const std::exception& problem) {
        message("Export Labels",
                "Could not write " + path + ":\n" + problem.what());
        return false;
    }
    return true;
}

void Ui::switch_user() {
    prompt("User Name",
           "Your user name - your labels, masks, ratings and reviews will "
           "record it.\nNo password: this is a name, not a login.",
           session_.user(), false, [this](const std::string& name) {
               const std::string before = session_.user();
               session_.set_user(name);
               if (session_.user().empty()) {
                   // Nothing typed is no answer: the name stays.
                   session_.set_user(before);
                   return;
               }
               session_.say("Working as " + session_.user(), 4000);
           });
}

void Ui::exit_app() {
    confirm_unsaved("close", [this] {
        // A clean way out: nothing for the next start to recover.
        session_.discard_recovery();
        quit_ = true;
    });
}

// -- a script, for test pictures ------------------------------------------------------

bool Ui::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string verb = command.substr(0, colon);
    const std::string rest =
        colon == std::string::npos ? std::string() : command.substr(colon + 1);
    view::Scene& scene = session_.scene();
    // The pointer's steps may end "@image": their numbers are then stored
    // pixels of that image, wherever it is drawn now, and not pixels of
    // the map - so a script clicks on what an image shows, whatever the
    // size of the window.
    const bool pointer = verb == "click" || verb == "rclick" ||
                         verb == "move" || verb == "drag" || verb == "hold";
    const size_t on = pointer ? rest.rfind('@') : std::string::npos;
    const auto numbers_in = [](const std::string& list) {
        std::vector<double> found;
        size_t at = 0;
        while (at < list.size()) {
            size_t end = list.find(',', at);
            if (end == std::string::npos) end = list.size();
            char* stop = nullptr;
            const std::string part = list.substr(at, end - at);
            const double value = std::strtod(part.c_str(), &stop);
            if (stop != part.c_str()) found.push_back(value);
            at = end + 1;
        }
        return found;
    };
    std::vector<double> numbers = numbers_in(rest.substr(0, on));
    if (on != std::string::npos) {
        const view::Layer* image = nullptr;
        for (const LayerId id : scene.order()) {
            const view::Layer* layer = scene.get(id);
            if (layer != nullptr && layer->name == rest.substr(on + 1)) {
                image = layer;
                break;
            }
        }
        if (image == nullptr) return false;
        for (size_t i = 0; i + 1 < numbers.size() && i < 4; i += 2) {
            const auto world = image->to_world(numbers[i], numbers[i + 1]);
            if (!world) return false;
            const view::Point at =
                session_.camera().to_screen(world->x, world->y);
            numbers[i] = at.x;
            numbers[i + 1] = at.y;
        }
    }
    const auto point_at = [&](double x, double y) {
        script_pointer_ = ImVec2(map_pos_.x + static_cast<float>(x),
                                 map_pos_.y + static_cast<float>(y));
    };
    const auto click = [&](int button) {
        if (numbers.size() < 2) return false;
        point_at(numbers[0], numbers[1]);
        const view::Modifiers none;
        session_.mouse_move(numbers[0], numbers[1], none);
        session_.mouse_press(button, numbers[0], numbers[1], none);
        session_.mouse_release(button, numbers[0], numbers[1], none);
        return true;
    };

    if (verb == "wait") return true;
    if (const auto done = run_export_command(verb, rest, numbers)) return *done;
    if (verb == "ctrl") {
        // Ctrl held ("ctrl:down") or let go, as the keyboard would: with
        // the pointer moved onto a label, the hover snippet's own path.
        script_ctrl_ = rest == "down";
        return rest == "down" || rest == "up";
    }
    if (verb == "hoversize") {
        // View > Hover Snippet: a size (0 is Off), or north:on / north:off.
        if (rest == "north:on" || rest == "north:off") {
            set_hover_north_up(rest == "north:on");
            return true;
        }
        if (numbers.empty()) return false;
        set_hover_size(static_cast<int>(numbers[0]));
        return true;
    }
    if (verb == "panel") {
        ImGui::SetWindowFocus(rest.c_str());
        return true;
    }
    if (verb == "adddir") {
        session_.add_directory(from_utf8(rest));
        return true;
    }
    if (verb == "add") {
        session_.add_images({rest}, "", true);
        return true;
    }
    if (verb == "kml") return write_kml_file(rest, "labels");
    if (verb == "locatedir") {
        // Locate Missing Images, a folder searched.
        if (!locate_) locate_missing();
        locate_search(rest);
        return locate_.has_value();
    }
    if (verb == "locatefile") {
        // Locate Missing Images, "Locate one file...": the new place of
        // the first missing image, the rest found from the difference.
        if (!locate_) locate_missing();
        if (!locate_) return false;
        locate_from_one(locate_->paths.front(), rest);
        return true;
    }
    if (verb == "locateapply") {
        apply_located();
        return true;
    }
    if (verb == "display") {
        // Display Settings, worked as its controls work it: single, rgb,
        // band:n, bands:r,g,b, auto, resetall, sampled, percentiles:l,h,
        // values:l,h, palette:on|off, adjust:c,b,c,g, hide:c, ok, cancel.
        return display_command(rest);
    }
    if (verb == "recent") {
        // File > Open Recent, an entry by its path.
        open_recent(rest);
        return true;
    }
    if (verb == "spinner") {
        script_spinner_ = rest == "on";
        return rest == "on" || rest == "off";
    }
    if (verb == "listset") {
        // The list being edited (classes, descriptions, mask names), set.
        if (!list_edit_) return false;
        list_edit_->items.clear();
        size_t at = 0;
        while (at <= rest.size()) {
            size_t end = rest.find(',', at);
            if (end == std::string::npos) end = rest.size();
            list_edit_->items.push_back(rest.substr(at, end - at));
            at = end + 1;
        }
        return true;
    }
    if (verb == "renameto") {
        // Rename Class: the new name typed.
        if (!rename_class_) return false;
        rename_class_->name = rest;
        // The box has the keyboard and its own copy of the text: let go, so
        // it shows this one.
        ImGui::ClearActiveID();
        return true;
    }
    if (verb == "accept") {
        // The OK of the list or of Rename Class, pressed.
        script_accept_ = list_edit_.has_value() || rename_class_.has_value();
        return script_accept_;
    }
    if (verb == "answer") {
        // The question that is up, answered.
        if (!question_) return false;
        const Question asked = std::move(*question_);
        question_.reset();
        const Then& then = rest == "yes" ? asked.on_yes : asked.on_no;
        if (then) then();
        return true;
    }
    if (verb == "ok") {
        // The box that asks for a text (a description, a group's name),
        // accepted with what is in it.
        if (!prompt_) return false;
        const Prompt asked = std::move(*prompt_);
        prompt_.reset();
        if (asked.ok) asked.ok(asked.text);
        return true;
    }
    if (verb == "close") {
        // Whatever is up in a window of its own, put away.
        message_.reset();
        report_.reset();
        locate_.reset();
        remove_missing_.reset();
        import_options_.reset();
        gt_preview_.reset();
        combine_.reset();
        subimage_size_.reset();
        optimize_.reset();
        return true;
    }
    if (verb == "show") {
        std::vector<LayerId> ids = scene.order();
        if (rest != "all" && !numbers.empty()) {
            ids.resize(std::min(ids.size(), static_cast<size_t>(numbers[0])));
        }
        session_.set_layers_visible(ids, true);
        if (const auto extent = scene.extent(true)) {
            session_.zoom_to_world(*extent);
        }
        return true;
    }
    if (verb == "expand") {
        session_.tree().expand_all(&session_.tree().root(), true);
        return true;
    }
    if (verb == "select") {
        // A group that is there: a name mistyped must not make one.
        view::TreeNode* group = &session_.tree().root();
        for (size_t at = 0; group != nullptr && at <= rest.size();) {
            const size_t end = std::min(rest.find('/', at), rest.size());
            const std::string part = rest.substr(at, end - at);
            view::TreeNode* found = nullptr;
            for (const auto& child : group->children) {
                if (child->is_group && child->name == part) found = child.get();
            }
            group = found;
            at = end + 1;
        }
        if (group == nullptr) return false;
        session_.tree().select_only(group);
        return true;
    }
    if (verb == "zoomlayer") {
        if (numbers.empty() || numbers[0] < 1 ||
            numbers[0] > static_cast<double>(scene.order().size())) {
            return false;
        }
        session_.zoom_to_layer(
            scene.order()[static_cast<size_t>(numbers[0]) - 1]);
        return true;
    }
    if (verb == "menu") {
        // A menu left open for the picture: "menu:File", and a menu inside
        // one, "menu:View/Cycling" - or "menu:Change Class", of the
        // right-click menu that is up.
        script_menus_.clear();
        size_t at = 0;
        while (at <= rest.size()) {
            size_t end = rest.find('/', at);
            if (end == std::string::npos) end = rest.size();
            if (end > at) script_menus_.push_back(rest.substr(at, end - at));
            at = end + 1;
        }
        return !script_menus_.empty();
    }
    if (verb == "pick") {
        // An item of the right-click menu that is up, by its words.
        script_pick_ = rest;
        return !rest.empty();
    }
    if (verb == "rowmenu") {
        // A right click on a row of the Layers panel, by its name. Of
        // several names (a,b) the rows are picked together first, and the
        // click is on the last.
        view::Tree& tree = session_.tree();
        std::vector<view::TreeNode*> nodes{&tree.root()};
        for (size_t i = 0; i < nodes.size(); ++i) {
            for (const auto& child : nodes[i]->children) {
                nodes.push_back(child.get());
            }
        }
        view::TreeNode* last = nullptr;
        size_t at = 0;
        while (at <= rest.size()) {
            size_t end = rest.find(',', at);
            if (end == std::string::npos) end = rest.size();
            const std::string name = rest.substr(at, end - at);
            const auto found =
                std::find_if(nodes.begin() + 1, nodes.end(),
                             [&](const view::TreeNode* node) {
                                 return node->name == name;
                             });
            if (found == nodes.end()) return false;
            tree.reveal(*found);
            if (last == nullptr) {
                tree.select_only(*found);
            } else if (!(*found)->selected) {
                tree.toggle_selected(*found);
            }
            last = *found;
            at = end + 1;
        }
        script_row_ = last;
        return true;
    }
    if (verb == "type") {
        // Into the box of the dialog that is up, as if typed ("name|place"
        // for Add Waypoint, "first|second|output" for Combine Projects).
        // A box being typed in shows its own copy of the text, so it is
        // left.
        if (prompt_) {
            prompt_->text = rest;
        } else if (rename_class_) {
            rename_class_->name = rest;
        } else if (combine_) {
            const size_t one = rest.find('|');
            const size_t two =
                one == std::string::npos ? one : rest.find('|', one + 1);
            if (two == std::string::npos) return false;
            combine_->first = rest.substr(0, one);
            combine_->second = rest.substr(one + 1, two - one - 1);
            combine_->output = rest.substr(two + 1);
        } else if (goto_) {
            const size_t bar = goto_->waypoint ? rest.find('|')
                                               : std::string::npos;
            if (bar != std::string::npos) goto_->name = rest.substr(0, bar);
            goto_->text = rest.substr(bar == std::string::npos ? 0 : bar + 1);
        } else {
            return false;
        }
        ImGui::ClearActiveID();
        return true;
    }
    if (verb == "mode") {
        if (rest == "object") {
            // Mode > Object Cycle: of the label under the pointer.
            session_.object_cycle_key(snippet_editor_->in_hand());
            return true;
        }
        static const std::pair<const char*, Mode> kModes[] = {
            {"pan", Mode::Pan},           {"label", Mode::Label},
            {"cycle", Mode::Cycle},       {"view", Mode::ViewCycle},
            {"labeled", Mode::LabeledCycle},
            {"waterfall", Mode::Waterfall},
            {"ruler", Mode::Ruler}};
        for (const auto& [name, mode] : kModes) {
            if (rest == name) {
                set_mode(mode);
                return true;
            }
        }
        return false;
    }
    if (verb == "next") {
        session_.cycle_next();
        return true;
    }
    if (verb == "prev") {
        session_.cycle_prev();
        return true;
    }
    if (verb == "click") return click(view::MouseButtons::kLeft);
    if (verb == "rclick") return click(view::MouseButtons::kRight);
    if (verb == "move") {
        if (numbers.size() < 2) return false;
        point_at(numbers[0], numbers[1]);
        session_.mouse_move(numbers[0], numbers[1], {});
        return true;
    }
    if (verb == "leave") {
        // The pointer off the window: nothing hovered, no place read out.
        script_pointer_ = ImVec2(-1e9f, -1e9f);
        session_.mouse_leave();
        return true;
    }
    if (verb == "escape") {
        // The Escape key, on the map: the gesture that is waiting ends.
        session_.escape();
        return true;
    }
    if (verb == "drag" || verb == "hold") {
        if (numbers.size() < 4) return false;
        view::Modifiers mods;
        mods.shift = numbers.size() > 4 && numbers[4] != 0.0;
        session_.mouse_move(numbers[0], numbers[1], mods);
        session_.mouse_press(view::MouseButtons::kLeft, numbers[0], numbers[1],
                             mods);
        session_.mouse_move(numbers[2], numbers[3], mods);
        // "hold" stops with the button down: a picture of the gesture
        // under way (the box of Link by Box).
        if (verb == "drag") {
            session_.mouse_release(view::MouseButtons::kLeft, numbers[2],
                                   numbers[3], mods);
        }
        point_at(numbers[2], numbers[3]);
        return true;
    }
    if (verb == "classes") {
        std::vector<std::string> names;
        size_t at = 0;
        while (at <= rest.size()) {
            size_t end = rest.find(',', at);
            if (end == std::string::npos) end = rest.size();
            if (end > at) names.push_back(rest.substr(at, end - at));
            at = end + 1;
        }
        session_.set_classes(names);
        return true;
    }
    if (verb == "class") {
        return !numbers.empty() &&
               session_.choose_class_number(static_cast<int>(numbers[0]));
    }
    if (verb == "descriptions") {
        // The description presets (a,b,c), and "description:<n>": Shift+n.
        std::vector<std::string> presets;
        size_t at = 0;
        while (at <= rest.size()) {
            size_t end = rest.find(',', at);
            if (end == std::string::npos) end = rest.size();
            if (end > at) presets.push_back(rest.substr(at, end - at));
            at = end + 1;
        }
        session_.set_descriptions(presets);
        return true;
    }
    if (verb == "description") {
        if (numbers.empty()) return false;
        session_.choose_description(static_cast<int>(numbers[0]));
        return true;
    }
    if (verb == "goto") {
        if (numbers.size() < 2) return false;
        session_.go_to(numbers[0], numbers[1],
                       numbers.size() > 2 ? numbers[2] : 0.0);
        return true;
    }
    if (verb == "waypoint") {
        // "lat,lon", and after them the name, if it is to have one.
        if (numbers.size() < 2) return false;
        size_t comma = rest.find(',');
        if (comma != std::string::npos) comma = rest.find(',', comma + 1);
        session_.add_waypoint(numbers[0], numbers[1],
                              comma == std::string::npos
                                  ? std::string()
                                  : rest.substr(comma + 1));
        return true;
    }
    if (verb == "stops") {
        session_.set_stops_enabled(rest == "on");
        return true;
    }
    if (verb == "chain") {
        session_.set_chain_link(rest == "on");
        return true;
    }
    if (verb == "markers") {
        session_.set_marker_mode(rest == "dots"  ? view::MarkerMode::Dots
                                 : rest == "one" ? view::MarkerMode::One
                                                 : view::MarkerMode::Every);
        return true;
    }
    if (verb == "user") {
        session_.set_user(rest);
        return true;
    }
    if (verb == "undo") return session_.undo();
    if (verb == "redo") return session_.redo();
    if (verb == "save") {
        std::string problem;
        return session_.save_as(from_utf8(rest), &problem);
    }
    if (verb == "saveproject") {
        // File > Save Project, with whatever it asks first.
        save_project();
        return true;
    }
    if (verb == "changed") {
        // The "changed on disk" question that is up, answered.
        if (!changed_on_disk_) return false;
        ChangedOnDisk asked = std::move(*changed_on_disk_);
        changed_on_disk_.reset();
        if (rest == "replace") save_to(asked.file, std::move(asked.then), true);
        return true;
    }
    if (verb == "outside") {
        // A file as another window's save would leave it: other bytes,
        // a later time.
        const std::filesystem::path file = from_utf8(rest);
        {
            std::ofstream out(file, std::ios::binary | std::ios::app);
            if (!out) return false;
            out << ' ';
        }
        std::error_code failed;
        std::filesystem::last_write_time(
            file,
            std::filesystem::last_write_time(file, failed) +
                std::chrono::seconds(5),
            failed);
        return !failed;
    }
    if (verb == "dialog") {
        if (rest == "about") {
            about_open_ = true;
            about_fresh_ = true;
        } else if (rest == "shortcuts") {
            shortcuts_open_ = true;
        } else if (rest == "shortcuts:end") {
            // Open, and scrolled to its end: what a screen too short for
            // it shows after the wheel.
            shortcuts_open_ = true;
            shortcuts_to_end_ = true;
        } else if (rest == "classes") {
            edit_classes();
        } else if (rest == "descriptions") {
            edit_descriptions();
        } else if (rest == "masknames") {
            edit_mask_names();
        } else if (rest == "rename") {
            rename_class();
        } else if (rest == "goto") {
            go_to_coordinates(false);
        } else if (rest == "waypoint") {
            go_to_coordinates(true);
        } else if (rest == "display") {
            display_settings(selected_display_group());
        } else if (rest == "user") {
            switch_user();
        } else if (rest == "unsaved") {
            unsaved_ = Unsaved{"close", [] {}};
        } else if (rest == "locate") {
            locate_missing();
        } else if (rest == "removemissing") {
            remove_missing();
        } else if (rest == "reseat") {
            reseat_labels();
        } else if (rest == "importoptions") {
            edit_import_options();
        } else if (rest == "combine") {
            combine_projects();
        } else if (rest == "clean") {
            clean_close_labels();
        } else if (rest == "releasenotes") {
            show_release_notes();
        } else if (rest == "notices") {
            show_notices();
        } else if (rest == "licence") {
            show_licence();
        } else if (rest == "debug") {
            show_debug_console();
        } else if (rest == "howto") {
            show_howto();
        } else if (rest == "icd") {
            show_icd();
        } else {
            return false;
        }
        return true;
    }
    if (verb == "notice") {
        // The notices window, on the library named.
        show_notices();
        for (size_t i = 0; i < notices_->texts.size(); ++i) {
            if (notices_->texts[i].name != rest) continue;
            notices_->selected = static_cast<int>(i);
            notices_->to_top = true;
            return true;
        }
        return false;
    }
    if (verb == "gpx") return write_gpx_file(rest);
    if (verb == "gt") {
        // The preview of a ground truth file; "gt:import" is its button.
        if (rest == "import") {
            if (!gt_preview_ || !gt_preview_->can_import) return false;
            run_gt_import();
        } else {
            import_ground_truth_file(rest);
        }
        return true;
    }
    if (verb == "duplicates") {
        // The review that is up, answered: ok, cancel, or all one way.
        if (!duplicate_review_) return false;
        if (rest == "old" || rest == "new" || rest == "both") {
            const char* keep = rest == "old"   ? kKeepOld
                               : rest == "new" ? kKeepNew
                                               : kKeepBoth;
            for (Overlap& overlap : duplicate_review_->overlaps) {
                overlap.keep = keep;
            }
            return true;
        }
        answer_duplicates(rest == "ok");
        return true;
    }
    if (verb == "policy") {
        // File > Import Options: the standing answer, and the distance.
        DuplicateOptions options = geolabeller::import_options(settings_);
        if (!numbers.empty()) {
            options.distance_px = numbers[0];
        } else {
            options.policy = rest;
        }
        remember_import_options(settings_, options.checked());
        return true;
    }
    if (verb == "combine") {
        // first|second|output
        const size_t one = rest.find('|');
        const size_t two = rest.find('|', one == std::string::npos ? 0 : one + 1);
        if (one == std::string::npos || two == std::string::npos) return false;
        run_combine(rest.substr(0, one), rest.substr(one + 1, two - one - 1),
                    rest.substr(two + 1));
        return true;
    }
    if (verb == "exportgt") return write_ground_truth_file(rest, false);
    if (verb == "exportgtlabelled") return write_ground_truth_file(rest, true);
    if (verb == "importwaypoints") {
        import_waypoints_file(rest);
        return true;
    }
    if (verb == "preload" || verb == "free") {
        // Preload Group / Free Group, on the group that is selected.
        view::TreeNode* group = session_.tree().selected_group();
        if (group == nullptr) return false;
        if (verb == "preload" && rest == "cancel") {
            // Begun and cancelled before the next frame: a step that waited
            // would find the reading done.
            if (!preloading_) preload_group(group);
            cancel_preload();
        } else if (verb == "preload") {
            preload_group(group);
        } else {
            free_group(group);
        }
        return true;
    }
    if (verb == "editor") return snippet_editor_->run_command(rest);
    if (verb == "snippets") return snippet_panel_->run_command(rest);
    if (verb == "suggest") return confidence_->run_command(rest);
    if (verb == "review") return review_->run_command(rest);
    if (verb == "find") return find_objects_->run_command(rest);
    if (verb == "newproject") {
        // File > New Project, with its questions.
        new_project();
        return true;
    }
    if (verb == "clean") {
        // Clean Close Labels, worked as its buttons work it.
        if (!cleaner_) clean_close_labels();
        if (rest == "find") {
            cleaner_find();
        } else if (rest == "next") {
            cleaner_step(1);
        } else if (rest == "prev") {
            cleaner_step(-1);
        } else if (rest == "keep") {
            cleaner_keep();
        } else if (rest == "left") {
            cleaner_remove(0);
        } else if (rest == "right") {
            cleaner_remove(1);
        } else if (rest == "both") {
            cleaner_remove(-1);
        } else if (!numbers.empty()) {
            cleaner_->options.distance_px = numbers[0];
        } else {
            return false;
        }
        return true;
    }
    return false;
}

}  // namespace geolabeller::app
