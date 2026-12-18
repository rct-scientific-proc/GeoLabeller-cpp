#include "app/app.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <nfd.h>

#include "app/screenshot.h"
#include "app/timing.h"
#include "app/ui.h"
#include "app/ui_parts.h"
#include "core/paths.h"
#include "core/settings.h"
#include "core/settings_import.h"
#include "core/version.h"
#include "raster/source.h"
#include "raster/tile_loader.h"
#include "render/map_renderer.h"
#include "view/session.h"

namespace geolabeller::app {

namespace {

constexpr int kSettledFrames = 6;       // quiet frames before a script moves on
constexpr double kStepTimeout = 30.0;   // seconds a script step may take

void glfw_error(int code, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, description);
}

void close_asked(GLFWwindow* window) {
    // The window stays until the session says there is nothing to lose.
    glfwSetWindowShouldClose(window, GLFW_FALSE);
    if (auto* ui = static_cast<Ui*>(glfwGetWindowUserPointer(window))) {
        ui->close_requested();
    }
}

void files_dropped(GLFWwindow* window, int count, const char** paths) {
    auto* ui = static_cast<Ui*>(glfwGetWindowUserPointer(window));
    if (ui == nullptr || count <= 0) return;
    std::vector<std::string> dropped;
    for (int i = 0; i < count; ++i) dropped.emplace_back(paths[i]);
    ui->files_dropped(std::move(dropped));
}

// A font: the regular file, and its bold.
struct FontFiles {
    std::string regular;
    std::string bold;
};

#ifndef _WIN32
// The folder of fonts that comes with the program off Windows: DejaVu Sans
// in fonts/ beside the executable (packaging/fonts), so that the window
// reads the same on a desktop that has other fonts, or few.
std::string own_fonts() {
    return geolabeller::to_utf8(geolabeller::executable_dir() / "fonts");
}
#endif

// The window's font, in the order of preference. On Windows Segoe UI, the
// font the Python app's Qt uses there. Elsewhere the program's own, then
// the fonts a desktop has as a matter of course, in the folders the
// distributions keep them in.
std::vector<FontFiles> window_fonts() {
#ifdef _WIN32
    return {{"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf"}};
#else
    return {
        {own_fonts() + "/DejaVuSans.ttf", own_fonts() + "/DejaVuSans-Bold.ttf"},
        {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
        {"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
         "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf"},
        {"/usr/share/fonts/dejavu/DejaVuSans.ttf",
         "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"},
        {"/usr/share/fonts/TTF/DejaVuSans.ttf",
         "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"},
        {"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
         "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
        {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
         "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"},
    };
#endif
}

// A font with the signs the window's own may lack (the save line's check
// mark, the Grid's arrows), merged into it.
std::vector<std::string> symbol_fonts() {
#ifdef _WIN32
    return {"C:\\Windows\\Fonts\\seguisym.ttf"};
#else
    // DejaVu Sans has them itself; beside another font it fills them in.
    return {own_fonts() + "/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf"};
#endif
}

// The font the map's rulers are lettered in: Arial, as the Python app's
// are, or the font drawn to its measure.
std::vector<std::string> ruler_fonts() {
#ifdef _WIN32
    return {"C:\\Windows\\Fonts\\arial.ttf"};
#else
    return {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
            "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
            "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
            own_fonts() + "/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
            "/usr/share/fonts/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/TTF/DejaVuSans.ttf"};
#endif
}

// The first of ``files`` that is there, or "".
std::string first_there(const std::vector<std::string>& files) {
    for (const std::string& file : files) {
        std::error_code ignored;
        if (std::filesystem::exists(geolabeller::from_utf8(file), ignored)) return file;
    }
    return {};
}

}  // namespace

int run(const Options& options) {
    const bool for_picture = options.screenshot_path.has_value();
    if (options.timing) timing::enable();

    glfwSetErrorCallback(glfw_error);
    if (!glfwInit()) return 2;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    const std::string title = geolabeller::app_title();
    GLFWwindow* window = glfwCreateWindow(options.width, options.height,
                                          title.c_str(), nullptr, nullptr);
    if (window == nullptr) {
        glfwTerminate();
        return 2;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);
    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
        glfwDestroyWindow(window);
        glfwTerminate();
        return 2;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    // Docking, and no keyboard navigation: the plain keys are the map's
    // (Space steps a cycle; it must never also press a focused button).
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // The Snippet Editor and Model Review are windows of their own, free to
    // go to a second screen, as in the Python app: ImGui's viewports. With
    // them, ImGui's positions are the desktop's, not the main window's, and
    // a menu near the window's edge goes past it, as the system's menus
    // do. A picture is of the main window alone, with everything in it,
    // unless asked otherwise.
    if (!for_picture || options.viewports) {
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    }
    // Such a window has the system's title bar and frame.
    io.ConfigViewportsNoDecoration = false;
    io.ConfigWindowsMoveFromTitleBarOnly = true;

    // What is remembered per user - the settings, the panel layout - is
    // the user's; a test picture neither reads nor writes any of it.
    static std::string layout_file;
    io.IniFilename = nullptr;
    std::unique_ptr<Settings> settings;
    // Why nothing can be kept for this user, when the folder cannot be made.
    std::string no_settings_folder;
    if (for_picture) {
        settings = std::make_unique<Settings>();
    } else {
        std::error_code failed;
        std::filesystem::create_directories(settings_dir(), failed);
        if (!std::filesystem::is_directory(settings_dir(), failed)) {
            no_settings_folder = to_utf8(settings_dir()) +
                                 " cannot be made or written";
        }
        layout_file = to_utf8(settings_dir() / "layout.ini");
        io.IniFilename = layout_file.c_str();
        const std::filesystem::path file = settings_dir() / "settings.json";
        const bool first_start = !std::filesystem::exists(file, failed);
        settings = std::make_unique<Settings>(file);
        // The first start: what the Python app knows of this person comes
        // along (decision 7) - their name, the projects opened lately, the
        // folders, the switches. Only read; once only, so a setting changed
        // here later is never taken back from the Python app.
        if (first_start) {
            settings->merge(imported_settings(read_registry_settings(kPythonSettingsKey)));
        }
    }

    float scale_x = 1.0f;
    float scale_y = 1.0f;
    glfwGetWindowContentScale(window, &scale_x, &scale_y);
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    // No button for a menu of the docked panels beside their tabs.
    style.WindowMenuButtonPosition = ImGuiDir_None;
    style.ScaleAllSizes(scale_x);
    style.FontScaleDpi = scale_x;
    const FontFiles* system_font = nullptr;
    const std::vector<FontFiles> known_fonts = window_fonts();
    for (const FontFiles& font : known_fonts) {
        std::error_code ignored;
        if (std::filesystem::exists(geolabeller::from_utf8(font.regular), ignored)) {
            system_font = &font;
            break;
        }
    }
    if (system_font != nullptr) {
        io.Fonts->AddFontFromFileTTF(system_font->regular.c_str(), 17.0f);
        // What the font has no glyph for (the save line's check mark, the
        // Grid's arrows) from the symbol font, as Qt falls back to it.
        std::string symbol_font = first_there(symbol_fonts());
        if (symbol_font == system_font->regular) {
            symbol_font.clear();        // the window's font is that font
        }
        if (!symbol_font.empty()) {
            ImFontConfig merge;
            merge.MergeMode = true;
            io.Fonts->AddFontFromFileTTF(symbol_font.c_str(), 17.0f, &merge);
        }
        // Its bold, for what Python sets in bold (Model Review's panel
        // names, the Details lines' <b> parts).
        std::error_code ignored;
        if (std::filesystem::exists(geolabeller::from_utf8(system_font->bold), ignored)) {
            bold_font() = io.Fonts->AddFontFromFileTTF(system_font->bold.c_str(), 17.0f);
            if (!symbol_font.empty()) {
                ImFontConfig merge;
                merge.MergeMode = true;
                io.Fonts->AddFontFromFileTTF(symbol_font.c_str(), 17.0f, &merge);
            }
        }
    } else {
        io.Fonts->AddFontDefault();
    }
    // The map's rulers are lettered in the font the Python app letters
    // them in; without it, in the window's own.
    ImFont* ruler_font = nullptr;
    if (const std::string ruler_font_file = first_there(ruler_fonts());
        !ruler_font_file.empty()) {
        ruler_font = io.Fonts->AddFontFromFileTTF(ruler_font_file.c_str(), 13.0f);
    }

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330 core");
    NFD_Init();

    int exit_code = 0;
    {
        // A worker that finishes a read wakes the window, which sleeps
        // between events.
        auto loader = std::make_unique<raster::TileLoader>(
            0, [] { glfwPostEmptyEvent(); });
        auto session = std::make_unique<view::Session>(
            *settings, raster::file_header_reader());
        auto renderer = std::make_unique<render::MapRenderer>(*loader);
        auto ui = std::make_unique<Ui>(window, *settings, *loader, *renderer,
                                       *session, for_picture);
        ui->set_ruler_font(ruler_font);
        glfwSetWindowUserPointer(window, ui.get());
        glfwSetWindowCloseCallback(window, close_asked);
        glfwSetDropCallback(window, files_dropped);

        if (options.open_path) ui->open_at_start(*options.open_path);
        if (!for_picture) {
            // Said at once, not at the first edit lost.
            if (!no_settings_folder.empty()) {
                session->recovery_not_active(no_settings_folder);
            }
            ui->offer_recovery();
            if (session->user().empty()) ui->run_command("dialog:user");
        }
        if (options.show_about) ui->run_command("dialog:about");

        const render::MapRenderer::SettingsOf settings_of =
            [&session](const view::Layer& layer) -> const DisplaySettings& {
            return session->display_of(layer);
        };

        // Drawn when something happens, not every frame: a labelling tool
        // sits idle most of the time and should not keep the GPU busy. An
        // event is followed by a few frames so ImGui's own transitions
        // finish; while imagery is being read the frames keep coming.
        int frames_owed = 3;
        size_t next_command = 0;
        int quiet_frames = 0;
        double step_started = glfwGetTime();
        bool picture_taken = false;
        // What the frames of the step being waited on cost (--timing).
        struct Cost {
            std::string step = "start";
            int frames = 0;
            double total = 0.0;
            double worst = 0.0;
        } cost;
        const auto report_cost = [&](double settled_after) {
            if (!options.timing) return;
            std::fprintf(stderr,
                         "%-28s settled in %8.0f ms, %4d frames, mean %7.2f "
                         "ms, worst %8.2f ms\n",
                         cost.step.c_str(), settled_after * 1000.0,
                         cost.frames,
                         cost.frames > 0 ? cost.total * 1000.0 / cost.frames
                                         : 0.0,
                         cost.worst * 1000.0);
        };
        while (!ui->quit() && !picture_taken) {
            if (for_picture || frames_owed > 0 || ui->animating()) {
                glfwPollEvents();
                if (frames_owed > 0) --frames_owed;
            } else {
                glfwWaitEventsTimeout(0.5);
                frames_owed = 2;
            }

            const double frame_started = glfwGetTime();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            if (for_picture) {
                // The script's pointer, not the real one, which may be
                // resting anywhere over the window.
                const ImVec2 pointer = ui->script_mouse();
                io.AddMousePosEvent(pointer.x, pointer.y);
                io.AddKeyEvent(ImGuiMod_Ctrl, ui->script_ctrl());
            }
            ImGui::NewFrame();
            ui->frame();
            {
                const timing::Scope part("imgui");
                ImGui::Render();
            }

            int width = 0;
            int height = 0;
            glfwGetFramebufferSize(window, &width, &height);
            if (width > 0 && height > 0) {
                glViewport(0, 0, width, height);
                glClearColor(0.10f, 0.11f, 0.12f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                // The imagery first, where the panels leave the map room;
                // everything of ImGui's over it.
                {
                    const timing::Scope part("imagery");
                    renderer->draw(session->scene(), session->camera(),
                                   settings_of, ui->map_viewport(height),
                                   session->warm_layers(),
                                   session->held_layers());
                }
                glViewport(0, 0, width, height);
                const timing::Scope part("gpu");
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                // What was asked of the graphics card counts as the
                // frame's.
                if (options.timing) glFinish();
            }
            // The windows of their own, each with its own context; the
            // main window's is made current again for the picture and the
            // swap.
            if ((io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
                ImGui::UpdatePlatformWindows();
                ImGui::RenderPlatformWindowsDefault();
                glfwMakeContextCurrent(window);
            }

            if (options.timing) {
                const double took = glfwGetTime() - frame_started;
                ++cost.frames;
                cost.total += took;
                cost.worst = std::max(cost.worst, took);
            }
            if (for_picture && width > 0 && height > 0) {
                // A script step, then quiet, then the next; the picture
                // after the last.
                quiet_frames = ui->loading() ? 0 : quiet_frames + 1;
                const bool settled =
                    quiet_frames >= kSettledFrames ||
                    glfwGetTime() - step_started > kStepTimeout;
                if (settled) {
                    report_cost(glfwGetTime() - step_started);
                    timing::report(stderr, cost.frames);
                    // A menu or an item the last step named, which nothing
                    // drawn since answered to.
                    const std::string left = ui->take_unanswered();
                    if (!left.empty()) {
                        std::fprintf(stderr, "Unknown step: %s\n", left.c_str());
                        exit_code = 4;
                    }
                }
                // A script that has gone wrong stops there, and leaves no
                // picture to pass for the one that was wanted.
                if (settled && exit_code == 0 &&
                    next_command < options.commands.size()) {
                    const std::string& command = options.commands[next_command++];
                    cost = Cost{};
                    cost.step = command;
                    if (!ui->run_command(command)) {
                        std::fprintf(stderr, "Unknown step: %s\n",
                                     command.c_str());
                        exit_code = 4;
                    }
                    quiet_frames = 0;
                    step_started = glfwGetTime();
                } else if (settled) {
                    if (exit_code == 0) {
                        if (!save_back_buffer_png(*options.screenshot_path,
                                                  width, height)) {
                            exit_code = 3;
                        }
                        // Where each window lies in the picture, for
                        // whoever asked for it.
                        std::fputs(ui->drawn_windows().c_str(), stdout);
                        std::fflush(stdout);
                    }
                    picture_taken = true;
                }
            }
            glfwSwapBuffers(window);

            // After the frame: a native dialog runs its own event loop.
            ui->after_frame();
        }

        // The renderer while its context lives; the workers before the
        // session and the interface their jobs report to.
        glfwSetWindowUserPointer(window, nullptr);
        ui->closing();
        renderer.reset();
        loader.reset();
        ui.reset();
        session.reset();
    }

    NFD_Quit();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return exit_code;
}

}  // namespace geolabeller::app
