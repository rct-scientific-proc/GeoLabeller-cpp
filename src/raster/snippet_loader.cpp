#include "raster/snippet_loader.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "raster/source.h"

namespace geolabeller::raster {

namespace {

// Python's int(round(value)): halves to the even neighbour.
long long python_round(double value) {
    return static_cast<long long>(std::nearbyint(value));
}

std::optional<RgbImage> read_one(const std::string& path, double pixel_x,
                                 double pixel_y, int size_px,
                                 const DisplaySettings& settings) {
    RgbImage out;
    if (read_label_snippet(path, pixel_x, pixel_y, size_px, settings, out) ==
        ReadResult::Drawn) {
        return out;
    }
    return std::nullopt;
}

}  // namespace

std::vector<std::optional<RgbImage>> read_label_snippets(
    const std::string& path,
    const std::vector<std::pair<double, double>>& centres, int size_px,
    const DisplaySettings& settings) {
    std::vector<std::optional<RgbImage>> out(centres.size());
    if (centres.empty()) return out;
    Source* source = thread_source(path);
    if (source == nullptr) return out;      // a bad file costs its chips
    // Top row first, then left to right: the file's blocks in order.
    std::vector<size_t> order(centres.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return std::make_pair(centres[a].second, centres[a].first) <
               std::make_pair(centres[b].second, centres[b].first);
    });
    for (const size_t i : order) {
        try {
            RgbImage picture;
            if (read_label_snippet(*source, centres[i].first,
                                   centres[i].second, size_px, settings,
                                   picture) == ReadResult::Drawn) {
                out[i] = std::move(picture);
            }
        } catch (...) {
            // One chip that cannot be read; the others still are.
        }
    }
    return out;
}

SnippetLoader::SnippetLoader(int threads, SnippetReader reader,
                             SnippetBatchReader batch_reader,
                             std::function<void()> wake, size_t cache_bytes)
    : reader_(reader ? std::move(reader) : SnippetReader(read_one)),
      batch_reader_(batch_reader ? std::move(batch_reader)
                                 : SnippetBatchReader(read_label_snippets)),
      wake_(std::move(wake)),
      cache_limit_(cache_bytes) {
    const int machine =
        std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1);
    const int count = std::max(1, std::min(threads, machine));
    for (int i = 0; i < count; ++i) threads_.emplace_back([this] { work(); });
}

SnippetLoader::~SnippetLoader() {
    {
        std::lock_guard hold(lock_);
        stopping_ = true;
        queued_.clear();
        tokens_.clear();
    }
    has_work_.notify_all();
    for (std::thread& thread : threads_) thread.join();
}

std::string SnippetLoader::content_key(const std::string& path,
                                       double pixel_x, double pixel_y,
                                       int size_px,
                                       const DisplaySettings& settings) const {
    // The settings are part of what a snippet looks like: a change of them
    // is a miss, not a stale picture.
    return path + '\n' + std::to_string(python_round(pixel_x)) + '\n' +
           std::to_string(python_round(pixel_y)) + '\n' +
           std::to_string(size_px) + '\n' + settings.to_json().dump() + '\n' +
           salt_;
}

Picture SnippetLoader::cache_find(const std::string& content) {
    const auto found = cache_index_.find(content);
    if (found == cache_index_.end()) return nullptr;
    // The most recently used goes last.
    cache_.splice(cache_.end(), cache_, found->second);
    return found->second->picture;
}

void SnippetLoader::cache_store(const std::string& content, Picture picture) {
    const auto found = cache_index_.find(content);
    if (found != cache_index_.end()) {
        cache_bytes_ -= found->second->picture->rgb.size();
        cache_.erase(found->second);
        cache_index_.erase(found);
    }
    cache_bytes_ += picture->rgb.size();
    cache_.push_back({content, std::move(picture)});
    cache_index_[content] = std::prev(cache_.end());
    // The oldest go until it fits, but never the last one.
    while (cache_bytes_ > cache_limit_ && cache_.size() > 1) {
        cache_bytes_ -= cache_.front().picture->rgb.size();
        cache_index_.erase(cache_.front().content);
        cache_.pop_front();
    }
}

