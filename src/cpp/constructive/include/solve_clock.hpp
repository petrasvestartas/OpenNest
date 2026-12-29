// When the stages of a solve have to end: at the time limit, at a stop by the caller, or after a
// failure.
#pragma once
#include "constructive.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>

namespace constructive::detail {
using Clock = std::chrono::steady_clock;

inline double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

/// Time, work and stops of a solve.
class SolveClock {
public:
    SolveClock(const Config& config, const std::atomic<bool>& cancelled)
        : config_(config), cancelled_(cancelled), search_limit_(config.time_limit) {
    }

    double elapsed() const {
        return seconds_since(start_);
    }

    bool limited() const {
        return config_.time_limit > 0;
    }

    /// The caller stopped the solve, or a thread of it failed.
    bool stopped() const {
        return cancelled_.load(std::memory_order_relaxed) ||
               failed_.load(std::memory_order_relaxed);
    }

    bool stopped_by_caller() const {
        return cancelled_.load();
    }

    /// The constructions own the first part of the time when a layout search follows.
    double construction_limit() const {
        if (config_.layout_search > 0)
            return config_.time_limit * std::max(0., 1 - config_.layout_search);

        return config_.time_limit - reserve_;
    }

    double search_limit() const {
        return search_limit_.load(std::memory_order_relaxed);
    }

    /// Seconds at the end for the pass that moves parts into holes, so that the solve ends inside
    /// its limit.
    void reserve(double seconds) {
        reserve_ = seconds;
        search_limit_.store(config_.time_limit - seconds);
    }

    double reserved() const {
        return reserve_;
    }

    /// The layout search knows how long the pass takes, and what of the reserve it can have itself.
    void reserve_only(double seconds) {
        search_limit_.store(config_.time_limit - seconds);
    }

    /// From here on the limit of the search holds, not that of the constructions.
    void begin_search() {
        searching_.store(true);
    }

    // For every stage but the last pass: is its time over?
    const Stop over = [this] {
        if (stopped())
            return true;

        if (!limited())
            return false;

        return elapsed() >=
               (searching_.load(std::memory_order_relaxed) ? search_limit() : construction_limit());
    };

    /// Runs work(0) to work(count - 1) side by side. The first exception ends all of them and is
    /// thrown again.
    template <class Work>
    void side_by_side(int count, const Work& work) {
        std::exception_ptr error;
        std::mutex mutex;
        const auto guarded = [&](int i) {
            try {
                work(i);
            } catch (...) {
                std::lock_guard<std::mutex> lock(mutex);

                if (!error)
                    error = std::current_exception();

                failed_.store(true);
            }
        };
        std::vector<std::thread> threads;

        for (int i = 1; i < count; ++i)
            threads.emplace_back(guarded, i);

        guarded(0);

        for (std::thread& thread : threads)
            thread.join();

        if (error)
            std::rethrow_exception(error);
    }

private:
    const Config& config_;
    const std::atomic<bool>& cancelled_;
    const Clock::time_point start_ = Clock::now();
    std::atomic<bool> failed_{false};
    std::atomic<bool> searching_{false};
    std::atomic<double> search_limit_;
    double reserve_ = 0;
};

/// NC_TRACE=1: what the solve does, on stderr.
inline bool trace_wanted() {
    const char* value = std::getenv("NC_TRACE");
    return value && std::atoi(value) != 0;
}

}
