#include "app/review_window.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <map>
#include <system_error>
#include <utility>

#include <imgui_internal.h>     // RenderTextEllipsis

#include "core/learn_examples.h"
#include "core/paths.h"
#include "core/python_text.h"
#include "core/review_centering.h"
#include "core/review_labelled.h"
#include "core/review_ledger.h"
#include "core/review_rules.h"
#include "raster/display_read.h"
#include "render/picture.h"

namespace geolabeller::app {

namespace {

// The Python window's measures (window.py), in its pixels.
constexpr float kCaptionPx = 20.0f;         // the strip under each picture
constexpr float kGridSpacing = 8.0f;
constexpr float kMinCellPx = 64.0f;
constexpr float kTitleWidth = 68.0f;        // the rows' bold names
constexpr float kMarkRingPx = 7.0f;         // the centre mark's ring...
constexpr float kMarkGapPx = 10.0f;         // ...its arms start here...
constexpr float kMarkPx = 9.0f;             // ...and run this far
constexpr double kHoverSeconds = 0.25;      // the chip in hand, after a rest
constexpr double kTipSeconds = 0.40;        // the description popup's rest
constexpr double kScrollSeconds = 0.12;     // a scroll settles first
constexpr double kAutoRadiusFraction = 0.25;

constexpr ImU32 kCellBack = IM_COL32(30, 30, 30, 255);
constexpr ImU32 kSelected = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kCursor = IM_COL32(255, 200, 0, 255);
constexpr ImU32 kHover = IM_COL32(255, 255, 255, 110);
constexpr ImU32 kEarlierShade = IM_COL32(0, 0, 0, 150);
constexpr ImU32 kLabelled = IM_COL32(80, 200, 255, 255);
constexpr ImU32 kText = IM_COL32(220, 220, 220, 255);
constexpr ImU32 kMark = IM_COL32(255, 255, 255, 230);
constexpr ImU32 kMovedMark = IM_COL32(0, 220, 255, 240);
constexpr ImU32 kMarkUnder = IM_COL32(0, 0, 0, 210);
constexpr ImU32 kHint = IM_COL32(150, 150, 150, 255);

constexpr const char* kChipKey = "model_review/chip_size";
constexpr const char* kMarkKey = "model_review/centre_mark";
constexpr const char* kColumnsKey = "model_review/columns";
constexpr const char* kPerPageKey = "model_review/per_page";
constexpr const char* kShowReviewedKey = "model_review/show_reviewed";
constexpr const char* kToleranceKey = "model_review/tolerance";
constexpr const char* kShowLabelledKey = "model_review/show_labelled";
constexpr const char* kLabelledKey = "model_review/labelled_px";
constexpr const char* kMoreKey = "model_review/more";
constexpr const char* kMinScoreKey = "model_review/min_score";
constexpr const char* kLabelsKey = "model_review/labels_panel";
constexpr const char* kAcceptKey = "model_review/accept";
constexpr const char* kLearnKey = "model_review/learn";

constexpr const char* kQuestionId = "###review-question";
constexpr const char* kAddClassId = "Add class###review-add-class";

constexpr const char* kOpenTip =
    "A JSON list of the model's mistakes: image, image_width,\n"
    "image_height, x, y, class, score. Ctrl+O.";
constexpr const char* kLabelTip =
    "The class a click gives a chip. Keys 1-9 pick by place in\n"
    "the list: onto the picked chips, or the chip under the\n"
    "cursor, which then moves on.";
constexpr const char* kAddClassTip =
    "A class the project does not have yet - rock, wake, whatever\n"
    "the clutter is - added to the project and made active.";
constexpr const char* kIgnoreTip =
    "Looked at, and nothing to label: the chip is remembered as\n"
    "reviewed and makes no label.";
constexpr const char* kIgnoreRestTip =
    "Every chip on this page not yet given a verdict is ignored,\n"
    "and the next page comes up. Ctrl+Z takes it back.";
constexpr const char* kAutoTip =
    "Move each picked chip's centre - or every chip on the page,\n"
    "with none picked - onto the nearest patch that stands out\n"
    "from the background, bright or dark. A first guess to look\n"
    "at: the mark shows where it landed, a double-click or a\n"
    "right-click puts it where you say, and Ctrl+Z takes it back.";
constexpr const char* kPredictedTip =
    "Which of the model's calls to look at. Each list runs from\n"
    "the chip it was surest of to the one it was least.";
constexpr const char* kShowTip =
    "Which chips the grid lists: all of them, the ones still to\n"
    "look at, the labelled - all, or one class - or the ignored;\n"
    "or one standing: Reviewed before (the done pile, with a note\n"
    "from an earlier import), Changed (an earlier answer with a\n"
    "new verdict in hand), Already in project (a label within the\n"
    "distance on the image) - those three whatever the Show\n"
    "boxes say. The list settles at the next page turn, so a chip\n"
    "just labelled stays put till then.";
constexpr const char* kScoreTip =
    "Only the chips the model scored at least this: 0.95 for the\n"
    "ones it was surest of, 0 for all of them. The status bar\n"
    "counts what it hides. Remembered.";
constexpr const char* kChipTip =
    "Source pixels read around each chip's centre - the file says\n"
    "only where the centre is.";
constexpr const char* kPerPageTip =
    "Chips on a page. Next and Previous, or PageDown and PageUp,\n"
    "turn the pages.";
constexpr const char* kMarkTip =
    "Mark where the label will go on each chip: the file's centre,\n"
    "or where you put it. Cyan once it has been moved.";
constexpr const char* kLabelsTip =
    "A panel on the left of the grid with every class stacked:\n"
    "click one and it is the active label, onto the picked chips\n"
    "or the chip under the cursor. Type in its box to shorten the\n"
    "list; Enter takes the first match. Drag a class up or down\n"
    "to put it under the key you want.";
constexpr const char* kSettingsTip =
    "Set once: the chip size, the columns, the chips per page,\n"
    "the chips reviewed before and those already in project, and\n"
    "how close a chip must lie to a label to count as already in\n"
    "project.";
constexpr const char* kShowReviewedTip =
    "Chips the file says were reviewed - imported, or ignored -\n"
    "shaded, with what they became. Kept off the grid otherwise.\n"
    "Give one a new verdict - a click, a number - and Import\n"
    "changes the label it made.";
constexpr const char* kShowLabelledTip =
    "Chips already in the project: a label on their image within\n"
    "the distance - placed by hand, or by another round. Framed\n"
    "in blue, with the label's class and how far off it is;\n"
    "Details marks the labels. Untick to clear them off the grid.\n"
    "A verdict on one goes onto that label, or makes a new one\n"
    "beside it when Details says so; Ignore leaves it alone.";
constexpr const char* kLabelledTip =
    "A chip whose centre lies this close to a label on its image\n"
    "is already in project. The Import Options distance to start\n"
    "with; remembered.";
constexpr const char* kToleranceTip =
    "How close a chip must lie to an entry of a project's old\n"
    "memory (before 2.9.4) to take it.";
constexpr const char* kImportTip =
    "Every labelled chip becomes a label on its image, with what\n"
    "the model said in its description; ignored chips make none.\n"
    "One undo step. The chips then leave the grid. Ctrl+Enter.";
constexpr const char* kFilterTip =
    "Type part of a class name to shorten the list. Enter takes\n"
    "the first class left and Escape clears the box; either way\n"
    "the keys are the grid's again.";
constexpr const char* kListTip =
    "Click a class: it is the active label, and the picked chips\n"
    "- or the chip under the cursor - take it. The number is the\n"
    "key that picks it (an arrow means Shift held); the count is\n"
    "the chips an import gives it. Drag a class up or down to put\n"
    "it under the key you want - Ignore stays on top, and the\n"
    "order is yours from then on. Clear the filter box to drag.";
constexpr const char* kPanelAddTip =
    "A class the project does not have yet, added and made active.";
constexpr const char* kLearnTip =
    "A model from the verdicts, to sort what is left: the\n"
    "training, and the suggestions it makes.";
constexpr const char* kTrainTip =
    "A small classifier trained on the verdicts given here, the\n"
    "project's memory of earlier rounds and its labels of those\n"
    "classes, Ignore counting as a class. Every chip still to look\n"
    "at then gets a suggested class and a confidence. A fifth of\n"
    "the chips is held out, and the accuracy reported is on those.";
constexpr const char* kSuggestTip =
    "Suggestions again from the model as trained - after a\n"
    "chip-size change, or for the next round's file - without\n"
    "training again.";
constexpr const char* kSaveSnippetsTip =
    "Read every chip of the file, and everything there is to\n"
    "learn from, into the snippet store now - small, under the\n"
    "system's temporary folder - so training and suggesting read\n"
    "them and not the imagery. Done anyway as chips are needed;\n"
    "this does it ahead.";
constexpr const char* kClearSnippetsTip = "Delete the saved snippets.";
constexpr const char* kResultsTip =
    "The training window: the progress while it runs, the\n"
    "report after.";
constexpr const char* kOrderTip =
    "The grid's order: the model's score, or the suggestion's\n"
    "confidence - the surest first either way.";
constexpr const char* kSuggestedTip = "Only the chips the model suggests this class for.";
constexpr const char* kAcceptOneTip =
    "The suggested class onto the picked chips, or onto the chip\n"
    "under the cursor, which then moves on.";
constexpr const char* kAcceptPageTip =
    "Every chip on this page still without a verdict whose\n"
    "suggestion is at least this sure gets it - one thing to take\n"
    "back with Ctrl+Z.";
constexpr const char* kHintText =
    "Click a chip, or press its label's number with the cursor on it, to "
    "label it; arrows move the cursor, Enter labels and moves on, I ignores "
    "the rest of the page, M shows the chip on its image. F1 lists every "
    "key.";

ImU32 colour_of(const view::Colour& colour, int alpha = 255) {
    return IM_COL32(colour.r, colour.g, colour.b, alpha);
}

std::string plural(std::int64_t n, const std::string& word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

std::optional<double> number_in(const std::string& text) {
    try {
        size_t used = 0;
        const double value = std::stod(text, &used);
        if (used == text.size()) return value;
    } catch (...) {
    }
    return std::nullopt;
}

// A whole-number setting held to its box's range (QSpinBox.setValue).
int whole_setting(const Settings& settings, const char* key, int fallback, int low,
                  int high) {
    const double value = settings.number(key, fallback);
    if (!std::isfinite(value)) return fallback;
    return std::clamp(static_cast<int>(value), low, high);
}

// A box choosing one of ``choices``; the index chosen, or -1. A separator
// is a line, and a greyed entry cannot be chosen.
int choice_box(const char* id, const std::vector<view::ReviewChoice>& choices, int current,
               float min_width, const char* tip) {
    float widest = 0.0f;
    for (const auto& choice : choices) {
        widest = std::max(widest, ImGui::CalcTextSize(choice.text.c_str()).x);
    }
    ImGui::SetNextItemWidth(std::max(min_width, widest + ImGui::GetFrameHeight() +
                                                    ImGui::GetStyle().FramePadding.x * 2.0f));
    const char* preview = current >= 0 && current < static_cast<int>(choices.size())
                              ? choices[static_cast<size_t>(current)].text.c_str()
                              : "";
    int chosen = -1;
    if (ImGui::BeginCombo(id, preview)) {
        for (size_t i = 0; i < choices.size(); ++i) {
            const view::ReviewChoice& choice = choices[i];
            if (choice.separator) {
                ImGui::Separator();
                continue;
            }
            ImGui::BeginDisabled(!choice.enabled);
            const bool on = static_cast<int>(i) == current;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(choice.text.c_str(), on)) chosen = static_cast<int>(i);
            ImGui::PopID();
            if (on) ImGui::SetItemDefaultFocus();
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
    if (tip != nullptr) ImGui::SetItemTooltip("%s", tip);
    return chosen;
}

// A spin box of whole numbers: the value when a new one was set (as Qt's
// box with keyboard tracking off reports it: on Enter or leaving it).
std::optional<int> whole_box(const char* id, int value, int low, int high, int step,
                             float width, const char* suffix, const char* tip) {
    ImGui::SetNextItemWidth(width);
    int edited = value;
    const bool changed = ImGui::InputInt(id, &edited, step, step * 4,
                                         ImGuiInputTextFlags_EnterReturnsTrue);
    const bool left = ImGui::IsItemDeactivatedAfterEdit();
    if (tip != nullptr) ImGui::SetItemTooltip("%s", tip);
    if (suffix != nullptr) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted(suffix);
    }
    edited = std::clamp(edited, low, high);
    if ((changed || left) && edited != value) return edited;
    return std::nullopt;
}

std::optional<double> decimal_box(const char* id, double value, double low, double high,
                                  double step, float width, const char* tip) {
    ImGui::SetNextItemWidth(width);
    double edited = value;
    const bool changed = ImGui::InputDouble(id, &edited, step, step * 4, "%.2f",
                                            ImGuiInputTextFlags_EnterReturnsTrue);
    const bool left = ImGui::IsItemDeactivatedAfterEdit();
    if (tip != nullptr) ImGui::SetItemTooltip("%s", tip);
    edited = std::round(std::clamp(edited, low, high) * 100.0) / 100.0;
    if ((changed || left) && edited != value) return edited;
    return std::nullopt;
}

// A button that stays down while on (Qt's checkable button).
bool toggle_button(const char* text, bool on) {
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(text);
    if (on) ImGui::PopStyleColor();
    return clicked;
}

// A small square of a class's colour, before its name.
void swatch(const std::optional<view::Colour>& colour) {
    const float side = std::round(ImGui::GetTextLineHeight() * 0.8f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float top = at.y + std::round((ImGui::GetTextLineHeight() - side) / 2.0f);
    if (colour) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(ImVec2(at.x, top), ImVec2(at.x + side, top + side),
                            colour_of(*colour));
        draw->AddRect(ImVec2(at.x, top), ImVec2(at.x + side, top + side),
                      IM_COL32(40, 40, 40, 255));
    }
    ImGui::Dummy(ImVec2(side, ImGui::GetTextLineHeight()));
    ImGui::SameLine();
}

// The next group of a row on this line when it fits, else on the next,
// under the row's first control (``indent``). ``width``: the group's.
void flow(float width, float indent, float spacing = -1.0f) {
    ImGui::SameLine(0.0f, spacing);
    if (ImGui::GetContentRegionAvail().x < width) {
        ImGui::NewLine();
        ImGui::SetCursorPosX(indent);
    }
}

// A label and a box after it: the room they take.
float labelled_width(const char* text, float box, const char* suffix = nullptr) {
    const ImGuiStyle& style = ImGui::GetStyle();
    float width = ImGui::CalcTextSize(text).x + style.ItemSpacing.x + box;
    if (suffix != nullptr) width += style.ItemInnerSpacing.x + ImGui::CalcTextSize(suffix).x;
    return width;
}

float button_width(const char* text) {
    return ImGui::CalcTextSize(text, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
}

float check_width(const char* text) {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
           ImGui::CalcTextSize(text).x;
}

// What the chips are compared with - the images and their labels, where
// and what each is - in one number: a save, or a change elsewhere in the
// project, leaves it as it was, and the grid is not refreshed for it
// (Python refreshes the window on label changes only).
std::uint64_t labels_fingerprint(const Project& project) {
    std::uint64_t hash = 1469598103934665603ULL;    // FNV-1a
    const auto mix = [&hash](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
    };
    for (const auto& image : project.images()) {
        mix(image->path.data(), image->path.size());
        for (const Label& label : image->labels) {
            mix(&label.id, sizeof label.id);
            mix(label.class_name.data(), label.class_name.size());
            mix(&label.pixel_x, sizeof label.pixel_x);
            mix(&label.pixel_y, sizeof label.pixel_y);
            const char* created = "";
            if (label.attribution.is_object() && label.attribution.contains("created")) {
                created = "c";
            }
            mix(created, 1);
        }
    }
    return hash;
}

bool writable(const std::string& path) {
    std::error_code error;
    const auto status = std::filesystem::status(from_utf8(path), error);
    if (error || !std::filesystem::exists(status)) return false;
    return (status.permissions() & std::filesystem::perms::owner_write) !=
           std::filesystem::perms::none;
}

std::string capitalised(std::string text) {
    if (!text.empty()) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

}  // namespace

ReviewWindow::ReviewWindow(view::Session& session, Settings& settings, Learning& learning,
                           bool for_picture, std::function<void()> wake)
    : session_(session),
      settings_(settings),
      learning_(learning),
      for_picture_(for_picture),
      loader_(4, {}, {}, std::move(wake)),
      textures_(render::upload_rgb_texture, render::release_texture) {
    restore_settings();
    make_model();
    seen_epoch_ = session_.project_epoch();
    seen_serial_ = session_.edit_serial();
}

ReviewWindow::~ReviewWindow() {
    // The work first: it reads through the learner and the store.
    train_task_.reset();
    suggest_task_.reset();
    save_task_.reset();
    loader_.shutdown();
}

// -- settings ------------------------------------------------------------------------------

void ReviewWindow::restore_settings() {
    if (for_picture_) return;       // a picture's settings are nobody's
    mark_ = settings_.flag(kMarkKey, true);
    labels_panel_ = settings_.flag(kLabelsKey, true);
    more_ = settings_.flag(kMoreKey, false);
    learn_ = settings_.flag(kLearnKey, false);
    tolerance_ = whole_setting(settings_, kToleranceKey,
                               static_cast<int>(kDefaultTolerancePx), 1, 500);
}

void ReviewWindow::make_model() {
    view::ReviewOptions options;
    options.labelled_px = std::clamp(static_cast<int>(std::lround(default_distance(settings_))),
                                     1, 500);
    if (!for_picture_) {
        options.chip_px = whole_setting(settings_, kChipKey, options.chip_px, 32, 2048);
        options.columns = whole_setting(settings_, kColumnsKey, options.columns, 1, 16);
        options.per_page = whole_setting(settings_, kPerPageKey, options.per_page, 6, 600);
        options.labelled_px =
            whole_setting(settings_, kLabelledKey, options.labelled_px, 1, 500);
        options.show_reviewed = settings_.flag(kShowReviewedKey, false);
        // On to start with (2.9.7): the users asked for these chips to be
        // told apart, not taken away.
        options.show_labelled = settings_.flag(kShowLabelledKey, true);
        const double floor = settings_.number(kMinScoreKey, 0.0);
        options.score_floor =
            std::isfinite(floor) ? std::round(std::clamp(floor, 0.0, 1.0) * 100.0) / 100.0 : 0.0;
        const double accept = settings_.number(kAcceptKey, options.accept_floor);
        if (std::isfinite(accept)) {
            options.accept_floor = std::round(std::clamp(accept, 0.5, 0.99) * 100.0) / 100.0;
        }
    }
    model_ = std::make_unique<view::ReviewGrid>(settings_, options);
    model_->project = [this]() -> const Project* { return &session_.project(); };
    model_->on_class_requested = [this](const std::string& name) {
        // MainWindow._add_class_from_review: one undo step, and the
        // window's classes follow at once.
        session_.add_class(name);
        seen_serial_ = session_.edit_serial();
        seen_labels_ = labels_fingerprint(session_.project());
        sync_classes();
    };
    model_->write_notes = [this](ReviewNotes& notes) { return write_notes(notes, quiet_write_); };
    seen_classes_.clear();
    seen_colours_.clear();
    sync_classes();
    seen_rebuilds_ = model_->rebuilds();
    seen_labels_ = labels_fingerprint(session_.project());
    tiles_.clear();
}

void ReviewWindow::save_settings() {
    if (for_picture_) return;
    const view::ReviewOptions& options = model_->options();
    settings_.set_number(kChipKey, options.chip_px);
    settings_.set_number(kColumnsKey, options.columns);
    settings_.set_number(kPerPageKey, options.per_page);
    settings_.set_number(kToleranceKey, tolerance_);
    settings_.set_number(kLabelledKey, options.labelled_px);
    settings_.set_flag(kShowLabelledKey, options.show_labelled);
    settings_.set_flag(kShowReviewedKey, options.show_reviewed);
    settings_.set_flag(kMarkKey, mark_);
    settings_.set_flag(kMoreKey, more_);
    settings_.set_flag(kLearnKey, learn_);
    settings_.set_number(kMinScoreKey, options.score_floor);
    settings_.set_flag(kLabelsKey, labels_panel_);
    settings_.set_number(kAcceptKey, options.accept_floor);
}

// -- shown, hidden, followed -----------------------------------------------------------------

void ReviewWindow::open() {
    follow();
    sync_classes();
    if (!open_) {
        open_ = true;
        learning_.probe();      // what the Learn row can do, found meanwhile
        // The labels changed while it was hidden: caught up; else the
        // pictures it lacks asked for again (showEvent).
        model_->shown();
        request_page();
    }
    raise_ = true;
}

void ReviewWindow::hide() {
    if (!open_) return;
    save_settings();
    loader_.cancel_all();
    // What was asked for and not read is asked for again when shown.
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        it = it->second.picture ? std::next(it) : tiles_.erase(it);
    }
    questions_.clear();
    question_open_ = false;
    add_class_open_ = false;
    pressed_.reset();
    hover_key_.reset();
    open_ = false;
    focused_ = false;
    // The work stops with the window (closeEvent); what it says when it
    // has stopped is taken in as ever.
    stop_work();
    if (results_) results_->close();
}

void ReviewWindow::ask_close() {
    const int n = pending();
    if (n == 0) {
        hide();
        return;
    }
    Question question;
    question.title = "Model Review";
    question.text = plural(n, "verdict") + " not yet imported will be lost. "
                    "Close the window anyway?";
    question.yes_no = true;
    question.on_yes = [this] { hide(); };
    ask(std::move(question));
}

void ReviewWindow::settle(const std::string& action, std::function<void()> then) {
    const int n = pending();
    if (n == 0) {
        if (then) then();
        return;
    }
    // Asked where the verdicts are: the window shown with the question.
    open();
    Question question;
    question.title = "Model Review";
    question.text = plural(n, "verdict") + " not yet imported will be lost. " +
                    capitalised(action) + " anyway?";
    question.yes_no = true;
    question.on_yes = std::move(then);
    ask(std::move(question));
}

void ReviewWindow::closing() {
    if (open_) save_settings();
    open_ = false;
    drop_learning();
    loader_.shutdown();
}

bool ReviewWindow::loading() const { return (open_ && !loader_.idle()) || working(); }

bool ReviewWindow::animating() const {
    if (!open_) return false;
    const double now = ImGui::GetTime();
    return (hover_key_ && now - hover_since_ < kTipSeconds + 0.05) || scrolled_at_ >= 0.0;
}

int ReviewWindow::pending() const { return static_cast<int>(model_->with_verdicts().size()); }

void ReviewWindow::rename_verdicts(const std::string& old_name, const std::string& new_name) {
    model_->rename_verdicts(old_name, new_name);
}

void ReviewWindow::follow() {
    if (session_.project_epoch() != seen_epoch_) {
        // Another project: the chips were matched onto the old one
        // (MainWindow._close_model_review, unasked - settle asked).
        seen_epoch_ = session_.project_epoch();
        seen_serial_ = session_.edit_serial();
        if (open_) save_settings();
        open_ = false;
        focused_ = false;
        loader_.cancel_all();
        questions_.clear();
        question_open_ = false;
        add_class_open_ = false;
        path_.clear();
        file_text_ = "No file open";
        title_ = kTitle;
        write_failed_ = false;
        misplaced_said_ = false;
        importing_ = false;
        drop_learning();
        make_model();
        return;
    }
    if (session_.edit_serial() != seen_serial_ && !importing_) {
        seen_serial_ = session_.edit_serial();
        sync_classes();
        const std::uint64_t labels = labels_fingerprint(session_.project());
        if (labels != seen_labels_) {
            seen_labels_ = labels;
            // The chips against the labels as they are now; hidden, when
            // shown again.
            model_->refresh_labels(open_);
        }
    }
}

void ReviewWindow::sync_classes() {
    const Project& project = session_.project();
    std::vector<view::Colour> colours;
    colours.reserve(project.classes.size());
    for (const std::string& name : project.classes) {
        colours.push_back(view::class_colour(project, name));
    }
    if (project.classes == seen_classes_ && colours == seen_colours_) return;
    seen_classes_ = project.classes;
    seen_colours_ = colours;
    model_->set_classes(seen_classes_, seen_colours_);
}

void ReviewWindow::say(const std::string& text) {
    Question question;
    question.title = "Model Review";
    question.text = text;
    ask(std::move(question));
}

void ReviewWindow::ask(Question question) {
    questions_.push_back(std::move(question));
    question_open_ = true;
    raise_ = true;
}

// -- the file --------------------------------------------------------------------------------

void ReviewWindow::open_file(const std::string& path, bool ask_first) {
    const std::string name = to_utf8(from_utf8(path).filename());
    const int n = pending();
    if (ask_first && n > 0) {
        Question question;
        question.title = "Model Review";
        question.text = plural(n, "verdict") + " not yet imported will be lost. Open " +
                        name + " anyway?";
        question.yes_no = true;
        question.on_yes = [this, path] { read_file(path); };
        ask(std::move(question));
        return;
    }
    read_file(path);
}

void ReviewWindow::read_file(const std::string& path) {
    const std::string name = to_utf8(from_utf8(path).filename());
    ParsedCandidates parsed;
    try {
        parsed = read_candidates(from_utf8(path));
    } catch (const ReviewFileError& problem) {
        say("Could not read " + name + " as a file of chips.\n\n" + problem.python_type() +
            ": " + problem.what());
        return;
    } catch (const std::exception& problem) {
        say("Could not read " + name + " as a file of chips.\n\n" + problem.what());
        return;
    }
    const HeaderReader& read_header = session_.header_reader();
    const ReviewSizeReader size_of =
        [&read_header](const std::string& image) -> std::optional<std::pair<int, int>> {
        if (!read_header) return std::nullopt;
        const std::optional<FileHeader> header = read_header(image);
        if (!header) return std::nullopt;
        return std::make_pair(header->width, header->height);
    };
    // The sizes read for images the project had none for are recorded on
    // them, as Python's match does.
    MatchedChips matched =
        match_candidates(parsed.candidates, session_.project(), parsed.malformed, size_of);
    if (matched.chips.empty()) {
        say("Nothing in " + name + " could be matched to this project.\n\n" +
            matched.report.summary() + ".");
        return;
    }
    path_ = path;
    write_failed_ = false;
    misplaced_said_ = false;
    // A project of before 2.9.4 holds its own memory: its notes on this
    // file's chips go into the file, once, and count from now.
    const std::vector<std::pair<std::int64_t, Verdict>> moved =
        migrate_memory(matched.chips, session_.project().model_review, tolerance_);
    // Where the file says each note's label is, before any is seated.
    std::unordered_map<std::int64_t, std::pair<std::optional<double>, std::optional<double>>>
        places;
    for (const Chip& chip : matched.chips) {
        if (chip.earlier) places[chip.key] = {chip.earlier->label_x, chip.earlier->label_y};
    }
    title_ = std::string(kTitle) + " - " + name;
    file_text_ = name + ": " + matched.report.summary();
    tiles_.clear();
    loader_.cancel_all();
    // The work was for the file before: its result would land on this
    // file's chips by number. The model stays, for Suggest.
    ++chips_gen_;
    stop_work();
    learn_report_.reset();
    model_->open(std::move(matched.chips), name, true);     // which fills the grid
    note_places(moved, places);
}

void ReviewWindow::note_places(
    const std::vector<std::pair<std::int64_t, Verdict>>& moved,
    const std::unordered_map<std::int64_t,
                             std::pair<std::optional<double>, std::optional<double>>>& places) {
    // The one write an open makes, once its chips are seated: the notes
    // moved in from the project's old memory, and every note the file
    // stores no place for whose chip took a label.
    ReviewNotes notes = notes_to_place(model_->chips(), moved, places);
    if (notes.empty()) return;
    quiet_write_ = moved.empty();
    const bool written = model_->write_open_notes(notes);
    quiet_write_ = false;
    if (!moved.empty()) {
        model_->note(plural(static_cast<std::int64_t>(moved.size()), "note") +
                     " moved from the project's memory into " + model_->source() +
                     (written ? "." : " - for this session only, the file could not be written."));
    }
}

bool ReviewWindow::write_notes(ReviewNotes& notes, bool quiet) {
    // ``notes`` with their labels' places already taken (the grid's
    // _place_labels): into the file, or said once why not. ``quiet``: the
    // write of an open, which no one asked for - a file that cannot be
    // written is not even tried.
    if (path_.empty() || notes.empty()) return false;
    if (quiet && !writable(path_)) return false;
    // Each chip's record as it was opened, so a note cannot land on
    // another spot a rewritten file put at its index.
    std::unordered_map<std::int64_t, RecordAnchor> anchors;
    for (const auto& [key, note] : notes) {
        if (const Chip* chip = model_->chip(key)) {
            anchors[key] = RecordAnchor{chip->image_name, chip->file_x, chip->file_y,
                                        chip->predicted};
        }
    }
    std::vector<std::int64_t> misplaced;
    try {
        write_outcomes(from_utf8(path_), notes, &misplaced, anchors);
    } catch (const std::exception& problem) {
        if (!write_failed_ && !quiet) {
            write_failed_ = true;
            say("The verdicts could not be noted in " + model_->source() + ": " +
                problem.what() +
                "\n\nThey hold for this session; the file keeps no memory of them.");
        }
        return false;
    }
    if (!misplaced.empty() && !misplaced_said_ && !quiet) {
        // The file is not the one opened: its records moved.
        misplaced_said_ = true;
        say(plural(static_cast<std::int64_t>(misplaced.size()), "note") +
            " could not be placed in " + model_->source() +
            ": the file has changed since it was opened, and those records are not "
            "the chips they were. They hold for this session. Open the file again to "
            "review it as it is now.");
    }
    return misplaced.empty();
}

void ReviewWindow::open_dialog() {
    const int n = pending();
    if (n == 0) {
        if (on_open_dialog) on_open_dialog();
        return;
    }
    Question question;
    question.title = "Model Review";
    question.text = plural(n, "verdict") + " not yet imported will be lost. "
                    "Open another file anyway?";
    question.yes_no = true;
    question.on_yes = [this] {
        if (on_open_dialog) on_open_dialog();
    };
    ask(std::move(question));
}

void ReviewWindow::start_import() {
    // _import: the question, then the chips handed over; from here
    // Ctrl+Z is the project's history.
    if (model_->with_verdicts().empty()) return;
    Question question;
    question.title = "Import to project";
    question.text = model_->import_summary();
    question.yes_no = true;
    question.yes_default = true;
    question.on_yes = [this] {
        const std::vector<view::ChipKey> keys = model_->begin_import();
        std::vector<Chip> chips;
        chips.reserve(keys.size());
        for (const view::ChipKey key : keys) {
            if (const Chip* chip = model_->chip(key)) chips.push_back(*chip);
        }
        if (!chips.empty() && on_import) {
            importing_ = true;
            on_import(std::move(chips), model_->source());
        }
    };
    ask(std::move(question));
}

void ReviewWindow::imported(const VerdictImport& result, const std::string& summary) {
    // The tail of MainWindow._import_model_review: the chips take their
    // notes and the file is written; the classes, then the chips against
    // the project; the window says what was done.
    importing_ = false;
    model_->record_outcomes(result.outcomes);
    seen_serial_ = session_.edit_serial();
    seen_labels_ = labels_fingerprint(session_.project());
    sync_classes();
    model_->refresh_earlier(true);
    model_->note("Imported: " + summary + ".");
}

// -- learning: the verdicts taught to a model, to sort what is left -----------------------

raster::ChipStore& ReviewWindow::ready_store() {
    if (!store_) store_ = std::make_unique<raster::ChipStore>();
    // The snippets drawn as the map draws them (display_settings.for_image),
    // from a copy: the reads run off this thread while the project may
    // change. Set only while no work runs.
    if (!working()) {
        std::map<std::string, DisplaySettings> display;
        for (const auto& image : session_.project().images()) {
            display.emplace(image->path, display_for(image->path));
        }
        store_->set_display_lookup([display = std::move(display)](const std::string& path) {
            const auto at = display.find(path);
            return at == display.end() ? DisplaySettings{} : at->second;
        });
    }
    return *store_;
}

std::vector<learn::KeyedPlace> ReviewWindow::places_to_look_at() const {
    // Every chip still without a verdict.
    std::vector<learn::KeyedPlace> places;
    for (const Chip& chip : model_->chips()) {
        if (chip.verdict || chip.reviewed_before()) continue;
        places.push_back({chip.key, {chip.image_path, chip.pixel_x, chip.pixel_y}});
    }
    return places;
}

learn::KeyedSuggestions ReviewWindow::keyed_suggestions() const {
    learn::KeyedSuggestions out;
    for (const auto& [key, suggestion] : model_->suggestions()) {
        out.emplace_back(key, learn::ClassSuggestion{suggestion.class_name, suggestion.confidence,
                                                     suggestion.probabilities});
    }
    return out;
}

void ReviewWindow::train() {
    // Train on the verdicts and suggest for what is left, off this thread.
    if (working()) return;
    const learn::FeatureNet* net = learning_.net();
    if (net == nullptr) {
        model_->note(learning_.text());
        return;
    }
    std::vector<LearnExample> examples =
        gather_learn_examples(session_.project(), model_->chips());
    const std::string why_not = learn_readiness(examples);
    if (!why_not.empty()) {
        model_->note(why_not);
        return;
    }
    const int size = model_->options().chip_px;
    raster::ChipStore& store = ready_store();
    if (!learner_ || learner_->chip_size() != size) {
        learner_ = std::make_unique<learn::ChipLearner>(size, store, *net);
    }
    std::vector<learn::KeyedPlace> places = places_to_look_at();
    const std::string title = "Training on " + std::to_string(examples.size()) +
                              " chips, for " + std::to_string(places.size()) + " to look at";
    train_task_ = std::make_unique<learn::LearnTask<learn::TrainOutcome>>(
        learn::train_job(*learner_, std::move(examples), std::move(places)));
    start_work("train", title);
}

void ReviewWindow::suggest() {
    // Suggestions again from the model as trained.
    if (working()) return;
    if (learning_.net() == nullptr) {
        model_->note(learning_.text());
        return;
    }
    if (!learner_ || !learner_->trained()) {
        model_->note("Train first.");
        return;
    }
    ready_store();
    std::vector<learn::KeyedPlace> places = places_to_look_at();
    const std::string title = "Suggesting for " + std::to_string(places.size()) + " chips";
    suggest_task_ = std::make_unique<learn::LearnTask<learn::KeyedSuggestions>>(
        learn::suggest_job(*learner_, std::move(places)));
    start_work("suggest", title);
}

void ReviewWindow::save_snippets() {
    // Every chip of the file, and everything there is to learn from, into
    // the snippet store ahead of time.
    if (working()) return;
    std::vector<ChipPlace> places;
    for (const Chip& chip : model_->chips()) {
        places.push_back({chip.image_path, chip.pixel_x, chip.pixel_y});
    }
    for (const LearnExample& example :
         gather_learn_examples(session_.project(), model_->chips())) {
        places.push_back({example.image_path, example.pixel_x, example.pixel_y});
    }
    const std::string title = "Saving " + std::to_string(places.size()) + " snippets";
    raster::ChipStore& store = ready_store();
    save_task_ = std::make_unique<learn::LearnTask<std::int64_t>>(
        learn::save_job(store, std::move(places), model_->options().chip_px));
    start_work("save", title);
}

void ReviewWindow::clear_snippets() {
    if (working()) return;
    raster::ChipStore& store = ready_store();
    const int n = store.clear();
    if (learner_) learner_->forget_all();
    model_->note(std::to_string(n) + " snippet file" + (n == 1 ? "" : "s") + " deleted from " +
                 to_utf8(store.root()) + ".");
}

void ReviewWindow::show_results() { results_window().show(); }

LearnResultsWindow& ReviewWindow::results_window() {
    if (!results_) {
        results_ = std::make_unique<LearnResultsWindow>();
        results_->on_stop = [this] { stop_work(); };
        results_->set_suggestions(keyed_suggestions(), model_->options().accept_floor);
        if (learn_report_) results_->set_report(*learn_report_);
    }
    return *results_;
}

void ReviewWindow::start_work(const char* kind, const std::string& title) {
    // The training window shows it (_start_work).
    work_kind_ = kind;
    work_gen_ = chips_gen_;
    learn_progress_ = title + "...";
    passed_ = {};
    LearnResultsWindow& window = results_window();
    window.start(title);
    window.show();
}

void ReviewWindow::stop_work() {
    if (!working()) return;
    if (train_task_) train_task_->stop();
    if (suggest_task_) suggest_task_->stop();
    if (save_task_) save_task_->stop();
    learn_progress_ = "Stopping...";
    results_window().stopping();
}

void ReviewWindow::work_failed(const std::string& text) {
    learn_progress_.clear();
    model_->note(text);
    results_window().failed(text);
}

void ReviewWindow::poll_work() {
    if (!working()) return;
    // What the job says, passed on as it changes (_on_work_progress).
    const learn::TaskProgress progress = train_task_    ? train_task_->progress()
                                         : suggest_task_ ? suggest_task_->progress()
                                                         : save_task_->progress();
    if (!progress.text.empty() &&
        (progress.text != passed_.text || progress.done != passed_.done ||
         progress.total != passed_.total)) {
        passed_ = progress;
        learn_progress_ = progress.text;
        results_window().progress(progress.text, progress.done, progress.total);
    }
    const bool finished = train_task_    ? train_task_->finished()
                          : suggest_task_ ? suggest_task_->finished()
                                          : save_task_->finished();
    if (!finished) return;
    // Taken off the window first (_on_work_finished follows the result).
    std::unique_ptr<learn::LearnTask<learn::TrainOutcome>> trained = std::move(train_task_);
    std::unique_ptr<learn::LearnTask<learn::KeyedSuggestions>> suggested =
        std::move(suggest_task_);
    std::unique_ptr<learn::LearnTask<std::int64_t>> saved = std::move(save_task_);
    std::string failure;
    bool ok = false;
    if (trained) {
        trained->wait();
        ok = trained->result().has_value();
        failure = trained->failure();
    } else if (suggested) {
        suggested->wait();
        ok = suggested->result().has_value();
        failure = suggested->failure();
    } else {
        saved->wait();
        ok = saved->result().has_value();
        failure = saved->failure();
    }
    if (!ok) {
        work_failed(failure);
        return;
    }
    LearnResultsWindow& window = results_window();
    const double threshold = model_->options().accept_floor;
    if (work_gen_ != chips_gen_) {
        // Begun for the file before this one: its suggestions would land
        // on this file's chips by number.
        const std::string text =
            "Finished, for the file before this one; dropped. Train again for this one.";
        model_->note(text);
        window.finished(nullptr, keyed_suggestions(), threshold, text);
        return;
    }
    const auto take = [this](const learn::KeyedSuggestions& suggestions) {
        std::vector<std::pair<view::ChipKey, view::ReviewSuggestion>> given;
        given.reserve(suggestions.size());
        for (const auto& [key, suggestion] : suggestions) {
            given.emplace_back(key, view::ReviewSuggestion{suggestion.class_name,
                                                           suggestion.confidence,
                                                           suggestion.probabilities});
        }
        model_->take_suggestions(std::move(given));
    };
    std::string text;
    if (trained) {
        const learn::TrainOutcome& outcome = *trained->result();
        learn_report_ = outcome.report;
        take(outcome.suggestions);
        const std::int64_t n = static_cast<std::int64_t>(outcome.suggestions.size());
        const std::string accuracy =
            outcome.report.held_out > 0
                ? "held-out accuracy " + python_percent(outcome.report.accuracy, 0) + "; "
                : std::string();
        model_->note("Trained: " + accuracy + std::to_string(n) + " chip" +
                     (n == 1 ? "" : "s") +
                     " given a suggestion, the grid ordered by it.");
        window.finished(&*learn_report_, keyed_suggestions(), threshold);
    } else if (suggested) {
        const learn::KeyedSuggestions& result = *suggested->result();
        take(result);
        const std::int64_t n = static_cast<std::int64_t>(result.size());
        model_->note(std::to_string(n) + " chip" + (n == 1 ? "" : "s") +
                     " given a suggestion, the grid ordered by it.");
        window.finished(nullptr, keyed_suggestions(), threshold);
    } else {
        text = std::to_string(*saved->result()) + " snippets read; " + ready_store().describe();
        model_->note(text);
        window.finished(nullptr, keyed_suggestions(), threshold, text);
    }
}

void ReviewWindow::drop_learning() {
    // The tasks stop at their next look and are waited for; then what
    // they read through can go.
    train_task_.reset();
    suggest_task_.reset();
    save_task_.reset();
    learner_.reset();
    learn_report_.reset();
    learn_progress_.clear();
    results_.reset();
}

// -- the page's pictures ------------------------------------------------------------------------

DisplaySettings ReviewWindow::display_for(const std::string& image_path) const {
    const Project& project = session_.project();
    const ImageEntry* image = project.image(image_path);
    return resolve(project.display_settings, image != nullptr ? image->group : std::string());
}

int ReviewWindow::cell_px() const {
    // The cells share the grid's width, so it never needs a sideways
    // scrollbar.
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const int columns = std::max(1, model_->options().columns);
    const float width = view_width_ - kGridSpacing * unit * (columns - 1) - 2.0f;
    return static_cast<int>(std::max(kMinCellPx * unit, std::floor(width / columns)));
}

void ReviewWindow::sync_tiles() {
    // A page rebuilt: its pictures asked for afresh.
    if (model_->rebuilds() != seen_rebuilds_) {
        seen_rebuilds_ = model_->rebuilds();
        loader_.cancel_all();
        tiles_.clear();
        parked_ = true;             // the page moved, not the mouse
        hover_key_.reset();
        request_page();
    } else if (model_->options().chip_px != requested_px_) {
        // Reads in flight at the old size would land after the new ones.
        loader_.cancel_all();
        for (auto& [key, tile] : tiles_) tile.fresh = false;
        request_page();
    }
    // A chip whose centre moved: read again around it; meanwhile the mark
    // moves on the old picture.
    for (const view::ChipKey key : model_->take_reloads()) {
        const Chip* chip = model_->chip(key);
        if (chip == nullptr || model_->cell(key) == nullptr) continue;
        tiles_[key].fresh = false;
        loader_.request_many({{static_cast<raster::SnippetKey>(key), chip->image_path,
                               chip->pixel_x, chip->pixel_y, display_for(chip->image_path)}},
                             model_->options().chip_px);
    }
    const view::ReviewScroll scroll = model_->take_scroll();
    if (scroll.top) to_top_ = true;
    if (scroll.key) scroll_to_ = scroll.key;
}

void ReviewWindow::request_page() {
    // The page's chips the window has no fresh picture for, the rows in
    // view first and then outwards.
    requested_px_ = model_->options().chip_px;
    const std::vector<view::ChipKey>& keys = model_->shown_keys();
    const int columns = std::max(1, model_->options().columns);
    const float top = to_top_ ? 0.0f : scroll_y_;
    const float bottom = top + view_height_;
    const float pitch = cell_pitch_ > 0.0f ? cell_pitch_ : 1.0f;
    std::vector<std::pair<float, size_t>> order;
    order.reserve(keys.size());
    for (size_t i = 0; i < keys.size(); ++i) {
        const auto found = tiles_.find(keys[i]);
        if (found != tiles_.end() && found->second.fresh) continue;
        const float y0 = static_cast<float>(i / static_cast<size_t>(columns)) * pitch;
        const float y1 = y0 + pitch;
        const float away = y1 < top ? top - y1 : y0 > bottom ? y0 - bottom : 0.0f;
        order.emplace_back(away, i);
    }
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<raster::SnippetLoader::Item> wanted;
    wanted.reserve(order.size());
    for (const auto& [away, i] : order) {
        const Chip* chip = model_->chip(keys[i]);
        if (chip == nullptr) continue;
        wanted.push_back({static_cast<raster::SnippetKey>(chip->key), chip->image_path,
                          chip->pixel_x, chip->pixel_y, display_for(chip->image_path)});
    }
    if (!wanted.empty()) loader_.request_many(wanted, requested_px_);
}

void ReviewWindow::take_pictures() {
    for (raster::SnippetDelivery& delivery : loader_.take_ready()) {
        const auto key = static_cast<view::ChipKey>(delivery.key);
        const Chip* chip = model_->chip(key);
        if (chip == nullptr || model_->cell(key) == nullptr) continue;  // off the page
        Tile& tile = tiles_[key];
        if (!delivery.picture) {
            tile.failed = true;
            tile.fresh = true;
            continue;
        }
        // The frame of THIS picture, from its own size: the chip size may
        // have changed since it was asked for.
        const int size = std::max(delivery.picture->width, delivery.picture->height);
        if (chip->image_width > 0 && chip->image_height > 0) {
            const raster::Window frame = raster::snippet_frame(
                chip->pixel_x, chip->pixel_y, size, static_cast<int>(chip->image_width),
                static_cast<int>(chip->image_height));
            tile.x0 = frame.x;
            tile.y0 = frame.y;
        } else {
            tile.x0 = static_cast<int>(std::lround(chip->pixel_x)) - size / 2;
            tile.y0 = static_cast<int>(std::lround(chip->pixel_y)) - size / 2;
        }
        tile.picture = std::move(delivery.picture);
        tile.failed = false;
        tile.fresh = true;
    }
}

std::optional<std::array<double, 2>> ReviewWindow::centre_on(const Chip& chip,
                                                              const Tile& tile) const {
    // Where the label will go, in the picture's pixels; none off it.
    if (!tile.picture) return std::nullopt;
    const double column = chip.pixel_x - tile.x0;
    const double row = chip.pixel_y - tile.y0;
    if (column < 0.0 || row < 0.0 || column >= tile.picture->width ||
        row >= tile.picture->height) {
        return std::nullopt;
    }
    return std::array<double, 2>{column, row};
}

view::ReviewCentreFound ReviewWindow::find_centre_of(const Chip& chip) const {
    view::ReviewCentreFound found;
    const auto tile = tiles_.find(chip.key);
    if (tile == tiles_.end() || !tile->second.picture) {
        found.waiting = true;
        return found;
    }
    // The frame of the picture held, its grey the mean of the three.
    const raster::RgbImage& image = *tile->second.picture;
    std::vector<float> grey(static_cast<size_t>(image.width) * image.height);
    for (size_t i = 0; i < grey.size(); ++i) {
        const std::uint8_t* rgb = image.rgb.data() + i * 3;
        grey[i] = static_cast<float>((static_cast<double>(rgb[0]) + rgb[1] + rgb[2]) / 3.0);
    }
    const GreyChip chip_grey{grey, image.width, image.height};
    const double radius = model_->options().chip_px * kAutoRadiusFraction;
    const std::optional<std::array<double, 2>> at = find_centre(
        chip_grey, {chip.pixel_x - tile->second.x0, chip.pixel_y - tile->second.y0}, radius);
    if (at) found.centre = std::array<double, 2>{tile->second.x0 + (*at)[0],
                                                 tile->second.y0 + (*at)[1]};
    return found;
}

// -- the frame ------------------------------------------------------------------------------------

void ReviewWindow::frame() {
    follow();
    poll_work();
    if (results_) {
        results_->set_threshold(model_->options().accept_floor);
        results_->frame();
    }
    if (!open_) return;
    sync_tiles();
    take_pictures();

    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const ImGuiViewport* main = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(1100.0f * unit, main->Size.x * 0.9f),
                                    std::min(760.0f * unit, main->Size.y * 0.9f)),
                             ImGuiCond_FirstUseEver);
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
    const std::string title = title_ + "###model-review";
    const bool shown = ImGui::Begin(title.c_str(), &keep,
                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoScrollbar |
                                        ImGuiWindowFlags_NoScrollWithMouse);
    focused_ = shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (shown) {
        file_row();
        labelling_row();
        view_row();
        if (more_) settings_row();
        if (learn_) learn_rows();
        ImGui::PushStyleColor(ImGuiCol_Text, kHint);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(kHintText);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        // The panes take what the bottom row leaves.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float bottom = std::max(ImGui::GetFrameHeight() + 8.0f * unit,
                                      ImGui::GetTextLineHeight() * 2.0f) +
                             style.ItemSpacing.y * 2.0f;
        const float height = std::max(ImGui::GetFontSize() * 8.0f,
                                      ImGui::GetContentRegionAvail().y - bottom);
        if (labels_panel_) {
            labels_panel(height);
            ImGui::SameLine();
        }
        grid(height);
        bottom_row();
        question();
        add_class_box();
        keys();
    }
    ImGui::End();
    textures_.end_frame();
    if (!keep) ask_close();
}

