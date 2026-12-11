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
// The training options shown (true) or folded.
constexpr const char* kOptionsKey = "detection/options_open";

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
    "enlarged - better at telling classes apart.";
constexpr const char* kViewsTip =
    "The turns of a snippet it learns from and looks at. 8 for\n"
    "objects at any angle, as on overhead imagery; 2 when objects\n"
    "are always upright.";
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
constexpr const char* kGroupTip =
    "Look at every image of the selected group that is not fully\n"
    "labelled, then open the proposals in Model Review.";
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
    options_open_ = store().flag(kOptionsKey, false);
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
    set_ = fo::set_texts(store(), project_path(), fields_.metres, fields_.pixels);
    // A training set that cannot be used is shown, not left folded away
    // (for now: what was chosen is kept).
    if (set_.problem && !options_open_) {
        options_open_ = true;
        fit_frames_ = 2;
    }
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
    const std::vector<const ImageEntry*> images =
        group_images ? group_images() : std::vector<const ImageEntry*>{};
    if (images.empty()) {
        status_ = "No group is selected, or it has no images.";
        return;
    }
    save_settings();
    const std::string what = "in the selected group";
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

// The form of a step: names in a column of their own, what they set beside
// them.
bool begin_form(const char* id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_None)) return false;
    ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed,
                            ImGui::GetFontSize() * 7.5f);
    ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);
    return true;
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

