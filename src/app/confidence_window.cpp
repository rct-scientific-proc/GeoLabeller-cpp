#include "app/confidence_window.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

#include <imgui_internal.h>     // RenderTextEllipsis

#include "core/chip_source.h"
#include "render/picture.h"

namespace geolabeller::app {

namespace {

constexpr const char* kAcceptKey = "confidence_review/accept";
constexpr const char* kQuestionTitle = "Suggested Confidence Ratings###unaccepted";

constexpr const char* kTrainTip =
    "Learn, per class, from the ratings people gave, and suggest a rating for "
    "every label without one. Corrections made here are learned from too.";
constexpr const char* kOrderTip =
    "Within each rating. The least sure are where a correction teaches the "
    "model most.";
constexpr const char* kAcceptPickedTip =
    "Write the ratings of the picked snippets to the project.";
constexpr const char* kAcceptSureTip =
    "Every suggestion the Class and Show boxes let through that the model is at "
    "least this sure of, on every page - and every correction of yours among "
    "them.";
constexpr const char* kReportTip =
    "From the labels held out of training: how often the model gave the rating "
    "the person had, and how often within one of it.";
constexpr const char* kHint =
    "Pick snippets and press 1-5 to rate them yourself; 0 takes that back.";
constexpr const char* kOrders[] = {"Least sure first", "Surest first"};

constexpr ImU32 kBlank = IM_COL32(90, 90, 90, 255);     // a snippet not read
constexpr ImU32 kPickFill = IM_COL32(66, 150, 250, 70);
constexpr ImU32 kPickEdge = IM_COL32(66, 150, 250, 255);
constexpr ImU32 kBandFill = IM_COL32(66, 150, 250, 40);
constexpr float kMinDragPx = 4.0f;

std::optional<double> number_in(const std::string& text) {
    try {
        size_t used = 0;
        const double value = std::stod(text, &used);
        if (used == text.size()) return value;
    } catch (...) {
    }
    return std::nullopt;
}

std::string plural(int n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// A box choosing one of ``texts``; the index chosen, or -1.
int choice_box(const char* id, const std::vector<std::string>& texts, int current,
               const char* tip = nullptr) {
    float widest = 0.0f;
    for (const std::string& text : texts) {
        widest = std::max(widest, ImGui::CalcTextSize(text.c_str()).x);
    }
    ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 4.0f, widest) +
                            ImGui::GetFrameHeight() +
                            ImGui::GetStyle().FramePadding.x * 2.0f);
    const char* preview =
        current >= 0 && current < static_cast<int>(texts.size())
            ? texts[static_cast<size_t>(current)].c_str()
            : "";
    int chosen = -1;
    ImGui::BeginDisabled(texts.empty());
    if (ImGui::BeginCombo(id, preview)) {
        for (size_t i = 0; i < texts.size(); ++i) {
            const bool on = static_cast<int>(i) == current;
            if (ImGui::Selectable(texts[i].c_str(), on)) chosen = static_cast<int>(i);
            if (on) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    if (tip != nullptr) ImGui::SetItemTooltip("%s", tip);
    return chosen;
}

std::vector<std::string> texts_of(const std::vector<view::ConfidenceSuggest::Choice>& choices) {
    std::vector<std::string> out;
    out.reserve(choices.size());
    for (const auto& choice : choices) out.push_back(choice.text);
    return out;
}

float button_width(const char* text) {
    return ImGui::CalcTextSize(text, nullptr, true).x +
           ImGui::GetStyle().FramePadding.x * 2.0f;
}

}  // namespace

ConfidenceWindow::ConfidenceWindow(view::Session& session, Settings& settings,
                                   Learning& learning, bool for_picture,
                                   std::function<void()> wake)
    : session_(session),
      settings_(settings),
      learning_(learning),
      for_picture_(for_picture),
      loader_(4, {}, {}, std::move(wake)),
      textures_(render::upload_rgb_texture, render::release_texture) {
    restore_settings();
}

ConfidenceWindow::~ConfidenceWindow() {
    // The training reads through the store and trains the trainer's
    // learners: it goes first.
    task_.reset();
    loader_.shutdown();
}

// -- settings ------------------------------------------------------------------------------

void ConfidenceWindow::restore_settings() {
    if (for_picture_) return;       // a picture's settings are nobody's
    model_.set_accept_threshold(
        settings_.number(kAcceptKey, view::ConfidenceSuggest::kDefaultAccept));
    threshold_edit_ = model_.accept_threshold();
}

void ConfidenceWindow::save_settings() {
    if (for_picture_) return;
    settings_.set_number(kAcceptKey, model_.accept_threshold());
}

// -- shown, closed -------------------------------------------------------------------------

void ConfidenceWindow::open() {
    if (!open_) {
        open_ = true;
        // The project as it is now.
        seen_serial_ = session_.edit_serial();
        seen_epoch_ = session_.project_epoch();
        learning_.probe();
    }
    raise_ = true;
}

void ConfidenceWindow::close_now() {
    if (!open_) return;
    save_settings();
    // A training still running is stopped and waited for: its learners are
    // the window's, and go with it.
    if (task_) {
        task_->stop();
        task_.reset();
    }
    trainer_.reset();
    store_.reset();
    prepared_.reset();
    const double threshold = model_.accept_threshold();
    model_ = view::ConfidenceSuggest();
    model_.set_accept_threshold(threshold);
    threshold_edit_ = threshold;
    report_.clear();
    loader_.cancel_all();
    tiles_.clear();
    page_.clear();
    cell_rects_.clear();
    anchor_.reset();
    band_from_.reset();
    pressed_.reset();
    question_.reset();
    question_open_ = false;
    working_title_.clear();
    stopping_ = false;
    open_ = false;
    focused_ = false;
}

void ConfidenceWindow::ask_close() {
    if (pending() == 0) {
        close_now();
        return;
    }
    question_ = Question{true, {}};
    question_open_ = true;
}

void ConfidenceWindow::settle(std::function<void()> then) {
    if (!open_ || pending() == 0) {
        if (then) then();
        return;
    }
    question_ = Question{false, std::move(then)};
    question_open_ = true;
    raise_ = true;
}

void ConfidenceWindow::closing() {
    // Asked about already (settle): nothing more is asked.
    close_now();
    loader_.shutdown();
}

bool ConfidenceWindow::loading() const {
    return (open_ && !loader_.idle()) || task_ != nullptr;
}

void ConfidenceWindow::follow() {
    if (session_.project_epoch() != seen_epoch_) {
        // Another project: the suggestions were for the old one's labels
        // (MainWindow._close_confidence_suggest, unasked - settle asked).
        close_now();
        return;
    }
    if (session_.edit_serial() != seen_serial_) {
        // A suggested rating stands only while its label is as it was.
        seen_serial_ = session_.edit_serial();
        model_.sync(session_.project());
    }
}

// -- training --------------------------------------------------------------------------------

void ConfidenceWindow::train() {
    // Gather what there is to learn from - here, on this thread - and
    // train off it.
    if (task_ || learning_.net() == nullptr) return;
    const Project& project = session_.project();
    model_.sync(project);
    std::shared_ptr<ConfidencePrepared> prepared;
    try {
        prepared = std::make_shared<ConfidencePrepared>(
            prepare_confidence(project, model_.corrections()));
    } catch (const LearnRefused& refused) {
        model_.set_note(refused.what());
        return;
    }
    if (!store_) store_ = std::make_unique<raster::ChipStore>();
    // The snippets drawn as the map draws them, from a copy: the reads run
    // off this thread while the project may change.
    std::map<std::string, DisplaySettings> display;
    for (const auto& image : project.images()) {
        display.emplace(image->path, display_for(image->path));
    }
    store_->set_display_lookup([display = std::move(display)](const std::string& path) {
        const auto at = display.find(path);
        return at == display.end() ? DisplaySettings{} : at->second;
    });
    if (!trainer_) {
        trainer_ = std::make_unique<learn::ConfidenceTrainer>(*store_, *learning_.net());
    }
    prepared_ = prepared;
    model_.set_note("");
    working_title_ =
        "Training on " + plural(prepared->n_examples(), "rated label") + "...";
    stopping_ = false;
    learn::ConfidenceTrainer* trainer = trainer_.get();
    task_ = std::make_unique<learn::LearnTask<learn::ConfidenceOutcome>>(
        [trainer, prepared](const LearnProgress& progress, const LearnStop& stop) {
            return trainer->run(*prepared, progress, stop);
        });
}

void ConfidenceWindow::stop_work() {
    if (!task_) return;
    task_->stop();
    stopping_ = true;
}

void ConfidenceWindow::poll_work() {
    if (!task_ || !task_->finished()) return;
    const std::unique_ptr<learn::LearnTask<learn::ConfidenceOutcome>> task =
        std::move(task_);
    task->wait();
    if (task->result()) {
        // Its suggestions replace the last ones; the corrections stay.
        const learn::ConfidenceOutcome& outcome = *task->result();
        model_.take_outcome(prepared_->views(), outcome.suggestions, session_.project(),
                            outcome.summary());
        report_ = learn::confidence_report_rows(outcome);
        anchor_.reset();
    } else {
        model_.set_note(task->failure());
    }
    prepared_.reset();
    stopping_ = false;
}

// -- the page's pictures ------------------------------------------------------------------------

DisplaySettings ConfidenceWindow::display_for(const std::string& image_path) const {
    const Project& project = session_.project();
    const ImageEntry* image = project.image(image_path);
    return resolve(project.display_settings, image != nullptr ? image->group : std::string());
}

void ConfidenceWindow::sync_tiles() {
    // The page's snippets, read at the training's size and shown smaller;
    // one whose picture would look the same keeps the one it has.
    std::vector<LabelId> page = model_.page_ids();
    std::unordered_map<LabelId, Tile> held = std::move(tiles_);
    tiles_.clear();
    std::vector<raster::SnippetLoader::Item> wanted;
    for (const LabelId id : page) {
        const ConfidenceView* view = model_.view_of(id);
        if (view == nullptr) continue;
        TileKey key{view->image_path, std::llround(view->pixel_x),
                    std::llround(view->pixel_y), display_for(view->image_path)};
        const auto found = held.find(id);
        if (found != held.end()) {
            if (found->second.key == key) {
                tiles_.emplace(id, std::move(found->second));
                held.erase(found);
                continue;
            }
            loader_.cancel(static_cast<raster::SnippetKey>(id));
            held.erase(found);
        }
        wanted.push_back({static_cast<raster::SnippetKey>(id), view->image_path,
                          view->pixel_x, view->pixel_y, std::get<3>(key)});
        Tile tile;
        tile.key = std::move(key);
        tiles_.emplace(id, std::move(tile));
    }
    for (const auto& [id, tile] : held) loader_.cancel(static_cast<raster::SnippetKey>(id));
    if (!wanted.empty()) loader_.request_many(wanted, kConfidenceChipPx);
    page_ = std::move(page);
}

void ConfidenceWindow::take_pictures() {
    for (raster::SnippetDelivery& delivery : loader_.take_ready()) {
        const auto found = tiles_.find(static_cast<LabelId>(delivery.key));
        if (found == tiles_.end()) continue;    // off the page while read
        found->second.failed = !delivery.picture;
        found->second.picture = std::move(delivery.picture);
    }
}

// -- accepting -------------------------------------------------------------------------------------

void ConfidenceWindow::request(const std::vector<LabelId>& ids) {
    // The main window writes them, as one undo step, onto labels still
    // unrated; done with here either way.
    const view::ConfidenceSuggest::Request asked = model_.request(ids, session_.project());
    if (asked.ratings.empty()) return;
    std::vector<std::pair<LabelId, int>> ratings(asked.ratings.begin(), asked.ratings.end());
    const int written = session_.accept_suggested_confidence(ratings, asked.corrected);
    std::vector<LabelId> done;
    done.reserve(ratings.size());
    for (const auto& [id, rating] : ratings) done.push_back(id);
    model_.accepted(done, written);
    // Its own edit, followed already.
    seen_serial_ = session_.edit_serial();
    anchor_.reset();
}

// -- the frame -----------------------------------------------------------------------------------------

void ConfidenceWindow::frame() {
    if (!open_) return;
    follow();
    if (!open_) return;
    poll_work();
    sync_tiles();
    take_pictures();

    const float em = ImGui::GetFontSize();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const ImGuiViewport* main = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(1180.0f * unit, main->Size.x * 0.95f),
                                    std::min(860.0f * unit, main->Size.y * 0.95f)),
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
    const bool shown = ImGui::Begin(
        kTitle, &keep,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    focused_ = shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (shown) {
        train_row();
        view_row();
        // The grid takes what the rows below leave.
        const ImGuiStyle& style = ImGui::GetStyle();
        const float table_height = std::round(150.0f * unit);
        const float below = ImGui::GetFrameHeightWithSpacing() +
                            ImGui::GetTextLineHeightWithSpacing() * 2.0f + table_height +
                            style.ItemSpacing.y * 2.0f;
        grid(std::max(em * 8.0f, ImGui::GetContentRegionAvail().y - below));
        accept_row();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(model_.counts_text().c_str());
        ImGui::PopTextWrapPos();
        report_table();
        question();
        keys();
    }
    ImGui::End();
    textures_.end_frame();
    if (!keep) ask_close();
    (void)em;
}

void ConfidenceWindow::train_row() {
    const bool working = task_ != nullptr;
    ImGui::BeginDisabled(working || learning_.net() == nullptr);
    if (ImGui::Button(model_.trained() ? "Train again###train" : "Train###train")) train();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kTrainTip);
    if (working) {
        ImGui::SameLine();
        if (ImGui::Button("Stop")) stop_work();
    }
    ImGui::SameLine();
    std::string status;
    learn::TaskProgress progress;
    if (working) {
        progress = task_->progress();
        status = stopping_ ? std::string("Stopping...")
                 : progress.text.empty() ? working_title_
                                         : progress.text;
    } else {
        status = !model_.note().empty() ? model_.note() : learning_.text();
    }
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(status.c_str());
    ImGui::PopTextWrapPos();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    float fraction = 0.0f;
    if (working) {
        fraction = progress.total > 0
                       ? static_cast<float>(std::min(progress.done, progress.total)) /
                             static_cast<float>(progress.total)
                       : -1.0f * static_cast<float>(ImGui::GetTime());
    }
    ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, std::round(8.0f * unit)), "");
}

