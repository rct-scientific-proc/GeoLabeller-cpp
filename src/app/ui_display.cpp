#include "app/ui.h"

// View > Display Settings...: how one group's imagery is drawn. One band
// as grey or a band each for red, green and blue; for 16-bit and
// floating-point imagery, which values are drawn black and white; and
// brightness, contrast and gamma for each channel, over a histogram of
// its band with the curve the sliders make.
//
// Every change shows on the map as it is made. OK keeps what is showing;
// Cancel, Escape or closing the window puts back what the group had when
// it opened. Display only: exports read the raw bands.
//
// What the window says about the imagery - how many bands, a colour
// table, the sampled values, the histograms - is read from one of the
// group's images on a worker, never on the window's thread.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <tuple>

#include "app/ui_parts.h"
#include "core/debug_log.h"
#include "core/paths.h"
#include "raster/display_read.h"
#include "raster/source.h"
#include "raster/stretch.h"

namespace geolabeller::app {

namespace {

constexpr const char* kChannelNames[3] = {"Red", "Green", "Blue"};
// The Python app's channel colours; the grey is lighter than its, to show
// on a dark window.
constexpr ImU32 kChannelFill[3] = {IM_COL32(192, 57, 43, 150),
                                   IM_COL32(39, 174, 96, 150),
                                   IM_COL32(46, 111, 209, 170)};
constexpr ImU32 kGrayFill = IM_COL32(170, 170, 170, 110);
constexpr int kBrightness[2] = {-100, 100};
constexpr int kContrast[2] = {-100, 100};
constexpr double kGamma[2] = {0.2, 5.0};
constexpr double kPercentiles[2] = {2.0, 98.0};

// The gamma slider is logarithmic: -100..100 is 0.2..5.0, 0 is 1.0.
int gamma_to_slider(double gamma) {
    return static_cast<int>(std::lround(
        100.0 * std::log(std::max(gamma, 1e-6)) / std::log(kGamma[1])));
}

double slider_to_gamma(int value) {
    return std::round(std::pow(kGamma[1], value / 100.0) * 100.0) / 100.0;
}

// The window being drawn, kept whole inside the main one wherever it
// fits: this one is wider than the map of a small window, and opened with
// its buttons past the edge.
void keep_inside_main_window() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImVec2 at = ImGui::GetWindowPos();
    const ImVec2 low = viewport->WorkPos;
    const ImVec2 high(low.x + viewport->WorkSize.x - size.x,
                      low.y + viewport->WorkSize.y - size.y);
    const ImVec2 kept(std::max(low.x, std::min(at.x, high.x)),
                      std::max(low.y, std::min(at.y, high.y)));
    if (kept.x != at.x || kept.y != at.y) ImGui::SetWindowPos(kept);
}

// A step to suit the number shown, for a box of values of any size.
double step_for(double value) {
    const double size = std::fabs(value);
    if (size < 1e-9) return 0.1;
    return std::pow(10.0, std::floor(std::log10(size)) - 1.0);
}

bool holds(const std::vector<int>& bands, int band) {
    return std::find(bands.begin(), bands.end(), band) != bands.end();
}

// What a worker read of the group's image.
struct Facts {
    bool read = false;
    int band_count = 3;
    std::vector<int> palette_bands;
    std::vector<raster::LegendEntry> legend;
    std::optional<raster::SampledValues> values;
};

}  // namespace

// -- opening ------------------------------------------------------------------------

