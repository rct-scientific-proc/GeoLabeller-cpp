// The map: the mouse over it, what is drawn over the imagery (labels,
// waypoints, the ruler), and the menus a right click asks for.

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

#include <imgui_internal.h>     // the dock space's central node

#include "app/ui.h"
#include "core/geo.h"
#include "core/goto_location.h"
#include "view/axis_ruler.h"

namespace geolabeller::app {

using view::LayerId;
using view::Marker;
using view::MenuRequest;

namespace {

constexpr ImU32 kHighlight = IM_COL32(255, 255, 0, 255);
constexpr ImU32 kMeasured = IM_COL32(0, 200, 255, 255);
constexpr ImU32 kRuler = IM_COL32(255, 140, 0, 255);
constexpr ImU32 kCrosshair = IM_COL32(0, 200, 255, 255);
constexpr ImU32 kWaypoint = IM_COL32(255, 170, 0, 255);
constexpr ImU32 kShadow = IM_COL32(0, 0, 0, 200);
constexpr size_t kCaptionLimit = 1500;     // more markers in view: no text
constexpr int kCrowdSides = 8;             // and each drawn with this many sides

// A filled eight-sided disc written straight into the list: no path, no
// smoothed edge. A crowd of markers is made of these.
void crowd_disc(ImDrawList* draw, const ImVec2& at, float r, ImU32 colour) {
    static const float kUnit[kCrowdSides][2] = {
        {1.0f, 0.0f},        {0.7071068f, 0.7071068f},
        {0.0f, 1.0f},        {-0.7071068f, 0.7071068f},
        {-1.0f, 0.0f},       {-0.7071068f, -0.7071068f},
        {0.0f, -1.0f},       {0.7071068f, -0.7071068f}};
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    draw->PrimReserve((kCrowdSides - 2) * 3, kCrowdSides);
    // After the reserve: a list past 65,535 vertices starts a new run.
    const unsigned int first = draw->_VtxCurrentIdx;
    for (const auto& unit : kUnit) {
        draw->PrimWriteVtx(ImVec2(at.x + unit[0] * r, at.y + unit[1] * r),
                           white, colour);
    }
    for (int i = 2; i < kCrowdSides; ++i) {
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(first));
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(first + i - 1));
        draw->PrimWriteIdx(static_cast<ImDrawIdx>(first + i));
    }
}

ImU32 with_alpha(const view::Colour& colour, float alpha) {
    return IM_COL32(colour.r, colour.g, colour.b,
                    static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
}

// Qt's darker(150): the colour at two thirds of its brightness.
view::Colour darker(const view::Colour& colour) {
    return {static_cast<std::uint8_t>(colour.r * 2 / 3),
            static_cast<std::uint8_t>(colour.g * 2 / 3),
            static_cast<std::uint8_t>(colour.b * 2 / 3)};
}

void text_with_shadow(ImDrawList* draw, const ImVec2& at, ImU32 colour,
                      const char* text, float size = 0.0f) {
    ImFont* font = ImGui::GetFont();
    const float used = size > 0.0f ? size : ImGui::GetFontSize();
    draw->AddText(font, used, ImVec2(at.x + 1.0f, at.y + 1.0f), kShadow, text);
    draw->AddText(font, used, at, colour, text);
}

// A ring with four arms: where Go to Coordinates landed, and a waypoint.
void crosshair(ImDrawList* draw, const ImVec2& at, ImU32 colour) {
    constexpr float kRing = 6.0f;
    constexpr float kArm = 14.0f;
    constexpr float kPen = 2.0f;
    draw->AddCircle(at, kRing, colour, 0, kPen);
    draw->AddLine(ImVec2(at.x - kArm, at.y), ImVec2(at.x - kRing, at.y), colour,
                  kPen);
    draw->AddLine(ImVec2(at.x + kRing, at.y), ImVec2(at.x + kArm, at.y), colour,
                  kPen);
    draw->AddLine(ImVec2(at.x, at.y - kArm), ImVec2(at.x, at.y - kRing), colour,
                  kPen);
    draw->AddLine(ImVec2(at.x, at.y + kRing), ImVec2(at.x, at.y + kArm), colour,
                  kPen);
}

}  // namespace

