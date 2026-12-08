#pragma once

// Work off the UI thread: training, suggesting, saving snippets. The C++
// counterpart of the Python app's app/model_review/training.py.
//
// The window builds a job - a callable taking (progress, stop) and
// returning a result - and hands it to a LearnTask, which runs it on a
// thread of its own (not the snippet loader's pool: a training is seconds
// of work, and the image window's reads share that pool). The window asks,
// once a frame, for the latest progress, and when it is finished for the
// result or why it failed:
//
//   - "Stopped." when stop() was heard (LearnCancelled);
//   - the words of a refusal, as they are (LearnRefused: too little to
//     learn from);
//   - "Failed: <what>" for anything else.
//
// stop() asks the job to stop at its next look; destroying the task stops
// it and waits for the thread.

#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/chip_source.h"
#include "learn/chip_learner.h"

namespace geolabeller::learn {

struct TaskProgress {
    std::string text;
    std::int64_t done = 0;
    std::int64_t total = 0;     // 0 = not known
};

template <class Result>
class LearnTask {
public:
    using Job = std::function<Result(const LearnProgress&, const LearnStop&)>;

    // Starts at once.
    explicit LearnTask(Job job) : job_(std::move(job)) {
        thread_ = std::thread([this] { run(); });
    }
    ~LearnTask() {
        stop();
        if (thread_.joinable()) thread_.join();
    }
    LearnTask(const LearnTask&) = delete;
    LearnTask& operator=(const LearnTask&) = delete;

    void stop() { stop_ = true; }
    bool stopping() const { return stop_; }
    bool finished() const { return finished_; }
    // Wait for the job to end.
    void wait() {
        if (thread_.joinable()) thread_.join();
    }

    // What the job last said.
    TaskProgress progress() const {
        std::lock_guard hold(lock_);
        return progress_;
    }
    // Everything it said, in order (for the tests and a log).
    std::vector<TaskProgress> said() const {
        std::lock_guard hold(lock_);
        return said_;
    }

    // Once finished: the result, or nothing and why in failure().
    std::optional<Result>& result() { return result_; }
    const std::string& failure() const { return failure_; }

private:
    void run() {
        const LearnProgress progress = [this](const std::string& text,
                                              std::int64_t done,
                                              std::int64_t total) {
            std::lock_guard hold(lock_);
            progress_ = {text, done, total};
            said_.push_back(progress_);
        };
        const LearnStop stop = [this] { return stop_.load(); };
        try {
            result_ = job_(progress, stop);
        } catch (const LearnCancelled&) {
            failure_ = "Stopped.";
        } catch (const LearnRefused& refused) {
            failure_ = refused.what();
        } catch (const std::exception& e) {
            failure_ = std::string("Failed: ") + e.what();
        } catch (...) {
            failure_ = "Failed: an unknown error";
        }
        finished_ = true;
    }

    Job job_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> finished_{false};
    mutable std::mutex lock_;
    TaskProgress progress_;
    std::vector<TaskProgress> said_;
    std::optional<Result> result_;
    std::string failure_;
};

// A place to suggest for, with the caller's key for it (a chip's key).
struct KeyedPlace {
    std::int64_t key = 0;
    ChipPlace place;
};

struct TrainOutcome {
    TrainingReport report;          // with suggested set
    KeyedSuggestions suggestions;   // the places' order; unreadable left out
};

// Train, then suggest for ``places`` (train_job). The learner must outlive
// the task and not be touched while it runs.
LearnTask<TrainOutcome>::Job train_job(ChipLearner& learner,
                                       std::vector<LearnExample> examples,
                                       std::vector<KeyedPlace> places);

// Suggest with the head as trained (suggest_job).
LearnTask<KeyedSuggestions>::Job suggest_job(ChipLearner& learner,
                                             std::vector<KeyedPlace> places);

// Read every place into the store ahead of time; how many could be read
// (save_job).
LearnTask<std::int64_t>::Job save_job(ChipSource& store,
                                      std::vector<ChipPlace> places,
                                      int chip_size);

}  // namespace geolabeller::learn
