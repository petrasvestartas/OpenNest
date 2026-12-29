// A sheet as a sequence: places asked for once are remembered, and what is known not to fit.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <utility>
#include <vector>

#include "../layout_search.hpp"

namespace constructive::detail {

inline std::uint64_t LayoutSearch::mix(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;

    return x ^ (x >> 31);
}

inline std::uint64_t LayoutSearch::bits(double v) {
    std::uint64_t u;
    std::memcpy(&u, &v, sizeof u);

    return u;
}

inline LayoutSearch::Key LayoutSearch::tagged(Key state, std::uint64_t tag) {
    return {state.a + mix(tag), state.b ^ mix(tag + 0x1234567)};
}

inline LayoutSearch::Sheet LayoutSearch::new_sheet(std::size_t index) const {
    Sheet s;
    s.direction = options_.directions[index % options_.directions.size()];

    return s;
}

/// Adds a part at a place to a sheet.
inline void LayoutSearch::append(
    Sheet& sheet,
    const Item& item,
    int variant,
    double x,
    double y
) const {
    sheet.placed.push_back(
        {item.part,
            0,
            0,
            variant,
            x,
            y}
    );
    sheet.items.push_back(item);
    sheet.area += area_[item.part];
    // Order-independent: the answer of a position query depends on the set of obstacles only.
    const std::uint64_t h = mix(mix(mix(static_cast<std::uint64_t>(variant)) ^ bits(x)) ^ bits(y));
    sheet.hash.a += h;
    sheet.hash.b += mix(h ^ 0x5851f42d4c957f2dULL);
    sheet.prefix.push_back(sheet.hash);
}

inline bool LayoutSearch::fits_bounds(int vi) const {
    const Bounds& b = geometry_.variants()[vi].bounds;
    return b.max_x - b.min_x <= problem_.width + 1e-9 &&
           b.max_y - b.min_y <= problem_.height + 1e-9;
}

inline const std::vector<int>& LayoutSearch::fitting(int part) {
    return fitting_[part];
}

/// Orientations the greedy rule chooses from: those a part has without Config::large_share. An
/// extra orientation is always a wish (a turn move, a trial of turn_and_enter()): every new
/// pair of orientations costs a no-fit polygon, and the usual ones are known from the
/// constructions.
inline const std::vector<int>& LayoutSearch::choices(int part) {
    if (rich_ && options_.rich_choice)
        return fitting_[part];

    return base_[part];
}

/// Greedy rule for one item on a set of placements, remembered per (set, part, direction,
/// wish).
inline LayoutSearch::Entry LayoutSearch::query(
    const std::vector<Placement>& placed,
    Key state,
    const Item& item,
    int sheet_direction
) {
    int direction = item.direction;

    if (direction < 0)
        direction = sheet_direction;

    const bool rich = rich_ && options_.rich_choice && !item.narrow;
    const Key key = tagged(
        state,
        (static_cast<std::uint64_t>(item.part) * 16 + static_cast<std::uint64_t>(direction)) *
                0x100000000ULL +
            static_cast<std::uint64_t>(item.variant + 1) * 2 + static_cast<std::uint64_t>(rich)
    );
    const auto known = memo_.find(key);

    if (known != memo_.end()) {
        ++counters_.memo_hits;

        // the free choice answered
        if (item.strict && known->second.found && known->second.variant != item.variant)
            return {};

        return known->second;
    }

    Entry entry;

    // an interrupted query proves nothing: no memo entry
    if (!nearest(
            placed,
            item,
            direction,
            entry
        ))
        return {};

    // A wished orientation that has no position gives way to the free choice, unless the caller
    // wants this orientation or none (such a failure says nothing about the free choice: no
    // memo entry).
    if (!entry.found && item.variant >= 0) {
        if (item.strict)
            return entry;

        entry = query(
            placed,
            state,
            Item{item.part, -1, item.direction},
            sheet_direction
        );

        if (stop_())
            return {};
    }

    if (!entry.found)
        ++counters_.failed;
    else if (in_refill_)
        ++counters_.pool_found;

    if (memo_.size() >= memo_capacity_)
        memo_.clear();

    memo_.emplace(key, entry);

    return entry;
}

/// How far the orientation reaches along the packing direction.
inline double LayoutSearch::reach(int variant, bool columns) const {
    const Bounds& b = geometry_.variants()[variant].bounds;

    if (columns)
        return b.max_x - b.min_x;

    return b.max_y - b.min_y;
}

/// The orientations to ask, in turn. The first `sampled` are asked in any case, the others only
/// until one has a position.
inline std::vector<int> LayoutSearch::orientations(
    const Item& item, bool columns, std::size_t& sampled
) {
    sampled = 1;

    if (item.variant >= 0)
        return {item.variant};

    int limit = options_.variants;

    if (limit <= 0)
        limit = config_.variant_limit;

    std::vector<int> order = variant_order(
        item.narrow ? base_[item.part] : choices(item.part),
        limit,
        0,
        seed_
    );
    sampled = std::min(order.size(), static_cast<std::size_t>(limit));

    if (options_.variant_rule != 0)
        return order;

    const auto shorter = [&](int a, int b) {
        return reach(a, columns) < reach(b, columns);
    };
    const auto middle = order.begin() + static_cast<std::ptrdiff_t>(sampled);
    std::stable_sort(order.begin(), middle, shorter);
    std::stable_sort(middle, order.end(), shorter);

    return order;
}

/// Smaller is better: distances of the placed bounding box from the two edges the direction
/// packs towards.
inline std::array<double, 4> LayoutSearch::distances(int variant, Point p, int direction) const {
    struct Span {
        double near;
        double far;
    };

    const Bounds& b = geometry_.variants()[variant].bounds;
    Span main{p.y + b.min_y, p.y + b.max_y};
    Span side{p.x + b.min_x, p.x + b.max_x};

    if (direction & 1)
        side = {problem_.width - side.far, problem_.width - side.near};

    if (direction & 2)
        main = {problem_.height - main.far, problem_.height - main.near};

    if (direction & 4)
        std::swap(main, side);

    if (options_.variant_rule == 1)
        return {main.near,
            side.near,
            main.far,
            side.far};

    return {main.far,
        side.near,
        main.near,
        side.far};
}

/// Asks the geometry for the position that ends nearest. False when stopped.
inline bool LayoutSearch::nearest(
    const std::vector<Placement>& placed,
    const Item& item,
    int direction,
    Entry& entry
) {
    const bool columns = (direction & 4) != 0;
    std::size_t sampled;
    const std::vector<int> order = orientations(item, columns, sampled);
    std::array<double, 4> best{};
    ++counters_.queries;

    if (in_refill_)
        ++counters_.pool_queries;

    for (std::size_t index = 0; index < order.size(); ++index) {
        if (index == sampled && entry.found)
            break;

        const int vi = order[index];

        // The far edge of a placed box lies at least one box length from the near sheet edge:
        // this orientation cannot end nearer.
        if (entry.found && options_.variant_rule == 0 && reach(vi, columns) > best[0] + 1e-9)
            continue;

        ++counters_.positions;

        if (in_refill_)
            ++counters_.pool_positions;

        const std::vector<Point> positions = geometry_.positions(
            vi,
            placed,
            0,
            direction | (options_.corner_query ? 8 : 0),
            1,
            stop_
        );

        if (stop_())
            return false;

        if (positions.empty())
            continue;

        const Point p = positions.front();
        const std::array<double, 4> candidate = distances(vi, p, direction);

        if (!entry.found || candidate < best) {
            entry = {true,
                vi,
                p.x,
                p.y};
            best = candidate;
        }
    }

    return true;
}

/// True when the part is known to have no position on a subset of what the sheet holds.
inline bool LayoutSearch::certified(const Sheet& sheet, int part, std::size_t upto) const {
    if (!options_.certificates || failures_.empty())
        return false;

    const std::uint64_t tag = static_cast<std::uint64_t>(part);

    if (failures_.count(tagged(Key{}, tag)))
        return true;

    for (std::size_t i = 0; i < upto && i < sheet.prefix.size(); ++i)
        if (failures_.count(tagged(sheet.prefix[i], tag)))
            return true;

    return false;
}

/// Smallest number of leading placements (up to `upto`) on which the part is known to fail.
inline std::size_t LayoutSearch::first_certified(
    const Sheet& sheet, int part, std::size_t upto
) const {
    const std::size_t none = std::numeric_limits<std::size_t>::max();

    if (!options_.certificates || failures_.empty())
        return none;

    const std::uint64_t tag = static_cast<std::uint64_t>(part);

    if (failures_.count(tagged(Key{}, tag)))
        return 0;

    for (std::size_t i = 0; i < upto && i < sheet.prefix.size(); ++i)
        if (failures_.count(tagged(sheet.prefix[i], tag)))
            return i + 1;

    return none;
}

inline void LayoutSearch::certify(Key state, int part) {
    if (!options_.certificates)
        return;

    if (failures_.size() >= memo_capacity_)
        failures_.clear();

    failures_.insert(tagged(state, static_cast<std::uint64_t>(part)));
}

/// Places a part at the first free place in the order of the sheet.
inline bool LayoutSearch::place(Sheet& sheet, const Item& item) {
    if (area_[item.part] > sheet_area_ - sheet.area + sheet_area_ * 1e-10)
        return false;

    // A certificate says that the free choice has no position. A wished extra orientation is
    // not part of the free choice of the main search, so it is asked.
    const bool wished_extra = extras_ && item.variant >= 0 &&
                              geometry_.variants()[static_cast<std::size_t>(item.variant)].extra;

    if (!wished_extra && certified(sheet, item.part, sheet.prefix.size())) {
        ++counters_.certified;
        return false;
    }

    const Entry entry = query(
        sheet.placed,
        sheet.hash,
        item,
        sheet.direction
    );

    if (!entry.found) {
        // a strict or narrow question says nothing about the free choice
        if (!stop_() && !item.strict && !item.narrow)
            certify(sheet.hash, item.part);

        return false;
    }

    Item kept = item;
    kept.strict = false;
    kept.narrow = false;
    append(
        sheet,
        kept,
        entry.variant,
        entry.x,
        entry.y
    );

    return true;
}

/// Keep the first `keep` placements of a sheet and place `sequence[keep..]` again in order.
inline void LayoutSearch::rebuild(
    Layout& layout,
    std::size_t s,
    const std::vector<Item>& sequence,
    std::size_t keep
) {
    Sheet old = std::move(layout.sheets[s]);
    Sheet fresh;
    fresh.direction = old.direction;

    for (std::size_t i = 0; i < keep && i < old.placed.size(); ++i)
        append(
            fresh,
            old.items[i],
            old.placed[i].variant,
            old.placed[i].x,
            old.placed[i].y
        );

    for (std::size_t i = keep; i < sequence.size(); ++i)
        if (!place(fresh, sequence[i]))
            layout.pool.push_back(sequence[i].part);

    layout.sheets[s] = std::move(fresh);
}

/// Number of leading placements that rank at least as high as `part`.
inline std::size_t LayoutSearch::rank_position(const Sheet& sheet, int part) const {
    std::size_t position = 0;

    while (position < sheet.items.size() && (*rank_)[sheet.items[position].part] >= (*rank_)[part])
        ++position;

    return position;
}

/// How far the parts reach over the sheet.
inline double LayoutSearch::extent(const Sheet& sheet) const {
    double xmax = 0;
    double ymax = 0;

    for (const Placement& p : sheet.placed) {
        const Bounds& b = geometry_.variants()[p.variant].bounds;
        xmax = std::max(xmax, p.x + b.max_x);
        ymax = std::max(ymax, p.y + b.max_y);
    }

    const double x = xmax / problem_.width;
    const double y = ymax / problem_.height;

    if (config_.pack_axis == 1)
        return x;

    if (config_.pack_axis == 2)
        return y;

    return std::min(x, y);
}

/// Drops empty sheets and computes the value of the layout.
inline void LayoutSearch::finish(Layout& layout) const {
    layout.sheets.erase(
        std::remove_if(
            layout.sheets.begin(), layout.sheets.end(),
            [](const Sheet& s) {
                return s.placed.empty();
            }
        ),
        layout.sheets.end()
    );
    layout.area = 0;
    layout.count = 0;
    double squares = 0;

    for (const Sheet& sheet : layout.sheets) {
        layout.area += sheet.area;
        layout.count += static_cast<int>(sheet.placed.size());
        squares += (sheet.area / sheet_area_) * (sheet.area / sheet_area_);
    }

    layout.complete = layout.pool.empty() && bench_ == 0;
    const std::size_t k = layout.sheets.size();

    if (layout.complete) {
        if (k == 0)
            layout.objective = 0;
        else if (k == 1)
            layout.objective = extent(layout.sheets.front());
        else {
            double emptiest = std::numeric_limits<double>::infinity();

            for (const Sheet& sheet : layout.sheets)
                emptiest = std::min(emptiest, 0.5 * (sheet.area / sheet_area_ + extent(sheet)));

            layout.objective = static_cast<double>(k - 1) + emptiest;
        }
    } else {
        const double unplaced_area = (total_area_ - layout.area) / sheet_area_;
        // bench_: parts withheld by large_first()
        const double unplaced_count = static_cast<double>(layout.pool.size()) + bench_;
        layout.objective =
            max_sheets_ + 1 +
            (config_.area_first ? unplaced_area + 1e-3 * unplaced_count
                                : unplaced_count * (total_area_ / sheet_area_ + 1) + unplaced_area);
    }

    layout.energy = layout.objective - (k > 1 ? options_.square_weight * squares : 0);
}

inline std::vector<LayoutSearch::Item> LayoutSearch::items_of(const Sheet& sheet) {
    return sheet.items;
}

/// Entry place of a part in the sequence of a sheet: where it ranks, sometimes earlier. A sheet
/// whose higher-ranked placements already exclude the part is entered before one of them.
inline std::size_t LayoutSearch::entry_position(const Sheet& sheet, int part, Item* item) {
    std::uniform_real_distribution<double> unit(0, 1);

    if (item && options_.follow > 0 && unit(rng_) < options_.follow) {
        // Behind a part of the same shape and turned the same way, the two can lie side by
        // side.
        std::vector<std::size_t> twins;

        for (std::size_t i = 0; i < sheet.items.size(); ++i)
            if (twin_[sheet.items[i].part] == twin_[part])
                twins.push_back(i);

        if (!twins.empty()) {
            const std::size_t i = twins[rng_() % twins.size()];
            const constructive::Variant& placed = geometry_.variants()[sheet.placed[i].variant];

            for (int vi : fitting(part)) {
                const constructive::Variant& own = geometry_.variants()[vi];

                if (own.mirrored == placed.mirrored &&
                    std::abs(std::remainder(own.angle - placed.angle, 6.283185307179586)) < 1e-9) {
                    item->variant = vi;
                    break;
                }
            }

            item->direction = sheet.items[i].direction;

            return i + 1;
        }
    }

    std::size_t position = rank_position(sheet, part);
    const std::size_t blocked = first_certified(sheet, part, position);

    if (blocked != std::numeric_limits<std::size_t>::max() && blocked > 0)
        position = rng_() % blocked;

    while (position > 0 && unit(rng_) < options_.earlier)
        --position;

    return position;
}

} // namespace constructive::detail
