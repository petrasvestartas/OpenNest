// Faithful C++ port of solver/src/util/{terminator,listener}.rs
#pragma once
#include "../geometry/strip_packing.hpp"
#include <optional>
#include <atomic>
#include <exception>
#include <mutex>

namespace nest_physics {
using namespace nest_physics;

// Cooperative cancel flag (set by the host's np_cancel(); reset at np_nest start). Checked by BOTH
// terminators so a long solve stops at the next relaxation round and returns the best layout so far
// (the Grasshopper component sets this on ESC). Atomic: written from the UI thread, read by
// workers.
inline std::atomic<bool> g_cancel{false};

/// An exception that leaves a thread ends the whole program (std::terminate), and with it Rhino.
/// Every thread the solver starts therefore runs its work inside `guard`, which keeps the first
/// exception; the thread that started them calls `rethrow` after the join, so the error travels on
/// to the try block of the C interface (np_nest returns an error code) like one from the calling
/// thread itself.
struct ThreadErrors {
    std::mutex m;
    std::exception_ptr first;
    std::atomic<bool> any{false}; // cheap test for the other threads: stop taking new work

    /// Runs work and keeps the first exception for the main thread.
    template <class F>
    void guard(F&& work) noexcept {
        try {
            work();
        } catch (...) {
            std::lock_guard<std::mutex> l(m);

            if (!first)
                first = std::current_exception();

            any.store(true, std::memory_order_relaxed);
        }
    }

    void rethrow() {
        if (first)
            std::rethrow_exception(first);
    }
};

// ---- terminator.rs ----
struct Terminator {
    virtual ~Terminator() = default;

    /// True when the search has to stop.
    virtual bool kill() const = 0;

    /// Starts a new limit, from now on.
    virtual void new_timeout(double timeout_secs) = 0;

    /// The end by the clock, when there is one.
    virtual std::optional<double> timeout_at() const = 0;
};

// Absolute wall time (now_seconds) after which every strip run with a TIME budget stops at its next
// round, whatever share of the budget its caller gave it; 0 = no such limit. A driver that runs
// several strip runs for one request (solver/group_fill.hpp) sets it so that their sum cannot pass
// the caller's seconds. Iteration budgets never read it (IterationTerminator), so their results do
// not change.
inline std::atomic<double> g_time_limit_at{0.0};

/// Ends by the clock.
struct BasicTerminator : Terminator {
    std::optional<double> timeout;

    /// True after a cancel or when the time is over.
    bool kill() const override {
        if (g_cancel.load(std::memory_order_relaxed))
            return true;

        const double limit = g_time_limit_at.load(std::memory_order_relaxed);

        if (!timeout.has_value() && limit <= 0.0)
            return false;

        const double now = now_seconds();

        return (timeout.has_value() && now > *timeout) || (limit > 0.0 && now > limit);
    }

    void new_timeout(double timeout_secs) override {
        timeout = now_seconds() + timeout_secs;
    }

    std::optional<double> timeout_at() const override {
        return timeout;
    }
};

// Iteration-based termination: deterministic + machine-independent (unlike wall-clock).
// g_iter_count is bumped once per relaxation round (Relaxer::relax_round); new_timeout sets a
// budget RELATIVE to the current count, so each optimize phase (exploration / compression) gets its
// own allowance. PER-START relaxation-round counter. thread_local so concurrent multi-start runs
// (the parallel portfolio in the capi) each get their OWN iteration budget instead of racing one
// shared counter. It is an integer counter bumped once per round, separate from the FP overlap
// kernel, so making it thread_local does NOT perturb the floating-point basin.
inline thread_local unsigned long long g_iter_count = 0;
// Global SUM of rounds across all concurrent starts — for the host's np_progress() readout ONLY
// (never used for termination). Matches the component's TotalBudget = iter_budget * n_starts.
inline std::atomic<unsigned long long> g_iter_pub{0};
// Per-THREAD worker override (fit_mode 3 portfolio, solver/group_fill.hpp): each portfolio task
// runs on its own thread with its own best-of-N worker count so the total thread count stays at the
// caller's n_threads. 0 => use g_options.workers (every other path: never set => byte-identical).
inline thread_local unsigned g_n_workers_tl = 0;
// Per-THREAD quiet flag: suppresses the fit-1 priority driver's progress lines on fit_mode 3
// portfolio threads (print-only; default false => unchanged output everywhere else).
inline thread_local bool g_quiet_tl = false;

/// Ends after a number of rounds.
struct IterationTerminator : Terminator {
    unsigned long long kill_at = 0;

    bool kill() const override {
        return g_cancel.load(std::memory_order_relaxed) || g_iter_count >= kill_at;
    }

    void new_timeout(double n_rounds) override {
        kill_at = g_iter_count + (unsigned long long)n_rounds;
    }

    std::optional<double> timeout_at() const override {
        return static_cast<double>(kill_at);
    }
};

// The search at a fixed number of sheets can end by its work instead: samples looked at, each times
// the points of its outline.
inline thread_local double g_sample_work = 0;

/// Ends after an amount of work, which is the same on every computer.
struct WorkTerminator : Terminator {
    double end = 0;

    bool kill() const override {
        return g_cancel.load(std::memory_order_relaxed) || g_sample_work >= end;
    }

    void new_timeout(double work) override {
        end = g_sample_work + work;
    }

    std::optional<double> timeout_at() const override {
        return end;
    }
};

// ---- listener.rs ----
enum class ReportType {
    ExplFeas,
    ExplInfeas,
    ExplImproving,
    CmprFeas,
    Final
};

/// Is told about every new layout.
struct SolutionListener {
    virtual ~SolutionListener() = default;

    /// Called with every new layout.
    virtual void report(
        ReportType report, const StripSolution& solution, const StripInstance& instance
    ) = 0;
};

struct DummySolListener : SolutionListener {
    void report(ReportType, const StripSolution&, const StripInstance&) override {
    }
};

} // namespace nest_physics