void ConfidenceWindow::view_row() {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Class:");
    ImGui::SameLine();
    const int chosen_class = choice_box("##class", texts_of(model_.class_choices()),
                                        model_.class_index());
    if (chosen_class >= 0) {
        model_.set_class(chosen_class);
        anchor_.reset();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("Show:");
    ImGui::SameLine();
    const int chosen_show = choice_box("##show", texts_of(model_.show_choices()),
                                       model_.show_index());
    if (chosen_show >= 0) {
        model_.set_show(chosen_show);
        anchor_.reset();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("Order:");
    ImGui::SameLine();
    const int order = model_.order() == view::ConfidenceSuggest::Order::Surest ? 1 : 0;
    const int chosen_order =
        choice_box("##order", {kOrders[0], kOrders[1]}, order, kOrderTip);
    if (chosen_order >= 0) {
        model_.set_order(chosen_order == 1 ? view::ConfidenceSuggest::Order::Surest
                                           : view::ConfidenceSuggest::Order::LeastSure);
        anchor_.reset();
    }

    // The pages, on the right.
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string page_text = model_.page_text();
    const float arrow = ImGui::GetFrameHeight() * 1.4f;
    const float tail = arrow * 2.0f + ImGui::CalcTextSize(page_text.c_str()).x +
                       style.ItemSpacing.x * 2.0f;
    ImGui::SameLine();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - tail;
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    ImGui::BeginDisabled(model_.page() <= 0);
    if (ImGui::Button("<", ImVec2(arrow, 0.0f))) {
        model_.turn_to(model_.page() - 1);
        anchor_.reset();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(page_text.c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(model_.page() >= model_.page_count() - 1);
    if (ImGui::Button(">", ImVec2(arrow, 0.0f))) {
        model_.turn_to(model_.page() + 1);
        anchor_.reset();
    }
    ImGui::EndDisabled();
}

// -- the grid ------------------------------------------------------------------------------------------

void ConfidenceWindow::grid(float height) {
    ImGui::BeginChild("##grid", ImVec2(0.0f, height), ImGuiChildFlags_Borders);
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    // The Python grid's cells: the snippet, 20 px about it, 40 below for
    // the caption; 4 px between.
    const ImVec2 size(std::round((kIconPx + 20) * unit), std::round((kIconPx + 40) * unit));
    const float gap = std::round(4.0f * unit);
    const float width = ImGui::GetContentRegionAvail().x;
    const int columns = std::max(1, static_cast<int>((width + gap) / (size.x + gap)));
    const int rows = (static_cast<int>(page_.size()) + columns - 1) / columns;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    cell_rects_.clear();
    for (size_t i = 0; i < page_.size(); ++i) {
        const int row = static_cast<int>(i) / columns;
        const int column = static_cast<int>(i) % columns;
        const ImVec2 corner(origin.x + column * (size.x + gap), origin.y + row * (size.y + gap));
        cell_rects_[page_[i]] = {corner, ImVec2(corner.x + size.x, corner.y + size.y)};
    }
    const float content = rows > 0 ? rows * (size.y + gap) - gap : 0.0f;
    // One button under every cell: it holds the mouse, so a press and a
    // drag are the grid's, and the window is not moved.
    ImGui::InvisibleButton("##cells",
                           ImVec2(std::max(1.0f, width),
                                  std::max(content, ImGui::GetContentRegionAvail().y)));
    const ImGuiIO& io = ImGui::GetIO();
    const auto cell_at = [&](ImVec2 at) -> std::optional<LabelId> {
        for (const auto& [id, rect] : cell_rects_) {
            if (at.x >= rect.first.x && at.x < rect.second.x && at.y >= rect.first.y &&
                at.y < rect.second.y) {
                return id;
            }
        }
        return std::nullopt;
    };
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated()) {
        band_from_ = io.MousePos;
        band_ctrl_ = io.KeyCtrl;
        band_base_ = io.KeyCtrl ? model_.picked() : std::set<LabelId>{};
        pressed_ = cell_at(io.MousePos);
    }
    bool banding = false;
    if (ImGui::IsItemActive() && band_from_) {
        const ImVec2 from = *band_from_;
        const ImVec2 to = io.MousePos;
        banding = std::hypot(to.x - from.x, to.y - from.y) >= kMinDragPx * unit;
        if (banding) {
            // A box dragged: every cell it touches picked (added to the
            // picks with Ctrl).
            const ImVec2 low(std::min(from.x, to.x), std::min(from.y, to.y));
            const ImVec2 high(std::max(from.x, to.x), std::max(from.y, to.y));
            std::set<LabelId> picks = band_base_;
            for (const auto& [id, rect] : cell_rects_) {
                if (rect.first.x < high.x && rect.second.x > low.x && rect.first.y < high.y &&
                    rect.second.y > low.y) {
                    picks.insert(id);
                }
            }
            if (picks != model_.picked()) model_.set_picked(picks);
            ImGui::GetWindowDrawList()->AddRectFilled(low, high, kBandFill);
            ImGui::GetWindowDrawList()->AddRect(low, high, kPickEdge);
        }
    }
    if (ImGui::IsItemDeactivated() && band_from_) {
        const ImVec2 from = *band_from_;
        const bool dragged = std::hypot(io.MousePos.x - from.x, io.MousePos.y - from.y) >=
                             kMinDragPx * unit;
        if (!dragged) {
            if (pressed_) {
                click(*pressed_, io.KeyCtrl, io.KeyShift);
            } else if (!io.KeyCtrl) {
                model_.set_picked({});      // a click on nothing: no picks
            }
        }
        band_from_.reset();
        pressed_.reset();
    }

    for (const LabelId id : page_) {
        const auto& rect = cell_rects_.at(id);
        if (!ImGui::IsRectVisible(rect.first, rect.second)) continue;
        cell(id, rect.first, size);
    }
    if (hovered && !banding) {
        if (const std::optional<LabelId> under = cell_at(io.MousePos)) {
            const std::string tip = model_.tooltip(*under);
            if (!tip.empty() && ImGui::BeginItemTooltip()) {
                ImGui::TextUnformatted(tip.c_str());
                ImGui::EndTooltip();
            }
        }
    }
    ImGui::EndChild();
}

void ConfidenceWindow::cell(LabelId id, ImVec2 corner, ImVec2 size) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const ImVec2 far(corner.x + size.x, corner.y + size.y);
    // The tint of the rating it shows, behind it.
    if (const std::optional<int> rating = model_.rating_of(id)) {
        const auto tint = view::ConfidenceSuggest::tint_of(*rating);
        draw->AddRectFilled(corner, far, IM_COL32(tint[0], tint[1], tint[2], tint[3]),
                            3.0f * unit);
    }
    const float icon = std::round(kIconPx * unit);
    const ImVec2 at(std::floor(corner.x + (size.x - icon) / 2.0f), corner.y + std::round(6.0f * unit));
    const auto found = tiles_.find(id);
    const raster::Picture* picture =
        found != tiles_.end() && found->second.picture ? &found->second.picture : nullptr;
    if (picture == nullptr) {
        draw->AddRectFilled(at, ImVec2(at.x + icon, at.y + icon), kBlank);
    } else {
        const raster::RgbImage& image = **picture;
        const float scale = icon / static_cast<float>(std::max(image.width, image.height));
        const ImVec2 shown(image.width * scale, image.height * scale);
        const ImVec2 from(std::floor(at.x + (icon - shown.x) / 2.0f),
                          std::floor(at.y + (icon - shown.y) / 2.0f));
        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(textures_.texture_of(*picture))),
                       from, ImVec2(from.x + shown.x, from.y + shown.y));
    }
    const std::string caption = model_.caption(id);
    if (!caption.empty()) {
        const ImVec2 text = ImGui::CalcTextSize(caption.c_str());
        const float y = at.y + icon + std::round(4.0f * unit);
        if (text.x <= size.x) {
            draw->AddText(ImVec2(std::floor(corner.x + (size.x - text.x) / 2.0f), y),
                          ImGui::GetColorU32(ImGuiCol_Text), caption.c_str());
        } else {
            ImGui::RenderTextEllipsis(draw, ImVec2(corner.x + 2.0f, y),
                                      ImVec2(far.x - 2.0f, y + text.y), far.x - 2.0f,
                                      caption.c_str(), nullptr, &text);
        }
    }
    if (model_.picked().count(id) != 0) {
        draw->AddRectFilled(corner, far, kPickFill, 3.0f * unit);
        draw->AddRect(corner, far, kPickEdge, 3.0f * unit, 0, 2.0f * unit);
    }
}

