// Waiting parts go onto the sheets, by themselves or by force.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <numeric>
#include <random>
#include <utility>
#include <vector>

#include "../layout_search.hpp"

namespace constructive::detail {

/// Offer the pool to the sheets, highest rank first and fullest sheet first; open another sheet
/// while the stock allows.
inline void LayoutSearch::refill(Layout& layout) {
    if (layout.pool.empty())
        return;

    in_refill_ = true;
    std::stable_sort(layout.pool.begin(), layout.pool.end(), [&](int a, int b) {
        return (*rank_)[a] > (*rank_)[b];
    });
    std::vector<int> rest;

    for (int part : layout.pool)
        if (!onto_fullest(layout, part) && !onto_new_sheet(layout, part))
            rest.push_back(part);

    layout.pool = std::move(rest);
    in_refill_ = false;
}

/// Puts the part on the fullest sheet that takes it.
inline bool LayoutSearch::onto_fullest(Layout& layout, int part) {
    std::vector<std::size_t> order(layout.sheets.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return layout.sheets[a].area > layout.sheets[b].area;
    });

    for (std::size_t s : order) {
        Sheet& sheet = layout.sheets[s];
        const bool known = area_[part] > sheet_area_ - sheet.area + sheet_area_ * 1e-10 ||
                           certified(sheet, part, sheet.placed.size());

        if (place(sheet, Item{part, -1, -1}))
            return true;

        if (!known && !stop_() && options_.certificates)
            certify_failure(sheet, part);
    }

    return false;
}

/// After a fresh failure on the full sheet. Asks once whether the part already fails among the
/// placements that rank above it: that answer outlives most later moves on this sheet.
inline void LayoutSearch::certify_failure(const Sheet& sheet, int part) {
    const std::size_t leading = rank_position(sheet, part);

    if (leading >= sheet.placed.size())
        return;

    const std::vector<Placement> head(
        sheet.placed.begin(), sheet.placed.begin() + static_cast<std::ptrdiff_t>(leading)
    );
    Key state{};

    if (leading)
        state = sheet.prefix[leading - 1];

    const Entry entry = query(
        head,
        state,
        Item{part, -1, -1},
        sheet.direction
    );

    if (!entry.found && !stop_())
        certify(state, part);
}

/// Opens a sheet for a part; false when there is none left.
inline bool LayoutSearch::onto_new_sheet(Layout& layout, int part) {
    if (layout.sheets.size() >= static_cast<std::size_t>(max_sheets_))
        return false;

    Sheet sheet = new_sheet(first_direction_ + layout.sheets.size());

    if (!place(sheet, Item{part, -1, -1}))
        return false;

    layout.sheets.push_back(std::move(sheet));

    return true;
}

/// Random placed part, weighted towards large ones (they decide what else fits).
inline bool LayoutSearch::pick(const Layout& layout, std::size_t& s, std::size_t& i) {
    double total = 0;

    for (const Sheet& sheet : layout.sheets)
        for (const Placement& p : sheet.placed)
            total += std::sqrt(area_[p.part]);

    if (!(total > 0))
        return false;

    std::uniform_real_distribution<double> unit(0, total);
    double r = unit(rng_);

    for (s = 0; s < layout.sheets.size(); ++s)
        for (i = 0; i < layout.sheets[s].placed.size(); ++i) {
            r -= std::sqrt(area_[layout.sheets[s].placed[i].part]);

            if (r <= 0)
                return true;
        }

    for (s = layout.sheets.size(); s-- > 0;)
        if (!layout.sheets[s].placed.empty()) {
            i = layout.sheets[s].placed.size() - 1;
            return true;
        }

    return false;
}

/// An entering part: mostly left to the greedy rule, sometimes with a random orientation or
/// corner.
inline LayoutSearch::Item LayoutSearch::entering(int part) {
    Item item{part, -1, -1};
    std::uniform_real_distribution<double> unit(0, 1);
    const std::vector<int>& allowed = fitting(part);

    if (allowed.size() > 1 && unit(rng_) < options_.wish_turn)
        item.variant = allowed[rng_() % allowed.size()];

    if (options_.corners.size() > 1 && unit(rng_) < options_.wish_corner)
        item.direction = options_.corners[rng_() % options_.corners.size()];

    // A large part enters half of the time in the orientation that large_first() found for it.
    if (tiered_ && !rich_ && item.variant < 0 && preferred_[static_cast<std::size_t>(part)] >= 0 &&
        unit(rng_) < 0.5)
        item.variant = preferred_[static_cast<std::size_t>(part)];

    return item;
}

/// Index of one of the three highest-ranked placements of a sheet.
inline std::size_t LayoutSearch::leading_item(const Sheet& sheet) {
    std::vector<std::size_t> order(sheet.items.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return area_[sheet.items[a].part] > area_[sheet.items[b].part];
    });

    return order[rng_() % std::min<std::size_t>(3, order.size())];
}