float ReviewWindow::titled(const char* title) {
    // Python's names are 68 px wide, which cuts "Suggestions" short: here
    // the column is as wide as its longest name needs.
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float width = std::max(kTitleWidth * unit, ImGui::CalcTextSize("Suggestions").x +
                                                         ImGui::GetStyle().ItemSpacing.x);
    const float x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(title);
    ImGui::SameLine(x + width);
    return x + width;
}

void ReviewWindow::file_row() {
    titled("File");
    if (ImGui::Button("Open file...")) open_dialog();
    ImGui::SetItemTooltip("%s", kOpenTip);
    ImGui::SameLine();
    // A long summary wraps; it never decides how wide the window must be.
    ImGui::PushTextWrapPos(0.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(file_text_.c_str());
    ImGui::PopTextWrapPos();
}

void ReviewWindow::labelling_row() {
    const float em = ImGui::GetFontSize();
    const float indent = titled("Labelling");
    ImGui::TextUnformatted("New label:");
    ImGui::SameLine();
    const std::vector<std::string>& classes = model_->classes();
    const int current = model_->label_index();
    float widest = em * 8.0f;
    for (const std::string& name : classes) {
        widest = std::max(widest, ImGui::CalcTextSize(name.c_str()).x + em * 1.5f);
    }
    ImGui::SetNextItemWidth(widest + ImGui::GetFrameHeight() +
                            ImGui::GetStyle().FramePadding.x * 2.0f);
    const char* preview = current >= 0 && current < static_cast<int>(classes.size())
                              ? classes[static_cast<size_t>(current)].c_str()
                              : "";
    if (ImGui::BeginCombo("##new-label", preview)) {
        for (size_t i = 0; i < classes.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            swatch(model_->colour_of(classes[i]));
            const bool on = static_cast<int>(i) == current;
            if (ImGui::Selectable(classes[i].c_str(), on)) model_->pick_label(static_cast<int>(i));
            if (on) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", kLabelTip);
    flow(button_width("Add class..."), indent);
    if (ImGui::Button("Add class...")) {
        add_class_open_ = true;
        add_class_focus_ = true;
        add_class_text_.clear();
    }
    ImGui::SetItemTooltip("%s", kAddClassTip);
    flow(button_width("Ignore (0)"), indent);
    if (toggle_button("Ignore (0)", model_->ignore_checked())) model_->click_ignore();
    ImGui::SetItemTooltip("%s", kIgnoreTip);
    flow(button_width("Ignore the rest of the page (I)"), indent);
    if (ImGui::Button("Ignore the rest of the page (I)")) model_->ignore_rest_of_page();
    ImGui::SetItemTooltip("%s", kIgnoreRestTip);
    flow(button_width("Auto-center"), indent, em);
    if (ImGui::Button("Auto-center")) {
        model_->auto_centre([this](const Chip& chip) { return find_centre_of(chip); });
    }
    ImGui::SetItemTooltip("%s", kAutoTip);
}

void ReviewWindow::view_row() {
    const float em = ImGui::GetFontSize();
    const float indent = titled("View");
    ImGui::TextUnformatted("Predicted:");
    ImGui::SameLine();
    const int predicted = choice_box("##predicted", model_->predicted_choices(),
                                     model_->predicted_index(), em * 10.0f, kPredictedTip);
    if (predicted >= 0) model_->choose_predicted(predicted);
    flow(labelled_width("Show:", em * 9.0f), indent);
    ImGui::TextUnformatted("Show:");
    ImGui::SameLine();
    const int show = choice_box("##show", model_->show_choices(), model_->show_index(),
                                em * 6.0f, kShowTip);
    if (show >= 0) model_->choose_show(show);
    flow(labelled_width("Score at least", em * 6.5f), indent);
    ImGui::TextUnformatted("Score at least");
    ImGui::SameLine();
    if (const auto floor = decimal_box("##score", model_->options().score_floor, 0.0, 1.0,
                                       0.05, em * 6.5f, kScoreTip)) {
        model_->set_score_floor(*floor);
    }
    flow(check_width("Centre mark"), indent, em);
    ImGui::Checkbox("Centre mark", &mark_);
    ImGui::SetItemTooltip("%s", kMarkTip);
    flow(check_width("Labels"), indent);
    ImGui::Checkbox("Labels", &labels_panel_);
    ImGui::SetItemTooltip("%s", kLabelsTip);
    flow(check_width("Settings"), indent, em);
    if (ImGui::ArrowButton("##settings-fold", more_ ? ImGuiDir_Down : ImGuiDir_Right)) {
        more_ = !more_;
    }
    ImGui::SetItemTooltip("%s", kSettingsTip);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Settings");
    if (ImGui::IsItemClicked()) more_ = !more_;
    ImGui::SetItemTooltip("%s", kSettingsTip);
    flow(check_width("Learn"), indent);
    if (ImGui::ArrowButton("##learn-fold", learn_ ? ImGuiDir_Down : ImGuiDir_Right)) {
        learn_ = !learn_;
    }
    ImGui::SetItemTooltip("%s", kLearnTip);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Learn");
    if (ImGui::IsItemClicked()) learn_ = !learn_;
    ImGui::SetItemTooltip("%s", kLearnTip);
}

void ReviewWindow::settings_row() {
    const float em = ImGui::GetFontSize();
    const float box = em * 6.5f;
    const view::ReviewOptions& options = model_->options();
    const float indent = titled("Settings");
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Chip size");
    ImGui::SameLine();
    if (const auto px = whole_box("##chip", options.chip_px, 32, 2048, 32, box, "px", kChipTip)) {
        model_->set_chip_px(*px);
    }
    flow(labelled_width("Columns", box * 0.8f), indent);
    ImGui::TextUnformatted("Columns");
    ImGui::SameLine();
    if (const auto columns = whole_box("##columns", options.columns, 1, 16, 1, box * 0.8f,
                                       nullptr, nullptr)) {
        model_->set_columns(*columns);
    }
    flow(labelled_width("Per page", box), indent);
    ImGui::TextUnformatted("Per page");
    ImGui::SameLine();
    if (const auto per_page = whole_box("##per-page", options.per_page, 6, 600, 1, box,
                                        nullptr, kPerPageTip)) {
        model_->set_per_page(*per_page);
    }
    flow(check_width("Show reviewed"), indent, em);
    bool reviewed = options.show_reviewed;
    if (ImGui::Checkbox("Show reviewed", &reviewed)) model_->set_show_reviewed(reviewed);
    ImGui::SetItemTooltip("%s", kShowReviewedTip);
    flow(check_width("Show already in project"), indent);
    bool labelled = options.show_labelled;
    if (ImGui::Checkbox("Show already in project", &labelled)) {
        model_->set_show_labelled(labelled);
    }
    ImGui::SetItemTooltip("%s", kShowLabelledTip);
    flow(labelled_width("Labelled within", box, "px"), indent);
    ImGui::TextUnformatted("Labelled within");
    ImGui::SameLine();
    if (const auto px = whole_box("##labelled", options.labelled_px, 1, 500, 1, box, "px",
                                  kLabelledTip)) {
        model_->set_labelled_px(*px);
    }
    flow(labelled_width("Same chip within", box, "px"), indent);
    ImGui::TextUnformatted("Same chip within");
    ImGui::SameLine();
    if (const auto px = whole_box("##tolerance", tolerance_, 1, 500, 1, box, "px",
                                  kToleranceTip)) {
        tolerance_ = *px;
    }
}

void ReviewWindow::learn_rows() {
    // _show_learning: what can be done, and what came of the last
    // training. ResNet18 is the only backbone (decision 2): no box for it.
    const float em = ImGui::GetFontSize();
    const bool training = working();
    const bool have_chips = !model_->chips().empty();
    const bool have_net = learning_.net() != nullptr;
    float indent = titled("Learn");
    ImGui::BeginDisabled(!have_net || training || !have_chips);
    if (ImGui::Button("Train on verdicts")) train();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kTrainTip);
    flow(button_width("Suggest"), indent);
    ImGui::BeginDisabled(!have_net || training || !have_chips || !learner_ ||
                         !learner_->trained());
    if (ImGui::Button("Suggest")) suggest();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kSuggestTip);
    if (training) {
        flow(button_width("Stop"), indent);
        if (ImGui::Button("Stop")) stop_work();
    }
    flow(button_width("Save snippets"), indent, em);
    ImGui::BeginDisabled(training || !have_chips);
    if (ImGui::Button("Save snippets")) save_snippets();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kSaveSnippetsTip);
    flow(button_width("Clear"), indent);
    ImGui::BeginDisabled(training);
    if (ImGui::Button("Clear")) clear_snippets();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kClearSnippetsTip);
    flow(button_width("Results..."), indent);
    ImGui::BeginDisabled(!results_);
    if (ImGui::Button("Results...")) show_results();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kResultsTip);
    const std::string text = training      ? learn_progress_
                             : learn_report_ ? learn_report_->summary()
                                             : learning_.text();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();

    // Suggestions: what the model thinks, on the grid.
    indent = titled("Suggestions");
    ImGui::BeginDisabled(model_->suggestions().empty());
    ImGui::TextUnformatted("Order by:");
    ImGui::SameLine();
    const int order = choice_box("##order", model_->order_choices(), model_->order_index(),
                                 em * 7.0f, kOrderTip);
    if (order >= 0) model_->choose_order(order);
    flow(labelled_width("Suggested:", em * 8.0f), indent);
    ImGui::TextUnformatted("Suggested:");
    ImGui::SameLine();
    const int suggested = choice_box("##suggested", model_->suggested_choices(),
                                     model_->suggested_index(), em * 6.0f, kSuggestedTip);
    if (suggested >= 0) model_->choose_suggested(suggested);
    flow(button_width("Accept (S)"), indent, em);
    if (ImGui::Button("Accept (S)")) model_->accept_suggestions();
    ImGui::SetItemTooltip("%s", kAcceptOneTip);
    flow(button_width("Accept the page at or above") + em * 6.5f, indent);
    if (ImGui::Button("Accept the page at or above")) model_->accept_page();
    ImGui::SetItemTooltip("%s", kAcceptPageTip);
    ImGui::SameLine();
    if (const auto floor = decimal_box("##accept", model_->options().accept_floor, 0.5, 0.99,
                                       0.05, em * 6.5f, kAcceptPageTip)) {
        model_->set_accept_floor(*floor);
    }
    ImGui::EndDisabled();
}

