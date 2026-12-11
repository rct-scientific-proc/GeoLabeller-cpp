#include "app/find_objects_window.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>     // GetViewportPlatformMonitor

#include "app/file_dialogs.h"
#include "app/ui_parts.h"
#include "core/detections.h"
#include "core/paths.h"
#include "core/python_text.h"
#include "core/review_ledger.h"
#include "raster/detector_file.h"

namespace geolabeller::app {

namespace fo = view::findobjects;
using fo::Job;

namespace {

constexpr const char* kToleranceKey = "model_review/tolerance";
// The Classes drop-down shows this many rows; more scroll.
constexpr std::size_t kClassRows = 8;

constexpr const char* kSquareDropTip =
    "The square of ground the detector looks at, and the snippet\n"
    "size it is resampled to.";
constexpr const char* kWeightsTip =
    "Use a detector saved before, or keep this one in a file.";
constexpr const char* kSetTip = "The file the snippets it learns from are kept in.";
constexpr const char* kOptionsTip =
    "How it learns from the training set: the split, the hard\n"
    "negatives, the batch, the epochs and the mining rounds.";
constexpr const char* kByClassTip =
    "Each class's labels in the test split, the share of them it\n"
    "found, and the share of what it proposed that was right.";

constexpr const char* kSquareTip =
    "The side of the square of ground the detector looks at. About\n"
    "one and a half times your largest object's length suits it.";
constexpr const char* kPixelsTip =
    "The square is cut from the original pixels and resampled to\n"
    "this many pixels a side. Larger finds better and takes longer:\n"
    "an object should come out at 60 px or more.";
constexpr const char* kClassesTip =
    "The classes it learns. A class needs 10 labels; untick one to leave it out.";
constexpr const char* kSecondLookTip =
    "Name each proposal's class again from its own snippet,\n"
    "enlarged - better at telling classes apart - and the turns\n"
    "of a snippet it learns from and looks at.";
constexpr const char* kChooseTip =
    "Keep the training set in another file, or add to one made\n"
    "before. A file holds snippets of one square and size.";
constexpr const char* kDefaultTip =
    "The training set beside the project for the square set above.";
constexpr const char* kUpdateTip =
    "Cut the snippets of the labels added since, and of the ground\n"
    "round them, without training (Train does this first).";
constexpr const char* kSplitTip =
    "Each new snippet goes to train, validate or test at random,\n"
    "each class near these shares; a linked object's views stay\n"
    "together. It learns on train, keeps the epoch best on\n"
    "validate, and is scored on test. Rows keep their split.";
constexpr const char* kRatioTip =
    "Hard negatives - ground away from the labels on fully labelled\n"
    "images, ignored proposals, and its own mistakes - at most this\n"
    "many times the labels, in each split.";
constexpr const char* kEpochsTip =
    "Passes over the training split at most: it stops sooner when\n"
    "the validation loss has not improved for a while, and keeps\n"
    "the best pass.";
constexpr const char* kMiningTip =
    "After learning, look at fully labelled images for places it is\n"
    "sure of away from every label - its mistakes - add them to the\n"
    "training set as hard negatives and learn again; this many times.";
constexpr const char* kTrainTip =
    "Bring the training set up to date with the project's labels and\n"
    "learn from it. An image with any label counts as fully labelled:\n"
    "everything away from its labels is a hard negative.";
constexpr const char* kSaveWeightsTip =
    "Keep the trained detector in a file of your choosing, to load\n"
    "into this or another project later.";
constexpr const char* kLoadWeightsTip =
    "Use a detector saved before, without training: it is kept\n"
    "beside the project in place of the one there.";
constexpr const char* kThresholdTip =
    "Propose a place where the detector is at least this sure\n"
    "something is there. Lower finds more, with more false alarms.";
constexpr const char* kGroupDropTip = "The group of the Layers panel to look in.";
constexpr const char* kNoGroupTip = "Choose the group to look in first, in Group.";
constexpr const char* kReviewTip =
    "The proposals file beside the project, every run's proposals\n"
    "with what was said of them.";

std::string file_name(const std::string& path) {
    return to_utf8(from_utf8(path).filename());
}

std::string folder_of(const std::string& path) {
    return to_utf8(from_utf8(path).parent_path());
}

bool exists(const std::string& path) {
    std::error_code error;
    return !path.empty() && std::filesystem::exists(from_utf8(path), error);
}

bool same_file(const std::string& a, const std::string& b) {
    std::error_code error;
    return std::filesystem::equivalent(from_utf8(a), from_utf8(b), error);
}

std::optional<double> number_in(const std::string& text) {
    return python_float(text);
}

// A box's value committed: its +/- pressed, or typing done.
bool committed(bool changed) {
    return (changed && !ImGui::IsItemActive()) || ImGui::IsItemDeactivatedAfterEdit();
}

}  // namespace

FindObjectsWindow::FindObjectsWindow(view::Session& session, Settings& settings,
                                     Learning& learning, GLFWwindow* window,
                                     bool for_picture)
    : session_(session),
      settings_(settings),
      learning_(learning),
      window_(window),
      for_picture_(for_picture) {
    fields_ = fo::fields_of(fo::stored_settings(store()));
}

FindObjectsWindow::~FindObjectsWindow() {
    task_.reset();
}

// -- the settings -------------------------------------------------------------------------

std::string FindObjectsWindow::project_path() const {
    const std::filesystem::path& file = session_.project_file();
    return file.empty() ? std::string() : to_utf8(file);
}

detection::Notes FindObjectsWindow::notes() const {
    const std::string path = project_path();
    if (path.empty()) return {};
    std::vector<std::string> images;
    for (const auto& image : session_.project().images()) images.push_back(image->path);
    return detection::read_notes(detection::proposals_path(path), images);
}

detection::Settings FindObjectsWindow::settings() const {
    return fo::settings_of(fields_, rows_, fo::stored_settings(store()));
}

void FindObjectsWindow::save_settings() {
    fo::save_settings(store(), settings());
}

// -- shown, closed --------------------------------------------------------------------------

void FindObjectsWindow::open() {
    if (!open_) {
        open_ = true;
        seen_serial_ = session_.edit_serial();
        seen_epoch_ = session_.project_epoch();
        learning_.probe();
        status_.clear();
        refresh();
        // The group selected in the Layers panel, or the only one; else
        // none, to be chosen.
        group_ = fo::start_group(session_.tree());
        seen_tree_ = session_.tree().version();
        // As tall as its steps, for the frames their texts take to settle.
        fit_frames_ = 3;
        in_view_ = true;
    }
    raise_ = true;
}

void FindObjectsWindow::close_now() {
    if (!open_) return;
    save_settings();
    // Whatever ends now is not wanted: the work is stopped and waited for.
    if (task_) {
        task_->stop();
        task_.reset();
    }
    job_ = Job::None;
    stopping_ = false;
    model_.reset();
    model_for_.clear();
    model_asked_ = false;
    rows_.clear();
    open_ = false;
    focused_ = false;
}

void FindObjectsWindow::closing() {
    close_now();
}

void FindObjectsWindow::follow() {
    if (session_.project_epoch() != seen_epoch_) {
        // The window goes with the project (MainWindow._close_find_objects).
        close_now();
        return;
    }
    if (session_.edit_serial() != seen_serial_ && !task_) {
        seen_serial_ = session_.edit_serial();
        refresh();
    }
    if (session_.tree().version() != seen_tree_) check_group();
}

void FindObjectsWindow::check_group() {
    seen_tree_ = session_.tree().version();
    if (group_) group_ = fo::group_row(session_.tree(), group_->path);
}

void FindObjectsWindow::refresh() {
    refill_classes();
    hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
    const std::string path = project_path();
    if (path != model_for_ || !model_asked_) {
        model_.reset();
        model_for_ = path;
        model_asked_ = true;
        if (!path.empty()) {
            if (const std::optional<std::string> kept = detection::kept_detector(path)) {
                load_model(*kept, Job::Load);
            }
        }
    }
    show_set();
    show_model();
}

void FindObjectsWindow::refill_classes() {
    const detection::Settings now =
        rows_.empty() ? fo::stored_settings(store()) : settings();
    rows_ = fo::class_rows(session_.project(), now.left_out);
}

void FindObjectsWindow::show_set() {
    // A training set that cannot be used is said under Train (draw_training),
    // not left inside its drop-down.
    set_ = fo::set_texts(store(), project_path(), fields_.metres, fields_.pixels);
}

void FindObjectsWindow::show_model() {
    const bool saved = !project_path().empty();
    bool changed = false;
    if (model_) {
        try {
            changed = fo::labels_changed(*model_, session_.project(), settings(), notes());
        } catch (const std::exception&) {
            changed = true;
        }
    }
    card_ = fo::detector_card(model_ ? &*model_ : nullptr, saved, changed);
}

bool FindObjectsWindow::can_learn() const {
    return learning_.trunk() != nullptr;
}

// -- the work ----------------------------------------------------------------------------------

bool FindObjectsWindow::start(Job job, learn::LearnTask<Outcome>::Job work) {
    if (task_) return false;
    job_ = job;
    stopping_ = false;
    job_project_ = project_path();
    task_ = std::make_unique<learn::LearnTask<Outcome>>(std::move(work));
    return true;
}

void FindObjectsWindow::stop_work() {
    if (!task_) return;
    task_->stop();
    stopping_ = true;
    status_ = "Stopping...";
}

void FindObjectsWindow::poll_work() {
    if (!task_ || !task_->finished()) return;
    const std::unique_ptr<learn::LearnTask<Outcome>> task = std::move(task_);
    task->wait();
    const Job job = std::exchange(job_, Job::None);
    stopping_ = false;
    if (project_path() != job_project_) return;     // not for this project
    if (!task->result()) {
        status_ = fo::failed_text(job, task->failure());
        if (job == Job::Train || job == Job::Update) show_set();
        return;
    }
    Outcome& outcome = *task->result();
    if (auto* trained = std::get_if<detection::TrainResult>(&outcome)) {
        took_train(*trained);
    } else if (auto* updated = std::get_if<detection::UpdateResult>(&outcome)) {
        took_update(*updated);
    } else if (auto* scanned = std::get_if<detection::ScanResult>(&outcome)) {
        took_scan(*scanned);
    } else if (auto* loaded = std::get_if<Loaded>(&outcome)) {
        if (job == Job::Weights) {
            took_load(*loaded);
        } else {
            model_ = std::move(loaded->model);
            show_model();
            status_ = "Read the detector beside the project (" + file_name(loaded->path) + ").";
        }
    }
}

void FindObjectsWindow::load_model(const std::string& path, Job job) {
    start(job, [path](const LearnProgress& progress, const LearnStop&) -> Outcome {
        if (progress) progress("Reading the detector", 0, 1);
        Loaded loaded{raster::detectorfile::load(path), path};
        detection::check_runnable(loaded.model);
        return loaded;
    });
}

void FindObjectsWindow::train() {
    const std::string path = project_path();
    if (path.empty() || !can_learn() || task_) return;
    save_settings();
    const detection::Settings s = settings();
    const std::string set_path = fo::training_set_path(store(), path, s.metres,
                                                       static_cast<int>(s.pixels));
    fo::Gather g = fo::gather(session_.project(), s, notes(), set_path);
    if (!g.gathered) {
        status_ = g.refusal;
        return;
    }
    fo::Gathered gathered = std::move(*g.gathered);
    if (gathered.classes.empty()) {
        status_ = "No class has " + std::to_string(detection::kMinLabels) +
                  " labels to learn from.";
        return;
    }
    job_target_ = detection::detector_path(path);
    const std::vector<std::string> order = detection::class_order(session_.project());
    const std::string signature =
        detection::training_signature(gathered.facts, s, gathered.classes);
    status_ = fo::training_text(gathered.facts.images.size(), gathered.facts.no_ground);
    std::shared_ptr<const learn::Trunk> trunk = learning_.trunk();
    start(Job::Train, [trunk, facts = std::move(gathered.facts), order, s,
                       set_path = gathered.set_path, signature](
                          const LearnProgress& progress, const LearnStop& stop) -> Outcome {
        return detection::train_job(*trunk, facts, order, s, set_path, signature, progress,
                                    stop);
    });
}

void FindObjectsWindow::took_train(detection::TrainResult& result) {
    std::int64_t mined = 0;
    for (const std::int64_t n : result.mined) mined += n;
    try {
        raster::detectorfile::save(result.model, job_target_);
        status_ = fo::trained_text(result.seconds, file_name(job_target_), result.applied, mined);
    } catch (const std::exception& error) {
        status_ = std::string("Trained, but could not keep it beside the project: ") +
                  error.what();
    }
    model_ = std::move(result.model);
    model_for_ = project_path();
    show_set();
    show_model();
}

void FindObjectsWindow::update_training_set() {
    const std::string path = project_path();
    if (path.empty() || !can_learn() || task_) return;
    save_settings();
    const detection::Settings s = settings();
    const std::string set_path = fo::training_set_path(store(), path, s.metres,
                                                       static_cast<int>(s.pixels));
    fo::Gather g = fo::gather(session_.project(), s, notes(), set_path);
    if (!g.gathered) {
        status_ = g.refusal;
        return;
    }
    status_ = "Updating " + file_name(set_path) + "...";
    std::shared_ptr<const learn::Trunk> trunk = learning_.trunk();
    start(Job::Update, [trunk, facts = std::move(g.gathered->facts), s, set_path](
                           const LearnProgress& progress, const LearnStop& stop) -> Outcome {
        return detection::update_job(*trunk, facts, s, set_path, progress, stop);
    });
}

void FindObjectsWindow::took_update(detection::UpdateResult& result) {
    status_ = fo::updated_text(result.seconds, result.applied);
    show_set();
}

void FindObjectsWindow::run_group() {
    const std::string path = project_path();
    if (path.empty() || !model_ || !can_learn() || task_) return;
    if (!group_) {
        status_ = fo::kChooseGroup;
        return;
    }
    const view::Tree& tree = session_.tree();
    const view::TreeNode* group = tree.group_at(group_->path);
    if (group == nullptr) {             // gone since the window last looked
        status_ = fo::group_gone_text(group_->path);
        group_.reset();
        return;
    }
    const std::vector<const ImageEntry*> images =
        fo::group_images(tree, session_.scene(), session_.project(), group);
    if (images.empty()) {
        status_ = fo::group_empty_text(group_->path);
        return;
    }
    save_settings();
    const std::string what = "in " + group_->path;
    const detection::ScanSources found =
        detection::scan_sources(session_.project(), images, model_->spec(), notes());
    if (found.sources.empty()) {
        status_ = fo::nothing_to_look_at(what, found.no_ground);
        return;
    }
    job_no_ground_ = found.no_ground;
    job_threshold_ = fields_.threshold;
    status_ = fo::looking_at(found.sources.size(), what);
    std::shared_ptr<const learn::Trunk> trunk = learning_.trunk();
    start(Job::Scan, [trunk, sources = found.sources, model = *model_,
                      threshold = job_threshold_](const LearnProgress& progress,
                                                  const LearnStop& stop) -> Outcome {
        return detection::scan_job(*trunk, sources, model, threshold, progress, stop);
    });
}

void FindObjectsWindow::took_scan(detection::ScanResult& result) {
    if (!model_) return;
    const std::string target = detection::proposals_path(job_project_);
    std::vector<std::string> images;
    for (const auto& image : session_.project().images()) images.push_back(image->path);
    detection::Written written;
    try {
        written = detection::write(target, result.records, result.covered, images,
                                   fo::run_meta(*model_, job_threshold_),
                                   store().number(kToleranceKey, kDefaultTolerancePx));
    } catch (const std::exception& error) {
        status_ = "Could not write " + file_name(target) + ": " + error.what();
        return;
    }
    status_ = fo::ran_text(result, written, job_no_ground_);
    if (written.chips && on_open_review) on_open_review(target);
}

void FindObjectsWindow::open_in_review() {
    const std::string path = project_path();
    if (path.empty()) return;
    const std::string target = detection::proposals_path(path);
    if (exists(target) && on_open_review) on_open_review(target);
}

void FindObjectsWindow::choose_training_set(const std::string& picked) {
    const std::string path = project_path();
    if (path.empty() || picked.empty() || task_) return;
    std::optional<raster::trainingset::FileInfo> info;
    try {
        info = raster::trainingset::describe_file(picked);
    } catch (const std::exception&) {
        info.reset();
    }
    std::error_code error;
    if (!info && exists(picked) && std::filesystem::file_size(from_utf8(picked), error) > 0) {
        status_ = file_name(picked) +
                  " is not a training set (an HDF5 export is added to only by Export).";
        return;
    }
    fo::choose_set(store(), path, picked);
    if (info) {
        // A file made before decides the square.
        fields_.metres = info->metres;
        fields_.pixels = static_cast<int>(info->pixels);
        fields_.hold();
        hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
    }
    show_set();
    show_model();
}

void FindObjectsWindow::default_training_set() {
    const std::string path = project_path();
    if (path.empty() || task_) return;
    fo::choose_set(store(), path, "");
    show_set();
}

void FindObjectsWindow::save_weights(const std::string& picked) {
    if (!model_ || picked.empty()) return;
    try {
        raster::detectorfile::save(*model_, picked);
    } catch (const std::exception& error) {
        status_ = std::string("Could not save the weights: ") + error.what();
        return;
    }
    status_ = "Saved the weights as " + file_name(picked) + ".";
}

void FindObjectsWindow::took_load(Loaded& loaded) {
    const std::string target = detection::detector_path(job_project_);
    try {
        if (!same_file(loaded.path, target)) raster::detectorfile::save(loaded.model, target);
    } catch (const std::exception& error) {
        status_ = "Read " + file_name(loaded.path) +
                  ", but could not keep it beside the project: " + error.what();
        return;
    }
    // Training goes on from the square it was trained for.
    fields_.metres = loaded.model.metres;
    fields_.pixels = static_cast<int>(loaded.model.pixels);
    fields_.hold();
    status_ = fo::loaded_weights_text(file_name(loaded.path), loaded.model, file_name(target));
    model_ = std::move(loaded.model);
    model_for_ = job_project_;
    hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
    show_set();
    show_model();
}

// -- drawing ----------------------------------------------------------------------------------

namespace {

const ImVec4 kGreen(0.42f, 0.78f, 0.50f, 1.0f);
const ImVec4 kAmber(0.96f, 0.72f, 0.30f, 1.0f);

float unit_of() { return std::max(1.0f, ImGui::GetStyle().FontScaleDpi); }

// The height the system's title bar and frame take above and below a
// window of its own on the desktop, at 100%.
constexpr float kSystemFrame = 40.0f;

// Where the window may be, top to foot, in ImGui's coordinates: the work
// area of its screen, less the system's title bar, with the windows on the
// desktop; else the main window's.
struct Room {
    float top = 0.0f;
    float foot = 0.0f;
};

Room room_of() {
    if ((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
        if (const ImGuiPlatformMonitor* monitor =
                ImGui::GetViewportPlatformMonitor(ImGui::GetWindowViewport())) {
            return {monitor->WorkPos.y + kSystemFrame * unit_of(),
                    monitor->WorkPos.y + monitor->WorkSize.y};
        }
    }
    const ImGuiViewport* main = ImGui::GetMainViewport();
    return {main->WorkPos.y, main->WorkPos.y + main->WorkSize.y};
}

// Text a step quieter than the window's: what explains, not what is set.
ImVec4 muted() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec4 a = style.Colors[ImGuiCol_Text];
    const ImVec4 b = style.Colors[ImGuiCol_TextDisabled];
    return ImVec4(a.x + (b.x - a.x) * 0.55f, a.y + (b.y - a.y) * 0.55f,
                  a.z + (b.z - a.z) * 0.55f, a.w);
}

// ``text`` wrapped to the room there is, in ``colour``.
void wrapped_in(const std::string& text, const ImVec4& colour) {
    if (text.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void plain_wrapped(const std::string& text) { wrapped_in(text, ImGui::GetStyle().Colors[ImGuiCol_Text]); }

// A step's heading: "1  What to look for", in bold with a rule after it.
void step(const char* title) {
    ImGui::Spacing();
    if (ImFont* bold = bold_font()) ImGui::PushFont(bold, 0.0f);
    ImGui::SeparatorText(title);
    if (bold_font()) ImGui::PopFont();
}

// The boxes a drop-down opens: names in a column of their own, what they
// set beside them, as wide as they are (what it opens fits what it holds).
bool begin_panel_form(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFontSize() * 7.5f);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthFixed);
    return true;
}

// Text in what a drop-down opens, wrapped at a width of its own: what it
// opens is as wide as what it holds, so there is no edge to wrap at.
void panel_note(const std::string& text, const ImVec4& colour) {
    if (text.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, colour);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 24.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

// The room at the side of what a drop-down opens.
float panel_pad() { return ImGui::GetFontSize() * 0.35f; }

// How wide a drop-down showing ``text`` is: the text, its padding, and the
// square its arrow is in.
float drop_width(const std::string& text) {
    return ImGui::CalcTextSize(text.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f +
           ImGui::GetFrameHeight();
}

// ``text`` cut in its middle, with dots, to be no wider than ``width``: a
// path's end says which group it is.
std::string cut_to(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::vector<size_t> starts;         // where each letter starts (UTF-8)
    for (size_t i = 0; i < text.size(); ++i) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) starts.push_back(i);
    }
    for (size_t keep = starts.size(); keep-- > 1;) {
        const size_t tail = keep / 2;
        const size_t head = keep - tail;
        const std::string cut = text.substr(0, starts[head]) + "\xE2\x80\xA6" +
                                (tail ? text.substr(starts[starts.size() - tail]) : std::string());
        if (ImGui::CalcTextSize(cut.c_str()).x <= width) return cut;
    }
    return "\xE2\x80\xA6";
}

// A drop-down's name, before it on its row.
void name_before(const char* name) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
    ImGui::SameLine();
}

float named_width(const char* name, const std::string& text) {
    return ImGui::CalcTextSize(name).x + ImGui::GetStyle().ItemSpacing.x + drop_width(text);
}

// How wide primary_button(label) is.
float primary_width(const char* label) {
    return ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 6.0f;
}

void form_row(const char* name) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    if (*name) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(name);
    }
    ImGui::TableSetColumnIndex(1);
}

