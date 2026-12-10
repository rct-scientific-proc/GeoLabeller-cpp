#include "app/find_objects_window.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <exception>
#include <filesystem>
#include <utility>

#include <imgui.h>

#include "app/file_dialogs.h"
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

// The label column of the form.
void row_label(const char* text, float width) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(width);
}

// A wrapped line of text in the form's second column.
void wrapped(const std::string& text, float indent) {
    if (text.empty()) return;
    ImGui::SetCursorPosX(indent);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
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
    model_text_ = fo::model_text(model_ ? &*model_ : nullptr, saved, changed);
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
        return Loaded{raster::detectorfile::load(path), path};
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

void FindObjectsWindow::frame() {
    if (!open_) return;
    follow();
    if (!open_) return;
    poll_work();

    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const ImGuiViewport* main = ImGui::GetMainViewport();
    // A height of 0 fits the window to what it holds.
    ImGui::SetNextWindowSize(ImVec2(std::min(600.0f * unit, main->Size.x * 0.95f), 0.0f),
                             ImGuiCond_FirstUseEver);
    if (refit_) {
        ImGui::SetNextWindowSize(ImVec2(refit_width_, 0.0f));
        refit_ = false;
    }
    ImGui::SetNextWindowPos(main->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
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
                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse);
    focused_ = shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (shown) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(learning_.text().c_str());
        ImGui::PopTextWrapPos();
        draw_detector();
        draw_finding();
        draw_bottom();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float needed =
            ImGui::GetCursorPosY() - style.ItemSpacing.y + style.WindowPadding.y;
        if (needed > ImGui::GetWindowHeight() + 1.0f) {
            refit_ = true;
            refit_width_ = ImGui::GetWindowWidth();
        }
    }
    ImGui::End();
    if (!keep) close_now();
}

void FindObjectsWindow::draw_detector() {
    const float em = ImGui::GetFontSize();
    const float label = em * 8.0f;
    const bool busy = task_ != nullptr;
    const bool saved = !project_path().empty();
    const bool ready = can_learn() && saved;
    ImGui::SeparatorText("The detector");

    ImGui::BeginDisabled(busy);
    row_label("Square", label);
    ImGui::SetNextItemWidth(em * 8.0f);
    bool square = committed(ImGui::InputDouble("##metres", &fields_.metres, 0.5, 5.0, "%.1f m"));
    ImGui::SetItemTooltip("%s", kSquareTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("resampled to");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 7.0f);
    square = committed(ImGui::InputInt("##pixels", &fields_.pixels, 4, 16)) || square;
    ImGui::SetItemTooltip("%s", kPixelsTip);
    if (square) {
        fields_.hold();
        hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
        show_set();
    }
    wrapped(hint_, label);

    row_label("Classes", label);
    const float rows_height =
        ImGui::GetTextLineHeightWithSpacing() *
            static_cast<float>(std::clamp<size_t>(rows_.size(), 3, 6)) +
        ImGui::GetStyle().FramePadding.y * 2.0f;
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

    ImGui::SetCursorPosX(label);
    ImGui::Checkbox("Second look at each proposal's class", &fields_.second_look);
    ImGui::SetItemTooltip("%s", kSecondLookTip);
    ImGui::SameLine();
    ImGui::BeginDisabled(!fields_.second_look);
    ImGui::SetNextItemWidth(-FLT_MIN);
    const char* current = fo::kViewChoices[0].text;
    for (const fo::ViewChoice& c : fo::kViewChoices) {
        if (c.views == fields_.views) current = c.text;
    }
    if (ImGui::BeginCombo("##views", current)) {
        for (const fo::ViewChoice& c : fo::kViewChoices) {
            if (ImGui::Selectable(c.text, c.views == fields_.views)) fields_.views = c.views;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", kViewsTip);
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    row_label("Training set", label);
    ImGui::TextUnformatted(set_.name.c_str());
    if (!set_.name.empty()) {
        ImGui::SetItemTooltip("%s",
                              fo::training_set_path(store(), project_path(), fields_.metres,
                                                    fields_.pixels)
                                  .c_str());
    }
    ImGui::SetCursorPosX(label);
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
    wrapped(set_.label, label);

    ImGui::BeginDisabled(busy);
    row_label("Split", label);
    ImGui::SetNextItemWidth(em * 7.0f);
    if (committed(ImGui::InputInt("% train", &fields_.train_share))) fields_.hold();
    ImGui::SetItemTooltip("%s", kSplitTip);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 7.0f);
    if (committed(ImGui::InputInt("% validate", &fields_.validate_share))) fields_.hold();
    ImGui::SetItemTooltip("%s", kSplitTip);
    ImGui::SameLine();
    ImGui::TextUnformatted(fields_.test_text().c_str());

    row_label("Hard negatives", label);
    ImGui::SetNextItemWidth(em * 7.0f);
    if (committed(ImGui::InputDouble("##ratio", &fields_.ratio, 1.0, 5.0, "%.0f x"))) {
        fields_.hold();
    }
    ImGui::SetItemTooltip("%s", kRatioTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("the labels at most");

    row_label("Learning", label);
    ImGui::TextUnformatted("batch");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 6.0f);
    if (committed(ImGui::InputInt("##batch", &fields_.batch, 8, 64))) fields_.hold();
    ImGui::SetItemTooltip("Snippets in each step of learning.");
    ImGui::SameLine();
    ImGui::TextUnformatted("epochs at most");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 6.0f);
    if (committed(ImGui::InputInt("##epochs", &fields_.epochs, 1, 10))) fields_.hold();
    ImGui::SetItemTooltip("%s", kEpochsTip);
    row_label("Mining", label);
    ImGui::SetNextItemWidth(em * 6.0f);
    if (committed(ImGui::InputInt("##mining", &fields_.mining, 1, 1))) fields_.hold();
    ImGui::SetItemTooltip("%s", kMiningTip);
    ImGui::SameLine();
    ImGui::TextUnformatted("rounds of looking for its own mistakes");
    ImGui::EndDisabled();

    ImGui::SetCursorPosX(label);
    ImGui::BeginDisabled(!ready || busy);
    if (ImGui::Button("Train")) train();
    ImGui::SetItemTooltip("%s", kTrainTip);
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
    wrapped(model_text_, label);
}