void ReviewWindow::labels_panel(float height) {
    // labels_panel.py: Ignore and every class, a click away; a filter box;
    // a class dragged up or down moves under another key.
    const float em = ImGui::GetFontSize();
    ImGui::BeginChild("##labels", ImVec2(std::round(em * 12.5f), height), ImGuiChildFlags_Borders);
    ImGui::TextUnformatted("Labels");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (panel_filter_edit_ != model_->panel_filter()) panel_filter_edit_ = model_->panel_filter();
    char buffer[256] = {};
    const size_t length = std::min(panel_filter_edit_.size(), sizeof buffer - 1);
    std::copy_n(panel_filter_edit_.data(), length, buffer);
    if (ImGui::InputTextWithHint("##filter", "Filter classes", buffer, sizeof buffer)) {
        panel_filter_edit_ = buffer;
        model_->set_panel_filter(panel_filter_edit_);
    }
    if (ImGui::IsItemActive()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
            ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            model_->panel_enter();
            ImGui::SetWindowFocus(nullptr);
            ImGui::SetWindowFocus(title_.c_str());
        } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            model_->panel_escape();
            ImGui::ClearActiveID();
        }
    }
    ImGui::SetItemTooltip("%s", kFilterTip);
    const float button = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("##classes", ImVec2(0.0f, -button));
    const std::vector<view::ReviewPanelRow>& rows = model_->panel_rows();
    const int current = model_->panel_current();
    for (size_t i = 0; i < rows.size(); ++i) {
        const view::ReviewPanelRow& row = rows[i];
        ImGui::PushID(static_cast<int>(i));
        swatch(row.colour);
        if (ImGui::Selectable(row.text.c_str(), static_cast<int>(i) == current)) {
            model_->panel_click(static_cast<int>(i));
        }
        ImGui::SetItemTooltip("%s", kListTip);
        if (model_->panel_draggable() && row.verdict != kIgnore &&
            ImGui::BeginDragDropSource()) {
            const int from = static_cast<int>(i);
            ImGui::SetDragDropPayload("REVIEW_CLASS_ROW", &from, sizeof from);
            ImGui::TextUnformatted(row.text.c_str());
            ImGui::EndDragDropSource();
        }
        if (model_->panel_draggable() && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("REVIEW_CLASS_ROW")) {
                const int from = *static_cast<const int*>(payload->Data);
                model_->panel_drop(from, static_cast<int>(i));
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (ImGui::Button("Add class...##panel", ImVec2(-FLT_MIN, 0.0f))) {
        add_class_open_ = true;
        add_class_focus_ = true;
        add_class_text_.clear();
    }
    ImGui::SetItemTooltip("%s", kPanelAddTip);
    ImGui::EndChild();
}

void ReviewWindow::grid(float height) {
    ImGui::BeginChild("##grid", ImVec2(0.0f, height), ImGuiChildFlags_Borders);
    const ImGuiIO& io = ImGui::GetIO();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    view_width_ = ImGui::GetContentRegionAvail().x;
    view_height_ = ImGui::GetWindowHeight();
    const float spacing = std::round(kGridSpacing * unit);
    const float caption = std::round(kCaptionPx * unit);
    const int columns = std::max(1, model_->options().columns);
    const float px = static_cast<float>(cell_px());
    const std::vector<view::ReviewCell>& cells = model_->cells();
    const int rows = (static_cast<int>(cells.size()) + columns - 1) / columns;
    cell_pitch_ = px + caption + spacing;

    if (to_top_) {
        ImGui::SetScrollY(0.0f);
        to_top_ = false;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float content = rows > 0 ? rows * cell_pitch_ - spacing : 0.0f;
    if (scroll_to_) {
        // The cell into view (ensureWidgetVisible).
        const auto at = std::find_if(cells.begin(), cells.end(),
                                     [&](const view::ReviewCell& c) { return c.key == *scroll_to_; });
        if (at != cells.end()) {
            const float y0 = static_cast<float>((at - cells.begin()) / columns) * cell_pitch_;
            const float y1 = y0 + px + caption;
            const float top = ImGui::GetScrollY();
            const float seen = ImGui::GetWindowHeight();
            if (y0 < top) {
                ImGui::SetScrollY(y0);
            } else if (y1 > top + seen) {
                ImGui::SetScrollY(y1 - seen);
            }
        }
        scroll_to_.reset();
    }
    // One button under every cell: it holds the mouse for both buttons.
    ImGui::InvisibleButton("##cells",
                           ImVec2(std::max(1.0f, view_width_),
                                  std::max(content, ImGui::GetContentRegionAvail().y)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const auto cell_at = [&](ImVec2 at) -> std::optional<size_t> {
        const float x = at.x - origin.x;
        const float y = at.y - origin.y;
        if (x < 0.0f || y < 0.0f) return std::nullopt;
        const int column = static_cast<int>(x / (px + spacing));
        const int row = static_cast<int>(y / cell_pitch_);
        if (column >= columns || x - column * (px + spacing) >= px ||
            y - row * cell_pitch_ >= px + caption) {
            return std::nullopt;
        }
        const size_t index = static_cast<size_t>(row) * columns + column;
        if (index >= cells.size()) return std::nullopt;
        return index;
    };
    const bool hovered = ImGui::IsItemHovered();
    const std::optional<size_t> under = hovered ? cell_at(io.MousePos) : std::nullopt;

    // The mouse: a click is its release on the cell it was pressed on; a
    // double-click's second press puts the centre where it landed.
    if (ImGui::IsItemActivated()) {
        pressed_.reset();
        if (under) {
            const view::ChipKey key = cells[*under].key;
            if (io.MouseClicked[ImGuiMouseButton_Left] &&
                io.MouseClickedCount[ImGuiMouseButton_Left] == 2) {
                model_->double_click(key);
                const ImVec2 corner(origin.x + (*under % columns) * (px + spacing),
                                    origin.y + (*under / columns) * cell_pitch_);
                const auto tile = tiles_.find(key);
                if (tile != tiles_.end() && tile->second.picture) {
                    const raster::RgbImage& image = *tile->second.picture;
                    const float scale = px / static_cast<float>(std::max(image.width, image.height));
                    const float off_x = (px - image.width * scale) / 2.0f;
                    const float off_y = (px - image.height * scale) / 2.0f;
                    const double column = (io.MousePos.x - corner.x - off_x) / scale;
                    const double row = (io.MousePos.y - corner.y - off_y) / scale;
                    if (column >= 0.0 && row >= 0.0 && column < image.width &&
                        row < image.height) {
                        model_->recentre(key, tile->second.x0 + column, tile->second.y0 + row);
                    }
                }
            } else {
                pressed_ = key;
                press_right_ = io.MouseClicked[ImGuiMouseButton_Right];
                press_ctrl_ = io.KeyCtrl;
                press_shift_ = io.KeyShift;
            }
        }
    }
    if (ImGui::IsItemDeactivated() && pressed_) {
        if (under && cells[*under].key == *pressed_) {
            if (press_right_) {
                model_->right_click(*pressed_);
            } else {
                model_->click(*pressed_, press_ctrl_, press_shift_);
            }
        }
        pressed_.reset();
    }

    // The mouse resting on a cell: the chip in hand. A page built under a
    // resting pointer waits for it to move.
    const double now = ImGui::GetTime();
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f) {
        if (parked_ && under) {
            hover_key_ = cells[*under].key;
            hover_since_ = now;
            hover_told_ = false;
        }
        parked_ = false;
    }
    if (!under) {
        hover_key_.reset();
    } else if (!parked_ && hover_key_ != cells[*under].key) {
        hover_key_ = cells[*under].key;
        hover_since_ = now;
        hover_told_ = false;
    }
    if (hover_key_ && !hover_told_ && now - hover_since_ >= kHoverSeconds) {
        hover_told_ = true;
        model_->hover_rest(*hover_key_);
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < cells.size(); ++i) {
        const ImVec2 corner(origin.x + (i % columns) * (px + spacing),
                            origin.y + (i / columns) * cell_pitch_);
        if (!ImGui::IsRectVisible(corner, ImVec2(corner.x + px, corner.y + px + caption))) {
            continue;
        }
        cell(cells[i], corner, px);
        if (under && *under == i && !cells[i].selected && !cells[i].colour &&
            !cells[i].labelled) {
            draw->AddRect(corner, ImVec2(corner.x + px - 1.0f, corner.y + px - 1.0f), kHover);
        }
    }

    // The cell's words: a tooltip - or, for a chip with a description, the
    // words above the description.
    if (under && hover_key_ && !parked_ && now - hover_since_ >= kTipSeconds) {
        const view::ReviewCell& over = cells[*under];
        std::string text = over.tooltip;
        if (text.empty()) {
            const Chip* chip = model_->chip(over.key);
            if (chip != nullptr && !chip->description.empty()) {
                text = over.hover_text + "\n\n" + chip->description;
            }
        }
        if (!text.empty()) ImGui::SetTooltip("%s", text.c_str());
    }

    // A scroll settles, then the reads still queued go on in its order.
    const float scrolled = ImGui::GetScrollY();
    if (scrolled != scroll_y_) {
        scroll_y_ = scrolled;
        scrolled_at_ = now;
    }
    if (scrolled_at_ >= 0.0 && now - scrolled_at_ >= kScrollSeconds) {
        scrolled_at_ = -1.0;
        std::unordered_map<view::ChipKey, size_t> place;
        for (size_t i = 0; i < cells.size(); ++i) place[cells[i].key] = i;
        const float top = scroll_y_;
        const float bottom = top + view_height_;
        const float pitch = cell_pitch_;
        loader_.reprioritise([&place, top, bottom, pitch, columns](raster::SnippetKey key) -> long {
            const auto found = place.find(static_cast<view::ChipKey>(key));
            if (found == place.end()) return 1000000000L;
            const float y0 = static_cast<float>(found->second / columns) * pitch;
            const float y1 = y0 + pitch;
            if (y1 < top) return static_cast<long>(top - y1);
            if (y0 > bottom) return static_cast<long>(y0 - bottom);
            return 0L;
        });
    }
    ImGui::EndChild();
}

void ReviewWindow::cell(const view::ReviewCell& cell, ImVec2 corner, float px) {
    // ChipCell.paintEvent.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float caption = std::round(kCaptionPx * unit);
    const ImVec2 far(corner.x + px, corner.y + px);
    draw->AddRectFilled(corner, ImVec2(far.x, far.y + caption), kCellBack);
    const Chip* chip = model_->chip(cell.key);
    const auto tile = tiles_.find(cell.key);
    float off_x = 0.0f;
    float off_y = 0.0f;
    float scale = 0.0f;
    if (tile != tiles_.end() && tile->second.picture) {
        const raster::RgbImage& image = *tile->second.picture;
        scale = px / static_cast<float>(std::max(image.width, image.height));
        off_x = std::floor((px - image.width * scale) / 2.0f);
        off_y = std::floor((px - image.height * scale) / 2.0f);
        const ImVec2 from(corner.x + off_x, corner.y + off_y);
        draw->AddImage(
            ImTextureRef(static_cast<ImTextureID>(textures_.texture_of(tile->second.picture))),
            from, ImVec2(from.x + image.width * scale, from.y + image.height * scale));
    }
    if (cell.earlier) draw->AddRectFilled(corner, far, kEarlierShade);
    if (mark_ && chip != nullptr && tile != tiles_.end() && scale > 0.0f) {
        if (const auto centre = centre_on(*chip, tile->second)) {
            // A ring round the pixel the label will take, and four arms
            // outside it; a dark line under a light one.
            const float x = corner.x + off_x + static_cast<float>(((*centre)[0] + 0.5) * scale);
            const float y = corner.y + off_y + static_cast<float>(((*centre)[1] + 0.5) * scale);
            const ImU32 light = chip->moved() ? kMovedMark : kMark;
            for (const auto& [colour, width] : {std::pair<ImU32, float>{kMarkUnder, 4.0f},
                                                std::pair<ImU32, float>{light, 2.0f}}) {
                draw->AddCircle(ImVec2(x, y), kMarkRingPx * unit, colour, 0, width * unit);
                for (const auto& [dx, dy] : {std::pair<float, float>{1.0f, 0.0f},
                                             {-1.0f, 0.0f}, {0.0f, 1.0f}, {0.0f, -1.0f}}) {
                    draw->AddLine(ImVec2(x + dx * kMarkGapPx * unit, y + dy * kMarkGapPx * unit),
                                  ImVec2(x + dx * (kMarkGapPx + kMarkPx) * unit,
                                         y + dy * (kMarkGapPx + kMarkPx) * unit),
                                  colour, width * unit);
                }
            }
        }
    }
    std::optional<ImU32> border;
    if (cell.selected) {
        border = kSelected;
    } else if (cell.colour) {
        border = colour_of(*cell.colour);
    } else if (cell.labelled) {
        border = kLabelled;
    }
    if (border) {
        draw->AddRect(ImVec2(corner.x + 1.5f * unit, corner.y + 1.5f * unit),
                      ImVec2(far.x - 1.5f * unit, far.y - 1.5f * unit), *border, 0.0f, 0,
                      3.0f * unit);
    }
    if (cell.labelled && border != kLabelled) {
        // Given a verdict, or picked: the frame is the verdict's, and a
        // line inside it still says labelled already.
        draw->AddRect(ImVec2(corner.x + 5.0f * unit, corner.y + 5.0f * unit),
                      ImVec2(far.x - 5.0f * unit, far.y - 5.0f * unit), kLabelled, 0.0f, 0,
                      2.0f * unit);
    }
    if (cell.cursor) {
        // The keyboard's chip: a dashed line just inside the edge.
        const ImVec2 a(corner.x + 4.0f * unit, corner.y + 4.0f * unit);
        const ImVec2 b(far.x - 4.0f * unit, far.y - 4.0f * unit);
        const float dash = 6.0f * unit;
        const auto dashed = [&](ImVec2 p, ImVec2 q) {
            const float length = std::hypot(q.x - p.x, q.y - p.y);
            for (float t = 0.0f; t < length; t += dash * 2.0f) {
                const float u = std::min(length, t + dash);
                draw->AddLine(ImVec2(p.x + (q.x - p.x) * t / length, p.y + (q.y - p.y) * t / length),
                              ImVec2(p.x + (q.x - p.x) * u / length, p.y + (q.y - p.y) * u / length),
                              kCursor, 2.0f * unit);
            }
        };
        dashed(a, ImVec2(b.x, a.y));
        dashed(ImVec2(b.x, a.y), b);
        dashed(b, ImVec2(a.x, b.y));
        dashed(ImVec2(a.x, b.y), a);
    }
    // The caption: the score on the left, the verdict on the right.
    const float pad = 4.0f * unit;
    const float text_y = far.y + std::floor((caption - ImGui::GetTextLineHeight()) / 2.0f);
    const float room = cell.verdict.empty() ? px - 2.0f * pad : std::floor(px * 0.55f);
    const ImVec2 score_size = ImGui::CalcTextSize(cell.score.c_str());
    draw->PushClipRect(ImVec2(corner.x, far.y), ImVec2(far.x, far.y + caption), true);
    ImGui::PushStyleColor(ImGuiCol_Text, kText);
    ImGui::RenderTextEllipsis(draw, ImVec2(corner.x + pad, text_y),
                              ImVec2(corner.x + pad + std::max(20.0f, room), text_y + score_size.y),
                              corner.x + pad + std::max(20.0f, room), cell.score.c_str(), nullptr,
                              &score_size);
    ImGui::PopStyleColor();
    if (!cell.verdict.empty()) {
        const ImVec2 size = ImGui::CalcTextSize(cell.verdict.c_str());
        const float width = std::max(20.0f, px - room - 2.0f * pad);
        const float x = std::max(far.x - pad - size.x, far.x - pad - width);
        ImGui::PushStyleColor(ImGuiCol_Text, cell.colour ? colour_of(*cell.colour) : kText);
        ImGui::RenderTextEllipsis(draw, ImVec2(x, text_y), ImVec2(far.x - pad, text_y + size.y),
                                  far.x - pad, cell.verdict.c_str(), nullptr, &size);
        ImGui::PopStyleColor();
    }
    draw->PopClipRect();
}

void ReviewWindow::bottom_row() {
    const float em = ImGui::GetFontSize();
    const std::string import_text =
        model_->import_text().empty() ? std::string("Import to project") : model_->import_text();
    const float import_width = ImGui::CalcTextSize(import_text.c_str()).x + em * 2.0f;
    const float pages_width = ImGui::CalcTextSize("< Previous").x +
                              ImGui::CalcTextSize("Next >").x +
                              ImGui::CalcTextSize(model_->page_text().c_str()).x + em * 3.5f;
    const float status_width =
        std::max(em * 10.0f, ImGui::GetContentRegionAvail().x - import_width - pages_width - em);
    const float y = ImGui::GetCursorPosY();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + status_width);
    ImGui::TextUnformatted(model_->status_text().c_str());
    ImGui::PopTextWrapPos();
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorStartPos().x + status_width + em, y));
    ImGui::BeginDisabled(!model_->can_go_back());
    if (ImGui::Button("< Previous")) model_->step_page(-1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(model_->page_text().c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!model_->can_go_on());
    if (ImGui::Button("Next >")) model_->step_page(1);
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, em);
    // Where every page's work ends: the one action that matters.
    ImGui::BeginDisabled(!model_->can_import());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(ImGui::GetStyle().FramePadding.x * 2.0f,
                               ImGui::GetStyle().FramePadding.y * 1.6f));
    if (ImGui::Button((import_text + "###import").c_str())) start_import();
    ImGui::PopStyleVar();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kImportTip);
}