// The button of a step that moves the work on (Train, Find): in the accent
// colour while it can be pressed, greyed like the rest when not.
bool primary_button(const char* label, bool enabled) {
    ImGui::BeginDisabled(!enabled);
    if (enabled) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.17f, 0.42f, 0.80f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.24f, 0.51f, 0.92f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.13f, 0.34f, 0.68f, 1.0f));
    }
    const ImVec2 padding = ImGui::GetStyle().FramePadding;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding.x * 3.0f, padding.y));
    const bool pressed = ImGui::Button(label);
    ImGui::PopStyleVar();
    if (enabled) ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
    return pressed;
}

// A dot in ``colour``, a line high: the card's state at a glance.
void dot(const ImVec4& colour) {
    const float height = ImGui::GetTextLineHeight();
    const float radius = ImGui::GetFontSize() * 0.27f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + radius, at.y + height * 0.5f),
                                                radius, ImGui::GetColorU32(colour));
    ImGui::Dummy(ImVec2(radius * 2.0f, height));
}

ImVec4 state_colour(fo::DetectorState state) {
    switch (state) {
        case fo::DetectorState::Trained: return kGreen;
        case fo::DetectorState::OutOfDate: return kAmber;
        default: return ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
    }
}

}  // namespace

void FindObjectsWindow::fields_changed(bool square) {
    fields_.hold();
    if (square) {
        hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
        show_set();
    }
    show_model();
}

