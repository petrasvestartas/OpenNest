// The small moves of the search, and what is done when none helps.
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

/// The systematic trials of turn_and_enter() on a layout of large parts, then up to `moves`
/// moves of the main search, with the trials and forced entry at a stall. Ends when no part
/// waits or `within` says so.
inline void LayoutSearch::improve(
    Layout& best,
    int items,
    long long moves,
    const std::function<bool()>& within
) {
    long long last = std::numeric_limits<long long>::max();

    if (moves < last - counters_.large_moves)
        last = counters_.large_moves + moves;

    const auto go = [&] {
        return counters_.large_moves < last && within();
    };
    no_holds();
    entries_listed_ = false;
    Layout current = best;
    std::uniform_real_distribution<double> unit(0, 1);
    const double temperature = options_.temperature * mean_part_;
    const int patience = std::max(60, 8 * items);
    int since = 0;
    int idle = 0;
    bool tried = false; // turn_and_enter() has failed on `best`

    // The systematic trials first: they answer most questions, the moves are for the rest.
    while (!best.pool.empty() && !tried && within()) {
        if (turn_and_enter(current, within, moves > 0))
            best = current;
        else
            tried = true;
    }

    while (!best.pool.empty() && idle < 1000 && go()) {
        Layout candidate = current;

        if (!mutate(candidate)) {
            ++idle;
            continue;
        }

        if (stop_())
            break;

        idle = 0;
        finish(candidate);
        ++counters_.large_moves;
        const bool lost = gives_up(candidate);
        const double delta = candidate.energy - current.energy;

        if (!lost && (delta <= 0 || unit(rng_) < std::exp(-delta / temperature))) {
            current = std::move(candidate);

            if (current.energy < best.energy - 1e-12) {
                best = current;
                since = 0;
                tried = false;
                entries_listed_ = false;
            }
        }

        if (++since < patience)
            continue;

        since = 0;

        if (!leave_stall(
                best,
                current,
                tried,
                go
            ))
            break;
    }

    no_holds();
    entries_listed_ = false;
}

/// First the systematic trials on the best layout. If none helps, a waiting part is forced into
/// the front of a sheet and held: what it displaces waits now and gets the trials. False when
/// the time is up.
inline bool LayoutSearch::leave_stall(
    Layout& best,
    Layout& current,
    bool& tried,
    const std::function<bool()>& go
) {
    current = best;
    release();

    if (!tried) {
        if (turn_and_enter(current, go)) {
            best = current;
            entries_listed_ = false;

            return true;
        }

        tried = true;
    }

    if (!go())
        return false;

    force(current, 3);

    if (!current.pool.empty() && go() && turn_and_enter(current, go) &&
        current.energy < best.energy - 1e-12) {
        best = current;
        tried = false;
        entries_listed_ = false;
        release();
    }

    return true;
}

/// One large random change, accepted as it comes: the way out of a layout that no small move
/// improves.
inline void LayoutSearch::kick(Layout& layout) {
    const std::size_t n = layout.sheets.size();

    if (n == 0)
        return;

    std::uniform_real_distribution<double> unit(0, 1);
    const double roll = unit(rng_);

    if (!layout.pool.empty() && (roll < 0.4 || n == 1)) {
        const int part = draw_from_pool(layout);
        const std::size_t s = rng_() % n;
        enter_near_front(
            layout,
            s,
            layout.sheets[s].items,
            part
        );
    } else if (n > 1) {
        const std::size_t s = rng_() % n;
        const std::size_t t = other_than(s, n);
        const std::size_t i = leading_item(layout.sheets[s]);

        if (roll < 0.8)
            exchange(
                layout,
                s,
                layout.sheets[s].items,
                i,
                t,
                layout.sheets[t].items,
                leading_item(layout.sheets[t])
            );
        else
            lead_other_sheet(
                layout,
                s,
                i,
                t
            );
    } else {
        // One sheet: a leading part moves to the front of the sequence in a random orientation.
        const std::size_t i = leading_item(layout.sheets[0]);
        std::vector<Item> sequence = layout.sheets[0].items;
        const Item item = entering(sequence[i].part);
        erase_at(sequence, i);
        sequence.insert(sequence.begin(), item);
        rebuild(
            layout,
            0,
            sequence,
            0
        );
    }

    refill(layout);
    finish(layout);
    ++counters_.kicks;
}