void Ui::display_settings(const std::string& group) {
    if (group.empty()) {
        message("Display Settings",
                "Select a group in the layer panel (or one of its images) "
                "first. Display settings belong to a group.");
        return;
    }
    const DisplayByGroup& all = session_.project().display_settings;
    Display display;
    display.group = group;
    display.epoch = session_.project_epoch();
    const std::uint64_t ticket = display.ticket = ++display_tickets_;
    if (const auto own = all.find(group); own != all.end()) {
        display.own = own->second;
    }
    display.original = resolve(all, group);
    display.reference = session_.group_reference(group);
    display_ = std::move(display);
    if (display_->reference.empty()) {
        // Nothing to read: still a window to set the group's settings in.
        display_load(display_->original);
        return;
    }
    display_->reading = true;
    loader_.post(
        [this, ticket, path = display_->reference] {
            auto facts = std::make_shared<Facts>();
            std::string error;
            try {
                if (raster::Source* source =
                        raster::thread_source(path, &error)) {
                    facts->band_count = std::max(1, source->bands());
                    for (int band = 1; band <= facts->band_count; ++band) {
                        if (raster::colour_table(*source, band)) {
                            facts->palette_bands.push_back(band);
                        }
                    }
                    if (!facts->palette_bands.empty()) {
                        facts->legend = raster::colour_table_legend(
                            *source, facts->palette_bands.front());
                    }
                    // What its values look like, for the stretch's boxes
                    // to say - from the sample the stretch is read off.
                    facts->values = raster::sampled_values(*source);
                    facts->read = true;
                }
            } catch (const std::exception& problem) {
                error = problem.what();
            }
            if (!facts->read) {
                debug("Display Settings: cannot read " + path + ": " + error);
            }
            session_.deliver([this, ticket, facts] {
                if (!display_ || display_->ticket != ticket) return;
                Display& open = *display_;
                open.reading = false;
                if (facts->read) {
                    open.band_count = facts->band_count;
                    open.palette_bands = facts->palette_bands;
                    open.legend = facts->legend;
                    open.values = facts->values;
                } else {
                    open.reference.clear();     // still editable
                }
                display_load(open.original);
                session_.touch();
            });
        },
        true);
}

bool Ui::display_reading() const {
    if (!display_) return false;
    if (display_->reading) return true;
    for (const auto& [key, histogram] : display_->histograms) {
        if (!histogram.ready) return true;
    }
    return false;
}

// -- the settings in the controls -------------------------------------------------------

std::pair<double, double> Ui::display_suggested_range() const {
    // 0 to 1 for imagery that is a fraction already, else what was
    // sampled, else 0 to 1 for want of anything better.
    if (display_->values) return display_->values->suggested_range();
    return {0.0, 1.0};
}

void Ui::display_load(const DisplaySettings& settings) {
    Display& display = *display_;
    display.single = settings.mode == DisplaySettings::Mode::Single;
    display.band = settings.source_bands(display.band_count)[0];
    DisplaySettings colour;
    colour.bands = settings.bands;
    display.rgb = colour.source_bands(display.band_count);
    display.adjust = settings.channels;
    // One channel in sight: hiding it would blank the image.
    if (display.single) display.adjust[0].hidden = false;
    // The stretch. The kind not in use shows what it would be if picked:
    // the default percentiles, or the range the imagery suggests.
    display.stretch = settings.stretch;
    display.by_range = settings.stretch.kind == Stretch::Kind::Range;
    if (display.by_range) {
        display.range = {settings.stretch.low, settings.stretch.high};
        display.percentiles = {kPercentiles[0], kPercentiles[1]};
    } else {
        display.percentiles = {settings.stretch.low, settings.stretch.high};
        const auto [low, high] = display_suggested_range();
        display.range = {low, high};
    }
    display.range_shown = display.range;
    display.percentiles_shown = display.percentiles;
    display.palette = !(settings.palette && !*settings.palette);
}

Stretch Ui::display_stretch() {
    // A window that is no window yet - high not above low - keeps the
    // last one that was.
    Display& display = *display_;
    const std::array<double, 2>& box =
        display.by_range ? display.range : display.percentiles;
    if (box[1] > box[0]) {
        Stretch stretch;
        stretch.kind = display.by_range ? Stretch::Kind::Range
                                        : Stretch::Kind::Percentile;
        stretch.low = box[0];
        stretch.high = box[1];
        display.stretch = stretch.clamped();
    }
    return display.stretch;
}