void FindObjectsWindow::frame() {
    if (!open_) return;
    follow();
    if (!open_) return;
    poll_work();

    const float unit = unit_of();
    const ImGuiViewport* main = ImGui::GetMainViewport();
    const ImGuiStyle& style = ImGui::GetStyle();
    // The first time, 680 px wide - step 3's row with a group of twenty
    // letters named in full; a height of 0 keeps it hidden the frame it is
    // first measured in, and fit_height sizes it.
    ImGui::SetNextWindowSize(ImVec2(std::min(680.0f * unit, main->Size.x * 0.95f), 0.0f),
                             ImGuiCond_FirstUseEver);
    sized_ = want_height_ > 0.0f;
    if (sized_) {
        ImGui::SetNextWindowSize(ImVec2(want_width_, want_height_));
        want_height_ = 0.0f;
    } else if (user_height_ > 0.0f && width_seen_ > 0.0f) {
        ImGui::SetNextWindowSize(ImVec2(width_seen_, user_height_));   // find:height
        user_height_ = 0.0f;
    }
    ImGui::SetNextWindowPos(main->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (lift_) {
        ImGui::SetNextWindowPos(ImVec2(lift_x_, lift_y_));
        lift_ = false;
    }
    // Never shorter than its foot and a few rows of the steps, nor narrower
    // than the widest of their rows (the scroll bar's room beside it).
    if (foot_height_ > 0.0f) {
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(least_row_ + style.ScrollbarSize + style.WindowPadding.x * 2.0f,
                   chrome_ + foot_height_ + style.ItemSpacing.y +
                       ImGui::GetFrameHeightWithSpacing() * 4.0f),
            ImVec2(FLT_MAX, FLT_MAX));
    }
    least_row_ = 0.0f;
    drop_now_.clear();
    // Its own window on the desktop, never merged into the main one.
    ImGuiWindowClass own;
    own.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    ImGui::SetNextWindowClass(&own);
    if (raise_) {
        ImGui::SetNextWindowFocus();
        raise_ = false;
    }
    bool keep = true;
    const bool shown = ImGui::Begin(kTitle, &keep,
                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar |
                                        ImGuiWindowFlags_NoScrollWithMouse);
    focused_ = shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (shown) {
        const float height = ImGui::GetWindowHeight();
        chrome_ = height - ImGui::GetContentRegionAvail().y;
        // The steps, in a pane that scrolls when the window is shorter than
        // they are; the foot stays under it.
        float steps_need = -1.0f;
        if (ImGui::BeginChild("##steps", ImVec2(0.0f, -(foot_height_ + style.ItemSpacing.y)))) {
            // What runs the network, quiet; loud only when nothing can.
            wrapped_in(learning_.text(),
                       can_learn() || learning_.text().empty() ? muted() : kAmber);
            draw_target();
            draw_training();
            draw_finding();
            steps_need = ImGui::GetCursorPosY() - style.ItemSpacing.y;
        }
        ImGui::EndChild();
        // A drop-down closed with a value half typed: it is taken.
        if (drop_was_ != drop_now_ && (drop_was_ == "square" || drop_was_ == "options")) {
            fields_changed(drop_was_ == "square");
        }
        drop_was_ = drop_now_;
        if (drop_ask_ == "none") drop_ask_.clear();
        const float foot_top = ImGui::GetCursorPosY();
        draw_bottom();
        foot_height_ = ImGui::GetCursorPosY() - style.ItemSpacing.y - foot_top;
        if (steps_need >= 0.0f) {
            fit_height(height, chrome_ + steps_need + style.ItemSpacing.y + foot_height_);
        }
    }
    ImGui::End();
    if (!keep) close_now();
}