void ConfidenceWindow::click(LabelId id, bool ctrl, bool shift) {
    // As a list of icons picks: a click the one, Ctrl a toggle, Shift a
    // run from the last one clicked (added to the picks with Ctrl too).
    std::set<LabelId> picks = ctrl ? model_.picked() : std::set<LabelId>{};
    if (shift && anchor_) {
        const auto from = std::find(page_.begin(), page_.end(), *anchor_);
        const auto to = std::find(page_.begin(), page_.end(), id);
        if (from != page_.end() && to != page_.end()) {
            auto first = std::min(from, to);
            const auto last = std::max(from, to);
            for (; first <= last; ++first) picks.insert(*first);
            model_.set_picked(picks);
            return;
        }
    }
    if (ctrl && picks.count(id) != 0) {
        picks.erase(id);
    } else {
        picks.insert(id);
    }
    anchor_ = id;
    model_.set_picked(picks);
}

// -- accepting, the report ----------------------------------------------------------------------------

void ConfidenceWindow::accept_row() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float spin = ImGui::GetFontSize() * 6.5f;
    const float buttons = button_width("Accept picked (A)") + button_width("Accept page") +
                          button_width("Accept all shown at or above") + spin +
                          style.ItemSpacing.x * 3.0f;
    const float hint = ImGui::CalcTextSize(kHint).x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", kHint);
    const float avail = ImGui::GetContentRegionAvail().x;
    if (hint + style.ItemSpacing.x + buttons <= avail) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                             (avail - hint - style.ItemSpacing.x - buttons));
    }
    const bool have = !model_.shown().empty();
    ImGui::BeginDisabled(model_.picked().empty());
    if (ImGui::Button("Accept picked (A)")) {
        request({model_.picked().begin(), model_.picked().end()});
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kAcceptPickedTip);
    ImGui::SameLine();
    ImGui::BeginDisabled(!have);
    if (ImGui::Button("Accept page")) request(model_.page_ids());
    ImGui::SameLine();
    if (ImGui::Button("Accept all shown at or above")) request(model_.sure_ids());
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", kAcceptSureTip);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(spin);
    if (!ImGui::IsItemActive()) {
        // Unless it is being typed in, the box says what holds.
    }
    if (ImGui::InputDouble("##threshold", &threshold_edit_, 0.05, 0.05, "%.2f")) {
        model_.set_accept_threshold(threshold_edit_);
    }
    if (!ImGui::IsItemActive()) threshold_edit_ = model_.accept_threshold();
}

