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

// The window's font in bold (Segoe UI Bold), for what Python sets in bold:
// set once at the start (app.cpp); null where the system lacks it.
inline ImFont*& bold_font() {
    static ImFont* font = nullptr;
    return font;
}

// Text in bold: the bold font where there is one, else the text drawn
// twice a pixel apart.
inline void bold_text(const char* text) {
    if (ImFont* font = bold_font()) {
        ImGui::PushFont(font, 0.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopFont();
        return;
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::TextUnformatted(text);
    ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + 1.0f, at.y),
                                        ImGui::GetColorU32(ImGuiCol_Text), text);
}

}  // namespace geolabeller::app
