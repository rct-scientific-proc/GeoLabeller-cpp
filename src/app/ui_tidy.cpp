#include "app/ui.h"

// Tidying a project's labels: File > Import Options (what becomes of a
// label brought in on top of one already here) and Labels > Clean Close
// Labels (every two labels within a few pixels of each other on one
// image, looked at side by side and thinned).

#include <algorithm>
#include <cmath>

#include "app/ui_parts.h"
#include "core/display_settings.h"
#include "core/hypot.h"
#include "core/python_text.h"
#include "core/tool_settings.h"

namespace geolabeller::app {

namespace {

constexpr const char* kCleanerTitle = "Clean Close Labels";
constexpr const char* kCleanerHint =
    "Find lists every two labels on one image within the distance.";

const ImU32 kPictureGround = IM_COL32(30, 30, 30, 255);
const ImU32 kPictureText = IM_COL32(160, 160, 160, 255);
const ImU32 kPictureCross = IM_COL32(255, 220, 0, 255);
const ImU32 kPictureOther = IM_COL32(80, 200, 255, 255);
constexpr const char* kPictureFailed =
    "No picture: the image could not be read";

// A distance as the box shows it, kept within what the search takes.
void distance_box(const char* id, double* value, const char* tooltip) {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
    ImGui::InputDouble(id, value, 1.0, 10.0, "%.1f px");
    if (!(*value >= 0.0)) *value = 0.0;         // a NaN too
    if (*value > kMaxDuplicateDistancePx) *value = kMaxDuplicateDistancePx;
    ImGui::SetItemTooltip("%s", tooltip);
}

const char* class_filter_text(const std::string& name) {
    for (const ClassFilter& filter : kClassFilters) {
        if (name == filter.name) return filter.text;
    }
    return kClassFilters.front().text;
}

// What is known of one label of a pair, a line each.
std::vector<std::string> caption_of(const Label& label) {
    std::vector<std::string> lines;
    lines.push_back(label.class_name + " at (" +
                    python_fixed(label.pixel_x, 0) + ", " +
                    python_fixed(label.pixel_y, 0) + "), id " +
                    std::to_string(label.id));
    if (!label.description.empty()) lines.push_back(label.description);
    if (label.attribution.is_object()) {
        const auto made = label.attribution.find("created");
        if (made != label.attribution.end() && made->is_object()) {
            const auto by = made->find("by");
            if (by != made->end() && by->is_string()) {
                lines.push_back("Labelled by " + by->get<std::string>());
            }
        }
    }
    if (label.length_m || label.width_m) {
        const std::string length =
            label.length_m ? python_fixed(*label.length_m, 1) : "?";
        const std::string width =
            label.width_m ? python_fixed(*label.width_m, 1) : "?";
        lines.push_back("Size " + length + " \xC3\x97 " + width + " m");
    }
    return lines;
}

}  // namespace

// -- Import Options ---------------------------------------------------------------

void Ui::edit_import_options() {
    import_options_ = ImportOptionsEdit{geolabeller::import_options(settings_)};
}

void Ui::draw_import_options() {
    if (!begin_dialog("Import Options")) return;
    DuplicateOptions& options = import_options_->options;
    // The Python app's words, less its Model Review import, which the
    // draft has not.
    wrapped("A label brought in - by Import Ground Truth or Combine Projects "
            "- may land on an object already labelled here. When it does, "
            "within the distance below on the same image:",
            32.0f);
    ImGui::Spacing();
    for (const DuplicatePolicy& policy : kDuplicatePolicies) {
        if (ImGui::RadioButton(policy.text, options.policy == policy.name)) {
            options.policy = policy.name;
        }
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Same object within");
    ImGui::SameLine();
    distance_box("##distance", &options.distance_px,
                 "Pixels of the image. Labels closer than this on the same "
                 "image are taken for the same object.");
    ImGui::Separator();
    const bool ok = ImGui::Button("OK", button_size());
    ImGui::SameLine();
    const bool cancel =
        ImGui::Button("Cancel", button_size()) || escape_pressed();
    if (ok) remember_import_options(settings_, options);
    const bool done = ok || cancel;
    if (done) import_options_.reset();
    end_dialog(done);
}

// -- Clean Close Labels -----------------------------------------------------------

void Ui::clean_close_labels() {
    if (!cleaner_) {
        cleaner_.emplace();
        cleaner_->options = close_label_options(settings_);
        cleaner_->status = kCleanerHint;
        cleaner_->epoch = session_.project_epoch();
        cleaner_->checked_at = session_.edit_serial();
    }
    cleaner_->raise = true;
}

void Ui::close_cleaner() {
    if (!cleaner_) return;
    remember_close_label_options(settings_, cleaner_->options);
    cleaner_.reset();
}

void Ui::cleaner_find() {
    Cleaner& cleaner = *cleaner_;
    cleaner.options = cleaner.options.checked();
    remember_close_label_options(settings_, cleaner.options);
    cleaner.pairs = find_close_pairs(session_.project(),
                                     cleaner.options.distance_px,
                                     cleaner.options.classes,
                                     cleaner.options.include_linked);
    cleaner.index = 0;
    cleaner.kept.clear();
    cleaner.status = describe_close_pairs(cleaner.pairs);
    cleaner.checked_at = session_.edit_serial();
}

// The project changed under the window (a removal, a move, a link, an
// undo): pairs with a label gone are dropped and the rest read again, so
// a pair the window shows always exists.
void Ui::cleaner_prune() {
    Cleaner& cleaner = *cleaner_;
    if (cleaner.checked_at == session_.edit_serial()) return;
    cleaner.checked_at = session_.edit_serial();
    Project& project = session_.project();
    std::vector<ClosePair> still;
    still.reserve(cleaner.pairs.size());
    for (ClosePair& pair : cleaner.pairs) {
        const auto a = project.find_label(pair.a_id);
        const auto b = project.find_label(pair.b_id);
        if (!a || !b) continue;
        pair.distance = python_hypot(a.label->pixel_x - b.label->pixel_x,
                                     a.label->pixel_y - b.label->pixel_y);
        pair.linked = !a.label->object_id.empty() &&
                      a.label->object_id == b.label->object_id;
        still.push_back(std::move(pair));
    }
    if (still.size() != cleaner.pairs.size()) {
        cleaner.status = still.empty()
                             ? "Every pair found has been dealt with."
                             : describe_close_pairs(still) + " (after removals)";
    }
    cleaner.pairs = std::move(still);
    cleaner.index = std::min(
        cleaner.index, std::max(0, static_cast<int>(cleaner.pairs.size()) - 1));
}

void Ui::cleaner_step(int by) {
    Cleaner& cleaner = *cleaner_;
    const int to = cleaner.index + by;
    if (to >= 0 && to < static_cast<int>(cleaner.pairs.size())) {
        cleaner.index = to;
    }
}

// Keep both: noted, and on to the next pair.
void Ui::cleaner_keep() {
    Cleaner& cleaner = *cleaner_;
    if (cleaner.index >= static_cast<int>(cleaner.pairs.size())) return;
    cleaner.kept.insert(cleaner.pairs[cleaner.index].ids());
    cleaner_step(1);
}

// The left (0), the right (1) or both (-1) of the pair on screen go, as
// one undo step; every pair that involved a label removed goes with it.
void Ui::cleaner_remove(int side) {
    Cleaner& cleaner = *cleaner_;
    if (cleaner.index >= static_cast<int>(cleaner.pairs.size())) return;
    const std::array<LabelId, 2> ids = cleaner.pairs[cleaner.index].ids();
    std::vector<LabelId> going;
    if (side < 0) {
        going.assign(ids.begin(), ids.end());
    } else {
        going.push_back(ids[static_cast<size_t>(side)]);
    }
    session_.remove_close_labels(going);
    cleaner_prune();
}

void Ui::draw_cleaner() {
    if (!cleaner_) return;
    // Its pairs were the old project's.
    if (cleaner_->epoch != session_.project_epoch()) {
        close_cleaner();
        return;
    }
    Cleaner& cleaner = *cleaner_;
    cleaner_prune();

    const float em = ImGui::GetFontSize();
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(em * 50.0f, em * 37.0f),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.5f));
    if (cleaner.raise) {
        ImGui::SetNextWindowFocus();
        cleaner.raise = false;
    }
    bool open = true;
    const bool shown = ImGui::Begin(
        kCleanerTitle, &open,
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse);
    cleaner.focused =
        shown && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!shown) {
        ImGui::End();
        if (!open) close_cleaner();
        return;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    Project& project = session_.project();

    // -- what to look for ------------------------------------------------------
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Centres within");
    ImGui::SameLine();
    distance_box("##distance", &cleaner.options.distance_px,
                 "Pixels of the image. Two labels on one image closer than "
                 "this are a pair to look at.");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(em * 12.0f);
    if (ImGui::BeginCombo("##classes",
                          class_filter_text(cleaner.options.classes))) {
        for (const ClassFilter& filter : kClassFilters) {
            if (ImGui::Selectable(filter.text,
                                  cleaner.options.classes == filter.name)) {
                cleaner.options.classes = filter.name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip(
        "Which pairs: of any classes, only two labels of one class, or only "
        "two of different classes");
    ImGui::SameLine();
    ImGui::Checkbox("Include linked pairs", &cleaner.options.include_linked);
    ImGui::SetItemTooltip(
        "Also pairs whose two labels are one linked object already");

    // The snippet size and Find at the right-hand end.
    const float chip_width = em * 5.5f;
    const float find_width =
        ImGui::CalcTextSize("Find").x + style.FramePadding.x * 2.0f;
    const float tail = ImGui::CalcTextSize("Chip").x + chip_width + find_width +
                       style.ItemSpacing.x * 2.0f;
    ImGui::SameLine();
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x -
                        tail;
    if (right > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(right);
    ImGui::TextUnformatted("Chip");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(chip_width);
    const std::string chip_text = std::to_string(cleaner.options.chip_px) + " px";
    if (ImGui::BeginCombo("##chip", chip_text.c_str())) {
        for (const int size : kCloseLabelChipSizes) {
            const std::string text = std::to_string(size) + " px";
            if (ImGui::Selectable(text.c_str(),
                                  size == cleaner.options.chip_px)) {
                cleaner.options.chip_px = size;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("The snippet read around each label");
    ImGui::SameLine();
    if (ImGui::Button("Find")) cleaner_find();

    ImGui::TextWrapped("%s", cleaner.status.c_str());

    // -- the pair on screen ----------------------------------------------------
    const int count = static_cast<int>(cleaner.pairs.size());
    const ClosePair* pair =
        cleaner.index < count ? &cleaner.pairs[cleaner.index] : nullptr;
    Project::Found sides[2];
    if (pair != nullptr) {
        sides[0] = project.find_label(pair->a_id);
        sides[1] = project.find_label(pair->b_id);
    }
    const bool have = pair != nullptr && sides[0] && sides[1];
    std::string pair_text;
    if (have) {
        pair_text = "Pair " + std::to_string(cleaner.index + 1) + " of " +
                    std::to_string(count) + "  |  " + pair->image_name() +
                    "  |  " + python_fixed(pair->distance, 1) + " px apart";
        if (pair->linked) pair_text += "  |  one linked object";
        if (cleaner.kept.count(pair->ids()) != 0) pair_text += "  |  kept";
    }
    ImGui::TextUnformatted(pair_text.empty() ? " " : pair_text.c_str());

    // The two pictures share what height the window has left once the
    // captions and the two rows of buttons have theirs.
    constexpr int kCaptionLines = 4;
    const float caption_height = ImGui::GetTextLineHeightWithSpacing() * kCaptionLines;
    const float below = caption_height + ImGui::GetFrameHeightWithSpacing() * 2.0f +
                        style.ItemSpacing.y * 3.0f + style.CellPadding.y * 2.0f +
                        1.0f;
    const float picture_height =
        std::max(em * 6.0f, ImGui::GetContentRegionAvail().y - below);
    int remove_side = -2;       // -2 nothing, -1 both, 0 left, 1 right
    int reveal_side = -1;
    if (ImGui::BeginTable("##pair", 2, ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        for (int side = 0; side < 2; ++side) {
            ImGui::TableSetColumnIndex(side);
            ImGui::PushID(side);
            const float width = ImGui::GetContentRegionAvail().x;
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(width, picture_height));
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const ImVec2 far_corner(corner.x + width, corner.y + picture_height);
            draw->AddRectFilled(corner, far_corner, kPictureGround);
            if (have) {
                draw_cleaner_picture(side, *sides[side].image,
                                     *sides[side].label, *sides[1 - side].label,
                                     corner, far_corner);
            } else {
                cleaner.sides[side] = Cleaner::Side{};
            }

            ImGui::BeginChild("##caption", ImVec2(width, caption_height));
            if (have) {
                for (const std::string& line : caption_of(*sides[side].label)) {
                    ImGui::TextWrapped("%s", line.c_str());
                }
            }
            ImGui::EndChild();

            ImGui::BeginDisabled(!have);
            if (ImGui::Button("Show on map")) reveal_side = side;
            ImGui::SameLine();
            if (ImGui::Button(side == 0 ? "Remove left (1)" : "Remove right (2)")) {
                remove_side = side;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // -- the decisions ---------------------------------------------------------
    ImGui::Separator();
    int step = 0;
    bool keep = false;
    ImGui::BeginDisabled(!have || cleaner.index == 0);
    if (ImGui::Button("Previous")) step = -1;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Left arrow");
    ImGui::SameLine();
    ImGui::BeginDisabled(!have);
    if (ImGui::Button("Keep both (K)")) keep = true;
    ImGui::SetItemTooltip("Leave the two as they are and go to the next pair");
    ImGui::SameLine();
    if (ImGui::Button("Remove both (3)")) remove_side = -1;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!have || cleaner.index + 1 >= count);
    if (ImGui::Button("Next")) step = 1;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Right arrow");
    ImGui::SameLine();
    const float close_width =
        ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
    const float close_at = ImGui::GetCursorPosX() +
                           ImGui::GetContentRegionAvail().x - close_width;
    if (close_at > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(close_at);
    if (ImGui::Button("Close")) open = false;

    // The keys, while the window has them and nothing is being typed. No
    // key finds: Enter, pressed while deciding, must not start the search
    // again from the first pair.
    const ImGuiIO& io = ImGui::GetIO();
    if (cleaner.focused && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt) {
        const auto pressed = [](ImGuiKey key) {
            return ImGui::IsKeyPressed(key, false);
        };
        if (pressed(ImGuiKey_LeftArrow) || pressed(ImGuiKey_P)) step = -1;
        if (pressed(ImGuiKey_RightArrow) || pressed(ImGuiKey_N)) step = 1;
        if (pressed(ImGuiKey_K)) keep = true;
        if (pressed(ImGuiKey_1) || pressed(ImGuiKey_Keypad1)) remove_side = 0;
        if (pressed(ImGuiKey_2) || pressed(ImGuiKey_Keypad2)) remove_side = 1;
        if (pressed(ImGuiKey_3) || pressed(ImGuiKey_Keypad3)) remove_side = -1;
        if (escape_pressed()) open = false;
    }
    ImGui::End();

    // Once the window is drawn: the list it was drawn from may change.
    if (have && reveal_side >= 0) {
        session_.reveal_label(sides[reveal_side].label->id);
    }
    if (have && remove_side != -2) {
        cleaner_remove(remove_side);
    } else if (have && keep) {
        cleaner_keep();
    } else if (step != 0) {
        cleaner_step(step);
    }
    if (!open) close_cleaner();
}

// One label's snippet, a cross where the label is and a ring where the
// other label of the pair lies when it is inside the picture. The snippet
// is read off the window's thread, again whenever what it is of changes:
// the pair, the chip size, a label moved, the group's display settings.
void Ui::draw_cleaner_picture(int side, const ImageEntry& image,
                              const Label& label, const Label& other,
                              ImVec2 corner, ImVec2 far_corner) {
    using State = Cleaner::Side::State;
    Cleaner& cleaner = *cleaner_;
    Cleaner::Side& shot = cleaner.sides[side];
    const view::Layer* layer = session_.scene().by_path(image.path);
    const Cleaner::Shot wanted{image.path,
                               label.id,
                               label.pixel_x,
                               label.pixel_y,
                               other.pixel_x,
                               other.pixel_y,
                               cleaner.options.chip_px,
                               layer != nullptr ? layer->pixels_version : 0};
    if (!shot.of || !(*shot.of == wanted)) {
        shot.of = wanted;
        shot.state = State::Reading;
        shot.picture.clear();
        const std::uint64_t ticket = shot.ticket = ++cleaner.tickets;
        const std::uint64_t epoch = session_.project_epoch();
        loader_.post(
            [this, side, ticket, epoch, wanted,
             settings = resolve(session_.project().display_settings,
                                image.group)] {
                auto picture = std::make_shared<raster::RgbImage>();
                // Where the snippet lies in the image, by the file itself.
                raster::Window frame;
                bool drawn = false;
                if (raster::Source* source = raster::thread_source(wanted.path)) {
                    frame = raster::snippet_frame(wanted.x, wanted.y, wanted.size,
                                                  source->width(),
                                                  source->height());
                    drawn = raster::read_label_snippet(*source, wanted.x,
                                                       wanted.y, wanted.size,
                                                       settings, *picture) ==
                            raster::ReadResult::Drawn;
                }
                session_.deliver([this, side, ticket, epoch, wanted, frame,
                                  drawn, picture] {
                    if (!cleaner_ || epoch != session_.project_epoch()) return;
                    Cleaner::Side& read = cleaner_->sides[side];
                    if (read.ticket != ticket) return;      // of another pair
                    session_.touch();
                    if (!drawn || frame.width <= 0 || frame.height <= 0) {
                        read.state = State::Failed;
                        return;
                    }
                    read.picture.set_rgb(picture->width, picture->height,
                                         picture->rgb.data());
                    const double width = frame.width;
                    const double height = frame.height;
                    read.at[0] = static_cast<float>((wanted.x - frame.x) / width);
                    read.at[1] = static_cast<float>((wanted.y - frame.y) / height);
                    read.other[0] =
                        static_cast<float>((wanted.other_x - frame.x) / width);
                    read.other[1] =
                        static_cast<float>((wanted.other_y - frame.y) / height);
                    read.state = State::Ready;
                });
            },
            true);
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (shot.state != State::Ready || !shot.picture) {
        const char* text =
            shot.state == State::Failed ? kPictureFailed : "Reading...";
        const ImVec2 size = ImGui::CalcTextSize(text);
        draw->AddText(ImVec2((corner.x + far_corner.x - size.x) * 0.5f,
                             (corner.y + far_corner.y - size.y) * 0.5f),
                      kPictureText, text);
        return;
    }
    // As large as the room allows, its shape kept, in the middle.
    const float room_x = far_corner.x - corner.x;
    const float room_y = far_corner.y - corner.y;
    const float scale =
        std::min(room_x / static_cast<float>(shot.picture.width()),
                 room_y / static_cast<float>(shot.picture.height()));
    const float shown_x = static_cast<float>(shot.picture.width()) * scale;
    const float shown_y = static_cast<float>(shot.picture.height()) * scale;
    const ImVec2 at(std::floor(corner.x + (room_x - shown_x) * 0.5f),
                    std::floor(corner.y + (room_y - shown_y) * 0.5f));
    draw->PushClipRect(corner, far_corner, true);
    draw->AddImage(ImTextureRef(static_cast<ImTextureID>(shot.picture.texture())),
                   at, ImVec2(at.x + shown_x, at.y + shown_y));
    // The Python app's marks, in its pixels.
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float pen = 2.0f * unit;
    const float near_end = 5.0f * unit;
    const float far_end = 14.0f * unit;
    const ImVec2 here(std::floor(at.x + shot.at[0] * shown_x),
                      std::floor(at.y + shot.at[1] * shown_y));
    draw->AddLine(ImVec2(here.x - far_end, here.y),
                  ImVec2(here.x - near_end, here.y), kPictureCross, pen);
    draw->AddLine(ImVec2(here.x + near_end, here.y),
                  ImVec2(here.x + far_end, here.y), kPictureCross, pen);
    draw->AddLine(ImVec2(here.x, here.y - far_end),
                  ImVec2(here.x, here.y - near_end), kPictureCross, pen);
    draw->AddLine(ImVec2(here.x, here.y + near_end),
                  ImVec2(here.x, here.y + far_end), kPictureCross, pen);
    if (shot.other[0] >= 0.0f && shot.other[0] <= 1.0f &&
        shot.other[1] >= 0.0f && shot.other[1] <= 1.0f) {
        draw->AddCircle(ImVec2(std::floor(at.x + shot.other[0] * shown_x),
                               std::floor(at.y + shot.other[1] * shown_y)),
                        6.0f * unit, kPictureOther, 0, pen);
    }
    draw->PopClipRect();
}

// A picture of the pair on screen is still being read.
bool Ui::cleaner_reading() const {
    if (!cleaner_) return false;
    for (const Cleaner::Side& side : cleaner_->sides) {
        if (side.of && side.state == Cleaner::Side::State::Reading) return true;
    }
    return false;
}

}  // namespace geolabeller::app
