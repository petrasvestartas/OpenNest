// The constructions: restart after restart on several threads, or the search for a given order of
// the parts.
#pragma once
#include "best_layouts.hpp"
#include "construction.hpp"
#include "ordered_search.hpp"
#include "solve_clock.hpp"
#include "turns.hpp"
#include <array>
#include <stdexcept>

namespace constructive::detail {

/// Builds layouts again and again, from empty sheets or from good ones.
class Restarts {
public:
    /// For Result: restarts that kept sheets of an earlier layout, how many sheets those were, and
    /// the parts that were added after a construction had ended.
    std::atomic<int> tail_rebuilds{0};
    std::atomic<int> retained_sheets{0};
    std::atomic<int> refill_added{0};

    Restarts(const Job& job, SolveClock& clock, BestLayouts& found)
        : job_(job),
          config_(job.config),
          clock_(clock),
          found_(found),
          turns_(count(), !clock.limited(), clock.over) {
    }

    /// Runs the restarts on the given number of threads.
    void run(int threads) {
        const auto may_start = [this](int i) {
            return i % 2 == 0 && !(config_.priority_feedback > 0);
        };
        clock_.side_by_side(threads, [&](int) {
            while (!clock_.over()) {
                const int iteration = turns_.next(may_start);
                if (iteration < 0)
                    break;
                found_.iterations.fetch_add(1);
                construct(iteration);
            }
        });
        found_.combine_sheets(1);
    }

    /// Config::part_order. Nothing of the constructions keeps an order, so it has its own search.
    /// Without a time limit an iteration starts from the best layout after the last but one before
    /// it, so that two threads have work: one for the even and one for the odd iterations.
    void run_in_part_order(int threads) {
        std::array<std::vector<Placement>, 2> best_after;
        const bool in_order = !clock_.limited();
        clock_.side_by_side(threads, [&](int thread) {
            OrderedSearch search(
                job_.problem,
                config_,
                job_.geometry,
                job_.quantities,
                clock_.over,
                seed_of(thread)
            );
            while (!clock_.over()) {
                const int iteration = turns_.next([this](int i) {
                    return turns_.after(i - 2);
                });
                if (iteration < 0)
                    break;
                found_.iterations.fetch_add(1);
                std::vector<Placement>& mine = best_after[iteration % 2];
                if (in_order)
                    search.reseed(seed_of(iteration));
                const State state =
                    job_.state_of(search.layout(iteration, in_order ? mine : found_.best().placed));
                turns_.wait(iteration);
                found_.publish(state);
                if (in_order)
                    mine = found_.best().placed;
                turns_.finish(iteration);
            }
        });
    }

private:
    int count() const {
        if (job_.requested == 0)
            return 0;

        return config_.restarts;
    }

    std::uint64_t seed_of(int i) const {
        return static_cast<std::uint64_t>(config_.seed) * 0x9e3779b97f4a7c15ULL +
               0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(i + 1);
    }

    /// One restart.
    void construct(int iteration) {
        Findings findings(
            turns_,
            iteration,
            [this](const State& state) {
                found_.publish(state);
            },
            [this](const State& state) {
                found_.publish_sheets(state);
            }
        );
        Construction construction(
            job_,
            clock_.over,
            iteration,
            found_.left_out(),
            [&](const State& state) {
                findings.add_layout(state);
            },
            [&](const State& state) {
                findings.add_sheets(state);
            }
        );

        if (iteration == 0) {
            if (config_.quick_start)
                construction.construct_quickly([this](const State& s) {
                    found_.show_quick(s);
                });

            if (config_.rows)
                construction.construct_rows();
        }

        RestartFrom from = found_.start_of(iteration, construction.rng);

        if (from.first_sheet > 0) {
            tail_rebuilds.fetch_add(1);
            retained_sheets.fetch_add(from.first_sheet);
        }

        const std::vector<Placement> kept = from.state.placed;
        State state = construction.construct(std::move(from.state), from.first_sheet);
        construction.compact(state, from.first_sheet);
        refill(
            construction,
            findings,
            state,
            from.first_sheet
        );

        if (config_.priority_feedback > 0 && !clock_.over())
            found_.count_left_out(state);

        check_kept(kept, state.placed);
        findings.end();
    }

    /// The last sheet has become emptier by compact(): more parts may fit on it now.
    void refill(
        Construction& construction,
        Findings& findings,
        State& state,
        int first_sheet
    ) {
        const int last = sheets_of(state.placed) - 1;

        if (clock_.over() || job_.complete(state) || state.placed.empty() || last < first_sheet)
            return;

        const std::size_t before = state.placed.size();
        state = construction.fill_sheet(std::move(state), last);
        refill_added.fetch_add(static_cast<int>(state.placed.size() - before));
        findings.add_layout(state);

        if (!clock_.over())
            findings.add_sheets(state);
    }

    /// Checks that the kept parts did not move.
    static void check_kept(
        const std::vector<Placement>& kept, const std::vector<Placement>& placed
    ) {
        const auto same = [](const Placement& a, const Placement& b) {
            return a.part == b.part && a.copy == b.copy && a.sheet == b.sheet &&
                   a.variant == b.variant && a.x == b.x && a.y == b.y;
        };

        if (placed.size() < kept.size())
            throw std::logic_error("lost retained sheet prefix");

        if (!std::equal(
                kept.begin(),
                kept.end(),
                placed.begin(),
                same
            ))
            throw std::logic_error("modified retained sheet prefix");
    }

    const Job& job_;
    const Config& config_;
    SolveClock& clock_;
    BestLayouts& found_;
    Turns turns_;
};

}
