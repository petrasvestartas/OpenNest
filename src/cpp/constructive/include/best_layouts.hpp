// What all restarts of a solve have found so far: the best layout, and earlier ones from which
// later restarts go on.
#pragma once
#include "coverage_archive.hpp"
#include "prefix_archive.hpp"
#include "search_extensions.hpp"
#include "sheet_patterns.hpp"
#include "solve_clock.hpp"
#include "solve_job.hpp"
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>

namespace constructive::detail {

/// Where a restart begins: finished sheets that it keeps, and the first one it fills.
struct RestartFrom {
    State state;
    int first_sheet = 0;
};

/// The best layouts of all threads.
class BestLayouts {
public:
    std::atomic<int> iterations{0}; // started so far, of all threads

    BestLayouts(
        const Job& job,
        const SolveClock& clock,
        const Watch& show,
        bool trace
    )
        : job_(job),
          clock_(clock),
          show_(show),
          trace_(trace),
          best_(job.empty_state()),
          prefixes_(job.config.max_sheets),
          patterns_(job.quantities, part_areas(job), job.difficulty),
          left_out_(job.quantities.size(), 0) {
        best_score_.complete = job.requested == 0;
    }

    State best() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return best_;
    }

    /// Any valid layout, whole or partial.
    void publish(const State& state) {
        const Score score = job_.score(state);
        std::lock_guard<std::mutex> lock(mutex_);
        archive_.insert(coverage(score), state);

        if (!better(score, best_score_, job_.config.area_first))
            return;

        best_ = state;
        best_score_ = score;

        if (show_ && !better(quick_score_, score, job_.config.area_first))
            show_(best_.placed, job_.geometry);

        if (trace_)
            say_best();
    }

    /// A layout whose last sheet is finished too. Such sheets are combined anew: a layout of sheets
    /// from several restarts can be better than each of them.
    void publish_sheets(const State& state) {
        const Score score = job_.score(state);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            prefixes_.insert(
                true,
                coverage(score),
                state.used,
                state
            );

            if (patterns_.insert(true, state.placed, score.sheets - 1))
                ++new_patterns_;
        }
        combine_sheets(kEnoughPatterns);
    }

    /// Combines the finished sheets when there are at least `enough` new ones. One thread at a
    /// time.
    void combine_sheets(std::size_t enough) {
        if (clock_.over() || combining_.exchange(true))
            return;

        struct Reset {
            std::atomic<bool>& flag;

            ~Reset() {
                flag.store(false);
            }
        } reset{combining_};

        std::unique_ptr<SheetPatterns> patterns;
        {
            std::lock_guard<std::mutex> lock(mutex_);

            if (new_patterns_ < enough)
                return;

            patterns = std::make_unique<SheetPatterns>(patterns_);
            new_patterns_ = 0;
        }
        const PatternCombinations found = patterns->combine(job_.config.max_sheets, clock_.over);

        for (const SheetCombination& combination : found.candidates) {
            State state;
            state.used = combination.used;
            state.placed = patterns->compose(combination);
            publish(state);

            if (combination.patterns.size() >= static_cast<std::size_t>(job_.config.max_sheets))
                continue;

            const Score score = job_.score(state);
            std::lock_guard<std::mutex> lock(mutex_);
            prefixes_.insert(
                true,
                coverage(score),
                state.used,
                state
            );
        }

        if (trace_)
            std::cerr << "[nc-patterns] pool=" << patterns->patterns().size()
                      << " attempts=" << found.attempts << " offers=" << found.candidates.size()
                      << " stopped=" << (found.stopped ? 1 : 0) << "\n";
    }

    /// The quick layout is shown until the search has a better one. The search never starts from
    /// it: it is complete but plain, and would hide a partial layout with which the search does
    /// better.
    void show_quick(const State& state) {
        const Score score = job_.score(state);
        std::lock_guard<std::mutex> lock(mutex_);

        if (!better(score, quick_score_, job_.config.area_first))
            return;

        quick_ = state;
        quick_score_ = score;

        if (show_ && better(score, best_score_, job_.config.area_first))
            show_(quick_.placed, job_.geometry);
    }

    /// After all searches: the best layout, the quick one included.
    State final_layout() const {
        std::lock_guard<std::mutex> lock(mutex_);

        if (better(quick_score_, best_score_, job_.config.area_first))
            return quick_;

        return best_;
    }

    // ---- for the next restart ----

    /// Every even restart begins with nothing, every odd one with sheets of an earlier layout, and
    /// with Config::rebuild_worst every fourth one with the densest sheets of the best.
    RestartFrom start_of(int iteration, std::mt19937_64& rng) const {
        std::lock_guard<std::mutex> lock(mutex_);

        if (job_.config.rebuild_worst && iteration % 4 == 3 && best_score_.sheets >= 2)
            return densest_sheets(iteration);

        if (iteration % 2 == 1)
            return earlier_sheets(iteration, rng);

        return {job_.empty_state(), 0};
    }

    std::vector<double> left_out() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return left_out_;
    }

    void count_left_out(const State& state) {
        std::lock_guard<std::mutex> lock(mutex_);

        for (std::size_t p = 0; p < left_out_.size(); ++p)
            if (state.used[p] < job_.quantities[p])
                left_out_[p] += 1;
    }

