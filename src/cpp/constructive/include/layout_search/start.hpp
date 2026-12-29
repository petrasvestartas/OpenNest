// The first layouts: greedy ones, the given one, the large parts alone.
#pragma once
#include <algorithm>
#include <cstdlib>
#include <functional>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

#include "../layout_search.hpp"

namespace constructive::detail {

/// Large parts first, before start(): greedy starts, then partition(). Ends when all large
/// parts are placed, when `more` says so, or after `max_moves` moves.
inline void LayoutSearch::large_first(const std::function<bool()>& more, long long max_moves) {
    if (!tiered_ || started_)
        return;

    int others = 0;
    std::vector<int> large; // one entry per copy

    for (std::size_t p = 0; p < quantities_.size(); ++p) {
        if (large_[p])
            large.insert(
                large.end(), static_cast<std::size_t>(std::max(0, quantities_[p])),
                static_cast<int>(p)
            );
        else
            others += quantities_[p];
    }

    if (large.size() < 2)
        return; // one large part alone needs no grouping

    large_requested_ = static_cast<int>(large.size());
    rich_ = true;
    bench_ = others;
    const auto within = [&] {
        return !stop_() && counters_.large_moves < max_moves && more();
    };
    Layout best;
    const bool have = greedy_starts(large, best);

    // Where partition() does not apply, the greedy result stands: a fallback to moves cost a
    // third of the search time on generated jobs in which most parts are large, and settled
    // nothing.
    if (have && !best.pool.empty())
        partition(large, best, within);

    if (have) {
        // Each large part keeps the orientation it was placed in as a wish.
        for (Sheet& sheet : best.sheets)
            for (std::size_t i = 0; i < sheet.items.size(); ++i) {
                sheet.items[i].variant = sheet.placed[i].variant;
                preferred_[static_cast<std::size_t>(sheet.items[i].part)] = sheet.placed[i].variant;
            }

        large_placed_ = static_cast<int>(large.size() - best.pool.size());
        puzzle_ = std::move(best);
    }

    puzzle_ready_ = have;
    rich_ = false;
    bench_ = 0;
}

/// Start from a valid layout (placements in insertion order). Greedy constructions from the
/// empty layout are built too, and the best of all becomes the start.
inline void LayoutSearch::start(const std::vector<Placement>& layout) {
    current_ = completed(layout);
    greedy_start(!layout.empty());
    const bool large_start = puzzle_ready_ && start_with_large();
    hold_parts();

    if (large_start)
        hold_large_parts();

    best_ = current_;
    entries_listed_ = false;
    started_ = true;
    consider(current_);
}

/// The layout, with what it leaves out offered to its sheets.
inline LayoutSearch::Layout LayoutSearch::completed(const std::vector<Placement>& layout) {
    Layout out;
    std::vector<int> used(quantities_.size(), 0);

    for (const Placement& p : layout) {
        if (p.sheet < 0 || p.sheet >= max_sheets_ || p.part < 0 ||
            p.part >= static_cast<int>(quantities_.size()))
            continue;

        if (used[p.part] >= quantities_[p.part])
            continue;

        while (out.sheets.size() <= static_cast<std::size_t>(p.sheet))
            out.sheets.push_back(new_sheet(0));

        append(
            out.sheets[p.sheet],
            Item{p.part, -1, -1},
            p.variant,
            p.x,
            p.y
        );
        ++used[p.part];
    }

    for (std::size_t p = 0; p < used.size(); ++p)
        for (int c = used[p]; c < quantities_[p]; ++c)
            out.pool.push_back(static_cast<int>(p));

    refill(out);
    finish(out);

    return out;
}

/// Constructions from nothing, in every start order and direction. The best one replaces
/// current_ when it is better, or when no layout was given.
inline void LayoutSearch::greedy_start(bool has_given) {
    const int ranks = static_cast<int>(ranks_.size());
    const bool forced = options_.start_rank >= 0 && options_.start_rank < ranks;
    int from = 0;
    int to = std::min(options_.starts, ranks);

    if (forced) {
        from = options_.start_rank;
        to = from + 1;
    }

    std::vector<int> all;

    for (std::size_t p = 0; p < quantities_.size(); ++p)
        all.insert(
            all.end(), static_cast<std::size_t>(std::max(0, quantities_[p])), static_cast<int>(p)
        );

    const std::vector<double>* chosen = rank_;
    bool replace = !has_given || forced;

    for (int r = from; r < to; ++r)
        for (std::size_t d = 0; d < options_.directions.size() && !stop_(); ++d) {
            rank_ = &ranks_[static_cast<std::size_t>(r)];
            first_direction_ = d;
            Layout greedy;
            greedy.pool = all;
            refill(greedy);
            finish(greedy);

            if (replace || greedy.energy < current_.energy) {
                current_ = std::move(greedy);
                chosen = rank_;
            }

            replace = false;
        }

    rank_ = chosen;
    first_direction_ = 0;
}

inline int LayoutSearch::large_in(const Layout& layout) const {
    int n = 0;

    for (const Sheet& sheet : layout.sheets)
        for (const Placement& q : sheet.placed)
            n += large_[static_cast<std::size_t>(q.part)];

    return n;
}

/// The layout of the large parts, completed with the other parts in rank order. It becomes the
/// start when it holds more large parts than the best start found without it. Otherwise the
/// large parts were no obstacle, and nothing of the first phase is kept: no hold, no wish.
inline bool LayoutSearch::start_with_large() {
    Layout big = puzzle_;

    for (std::size_t p = 0; p < quantities_.size(); ++p)
        if (!large_[p])
            for (int c = 0; c < quantities_[p]; ++c)
                big.pool.push_back(static_cast<int>(p));

    refill(big);
    finish(big);

    if (large_in(big) > large_in(current_)) {
        current_ = std::move(big);
        return true;
    }

    std::fill(preferred_.begin(), preferred_.end(), -1);

    return false;
}

inline void LayoutSearch::no_holds() {
    limit_.assign(quantities_.size(), std::numeric_limits<int>::max());
    base_limit_ = limit_;
    waiting_.assign(quantities_.size(), 0);
    holding_ = false;
}

inline int LayoutSearch::waiting_copies(const Layout& layout, std::size_t part) const {
    return static_cast<int>(
        std::count(layout.pool.begin(), layout.pool.end(), static_cast<int>(part))
    );
}

/// A held part may not have more copies waiting in the pool than its limit. The first parts of
/// the rank are held as they stand in the start.
inline void LayoutSearch::hold_parts() {
    no_holds();

    if (options_.hold <= 0)
        return;

    std::vector<int> order(quantities_.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return (*rank_)[a] > (*rank_)[b];
    });

