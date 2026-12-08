#include "app/app.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <imgui_internal.h>     // DockBuilder: the first-run layout
#include <nfd.h>

#include "app/screenshot.h"
#include "core/paths.h"
#include "core/version.h"
#include "raster/gdal_env.h"
#include "raster/image_header.h"
#include "raster/preview.h"

namespace geolabeller::app {

namespace {

constexpr int kPreviewSide = 2048;
constexpr int kScreenshotFrame = 6;     // frames drawn before the picture

// The image being looked at: its header, and a small picture of it as a
// texture.
struct OpenImage {
    bool loaded = false;
    raster::ImageHeader header;
    GLuint texture = 0;
    int texture_width = 0;
    int texture_height = 0;
    std::string error;
};

struct State {
    OpenImage image;
    bool show_header = true;
    bool show_preview = true;
    bool about_requested = false;
    bool open_requested = false;
    bool quit_requested = false;
};

void release(OpenImage& image) {
    if (image.texture != 0) glDeleteTextures(1, &image.texture);
    image = OpenImage{};
}

void open_image(State& state, const std::string& path) {
    release(state.image);
    OpenImage& image = state.image;
    std::string error;
    auto header = raster::read_header(path, &error);
    if (!header) {
        image.error = path + ": " + error;
        return;
    }
    image.header = *header;
    image.loaded = true;
    // Read on this thread, for now: the window waits while a large image
    // without overviews is shrunk. Background loading is Phase 2.
    auto preview = raster::read_preview(path, kPreviewSide, &error);
    if (!preview) {
        image.error = "No picture: " + error;
        return;
    }
    glGenTextures(1, &image.texture);
    glBindTexture(GL_TEXTURE_2D, image.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, preview->width, preview->height,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, preview->rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    image.texture_width = preview->width;
    image.texture_height = preview->height;
}

void ask_for_image(State& state) {
    nfdu8char_t* chosen = nullptr;
    const nfdu8filteritem_t filters[] = {{"GeoTIFF", "tif,tiff"}};
    if (NFD_OpenDialogU8(&chosen, filters, 1, nullptr) == NFD_OKAY) {
        open_image(state, chosen);
        NFD_FreePathU8(chosen);
    }
}

void row(const char* name, const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(name);
    ImGui::TableNextColumn();
    ImGui::TextWrapped("%s", value.c_str());
}

std::string number(double value, const char* format = "%.10g") {
    char text[64];
    std::snprintf(text, sizeof text, format, value);
    return text;
}

void draw_header(State& state) {
    if (!state.show_header) return;
    if (!ImGui::Begin("Image header", &state.show_header)) {
        ImGui::End();
        return;
    }
    const OpenImage& image = state.image;
    if (!image.error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", image.error.c_str());
        ImGui::PopStyleColor();
    }
    if (!image.loaded) {
        ImGui::TextWrapped("No image open. File > Open GeoTIFF... (Ctrl+O)");
        ImGui::End();
        return;
    }
    const raster::ImageHeader& h = image.header;
    if (ImGui::BeginTable("header", 2,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        row("File", h.path);
        row("Size", std::to_string(h.width) + " x " + std::to_string(h.height) +
                        " px, " + std::to_string(h.bands) +
                        (h.bands == 1 ? " band" : " bands"));
        row("Pixel type", h.dtype);
        row("Blocks", std::to_string(h.block_width) + " x " +
                          std::to_string(h.block_height));
        row("Compression", h.compression.empty() ? "none" : h.compression);
        row("No data", h.nodata ? number(*h.nodata) : "not set");
        row("Colour table", h.has_colour_table ? "yes" : "no");
        std::string overviews;
        for (const auto& [w, hgt] : h.overviews) {
            if (!overviews.empty()) overviews += ", ";
            overviews += std::to_string(w) + " x " + std::to_string(hgt);
        }
        row("Overviews", overviews.empty() ? "none" : overviews);
        if (h.georeferenced) {
            row("Coordinate system",
                h.crs_name + (h.epsg ? " (EPSG:" + std::to_string(*h.epsg) + ")"
                                     : " (no EPSG code)"));
            row("Transform", number(h.affine[0]) + ", " + number(h.affine[1]) +
                                 ", " + number(h.affine[2]) + "\n" +
                                 number(h.affine[3]) + ", " +
                                 number(h.affine[4]) + ", " +
                                 number(h.affine[5]));
            if (const auto corner = raster::pixel_to_lonlat(h, 0.0, 0.0)) {
                row("Top-left corner", number((*corner)[1], "%.7f") + ", " +
                                           number((*corner)[0], "%.7f") +
                                           "  (lat, lon)");
            }
            if (const auto middle = raster::pixel_to_lonlat(
                    h, h.width / 2.0, h.height / 2.0)) {
                row("Middle", number((*middle)[1], "%.7f") + ", " +
                                  number((*middle)[0], "%.7f") +
                                  "  (lat, lon)");
            }
        } else {
            row("Coordinate system", "none: not georeferenced");
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void draw_preview(State& state) {
    if (!state.show_preview) return;
    if (!ImGui::Begin("Preview", &state.show_preview)) {
        ImGui::End();
        return;
    }
    const OpenImage& image = state.image;
    if (image.texture != 0) {
        // The whole picture, as large as the panel allows, in the middle.
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float scale =
            std::min(room.x / static_cast<float>(image.texture_width),
                     room.y / static_cast<float>(image.texture_height));
        const ImVec2 size(static_cast<float>(image.texture_width) * scale,
                          static_cast<float>(image.texture_height) * scale);
        const ImVec2 at = ImGui::GetCursorPos();
        ImGui::SetCursorPos(ImVec2(at.x + (room.x - size.x) * 0.5f,
                                   at.y + (room.y - size.y) * 0.5f));
        ImGui::Image(static_cast<ImTextureID>(image.texture), size);
    } else {
        ImGui::TextDisabled("Nothing to show");
    }
    ImGui::End();
}

void draw_menu(State& state) {
    if (!ImGui::BeginMainMenuBar()) return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open GeoTIFF...", "Ctrl+O")) {
            state.open_requested = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Exit")) state.quit_requested = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Image header", nullptr, &state.show_header);
        ImGui::MenuItem("Preview", nullptr, &state.show_preview);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("About")) state.about_requested = true;
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void draw_about(State& state) {
    if (state.about_requested) {
        ImGui::OpenPopup("About GeoLabeller");
        state.about_requested = false;
    }
    const ImVec2 centre = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(centre, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("About GeoLabeller", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    static const raster::Versions versions = raster::versions();
    ImGui::Text("GeoLabeller, C++ draft %s", geolabeller::version());
    ImGui::TextDisabled("A first draft. The released app is the Python one.");
    ImGui::Separator();
    ImGui::Text("GDAL %s (%d formats)", versions.gdal.c_str(),
                static_cast<int>(versions.drivers.size()));
    ImGui::Text("PROJ %s", versions.proj.c_str());
    ImGui::Text("Dear ImGui %s", IMGUI_VERSION);
    int glfw_major = 0;
    int glfw_minor = 0;
    int glfw_patch = 0;
    glfwGetVersion(&glfw_major, &glfw_minor, &glfw_patch);
    ImGui::Text("GLFW %d.%d.%d", glfw_major, glfw_minor, glfw_patch);
    ImGui::Text("OpenGL %s",
                reinterpret_cast<const char*>(glGetString(GL_VERSION)));
    // Not wrapped text: a window that sizes itself to its content has no
    // width to wrap to on its first frame, and is placed by that frame.
    ImGui::TextUnformatted(
        reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    ImGui::Separator();
    if (ImGui::Button("Close", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// The header on the left, the picture in the rest - until the user has
// arranged the panels their own way (kept in the layout file).
void first_layout(ImGuiID dockspace, const ImGuiViewport* viewport) {
    if (ImGui::DockBuilderGetNode(dockspace) != nullptr) return;
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, viewport->WorkSize);
    ImGuiID left = 0;
    ImGuiID rest = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.32f, &left, &rest);
    ImGui::DockBuilderDockWindow("Image header", left);
    ImGui::DockBuilderDockWindow("Preview", rest);
    ImGui::DockBuilderFinish(dockspace);
}

void draw_frame(State& state) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImGuiID dockspace = ImGui::GetID("GeoLabellerDock");
    first_layout(dockspace, viewport);
    ImGui::DockSpaceOverViewport(dockspace, viewport);

    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, ImGuiInputFlags_RouteGlobal)) {
        state.open_requested = true;
    }
    draw_menu(state);
    draw_header(state);
    draw_preview(state);
    draw_about(state);
}

void glfw_error(int code, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, description);
}

}  // namespace

int run(const Options& options) {
    const bool for_picture = options.screenshot_path.has_value();

    glfwSetErrorCallback(glfw_error);
    if (!glfwInit()) return 2;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    const std::string title =
        std::string("GeoLabeller (C++ draft ") + geolabeller::version() + ")";
    GLFWwindow* window =
        glfwCreateWindow(1280, 800, title.c_str(), nullptr, nullptr);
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
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    // The panel layout is remembered per user - except for a test picture,
    // which neither reads nor writes anything of the user's.
    static std::string layout_file;
    io.IniFilename = nullptr;
    if (!for_picture) {
        std::error_code ignored;
        std::filesystem::create_directories(settings_dir(), ignored);
        layout_file = to_utf8(settings_dir() / "layout.ini");
        io.IniFilename = layout_file.c_str();
    }

    float scale_x = 1.0f;
    float scale_y = 1.0f;
    glfwGetWindowContentScale(window, &scale_x, &scale_y);
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(scale_x);
    style.FontScaleDpi = scale_x;
    const char* system_font = "C:\\Windows\\Fonts\\segoeui.ttf";
    if (std::filesystem::exists(system_font)) {
        io.Fonts->AddFontFromFileTTF(system_font, 17.0f);
    }

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330 core");
    NFD_Init();

    State state;
    state.about_requested = options.show_about;
    if (options.open_path) open_image(state, *options.open_path);

    // Drawn when something happens, not every frame: a labelling tool sits
    // idle most of the time and should not keep the GPU busy. An event is
    // followed by a few frames so ImGui's own transitions finish.
    int frames_owed = 3;
    int frame = 0;
    int exit_code = 0;
    while (!glfwWindowShouldClose(window)) {
        if (for_picture || frames_owed > 0) {
            glfwPollEvents();
            if (frames_owed > 0) --frames_owed;
        } else {
            glfwWaitEventsTimeout(0.5);
            frames_owed = 2;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        draw_frame(state);
        ImGui::Render();

        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(window, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.10f, 0.11f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        if (for_picture && ++frame >= kScreenshotFrame) {
            if (!save_back_buffer_png(*options.screenshot_path, width, height)) {
                exit_code = 3;
            }
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        glfwSwapBuffers(window);

        // After the frame: a native dialog runs its own event loop.
        if (state.open_requested) {
            state.open_requested = false;
            ask_for_image(state);
            frames_owed = 3;
        }
        if (state.quit_requested) glfwSetWindowShouldClose(window, GLFW_TRUE);
    }

    release(state.image);
    NFD_Quit();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return exit_code;
}

}  // namespace geolabeller::app
