#pragma once

// Reading pixels off the window's thread.
//
// A few worker threads, each with its own handles on the files it reads.
// The map says what it wants drawn, most wanted first, and says so again
// whenever the view moves: what is no longer wanted and not yet started is
// simply never read. Results are collected by the window's thread once a
// frame. Other work that must not block the window (a header scan, the
// values under the cursor) is posted as a job.

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "core/display_settings.h"
#include "raster/display_read.h"
#include "raster/source.h"

namespace geolabeller::raster {

struct TileRequest {
    std::uint64_t id = 0;       // the caller's name for it; never reused
    std::string path;
    Window window;              // stored pixels
    int out_width = 0;
    int out_height = 0;
    DisplaySettings settings;
    // Also work out where the picture's data is (data_fraction): asked of
    // the one whole-image picture an image is framed by.
    bool want_fraction = false;
};

struct TileResult {
    std::uint64_t id = 0;
    ReadResult result = ReadResult::Failed;
    Pixels pixels;
    std::string error;
    std::optional<DataFraction> fraction;
};

class TileLoader {
public:
    // ``wake`` is called (on a worker thread) when a result or a finished
    // job is waiting, so a window that sleeps between events wakes up.
    explicit TileLoader(int threads = 0, std::function<void()> wake = {});
    ~TileLoader();
    TileLoader(const TileLoader&) = delete;
    TileLoader& operator=(const TileLoader&) = delete;

    // What is wanted now, most wanted first. Replaces what was wanted
    // before. A request being read, or read and not yet collected, is not
    // started again.
    void want(std::vector<TileRequest> requests);

    // The results that arrived since the last call, at most ``limit``.
    std::vector<TileResult> take_results(size_t limit = SIZE_MAX);

    // True for a request being read or waiting to be collected.
    bool in_hand(std::uint64_t id) const;
    // Nothing waiting, nothing being read, nothing to collect.
    bool idle() const;
    size_t waiting() const;

    // Run ``job`` on a worker thread: ahead of the tiles when ``urgent``
    // (the user is waiting on it), after them otherwise.
    void post(std::function<void()> job, bool urgent = false);

    int thread_count() const { return static_cast<int>(threads_.size()); }

private:
    void work();

    std::function<void()> wake_;
    mutable std::mutex lock_;
    std::condition_variable has_work_;
    bool stopping_ = false;
    std::deque<std::function<void()>> urgent_;
    std::deque<std::function<void()>> background_;
    std::deque<TileRequest> wanted_;
    std::unordered_set<std::uint64_t> in_hand_;
    std::vector<TileResult> results_;
    int busy_ = 0;
    std::vector<std::thread> threads_;
};

}  // namespace geolabeller::raster
