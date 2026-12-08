#include "raster/tile_loader.h"

#include <algorithm>
#include <utility>

namespace geolabeller::raster {

TileLoader::TileLoader(int threads, std::function<void()> wake)
    : wake_(std::move(wake)) {
    if (threads <= 0) {
        // Up to four reads at once, as the Python app's load pool: the
        // decode is where the time goes, and it leaves the window a core.
        const int cores = static_cast<int>(std::thread::hardware_concurrency());
        threads = std::clamp(cores - 1, 2, 4);
    }
    for (int i = 0; i < threads; ++i) {
        threads_.emplace_back([this] { work(); });
    }
}

TileLoader::~TileLoader() {
    {
        std::lock_guard lock(lock_);
        stopping_ = true;
        wanted_.clear();
        urgent_.clear();
        background_.clear();
    }
    has_work_.notify_all();
    for (std::thread& thread : threads_) thread.join();
}

void TileLoader::want(std::vector<TileRequest> requests) {
    {
        std::lock_guard lock(lock_);
        wanted_.clear();
        for (TileRequest& request : requests) {
            if (in_hand_.count(request.id)) continue;
            wanted_.push_back(std::move(request));
        }
    }
    has_work_.notify_all();
}

std::vector<TileResult> TileLoader::take_results(size_t limit) {
    std::vector<TileResult> taken;
    std::lock_guard lock(lock_);
    if (results_.size() <= limit) {
        taken.swap(results_);
    } else {
        taken.assign(std::make_move_iterator(results_.begin()),
                     std::make_move_iterator(results_.begin() + limit));
        results_.erase(results_.begin(), results_.begin() + limit);
    }
    for (const TileResult& result : taken) in_hand_.erase(result.id);
    return taken;
}

bool TileLoader::in_hand(std::uint64_t id) const {
    std::lock_guard lock(lock_);
    return in_hand_.count(id) != 0;
}

bool TileLoader::idle() const {
    std::lock_guard lock(lock_);
    return busy_ == 0 && wanted_.empty() && urgent_.empty() &&
           background_.empty() && results_.empty();
}

size_t TileLoader::waiting() const {
    std::lock_guard lock(lock_);
    return wanted_.size() + static_cast<size_t>(busy_);
}

void TileLoader::post(std::function<void()> job, bool urgent) {
    {
        std::lock_guard lock(lock_);
        (urgent ? urgent_ : background_).push_back(std::move(job));
    }
    has_work_.notify_one();
}

void TileLoader::work() {
    std::unique_lock lock(lock_);
    for (;;) {
        has_work_.wait(lock, [this] {
            return stopping_ || !urgent_.empty() || !wanted_.empty() ||
                   !background_.empty();
        });
        if (stopping_) return;

        if (!urgent_.empty() || wanted_.empty()) {
            std::deque<std::function<void()>>& queue =
                !urgent_.empty() ? urgent_ : background_;
            std::function<void()> job = std::move(queue.front());
            queue.pop_front();
            ++busy_;
            lock.unlock();
            try {
                job();
            } catch (...) {
                // A job that fails costs its own result, not the thread.
            }
            lock.lock();
            --busy_;
            continue;
        }

        TileRequest request = std::move(wanted_.front());
        wanted_.pop_front();
        in_hand_.insert(request.id);
        ++busy_;
        lock.unlock();

        TileResult result;
        result.id = request.id;
        try {
            if (Source* source = thread_source(request.path, &result.error)) {
                result.result = read_display(
                    *source, request.window, request.out_width,
                    request.out_height, request.settings, result.pixels,
                    &result.error);
                if (result.result == ReadResult::Drawn &&
                    request.want_fraction) {
                    result.fraction = data_fraction(result.pixels);
                }
            }
        } catch (const std::exception& failure) {
            result.result = ReadResult::Failed;
            result.error = failure.what();
        }
        if (result.result != ReadResult::Drawn) result.pixels = Pixels{};

        lock.lock();
        --busy_;
        results_.push_back(std::move(result));
        lock.unlock();
        if (wake_) wake_();
        lock.lock();
    }
}

}  // namespace geolabeller::raster
