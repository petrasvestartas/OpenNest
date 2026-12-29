// The order in which searches side by side publish what they find.
#pragma once
#include "search_state.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <vector>

namespace constructive::detail {

/// Without a time limit the layout must not depend on the number of threads or on which of them is
/// faster. Iterations read what earlier ones found, so what they find is published in their order:
/// the iteration in turn publishes at once, a later one that runs beside it keeps its layouts until
/// it is in turn. An odd iteration starts from the layouts before it and waits for them, an even
/// one starts from nothing and does not. With a time limit nobody waits.
class Turns {
public:
    Turns(int count, bool in_order, const Stop& stop)
        : in_order_(in_order),
          count_(count),
          done_(in_order ? static_cast<std::size_t>(count) : 0, 0),
          stop_(stop) {
    }

    /// The next iteration to run, or -1. `free`: whether it may start before the earlier ones are
    /// done.
    template <class Free>
    int next(const Free& free) {
        std::unique_lock<std::mutex> lock(mutex_);

        if (!in_order_)
            return given_ < count_ ? given_++ : -1;

        while (!stop_()) {
            while (given_ < count_ && done_[given_] != 0)
                ++given_;

            if (given_ == count_)
                return -1;

            for (int i = given_; i < std::min(count_, given_ + 64);
                ++i) // no thread is further ahead
                if (done_[i] == 0 && (i == turn_ || free(i))) {
                    done_[i] = 1;
                    return i;
                }

            changed_.wait_for(lock, std::chrono::milliseconds(20));
        }

        return -1;
    }

    /// For `free`: whether iteration i is done and all before it.
    bool after(int i) const {
        return i < turn_;
    }

    bool in_turn(int i) {
        std::lock_guard<std::mutex> lock(mutex_);
        return !in_order_ || i == turn_;
    }

    /// Until iteration i is in turn or the solve is stopped.
    void wait(int i) {
        std::unique_lock<std::mutex> lock(mutex_);

        while (in_order_ && i != turn_ && !stop_())
            changed_.wait_for(lock, std::chrono::milliseconds(20));
    }

    /// Marks a restart as done and lets the next one publish.
    void finish(int i) {
        std::lock_guard<std::mutex> lock(mutex_);

        if (!in_order_)
            return;

        done_[i] = 2;

        while (turn_ < count_ && done_[turn_] == 2)
            ++turn_;

        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool in_order_;
    int count_;
    int given_ = 0;
    int turn_ = 0;
    std::vector<char> done_; // 0 open, 1 given to a thread, 2 done
    const Stop& stop_;
};

/// What one iteration finds. It is published at once, or, when the iteration is not in turn, as
/// soon as it is.
class Findings {
public:
    using Publish = std::function<void(const State&)>;

    /// `sheets`: for a layout whose sheets are finished so far.
    Findings(
        Turns& turns,
        int iteration,
        Publish layout,
        Publish sheets
    )
        : turns_(turns),
          iteration_(iteration),
          layout_(std::move(layout)),
          sheets_(std::move(sheets)) {
    }

    void add_layout(const State& state) {
        add(state, layout_);
    }

    void add_sheets(const State& state) {
        add(state, sheets_);
    }

    /// After the last one.
    void end() {
        if (!waiting_.empty()) {
            turns_.wait(iteration_);
            flush();
        }

        turns_.finish(iteration_);
    }

private:
    static constexpr std::size_t kMostBytes = std::size_t{1} << 27; // that wait: 128 MB

    /// Publishes a layout, or keeps it until it is its turn.
    void add(const State& state, const Publish& publish) {
        if (waiting_.empty() && turns_.in_turn(iteration_)) {
            publish(state);
            return;
        }

        waiting_.emplace_back(state, &publish);
        bytes_ += state.placed.size() * sizeof(Placement) + sizeof(State);

        if (bytes_ < kMostBytes && !turns_.in_turn(iteration_))
            return;

        turns_.wait(iteration_);
        flush();
    }

    void flush() {
        for (const auto& [state, publish] : waiting_)
            (*publish)(state);

        waiting_.clear();
        bytes_ = 0;
    }

    Turns& turns_;
    const int iteration_;
    const Publish layout_;
    const Publish sheets_;
    std::vector<std::pair<State, const Publish*>> waiting_;
    std::size_t bytes_ = 0;
};

}