void FindObjectsWindow::fit_height(float height, float need) {
    const Room room = room_of();
    const bool fitting = fit_frames_ > 0;
    const bool by_user = !sized_ && !fitting && std::abs(height - height_seen_) > 0.5f;
    height_seen_ = height;
    width_seen_ = ImGui::GetWindowWidth();
    if (by_user) {
        // A height the user chose: the window follows the steps while all
        // of them are in view in it; made shorter, it is left so.
        in_view_ = need <= height + 0.5f;
        return;
    }
    float to = height;
    if (fitting) {
        --fit_frames_;
        in_view_ = true;
        to = need;                  // shorter too: the options folded
    } else if (in_view_ && need > height + 0.5f) {
        to = need;                  // grown with the steps; never shrunk
    }
    to = std::min(to, std::max(room.foot - room.top, 1.0f));
    if (std::abs(to - height) <= 0.5f) return;
    want_width_ = ImGui::GetWindowWidth();
    want_height_ = to;
    const float lifted = std::max(room.top, room.foot - to);
    if (!placed_) {
        // The first size it is given: in the middle of the main window at
        // that size, inside the room.
        placed_ = true;
        const ImVec2 middle = ImGui::GetMainViewport()->GetCenter();
        lift_ = true;
        lift_x_ = middle.x - want_width_ * 0.5f;
        lift_y_ = std::clamp(middle.y - to * 0.5f, room.top, lifted);
        return;
    }
    // Run past the foot of the room, it is lifted so that all of it shows.
    const ImVec2 at = ImGui::GetWindowPos();
    if (at.y + to > room.foot && lifted < at.y) {
        lift_ = true;
        lift_x_ = at.x;
        lift_y_ = lifted;
    }
}