ImVec2 Ui::on_screen(const view::Point& world) const {
    const view::Point at = session_.camera().to_screen(world.x, world.y);
    return ImVec2(map_pos_.x + static_cast<float>(at.x),
                  map_pos_.y + static_cast<float>(at.y));
}

namespace {

// The rulers' measures are the Python app's, in its pixels; here they are
// that many pixels at 100% and grow with the display's scale.
float ruler_unit() { return std::max(1.0f, ImGui::GetStyle().FontScaleDpi); }

float ruler_pixels(int measure) {
    return std::round(static_cast<float>(measure) * ruler_unit());
}

// Points to pixels, as Qt takes them on a 96 dpi display.
float ruler_font_size(const view::RulerStyle& style) {
    return static_cast<float>(style.font_points) * 96.0f / 72.0f * ruler_unit();
}

}  // namespace

void Ui::map_area(ImGuiID dockspace) {
    if (const ImGuiDockNode* node = ImGui::DockBuilderGetCentralNode(dockspace)) {
        if (node->Size.x >= 1.0f && node->Size.y >= 1.0f) {
            area_pos_ = node->Pos;
            area_size_ = node->Size;
        }
    }
    // The rulers take the top and the left of it (view::ruler_layout,
    // in whole pixels of this display); the map has the rest.
    const float taken = ruler_pixels(view::kDistanceRulerStyle.thickness) +
                        ruler_pixels(view::kDegreeRulerStyle.thickness);
    map_pos_ = ImVec2(area_pos_.x + taken, area_pos_.y + taken);
    map_size_ = ImVec2(std::max(1.0f, area_size_.x - taken),
                       std::max(1.0f, area_size_.y - taken));
    session_.camera().resize(map_size_.x, map_size_.y);
}

// -- the rulers round the map -----------------------------------------------------------

namespace {

// One ruler, in its strip. ``from`` is the strip's corner at the start of
// the ruler and furthest from the map. The strip's ground and its line
// beside the map are the window's own colours, where the Python app's
// are white and grey: a white band round the map would glare in this
// window.
void draw_ruler(ImDrawList* draw, const view::Ruler& ruler, const ImVec2& from,
                ImFont* font) {
    const view::RulerStyle& style = view::ruler_style(ruler.kind);
    const bool top = ruler.edge == view::RulerEdge::Top;
    const float unit = ruler_unit();
    const float line = std::max(1.0f, std::round(unit));
    const float across = ruler_pixels(style.thickness);
    const float along = static_cast<float>(ruler.length);
    const ImVec2 to = top ? ImVec2(from.x + along, from.y + across)
                          : ImVec2(from.x + across, from.y + along);
    const ImU32 ground = ImGui::GetColorU32(ImGuiCol_WindowBg, 1.0f) | IM_COL32_A_MASK;
    const ImU32 border = ImGui::GetColorU32(ImGuiCol_Border) | IM_COL32_A_MASK;
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);

    draw->PushClipRect(from, to, false);
    draw->AddRectFilled(from, to, ground);
    if (top) {
        draw->AddRectFilled(ImVec2(from.x, to.y - line), to, border);
    } else {
        draw->AddRectFilled(ImVec2(to.x - line, from.y), to, border);
    }