/// Large parts more often.
inline int LayoutSearch::draw_from_pool(Layout& layout) {
    std::uniform_real_distribution<double> unit(0, 1);
    double sum = 0;

    for (int part : layout.pool)
        sum += area_[part];

    double r = unit(rng_) * sum;
    std::size_t chosen = layout.pool.size() - 1;

    for (std::size_t k = 0; k < layout.pool.size(); ++k) {
        r -= area_[layout.pool[k]];

        if (r <= 0) {
            chosen = k;
            break;
        }
    }

    const int part = layout.pool[chosen];
    layout.pool.erase(layout.pool.begin() + static_cast<std::ptrdiff_t>(chosen));

    return part;
}

inline std::size_t LayoutSearch::other_than(std::size_t s, std::size_t n) {
    const std::size_t t = rng_() % (n - 1);

    if (t >= s)
        return t + 1;

    return t;
}

inline void LayoutSearch::erase_at(std::vector<Item>& sequence, std::size_t i) {
    sequence.erase(sequence.begin() + static_cast<std::ptrdiff_t>(i));
}

inline void LayoutSearch::insert_at(std::vector<Item>& sequence, std::size_t i, const Item& item) {
    sequence.insert(sequence.begin() + static_cast<std::ptrdiff_t>(i), item);
}

inline void LayoutSearch::enter_near_front(
    Layout& layout,
    std::size_t s,
    std::vector<Item> sequence,
    int part
) {
    const std::size_t position = rng_() % (std::min<std::size_t>(2, sequence.size()) + 1);
    insert_at(sequence, position, entering(part));
    rebuild(
        layout,
        s,
        sequence,
        position
    );
}

/// Item i of sheet s moves to the front of sheet t.
inline void LayoutSearch::lead_other_sheet(
    Layout& layout,
    std::size_t s,
    std::size_t i,
    std::size_t t
) {
    std::vector<Item> from = layout.sheets[s].items;
    const std::vector<Item> to = layout.sheets[t].items;
    const int part = from[i].part;
    erase_at(from, i);
    rebuild(
        layout,
        s,
        from,
        i
    );
    enter_near_front(
        layout,
        t,
        to,
        part
    );
}

/// Item i of the sequence a and item j of the sequence b change places. False when they are the
/// same part.
inline bool LayoutSearch::exchange(
    Layout& layout,
    std::size_t s,
    std::vector<Item> a,
    std::size_t i,
    std::size_t t,
    std::vector<Item> b,
    std::size_t j
) {
    const int pa = a[i].part;
    const int pb = b[j].part;

    if (pa == pb)
        return false;

    a[i] = entering(pb);
    b[j] = entering(pa);
    rebuild(
        layout,
        s,
        a,
        i
    );
    rebuild(
        layout,
        t,
        b,
        j
    );

    return true;
}

/// One small random change. False when nothing changed.
inline bool LayoutSearch::mutate(Layout& layout) {
    using Move = bool (LayoutSearch::*)(Layout&);

    struct Choice {
        double weight;
        Move move;
    };

    const std::size_t n = layout.sheets.size();

    if (n == 0)
        return false;

    const Choice choices[8] = {
        {layout.pool.empty() ? 0 : options_.weight_insert, &LayoutSearch::insert_from_pool},
        {n > 1 ? options_.weight_relocate : 0, &LayoutSearch::change_sheet},
        {n > 1 ? options_.weight_exchange : 0, &LayoutSearch::exchange_two},
        {options_.weight_reorder, &LayoutSearch::reorder},
        {options_.weight_swap, &LayoutSearch::swap_two},
        {options_.directions.size() > 1 ? options_.weight_flip : 0,
            &LayoutSearch::change_direction},
        {options_.weight_turn, &LayoutSearch::turn_one},
        {options_.corners.size() > 1 ? options_.weight_corner : 0, &LayoutSearch::change_corner}};
    double total = 0;

    for (const Choice& c : choices)
        total += c.weight;

    std::uniform_real_distribution<double> unit(0, 1);
    double roll = unit(rng_) * total;
    int k = 0;

    for (; k < 7; ++k) {
        roll -= choices[k].weight;

        if (roll < 0)
            break;
    }

    while (k > 0 && choices[k].weight <= 0)
        --k; // guard against rounding at the upper end

    if (choices[k].weight <= 0 || !(this->*choices[k].move)(layout))
        return false;

    refill(layout);

    return true;
}