bool Ui::display_palette_in_use() const {
    const Display& display = *display_;
    if (display.palette_bands.empty() || !display.palette) return false;
    if (display.single) return holds(display.palette_bands, display.band);
    return display.band_count == 1 && holds(display.palette_bands, 1);
}

DisplaySettings Ui::display_now() {
    Display& display = *display_;
    DisplaySettings settings;
    settings.stretch = display_stretch();
    // What the tick says; what the settings had when the imagery offers
    // no table to tick.
    if (display.palette_bands.empty()) {
        settings.palette = display.original.palette;
    } else if (!display.palette) {
        settings.palette = false;
    }
    if (display.single) {
        settings.mode = DisplaySettings::Mode::Single;
        settings.band = display.band;
        settings.channels[0] = display.adjust[0];
        return settings;
    }
    settings.mode = DisplaySettings::Mode::Rgb;
    if (display.rgb != DisplaySettings{}.source_bands(display.band_count)) {
        settings.bands = display.rgb;
    }
    settings.channels = display.adjust;
    return settings;
}

// -- the histograms -------------------------------------------------------------------

const Ui::Display::Histogram* Ui::display_histogram(int band) {
    Display& display = *display_;
    if (display.reference.empty()) return nullptr;
    const Stretch stretch = display.stretch;
    const Display::HistogramKey key{band, static_cast<int>(stretch.kind),
                                    stretch.low, stretch.high};
    auto found = display.histograms.find(key);
    if (found != display.histograms.end()) return &found->second;
    found = display.histograms.emplace(key, Display::Histogram{}).first;
    loader_.post(
        [this, key, band, stretch, ticket = display.ticket,
         path = display.reference] {
            auto counts = std::make_shared<std::array<double, 256>>();
            bool read = false;
            try {
                if (raster::Source* source = raster::thread_source(path)) {
                    // Of display values, which the stretch makes.
                    const auto scaling =
                        raster::cached_band_scaling(*source, stretch);
                    *counts =
                        raster::band_histogram(*source, band, scaling.get());
                    read = true;
                }
            } catch (const std::exception& problem) {
                debug(std::string("Display Settings: no histogram: ") +
                      problem.what());
            }
            session_.deliver([this, key, ticket, counts, read] {
                if (!display_ || display_->ticket != ticket) return;
                Display::Histogram& histogram = display_->histograms[key];
                histogram.ready = true;
                histogram.read = read;
                histogram.counts = *counts;
                session_.touch();
            });
        },
        true);
    return &found->second;
}

void Ui::display_auto(int index) {
    Display& display = *display_;
    // A hidden channel stays hidden: Auto All must not bring it back.
    if (display.adjust[static_cast<size_t>(index)].hidden) return;
    const int band =
        display.single ? display.band : display.rgb[static_cast<size_t>(index)];
    const Display::Histogram* histogram = display_histogram(band);
    if (histogram == nullptr || !histogram->ready || !histogram->read) return;
    display.adjust[static_cast<size_t>(index)] = auto_adjust(histogram->counts);
}

void Ui::display_auto_all() {
    const int channels = display_->single ? 1 : 3;
    for (int index = 0; index < channels; ++index) display_auto(index);
}

void Ui::display_finish(bool keep) {
    if (!display_) return;
    const Display& display = *display_;
    if (display.epoch == session_.project_epoch()) {
        if (keep && !display.reading) {
            session_.set_group_display(display.group, display_now());
        } else {
            // Exactly what the group had, or no entry of its own.
            session_.set_group_display(display.group, display.own, true);
        }
    }
    display_.reset();
}

// -- drawing ---------------------------------------------------------------------------

