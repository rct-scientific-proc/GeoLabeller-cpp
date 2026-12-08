#pragma once

// The small pieces every dialog of the window is made of.

#include <string>

#include <imgui.h>

namespace geolabeller::app {

// Open (or open again, when another dialog took its place for a moment)
// and begin a dialog in the middle of the window.
inline bool begin_dialog(
    const char* title,
    ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize) {
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    return ImGui::BeginPopupModal(title, nullptr, flags);
}

inline void end_dialog(bool close) {
    if (close) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// Text in a window that sizes itself: wrapped at a readable width.
inline void wrapped(const std::string& text, float ems = 30.0f) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * ems);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
}

// A path in a column too narrow for it. Its end is what tells one image
// from the next, so the head is what gives way; the whole of it is in the
// tooltip.
inline void path_text(const std::string& path) {
    const float room = ImGui::GetContentRegionAvail().x;
    const char* begin = path.c_str();
    const char* end = begin + path.size();
    if (ImGui::CalcTextSize(begin, end).x <= room) {
        ImGui::TextUnformatted(begin, end);
    } else {
        const float dots = ImGui::CalcTextSize("...").x;
        // The longest tail that fits: a tail only narrows as it shortens.
        size_t low = 0;
        size_t high = path.size();
        while (low < high) {
            const size_t middle = (low + high) / 2;
            if (dots + ImGui::CalcTextSize(begin + middle, end).x <= room) {
                high = middle;
            } else {
                low = middle + 1;
            }
        }
        // Never from the middle of a character.
        while (low < path.size() &&
               (static_cast<unsigned char>(path[low]) & 0xC0) == 0x80) {
            ++low;
        }
        const std::string shown = "..." + path.substr(low);
        ImGui::TextUnformatted(shown.c_str());
    }
    ImGui::SetItemTooltip("%s", begin);
}

inline ImVec2 button_size() {
    return ImVec2(ImGui::GetFontSize() * 6.0f, 0.0f);
}

inline bool escape_pressed() {
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false);
}

}  // namespace geolabeller::app