    const float size = ruler_font_size(style);
    const float ascent = font->GetFontBaked(size)->Ascent;
    const float tick_from = ruler_pixels(style.tick_from);
    const float tick_to = ruler_pixels(style.tick_to + 1);
    const float baseline = ruler_pixels(style.text_baseline);
    // Nothing of a label is left out for lying outside the strip before
    // it is turned; the strip's own clip cuts what should be cut.
    const ImVec4 everywhere(-1.0e9f, -1.0e9f, 1.0e9f, 1.0e9f);
    for (const view::RulerTick& tick : ruler.ticks) {
        const float at = static_cast<float>(tick.at);
        const char* text = tick.text.c_str();
        const char* text_end = text + tick.text.size();
        if (top) {
            draw->AddRectFilled(ImVec2(from.x + at, from.y + tick_from),
                                ImVec2(from.x + at + line, from.y + tick_to),
                                ink);
            font->RenderText(
                draw, size,
                ImVec2(from.x + static_cast<float>(std::floor(tick.text_at)),
                       from.y + baseline - ascent),
                ink, everywhere, text, text_end);
            continue;
        }
        draw->AddRectFilled(ImVec2(from.x + tick_from, from.y + at),
                            ImVec2(from.x + tick_to, from.y + at + line), ink);
        // Written upright with the start of its baseline on the place,
        // then turned a quarter turn anticlockwise about that point: it
        // reads upwards, its letters standing towards the outer side.
        const ImVec2 pivot(
            from.x + baseline,
            from.y + static_cast<float>(std::round(tick.text_at)));
        const int first = draw->VtxBuffer.Size;
        font->RenderText(draw, size, ImVec2(pivot.x, pivot.y - ascent), ink,
                         everywhere, text, text_end);
        for (int i = first; i < draw->VtxBuffer.Size; ++i) {
            ImVec2& vertex = draw->VtxBuffer[i].pos;
            const float dx = vertex.x - pivot.x;
            const float dy = vertex.y - pivot.y;
            vertex = ImVec2(pivot.x + dy, pivot.y - dx);
        }
    }
    draw->PopClipRect();
}

}  // namespace

void Ui::draw_rulers() {
    ImFont* font = ruler_font_ != nullptr ? ruler_font_ : ImGui::GetFont();
    const auto width_in = [font](const view::RulerStyle& style) {
        const float size = ruler_font_size(style);
        return [font, size](std::string_view text) -> double {
            return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(),
                                       text.data() + text.size())
                .x;
        };
    };
    const view::MapRulers rulers = view::map_rulers(
        session_.camera(), session_.scene(),
        width_in(view::kDegreeRulerStyle), width_in(view::kDistanceRulerStyle),
        [this](const view::Layer& layer, double px, double py) {
            return renderer_.data_at(layer, px, py);
        });

    // Distance outermost, degrees beside the map, a plain corner.
    // The main window's own list: with viewports, the one with no
    // argument is the current window's viewport's, which between windows
    // may be a hidden one of its own.
    ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
    const float outer = ruler_pixels(view::kDistanceRulerStyle.thickness);
    draw->AddRectFilled(area_pos_, map_pos_,
                        ImGui::GetColorU32(ImGuiCol_WindowBg, 1.0f) |
                            IM_COL32_A_MASK);
    draw_ruler(draw, rulers.top_distance, ImVec2(map_pos_.x, area_pos_.y), font);
    draw_ruler(draw, rulers.top_degrees,
               ImVec2(map_pos_.x, area_pos_.y + outer), font);
    draw_ruler(draw, rulers.left_distance, ImVec2(area_pos_.x, map_pos_.y),
               font);
    draw_ruler(draw, rulers.left_degrees,
               ImVec2(area_pos_.x + outer, map_pos_.y), font);
}

// -- the mouse --------------------------------------------------------------------------

