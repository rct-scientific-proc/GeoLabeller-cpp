#include "app/learn_results_window.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>

#include <imgui.h>

namespace geolabeller::app {

namespace {

ImU32 rgb(const std::array<std::uint8_t, 3>& colour) {
    return IM_COL32(colour[0], colour[1], colour[2], 255);
}

}  // namespace

void LearnResultsWindow::show() {
    open_ = true;
    raise_ = true;
}

// -- while it runs ----------------------------------------------------------------------------

void LearnResultsWindow::start(const std::string& title) {
    started_ = std::chrono::steady_clock::now();
    phase_ = title + "...";
    busy_ = true;                   // busy until a count comes
    elapsed_ = "0 s";
    stop_enabled_ = true;
}

void LearnResultsWindow::progress(const std::string& text, std::int64_t done,
                                  std::int64_t total) {
    phase_ = text;
    if (total > 0) {
        busy_ = false;
        total_ = total;
        done_ = std::min(done, total);
    } else {
        busy_ = true;
    }
}

void LearnResultsWindow::stopping() {
    phase_ = "Stopping...";
    stop_enabled_ = false;
}

void LearnResultsWindow::tick() {
    if (!started_) return;
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - *started_).count();
    char text[32];
    std::snprintf(text, sizeof text, "%.0f s", seconds);
    elapsed_ = text;
}

void LearnResultsWindow::done_running() {
    tick();
    started_.reset();
    stop_enabled_ = false;
}

// -- what came of it ------------------------------------------------------------------------

void LearnResultsWindow::finished(const learn::TrainingReport* report,
                                  const learn::KeyedSuggestions& suggestions,
                                  double threshold, const std::string& text) {
    done_running();
    busy_ = false;
    total_ = 1;
    done_ = 1;
    phase_ = text.empty() ? std::string("Done.") : text;
    if (report != nullptr) set_report(*report);
    set_suggestions(suggestions, threshold);
}

void LearnResultsWindow::failed(const std::string& text) {
    done_running();
    busy_ = false;
    total_ = 1;
    done_ = 0;
    phase_ = text;
}

void LearnResultsWindow::set_report(const learn::TrainingReport& report) {
    summary_ = report.summary();
    rows_ = learn::results_table(report);
    confusion_ = learn::confusion_table(report);
    history_ = report.history;
}

void LearnResultsWindow::set_suggestions(const learn::KeyedSuggestions& suggestions,
                                         double threshold) {
    suggestions_ = suggestions;
    threshold_ = threshold;
    threshold_text_ = learn::threshold_line(suggestions_, threshold_);
}

void LearnResultsWindow::set_threshold(double threshold) {
    if (threshold == threshold_) return;
    set_suggestions(suggestions_, threshold);
}

// -- drawing ------------------------------------------------------------------------------------