bool Ui::draw_display_channel(int index, float width) {
    Display& display = *display_;
    ChannelAdjust& adjust = display.adjust[static_cast<size_t>(index)];
    const bool single = display.single;
    const ImGuiStyle& style = ImGui::GetStyle();
    bool changed = false;
    ImGui::PushID(index);
    ImGui::BeginChild("##channel", ImVec2(width, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::TextUnformatted(single ? "Gray" : kChannelNames[index]);

    // The band's display values as a filled curve - log-scaled, so a dim
    // picture on a dark ground still shows its shape - and the channel's
    // lookup table drawn over it.
    const int band =
        single ? display.band : display.rgb[static_cast<size_t>(index)];
    const Display::Histogram* histogram = display_histogram(band);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x,
                      ImGui::GetFontSize() * 4.0f);
    ImGui::Dummy(size);
    const ImVec2 far_corner(corner.x + size.x, corner.y + size.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(corner, far_corner, IM_COL32(18, 18, 18, 255));
    const float left = corner.x + 1.0f;
    const float bottom = far_corner.y - 1.0f;
    const float span_x = size.x - 2.0f;
    const float span_y = size.y - 2.0f;
    const bool drawn = histogram != nullptr && histogram->ready &&
                       histogram->read;
    if (drawn) {
        std::array<float, 256> heights{};
        float tallest = 0.0f;
        for (size_t value = 0; value < 256; ++value) {
            heights[value] =
                static_cast<float>(std::log1p(histogram->counts[value]));
            tallest = std::max(tallest, heights[value]);
        }
        if (tallest > 0.0f) {
            const ImU32 fill = single ? kGrayFill : kChannelFill[index];
            // Strips side by side: smoothed edges would show as seams.
            const ImDrawListFlags flags = draw->Flags;
            draw->Flags &= ~ImDrawListFlags_AntiAliasedFill;
            for (size_t value = 0; value + 1 < 256; ++value) {
                const float x0 = left + span_x * static_cast<float>(value) / 255.0f;
                const float x1 =
                    left + span_x * static_cast<float>(value + 1) / 255.0f;
                const float y0 = bottom - span_y * heights[value] / tallest;
                const float y1 = bottom - span_y * heights[value + 1] / tallest;
                draw->AddQuadFilled(ImVec2(x0, bottom), ImVec2(x0, y0),
                                    ImVec2(x1, y1), ImVec2(x1, bottom), fill);
            }
            draw->Flags = flags;
        }
    } else {
        const char* text = histogram == nullptr || histogram->ready
                               ? "No image loaded"
                               : "Reading...";
        const ImVec2 extent = ImGui::CalcTextSize(text);
        draw->AddText(ImVec2((corner.x + far_corner.x - extent.x) * 0.5f,
                             (corner.y + far_corner.y - extent.y) * 0.5f),
                      ImGui::GetColorU32(ImGuiCol_TextDisabled), text);
    }
    {
        const std::array<std::uint8_t, 256> table = adjust.table();
        std::array<ImVec2, 256> line;
        for (size_t value = 0; value < 256; ++value) {
            line[value] =
                ImVec2(left + span_x * static_cast<float>(value) / 255.0f,
                       bottom - span_y * static_cast<float>(table[value]) / 255.0f);
        }
        draw->AddPolyline(line.data(), 256, ImGui::GetColorU32(ImGuiCol_Text),
                          ImDrawFlags_None, 1.0f);
    }
    draw->AddRect(corner, far_corner, ImGui::GetColorU32(ImGuiCol_Border));

    // A slider and a box for each of the three.
    const float label = ImGui::CalcTextSize("Brightness").x + style.ItemSpacing.x;
    const float box = ImGui::GetFontSize() * 5.5f;
    const float slider = std::max(
        ImGui::GetFontSize() * 3.0f,
        ImGui::GetContentRegionAvail().x - label - box - style.ItemSpacing.x);
    const auto whole_row = [&](const char* name, int* value, const int* range) {
        ImGui::PushID(name);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(name);
        ImGui::SameLine(label + style.WindowPadding.x);
        ImGui::SetNextItemWidth(slider);
        bool moved = ImGui::SliderInt("##slider", value, range[0], range[1], "");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(box);
        moved |= ImGui::InputInt("##box", value, 1, 10);
        *value = std::clamp(*value, range[0], range[1]);
        ImGui::PopID();
        return moved;
    };
    ImGui::BeginDisabled(adjust.hidden);
    changed |= whole_row("Brightness", &adjust.brightness, kBrightness);
    changed |= whole_row("Contrast", &adjust.contrast, kContrast);
    {
        ImGui::PushID("Gamma");
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Gamma");
        ImGui::SameLine(label + style.WindowPadding.x);
        ImGui::SetNextItemWidth(slider);
        int place = gamma_to_slider(adjust.gamma);
        if (ImGui::SliderInt("##slider", &place, -100, 100, "")) {
            adjust.gamma = slider_to_gamma(place);
            changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(box);
        if (ImGui::InputDouble("##box", &adjust.gamma, 0.05, 0.5, "%.2f")) {
            changed = true;
        }
        adjust.gamma = std::clamp(std::round(adjust.gamma * 100.0) / 100.0,
                                  kGamma[0], kGamma[1]);
        ImGui::PopID();
    }
    ImGui::EndDisabled();

    // Hide, Auto, Reset.
    const float auto_width =
        ImGui::CalcTextSize("Auto").x + style.FramePadding.x * 2.0f;
    const float reset_width =
        ImGui::CalcTextSize("Reset").x + style.FramePadding.x * 2.0f;
    if (!single) {
        if (ImGui::Checkbox("Hide this channel", &adjust.hidden)) changed = true;
        ImGui::SetItemTooltip(
            "Draw this channel as black, exactly - its band leaves the "
            "picture. The sliders are kept for when it comes back.");
        ImGui::SameLine();
    }
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0f, ImGui::GetContentRegionAvail().x -
                                            auto_width - reset_width -
                                            style.ItemSpacing.x));
    ImGui::BeginDisabled(adjust.hidden || !drawn);
    if (ImGui::Button("Auto")) {
        display_auto(index);
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(
        "Spread this band's 2-98 percentile range of values over the full "
        "range from black to white");
    ImGui::SameLine();
    if (ImGui::Button("Reset")) {
        adjust = ChannelAdjust{};
        changed = true;
    }
    ImGui::SetItemTooltip("Brightness 0, contrast 0, gamma 1");
    ImGui::EndChild();
    ImGui::PopID();
    return changed;
}

void Ui::draw_display() {
    if (!display_) return;
    if (display_->epoch != session_.project_epoch()) {
        // The project was replaced: the window edited the old one.
        display_.reset();
        return;
    }
    Display& display = *display_;
    const ImGuiStyle& style = ImGui::GetStyle();
    bool open = true;
    ImGui::SetNextWindowPos(ImVec2(map_pos_.x + 24.0f, map_pos_.y + 24.0f),
                            ImGuiCond_Appearing);
    const std::string title =
        "Display Settings - " + display.group + "###display_settings";
    if (!ImGui::Begin(title.c_str(), &open,
                      ImGuiWindowFlags_AlwaysAutoResize |
                          ImGuiWindowFlags_NoDocking |
                          ImGuiWindowFlags_NoCollapse |
                          ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::End();
        if (!open) display_finish(false);
        return;
    }
    keep_inside_main_window();
    const float panel = ImGui::GetFontSize() * 18.0f;
    const float width = panel * 3.0f + style.ItemSpacing.x * 2.0f;
    const bool cancelled =
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::IsAnyItemActive() && escape_pressed();

    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(
        ("Group " + display.group +
         " and its sub-groups, unless one has its own settings. Changes show "
         "as you make them.")
            .c_str());
    ImGui::TextUnformatted("Display only: exports keep the raw pixels.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    if (display.reading) {
        // Its bands and values are being read; the controls follow.
        ImGui::TextDisabled(
            "Reading %s...",
            to_utf8(from_utf8(display.reference).filename()).c_str());
        ImGui::Dummy(ImVec2(width, 0.0f));
        const bool stop = ImGui::Button("Cancel", button_size());
        ImGui::End();
        if (stop || cancelled || !open) display_finish(false);
        return;
    }

    bool changed = false;
    const float narrow = ImGui::GetFontSize() * 5.5f;

    if (ImGui::BeginTable("##top", 2, ImGuiTableFlags_SizingFixedFit,
                          ImVec2(width, 0.0f))) {
        ImGui::TableSetupColumn("##name", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Show");
        ImGui::TableNextColumn();
        static const char* kModes[2] = {"One band as grayscale",
                                        "A band for red, green and blue"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
        int mode = display.single ? 0 : 1;
        if (ImGui::Combo("##mode", &mode, kModes, 2)) {
            display.single = mode == 0;
            if (display.single) display.adjust[0].hidden = false;
            changed = true;
        }

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Bands");
        ImGui::TableNextColumn();
        const auto band_box = [&](const char* id, int* band) {
            ImGui::SetNextItemWidth(narrow);
            const bool set = ImGui::InputInt(id, band, 1, 1);
            *band = std::clamp(*band, 1, display.band_count);
            return set;
        };
        if (display.single) {
            changed |= band_box("##band", &display.band);
        } else {
            for (int i = 0; i < 3; ++i) {
                if (i > 0) ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(kChannelNames[i]);
                ImGui::SameLine();
                ImGui::PushID(i);
                changed |= band_box("##band", &display.rgb[static_cast<size_t>(i)]);
                ImGui::PopID();
            }
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("of %d", display.band_count);

        if (!display.palette_bands.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Colour table");
            ImGui::TableNextColumn();
            changed |= ImGui::Checkbox(
                "Draw through the file's own colour table", &display.palette);
            ImGui::SetItemTooltip(
                "The file names a colour for each pixel value - a palette, as\n"
                "a classified raster or an indexed-colour image carries, and\n"
                "as QGIS draws it. Ticked, the band is drawn in those colours\n"
                "and the stretch does not apply; unticked, as grey values.");
        }
        if (!display.palette_bands.empty() && !display.legend.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("Legend");
            ImGui::TableNextColumn();
            // A square in each value's colour, the value, its share.
            const bool in_use = display_palette_in_use();
            const float side = ImGui::GetFontSize() * 0.8f;
            const float room = ImGui::GetContentRegionAvail().x;
            float used = 0.0f;
            ImDrawList* draw = ImGui::GetWindowDrawList();
            ImGui::BeginGroup();
            ImGui::BeginDisabled(!in_use);
            for (const raster::LegendEntry& entry : display.legend) {
                char share[16];
                if (entry.share >= 0.005) {
                    std::snprintf(share, sizeof(share), "%.0f",
                                  100.0 * entry.share);
                } else {
                    std::snprintf(share, sizeof(share), "<1");
                }
                const std::string text = std::to_string(entry.value) + " (" +
                                         share + " %)";
                const float item = side + style.ItemInnerSpacing.x +
                                   ImGui::CalcTextSize(text.c_str()).x;
                if (used > 0.0f && used + style.ItemSpacing.x * 2.0f + item <= room) {
                    ImGui::SameLine(0.0f, style.ItemSpacing.x * 2.0f);
                    used += style.ItemSpacing.x * 2.0f;
                } else {
                    used = 0.0f;
                }
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float drop = (ImGui::GetFontSize() - side) * 0.5f;
                draw->AddRectFilled(
                    ImVec2(at.x, at.y + drop),
                    ImVec2(at.x + side, at.y + drop + side),
                    IM_COL32(entry.colour[0], entry.colour[1], entry.colour[2],
                             in_use ? 255 : 110));
                ImGui::Dummy(ImVec2(side, ImGui::GetFontSize()));
                ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
                ImGui::TextUnformatted(text.c_str());
                used += item;
            }
            ImGui::EndDisabled();
            ImGui::EndGroup();
            ImGui::SetItemTooltip(
                "The values the imagery holds, each with its colour from the "
                "table and its share of the pixels, from a sampled read.");
        }
        ImGui::EndTable();
    }

    // The stretch: which values are drawn black and white, for imagery
    // that is not 8-bit already (that is drawn as stored). Through a
    // colour table it has nothing to do.
    ImGui::SeparatorText("Values drawn black to white");
    const bool in_use = display_palette_in_use();
    const bool editable = !display.values || !display.values->is_bytes;
    bool box_active = false;
    ImGui::BeginDisabled(in_use);
    ImGui::BeginDisabled(!editable);
    if (ImGui::BeginTable("##stretch", 6, ImGuiTableFlags_SizingFixedFit)) {
        const float number = ImGui::GetFontSize() * 7.5f;
        int kind = display.by_range ? 1 : 0;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::RadioButton("Percentiles", &kind, 0)) changed = true;
        ImGui::SetItemTooltip(
            "Each band's values between these percentiles of its own run from "
            "black to white; what lies outside clips. 2 to 98 is the default: "
            "the darkest 2%% black, the brightest 2%% white.");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(number);
        ImGui::InputDouble("##pct_low", &display.percentiles_shown[0], 0.5, 5.0,
                           "%.1f");
        box_active |= ImGui::IsItemActive();
        display.percentiles_shown[0] =
            std::clamp(display.percentiles_shown[0], 0.0, 99.9);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("to");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(number);
        ImGui::InputDouble("##pct_high", &display.percentiles_shown[1], 0.5, 5.0,
                           "%.1f");
        box_active |= ImGui::IsItemActive();
        display.percentiles_shown[1] =
            std::clamp(display.percentiles_shown[1], 0.1, 100.0);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("of each band's values");

        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (ImGui::RadioButton("Values", &kind, 1)) changed = true;
        ImGui::SetItemTooltip(
            "These values are drawn black and white, the same for every band; "
            "what lies outside clips. For imagery that is already a fraction, "
            "0 to 1 draws it as stored: times 255.");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(number);
        ImGui::InputDouble("##range_low", &display.range_shown[0],
                           step_for(display.range_shown[0]), 0.0, "%.4f");
        box_active |= ImGui::IsItemActive();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("to");
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(number);
        ImGui::InputDouble("##range_high", &display.range_shown[1],
                           step_for(display.range_shown[1]), 0.0, "%.4f");
        box_active |= ImGui::IsItemActive();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("for every band");
        ImGui::TableNextColumn();
        if (ImGui::Button("Sampled range")) {
            const auto [low, high] = display_suggested_range();
            display.range_shown = {low, high};
            kind = 1;
            changed = true;
        }
        ImGui::SetItemTooltip(
            "The lowest and highest values sampled from the group's imagery "
            "- or 0 and 1 when they all lie within it.");
        display.by_range = kind == 1;
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
    // A change here reads the imagery again, and a half-typed number is
    // not one: Enter, an arrow or leaving the box is.
    if (!box_active && (display.range_shown != display.range ||
                        display.percentiles_shown != display.percentiles)) {
        display.range = display.range_shown;
        display.percentiles = display.percentiles_shown;
        changed = true;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    if (display.values) {
        ImGui::TextUnformatted(display.values->describe().c_str());
    } else {
        ImGui::TextUnformatted(
            "No image of this group could be read. The stretch applies to "
            "16-bit and floating-point imagery.");
    }
    ImGui::PopTextWrapPos();
    ImGui::EndDisabled();
    ImGui::Spacing();

    // Brightness, contrast and gamma, a channel each.
    display_stretch();      // the histograms are of what it makes
    if (display.single) {
        changed |= draw_display_channel(0, width);
    } else {
        for (int index = 0; index < 3; ++index) {
            if (index > 0) ImGui::SameLine();
            changed |= draw_display_channel(index, panel);
        }
    }

    ImGui::Spacing();
    bool keep = false;
    bool drop = false;
    if (ImGui::Button("Auto All")) {
        display_auto_all();
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset All")) {
        display_load(DisplaySettings{});
        changed = true;
    }
    ImGui::SetItemTooltip("Back to how the app draws imagery by default");
    const ImVec2 button = button_size();
    ImGui::SameLine(style.WindowPadding.x + width - button.x * 2.0f -
                    style.ItemSpacing.x);
    if (ImGui::Button("OK", button)) keep = true;
    ImGui::SameLine();
    if (ImGui::Button("Cancel", button)) drop = true;
    ImGui::End();

    if (changed) session_.set_group_display(display.group, display_now());
    if (keep) {
        display_finish(true);
    } else if (drop || cancelled || !open) {
        display_finish(false);
    }
}

// -- for a test picture -------------------------------------------------------------------

bool Ui::display_command(const std::string& rest) {
    if (!display_ || display_->reading) return false;
    Display& display = *display_;
    // The numbers after the word: "adjust:0,20,35,1.6".
    std::vector<double> numbers;
    for (size_t at = rest.find(':'); at != std::string::npos;
         at = rest.find(',', at + 1)) {
        char* stop = nullptr;
        const char* from = rest.c_str() + at + 1;
        const double value = std::strtod(from, &stop);
        if (stop != from) numbers.push_back(value);
    }
    const auto number = [&](size_t at) {
        return at < numbers.size() ? numbers[at] : 0.0;
    };
    const auto whole = [&](size_t at) {
        return static_cast<int>(std::lround(number(at)));
    };
    const auto starts = [&](const char* word) {
        return rest.rfind(word, 0) == 0;
    };
    if (rest == "ok" || rest == "cancel") {
        display_finish(rest == "ok");
        return true;
    }
    if (rest == "single" || rest == "rgb") {
        display.single = rest == "single";
        if (display.single) display.adjust[0].hidden = false;
    } else if (starts("bands:") && numbers.size() >= 3) {
        for (size_t i = 0; i < 3; ++i) {
            display.rgb[i] =
                std::clamp(whole(i), 1, display.band_count);
        }
    } else if (starts("band:") && !numbers.empty()) {
        display.band = std::clamp(whole(0), 1, display.band_count);
    } else if (rest == "auto") {
        display_stretch();
        display_auto_all();
    } else if (rest == "resetall") {
        display_load(DisplaySettings{});
    } else if (rest == "sampled") {
        const auto [low, high] = display_suggested_range();
        display.range = display.range_shown = {low, high};
        display.by_range = true;
    } else if (starts("percentiles:") && numbers.size() >= 2) {
        display.percentiles = display.percentiles_shown = {number(0), number(1)};
        display.by_range = false;
    } else if (starts("values:") && numbers.size() >= 2) {
        display.range = display.range_shown = {number(0), number(1)};
        display.by_range = true;
    } else if (rest == "palette:on" || rest == "palette:off") {
        display.palette = rest == "palette:on";
    } else if (starts("adjust:") && numbers.size() >= 4) {
        // adjust:<channel>,<brightness>,<contrast>,<gamma>
        const int index = std::clamp(whole(0), 0, 2);
        ChannelAdjust adjust = display.adjust[static_cast<size_t>(index)];
        adjust.brightness = whole(1);
        adjust.contrast = whole(2);
        adjust.gamma = number(3);
        display.adjust[static_cast<size_t>(index)] = adjust.clamped();
    } else if (starts("hide:") && !numbers.empty()) {
        const int index = std::clamp(whole(0), 0, 2);
        bool& hidden = display.adjust[static_cast<size_t>(index)].hidden;
        hidden = !hidden;
    } else {
        return false;
    }
    session_.set_group_display(display.group, display_now());
    return true;
}

}  // namespace geolabeller::app