/// Forced entry after a stall: a large waiting part goes near the front of a sheet, and the
/// parts behind it make room. The entries are tried once and sorted by cost; each stall takes
/// the next one and holds the part until the next stall.
inline void LayoutSearch::release() {
    if (!holding_)
        return;

    limit_ = base_limit_;
    holding_ = false;

    for (int l : limit_)
        if (l != std::numeric_limits<int>::max()) {
            holding_ = true;
            break;
        }
}

/// True when a held part has more copies waiting in the pool than its limit allows.
inline bool LayoutSearch::gives_up(const Layout& layout) {
    if (!holding_)
        return false;

    std::fill(waiting_.begin(), waiting_.end(), 0);

    for (int part : layout.pool)
        if (++waiting_[static_cast<std::size_t>(part)] > limit_[static_cast<std::size_t>(part)])
            return true;

    return false;
}

/// One waiting copy of `part` enters sheet `s` at place `at`. False when it has no position
/// there, when a held part had to leave for it, or when the search was stopped.
inline bool LayoutSearch::enter(
    Layout& layout,
    int part,
    std::size_t s,
    std::size_t at
) {
    const auto before = std::count(layout.pool.begin(), layout.pool.end(), part);
    layout.pool.erase(std::find(layout.pool.begin(), layout.pool.end(), part));
    std::vector<Item> sequence = items_of(layout.sheets[s]);
    sequence.insert(sequence.begin() + static_cast<std::ptrdiff_t>(at), Item{part, -1, -1});
    rebuild(
        layout,
        s,
        sequence,
        at
    );

    if (std::count(layout.pool.begin(), layout.pool.end(), part) >= before)
        return false;

    refill(layout);

    if (stop_())
        return false;

    finish(layout);

    return !gives_up(layout);
}

/// Forces a waiting part onto a sheet; others may have to leave.
inline void LayoutSearch::force(Layout& layout, int places) {
    if (!entries_listed_ && !list_entries(layout, places))
        return; // an interrupted list is not kept

    if (entries_.empty())
        return;

    const Forced entry = entries_[entry_next_++ % entries_.size()];
    const std::size_t part = static_cast<std::size_t>(entry.part);
    const int before = waiting_copies(layout, part);
    Layout candidate = layout;

    if (!enter(
            candidate,
            entry.part,
            entry.sheet,
            entry.at
        ))
        return;

    layout = std::move(candidate);
    limit_[part] = std::min(limit_[part], before - 1);
    holding_ = true;
    ++counters_.kicks;
}

/// Different parts of the pool, largest first.
inline std::vector<int> LayoutSearch::largest_waiting(
    const Layout& layout, std::size_t most
) const {
    std::vector<int> waiting = layout.pool;
    std::sort(waiting.begin(), waiting.end(), [&](int a, int b) {
        if (area_[a] != area_[b])
            return area_[a] > area_[b];

        return a < b;
    });
    // copies of a part are neighbours now
    waiting.erase(std::unique(waiting.begin(), waiting.end()), waiting.end());

    if (waiting.size() > most)
        waiting.resize(most);

    return waiting;
}

/// Tries every entry of force() once and sorts them by cost. False when stopped.
inline bool LayoutSearch::list_entries(const Layout& layout, int places) {
    entries_.clear();
    entry_next_ = 0;

    for (int part : largest_waiting(layout, 3))
        for (std::size_t s = 0; s < layout.sheets.size(); ++s) {
            const std::size_t last =
                std::min(layout.sheets[s].items.size(), static_cast<std::size_t>(places));

            for (std::size_t at = 0; at <= last; ++at) {
                Layout candidate = layout;

                if (enter(
                        candidate,
                        part,
                        s,
                        at
                    ))
                    entries_.push_back(
                        {part,
                            s,
                            at,
                            candidate.energy}
                    );

                if (stop_())
                    return false;
            }
        }

    std::stable_sort(entries_.begin(), entries_.end(), [](const Forced& a, const Forced& b) {
        return a.energy < b.energy;
    });
    entries_listed_ = true;

    return true;
}

