#include "app/snippet_panel_window.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <utility>

#include <imgui_internal.h>     // DockBuilder, RenderTextEllipsis

#include "render/picture.h"
#include "view/snippet_entry.h"

namespace geolabeller::app {

namespace {

constexpr const char* kHeaderTip =
    "Each label's snippet: un-warped, framed as the exports frame it, and "
    "drawn with its image's Display Settings.";
constexpr ImU32 kTileGround = IM_COL32(30, 30, 30, 255);
constexpr ImU32 kUnreadable = IM_COL32(150, 150, 150, 255);
// The share of the map's width it takes when first shown: the Python
// panel was handed 300 px of a window some 1,400 wide.
constexpr float kFirstWidth = 0.22f;

std::optional<long long> number_in(const std::string& text) {
    try {
        size_t used = 0;
        const long long value = std::stoll(text, &used);
        if (used == text.size()) return value;
    } catch (...) {
    }
    return std::nullopt;
}

}  // namespace

SnippetPanelWindow::SnippetPanelWindow(view::Session& session,
                                       std::function<void()> wake)
    : session_(session),
      loader_(4, {}, {}, std::move(wake)),
      textures_(render::upload_rgb_texture, render::release_texture) {}

SnippetPanelWindow::~SnippetPanelWindow() { loader_.shutdown(); }

void SnippetPanelWindow::set_open(bool open) {
    if (open == open_) return;
    open_ = open;
    if (open) {
        // Nothing was followed while it was hidden: from the project.
        seen_epoch_ = ~std::uint64_t{0};
        seen_serial_ = ~std::uint64_t{0};
        place_pending_ = true;
        follow();
        return;
    }
    // Hidden: nothing read for it, and nothing kept but the choices.
    loader_.cancel_all();
    tiles_.clear();
    rows_.clear();
    textures_.clear();
    menu_for_.reset();
}

void SnippetPanelWindow::place(ImGuiID dockspace) {
    if (!open_ || !place_pending_) return;
    place_pending_ = false;
    // Where the user has put it before (the layout file), it goes there.
    if (ImGui::FindWindowByName(kTitle) != nullptr ||
        ImGui::FindWindowSettingsByID(ImHashStr(kTitle)) != nullptr) {
        return;
    }
    ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockspace);
    if (central == nullptr) return;
    ImGuiID right = 0;
    ImGuiID rest = 0;
    ImGui::DockBuilderSplitNode(central->ID, ImGuiDir_Right, kFirstWidth, &right,
                                &rest);
    ImGui::DockBuilderDockWindow(kTitle, right);
    ImGui::DockBuilderFinish(dockspace);
}

void SnippetPanelWindow::closing() { loader_.shutdown(); }

bool SnippetPanelWindow::loading() const { return open_ && !loader_.idle(); }

// -- following the project ------------------------------------------------------------

void SnippetPanelWindow::follow() {
    if (session_.project_epoch() == seen_epoch_ &&
        session_.edit_serial() == seen_serial_) {
        return;
    }
    refill();
}

void SnippetPanelWindow::refill() {
    seen_epoch_ = session_.project_epoch();
    seen_serial_ = session_.edit_serial();
    model_.set_labels(view::snippet_entries(session_.project()));
    sync_tiles();
}

DisplaySettings SnippetPanelWindow::display_for(const view::SnippetEntry& entry) const {
    return resolve(session_.project().display_settings, entry.group);
}

SnippetPanelWindow::ViewKey SnippetPanelWindow::key_of(
    const view::SnippetEntry& entry) const {
    return {view::SnippetPanel::caption(entry), entry.image_path,
            std::llround(entry.pixel_x), std::llround(entry.pixel_y), model_.size(),
            display_for(entry)};
}

