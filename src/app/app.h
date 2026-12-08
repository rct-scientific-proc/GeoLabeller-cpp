#pragma once

#include <optional>
#include <string>
#include <vector>

namespace geolabeller::app {

struct Options {
    // A project (.geolabel) or an image to open at start (UTF-8 path).
    std::optional<std::string> open_path;
    // Draw, save the window to this PNG and exit. Nothing the user has
    // remembered (settings, the window layout, a recovery copy) is read
    // or written.
    std::optional<std::string> screenshot_path;
    // Start with Help > About open, so a test picture can show it.
    bool show_about = false;
    // Steps run one after the other before the picture is taken, each
    // once the imagery has settled ("show:all", "mode:cycle", "next",
    // "click:400,300"; see Ui::run_command).
    std::vector<std::string> commands;
    int width = 1280;
    int height = 800;
    // With a picture: how long each step took to settle and what its
    // frames cost, written to stderr. For measuring a large project.
    bool timing = false;
    // With a picture: windows of their own as in a normal run (ImGui's
    // viewports). Without it a picture is of one window, every menu and
    // window inside it, so that the picture shows them.
    bool viewports = false;
};

// Run the window until it is closed. The process exit code.
int run(const Options& options);

}  // namespace geolabeller::app
