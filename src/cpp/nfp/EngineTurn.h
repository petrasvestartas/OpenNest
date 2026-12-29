#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

/// An engine keeps its settings and the request to stop once per process, so it makes one solve at
/// a time. Solves take turns in the order they came. Only the one whose turn it is may cancel the
/// engine or ask it for progress. Give one engine back before waiting for another, or two solves
/// can wait for each other.
class EngineTurn {
public:
    /// The engines that run one solve at a time.
    enum Engine {
        nfp,
        collision,
        constructive
    };

    /// Waits for as long as `on` says so, which is asked every few milliseconds. Within a turn of
    /// the same thread there is no wait.
    explicit EngineTurn(Engine engine, const std::function<bool()>& on = {}) : at_(queue(engine)) {
        std::unique_lock<std::mutex> lock(at_.mutex);

        if (at_.depth == 0 || at_.owner != std::this_thread::get_id()) {
            at_.waiting.push_back(this);

            while (at_.depth > 0 || at_.waiting.front() != this) {
                if (on && !on()) {
                    at_.waiting.erase(std::find(at_.waiting.begin(), at_.waiting.end(), this));
                    at_.changed.notify_all();

                    return;
                }

                at_.changed.wait_for(lock, std::chrono::milliseconds(5));
            }

            at_.waiting.pop_front();
            at_.owner = std::this_thread::get_id();
        }

        at_.depth++;
        mine_ = true;
    }

    ~EngineTurn() {
        if (!mine_)
            return;

        std::lock_guard<std::mutex> lock(at_.mutex);

        if (--at_.depth == 0)
            at_.changed.notify_all();
    }

    EngineTurn(const EngineTurn&) = delete;
    EngineTurn& operator=(const EngineTurn&) = delete;

    /// false: the wait was given up.
    explicit operator bool() const {
        return mine_;
    }

private:
    /// The solves that wait for an engine.
    struct Queue {
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<const EngineTurn*> waiting;
        std::thread::id owner;
        int depth = 0; // turns within turns of the owner
    };

    static Queue& queue(Engine engine) {
        static Queue all[3];
        return all[engine];
    }

    Queue& at_;
    bool mine_ = false;
};