void SnippetPanelWindow::sync_tiles() {
    std::unordered_map<LabelId, Tile> held = std::move(tiles_);
    tiles_.clear();
    rows_.clear();
    for (const view::SnippetEntry* entry : model_.tiles()) {
        ViewKey key = key_of(*entry);
        const auto found = held.find(entry->label_id);
        if (found != held.end() && found->second.key == key) {
            tiles_.emplace(entry->label_id, std::move(found->second));
            held.erase(found);
        } else {
            if (found != held.end()) {
                // Its old read is no picture of what the tile shows now.
                loader_.cancel(static_cast<raster::SnippetKey>(entry->label_id));
                held.erase(found);
            }
            tiles_.emplace(entry->label_id, Tile{std::move(key), {}, false, false});
        }
        rows_.push_back(entry->label_id);
    }
    // Tiles that left the column: their reads stop.
    for (const auto& [id, tile] : held) {
        loader_.cancel(static_cast<raster::SnippetKey>(id));
    }
    if (selected_ && tiles_.count(*selected_) == 0) selected_.reset();
    if (menu_for_ && tiles_.count(*menu_for_) == 0) menu_for_.reset();
}

void SnippetPanelWindow::apply_size(int size) {
    model_.set_size(size);
    size_edit_ = model_.size();
    sync_tiles();
}

// -- pictures -----------------------------------------------------------------------------

void SnippetPanelWindow::take_pictures() {
    for (raster::SnippetDelivery& delivery : loader_.take_ready()) {
        const auto found = tiles_.find(static_cast<LabelId>(delivery.key));
        if (found == tiles_.end()) continue;    // filtered away while read
        found->second.failed = !delivery.picture;
        found->second.picture = std::move(delivery.picture);
    }
}

void SnippetPanelWindow::request_rows(int first, int last, int screen) {
    // The rows on screen and a screen's worth either side, in the column's
    // order (the reader groups them by image); the rest as they come into
    // view, so a column of 20,000 costs what is looked at.
    if (rows_.empty() || first < 0) return;
    last = std::min(last, first + screen - 1);
    const int margin = std::max(8, screen);
    const int count = static_cast<int>(rows_.size());
    std::vector<raster::SnippetLoader::Item> items;
    for (int row = std::max(0, first - margin);
         row < std::min(count, last + margin + 1); ++row) {
        const LabelId id = rows_[static_cast<size_t>(row)];
        Tile& tile = tiles_.at(id);
        if (tile.asked) continue;
        tile.asked = true;
        const view::SnippetEntry* entry = model_.entry(id);
        if (entry == nullptr) continue;
        items.push_back({static_cast<raster::SnippetKey>(id), entry->image_path,
                         entry->pixel_x, entry->pixel_y, std::get<5>(tile.key)});
    }
    if (!items.empty()) loader_.request_many(items, model_.size());
}

// -- the window ------------------------------------------------------------------------------

void SnippetPanelWindow::frame() {
    if (!open_) return;
    follow();
    take_pictures();
    bool keep = true;
    const bool shown = ImGui::Begin(kTitle, &keep);
    // Just after Begin the item is the window's title or tab.
    ImGui::SetItemTooltip("%s", kHeaderTip);
    if (shown) {
        controls();
        column();
    }
    ImGui::End();
    textures_.end_frame();
    if (!keep) set_open(false);
}