void Ui::map_input() {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool inside = mouse.x >= map_pos_.x && mouse.y >= map_pos_.y &&
                        mouse.x < map_pos_.x + map_size_.x &&
                        mouse.y < map_pos_.y + map_size_.y;
    // Over the map and not over a panel, a menu or a dialog.
    const bool over = inside && !io.WantCaptureMouse;
    const double x = mouse.x - map_pos_.x;
    const double y = mouse.y - map_pos_.y;
    view::Modifiers mods;
    mods.shift = io.KeyShift;
    mods.ctrl = io.KeyCtrl;
    static const int kButtons[2] = {view::MouseButtons::kLeft,
                                    view::MouseButtons::kRight};
    static const ImGuiMouseButton kImGui[2] = {ImGuiMouseButton_Left,
                                               ImGuiMouseButton_Right};

    // A press belongs to the map only when it lands on it; the drag and
    // the release that follow are the map's wherever the pointer goes.
    for (int i = 0; i < 2; ++i) {
        if (over && ImGui::IsMouseClicked(kImGui[i])) {
            map_held_[i] = true;
            session_.mouse_move(x, y, mods);
            session_.mouse_press(kButtons[i], x, y, mods);
        }
    }
    const bool held = map_held_[0] || map_held_[1];
    if (over || held) {
        if (mouse.x != map_last_mouse_.x || mouse.y != map_last_mouse_.y) {
            session_.mouse_move(x, y, mods);
            map_last_mouse_ = mouse;
        }
        map_was_over_ = true;
    } else if (map_was_over_) {
        session_.mouse_leave();
        map_was_over_ = false;
        map_last_mouse_ = ImVec2(-1e9f, -1e9f);
    }
    for (int i = 0; i < 2; ++i) {
        if (map_held_[i] && ImGui::IsMouseReleased(kImGui[i])) {
            map_held_[i] = false;
            session_.mouse_release(kButtons[i], x, y, mods);
        }
    }
    if (over && io.MouseWheel != 0.0f) session_.wheel(x, y, io.MouseWheel);

    hover_track(over, held, x, y);
    if (over && !held && hover_.shown == 0) {
        // What a label says of itself, on resting over it.
        if (const LabelId id = session_.label_under_pointer()) {
            for (const Marker& marker : session_.markers()) {
                if (marker.id == id && !marker.tooltip.empty()) {
                    ImGui::SetTooltip("%s", marker.tooltip.c_str());
                    break;
                }
            }
        } else if (const std::int64_t waypoint = session_.waypoint_at(x, y)) {
            if (const Waypoint* found = session_.project().waypoint(waypoint)) {
                ImGui::SetTooltip(
                    "%s\n%s", found->name.c_str(),
                    format_lat_lon(LatLon{found->lat, found->lon}).c_str());
            }
        }
    }
    if (held && (map_held_[1] || session_.mode() == view::Mode::Pan) &&
        !session_.overlay().ruler) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    probe_values();
}

void Ui::probe_values() {
    if (!pixel_values_) return;
    const view::Readout& readout = session_.readout();
    const view::Layer* layer = session_.scene().get(readout.layer);
    if (!readout.valid || layer == nullptr || !readout.on_layer ||
        layer->missing) {
        probe_text_.clear();
        probe_colour_.reset();
        probe_shown_.reset();
        probe_wanted_.reset();
        return;
    }
    const ProbeKey key{layer->id,
                       static_cast<int>(std::floor(readout.on_layer->x)),
                       static_cast<int>(std::floor(readout.on_layer->y)),
                       layer->pixels_version};
    if (probe_shown_ == key) return;
    probe_wanted_ = key;
    // One read at a time: the pointer has usually moved on by the time a
    // value arrives, and the next read is of where it is then.
    if (probe_in_flight_) return;
    probe_in_flight_ = true;
    loader_.post(
        [this, key, path = layer->path, settings = session_.display_of(*layer)] {
            auto probe =
                raster::read_values(path, key.px + 0.5, key.py + 0.5, settings);
            session_.deliver([this, key, probe = std::move(probe)] {
                probe_in_flight_ = false;
                probe_shown_ = key;
                probe_text_ = probe ? probe->text() : std::string();
                probe_colour_ =
                    probe ? probe->colour
                          : std::optional<std::array<std::uint8_t, 3>>();
                session_.touch();
            });
        },
        true);
}

// -- what is drawn over the imagery ------------------------------------------------

