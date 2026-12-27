// The local search over whole layouts (layout_search.hpp), from the best construction on, with several threads.
#pragma once
#include "best_layouts.hpp"
#include "layout_options.hpp"
#include "layout_search.hpp"
#include "solve_clock.hpp"
#include "turns.hpp"
#include <cstdio>
#include <limits>

namespace constructive::detail {

class LayoutPhase {
public:
    // Sums over all searches, for Result.
    std::atomic<long long> moves{0}, improvements{0}, entries{0};
    std::atomic<int> large_requested{0}, large_placed{0};

    // `go_on`: the layout is one the caller gave (Problem::start). Then the searches take other random numbers than
    // those that found it.
    LayoutPhase(const Job& job, SolveClock& clock, BestLayouts& found, bool go_on, int threads, bool trace)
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
          share_(moves_of_one_search()) {}

    void run() {
        Turns turns(searches_, !clock_.limited(), clock_.over);
        clock_.side_by_side(std::min(searches_, threads_), [&](int) {
            for (int index; (index = turns.next([](int) { return true; })) >= 0;) search(index, turns);
        });
    }

private:
    static constexpr long long kUnbounded = std::numeric_limits<long long>::max();
    // Without a time limit the moves are divided among so many searches, however many threads there are: the layout
    // must not depend on that.
    static constexpr int kSearches = 2;

    long long moves_of_one_search() const {
        long long all = config_.layout_moves;
        if (all == 0) all = clock_.limited() ? kUnbounded : 100LL * job_.requested;
        return all == kUnbounded ? kUnbounded : std::max(1LL, all / searches_);
    }

    std::uint64_t seed_of(int index) const {
        return static_cast<std::uint64_t>(config_.seed) * 0x9e3779b97f4a7c15ULL +
               0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(index + (go_on_ ? 101 : 1));
    }

    void search(int index, Turns& turns) {
        const auto publish = [this](const State& state) { found_.publish(state); };
        Findings findings(turns, index, publish, publish);
        LayoutSearch search(
            job_.problem, config_, job_.geometry, job_.quantities, clock_.over,
            [&](const std::vector<Placement>& placed) { findings.add_layout(job_.state_of(placed)); }, seed_of(index),
            layout_options(config_, trace_));
        if (config_.large_share > 0) place_large_parts(search, index);
        search.start(from_);
        make_moves(search, index);
        const auto& counters = search.counters();
        moves.fetch_add(counters.moves);
        improvements.fetch_add(counters.improved);
        entries.fetch_add(counters.kicks);
        if (trace_) say_end(search, index);
        findings.end();
    }

    // The large parts alone, within their share of the time or of the moves.
    void place_large_parts(LayoutSearch& search, int index) {
        const auto has_time = [&] { return !(budget_ > 0) || seconds_since(start_) < budget_ * config_.large_time; };
        search.large_first(has_time, share_ == kUnbounded ? kUnbounded : std::max(1LL, share_ / 4));
        if (search.large_requested() > 0 && search.large_placed() >= large_placed.load()) {
            large_requested.store(search.large_requested());
            large_placed.store(search.large_placed());
        }
        if (trace_) say_large_parts(search, index);
    }

    void make_moves(LayoutSearch& search, int index) {
        double last_said = clock_.elapsed();
        for (long long done = 0; !clock_.over() && done < share_;) {
            const int count = static_cast<int>(std::min<long long>(8, share_ - done));
            double progress = share_ == kUnbounded ? 0 : static_cast<double>(done) / static_cast<double>(share_);
            if (budget_ > 0) progress = std::max(progress, seconds_since(start_) / budget_);
            search.run(count, progress);
            done += count;
            if (!trace_ || clock_.elapsed() - last_said < 5) continue;
            last_said = clock_.elapsed();
            say_progress(search, index);
        }
    }

    // ---- NC_TRACE ----

    void say_large_parts(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::fprintf(stderr,
                     "[nc-ls] worker=%d large first: placed=%d/%d moves=%lld sets_tested=%lld sets_fit=%lld "
                     "entries=%lld queries=%lld positions=%lld elapsed=%.1f\n",
                     index, search.large_placed(), search.large_requested(), c.large_moves, c.group_tests, c.group_fits,
                     c.kicks, c.queries, c.positions, clock_.elapsed());
    }
    void say_progress(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::fprintf(stderr,
                     "[nc-ls] worker=%d elapsed=%.1f moves=%lld accepted=%lld improved=%lld best=%d/%d "
                     "area_sheets=%.6f objective=%.6f\n",
                     index, clock_.elapsed(), c.moves, c.accepted, c.improved, search.best_count(), job_.requested,
                     search.best_area(), search.best_objective());
    }
    void say_end(const LayoutSearch& search, int index) const {
        const auto& c = search.counters();
        std::fprintf(stderr,
                     "[nc-ls] worker=%d final moves=%lld accepted=%lld improved=%lld queries=%lld positions=%lld "
                     "memo_hits=%lld certified=%lld kicks=%lld pool_queries=%lld pool_positions=%lld pool_found=%lld "
                     "failed=%lld published=%lld rejected=%lld best=%d/%d area_sheets=%.6f objective=%.6f\n",
                     index, c.moves, c.accepted, c.improved, c.queries, c.positions, c.memo_hits, c.certified, c.kicks,
                     c.pool_queries, c.pool_positions, c.pool_found, c.failed, c.published, c.rejected_invalid,
                     search.best_count(), job_.requested, search.best_area(), search.best_objective());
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