void SnippetPanelWindow::controls() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float em = ImGui::GetFontSize();
    const float size_width = em * 7.0f;
    const bool groups = model_.groups_shown();
    const float first_room = std::max(
        em * 4.0f, ImGui::GetContentRegionAvail().x - size_width - style.ItemSpacing.x);
    // The linked objects' box beside the filter while both have room;
    // else on a line of its own under them, the panel's width.
    const bool groups_beside =
        groups && (first_room - style.ItemSpacing.x) / 2.0f >= em * 7.0f;
    const float filter_width =
        groups_beside ? (first_room - style.ItemSpacing.x) / 2.0f : first_room;

    const std::vector<std::string>& filters = model_.filter_choices();
    ImGui::SetNextItemWidth(filter_width);
    if (ImGui::BeginCombo("##filter",
                          filters[static_cast<size_t>(model_.filter_index())].c_str())) {
        for (size_t i = 0; i < filters.size(); ++i) {
            const bool chosen = static_cast<int>(i) == model_.filter_index();
            if (ImGui::Selectable(filters[i].c_str(), chosen) && !chosen) {
                model_.set_filter(static_cast<int>(i));
                sync_tiles();
            }
            if (chosen) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Which labels to show.");

    const auto group_box = [&](float width) {
        const auto& choices = model_.group_choices();
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo(
                "##group",
                choices[static_cast<size_t>(model_.group_index())].text.c_str())) {
            for (size_t i = 0; i < choices.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const bool chosen = static_cast<int>(i) == model_.group_index();
                if (ImGui::Selectable(choices[i].text.c_str(), chosen) && !chosen) {
                    model_.set_group(static_cast<int>(i));
                    sync_tiles();
                }
                if (chosen) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Which linked group to show.");
    };
    if (groups_beside) {
        ImGui::SameLine();
        group_box(filter_width);
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(size_width);
    const int step = view::SnippetPanel::kSizeStep;
    if (ImGui::InputScalar("##size", ImGuiDataType_S32, &size_edit_, &step, &step,
                           "%d px")) {
        // Typed, a value counts once it is one the box takes (as a spin
        // box's); the arrows step within the range.
        const bool typing = ImGui::GetIO().WantTextInput;
        if (!typing || (size_edit_ >= view::SnippetPanel::kSizeMin &&
                        size_edit_ <= view::SnippetPanel::kSizeMax)) {
            apply_size(size_edit_);
        }
    }
    if (ImGui::IsItemDeactivated() && size_edit_ != model_.size()) {
        apply_size(size_edit_);
    }
    ImGui::SetItemTooltip("Snippet size in SOURCE pixels around each label.");

    if (groups && !groups_beside) group_box(-FLT_MIN);
}

void SnippetPanelWindow::column() {
    ImGui::BeginChild("##tiles", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float display = std::round(static_cast<float>(model_.display_px()) * unit);
    // The Python list's grid: the icon and its caption, with room round them.
    const float cell_w = display + 16.0f * unit;
    const float row_height = display + 36.0f * unit;
    const float line = ImGui::GetTextLineHeight();
    const int count = static_cast<int>(rows_.size());

    if (scroll_to_row_) {
        ImGui::SetScrollY(static_cast<float>(*scroll_to_row_) * row_height);
        scroll_to_row_.reset();
    }
    const float scroll = ImGui::GetScrollY();
    const float view_height = ImGui::GetWindowHeight();
    if (count > 0) {
        const int first = std::min(static_cast<int>(scroll / row_height), count - 1);
        const int last =
            std::min(static_cast<int>((scroll + view_height) / row_height), count - 1);
        const int screen = static_cast<int>(view_height / row_height) + 2;
        request_rows(first, last, screen);
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGuiListClipper clipper;
    clipper.Begin(count, row_height);
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const LabelId id = rows_[static_cast<size_t>(row)];
            const view::SnippetEntry* entry = model_.entry(id);
            const Tile& tile = tiles_.at(id);
            ImGui::PushID(static_cast<int>(id));
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            const ImVec2 cell_corner(corner.x + std::max(0.0f, (width - cell_w) / 2.0f),
                                     corner.y);
            ImGui::SetCursorScreenPos(cell_corner);
            // As tall as the row less the spacing ImGui adds after it, so a
            // row is row_height whatever the clipper skips.
            if (ImGui::Selectable("##tile", selected_ == id,
                                  ImGuiSelectableFlags_AllowDoubleClick,
                                  ImVec2(cell_w, row_height - ImGui::GetStyle().ItemSpacing.y))) {
                selected_ = id;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && on_reveal) {
                    on_reveal(id);
                }
            }
            if (entry != nullptr) {
                ImGui::SetItemTooltip("%s", view::SnippetPanel::tooltip(*entry).c_str());
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                selected_ = id;
                menu_for_ = id;
                menu_fresh_ = true;
            }

            const ImVec2 at(cell_corner.x + (cell_w - display) / 2.0f,
                            cell_corner.y + 4.0f * unit);
            draw->AddRectFilled(at, ImVec2(at.x + display, at.y + display), kTileGround);
            if (tile.picture) {
                const raster::RgbImage& picture = *tile.picture;
                const float scale =
                    display / static_cast<float>(std::max(picture.width, picture.height));
                const ImVec2 size(picture.width * scale, picture.height * scale);
                const ImVec2 from(std::floor(at.x + (display - size.x) / 2.0f),
                                  std::floor(at.y + (display - size.y) / 2.0f));
                draw->AddImage(
                    ImTextureRef(static_cast<ImTextureID>(textures_.texture_of(tile.picture))),
                    from, ImVec2(from.x + size.x, from.y + size.y));
            }
            if (entry != nullptr) {
                std::string caption = view::SnippetPanel::caption(*entry);
                if (tile.failed) caption += "  (unreadable)";
                const ImU32 ink =
                    tile.failed ? kUnreadable : ImGui::GetColorU32(ImGuiCol_Text);
                const ImVec2 text_size = ImGui::CalcTextSize(caption.c_str());
                const float text_y = at.y + display + 4.0f * unit;
                if (text_size.x <= cell_w) {
                    draw->AddText(ImVec2(std::floor(cell_corner.x + (cell_w - text_size.x) / 2.0f),
                                         text_y),
                                  ink, caption.c_str());
                } else {
                    ImGui::PushStyleColor(ImGuiCol_Text, ink);
                    ImGui::RenderTextEllipsis(
                        draw, ImVec2(cell_corner.x, text_y),
                        ImVec2(cell_corner.x + cell_w, text_y + line),
                        cell_corner.x + cell_w, caption.c_str(), nullptr, &text_size);
                    ImGui::PopStyleColor();
                }
            }
            ImGui::PopID();
        }
    }
    if (count == 0) {
        ImGui::TextDisabled(model_.label_count() == 0 ? "No labels yet."
                                                      : "No labels to show.");
    }

    if (menu_for_ && menu_fresh_) {
        ImGui::OpenPopup("##tile_menu");
        menu_fresh_ = false;
    }
    if (ImGui::BeginPopup("##tile_menu")) {
        if (ImGui::MenuItem("Zoom to") && menu_for_ && on_reveal) on_reveal(*menu_for_);
        ImGui::EndPopup();
    } else {
        menu_for_.reset();
    }
    ImGui::EndChild();
}

// -- steps for a picture -----------------------------------------------------------------

bool SnippetPanelWindow::run_command(const std::string& command) {
    const size_t colon = command.find(':');
    const std::string verb = command.substr(0, colon);
    const std::string rest = colon == std::string::npos ? std::string()
                                                        : command.substr(colon + 1);
    const std::optional<long long> number = number_in(rest);
    if (verb == "open") {
        set_open(true);
        return true;
    }
    if (verb == "close") {
        set_open(false);
        return true;
    }
    if (!open_) return false;
    follow();
    if (verb == "filter" && !number) {
        // By its text: "Linked only", "All: boat".
        const auto& choices = model_.filter_choices();
        const auto at = std::find(choices.begin(), choices.end(), rest);
        if (at == choices.end()) return false;
        model_.set_filter(static_cast<int>(at - choices.begin()));
        sync_tiles();
        return true;
    }
    if (!number) return false;
    if (verb == "filter") {
        model_.set_filter(static_cast<int>(*number));
        sync_tiles();
    } else if (verb == "group") {
        model_.set_group(static_cast<int>(*number));
        sync_tiles();
    } else if (verb == "size") {
        apply_size(static_cast<int>(*number));
    } else if (verb == "select") {
        if (tiles_.count(static_cast<LabelId>(*number)) == 0) return false;
        selected_ = static_cast<LabelId>(*number);
    } else if (verb == "reveal") {
        if (tiles_.count(static_cast<LabelId>(*number)) == 0 || !on_reveal) return false;
        selected_ = static_cast<LabelId>(*number);
        on_reveal(*selected_);
    } else if (verb == "top") {
        scroll_to_row_ = static_cast<int>(*number);
    } else {
        return false;
    }
    return true;
}

}  // namespace geolabeller::app
