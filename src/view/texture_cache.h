#pragma once

// The textures of the pictures the Snippet Editor and Model Review draw -
// a strip of thumbnails, a page of chips - each uploaded once and kept
// while it is drawn, within a budget of bytes on the graphics card.
//
// A picture is known by itself (the loader's shared picture), not by the
// key it was asked under, so one picture shown for two keys is one
// texture. The upload and the release are given - render's OpenGL ones in
// the window, counting ones in a test - so this bookkeeping is tested
// without a window.
//
// Textures drawn this frame are never given up, whatever the budget: a
// page bigger than the budget is still drawn whole. At end_frame the least
// recently drawn go until the rest fit.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <unordered_map>

#include "raster/snippet_read.h"

namespace geolabeller::view {

class TextureCache {
public:
    // 256 MB: some 1,300 snippets of 224 px, as four bytes a pixel.
    static constexpr size_t kBudgetBytes = 256u * 1024u * 1024u;

    // ``upload`` makes a texture of a picture and gives its name (0 for
    // none); ``release`` deletes one. Both are called on the window's
    // thread.
    TextureCache(std::function<unsigned(const raster::RgbImage&)> upload,
                 std::function<void(unsigned)> release,
                 size_t budget_bytes = kBudgetBytes);
    ~TextureCache();
    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    // The texture of ``picture``, uploaded the first time it is asked
    // for; 0 for no picture. Marks it drawn this frame.
    unsigned texture_of(const std::shared_ptr<const raster::RgbImage>& picture);
    // The frame is drawn: give up the least recently drawn textures until
    // the rest fit the budget, keeping every one drawn this frame.
    void end_frame();
    // Every texture given up (the window's context going, or a cleared
    // cache).
    void clear();

    size_t count() const { return entries_.size(); }
    size_t bytes() const { return bytes_; }

private:
    struct Entry {
        const raster::RgbImage* key = nullptr;
        // The picture, held weakly: gone, its address may be another's.
        std::weak_ptr<const raster::RgbImage> picture;
        unsigned texture = 0;
        size_t bytes = 0;
        std::uint64_t frame = 0;    // the last frame it was drawn in
    };
    void drop(std::list<Entry>::iterator entry);

    std::function<unsigned(const raster::RgbImage&)> upload_;
    std::function<void(unsigned)> release_;
    size_t budget_;
    // Least recently drawn first.
    std::list<Entry> entries_;
    std::unordered_map<const raster::RgbImage*, std::list<Entry>::iterator>
        index_;
    size_t bytes_ = 0;
    std::uint64_t frame_ = 1;
};

}  // namespace geolabeller::view
