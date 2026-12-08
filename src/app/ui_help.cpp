#include "app/ui.h"

// The Help menu's windows: the documents that ship beside the program
// (How-To, ICD), the release notes, and the debug console.

#include <algorithm>
#include <fstream>
#include <sstream>

#include <windows.h>

#include <shellapi.h>

#include "app/ui_parts.h"
#include "core/debug_log.h"
#include "core/paths.h"
#include "core/version.h"

namespace geolabeller::app {

namespace {

constexpr const char* kHowToName = "GeoLabeller-HowTo.pdf";
constexpr const char* kIcdName = "GeoLabeller-ICD.pdf";
constexpr const char* kReleaseNotesName = "RELEASE_NOTES.md";

// The documents ship in a folder beside the executable, so an installed
// copy has them without the repository or a network connection.
std::filesystem::path document_path(const char* name) {
    return executable_dir() / "docs" / name;
}

bool is_file(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

std::optional<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

}  // namespace

// Hand a document to whatever the user reads such files with: their own
// reader, with its own search and bookmarks.
void Ui::open_document(const char* name, const std::string& title,
                       const std::string& what) {
    const std::filesystem::path path = document_path(name);
    const std::string shown = to_utf8(path);
    if (!is_file(path)) {
        message(title, what + " was not found at:\n\n" + shown +
                           "\n\nIt ships with the installed application.");
        return;
    }
    if (for_picture_) {
        // A test picture starts no other program.
        session_.say("Would open " + shown, 4000);
        return;
    }
    const HINSTANCE result = ShellExecuteW(
        nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        // No program registered for it, or the shell refused: say where
        // the file is so it can be opened by hand.
        message(title, "Could not open the document. It is at:\n\n" + shown);
        return;
    }
    debug("Opened " + shown);
}

void Ui::show_howto() {
    open_document(kHowToName, "How-To", "The How-To guide");
}

void Ui::show_icd() { open_document(kIcdName, "ICD", "The ICD"); }

// -- Release Notes ----------------------------------------------------------------

void Ui::show_release_notes() {
    if (!release_notes_) {
        ReleaseNotes notes;
        const std::filesystem::path path = document_path(kReleaseNotesName);
        notes.path = to_utf8(path);
        if (const auto text = read_text_file(path)) {
            notes.releases = parse_release_notes(*text);
        }
        // Open on the version running, else the newest.
        for (size_t i = 0; i < notes.releases.size(); ++i) {
            if (notes.releases[i].version == geolabeller::version()) {
                notes.selected = static_cast<int>(i);
                notes.scroll_to = notes.selected;
                break;
            }
        }
        release_notes_ = std::move(notes);
    }
    release_notes_->raise = true;
}

void Ui::draw_release_notes() {
    if (!release_notes_) return;
    ReleaseNotes& notes = *release_notes_;
    const float em = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextWindowSize(ImVec2(em * 56.0f, em * 40.0f),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (notes.raise) {
        ImGui::SetNextWindowFocus();
        notes.raise = false;
    }
    bool open = true;
    if (ImGui::Begin("Release Notes", &open,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        const float footer = ImGui::GetFrameHeightWithSpacing();
        const std::string running = geolabeller::version();
        if (notes.releases.empty()) {
            ImGui::BeginChild("##text", ImVec2(0.0f, -footer),
                              ImGuiChildFlags_Borders);
            ImGui::TextWrapped(
                "The release notes were not found at:\n\n%s\n\nThey ship "
                "with the installed application.",
                notes.path.c_str());
            ImGui::EndChild();
        } else {
            // The versions, to jump to.
            ImGui::BeginChild("##versions", ImVec2(em * 11.0f, -footer),
                              ImGuiChildFlags_Borders |
                                  ImGuiChildFlags_ResizeX);
            ImGui::TextDisabled("Versions");
            const float row = ImGui::GetTextLineHeight() * 2.0f;
            for (size_t i = 0; i < notes.releases.size(); ++i) {
                const Release& release = notes.releases[i];
                const std::string label =
                    release.version +
                    (release.version == running ? "  (this version)" : "") +
                    "\n" + release.date + "##" + std::to_string(i);
                if (ImGui::Selectable(label.c_str(),
                                      static_cast<int>(i) == notes.selected,
                                      ImGuiSelectableFlags_None,
                                      ImVec2(0.0f, row))) {
                    notes.selected = static_cast<int>(i);
                    notes.scroll_to = notes.selected;
                }
            }
            ImGui::EndChild();
            ImGui::SameLine();

            // Every release's notes, one after another.
            ImGui::BeginChild("##text", ImVec2(0.0f, -footer),
                              ImGuiChildFlags_Borders);
            for (size_t i = 0; i < notes.releases.size(); ++i) {
                const Release& release = notes.releases[i];
                if (notes.scroll_to == static_cast<int>(i)) {
                    ImGui::SetScrollHereY(0.0f);
                    notes.scroll_to = -1;
                }
                std::string heading = release.version;
                if (!release.title.empty()) heading += " - " + release.title;
                if (release.version == running) heading += "  (this version)";
                ImGui::SeparatorText(heading.c_str());
                ImGui::TextDisabled("%s", release.date.c_str());
                ImGui::Spacing();
                for (const NotesBlock& block : release.blocks) {
                    if (!block.list) {
                        ImGui::TextWrapped("%s", block.text.c_str());
                    } else {
                        for (const std::string& item : block.items) {
                            ImGui::Bullet();
                            ImGui::TextWrapped("%s", item.c_str());
                        }
                    }
                    ImGui::Spacing();
                }
                ImGui::Spacing();
            }
            ImGui::EndChild();
        }
        const float close_width =
            ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
        const float at = ImGui::GetCursorPosX() +
                         ImGui::GetContentRegionAvail().x - close_width;
        if (at > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(at);
        if (ImGui::Button("Close")) open = false;
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            escape_pressed()) {
            open = false;
        }
    }
    ImGui::End();
    if (!open) release_notes_.reset();
}

// -- Third-Party Notices ----------------------------------------------------------

void Ui::show_notices() {
    if (!notices_) {
        Notices notices;
        const std::filesystem::path folder = executable_dir() / "licenses";
        notices.folder = to_utf8(folder);
        notices.texts = read_notices(folder);
        notices_ = std::move(notices);
    }
    notices_->raise = true;
}

void Ui::draw_notices() {
    if (!notices_) return;
    Notices& notices = *notices_;
    const float em = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextWindowSize(ImVec2(em * 56.0f, em * 40.0f),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (notices.raise) {
        ImGui::SetNextWindowFocus();
        notices.raise = false;
    }
    bool open = true;
    if (ImGui::Begin("Third-Party Notices", &open,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        const float footer = ImGui::GetFrameHeightWithSpacing();
        const Notice* shown = nullptr;
        if (notices.texts.empty()) {
            ImGui::BeginChild("##text", ImVec2(0.0f, -footer),
                              ImGuiChildFlags_Borders);
            ImGui::TextWrapped(
                "The notices were not found in:\n\n%s\n\nThey ship with the "
                "installed application.",
                notices.folder.c_str());
            ImGui::EndChild();
        } else {
            notices.selected = std::clamp(
                notices.selected, 0, static_cast<int>(notices.texts.size()) - 1);
            // The list of them, and each library, to pick from.
            ImGui::BeginChild("##libraries", ImVec2(em * 13.0f, -footer),
                              ImGuiChildFlags_Borders |
                                  ImGuiChildFlags_ResizeX);
            for (size_t i = 0; i < notices.texts.size(); ++i) {
                if (ImGui::Selectable(notices.texts[i].name.c_str(),
                                      static_cast<int>(i) == notices.selected)) {
                    notices.selected = static_cast<int>(i);
                    notices.to_top = true;
                }
            }
            ImGui::EndChild();
            ImGui::SameLine();

            // The one picked, as it is written: licence texts are laid
            // out by their own line breaks.
            shown = &notices.texts[static_cast<size_t>(notices.selected)];
            ImGui::BeginChild("##text", ImVec2(0.0f, -footer),
                              ImGuiChildFlags_Borders,
                              ImGuiWindowFlags_HorizontalScrollbar);
            if (notices.to_top) {
                ImGui::SetScrollY(0.0f);
                ImGui::SetScrollX(0.0f);
                notices.to_top = false;
            }
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(shown->lines.size()));
            while (clipper.Step()) {
                for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                    ImGui::TextUnformatted(
                        shown->lines[static_cast<size_t>(i)].c_str());
                }
            }
            ImGui::EndChild();
        }
        if (shown) {
            if (ImGui::Button("Copy")) {
                ImGui::SetClipboardText(notice_text(*shown).c_str());
                session_.say("Copied to the clipboard.", 4000);
            }
            ImGui::SetItemTooltip("Copy the text shown");
            ImGui::SameLine();
        }
        const float close_width =
            ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
        const float at = ImGui::GetCursorPosX() +
                         ImGui::GetContentRegionAvail().x - close_width;
        if (at > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(at);
        if (ImGui::Button("Close")) open = false;
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            escape_pressed()) {
            open = false;
        }
    }
    ImGui::End();
    if (!open) notices_.reset();
}

// -- License ----------------------------------------------------------------------

void Ui::show_licence() {
    if (!licence_) {
        Licence licence;
        const std::filesystem::path file = executable_dir() / "docs" / "LICENSE.txt";
        licence.file = to_utf8(file);
        std::ifstream in(file, std::ios::binary);
        if (in) {
            std::ostringstream text;
            text << in.rdbuf();
            licence.lines = notice_lines(text.str());
        }
        licence_ = std::move(licence);
    }
    licence_->raise = true;
}

void Ui::draw_licence() {
    if (!licence_) return;
    Licence& licence = *licence_;
    const float em = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextWindowSize(ImVec2(em * 44.0f, em * 40.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver,
                            ImVec2(0.5f, 0.5f));
    if (licence.raise) {
        ImGui::SetNextWindowFocus();
        licence.raise = false;
    }
    bool open = true;
    if (ImGui::Begin("License", &open,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        const float footer = ImGui::GetFrameHeightWithSpacing();
        ImGui::BeginChild("##text", ImVec2(0.0f, -footer), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        if (licence.lines.empty()) {
            ImGui::TextWrapped(
                "The licence was not found at:\n\n%s\n\nIt ships with the installed "
                "application.",
                licence.file.c_str());
        } else {
            // As it is written: the text is laid out by its own line breaks.
            for (const std::string& line : licence.lines) ImGui::TextUnformatted(line.c_str());
        }
        ImGui::EndChild();
        if (!licence.lines.empty()) {
            if (ImGui::Button("Copy")) {
                ImGui::SetClipboardText(notice_text(Notice{"", licence.lines}).c_str());
                session_.say("Copied to the clipboard.", 4000);
            }
            ImGui::SetItemTooltip("Copy the licence's text");
            ImGui::SameLine();
        }
        const float close_width =
            ImGui::CalcTextSize("Close").x + style.FramePadding.x * 2.0f;
        const float at =
            ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - close_width;
        if (at > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(at);
        if (ImGui::Button("Close")) open = false;
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            escape_pressed()) {
            open = false;
        }
    }
    ImGui::End();
    if (!open) licence_.reset();
}

// -- Debug Console ----------------------------------------------------------------

void Ui::show_debug_console() {
    if (!debug_console_) debug_console_.emplace();
    debug_console_->raise = true;
    debug("Debug Console opened");
}

void Ui::draw_debug_console() {
    if (!debug_console_) return;
    DebugConsole& console = *debug_console_;
    const std::uint64_t serial = debug_serial();
    if (console.serial != serial) {
        console.serial = serial;
        console.lines = debug_history();
        console.to_end = console.auto_scroll;
    }
    const float em = ImGui::GetFontSize();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextWindowSize(ImVec2(em * 48.0f, em * 26.0f),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (console.raise) {
        ImGui::SetNextWindowFocus();
        console.raise = false;
    }
    bool open = true;
    if (ImGui::Begin("Debug Console", &open,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        const float footer = ImGui::GetFrameHeightWithSpacing();
        ImGui::BeginChild("##log", ImVec2(0.0f, -footer),
                          ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(console.lines.size()));
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::TextUnformatted(
                    console.lines[static_cast<size_t>(i)].c_str());
            }
        }
        if (console.to_end) {
            ImGui::SetScrollHereY(1.0f);
            console.to_end = false;
        }
        ImGui::EndChild();

        ImGui::Checkbox("Auto-scroll", &console.auto_scroll);
        const float buttons = ImGui::CalcTextSize("Copy all").x +
                              ImGui::CalcTextSize("Clear").x +
                              style.FramePadding.x * 4.0f + style.ItemSpacing.x;
        ImGui::SameLine();
        const float at = ImGui::GetCursorPosX() +
                         ImGui::GetContentRegionAvail().x - buttons;
        if (at > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(at);
        if (ImGui::Button("Copy all")) {
            std::string all;
            for (const std::string& line : console.lines) {
                all += line;
                all += '\n';
            }
            ImGui::SetClipboardText(all.c_str());
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear")) clear_debug_history();
    }
    ImGui::End();
    if (!open) debug_console_.reset();
}

}  // namespace geolabeller::app