void SnippetLoader::queue(Job job) {
    job.order = ++order_;
    queued_.push_back(std::move(job));
}

bool SnippetLoader::request(SnippetKey key, const std::string& path,
                            double pixel_x, double pixel_y, int size_px,
                            const DisplaySettings& settings) {
    {
        std::lock_guard hold(lock_);
        std::string content =
            content_key(path, pixel_x, pixel_y, size_px, settings);
        if (Picture cached = cache_find(content)) {
            // An older read of this key still in flight is superseded:
            // left current, it would land later and put a stale picture
            // over the right one.
            tokens_.erase(key);
            ready_.push_back({key, std::move(cached)});
            return true;
        }
        const std::uint64_t token = ++counter_;
        tokens_[key] = token;
        Job job;
        job.path = path;
        job.size_px = size_px;
        job.settings = settings;
        job.single = true;
        job.wants.push_back({key, pixel_x, pixel_y, token, std::move(content)});
        queue(std::move(job));
    }
    has_work_.notify_one();
    return false;
}

void SnippetLoader::request_many(const std::vector<Item>& items, int size_px) {
    {
        std::lock_guard hold(lock_);
        struct Pending {
            const Item* item;
            Want want;
        };
        std::vector<Pending> pending;
        for (const Item& item : items) {
            std::string content = content_key(item.path, item.pixel_x,
                                              item.pixel_y, size_px,
                                              item.settings);
            if (Picture cached = cache_find(content)) {
                tokens_.erase(item.key);
                ready_.push_back({item.key, std::move(cached)});
                continue;
            }
            const std::uint64_t token = ++counter_;
            tokens_[item.key] = token;
            pending.push_back({&item, {item.key, item.pixel_x, item.pixel_y,
                                       token, std::move(content)}});
        }
        for (size_t start = 0, band = 0; start < pending.size();
             start += kBand, ++band) {
            const size_t end = std::min(pending.size(), start + kBand);
            // By image, in the order each image first comes.
            std::vector<std::string> images;
            for (size_t i = start; i < end; ++i) {
                const std::string& path = pending[i].item->path;
                if (std::find(images.begin(), images.end(), path) ==
                    images.end()) {
                    images.push_back(path);
                }
            }
            for (const std::string& path : images) {
                std::vector<const Pending*> group;
                for (size_t i = start; i < end; ++i) {
                    if (pending[i].item->path == path) group.push_back(&pending[i]);
                }
                for (size_t i = 0; i < group.size(); i += kChunk) {
                    Job job;
                    job.path = path;
                    job.size_px = size_px;
                    // The chunk is read under its first chip's settings:
                    // one image's chips share them.
                    job.settings = group[i]->item->settings;
                    job.priority = -static_cast<long>(band);
                    for (size_t j = i; j < std::min(group.size(), i + kChunk);
                         ++j) {
                        job.wants.push_back(group[j]->want);
                    }
                    queue(std::move(job));
                }
            }
        }
    }
    has_work_.notify_all();
}

void SnippetLoader::reprioritise(const std::function<long(SnippetKey)>& rank) {
    {
        std::lock_guard hold(lock_);
        for (Job& job : queued_) {
            if (job.single || job.wants.empty()) continue;
            long nearest = rank(job.wants.front().key);
            for (const Want& want : job.wants) {
                nearest = std::min(nearest, rank(want.key));
            }
            job.priority = -nearest;
            // Taken off the pool and started again: behind the others of
            // its new priority.
            job.order = ++order_;
        }
    }
    has_work_.notify_all();
}

std::vector<SnippetDelivery> SnippetLoader::take_ready() {
    std::lock_guard hold(lock_);
    for (Arrival& arrival : arrived_) {
        const auto token = tokens_.find(arrival.key);
        if (token == tokens_.end() || token->second != arrival.token) {
            continue;   // superseded while reading; a newer one is coming
        }
        tokens_.erase(token);
        if (arrival.picture) cache_store(arrival.content, arrival.picture);
        ready_.push_back({arrival.key, std::move(arrival.picture)});
    }
    arrived_.clear();
    return std::exchange(ready_, {});
}