void FindObjectsWindow::show_options(bool open) {
    if (open == options_open_) return;
    options_open_ = open;
    store().set_flag(kOptionsKey, open);
    fit_frames_ = 2;
}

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
    // The first time, 600 px wide; a height of 0 keeps it hidden the frame
    // it is first measured in, and fit_height sizes it.
    ImGui::SetNextWindowSize(ImVec2(std::min(600.0f * unit, main->Size.x * 0.95f), 0.0f),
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
    // Never shorter than its foot and a few rows of the steps.
    if (foot_height_ > 0.0f) {
        ImGui::SetNextWindowSizeConstraints(
            ImVec2(0.0f, chrome_ + foot_height_ + style.ItemSpacing.y +
                             ImGui::GetFrameHeightWithSpacing() * 4.0f),
            ImVec2(FLT_MAX, FLT_MAX));
    }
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

void FindObjectsWindow::draw_target() {
    const float em = ImGui::GetFontSize();
    const bool busy = task_ != nullptr;
    step("1   What to look for");
    ImGui::BeginDisabled(busy);
    if (begin_form("##target")) {
        form_row("Square");
        ImGui::SetNextItemWidth(em * 8.0f);
        bool square =
            committed(ImGui::InputDouble("##metres", &fields_.metres, 0.5, 5.0, "%.1f m"));
        ImGui::SetItemTooltip("%s", kSquareTip);
        ImGui::SameLine();
        ImGui::TextUnformatted("resampled to");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(em * 7.0f);
        square = committed(ImGui::InputInt("##pixels", &fields_.pixels, 4, 16)) || square;
        ImGui::SetItemTooltip("%s", kPixelsTip);
        if (square) fields_changed(true);
        if (!hint_.empty()) {
            form_row("");
            wrapped_in(hint_, muted());
        }

        form_row("Classes");
        // A tick box a row, two to six rows; more scroll.
        const float rows_height =
            ImGui::GetFrameHeightWithSpacing() *
                static_cast<float>(std::clamp<size_t>(rows_.size(), 2, 6)) -
            ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y * 2.0f;
        if (ImGui::BeginChild("##classes", ImVec2(0.0f, rows_height), ImGuiChildFlags_Borders)) {
            bool ticked_changed = false;
            for (fo::ClassRow& row : rows_) {
                ImGui::BeginDisabled(!row.teachable);
                ImGui::PushID(row.name.c_str());
                ticked_changed = ImGui::Checkbox(row.text.c_str(), &row.ticked) || ticked_changed;
                ImGui::PopID();
                ImGui::EndDisabled();
            }
            if (rows_.empty()) ImGui::TextDisabled("No labels yet.");
            if (ticked_changed) show_model();
        }
        ImGui::EndChild();
        ImGui::SetItemTooltip("%s", kClassesTip);

        form_row("Second look");
        if (ImGui::Checkbox("Name each proposal's class again", &fields_.second_look)) {
            show_model();
        }
        ImGui::SetItemTooltip("%s", kSecondLookTip);
        form_row("Views");
        ImGui::BeginDisabled(!fields_.second_look);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char* current = fo::kViewChoices[0].text;
        for (const fo::ViewChoice& c : fo::kViewChoices) {
            if (c.views == fields_.views) current = c.text;
        }
        if (ImGui::BeginCombo("##views", current)) {
            for (const fo::ViewChoice& c : fo::kViewChoices) {
                if (ImGui::Selectable(c.text, c.views == fields_.views)) {
                    fields_.views = c.views;
                    show_model();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", kViewsTip);
        ImGui::EndDisabled();
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
}

void FindObjectsWindow::draw_training() {
    const bool busy = task_ != nullptr;
    const bool ready = can_learn() && !project_path().empty();
    step("2   Train the detector");
    draw_card();
    ImGui::Spacing();
    if (primary_button("Train", ready && !busy)) train();
    ImGui::SetItemTooltip("%s", kTrainTip);
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready || busy);
    if (ImGui::Button("Load Weights...")) {
        if (const auto picked = ask_open_file(window_, {{"Detector weights", "h5"}},
                                              folder_of(project_path()))) {
            status_ = "Reading " + file_name(*picked) + "...";
            load_model(*picked, Job::Weights);
        }
    }
    ImGui::SetItemTooltip("%s", kLoadWeightsTip);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready || busy || !model_);
    if (ImGui::Button("Save Weights...")) {
        const std::string start =
            fo::weights_path(project_path(), model_->metres, model_->pixels);
        if (const auto picked = ask_save_file(window_, {{"Detector weights", "h5"}},
                                              folder_of(start), file_name(start))) {
            save_weights(*picked);
        }
    }
    ImGui::SetItemTooltip("%s", kSaveWeightsTip);
    ImGui::EndDisabled();
    draw_options();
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
        wrapped_in(card.note, card.state == fo::DetectorState::OutOfDate ? kAmber : muted());
        if (!card.figures.empty()) {
            ImGui::Spacing();
            wrapped_in(card.scored_on, muted());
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
            if (!card.classes.empty()) {
                ImGui::Spacing();
                const ImGuiTableFlags flags =
                    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH;
                if (ImGui::BeginTable("##per_class", 4, flags)) {
                    ImGui::TableSetupColumn("Class", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                    ImGui::TableSetupColumn("Test labels", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                    ImGui::TableSetupColumn("Found", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                    ImGui::TableSetupColumn("Precision", ImGuiTableColumnFlags_WidthStretch, 1.0f);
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
            }
        }
    }
    ImGui::EndChild();
}

void FindObjectsWindow::draw_options() {
    const float em = ImGui::GetFontSize();
    const bool busy = task_ != nullptr;
    const bool saved = !project_path().empty();
    const bool ready = can_learn() && saved;
    ImGui::Spacing();
    ImGui::SetNextItemOpen(options_open_, ImGuiCond_Always);
    const bool open = ImGui::TreeNodeEx("Training options##options",
                                        ImGuiTreeNodeFlags_NoTreePushOnOpen |
                                            ImGuiTreeNodeFlags_FramePadding);
    ImGui::SetItemTooltip("The file the snippets are kept in, and how it learns from them.");
    if (open != options_open_) show_options(open);
    if (!open) {
        // What they are, folded.
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, muted());
        ImGui::TextUnformatted(fields_.options_text().c_str());
        ImGui::PopStyleColor();
        return;
    }
    if (!begin_form("##options_form")) return;
    form_row("Training set");
    ImGui::TextUnformatted(set_.name.c_str());
    if (!set_.name.empty()) {
        ImGui::SetItemTooltip("%s",
                              fo::training_set_path(store(), project_path(), fields_.metres,
                                                    fields_.pixels)
                                  .c_str());
    }
    form_row("");
    ImGui::BeginDisabled(!saved || busy);
    if (ImGui::Button("Choose...")) {
        const std::string now = fo::training_set_path(store(), project_path(), fields_.metres,
                                                      fields_.pixels);
        if (const auto picked = ask_save_file(window_, {{"Training sets", "h5"}},
                                              folder_of(now), file_name(now))) {
            choose_training_set(*picked);
        }
    }
    ImGui::SetItemTooltip("%s", kChooseTip);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!saved || busy || !fo::chosen_sets(store()).contains(project_path()));
    if (ImGui::Button("Default")) default_training_set();
    ImGui::SetItemTooltip("%s", kDefaultTip);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!ready || busy);
    if (ImGui::Button("Update")) update_training_set();
    ImGui::SetItemTooltip("%s", kUpdateTip);
    ImGui::EndDisabled();
    if (!set_.label.empty()) {
        form_row("");
        wrapped_in(set_.label, set_.problem ? kAmber : muted());
    }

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
    const bool busy = task_ != nullptr;
    const bool ready = can_learn() && !project_path().empty();
    step("3   Find objects");
    if (!begin_form("##finding")) return;
    form_row("Propose at");
    ImGui::SetNextItemWidth(em * 6.5f);
    ImGui::BeginDisabled(busy);
    if (committed(ImGui::InputDouble("##threshold", &fields_.threshold, 0.05, 0.1, "%.2f"))) {
        fields_.hold();
    }
    ImGui::SetItemTooltip("%s", kThresholdTip);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, muted());
    ImGui::TextUnformatted("sure or more");
    ImGui::PopStyleColor();
    form_row("");
    if (primary_button("Find in Selected Group", ready && !busy && model_)) run_group();
    ImGui::SetItemTooltip("%s", kGroupTip);
    ImGui::SameLine();
    const std::string path = project_path();
    ImGui::BeginDisabled(path.empty() || !exists(detection::proposals_path(path)));
    if (ImGui::Button("Open in Model Review")) open_in_review();
    ImGui::SetItemTooltip("%s", kReviewTip);
    ImGui::EndDisabled();
    ImGui::EndTable();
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
    if (verb == "options") {
        show_options(rest == "on");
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
