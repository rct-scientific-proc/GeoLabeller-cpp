#pragma once

// A picture drawn as it is - a label's snippet beside the cursor, the two
// of a pair of close labels - held as one OpenGL texture. It belongs to
// the thread that owns the window's context, and must be gone before the
// context is.

#include <cstdint>

#include "raster/snippet_read.h"

namespace geolabeller::render {

class Picture {
public:
    Picture() = default;
    ~Picture();
    Picture(const Picture&) = delete;
    Picture& operator=(const Picture&) = delete;
    Picture(Picture&& other) noexcept;
    Picture& operator=(Picture&& other) noexcept;

    // Rows top to bottom, three bytes a pixel: red, green, blue. Nothing
    // to draw (no pixels) leaves it empty.
    // ``smooth``: blended between pixels when drawn larger or smaller;
    // else each pixel a square (a snippet zoomed in to be painted on).
    void set_rgb(int width, int height, const std::uint8_t* rgb,
                 bool smooth = true);
    // Four bytes a pixel, the fourth how opaque (not premultiplied): a
    // layer drawn over another, such as a snippet's masks.
    void set_rgba(int width, int height, const std::uint8_t* rgba,
                  bool smooth = true);
    void clear();
    // Give up the texture without deleting it: its name, now the caller's.
    unsigned release();

    explicit operator bool() const { return texture_ != 0; }
    // The texture's name, as the window's drawing takes it.
    unsigned texture() const { return texture_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void upload(int width, int height, const std::uint8_t* pixels, bool alpha,
                bool smooth);

    unsigned texture_ = 0;
    int width_ = 0;
    int height_ = 0;
};

// A texture of ``picture`` for view::TextureCache, made as Picture makes
// one; 0 for an empty picture. And its deletion.
unsigned upload_rgb_texture(const raster::RgbImage& picture);
void release_texture(unsigned texture);

}  // namespace geolabeller::render