bool FindObjectsWindow::begin_drop(const char* name, const std::string& preview,
                                   const char* tip, bool menu) {
    const std::string id = std::string("##drop_") + name;
    if (drop_ask_ == name) {
        // A picture's step. A combo box's list is a popup named after it.
        ImGui::OpenPopupEx(ImHashStr("##ComboPopup", 0, ImGui::GetID(id.c_str())));
        drop_ask_.clear();
    }
    if (menu) {
        // One that holds things to do reads as a button.
        const ImGuiStyle& style = ImGui::GetStyle();
        ImGui::PushStyleColor(ImGuiCol_FrameBg, style.Colors[ImGuiCol_Button]);
        ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, style.Colors[ImGuiCol_ButtonHovered]);
        ImGui::PushStyleColor(ImGuiCol_FrameBgActive, style.Colors[ImGuiCol_ButtonActive]);
    }
    // What it opens hides what is under it: the steps' text is dense.
    ImVec4 back = ImGui::GetStyle().Colors[ImGuiCol_PopupBg];
    back.w = 1.0f;
    ImGui::PushStyleColor(ImGuiCol_PopupBg, back);
    const bool open = ImGui::BeginCombo(id.c_str(), preview.c_str(),
                                        ImGuiComboFlags_WidthFitPreview |
                                            ImGuiComboFlags_HeightLargest);
    ImGui::PopStyleColor(menu ? 4 : 1);
    if (!open) {
        ImGui::SetItemTooltip("%s", tip);
        return false;
    }
    drop_now_ = name;
    if (drop_ask_ == "none") ImGui::CloseCurrentPopup();
    // Room at its side: a combo box's list has next to none. (Only the
    // one side: a list is as wide as what it holds, and its entries are
    // as wide as it - room added after them would widen it every frame.)
    ImGui::Indent(panel_pad());
    return true;
}

void FindObjectsWindow::end_drop() {
    ImGui::Unindent(panel_pad());
    ImGui::EndCombo();
}