void SnippetLoader::cancel(SnippetKey key) {
    std::lock_guard hold(lock_);
    tokens_.erase(key);
}

void SnippetLoader::cancel_all() {
    std::lock_guard hold(lock_);
    // Clearing the tokens disarms whatever is being read; what is queued
    // is not read at all.
    tokens_.clear();
    queued_.clear();
}

void SnippetLoader::shutdown() {
    std::unique_lock hold(lock_);
    tokens_.clear();
    queued_.clear();
    went_idle_.wait(hold, [this] { return busy_ == 0; });
    // Nothing more is delivered.
    arrived_.clear();
    ready_.clear();
}

void SnippetLoader::set_cache_salt(std::string salt) {
    std::lock_guard hold(lock_);
    salt_ = std::move(salt);
}

void SnippetLoader::clear_cache() {
    std::lock_guard hold(lock_);
    cache_.clear();
    cache_index_.clear();
    cache_bytes_ = 0;
}

bool SnippetLoader::is_current(SnippetKey key, std::uint64_t token) const {
    std::lock_guard hold(lock_);
    const auto found = tokens_.find(key);
    return found != tokens_.end() && found->second == token;
}

size_t SnippetLoader::cache_count() const {
    std::lock_guard hold(lock_);
    return cache_.size();
}

size_t SnippetLoader::cache_bytes() const {
    std::lock_guard hold(lock_);
    return cache_bytes_;
}

bool SnippetLoader::idle() const {
    std::lock_guard hold(lock_);
    return queued_.empty() && busy_ == 0;
}

void SnippetLoader::work() {
    for (;;) {
        Job job;
        std::vector<Want> live;
        {
            std::unique_lock hold(lock_);
            has_work_.wait(hold, [this] { return stopping_ || !queued_.empty(); });
            if (stopping_) return;
            const auto best = std::min_element(
                queued_.begin(), queued_.end(), [](const Job& a, const Job& b) {
                    return a.priority != b.priority ? a.priority > b.priority
                                                    : a.order < b.order;
                });
            job = std::move(*best);
            queued_.erase(best);
            // A chip whose request was cancelled or superseded before its
            // read is not read: that is what makes cancelling mean
            // anything.
            for (Want& want : job.wants) {
                const auto token = tokens_.find(want.key);
                if (token != tokens_.end() && token->second == want.token) {
                    live.push_back(std::move(want));
                }
            }
            if (live.empty()) continue;
            ++busy_;
        }
        std::vector<Picture> pictures(live.size());
        try {
            if (job.single) {
                if (auto picture = reader_(job.path, live[0].pixel_x,
                                           live[0].pixel_y, job.size_px,
                                           job.settings)) {
                    pictures[0] =
                        std::make_shared<const RgbImage>(std::move(*picture));
                }
            } else {
                std::vector<std::pair<double, double>> centres;
                for (const Want& want : live) {
                    centres.emplace_back(want.pixel_x, want.pixel_y);
                }
                auto read = batch_reader_(job.path, centres, job.size_px,
                                          job.settings);
                for (size_t i = 0; i < live.size() && i < read.size(); ++i) {
                    if (read[i]) {
                        pictures[i] =
                            std::make_shared<const RgbImage>(std::move(*read[i]));
                    }
                }
            }
        } catch (...) {
            // Never die silently in a worker: each chip arrives with no
            // picture.
        }
        {
            std::lock_guard hold(lock_);
            for (size_t i = 0; i < live.size(); ++i) {
                arrived_.push_back({live[i].key, live[i].token,
                                    std::move(live[i].content),
                                    std::move(pictures[i])});
            }
            --busy_;
        }
        went_idle_.notify_all();
        if (wake_) wake_();
    }
}

}  // namespace geolabeller::raster
