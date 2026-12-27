#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// Every engine keeps its settings, its limits and the request to stop once for the whole process, so it makes one solve at a time.
// A solve takes its turn first and waits, in the order of arrival, while another one has it. Only who has the turn may cancel the
// engine or ask what it does, or it would reach the solve of somebody else.
// No dead ends: a solve gives one engine back before it waits for another.
class EngineTurn {
public:
    enum Engine { nfp, collision, constructive };
    // Waits for as long as `on` says so, which is asked every few milliseconds. Within a turn of the same thread there is no wait.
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
        if (!mine_) return;
        std::lock_guard<std::mutex> lock(at_.mutex);
        if (--at_.depth == 0) at_.changed.notify_all();
    }
    EngineTurn(const EngineTurn&) = delete;
    EngineTurn& operator=(const EngineTurn&) = delete;
    explicit operator bool() const { return mine_; }        // false: the wait was given up

private:
    struct Queue {
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<const EngineTurn*> waiting;
        std::thread::id owner;
        int depth = 0;                  // turns within turns of the owner
    };
    static Queue& queue(Engine engine) { static Queue all[3]; return all[engine]; }
    Queue& at_;
    bool mine_ = false;
};