void FindObjectsWindow::draw_target() {
    const float em = ImGui::GetFontSize();
    const bool busy = task_ != nullptr;
    step("1   What to look for");
    const float gap = em * 0.9f;
    const std::string square = fields_.square_text();
    const std::string look = fields_.look_text();
    const auto row = [&](const std::string& classes) {
        return named_width("Square", square) + gap + named_width("Classes", classes) + gap +
               named_width("Second look", look);
    };
    // The classes by name while the row fits the window; else counted.
    const std::string counted = fo::classes_text(rows_, false);
    std::string classes = fo::classes_text(rows_);
    if (row(classes) > ImGui::GetContentRegionAvail().x) classes = counted;
    least_row_ = std::max(least_row_, row(counted));

    name_before("Square");
    if (begin_drop("square", square, kSquareDropTip, false)) {
        ImGui::BeginDisabled(busy);
        if (begin_panel_form("##square_form")) {
            form_row("Ground");
            ImGui::SetNextItemWidth(em * 8.0f);
            bool changed = committed(
                ImGui::InputDouble("##metres", &fields_.metres, 0.5, 5.0, "%.1f m"));
            ImGui::SetItemTooltip("%s", kSquareTip);
            ImGui::SameLine();
            ImGui::TextUnformatted("a side");
            form_row("Resampled to");
            ImGui::SetNextItemWidth(em * 8.0f);
            changed = committed(ImGui::InputInt("##pixels", &fields_.pixels, 4, 16)) || changed;
            ImGui::SetItemTooltip("%s", kPixelsTip);
            ImGui::SameLine();
            ImGui::TextUnformatted("px a side");
            if (changed) fields_changed(true);
            ImGui::EndTable();
        }
        ImGui::EndDisabled();
        panel_note(hint_, muted());
        end_drop();
    }

    ImGui::SameLine(0.0f, gap);
    name_before("Classes");
    if (begin_drop("classes", classes, kClassesTip, false)) {
        // A tick box a class, eight of them in view; more scroll.
        const ImGuiStyle& style = ImGui::GetStyle();
        const bool scrolls = rows_.size() > kClassRows;
        if (scrolls) {
            float widest = 0.0f;
            for (const fo::ClassRow& r : rows_) {
                widest = std::max(widest, ImGui::CalcTextSize(r.text.c_str()).x);
            }
            ImGui::BeginChild("##rows",
                              ImVec2(widest + ImGui::GetFrameHeight() + style.ItemInnerSpacing.x +
                                         style.ScrollbarSize + style.ItemSpacing.x,
                                     ImGui::GetFrameHeightWithSpacing() *
                                             static_cast<float>(kClassRows) -
                                         style.ItemSpacing.y));
        }
        bool ticked_changed = false;
        ImGui::BeginDisabled(busy);
        for (fo::ClassRow& r : rows_) {
            ImGui::BeginDisabled(!r.teachable);
            ImGui::PushID(r.name.c_str());
            ticked_changed = ImGui::Checkbox(r.text.c_str(), &r.ticked) || ticked_changed;
            ImGui::PopID();
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
        if (rows_.empty()) ImGui::TextDisabled("No labels yet.");
        if (scrolls) ImGui::EndChild();
        if (ticked_changed) show_model();
        ImGui::Spacing();
        panel_note("A class is learnt once it has " + std::to_string(detection::kMinLabels) +
                       " labels. Untick one to leave it out.",
                   muted());
        end_drop();
    }

    ImGui::SameLine(0.0f, gap);
    name_before("Second look");
    if (begin_drop("look", look, kSecondLookTip, false)) {
        panel_note("Name each proposal's class again from its own snippet, enlarged: "
                   "better at telling classes apart. It learns from, and looks at, "
                   "these turns of a snippet.",
                   muted());
        ImGui::Separator();
        ImGui::BeginDisabled(busy);
        if (ImGui::MenuItem("Off", nullptr, !fields_.second_look)) {
            fields_.second_look = false;
            show_model();
        }
        for (const fo::ViewChoice& c : fo::kViewChoices) {
            if (ImGui::MenuItem(c.text, nullptr,
                                fields_.second_look && c.views == fields_.views)) {
                fields_.second_look = true;
                fields_.views = c.views;
                show_model();
            }
        }
        ImGui::EndDisabled();
        end_drop();
    }
}

void FindObjectsWindow::draw_training() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool busy = task_ != nullptr;
    const bool saved = !project_path().empty();
    const bool ready = can_learn() && saved;
    step("2   Train the detector");
    draw_card();
    ImGui::Spacing();
    least_row_ = std::max(least_row_,
                          primary_width("Train") + drop_width("Weights") +
                              drop_width("Training set") + drop_width("Options") +
                              style.ItemSpacing.x * 3.0f);
    if (primary_button("Train", ready && !busy)) train();
    ImGui::SetItemTooltip("%s", kTrainTip);

    ImGui::SameLine();
    if (begin_drop("weights", "Weights", kWeightsTip, true)) {
        if (ImGui::MenuItem("Load Weights...", nullptr, false, ready && !busy)) {
            if (const auto picked = ask_open_file(window_, {{"Detector weights", "h5"}},
                                                  folder_of(project_path()))) {
                status_ = "Reading " + file_name(*picked) + "...";
                load_model(*picked, Job::Weights);
            }
        }
        ImGui::SetItemTooltip("%s", kLoadWeightsTip);
        if (ImGui::MenuItem("Save Weights...", nullptr, false, ready && !busy && model_)) {
            const std::string start =
                fo::weights_path(project_path(), model_->metres, model_->pixels);
            if (const auto picked = ask_save_file(window_, {{"Detector weights", "h5"}},
                                                  folder_of(start), file_name(start))) {
                save_weights(*picked);
            }
        }
        ImGui::SetItemTooltip("%s", kSaveWeightsTip);
        end_drop();
    }

    ImGui::SameLine();
    if (begin_drop("set", "Training set", kSetTip, true)) {
        // The file and what it holds, then what can be done with it.
        if (set_.name.empty()) {
            panel_note("Save the project first: the training set is kept beside it.", muted());
        } else {
            bold_text(set_.name.c_str());
            ImGui::SetItemTooltip("%s",
                                  fo::training_set_path(store(), project_path(), fields_.metres,
                                                        fields_.pixels)
                                      .c_str());
            panel_note(set_.label, set_.problem ? kAmber : muted());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Choose...", nullptr, false, saved && !busy)) {
            const std::string now = fo::training_set_path(store(), project_path(),
                                                          fields_.metres, fields_.pixels);
            if (const auto picked = ask_save_file(window_, {{"Training sets", "h5"}},
                                                  folder_of(now), file_name(now))) {
                choose_training_set(*picked);
            }
        }
        ImGui::SetItemTooltip("%s", kChooseTip);
        if (ImGui::MenuItem("Use the Default", nullptr, false,
                            saved && !busy &&
                                fo::chosen_sets(store()).contains(project_path()))) {
            default_training_set();
        }
        ImGui::SetItemTooltip("%s", kDefaultTip);
        if (ImGui::MenuItem("Update Now", nullptr, false, ready && !busy)) update_training_set();
        ImGui::SetItemTooltip("%s", kUpdateTip);
        end_drop();
    }

    ImGui::SameLine();
    if (begin_drop("options", "Options", kOptionsTip, true)) {
        draw_options();
        end_drop();
    }
    // The file and the options in use; in amber, what is wrong with the file.
    wrapped_in(fo::train_line(set_, fields_), set_.problem ? kAmber : muted());
}

void FindObjectsWindow::draw_card() {
    const fo::DetectorCard& card = card_;
    const float unit = unit_of();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 0.04f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f * unit);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * unit, 8.0f * unit));
    const bool shown = ImGui::BeginChild(
        "##card", ImVec2(0.0f, 0.0f),
        ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
            ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (shown) {
        dot(state_colour(card.state));
        ImGui::SameLine();
        bold_text(card.headline.c_str());
        if (!card.when.empty()) {
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, muted());
            ImGui::TextUnformatted(card.when.c_str());
            ImGui::PopStyleColor();
        }
        plain_wrapped(card.details);
        if (!card.class_names.empty()) {
            ImGui::SetItemTooltip("%s", card.class_names.c_str());
        }
        wrapped_in(card.note, card.state == fo::DetectorState::OutOfDate ? kAmber : muted());
        if (!card.figures.empty()) {
            ImGui::Spacing();
            // What was scored; at the line's end By class, which opens
            // each class's figures - the card is as tall however many.
            const bool by_class = !card.classes.empty();
            const float line_start = ImGui::GetCursorPosX();
            const float line_end = line_start + ImGui::GetContentRegionAvail().x;
            const float drop_at = line_end - drop_width("By class");
            if (by_class) ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, muted());
            ImGui::PushTextWrapPos(by_class ? drop_at - style.ItemSpacing.x : 0.0f);
            ImGui::TextUnformatted(card.scored_on.c_str());
            ImGui::PopTextWrapPos();
            ImGui::PopStyleColor();
            if (by_class) {
                ImGui::SameLine(drop_at, 0.0f);
                if (begin_drop("by_class", "By class", kByClassTip, true)) {
                    const ImGuiTableFlags flags =
                        ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInnerH;
                    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,
                                        ImVec2(style.CellPadding.x * 2.5f, style.CellPadding.y));
                    if (ImGui::BeginTable("##per_class", 4, flags)) {
                        ImGui::TableSetupColumn("Class");
                        ImGui::TableSetupColumn("Test labels");
                        ImGui::TableSetupColumn("Found");
                        ImGui::TableSetupColumn("Precision");
                        ImGui::PushStyleColor(ImGuiCol_Text, muted());
                        ImGui::TableHeadersRow();
                        ImGui::PopStyleColor();
                        for (const fo::ClassFigures& row : card.classes) {
                            ImGui::TableNextRow();
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(row.name.c_str());
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(row.labels.c_str());
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(row.found.c_str());
                            ImGui::TableNextColumn();
                            ImGui::TextUnformatted(row.precision.c_str());
                        }
                        ImGui::EndTable();
                    }
                    ImGui::PopStyleVar();
                    end_drop();
                }
            }
            const int n = static_cast<int>(card.figures.size());
            if (ImGui::BeginTable("##figures", n, ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextRow();
                for (const fo::ScoreFigure& figure : card.figures) {
                    ImGui::TableNextColumn();
                    ImGui::PushFont(nullptr, style.FontSizeBase * 0.9f);
                    wrapped_in(figure.name, muted());
                    ImGui::PopFont();
                    ImGui::SetItemTooltip("%s", figure.tip);
                }
                ImGui::TableNextRow();
                for (const fo::ScoreFigure& figure : card.figures) {
                    ImGui::TableNextColumn();
                    ImGui::PushFont(bold_font(), style.FontSizeBase * 1.35f);
                    ImGui::TextUnformatted(figure.value.c_str());
                    ImGui::PopFont();
                    ImGui::SetItemTooltip("%s", figure.tip);
                }
                ImGui::EndTable();
            }
        }
    }
    ImGui::EndChild();
}