void ConfidenceWindow::report_table() {
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float height = std::max(ImGui::GetFrameHeight() * 2.0f,
                                  std::min(std::round(150.0f * unit),
                                           ImGui::GetContentRegionAvail().y));
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit;
    if (ImGui::BeginTable("##report", static_cast<int>(learn::kConfidenceReportColumns.size()),
                          flags, ImVec2(0.0f, height))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (size_t i = 0; i < learn::kConfidenceReportColumns.size(); ++i) {
            ImGui::TableSetupColumn(learn::kConfidenceReportColumns[i],
                                    i + 1 == learn::kConfidenceReportColumns.size()
                                        ? ImGuiTableColumnFlags_WidthStretch
                                        : ImGuiTableColumnFlags_WidthFixed);
        }
        ImGui::TableHeadersRow();
        for (const auto& row : report_) {
            ImGui::TableNextRow();
            for (size_t column = 0; column < row.size(); ++column) {
                ImGui::TableSetColumnIndex(static_cast<int>(column));
                const std::string& text = row[column];
                if (column > 0 && column < 7) {
                    // Centred, as the Python table's numbers.
                    const float spare = ImGui::GetContentRegionAvail().x -
                                        ImGui::CalcTextSize(text.c_str()).x;
                    if (spare > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + spare / 2.0f);
                }
                ImGui::TextUnformatted(text.c_str());
            }
        }
        ImGui::EndTable();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", kReportTip);
}

// -- the question, the keys ------------------------------------------------------------------------------

void ConfidenceWindow::question() {
    if (question_open_) {
        ImGui::OpenPopup(kQuestionTitle);
        question_open_ = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetWindowViewport()->GetCenter(), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kQuestionTitle, nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize |
                                    ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    const int n = pending();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
    ImGui::TextUnformatted(("You rated " + plural(n, "snippet") +
                            " here that are not in the project yet.")
                               .c_str());
    ImGui::Spacing();
    ImGui::TextUnformatted("Write those ratings to the project?");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const ImVec2 button(ImGui::GetFontSize() * 5.5f, 0.0f);
    int choice = 0;     // 1 save, 2 discard, 3 cancel
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::Button("Save", button)) choice = 1;
    ImGui::SetItemDefaultFocus();
    ImGui::SameLine();
    if (ImGui::Button("Discard", button)) choice = 2;
    ImGui::SameLine();
    if (ImGui::Button("Cancel", button) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        choice = 3;
    }
    if (script_answer_ != 0) {
        choice = script_answer_;
        script_answer_ = 0;
    }
    if (choice != 0 || !question_) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (choice == 0 || !question_) return;
    Question asked = std::move(*question_);
    question_.reset();
    if (choice == 3) return;            // nothing goes ahead
    if (choice == 1) {
        const auto& corrections = model_.corrections();
        std::vector<LabelId> ids;
        ids.reserve(corrections.size());
        for (const auto& [id, rating] : corrections) ids.push_back(id);
        request(ids);
    } else if (!asked.closing) {
        model_.forget_corrections();
    }
    if (asked.closing) close_now();
    if (asked.then) asked.then();
}

void ConfidenceWindow::keys() {
    // In the window: 1-5 rate the picked snippets, 0 takes a correction
    // back, A accepts the picked, Ctrl+A picks the page, Escape closes.
    if (!focused_ || ImGui::GetTopMostPopupModal() != nullptr) return;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) return;
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key, false); };
    if (io.KeyCtrl && !io.KeyAlt && pressed(ImGuiKey_A)) {
        const std::vector<LabelId> page = model_.page_ids();
        model_.set_picked({page.begin(), page.end()});
        return;
    }
    if (io.KeyCtrl || io.KeyAlt) return;
    static constexpr ImGuiKey kDigits[] = {ImGuiKey_0, ImGuiKey_1, ImGuiKey_2,
                                           ImGuiKey_3, ImGuiKey_4, ImGuiKey_5};
    static constexpr ImGuiKey kPad[] = {ImGuiKey_Keypad0, ImGuiKey_Keypad1, ImGuiKey_Keypad2,
                                        ImGuiKey_Keypad3, ImGuiKey_Keypad4, ImGuiKey_Keypad5};
    for (int n = 1; n <= 5; ++n) {
        if (pressed(kDigits[n]) || pressed(kPad[n])) model_.rate_picked(n);
    }
    if (pressed(kDigits[0]) || pressed(kPad[0])) model_.clear_picked();
    if (pressed(ImGuiKey_A)) request({model_.picked().begin(), model_.picked().end()});
    if (pressed(ImGuiKey_Escape)) ask_close();
}