/// Sheets with more free room are tried more often.
inline bool LayoutSearch::insert_from_pool(Layout& layout) {
    const int part = draw_from_pool(layout);
    std::uniform_real_distribution<double> unit(0, 1);
    double room = 0;

    for (const Sheet& sheet : layout.sheets)
        room += std::max(0.05, 1 - sheet.area / sheet_area_);

    double r = unit(rng_) * room;
    std::size_t s = layout.sheets.size() - 1;

    for (std::size_t k = 0; k < layout.sheets.size(); ++k) {
        r -= std::max(0.05, 1 - layout.sheets[k].area / sheet_area_);

        if (r <= 0) {
            s = k;
            break;
        }
    }

    enter(layout, s, part);

    return true;
}

/// Moves a part to another sheet.
inline bool LayoutSearch::change_sheet(Layout& layout) {
    std::size_t s;
    std::size_t i;

    if (!pick(layout, s, i))
        return false;

    const std::size_t t = other_than(s, layout.sheets.size());
    const int part = layout.sheets[s].items[i].part;
    std::vector<Item> from = items_of(layout.sheets[s]);
    erase_at(from, i);
    rebuild(
        layout,
        s,
        from,
        i
    );
    enter(layout, t, part);

    return true;
}

/// Two parts on different sheets change places.
inline bool LayoutSearch::exchange_two(Layout& layout) {
    std::size_t s;
    std::size_t i;
    std::size_t t;
    std::size_t j;

    if (!pick(layout, s, i) || !pick(layout, t, j) || s == t)
        return false;

    return exchange(
        layout,
        s,
        items_of(layout.sheets[s]),
        i,
        t,
        items_of(layout.sheets[t]),
        j
    );
}

/// A part moves to another place in its own sequence.
inline bool LayoutSearch::reorder(Layout& layout) {
    std::size_t s;
    std::size_t i;

    if (!pick(layout, s, i))
        return false;

    std::vector<Item> sequence = items_of(layout.sheets[s]);

    if (sequence.size() < 2)
        return false;

    const std::size_t position = other_than(i, sequence.size());
    const Item item = sequence[i];
    erase_at(sequence, i);
    insert_at(sequence, position, item);
    rebuild(
        layout,
        s,
        sequence,
        std::min(i, position)
    );

    return true;
}

/// Two parts of one sheet change places.
inline bool LayoutSearch::swap_two(Layout& layout) {
    std::size_t s;
    std::size_t i;

    if (!pick(layout, s, i))
        return false;

    std::vector<Item> sequence = items_of(layout.sheets[s]);

    if (sequence.size() < 2)
        return false;

    const std::size_t j = other_than(i, sequence.size());

    if (sequence[i].part == sequence[j].part)
        return false;

    std::swap(sequence[i], sequence[j]);
    rebuild(
        layout,
        s,
        sequence,
        std::min(i, j)
    );

    return true;
}

/// Another one than `current`, in at most eight draws.
inline int LayoutSearch::draw_other(const std::vector<int>& from, int current) {
    int wish = current;

    for (int attempt = 0; attempt < 8 && wish == current; ++attempt)
        wish = from[rng_() % from.size()];

    return wish;
}