void FindObjectsWindow::draw_options() {
    const float em = ImGui::GetFontSize();
    const bool busy = task_ != nullptr;
    if (!begin_panel_form("##options_form")) return;
    ImGui::BeginDisabled(busy);
    form_row("Split");
    ImGui::SetNextItemWidth(em * 6.5f);
    bool changed = committed(ImGui::InputInt("% train", &fields_.train_share));
    ImGui::SetItemTooltip("%s", kSplitTip);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 6.5f);
    changed = committed(ImGui::InputInt("% validate", &fields_.validate_share)) || changed;
    ImGui::SetItemTooltip("%s", kSplitTip);
    ImGui::SameLine();
    ImGui::TextUnformatted(fields_.test_text().c_str());

    form_row("Hard negatives");
    ImGui::SetNextItemWidth(em * 6.5f);
    changed = committed(ImGui::InputDouble("##ratio", &fields_.ratio, 1.0, 5.0, "%.0f x")) ||
              changed;
    ImGui::SetItemTooltip("%s", kRatioTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("the labels at most");

    form_row("Batch");
    ImGui::SetNextItemWidth(em * 6.5f);
    changed = committed(ImGui::InputInt("##batch", &fields_.batch, 8, 64)) || changed;
    ImGui::SetItemTooltip("Snippets in each step of learning.");
    ImGui::SameLine();
    ImGui::TextUnformatted("snippets a step");

    form_row("Epochs");
    ImGui::SetNextItemWidth(em * 6.5f);
    changed = committed(ImGui::InputInt("##epochs", &fields_.epochs, 1, 10)) || changed;
    ImGui::SetItemTooltip("%s", kEpochsTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("at most");

    form_row("Mining");
    ImGui::SetNextItemWidth(em * 6.5f);
    changed = committed(ImGui::InputInt("##mining", &fields_.mining, 1, 1)) || changed;
    ImGui::SetItemTooltip("%s", kMiningTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("rounds of looking for its own mistakes");
    ImGui::EndDisabled();
    if (changed) fields_changed(false);
    ImGui::EndTable();
}

void FindObjectsWindow::draw_finding() {
    const float em = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    const bool busy = task_ != nullptr;
    const bool ready = can_learn() && !project_path().empty();
    step("3   Find objects");
    const float gap = em * 0.9f;
    const float box = em * 6.5f;
    // The row but for the Group drop-down, which is as wide as the group's
    // name where the row has the room, and cut in its middle where not.
    const float fixed = ImGui::CalcTextSize("Propose at").x + style.ItemSpacing.x + box + gap +
                        ImGui::CalcTextSize("Group").x + style.ItemSpacing.x * 2.0f +
                        primary_width("Find Objects") + style.ItemSpacing.x +
                        ImGui::CalcTextSize("Open in Model Review").x +
                        style.FramePadding.x * 2.0f;
    // (Never narrower than "Choose a group": what it says is not cut.)
    std::string group = fo::group_text(group_ ? &*group_ : nullptr);
    const float least_drop = std::min(drop_width(group), drop_width(fo::kNoGroup));
    least_row_ = std::max(least_row_, fixed + least_drop);
    const float words = ImGui::CalcTextSize("sure or more").x + style.ItemSpacing.x;
    const float room = ImGui::GetContentRegionAvail().x;
    if (fixed + drop_width(group) > room) {
        group = cut_to(group, std::max(room - fixed, least_drop) - drop_width(""));
    }
    const float row = fixed + drop_width(group);

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Propose at");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(box);
    ImGui::BeginDisabled(busy);
    if (committed(ImGui::InputDouble("##threshold", &fields_.threshold, 0.05, 0.1, "%.2f"))) {
        fields_.hold();
    }
    ImGui::SetItemTooltip("%s", kThresholdTip);
    ImGui::EndDisabled();
    // Said in full where the row has the room.
    if (row + words <= room) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, muted());
        ImGui::TextUnformatted("sure or more");
        ImGui::PopStyleColor();
    }
    ImGui::SameLine(0.0f, gap);
    name_before("Group");
    const std::string group_tip =
        group_ ? group_->path + "\n" + fo::images_text(group_->layers) +
                     ", those of the groups in it included."
               : std::string(kGroupDropTip);
    if (begin_drop("group", group, group_tip.c_str(), false)) {
        draw_groups();
        end_drop();
    }
    ImGui::SameLine();
    if (primary_button("Find Objects", ready && !busy && model_ && group_)) run_group();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        const std::string tip =
            group_ ? "Look at every image of " + group_->name +
                         " that is not fully\nlabelled, then open the proposals in Model Review."
                   : std::string(kNoGroupTip);
        ImGui::SetTooltip("%s", tip.c_str());
    }
    ImGui::SameLine();
    const std::string path = project_path();
    ImGui::BeginDisabled(path.empty() || !exists(detection::proposals_path(path)));
    if (ImGui::Button("Open in Model Review")) open_in_review();
    ImGui::SetItemTooltip("%s", kReviewTip);
    ImGui::EndDisabled();
}