// -- a script, for pictures ------------------------------------------------------------------------------

bool ConfidenceWindow::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string verb = command.substr(0, colon);
    const std::string rest =
        colon == std::string::npos ? std::string() : command.substr(colon + 1);
    if (verb == "open") {
        open();
        return true;
    }
    if (verb == "close") {
        ask_close();
        return true;
    }
    if (verb == "answer" && question_) {
        script_answer_ = rest == "save" ? 1 : rest == "discard" ? 2 : rest == "cancel" ? 3 : 0;
        return script_answer_ != 0;
    }
    if (!open_) return false;
    if (verb == "train") {
        learning_.poll();
        train();
        return true;
    }
    const std::optional<double> number = number_in(rest);
    if (verb == "class" && number) {
        model_.set_class(static_cast<int>(*number));
        return true;
    }
    if (verb == "show" && number) {
        model_.set_show(static_cast<int>(*number));
        return true;
    }
    if (verb == "order" && number) {
        model_.set_order(*number == 1.0 ? view::ConfidenceSuggest::Order::Surest
                                        : view::ConfidenceSuggest::Order::LeastSure);
        return true;
    }
    if (verb == "page" && number) {
        model_.turn_to(static_cast<int>(*number) - 1);
        return true;
    }
    if (verb == "pick") {
        // Rows of the page, from 0.
        const std::vector<LabelId> page = model_.page_ids();
        std::set<LabelId> picks;
        size_t from = 0;
        while (from <= rest.size()) {
            const size_t comma = std::min(rest.find(',', from), rest.size());
            if (const auto row = number_in(rest.substr(from, comma - from))) {
                if (*row >= 0 && *row < static_cast<double>(page.size())) {
                    picks.insert(page[static_cast<size_t>(*row)]);
                }
            }
            from = comma + 1;
        }
        model_.set_picked(picks);
        return true;
    }
    if (verb == "key") {
        if (rest == "A") {
            request({model_.picked().begin(), model_.picked().end()});
        } else if (rest == "0") {
            model_.clear_picked();
        } else if (number && *number >= 1 && *number <= 5) {
            model_.rate_picked(static_cast<int>(*number));
        } else {
            return false;
        }
        return true;
    }
    if (verb == "accept") {
        if (rest == "page") {
            request(model_.page_ids());
        } else if (rest == "sure") {
            request(model_.sure_ids());
        } else {
            return false;
        }
        return true;
    }
    if (verb == "threshold" && number) {
        model_.set_accept_threshold(*number);
        threshold_edit_ = model_.accept_threshold();
        return true;
    }
    return false;
}

}  // namespace geolabeller::app