/// The two ways out of a stall of large_first(). A waiting part enters a sheet in each angle at
/// each of the first places; or (`both`) it enters where it ranks while one part of the sheet
/// is turned, all of them and all angles in turn. The first try that leaves fewer parts waiting
/// becomes `layout`. The second way costs several times as many no-fit polygons.
inline bool LayoutSearch::turn_and_enter(
    Layout& layout, const std::function<bool()>& within, bool both
) {
    // Sheets with the most free room first.
    std::vector<std::size_t> sheets(layout.sheets.size());
    std::iota(sheets.begin(), sheets.end(), 0);
    std::stable_sort(sheets.begin(), sheets.end(), [&](std::size_t a, std::size_t b) {
        return layout.sheets[a].area < layout.sheets[b].area;
    });

    for (int part : largest_waiting(layout, 2))
        for (std::size_t s : sheets) {
            if (area_[part] > sheet_area_ - layout.sheets[s].area + sheet_area_ * 1e-10)
                continue;

            Trial result = enter_in_each_angle(
                layout,
                part,
                s,
                within
            );

            if (result == NO_GAIN && both)
                result = enter_beside_turned(
                    layout,
                    part,
                    s,
                    within
                );

            if (result != NO_GAIN)
                return result == GAIN;
        }

    return false;
}

/// The parts of the sheet with the orientation they stand in as a wish: placed again behind a
/// new neighbour, a part then asks for one no-fit polygon and not for one per orientation of
/// the greedy rule (the rule still decides when the wish has no position).
inline std::vector<LayoutSearch::Item> LayoutSearch::standing(const Sheet& sheet) {
    std::vector<Item> items = sheet.items;

    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].variant < 0)
            items[i].variant = sheet.placed[i].variant;

    return items;
}

/// Tries a part at every angle at the first places of a sheet.
inline LayoutSearch::Trial LayoutSearch::enter_in_each_angle(
    Layout& layout,
    int part,
    std::size_t s,
    const std::function<bool()>& within
) {
    const std::vector<Item> items = standing(layout.sheets[s]);

    for (int turned : fitting(part))
        for (std::size_t at = 0; at <= std::min<std::size_t>(items.size(), 3); ++at) {
            if (!within())
                return STOPPED;

            std::vector<Item> sequence = items;
            Item item{part, turned, -1};
            item.strict = true;
            insert_at(sequence, at, item);
            const Trial result = try_sequence(
                layout,
                part,
                s,
                sequence,
                at
            );

            if (result != NO_GAIN)
                return result;
        }

    return NO_GAIN;
}

/// Tries a part beside a placed one that is turned.
inline LayoutSearch::Trial LayoutSearch::enter_beside_turned(
    Layout& layout,
    int part,
    std::size_t s,
    const std::function<bool()>& within
) {
    const std::vector<Item> items = standing(layout.sheets[s]);
    const std::vector<Placement> placed = layout.sheets[s].placed;
    const std::size_t at = rank_position(layout.sheets[s], part);

    for (std::size_t i = 0; i < items.size(); ++i)
        for (int turned : fitting(items[i].part)) {
            if (turned == placed[i].variant)
                continue;

            if (!within())
                return STOPPED;

            std::vector<Item> sequence = items;
            sequence[i].variant = turned;
            sequence[i].strict = true;
            // one no-fit polygon per usual orientation, not per sampled one
            Item item{part, -1, -1};
            item.narrow = true;
            insert_at(sequence, at, item);
            const Trial result = try_sequence(
                layout,
                part,
                s,
                sequence,
                std::min(i, at)
            );

            if (result != NO_GAIN)
                return result;
        }

    return NO_GAIN;
}

/// Places the sequence, which holds one more copy of `part`, from `keep` on. A gain when fewer
/// parts wait.
inline LayoutSearch::Trial LayoutSearch::try_sequence(
    Layout& layout,
    int part,
    std::size_t s,
    const std::vector<Item>& sequence,
    std::size_t keep
) {
    Layout candidate = layout;
    const int before = waiting_copies(candidate, static_cast<std::size_t>(part));
    candidate.pool.erase(std::find(candidate.pool.begin(), candidate.pool.end(), part));
    rebuild(
        candidate,
        s,
        sequence,
        keep
    );
    ++counters_.large_moves;

    if (stop_())
        return STOPPED;

    // Not in, or in at the cost of another part of this sheet that finds no place elsewhere.
    if (waiting_copies(candidate, static_cast<std::size_t>(part)) >= before)
        return NO_GAIN;

    if (candidate.pool.size() >= layout.pool.size()) {
        refill(candidate);

        if (stop_())
            return STOPPED;
    }

    finish(candidate);

    if (gives_up(candidate) || candidate.pool.size() >= layout.pool.size())
        return NO_GAIN;

    layout = std::move(candidate);

    return GAIN;
}

/// A part enters a sheet; what no longer fits behind it leaves.
inline void LayoutSearch::enter(Layout& layout, std::size_t s, int part) {
    std::vector<Item> sequence = items_of(layout.sheets[s]);
    Item item = entering(part);
    const std::size_t position = entry_position(layout.sheets[s], part, &item);
    insert_at(sequence, position, item);
    rebuild(
        layout,
        s,
        sequence,
        position
    );
}

} // namespace constructive::detail