void Ui::map_overlays() {
    draw_rulers();
    ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());
    const ImVec2 low = map_pos_;
    const ImVec2 high(map_pos_.x + map_size_.x, map_pos_.y + map_size_.y);
    draw->PushClipRect(low, high, true);
    const view::Camera& camera = session_.camera();
    const float text_height = ImGui::GetFontSize();

    if (session_.scene().empty()) {
        const char* hint =
            "No images yet - File > Add GeoTIFF... (Ctrl+O) or "
            "Add Directory... (Ctrl+Shift+O)";
        const ImVec2 size = ImGui::CalcTextSize(hint);
        draw->AddText(ImVec2((low.x + high.x - size.x) / 2.0f,
                             (low.y + high.y - size.y) / 2.0f),
                      ImGui::GetColorU32(ImGuiCol_TextDisabled), hint);
    }

    // -- labels ---------------------------------------------------------------
    const std::vector<Marker>& markers = session_.markers();
    const view::Rect seen =
        camera.bounds().grown(camera.scale() * 4.0 * view::Session::kMarkerPixels);
    const LabelId highlighted = session_.highlighted();
    const std::set<LabelId>& chain = session_.chain_members();
    const float radius = static_cast<float>(view::Session::kMarkerPixels) / 2.0f;
    const float pen = static_cast<float>(view::Session::kMarkerPixels) / 5.0f;
    size_t in_view = 0;
    for (const Marker& marker : markers) {
        if (seen.contains(marker.at.x, marker.at.y)) ++in_view;
    }
    const bool captions = in_view <= kCaptionLimit;
    // A crowd is drawn plainly: each marker as eight-sided discs laid one
    // on another, halo, outline, colour. Twenty thousand markers in view
    // are a texture, not shapes anyone reads, and as smoothed circles they
    // cost more than a frame.
    const bool crowd = !captions;
    for (const Marker& marker : markers) {
        if (!seen.contains(marker.at.x, marker.at.y)) continue;
        const ImVec2 at = on_screen(marker.at);
        const float alpha = marker.rejected ? 0.3f : 1.0f;
        const float r = marker.dot
                            ? radius * static_cast<float>(view::Session::kDotFactor)
                            : radius;
        const bool lit = marker.id == highlighted || chain.count(marker.id) != 0;
        if (crowd && !lit && !marker.projection && !marker.on_active) {
            if (marker.ring && !marker.dot) {
                crowd_disc(draw, at,
                           radius * static_cast<float>(
                                        view::Session::kRingFactor) +
                               static_cast<float>(view::Session::kMarkerPixels) /
                                   8.0f,
                           with_alpha(*marker.ring, alpha));
            }
            crowd_disc(draw, at, r + pen / 2.0f,
                       marker.measured
                           ? (kMeasured & 0x00FFFFFF) |
                                 (with_alpha({}, alpha) & 0xFF000000)
                           : with_alpha(darker(marker.colour), alpha));
            crowd_disc(draw, at, r - pen / 2.0f,
                       with_alpha(marker.colour, alpha * 0.8f));
            continue;
        }
        if (marker.ring && !marker.dot) {
            // Linked: its object's halo.
            draw->AddCircle(
                at, radius * static_cast<float>(view::Session::kRingFactor),
                with_alpha(*marker.ring, alpha), 0,
                static_cast<float>(view::Session::kMarkerPixels) / 4.0f);
        }
        if (marker.projection) {
            // Seen from another image of the stack: hollow.
            draw->AddCircle(at, r, with_alpha(marker.colour, alpha * 0.85f), 0,
                            pen);
        } else {
            draw->AddCircleFilled(at, r, with_alpha(marker.colour, alpha * 0.8f));
            const ImU32 outline =
                lit ? kHighlight
                    : marker.measured ? (kMeasured & 0x00FFFFFF) |
                                            (with_alpha({}, alpha) & 0xFF000000)
                                      : with_alpha(darker(marker.colour), alpha);
            draw->AddCircle(at, r, outline, 0, lit ? pen * 2.0f : pen);
        }
        if (lit && marker.projection) {
            draw->AddCircle(at, r + pen, kHighlight, 0, pen * 2.0f);
        }
        if (marker.on_active && !marker.dot) {
            // On the image a cycle is showing: corner brackets.
            const float b = radius + 5.0f;
            const float arm = 4.0f;
            const ImU32 white = IM_COL32(255, 255, 255,
                                         static_cast<int>(alpha * 230.0f));
            const ImVec2 corners[4] = {{at.x - b, at.y - b}, {at.x + b, at.y - b},
                                       {at.x + b, at.y + b}, {at.x - b, at.y + b}};
            const float sx[4] = {1.0f, -1.0f, -1.0f, 1.0f};
            const float sy[4] = {1.0f, 1.0f, -1.0f, -1.0f};
            for (int i = 0; i < 4; ++i) {
                draw->AddLine(corners[i],
                              ImVec2(corners[i].x + sx[i] * arm, corners[i].y),
                              white, 1.5f);
                draw->AddLine(corners[i],
                              ImVec2(corners[i].x, corners[i].y + sy[i] * arm),
                              white, 1.5f);
            }
        }
        if (captions && !marker.caption.empty()) {
            const float offset =
                (marker.ring ? radius * static_cast<float>(
                                            view::Session::kRingFactor)
                             : radius) +
                4.0f;
            text_with_shadow(draw,
                             ImVec2(at.x + offset, at.y - text_height / 2.0f),
                             with_alpha(marker.colour, alpha),
                             marker.caption.c_str());
        }
    }

    // -- waypoints ------------------------------------------------------------
    if (!session_.waypoints_hidden()) {
        for (const Waypoint& waypoint : session_.project().waypoints) {
            const view::Point place =
                session_.place_of(waypoint.lat, waypoint.lon);
            if (!seen.contains(place.x, place.y)) continue;
            const ImVec2 at = on_screen(place);
            crosshair(draw, at, kWaypoint);
            text_with_shadow(draw, ImVec2(at.x + 10.0f, at.y - 22.0f), kWaypoint,
                             waypoint.name.c_str());
        }
    }

    // -- gestures -------------------------------------------------------------
    const view::Overlay& overlay = session_.overlay();
    if (overlay.crosshair) crosshair(draw, on_screen(*overlay.crosshair), kCrosshair);
    if (overlay.ruler) {
        const ImVec2 from = on_screen(overlay.ruler_from);
        const ImVec2 to = on_screen(overlay.ruler_to);
        draw->AddLine(from, to, kRuler, 2.0f);
        draw->AddCircleFilled(from, 3.0f, kRuler);
        draw->AddCircleFilled(to, 3.0f, kRuler);
        // Its length, a little way past the end it is being dragged to.
        const float dx = to.x - from.x;
        const float dy = to.y - from.y;
        const float length = std::sqrt(dx * dx + dy * dy);
        const float ux = length > 0.0f ? dx / length : 1.0f;
        const float uy = length > 0.0f ? dy / length : 0.0f;
        const ImVec2 size = ImGui::CalcTextSize(overlay.ruler_text.c_str());
        ImVec2 at(to.x + ux * 12.0f, to.y + uy * 12.0f - size.y / 2.0f);
        if (ux < 0.0f) at.x -= size.x;
        text_with_shadow(draw, at, kRuler, overlay.ruler_text.c_str());
    }
    if (overlay.box) {
        const ImVec2 a(map_pos_.x + static_cast<float>(overlay.box_from.x),
                       map_pos_.y + static_cast<float>(overlay.box_from.y));
        const ImVec2 b(map_pos_.x + static_cast<float>(overlay.box_to.x),
                       map_pos_.y + static_cast<float>(overlay.box_to.y));
        const ImVec2 top_left(std::min(a.x, b.x), std::min(a.y, b.y));
        const ImVec2 bottom_right(std::max(a.x, b.x), std::max(a.y, b.y));
        draw->AddRectFilled(top_left, bottom_right, IM_COL32(255, 255, 0, 40));
        draw->AddRect(top_left, bottom_right, kHighlight, 0.0f, 0, 1.5f);
    }

    // -- a few words where the eyes are, fading ---------------------------------
    const double age = session_.notice_age();
    if (!session_.notice_text().empty() && age < 2.5) {
        const float alpha =
            age < 1.5 ? 1.0f : static_cast<float>(1.0 - (age - 1.5));
        const float size = text_height * 1.35f;
        const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(
            size, FLT_MAX, 0.0f, session_.notice_text().c_str());
        const ImVec2 at((low.x + high.x - extent.x) / 2.0f, low.y + 28.0f);
        draw->AddRectFilled(ImVec2(at.x - 14.0f, at.y - 8.0f),
                            ImVec2(at.x + extent.x + 14.0f,
                                   at.y + extent.y + 8.0f),
                            IM_COL32(20, 20, 20, static_cast<int>(alpha * 200.0f)),
                            6.0f);
        draw->AddText(ImGui::GetFont(), size, at,
                      IM_COL32(255, 255, 255, static_cast<int>(alpha * 255.0f)),
                      session_.notice_text().c_str());
    }

    // -- imagery the view shows is still being read: a turning arc ---------------
    if (renderer_.waiting() || script_spinner_) {
        const float dpi = ImGui::GetStyle().FontScaleDpi;
        const float side = 44.0f * dpi;
        const ImVec2 centre(low.x + 12.0f * dpi + side / 2.0f,
                            low.y + 12.0f * dpi + side / 2.0f);
        draw->AddCircleFilled(centre, side / 2.0f, IM_COL32(0, 0, 0, 120), 48);
        // A twelfth of a turn every 80 ms, three quarters of a ring.
        constexpr float kPi = 3.14159265f;
        const int step = script_spinner_
                             ? 1
                             : static_cast<int>(ImGui::GetTime() / 0.08) % 12;
        const float from = static_cast<float>(step) * kPi / 6.0f;
        const float to = from + 1.5f * kPi;
        const float ring = 11.0f * dpi;
        const float stroke = 4.0f * dpi;
        const ImU32 white = IM_COL32(255, 255, 255, 235);
        draw->PathArcTo(centre, ring, from, to, 32);
        draw->PathStroke(white, 0, stroke);
        for (const float end : {from, to}) {        // round ends
            draw->AddCircleFilled(ImVec2(centre.x + std::cos(end) * ring,
                                         centre.y + std::sin(end) * ring),
                                  stroke / 2.0f, white, 12);
        }
    }
    draw->PopClipRect();
}

