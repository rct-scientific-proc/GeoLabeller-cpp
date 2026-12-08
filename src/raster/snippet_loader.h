#pragma once

// Label snippets read off the window's thread: the Python app's
// SnippetLoader (app/snippets.py).
//
// A caller asks for a picture by a key of its own (a label id, a chip) and
// collects what has arrived once a frame (take_ready). For each key only
// the newest request counts: an older one still queued is never read, and
// one already being read is thrown away when it lands. Pictures are kept
// in a cache of 64 MB by what they show - file, pixel, size, the Display
// Settings they were drawn under, and the reader's salt - so a list
// filtered again, or a page turned back, is served from memory, at once.
//
// request_many reads many chips of one image a file opening at a time
// (kChunk chips a read), the earlier items first (kBand at a time): a page
// of Model Review chips, the rows in view first. reprioritise puts the
// queued chunks in a new order when the view scrolls.

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/display_settings.h"
#include "raster/snippet_read.h"

namespace geolabeller::raster {

using SnippetKey = std::int64_t;
using Picture = std::shared_ptr<const RgbImage>;

// What arrived for a key: the picture, or none (nothing there to draw, or
// the file could not be read).
struct SnippetDelivery {
    SnippetKey key = 0;
    Picture picture;
};

// One snippet read: read_label_snippet, or a reader of its own (the hover
// snippet's map-oriented read). Called on a worker thread.
using SnippetReader = std::function<std::optional<RgbImage>(
    const std::string& path, double pixel_x, double pixel_y, int size_px,
    const DisplaySettings& settings)>;

// Many snippets of one image: the file opened once, the windows read in
// row order (read_label_snippets). One answer per centre, in their order.
using SnippetBatchReader = std::function<std::vector<std::optional<RgbImage>>(
    const std::string& path,
    const std::vector<std::pair<double, double>>& centres, int size_px,
    const DisplaySettings& settings)>;

// The Python app's read_label_snippets: read_label_snippet for every
// centre, the file opened once (this thread's own handle) and the windows
// read top row first.
std::vector<std::optional<RgbImage>> read_label_snippets(
    const std::string& path,
    const std::vector<std::pair<double, double>>& centres, int size_px,
    const DisplaySettings& settings);

class SnippetLoader {
public:
    // Budgeted in bytes, not pictures: a 512 px snippet is 786 KB and a
    // 64 px one 12 KB. 64 MB holds some 5,000 of the default 224 px ones.
    static constexpr size_t kCacheBytes = 64u * 1024u * 1024u;
    static constexpr size_t kChunk = 16;    // chips a read of one file
    static constexpr size_t kBand = 48;     // grouped by image within this many

    struct Item {
        SnippetKey key = 0;
        std::string path;
        double pixel_x = 0.0;
        double pixel_y = 0.0;
        DisplaySettings settings;
    };

    // ``threads``: at most this many, and one fewer than the machine has.
    // ``reader`` / ``batch_reader``: what reads; unset, read_label_snippet
    // and read_label_snippets. ``wake`` is called on a worker thread when
    // something is ready to take, so a window that sleeps wakes up.
    explicit SnippetLoader(int threads = 4, SnippetReader reader = {},
                           SnippetBatchReader batch_reader = {},
                           std::function<void()> wake = {},
                           size_t cache_bytes = kCacheBytes);
    ~SnippetLoader();
    SnippetLoader(const SnippetLoader&) = delete;
    SnippetLoader& operator=(const SnippetLoader&) = delete;

    // Ask for one snippet. Served from the cache, it is ready to take at
    // once (and true is returned); otherwise it is read on a worker.
    bool request(SnippetKey key, const std::string& path, double pixel_x,
                 double pixel_y, int size_px, const DisplaySettings& settings);
    // Pictures for many chips, in the order given: cache hits ready at
    // once, the rest read by image, kChunk a read, earlier ones first.
    void request_many(const std::vector<Item>& items, int size_px);
    // The queued chunks in a new order: ``rank(key)`` is how far a chip is
    // from what is in view, and the chunk with the nearest reads first. A
    // chunk being read is left alone.
    void reprioritise(const std::function<long(SnippetKey)>& rank);

    // What has arrived since the last call, in the order it arrived.
    std::vector<SnippetDelivery> take_ready();

    // Forget one request: it is not read if still queued, and not
    // delivered if being read.
    void cancel(SnippetKey key);
    // Forget every request (a filter changed, a page turned): what is
    // queued is dropped, what is being read is thrown away when it lands.
    void cancel_all();
    // cancel_all, then wait for the reads in progress to finish. The
    // loader serves again afterwards.
    void shutdown();

    // Tell pictures apart by what the reader does differently from now on
    // (the hover snippet's look): every picture read under another salt is
    // a miss.
    void set_cache_salt(std::string salt);
    // Drop every cached picture.
    void clear_cache();

    // Is this the newest request for ``key``?
    bool is_current(SnippetKey key, std::uint64_t token) const;

    // What the cache holds: pictures and bytes.
    size_t cache_count() const;
    size_t cache_bytes() const;
    // Nothing queued and nothing being read.
    bool idle() const;
    int thread_count() const { return static_cast<int>(threads_.size()); }

private:
    struct Want {
        SnippetKey key = 0;
        double pixel_x = 0.0;
        double pixel_y = 0.0;
        std::uint64_t token = 0;
        std::string content;
    };
    // One read job: a single snippet (single = true, one want) or a chunk
    // of one image's chips.
    struct Job {
        std::string path;
        int size_px = 0;
        DisplaySettings settings;
        std::vector<Want> wants;
        bool single = false;
        long priority = 0;          // higher first
        std::uint64_t order = 0;    // then the earlier
    };
    struct Arrival {
        SnippetKey key = 0;
        std::uint64_t token = 0;
        std::string content;
        Picture picture;
    };
    struct Cached {
        std::string content;
        Picture picture;
    };

    std::string content_key(const std::string& path, double pixel_x,
                            double pixel_y, int size_px,
                            const DisplaySettings& settings) const;
    // With lock_ held.
    Picture cache_find(const std::string& content);
    void cache_store(const std::string& content, Picture picture);
    void queue(Job job);
    void work();

    SnippetReader reader_;
    SnippetBatchReader batch_reader_;
    std::function<void()> wake_;
    size_t cache_limit_;

    mutable std::mutex lock_;
    std::condition_variable has_work_;
    std::condition_variable went_idle_;
    bool stopping_ = false;
    std::unordered_map<SnippetKey, std::uint64_t> tokens_;
    std::uint64_t counter_ = 0;
    std::uint64_t order_ = 0;
    std::vector<Job> queued_;
    int busy_ = 0;
    std::vector<Arrival> arrived_;
    std::vector<SnippetDelivery> ready_;
    std::string salt_;
    // Least recently used first.
    std::list<Cached> cache_;
    std::unordered_map<std::string, std::list<Cached>::iterator> cache_index_;
    size_t cache_bytes_ = 0;
    std::vector<std::thread> threads_;
};

}  // namespace geolabeller::raster
