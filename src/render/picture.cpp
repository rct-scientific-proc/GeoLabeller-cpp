#include "render/picture.h"

#include <utility>

#include <glad/glad.h>

namespace geolabeller::render {

Picture::~Picture() { clear(); }

Picture::Picture(Picture&& other) noexcept
    : texture_(std::exchange(other.texture_, 0u)),
      width_(std::exchange(other.width_, 0)),
      height_(std::exchange(other.height_, 0)) {}

Picture& Picture::operator=(Picture&& other) noexcept {
    if (this != &other) {
        clear();
        texture_ = std::exchange(other.texture_, 0u);
        width_ = std::exchange(other.width_, 0);
        height_ = std::exchange(other.height_, 0);
    }
    return *this;
}

void Picture::set_rgb(int width, int height, const std::uint8_t* rgb,
                      bool smooth) {
    upload(width, height, rgb, false, smooth);
}

void Picture::set_rgba(int width, int height, const std::uint8_t* rgba,
                       bool smooth) {
    upload(width, height, rgba, true, smooth);
}

void Picture::upload(int width, int height, const std::uint8_t* pixels,
                     bool alpha, bool smooth) {
    if (width <= 0 || height <= 0 || pixels == nullptr) {
        clear();
        return;
    }
    if (texture_ == 0) glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    const GLint filter = smooth ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Three bytes a pixel: a row need not end on a multiple of four.
    GLint alignment = 4;
    glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, alpha ? GL_RGBA8 : GL_RGB8, width, height, 0,
                 alpha ? GL_RGBA : GL_RGB, GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    glBindTexture(GL_TEXTURE_2D, 0);
    width_ = width;
    height_ = height;
}

unsigned upload_rgb_texture(const raster::RgbImage& picture) {
    if (picture.width <= 0 || picture.height <= 0 || picture.rgb.empty()) {
        return 0;
    }
    Picture made;
    made.set_rgb(picture.width, picture.height, picture.rgb.data());
    // The texture is the cache's now, not the Picture's.
    const unsigned texture = made.texture();
    made.release();
    return texture;
}

void release_texture(unsigned texture) {
    if (texture != 0) glDeleteTextures(1, &texture);
}

unsigned Picture::release() {
    width_ = 0;
    height_ = 0;
    return std::exchange(texture_, 0u);
}

void Picture::clear() {
    if (texture_ != 0) glDeleteTextures(1, &texture_);
    texture_ = 0;
    width_ = 0;
    height_ = 0;
}

}  // namespace geolabeller::render