    if (order.size() > static_cast<std::size_t>(options_.hold))
        order.resize(static_cast<std::size_t>(options_.hold));

    for (int part : order) {
        const std::size_t q = static_cast<std::size_t>(part);
        const int out = waiting_copies(current_, q);

        if (out < quantities_[q]) {
            limit_[q] = out;
            holding_ = true;
        }
    }

    base_limit_ = limit_;
}

/// No move may give up a large part that the start holds.
inline void LayoutSearch::hold_large_parts() {
    for (std::size_t q = 0; q < quantities_.size(); ++q)
        if (large_[q]) {
            limit_[q] = std::min(limit_[q], waiting_copies(current_, q));
            holding_ = true;
        }

    base_limit_ = limit_;
}

/// Greedy starts for a set of parts (one entry per copy): every start order in every decode
/// direction.
inline bool LayoutSearch::greedy_starts(const std::vector<int>& parts, Layout& best) {
    bool have = false;

    for (std::size_t r = 0; r < ranks_.size() && r < static_cast<std::size_t>(std::max(
                                                         1,
                                                         options_.starts
                                                     ));
        ++r)
        for (std::size_t d = 0; d < options_.directions.size() && !stop_(); ++d) {
            Layout greedy;
            rank_ = &ranks_[r];
            first_direction_ = d;
            greedy.pool = parts;
            refill(greedy);
            finish(greedy);

            if (!have || greedy.energy < best.energy) {
                best = std::move(greedy);
                have = true;
            }
        }

    rank_ = &ranks_[0];
    first_direction_ = 0;

    return have;
}

} // namespace constructive::detail
