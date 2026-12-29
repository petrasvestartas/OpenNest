// The local search over whole layouts (layout_search.hpp), from the best construction on, with
// several threads.
#pragma once
#include "best_layouts.hpp"
#include "layout_options.hpp"
#include "layout_search.hpp"
#include "solve_clock.hpp"
#include "turns.hpp"
#include <iomanip>
#include <iostream>
#include <limits>

namespace constructive::detail {

/// Runs the layout search on all threads.
class LayoutPhase {
public:
    /// Sums over all searches, for Result.
    std::atomic<long long> moves{0};
    std::atomic<long long> improvements{0};
    std::atomic<long long> entries{0};
    std::atomic<int> large_requested{0};
    std::atomic<int> large_placed{0};

    /// `go_on`: the layout is one the caller gave (Problem::start). Then the searches take other
    /// random numbers than those that found it.
    LayoutPhase(
        const Job& job,
        SolveClock& clock,
        BestLayouts& found,
        bool go_on,
        int threads,
        bool trace
    )
        : job_(job),
          config_(job.config),
          clock_(clock),
          found_(found),
          go_on_(go_on),
          threads_(threads),
          trace_(trace),
          from_(found.best().placed),
          budget_(clock.limited() ? std::max(0., clock.search_limit() - clock.elapsed()) : 0),
          searches_(clock.limited() ? threads : kSearches),
          share_(moves_of_one_search()) {
    }

    void run() {
        Turns turns(searches_, !clock_.limited(), clock_.over);
        clock_.side_by_side(std::min(searches_, threads_), [&](int) {
            for (int index; (index = turns.next([](int) {
                     return true;
                 })) >= 0;)
                search(index, turns);
        });
    }

private:
    static constexpr long long kUnbounded = std::numeric_limits<long long>::max();
    // Without a time limit the moves are divided among so many searches, however many threads there
    // are: the layout must not depend on that.
    static constexpr int kSearches = 2;

    /// Moves one thread makes, unlimited when only the time counts.
    long long moves_of_one_search() const {
        long long all = config_.layout_moves;

        if (all == 0)
            all = clock_.limited() ? kUnbounded : 100LL * job_.requested;

        if (all == kUnbounded)
            return kUnbounded;

        return std::max(1LL, all / searches_);
    }

    std::uint64_t seed_of(int index) const {
        return static_cast<std::uint64_t>(config_.seed) * 0x9e3779b97f4a7c15ULL +
               0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(index + (go_on_ ? 101 : 1));
    }

    /// The work of one thread.
    void search(int index, Turns& turns) {
        const auto publish = [this](const State& state) {
            found_.publish(state);
        };
        Findings findings(
            turns,
            index,
            publish,
            publish
        );
        LayoutSearch search(
            job_.problem,
            config_,
            job_.geometry,
            job_.quantities,
            clock_.over,
            [&](const std::vector<Placement>& placed) {
                findings.add_layout(job_.state_of(placed));
            },
            seed_of(index),
            layout_options(config_, trace_)
        );

        if (config_.large_share > 0)
            place_large_parts(search, index);

        search.start(from_);
        make_moves(search, index);
        const auto& counters = search.counters();
        moves.fetch_add(counters.moves);
        improvements.fetch_add(counters.improved);
        entries.fetch_add(counters.kicks);

        if (trace_)
            say_end(search, index);

        findings.end();
    }

    /// The large parts alone, within their share of the time or of the moves.
    void place_large_parts(LayoutSearch& search, int index) {
        const auto has_time = [&] {
            return !(budget_ > 0) || seconds_since(start_) < budget_ * config_.large_time;
        };
        search.large_first(has_time, share_ == kUnbounded ? kUnbounded : std::max(1LL, share_ / 4));

        if (search.large_requested() > 0 && search.large_placed() >= large_placed.load()) {
            large_requested.store(search.large_requested());
            large_placed.store(search.large_placed());
        }

        if (trace_)
            say_large_parts(search, index);
    }

    /// Makes moves until the share or the time is over.
    void make_moves(LayoutSearch& search, int index) {
        double last_said = clock_.elapsed();

        for (long long done = 0; !clock_.over() && done < share_;) {
            const int count = static_cast<int>(std::min<long long>(8, share_ - done));
            double progress;

            if (share_ == kUnbounded)
                progress = 0;
            else
                progress = static_cast<double>(done) / static_cast<double>(share_);

            if (budget_ > 0)
                progress = std::max(progress, seconds_since(start_) / budget_);

            search.run(count, progress);
            done += count;

            if (!trace_ || clock_.elapsed() - last_said < 5)
                continue;

            last_said = clock_.elapsed();
            say_progress(search, index);
        }
    }

    // ---- NC_TRACE ----

    void say_large_parts(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::cerr << "[nc-ls] worker=" << index << " large first: placed=" << search.large_placed()
                  << "/" << search.large_requested() << " moves=" << c.large_moves
                  << " sets_tested=" << c.group_tests << " sets_fit=" << c.group_fits
                  << " entries=" << c.kicks << " queries=" << c.queries
                  << " positions=" << c.positions << " elapsed=" << std::fixed
                  << std::setprecision(1) << clock_.elapsed() << "\n";
    }

    void say_progress(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::cerr << "[nc-ls] worker=" << index << " elapsed=" << std::fixed << std::setprecision(1)
                  << clock_.elapsed() << " moves=" << c.moves << " accepted=" << c.accepted
                  << " improved=" << c.improved << " best=" << search.best_count() << "/"
                  << job_.requested << " area_sheets=" << std::fixed << std::setprecision(6)
                  << search.best_area() << " objective=" << std::fixed << std::setprecision(6)
                  << search.best_objective() << "\n";
    }

    /// Prints the numbers of a search.
    void say_end(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::cerr << "[nc-ls] worker=" << index << " final moves=" << c.moves
                  << " accepted=" << c.accepted << " improved=" << c.improved
                  << " queries=" << c.queries << " positions=" << c.positions
                  << " memo_hits=" << c.memo_hits << " certified=" << c.certified
                  << " kicks=" << c.kicks << " pool_queries=" << c.pool_queries
                  << " pool_positions=" << c.pool_positions << " pool_found=" << c.pool_found
                  << " failed=" << c.failed << " published=" << c.published
                  << " rejected=" << c.rejected_invalid << " best=" << search.best_count() << "/"
                  << job_.requested << " area_sheets=" << std::fixed << std::setprecision(6)
                  << search.best_area() << " objective=" << std::fixed << std::setprecision(6)
                  << search.best_objective() << "\n";
    }

    const Job& job_;
    const Config& config_;
    SolveClock& clock_;
    BestLayouts& found_;
    const bool go_on_;
    const int threads_;
    const bool trace_;
    const std::vector<Placement> from_;
    const Clock::time_point start_ = Clock::now();
    const double budget_; // seconds of all searches, 0 = no limit
    const int searches_;
    const long long share_; // moves of one search
};

}