void ReviewWindow::question() {
    if (questions_.empty()) return;
    const Question& showing = questions_.front();
    const std::string id = showing.title + kQuestionId;
    if (question_open_) {
        ImGui::OpenPopup(id.c_str());
        question_open_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetWindowViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings)) {
        // Closed some other way: nothing goes ahead.
        if (!ImGui::IsPopupOpen(id.c_str())) {
            questions_.erase(questions_.begin());
            question_open_ = !questions_.empty();
        }
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
    ImGui::TextUnformatted(showing.text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const ImVec2 button(ImGui::GetFontSize() * 5.5f, 0.0f);
    int choice = 0;     // 1 yes / OK, 2 no
    if (showing.yes_no) {
        if (ImGui::Button("Yes", button)) choice = 1;
        if (showing.yes_default) ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (ImGui::Button("No", button) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            choice = 2;
        }
        if (!showing.yes_default) ImGui::SetItemDefaultFocus();
    } else {
        if (ImGui::Button("OK", button) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            choice = 1;
        }
        ImGui::SetItemDefaultFocus();
    }
    if (choice == 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        choice = !showing.yes_no || showing.yes_default ? 1 : 2;
    }
    if (script_answer_ != 0) {
        choice = script_answer_;
        script_answer_ = 0;
    }
    if (choice != 0) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (choice == 0) return;
    Question answered = std::move(questions_.front());
    questions_.erase(questions_.begin());
    question_open_ = !questions_.empty();
    if (choice == 1 && answered.on_yes) answered.on_yes();
    if (choice == 2 && answered.on_no) answered.on_no();
}

void ReviewWindow::add_class_box() {
    // _ask_class_name: QInputDialog "Add class".
    if (!add_class_open_) return;
    if (!ImGui::IsPopupOpen(kAddClassId)) ImGui::OpenPopup(kAddClassId);
    ImGui::SetNextWindowPos(ImGui::GetWindowViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kAddClassId, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings)) {
        add_class_open_ = false;
        return;
    }
    ImGui::TextUnformatted("Class name for these chips:");
    char buffer[256] = {};
    const size_t length = std::min(add_class_text_.size(), sizeof buffer - 1);
    std::copy_n(add_class_text_.data(), length, buffer);
    if (add_class_focus_) {
        ImGui::SetKeyboardFocusHere();
        add_class_focus_ = false;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
    const bool entered = ImGui::InputText("##class-name", buffer, sizeof buffer,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    add_class_text_ = buffer;
    const ImVec2 button(ImGui::GetFontSize() * 5.5f, 0.0f);
    bool ok = ImGui::Button("OK", button) || entered;
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel", button) ||
                        ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (script_answer_ != 0) {
        ok = script_answer_ == 1;
        script_answer_ = 0;
        if (!ok) add_class_text_.clear();
    }
    if (ok || cancel) {
        ImGui::CloseCurrentPopup();
        add_class_open_ = false;
    }
    ImGui::EndPopup();
    if (ok && !cancel) model_->add_class(add_class_text_);
}

void ReviewWindow::keys() {
    // keyPressEvent: the grid's keys while nothing else has the keyboard.
    if (!focused_ || ImGui::GetTopMostPopupModal() != nullptr) return;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    struct Name {
        ImGuiKey key;
        view::SnippetKey snippet;
    };
    static constexpr Name kNames[] = {
        {ImGuiKey_Space, view::SnippetKey::Space},
        {ImGuiKey_Escape, view::SnippetKey::Escape},
        {ImGuiKey_Enter, view::SnippetKey::Enter},
        {ImGuiKey_KeypadEnter, view::SnippetKey::Enter},
        {ImGuiKey_Backspace, view::SnippetKey::Backspace},
        {ImGuiKey_Delete, view::SnippetKey::Delete},
        {ImGuiKey_LeftArrow, view::SnippetKey::Left},
        {ImGuiKey_RightArrow, view::SnippetKey::Right},
        {ImGuiKey_UpArrow, view::SnippetKey::Up},
        {ImGuiKey_DownArrow, view::SnippetKey::Down},
        {ImGuiKey_Home, view::SnippetKey::Home},
        {ImGuiKey_End, view::SnippetKey::End},
        {ImGuiKey_PageUp, view::SnippetKey::PageUp},
        {ImGuiKey_PageDown, view::SnippetKey::PageDown},
    };
    const auto press = [&](view::SnippetKey key, char character, ImGuiKey imgui) {
        if (!ImGui::IsKeyPressed(imgui, true)) return;
        view::KeyPress pressed;
        pressed.key = key;
        pressed.character = character;
        pressed.ctrl = io.KeyCtrl;
        pressed.shift = io.KeyShift;
        pressed.alt = io.KeyAlt;
        pressed.repeat = !ImGui::IsKeyPressed(imgui, false);
        switch (model_->key_pressed(pressed)) {
            case view::ReviewKey::OpenFile:
                open_dialog();
                break;
            case view::ReviewKey::Save:
                if (on_save) on_save();
                break;
            case view::ReviewKey::ProjectUndo:
                if (on_undo) on_undo();
                break;
            case view::ReviewKey::ProjectRedo:
                if (on_redo) on_redo();
                break;
            case view::ReviewKey::Import:
                start_import();
                break;
            default:
                break;
        }
    };
    for (const Name& name : kNames) press(name.snippet, 0, name.key);
    for (int i = 0; i < 26; ++i) {
        press(view::SnippetKey::Character, static_cast<char>('A' + i),
              static_cast<ImGuiKey>(ImGuiKey_A + i));
    }
    for (int i = 0; i < 10; ++i) {
        press(view::SnippetKey::Character, static_cast<char>('0' + i),
              static_cast<ImGuiKey>(ImGuiKey_0 + i));
        press(view::SnippetKey::Character, static_cast<char>('0' + i),
              static_cast<ImGuiKey>(ImGuiKey_Keypad0 + i));
    }
}

// -- a script, for pictures ------------------------------------------------------------------------

bool ReviewWindow::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string verb = command.substr(0, colon);
    const std::string rest =
        colon == std::string::npos ? std::string() : command.substr(colon + 1);
    const std::optional<double> number = number_in(rest);
    const auto on = [&] { return rest == "on"; };
    if (verb == "open") {
        open();
        return true;
    }
    if (verb == "close") {
        ask_close();
        return true;
    }
    if (verb == "answer") {
        if (questions_.empty() && !add_class_open_) return false;
        script_answer_ = rest == "yes" || rest == "ok" ? 1 : rest == "no" || rest == "cancel" ? 2 : 0;
        return script_answer_ != 0;
    }
    if (verb == "file") {
        open();
        open_file(rest, true);
        return true;
    }
    if (!open_) return false;
    // "<key>[,ctrl|,shift]": a chip, by its key in the file.
    const auto key_and_flag = [&](std::string* flag) -> std::optional<view::ChipKey> {
        const size_t comma = rest.find(',');
        if (flag != nullptr) *flag = comma == std::string::npos ? "" : rest.substr(comma + 1);
        const auto key = number_in(rest.substr(0, comma));
        if (!key) return std::nullopt;
        return static_cast<view::ChipKey>(*key);
    };
    std::string flag;
    if (verb == "page") {
        if (rest == "next") return model_->step_page(1), true;
        if (rest == "prev") return model_->step_page(-1), true;
        return false;
    }
    if (verb == "click") {
        const auto key = key_and_flag(&flag);
        if (!key) return false;
        model_->click(*key, flag == "ctrl", flag == "shift");
        return true;
    }
    if (verb == "right") {
        const auto key = key_and_flag(nullptr);
        if (!key) return false;
        model_->right_click(*key);
        return true;
    }
    if (verb == "double") {
        const auto key = key_and_flag(&flag);
        if (!key) return false;
        model_->double_click(*key);
        const size_t comma = flag.find(',');
        const auto x = number_in(flag.substr(0, comma));
        const auto y = comma == std::string::npos ? std::nullopt : number_in(flag.substr(comma + 1));
        if (x && y) model_->recentre(*key, *x, *y);
        return true;
    }
    if (verb == "hover") {
        const auto key = key_and_flag(nullptr);
        if (!key) return false;
        model_->hover_rest(*key);
        return true;
    }
    if (verb == "select") {
        model_->select_none();
        size_t from = 0;
        while (from <= rest.size()) {
            const size_t comma = std::min(rest.find(',', from), rest.size());
            if (const auto key = number_in(rest.substr(from, comma - from))) {
                model_->click(static_cast<view::ChipKey>(*key), true, false);
            }
            from = comma + 1;
        }
        return true;
    }
    if (verb == "key") {
        view::KeyPress pressed;
        std::string name = rest;
        for (;;) {
            if (name.rfind("ctrl+", 0) == 0) {
                pressed.ctrl = true;
                name = name.substr(5);
            } else if (name.rfind("shift+", 0) == 0) {
                pressed.shift = true;
                name = name.substr(6);
            } else {
                break;
            }
        }
        static const std::pair<const char*, view::SnippetKey> kNamed[] = {
            {"Enter", view::SnippetKey::Enter},       {"Escape", view::SnippetKey::Escape},
            {"Delete", view::SnippetKey::Delete},     {"Backspace", view::SnippetKey::Backspace},
            {"Left", view::SnippetKey::Left},         {"Right", view::SnippetKey::Right},
            {"Up", view::SnippetKey::Up},             {"Down", view::SnippetKey::Down},
            {"Home", view::SnippetKey::Home},         {"End", view::SnippetKey::End},
            {"PageUp", view::SnippetKey::PageUp},     {"PageDown", view::SnippetKey::PageDown},
            {"Space", view::SnippetKey::Space},
        };
        bool known = false;
        for (const auto& [text, key] : kNamed) {
            if (name == text) {
                pressed.key = key;
                known = true;
            }
        }
        if (!known && name.size() == 1 && std::isalnum(static_cast<unsigned char>(name[0]))) {
            pressed.key = view::SnippetKey::Character;
            pressed.character =
                static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            known = true;
        }
        if (!known) return false;
        switch (model_->key_pressed(pressed)) {
            case view::ReviewKey::Import:
                start_import();
                break;
            case view::ReviewKey::ProjectUndo:
                if (on_undo) on_undo();
                break;
            case view::ReviewKey::ProjectRedo:
                if (on_redo) on_redo();
                break;
            default:
                break;
        }
        return true;
    }
    if (verb == "active" && number) {
        if (*number < 0) {
            model_->set_active(kIgnore);
        } else {
            model_->pick_label(static_cast<int>(*number));
        }
        return true;
    }
    if (verb == "predicted" && number) return model_->choose_predicted(static_cast<int>(*number)), true;
    if (verb == "show" && number) return model_->choose_show(static_cast<int>(*number)), true;
    if (verb == "score" && number) return model_->set_score_floor(*number), true;
    if (verb == "chip" && number) return model_->set_chip_px(static_cast<int>(*number)), true;
    if (verb == "columns" && number) return model_->set_columns(static_cast<int>(*number)), true;
    if (verb == "per_page" && number) return model_->set_per_page(static_cast<int>(*number)), true;
    if (verb == "labelled_px" && number) {
        model_->set_labelled_px(static_cast<int>(*number));
        return true;
    }
    if (verb == "reviewed") return model_->set_show_reviewed(on()), true;
    if (verb == "labelled") return model_->set_show_labelled(on()), true;
    if (verb == "mark") return mark_ = on(), true;
    if (verb == "labels") return labels_panel_ = on(), true;
    if (verb == "settings") return more_ = on(), true;
    if (verb == "learn") return learn_ = on(), true;
    if (verb == "train") {
        learning_.poll();
        train();
        return true;
    }
    if (verb == "suggest") return suggest(), true;
    if (verb == "save_snippets") return save_snippets(), true;
    if (verb == "clear_snippets") return clear_snippets(), true;
    if (verb == "results") {
        // "results", or "results:close".
        if (rest == "close") {
            if (results_) results_->close();
        } else {
            show_results();
        }
        return true;
    }
    if (verb == "stop") return stop_work(), true;
    if (verb == "accept") return model_->accept_suggestions(), true;
    if (verb == "accept_page") return model_->accept_page(), true;
    if (verb == "order" && number) return model_->choose_order(static_cast<int>(*number)), true;
    if (verb == "suggested" && number) {
        model_->choose_suggested(static_cast<int>(*number));
        return true;
    }
    if (verb == "accept_floor" && number) return model_->set_accept_floor(*number), true;
    if (verb == "filter") {
        model_->set_panel_filter(rest);
        return true;
    }
    if (verb == "panel" && number) return model_->panel_click(static_cast<int>(*number)), true;
    if (verb == "addclass") {
        model_->add_class(rest);
        return true;
    }
    if (verb == "auto") {
        model_->auto_centre([this](const Chip& chip) { return find_centre_of(chip); });
        return true;
    }
    if (verb == "ignore_rest") return model_->ignore_rest_of_page(), true;
    if (verb == "import") {
        start_import();
        return true;
    }
    return false;
}

}  // namespace geolabeller::app