/// A sheet is decoded in another direction.
inline bool LayoutSearch::change_direction(Layout& layout) {
    Sheet& sheet = layout.sheets[rng_() % layout.sheets.size()];
    const std::vector<Item> sequence = items_of(sheet);
    const int direction = draw_other(options_.directions, sheet.direction);

    if (direction == sheet.direction)
        return false;

    sheet.direction = direction;
    rebuild(
        layout,
        static_cast<std::size_t>(&sheet - layout.sheets.data()),
        sequence,
        0
    );

    return true;
}

/// All orientations while the large parts are placed alone. The main search adds the
/// orientation of that first phase to the usual ones.
inline std::vector<int> LayoutSearch::orientations_of(int part) {
    if (rich_)
        return fitting(part);

    std::vector<int> allowed = base_[part];

    if (!tiered_)
        return allowed;

    const int wish = preferred_[static_cast<std::size_t>(part)];

    if (wish >= 0 && std::find(allowed.begin(), allowed.end(), wish) == allowed.end())
        allowed.push_back(wish);

    return allowed;
}

/// A part is given another orientation.
inline bool LayoutSearch::turn_one(Layout& layout) {
    std::size_t s;
    std::size_t i;

    if (!pick(layout, s, i))
        return false;

    std::vector<Item> sequence = items_of(layout.sheets[s]);
    const std::vector<int> allowed = orientations_of(sequence[i].part);

    if (allowed.size() < 2)
        return false;

    const int current = layout.sheets[s].placed[i].variant;
    const int wish = draw_other(allowed, current);

    if (wish == current)
        return false;

    sequence[i].variant = wish;
    rebuild(
        layout,
        s,
        sequence,
        i
    );

    return true;
}

/// A part is packed towards another corner.
inline bool LayoutSearch::change_corner(Layout& layout) {
    std::size_t s;
    std::size_t i;

    if (!pick(layout, s, i))
        return false;

    std::vector<Item> sequence = items_of(layout.sheets[s]);
    int current = sequence[i].direction;

    if (current < 0)
        current = layout.sheets[s].direction;

    const int wish = draw_other(options_.corners, current);

    if (wish == current)
        return false;

    sequence[i].direction = wish;
    rebuild(
        layout,
        s,
        sequence,
        i
    );

    return true;
}

/// Hand a layout to the caller when it beats everything handed over so far.
inline void LayoutSearch::consider(const Layout& layout) {
    if (offered_ && !(layout.objective < top_objective_ - 1e-12))
        return;

    if (!offer(layout))
        return;

    offered_ = true;
    top_objective_ = layout.objective;
    top_area_ = layout.area;
    top_count_ = layout.count;
    ++counters_.improved;
}

/// Check a layout with the exact test and publish it. A memo answer is trusted during the
/// search; nothing reaches the caller without this check.
inline bool LayoutSearch::offer(const Layout& layout) {
    std::vector<Placement> out;
    std::vector<int> copy(quantities_.size(), 0);
    std::vector<std::size_t> order(layout.sheets.size());
    std::iota(order.begin(), order.end(), 0);

    if (layout.complete && order.size() > 1) {
        // Identical stock: the sheet with the largest remnant goes last.
        std::size_t shortest = 0;

        for (std::size_t s = 1; s < order.size(); ++s)
            if (extent(layout.sheets[s]) < extent(layout.sheets[shortest]))
                shortest = s;

        order.erase(order.begin() + static_cast<std::ptrdiff_t>(shortest));
        order.push_back(shortest);
    }

    for (std::size_t k = 0; k < order.size(); ++k) {
        std::vector<Placement> previous;

        for (const Placement& p : layout.sheets[order[k]].placed) {
            if (copy[p.part] >= quantities_[p.part] || !geometry_.valid(
                                                           p.variant, {p.x, p.y},
                                                           previous,
                                                           0
                                                       )) {
                ++counters_.rejected_invalid;
                memo_.clear();

                return false;
            }

            previous.push_back(p);
            out.push_back(
                {p.part,
                    copy[p.part]++,
                    static_cast<int>(k),
                    p.variant,
                    p.x,
                    p.y}
            );
        }
    }

    ++counters_.published;
    publish_(out);

    return true;
}

} // namespace constructive::detail
