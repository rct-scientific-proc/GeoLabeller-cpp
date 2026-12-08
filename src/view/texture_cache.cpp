#include "view/texture_cache.h"

#include <utility>

namespace geolabeller::view {

TextureCache::TextureCache(
    std::function<unsigned(const raster::RgbImage&)> upload,
    std::function<void(unsigned)> release, size_t budget_bytes)
    : upload_(std::move(upload)),
      release_(std::move(release)),
      budget_(budget_bytes) {}

TextureCache::~TextureCache() { clear(); }

void TextureCache::drop(std::list<Entry>::iterator entry) {
    if (entry->texture != 0 && release_) release_(entry->texture);
    bytes_ -= entry->bytes;
    index_.erase(entry->key);
    entries_.erase(entry);
}

unsigned TextureCache::texture_of(
    const std::shared_ptr<const raster::RgbImage>& picture) {
    if (!picture || picture->width <= 0 || picture->height <= 0) return 0;
    const auto found = index_.find(picture.get());
    if (found != index_.end()) {
        const auto entry = found->second;
        // The same picture, not another at an address a gone one had.
        if (entry->picture.lock() == picture) {
            entry->frame = frame_;
            entries_.splice(entries_.end(), entries_, entry);
            return entry->texture;
        }
        drop(entry);
    }
    Entry entry;
    entry.key = picture.get();
    entry.picture = picture;
    entry.texture = upload_ ? upload_(*picture) : 0;
    // As the card holds it: four bytes a pixel.
    entry.bytes = static_cast<size_t>(picture->width) * picture->height * 4;
    entry.frame = frame_;
    bytes_ += entry.bytes;
    entries_.push_back(std::move(entry));
    index_[picture.get()] = std::prev(entries_.end());
    return entries_.back().texture;
}

void TextureCache::end_frame() {
    // A texture whose picture is gone is no use to anyone.
    for (auto it = entries_.begin(); it != entries_.end();) {
        const auto next = std::next(it);
        if (it->picture.expired() && it->frame != frame_) drop(it);
        it = next;
    }
    while (bytes_ > budget_ && !entries_.empty() &&
           entries_.front().frame != frame_) {
        drop(entries_.begin());
    }
    ++frame_;
}

void TextureCache::clear() {
    while (!entries_.empty()) drop(entries_.begin());
}

}  // namespace geolabeller::view
