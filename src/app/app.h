#pragma once

#include <optional>
#include <string>

namespace geolabeller::app {

struct Options {
    // An image to open at start (UTF-8 path).
    std::optional<std::string> open_path;
    // Draw a few frames, save the window to this PNG and exit. Nothing the
    // user has remembered (the window layout) is read or written.
    std::optional<std::string> screenshot_path;
    // Start with Help > About open, so a test picture can show it.
    bool show_about = false;
};

// Run the window until it is closed. The process exit code.
int run(const Options& options);

}  // namespace geolabeller::app
