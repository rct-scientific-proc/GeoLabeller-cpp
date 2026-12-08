#include "app/screenshot.h"

#include <cstdint>
#include <cstring>
#include <vector>

#include <glad/glad.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace geolabeller::app {

bool save_back_buffer_png(const std::string& path, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    const size_t row = static_cast<size_t>(width) * 4;
    std::vector<std::uint8_t> pixels(row * static_cast<size_t>(height));
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    // OpenGL's first row is the bottom one; a PNG's is the top.
    std::vector<std::uint8_t> flipped(pixels.size());
    for (int y = 0; y < height; ++y) {
        std::memcpy(flipped.data() + row * static_cast<size_t>(y),
                    pixels.data() + row * static_cast<size_t>(height - 1 - y),
                    row);
    }
    for (size_t i = 3; i < flipped.size(); i += 4) flipped[i] = 255;
    return stbi_write_png(path.c_str(), width, height, 4, flipped.data(),
                          static_cast<int>(row)) != 0;
}

}  // namespace geolabeller::app
