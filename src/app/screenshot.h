#pragma once

#include <string>

namespace geolabeller::app {

// Save the back buffer (what the next swap will show) as a PNG, ``width``
// by ``height`` framebuffer pixels. For drawing checks: a test run renders
// a few frames, saves one and exits.
bool save_back_buffer_png(const std::string& path, int width, int height);

}  // namespace geolabeller::app