// -- right-click menus -----------------------------------------------------------------

void Ui::map_menus() {
    if (auto request = session_.take_menu()) {
        menu_ = std::move(request);
        menu_fresh_ = true;
    }
    if (menu_fresh_ && menu_) {
        menu_fresh_ = false;
        switch (menu_->kind) {
            case MenuRequest::Kind::Label: ImGui::OpenPopup("##label_menu"); break;
            case MenuRequest::Kind::Map: ImGui::OpenPopup("##map_menu"); break;
            case MenuRequest::Kind::Waypoint:
                ImGui::OpenPopup("##waypoint_menu");
                break;
            case MenuRequest::Kind::None: menu_.reset(); break;
        }
    }
    label_menu();
    map_menu();
    waypoint_menu();
    if (auto question = session_.take_move_question()) {
        move_question_ = MoveQuestion{std::move(*question), true, true};
    }
}

void Ui::label_menu() {
    if (!ImGui::BeginPopup("##label_menu")) return;
    const LabelId id = menu_ ? menu_->label : 0;
    const auto found = session_.project().find_label(id);
    if (!found) {
        // Gone since the menu opened (an undo from the keyboard).
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const Label& label = *found.label;
    const bool linked = session_.project().object_size(label.object_id) > 1;
    ImGui::TextDisabled("#%lld  %s", static_cast<long long>(id),
                        label.class_name.c_str());
    ImGui::Separator();
    if (menu_item("Link with...")) session_.begin_link(id);
    if (menu_item("Link by Box...")) session_.begin_box_link(id);
    if (linked) {
        if (menu_item("Unlink")) session_.unlink_label(id);
        if (menu_item("Cycle This Object's Images", "Shift+O")) {
            session_.start_object_cycle(id);
        }
    }
    ImGui::Separator();
    if (menu_item("Export Object Snippets...")) {
        const std::string object_id = label.object_id;
        defer([this, object_id] { export_h5({object_id}); });
    }
    ImGui::SetItemTooltip(
        "Export the true-positive snippets for this object - every image it "
        "was labelled in, or just the ones toggled on.");
    if (menu_item("Move")) session_.begin_move(id);
    if (menu_item("Description...")) {
        prompt("Label Description", "Describe this " + label.class_name + ":",
               label.description, true, [this, id](const std::string& text) {
                   session_.set_description(id, text);
               });
    }
    if (menu_item("Group ID...")) {
        prompt("Group ID", "Shared name for this linked group:", label.group_id,
               false, [this, id](const std::string& text) {
                   session_.set_group_id(id, text);
               });
    }
    if (begin_menu("Change Class")) {
        const std::string current = label.class_name;
        std::string chosen;
        for (const std::string& name : session_.project().classes) {
            if (menu_item(name.c_str(), nullptr, name == current) &&
                name != current) {
                chosen = name;
            }
        }
        ImGui::EndMenu();
        if (!chosen.empty()) session_.set_label_class(id, chosen);
    }
    if (menu_item("Toggle Image Visibility")) session_.toggle_image_of(id);
    ImGui::Separator();
    if (menu_item("Remove Label")) session_.remove_label(id);
    ImGui::EndPopup();
}

void Ui::map_menu() {
    if (!ImGui::BeginPopup("##map_menu")) return;
    if (!menu_) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const MenuRequest request = *menu_;
    if (request.in_pixel_zone) {
        menu_item("Add waypoint here (needs a georeferenced location)",
                        nullptr, false, false);
    } else if (menu_item("Add waypoint here")) {
        double lon = 0.0, lat = 0.0;
        // A place past the map's east edge is the far side of a layer
        // across 180 degrees: one world width back.
        double x = request.world.x;
        if (x > view::kWorldEdge) x -= view::kWorldWidth;
        mercator_to_lonlat(x, request.world.y, lon, lat);
        session_.add_waypoint(lat, lon);
    }
    ImGui::Separator();
    if (menu_item("Select layers in view")) {
        session_.select_layers_in_view(true);
    }
    if (menu_item("Unselect layers outside view")) {
        session_.select_layers_in_view(false);
    }
    if (const view::Layer* layer = session_.scene().get(request.layer)) {
        ImGui::Separator();
        const std::string unselect = "Unselect layer  (" + layer->name + ")";
        if (menu_item(unselect.c_str())) {
            session_.set_layer_visible(layer->id, false);
        }
        const ImageEntry* image = session_.project().image(layer->path);
        const std::string flag = "Hard negative source  (" + layer->name + ")";
        if (menu_item(flag.c_str(), nullptr,
                            image != nullptr && image->hard_negative_source)) {
            session_.toggle_hard_negative(request.layer);
        }
    }
    ImGui::EndPopup();
}

void Ui::waypoint_menu() {
    if (!ImGui::BeginPopup("##waypoint_menu")) return;
    const std::int64_t id = menu_ ? menu_->waypoint : 0;
    const Waypoint* waypoint = session_.project().waypoint(id);
    if (waypoint == nullptr) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    ImGui::TextDisabled("%s", waypoint->name.c_str());
    ImGui::Separator();
    if (menu_item("Go to Waypoint")) session_.go_to_waypoint(id);
    if (menu_item("Rename Waypoint...")) {
        prompt("Rename Waypoint", "Name:", waypoint->name, false,
               [this, id](const std::string& name) {
                   session_.rename_waypoint(id, name);
               });
    }
    ImGui::Separator();
    if (menu_item("Remove Waypoint")) session_.remove_waypoint(id);
    ImGui::EndPopup();
}

}  // namespace geolabeller::app