void FindObjectsWindow::draw_finding() {
    const float em = ImGui::GetFontSize();
    const float label = em * 8.0f;
    const bool busy = task_ != nullptr;
    const bool ready = can_learn() && !project_path().empty();
    ImGui::SeparatorText("Finding objects");
    row_label("Propose at", label);
    ImGui::SetNextItemWidth(em * 7.0f);
    ImGui::BeginDisabled(busy);
    if (committed(ImGui::InputDouble("##threshold", &fields_.threshold, 0.05, 0.1, "%.2f"))) {
        fields_.hold();
    }
    ImGui::SetItemTooltip("%s", kThresholdTip);
    ImGui::EndDisabled();
    ImGui::SetCursorPosX(label);
    ImGui::BeginDisabled(!ready || busy || !model_);
    if (ImGui::Button("In the Selected Group")) run_group();
    ImGui::SetItemTooltip("%s", kGroupTip);
    ImGui::EndDisabled();
    ImGui::SameLine();
    const std::string path = project_path();
    ImGui::BeginDisabled(path.empty() || !exists(detection::proposals_path(path)));
    if (ImGui::Button("Open in Model Review")) open_in_review();
    ImGui::SetItemTooltip("%s", kReviewTip);
    ImGui::EndDisabled();
}

void FindObjectsWindow::draw_bottom() {
    ImGui::Spacing();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    float fraction = 0.0f;
    std::string status = status_;
    if (task_) {
        const learn::TaskProgress progress = task_->progress();
        if (!stopping_ && !progress.text.empty()) status = progress.text;
        fraction = progress.total > 0
                       ? static_cast<float>(std::min(progress.done, progress.total)) /
                             static_cast<float>(progress.total)
                       : -1.0f * static_cast<float>(ImGui::GetTime());
    }
    ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, std::round(8.0f * unit)), "");
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(status.c_str());
    ImGui::PopTextWrapPos();
    ImGui::BeginDisabled(!task_);
    if (ImGui::Button("Stop")) stop_work();
    ImGui::EndDisabled();
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize("Close").x -
                    ImGui::GetStyle().FramePadding.x * 2.0f);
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
        fields_.hold();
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
    fields_.hold();
    if (verb == "metres" || verb == "pixels") {
        hint_ = fo::hint(session_.project(), fields_.metres, fields_.pixels);
        show_set();
    }
    return true;
}

}  // namespace geolabeller::app
