#include "app/ui.h"

// View > Hover Snippet: hold Ctrl and rest the pointer on a label's
// marker, and the snippet around that label is shown beside the cursor,
// read as the group's Display Settings draw it and captioned with its
// class and image. It goes when the pointer leaves the marker, Ctrl is
// let go, or anything is pressed. Only with Ctrl held, so a pointer
// crossing the map raises nothing.
//
// The reads are the raster library's (raster/hover_snippet.h); here are
// the menu, the rest that is waited out, and the window.

#include <algorithm>
#include <cmath>

#include "core/display_settings.h"

namespace geolabeller::app {

using view::Marker;

namespace {

// A rest is this long without motion.
constexpr double kHoverRestSeconds = 0.35;
// The window: the Python app's, in its pixels.
constexpr float kHoverMargin = 4.0f;
constexpr float kHoverSpacing = 3.0f;
constexpr ImU32 kHoverGround = IM_COL32(30, 30, 30, 255);
constexpr ImU32 kHoverInk = IM_COL32(255, 255, 255, 255);

int checked_hover_size(double stored) {
    for (const int size : raster::kHoverSizes) {
        if (stored == static_cast<double>(size)) return size;
    }
    return raster::kDefaultHoverPx;
}

// An image the map can turn: it has a transform that is not the plain
// pixel grid, and a coordinate system.
bool has_map_to_turn_to(const ImageEntry& image) {
    if (!image.affine) return false;
    const std::array<double, 6> plain{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    if (*image.affine == plain) return false;
    return image.crs_epsg.has_value() || !image.crs_wkt.empty();
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> lines;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        lines.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return lines;
}

}  // namespace

void Ui::menu_hover_snippet() {
    if (!begin_menu("Hover Snippet (hold Ctrl)")) return;
    for (const int size : raster::kHoverSizes) {
        const std::string text =
            size == 0 ? std::string("Off") : std::to_string(size) + " px";
        if (ImGui::MenuItem(text.c_str(), nullptr, size == hover_.size_px)) {
            set_hover_size(size);
        }
        if (size == 0) {
            ImGui::SetItemTooltip("No snippet on hovering");
        } else {
            ImGui::SetItemTooltip(
                "Hold Ctrl and rest the mouse on a label: its snippet, %d "
                "pixels across, beside the cursor",
                size);
        }
    }
    ImGui::Separator();
    bool north_up = hover_.north_up;
    if (ImGui::MenuItem("Oriented as on the map", nullptr, &north_up)) {
        set_hover_north_up(north_up);
    }
    ImGui::SetItemTooltip(
        "Turn the hover snippet the way the map shows the image - north up "
        "- rather than as its pixels lie in the file, which is how the "
        "exports and the Snippet Editor frame it");
    ImGui::EndMenu();
}

void Ui::load_hover_settings() {
    hover_.size_px = checked_hover_size(settings_.number(
        raster::kHoverSizeKey, static_cast<double>(raster::kDefaultHoverPx)));
    hover_.north_up = settings_.flag(raster::kHoverNorthUpKey, true);
}

void Ui::set_hover_size(int size_px) {
    hover_end();        // the one up is the old size
    hover_.size_px = checked_hover_size(size_px);
    settings_.set_number(raster::kHoverSizeKey, hover_.size_px);
}

void Ui::set_hover_north_up(bool on) {
    hover_end();        // the one up is the other look
    hover_.north_up = on;
    settings_.set_flag(raster::kHoverNorthUpKey, on);
}

// Is this place in the view on the label's marker (its hit area)?
bool Ui::on_marker(LabelId id, double x, double y) {
    const double reach = view::Session::kMarkerPixels;
    for (const Marker& marker : session_.markers()) {
        if (marker.id != id) continue;
        const view::Point at =
            session_.camera().to_screen(marker.at.x, marker.at.y);
        if (std::abs(at.x - x) <= reach && std::abs(at.y - y) <= reach) {
            return true;
        }
    }
    return false;
}

// Each frame, with where the pointer is in the view: ``over`` the map and
// nothing else, ``held`` a button of the map's down.
void Ui::hover_track(bool over, bool held, double x, double y) {
    Hover& hover = hover_;
    if (hover.size_px <= 0) {
        hover_end();
        return;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (!over || held || !io.KeyCtrl || ImGui::IsAnyMouseDown()) {
        hover_end();
        return;
    }
    if (hover.shown != 0) {
        if (on_marker(hover.shown, x, y)) return;   // still on it
        hover_end();                                // off it: the snippet goes
    }
    // Every move starts the clock again, and the markers are searched
    // once, when the rest has lasted.
    if (io.MousePos.x != hover.rest_at.x || io.MousePos.y != hover.rest_at.y) {
        hover.rest_at = io.MousePos;
        hover.rest_since = ImGui::GetTime();
        hover.fired = false;
        hover.timing = true;
        return;
    }
    if (hover.fired) return;
    if (ImGui::GetTime() - hover.rest_since < kHoverRestSeconds) return;
    hover.fired = true;
    hover.timing = false;
    hover_fire(x, y);
}

// The pointer has come to rest: the label there, if any, is read.
void Ui::hover_fire(double x, double y) {
    Hover& hover = hover_;
    const LabelId id = session_.label_at(x, y);
    if (id == 0) return;
    const Project& project = session_.project();
    const ImageEntry* image = project.image_of_label(id);
    const Label* label = image != nullptr ? image->find(id) : nullptr;
    if (label == nullptr) return;

    // Waterfall shows its images as stored, not north up: the snippet
    // follows the map there whatever the switch says.
    const bool oriented =
        raster::hover_oriented(hover.north_up, session_.scene().stacked());
    hover.shown = id;
    hover.picture.clear();
    hover.caption = label->class_name + " on " + image->name;
    if (oriented && has_map_to_turn_to(*image)) {
        hover.caption += "  \xC2\xB7  as on the map";
    }
    if (!label->description.empty()) hover.caption += "\n" + label->description;

    const std::uint64_t ticket = ++hover.ticket;
    hover.reading = true;
    loader_.post(
        [this, ticket, oriented, path = image->path, px = label->pixel_x,
         py = label->pixel_y, size = hover.size_px,
         settings = resolve(project.display_settings, image->group)] {
            auto picture = std::make_shared<raster::RgbImage>();
            const bool drawn =
                raster::read_hover_snippet(path, px, py, size, settings,
                                           oriented, *picture) ==
                raster::ReadResult::Drawn;
            session_.deliver([this, ticket, drawn, picture] {
                if (ticket != hover_.ticket) return;    // ended, or another
                hover_.reading = false;
                if (drawn) {
                    hover_.picture.set_rgb(picture->width, picture->height,
                                           picture->rgb.data());
                }
                session_.touch();
            });
        },
        true);
}

void Ui::hover_end() {
    Hover& hover = hover_;
    hover.rest_at = ImVec2(-1e9f, -1e9f);
    hover.timing = false;
    hover.fired = false;
    if (hover.shown == 0 && !hover.reading) return;
    hover.shown = 0;
    hover.reading = false;
    ++hover.ticket;         // a read in flight is of no use now
    hover.picture.clear();
    hover.caption.clear();
    session_.touch();
}

// The window: the picture at its own size and the caption under it, on a
// dark ground, below and right of the cursor - or on its other side where
// that would leave the window.
void Ui::draw_hover_snippet() {
    const Hover& hover = hover_;
    if (hover.shown == 0 || !hover.picture) return;
    // The label may have gone (an undo) with its snippet up.
    if (session_.project().image_of_label(hover.shown) == nullptr) {
        hover_end();
        return;
    }
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float margin = std::round(kHoverMargin * unit);
    const float spacing = std::round(kHoverSpacing * unit);
    const ImVec2 picture(std::round(static_cast<float>(hover.picture.width()) * unit),
                         std::round(static_cast<float>(hover.picture.height()) * unit));
    const std::vector<std::string> lines = lines_of(hover.caption);
    const float line_height = ImGui::GetTextLineHeight();
    float text_width = 0.0f;
    for (const std::string& line : lines) {
        text_width = std::max(text_width, ImGui::CalcTextSize(line.c_str()).x);
    }
    const float inner = std::max(picture.x, std::ceil(text_width));
    const ImVec2 size(inner + margin * 2.0f,
                      margin * 2.0f + picture.y + spacing +
                          line_height * static_cast<float>(lines.size()));

    // Placed in the Python app's pixels, which this display may scale.
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 cursor = ImGui::GetIO().MousePos;
    const raster::ScreenArea area{
        static_cast<int>(std::floor(viewport->Pos.x / unit)),
        static_cast<int>(std::floor(viewport->Pos.y / unit)),
        static_cast<int>(std::floor(viewport->Size.x / unit)),
        static_cast<int>(std::floor(viewport->Size.y / unit))};
    const std::array<int, 2> place = raster::hover_place(
        static_cast<int>(std::lround(cursor.x / unit)),
        static_cast<int>(std::lround(cursor.y / unit)),
        static_cast<int>(std::ceil(size.x / unit)),
        static_cast<int>(std::ceil(size.y / unit)), area);
    const ImVec2 corner(std::round(static_cast<float>(place[0]) * unit),
                        std::round(static_cast<float>(place[1]) * unit));

    ImDrawList* draw = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
    draw->AddRectFilled(corner, ImVec2(corner.x + size.x, corner.y + size.y),
                        kHoverGround);
    const ImVec2 at(corner.x + margin + std::floor((inner - picture.x) / 2.0f),
                    corner.y + margin);
    draw->AddImage(ImTextureRef(static_cast<ImTextureID>(hover.picture.texture())),
                   at, ImVec2(at.x + picture.x, at.y + picture.y));
    float y = at.y + picture.y + spacing;
    for (const std::string& line : lines) {
        const float width = ImGui::CalcTextSize(line.c_str()).x;
        draw->AddText(ImVec2(corner.x + margin +
                                 std::floor((inner - width) / 2.0f),
                             y),
                      kHoverInk, line.c_str());
        y += line_height;
    }
}

}  // namespace geolabeller::app
