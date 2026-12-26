// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace ge::commentary {

// A thread that runs jobs one at a time, in the order they were posted, for
// work that may wait on another process or on the render loop. Made by the
// first job and never joined, so a Worker must never be destroyed.
class Worker {
public:
    // A replaceable job describes what to do next once the current call
    // returns. Availability probes need only the latest session's attempt.
    void post(std::function<void()> job, bool replacePending = false) {
        std::lock_guard lk(mu_);
        if (replacePending) jobs_.clear();
        jobs_.push_back(std::move(job));
        if (!std::exchange(started_, true)) std::thread([this] { run(); }).detach();
        changed_.notify_all();
    }

    // Wait until nothing is left to run. False: `most` passed first.
    bool idle(std::chrono::milliseconds most) {
        std::unique_lock lk(mu_);
        return changed_.wait_for(lk, most, [this] { return jobs_.empty() && !busy_; });
    }

private:
    void run() {
        std::unique_lock lk(mu_);
        for (;;) {
            changed_.wait(lk, [this] { return !jobs_.empty(); });
            std::function<void()> job = std::move(jobs_.front());
            jobs_.pop_front();
            busy_ = true;
            lk.unlock();
            job();
            job = nullptr;  // what it held goes before anyone is told it is done
            lk.lock();
            busy_ = false;
            changed_.notify_all();
        }
    }

    std::mutex mu_;
    std::condition_variable changed_;
    std::deque<std::function<void()>> jobs_;
    bool busy_ = false, started_ = false;
};

} // namespace ge::commentary