private:
    static constexpr std::size_t kEnoughPatterns = 8;

    static Coverage coverage(const Score& s) {
        return {s.complete,
            s.count,
            s.sheets,
            s.area,
            s.difficulty,
            s.last_extent};
    }

    static std::vector<double> part_areas(const Job& job) {
        std::vector<double> areas;

        for (std::size_t p = 0; p < job.quantities.size(); ++p)
            areas.push_back(job.part_area(static_cast<int>(p)));

        return areas;
    }

    /// Ruin and recreate: all sheets of the best layout but the one or two emptiest, whatever their
    /// place (the sheets are equal).
    RestartFrom densest_sheets(int iteration) const {
        std::vector<double> fill(best_score_.sheets, 0);

        for (const Placement& p : best_.placed)
            fill[p.sheet] += job_.variant(p.variant).area;

        const int destroy = std::min(best_score_.sheets - 1, 1 + (iteration / 4) % 2);
        const std::vector<int> number = keep_densest(fill, destroy);
        std::vector<Placement> kept;

        for (Placement p : best_.placed) {
            p.sheet = number[p.sheet];

            if (p.sheet >= 0)
                kept.push_back(p);
        }

        std::stable_sort(kept.begin(), kept.end(), [](const Placement& a, const Placement& b) {
            return a.sheet < b.sheet;
        });
        // Copies are numbered anew: those placed later get the numbers after them.
        State state = job_.empty_state();

        for (Placement& p : kept)
            p.copy = state.used[p.part]++;

        state.placed = std::move(kept);

        return {std::move(state), best_score_.sheets - destroy};
    }

    /// The first sheets of an earlier layout: every other time those with the most area on them,
    /// else any.
    RestartFrom earlier_sheets(int iteration, std::mt19937_64& rng) const {
        std::vector<std::size_t> levels; // numbers of sheets, less one, for which there are any

        for (std::size_t level = 0; level < prefixes_.levels().size(); ++level)
            if (!prefixes_.levels()[level].entries().empty())
                levels.push_back(level);

        if (levels.empty())
            return cut_layout(rng);

        const std::size_t level =
            levels[(static_cast<std::uint64_t>(job_.config.seed) + iteration / 2) % levels.size()];
        const auto& entries = prefixes_.levels()[level].entries();
        std::size_t chosen = rng() % entries.size();

        if ((iteration / 2) % 2 == 0)
            chosen = static_cast<std::size_t>(
                std::max_element(
                    entries.begin(), entries.end(),
                    [](const auto& a, const auto& b) {
                        return a.metric.area < b.metric.area;
                    }
                ) -
                entries.begin()
            );

        return {entries[chosen].payload.state, static_cast<int>(level) + 1};
    }

    /// The first sheets of any layout, never its last one. Nothing when it has only one.
    RestartFrom cut_layout(std::mt19937_64& rng) const {
        const State& from = archive_.entries().empty()
                                ? best_
                                : archive_.entries()[rng() % archive_.entries().size()].payload;
        const int sheets = sheets_of(from.placed);

        if (sheets <= 1)
            return {job_.empty_state(), 0};

        const int kept = 1 + static_cast<int>(rng() % (sheets - 1));
        std::vector<Placement> placed;

        for (const Placement& p : from.placed)
            if (p.sheet < kept)
                placed.push_back(p);

        return {job_.state_of(std::move(placed)), kept};
    }

    /// At most once a second.
    void say_best() {
        if (clock_.elapsed() - last_said_ < 1)
            return;

        last_said_ = clock_.elapsed();
        const GeometryStats cache = job_.geometry.stats();
        std::cerr << "[nc] iter=" << iterations.load() << " best=" << best_score_.count << "/"
                  << job_.requested << " sheets=" << best_score_.sheets << " elapsed=" << std::fixed
                  << std::setprecision(3) << last_said_
                  << " cache=" << static_cast<unsigned long long>(cache.hits) << "/"
                  << static_cast<unsigned long long>(cache.misses) << "\n";
    }

    const Job& job_;
    const SolveClock& clock_;
    const Watch& show_;
    const bool trace_;
    mutable std::mutex mutex_; // of everything below but the flag
    State best_;
    State quick_;
    Score best_score_;
    Score quick_score_;
    CoverageArchive<State> archive_{8};
    PrefixArchive<State> prefixes_; // by the number of finished sheets
    SheetPatterns patterns_;        // single finished sheets
    std::size_t new_patterns_ = 0;  // since they were combined last
    /// How often a restart ended without all copies of a part (priority_feedback).
    std::vector<double> left_out_;
    double last_said_ = -2;
    std::atomic<bool> combining_{false};
};

}