void FindObjectsWindow::draw_groups() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float em = ImGui::GetFontSize();
    const std::vector<view::Tree::GroupRow> rows = session_.tree().group_rows();
    // A group's own are set in from it; its images at the row's end. As
    // wide as its widest row, up to a width past which names are cut.
    const float step_in = em * 1.2f;
    const float between = em * 1.5f;
    float names = 0.0f;
    float counts = 0.0f;
    for (const view::Tree::GroupRow& row : rows) {
        names = std::max(names, static_cast<float>(row.depth) * step_in +
                                    ImGui::CalcTextSize(row.name.c_str()).x);
        counts = std::max(counts,
                          ImGui::CalcTextSize(fo::images_text(row.layers).c_str()).x);
    }
    const bool scrolls = rows.size() > fo::kGroupRows;
    // No narrower than the note under it (panel_note), so that the mark on
    // the chosen row goes from side to side.
    const float bar = scrolls ? style.ScrollbarSize + style.ItemSpacing.x : 0.0f;
    const float width =
        std::max(std::min(names, em * 20.0f) + between + counts, em * 24.0f - bar);
    const float shown =
        static_cast<float>(std::clamp<size_t>(rows.size(), 1, fo::kGroupRows));
    ImGui::BeginChild("##groups",
                      ImVec2(width + bar,
                             shown * ImGui::GetTextLineHeightWithSpacing() - style.ItemSpacing.y));
    const bool appearing = ImGui::IsWindowAppearing();
    int id = 0;
    for (const view::Tree::GroupRow& row : rows) {
        ImGui::PushID(id++);
        const bool chosen = group_ && group_->path == row.path;
        const float indent = static_cast<float>(row.depth) * step_in;
        const std::string count = fo::images_text(row.layers);
        const float count_width = ImGui::CalcTextSize(count.c_str()).x;
        // A group with no images is not to be chosen.
        ImGui::BeginDisabled(row.layers == 0);
        if (indent > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
        const std::string name = cut_to(row.name, width - indent - between - count_width);
        if (ImGui::Selectable(name.c_str(), chosen, ImGuiSelectableFlags_None,
                              ImVec2(width - indent, 0.0f))) {
            group_ = row;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", row.path.c_str());
        if (chosen && appearing) ImGui::SetScrollHereY();
        ImGui::SameLine(width - count_width);
        ImGui::PushStyleColor(ImGuiCol_Text,
                              row.layers ? muted() : style.Colors[ImGuiCol_TextDisabled]);
        ImGui::TextUnformatted(count.c_str());
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    if (rows.empty()) ImGui::TextDisabled("No groups in the Layers panel yet.");
    ImGui::EndChild();
    ImGui::Spacing();
    panel_note("The groups of the Layers panel. A run looks at every image of the group, "
               "and of the groups in it, that is not fully labelled.",
               muted());
}

void FindObjectsWindow::draw_bottom() {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    float fraction = 0.0f;
    std::string status = status_;
    std::string overlay;
    if (task_) {
        const learn::TaskProgress progress = task_->progress();
        if (!stopping_ && !progress.text.empty()) status = progress.text;
        if (progress.total > 0) {
            const std::int64_t done = std::min(progress.done, progress.total);
            fraction = static_cast<float>(done) / static_cast<float>(progress.total);
            overlay = std::to_string(done) + " / " + std::to_string(progress.total);
        } else {
            fraction = -1.0f * static_cast<float>(ImGui::GetTime());
        }
    }
    // The bar, and Stop at its end.
    const ImGuiStyle& style = ImGui::GetStyle();
    const float stop_width = ImGui::CalcTextSize("Stop").x + style.FramePadding.x * 2.0f;
    ImGui::ProgressBar(fraction,
                       ImVec2(ImGui::GetContentRegionAvail().x - stop_width - style.ItemSpacing.x,
                              ImGui::GetFrameHeight()),
                       overlay.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!task_);
    if (ImGui::Button("Stop")) stop_work();
    ImGui::EndDisabled();
    plain_wrapped(status);
    ImGui::Spacing();
    const float close_width = ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - close_width);
    if (ImGui::Button("Close")) close_now();
}

// -- a picture's steps -------------------------------------------------------------------------

bool FindObjectsWindow::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string verb = command.substr(0, colon);
    const std::string rest =
        colon == std::string::npos ? std::string() : command.substr(colon + 1);
    if (verb == "open") {
        open();
        return true;
    }
    if (!open_) return false;
    if (verb == "close") {
        close_now();
        return true;
    }
    learning_.poll();
    if (verb == "train") {
        train();
        return true;
    }
    if (verb == "update") {
        update_training_set();
        return true;
    }
    if (verb == "group") {
        // Chosen, as in the Group drop-down's list.
        group_ = fo::group_row(session_.tree(), rest);
        seen_tree_ = session_.tree().version();
        return group_.has_value();
    }
    if (verb == "run") {
        run_group();
        return true;
    }
    if (verb == "review") {
        open_in_review();
        return true;
    }
    if (verb == "stop") {
        stop_work();
        return true;
    }
    if (verb == "height") {
        // Made this tall, as by dragging its edge: not a size it asked for.
        char* stop = nullptr;
        const float height = std::strtof(rest.c_str(), &stop);
        if (stop == rest.c_str() || !(height > 0.0f)) return false;
        user_height_ = height;
        return true;
    }
    if (verb == "set") {
        choose_training_set(rest);
        return true;
    }
    if (verb == "default_set") {
        default_training_set();
        return true;
    }
    if (verb == "save_weights") {
        save_weights(rest);
        return true;
    }
    if (verb == "load_weights") {
        status_ = "Reading " + file_name(rest) + "...";
        load_model(rest, Job::Weights);
        return true;
    }
    if (verb == "class") {
        const size_t equals = rest.rfind('=');
        if (equals == std::string::npos) return false;
        const std::string name = rest.substr(0, equals);
        for (fo::ClassRow& row : rows_) {
            if (row.name == name && row.teachable) row.ticked = rest.substr(equals + 1) == "on";
        }
        show_model();
        return true;
    }
    if (verb == "second_look") {
        fields_.second_look = rest == "on";
        show_model();
        return true;
    }
    if (verb == "split") {
        const size_t comma = rest.find(',');
        const auto train = number_in(rest.substr(0, comma));
        const auto validate = comma == std::string::npos
                                  ? std::optional<double>()
                                  : number_in(rest.substr(comma + 1));
        if (!train || !validate) return false;
        fields_.train_share = static_cast<int>(*train);
        fields_.validate_share = static_cast<int>(*validate);
        fields_changed(false);
        return true;
    }
    if (verb == "drop") {
        static constexpr const char* kDrops[] = {"square",  "classes",  "look",
                                                 "weights", "set",      "options",
                                                 "by_class", "group",   "none"};
        if (std::none_of(std::begin(kDrops), std::end(kDrops),
                         [&rest](const char* name) { return rest == name; })) {
            return false;
        }
        drop_ask_ = rest;
        return true;
    }
    const std::optional<double> number = number_in(rest);
    if (!number) return false;
    if (verb == "metres") {
        fields_.metres = *number;
    } else if (verb == "pixels") {
        fields_.pixels = static_cast<int>(*number);
    } else if (verb == "views") {
        fields_.views = static_cast<int>(*number);
    } else if (verb == "ratio") {
        fields_.ratio = *number;
    } else if (verb == "batch") {
        fields_.batch = static_cast<int>(*number);
    } else if (verb == "epochs") {
        fields_.epochs = static_cast<int>(*number);
    } else if (verb == "mining") {
        fields_.mining = static_cast<int>(*number);
    } else if (verb == "threshold") {
        fields_.threshold = *number;
    } else {
        return false;
    }
    fields_changed(verb == "metres" || verb == "pixels");
    return true;
}

}  // namespace geolabeller::app