void LearnResultsWindow::frame() {
    if (!open_) return;
    tick();
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const ImGuiViewport* main = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(760.0f * unit, main->Size.x * 0.9f),
                                    std::min(620.0f * unit, main->Size.y * 0.9f)),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(main->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    ImGuiWindowClass own;
    own.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    ImGui::SetNextWindowClass(&own);
    if (raise_) {
        ImGui::SetNextWindowFocus();
        raise_ = false;
    }
    bool keep = true;
    const std::string title = std::string(kTitle) + "###learn-results";
    if (ImGui::Begin(title.c_str(), &keep,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        const ImGuiStyle& style = ImGui::GetStyle();
        // The phase, wrapping; the time gone and Stop at the right.
        const float stop_width = ImGui::CalcTextSize("Stop").x + style.FramePadding.x * 2.0f;
        const float elapsed_width = ImGui::CalcTextSize("00000 s").x;
        const float right = elapsed_width + stop_width + style.ItemSpacing.x * 2.0f;
        const float start_x = ImGui::GetCursorPosX();
        const float width = ImGui::GetContentRegionAvail().x;
        ImGui::AlignTextToFramePadding();
        ImGui::PushTextWrapPos(start_x + std::max(40.0f, width - right));
        ImGui::TextUnformatted(phase_.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SameLine(start_x + std::max(40.0f, width - right) + style.ItemSpacing.x);
        ImGui::TextUnformatted(elapsed_.c_str());
        ImGui::SameLine(start_x + width - stop_width);
        ImGui::BeginDisabled(!stop_enabled_);
        if (ImGui::Button("Stop")) {
            stopping();
            if (on_stop) on_stop();
        }
        ImGui::EndDisabled();

        const float fraction =
            busy_ ? -1.0f * static_cast<float>(ImGui::GetTime())
                  : static_cast<float>(done_) / static_cast<float>(std::max<std::int64_t>(1, total_));
        ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, ImGui::GetFrameHeight() * 0.7f), "");

        if (!summary_.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(summary_.c_str());
            ImGui::PopTextWrapPos();
        }

        // The tables: per class (three parts of five), the confusion matrix.
        const float line = ImGui::GetTextLineHeightWithSpacing();
        const float threshold_height = line * 2.0f;
        const float avail = ImGui::GetContentRegionAvail().y;
        const float curve_min = static_cast<float>(learn::kCurveMinHeight) * unit;
        const float tables_height = std::max(
            line * 4.0f, std::min(line * (static_cast<float>(rows_.size()) + 2.5f),
                                  avail - curve_min - threshold_height - style.ItemSpacing.y * 3.0f));
        const float tables_width = ImGui::GetContentRegionAvail().x;
        const float left_width = (tables_width - style.ItemSpacing.x) * 0.6f;
        const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchSame;
        ImGui::BeginChild("##per-class", ImVec2(left_width, tables_height));
        if (ImGui::BeginTable("##per-class-table", 6, flags)) {
            ImGui::TableSetupScrollFreeze(0, 1);
            for (const char* name : learn::kResultsColumns) ImGui::TableSetupColumn(name);
            ImGui::TableHeadersRow();
            for (const auto& row : rows_) {
                ImGui::TableNextRow();
                for (size_t column = 0; column < row.size(); ++column) {
                    ImGui::TableSetColumnIndex(static_cast<int>(column));
                    const std::string& text = row[column];
                    if (column > 0) {
                        // Centred, as the Python table centres its numbers.
                        const float spare = ImGui::GetContentRegionAvail().x -
                                            ImGui::CalcTextSize(text.c_str()).x;
                        if (spare > 0.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + spare * 0.5f);
                    }
                    ImGui::TextUnformatted(text.c_str());
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##confusion", ImVec2(0.0f, tables_height));
        const int n = static_cast<int>(confusion_.names.size());
        if (n > 0 && ImGui::BeginTable("##confusion-table", n + 1,
                                       ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX |
                                           ImGuiTableFlags_ScrollY |
                                           ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupScrollFreeze(1, 1);
            ImGui::TableSetupColumn("");
            for (const std::string& name : confusion_.names) ImGui::TableSetupColumn(name.c_str());
            ImGui::TableHeadersRow();
            for (int r = 0; r < n; ++r) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(confusion_.names[static_cast<size_t>(r)].c_str());
                for (int c = 0; c < n; ++c) {
                    ImGui::TableSetColumnIndex(c + 1);
                    ImGui::Text("%d", confusion_.counts[static_cast<size_t>(r)][static_cast<size_t>(c)]);
                }
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
            ImGui::SetTooltip("%s", learn::kConfusionTip);
        }

        const float curve_height = std::max(
            curve_min, ImGui::GetContentRegionAvail().y - threshold_height - style.ItemSpacing.y);
        curves(curve_height);

        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(threshold_text_.c_str());
        ImGui::PopTextWrapPos();

        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            keep = false;
        }
    }
    ImGui::End();
    if (!keep) open_ = false;
}

void LearnResultsWindow::curves(float height) {
    // CurveView: laid out at the widget's own size in Python's pixels,
    // drawn at this screen's scale.
    const float unit = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    const learn::CurvePlot plot = learn::curve_plot(history_, width / unit, height / unit);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const auto at = [&](double x, double y) {
        return ImVec2(corner.x + static_cast<float>(x) * unit,
                      corner.y + static_cast<float>(y) * unit);
    };
    draw->AddRectFilled(corner, ImVec2(corner.x + width, corner.y + height), rgb(plot.background));
    draw->AddRect(at(plot.frame.x, plot.frame.y), at(plot.frame.right(), plot.frame.bottom()),
                  rgb(plot.grid), 0.0f, 0, unit);
    draw->PushClipRect(corner, ImVec2(corner.x + width, corner.y + height), true);
    for (const learn::CurveSeries& series : plot.series) {
        std::vector<ImVec2> points;
        points.reserve(series.points.size());
        for (const auto& point : series.points) points.push_back(at(point[0], point[1]));
        draw->AddPolyline(points.data(), static_cast<int>(points.size()), rgb(series.colour),
                          ImDrawFlags_None, 2.0f * unit);
    }
    for (const learn::CurveText& text : plot.texts) {
        const ImVec2 size = ImGui::CalcTextSize(text.text.c_str());
        const ImVec2 top_left = at(text.rect.x, text.rect.y);
        const ImVec2 bottom_right = at(text.rect.right(), text.rect.bottom());
        ImVec2 where = top_left;
        if (text.align == learn::CurveAlign::Right) {
            where.x = bottom_right.x - size.x;
        } else if (text.align == learn::CurveAlign::Centre) {
            where.x = (top_left.x + bottom_right.x - size.x) * 0.5f;
            where.y = (top_left.y + bottom_right.y - size.y) * 0.5f;
        }
        draw->AddText(where, rgb(plot.text_colour), text.text.c_str());
    }
    draw->PopClipRect();
}

}  // namespace geolabeller::app
