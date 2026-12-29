#pragma once
#include "constructive.hpp"
#include "set_plan.hpp"
#include "variant_sampling.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace constructive::detail {
/// Local search over whole layouts.
///
/// A layout is a sequence of parts per sheet and a pool of parts without a place. A move changes
/// one
/// or two sequences: a part enters from the pool, changes sheet, changes place with another, moves
/// within its sequence, or gets another angle or corner. The sheet keeps what comes before the
/// change and places the rest again: every part at the first position in the packing direction, in
/// the angle that ends nearest. What no longer fits goes to the pool, and the pool is offered to
/// every sheet, largest first. Two memos save geometry: the position of a part on a sheet with
/// exactly these parts, and that it has none on a sheet with at least these.
///
/// Smaller is better, in sheets. With parts left out: their number, or their area with area_first.
/// Else the sheets before the emptiest one, plus the mean of its fill and its extent; for a single
/// sheet, its extent. The search also likes sheets that are very full beside empty ones (sum of
/// squared fills), but only the first measure decides which layout is returned.
///
/// Large parts first (Config::large_share): when few large parts decide whether a job fits, their
/// angle matters. They get more angles (geometry.cpp) and large_first() places them alone, where
/// trying many is cheap. If that places more of them than the usual start, the search begins there
/// and never gives a large part up. If not, the phase changes nothing.
///
/// Published basis: decoding a sequence with a leftmost-lowest rule and searching the sequence with
/// reinsertions and swaps is the method of Burke, Hellier, Kendall and Whitwell (Operations
/// Research
/// 54, 2006, and 58, 2010). The squared-fill term is the bin-packing fitness of Falkenauer (1996).
/// The sheets, the pool, the partial re-decode and the memos are additions.
class LayoutSearch {
public:
    using Publish = std::function<void(const std::vector<Placement>&)>;

    /// What the search has done, for measurements.
    struct Counters {
        long long moves = 0;
        long long accepted = 0;
        long long improved = 0;
        long long queries = 0;
        long long positions = 0;
        long long memo_hits = 0;
        long long certified = 0;
        long long published = 0;
        long long rejected_invalid = 0;
        long long kicks = 0;
        long long pool_queries = 0;
        long long pool_positions = 0;
        long long pool_found = 0;
        long long failed = 0;
        long long large_moves = 0;
        long long group_tests = 0;
        long long group_fits = 0;
    };

    /// Options of the layout search.
    struct Options {
        /// Decode directions a sheet may use (bit 0 right, bit 1 top, bit 2 column-major).
        std::vector<int> directions{0};
        std::vector<int> corners; // directions a single part may be given by a move; empty: none
        /// Orientation choice: 0 nearest far edge of the bounding box, 1 nearest near edge.
        int variant_rule = 0;
        double temperature = 0.25; // start temperature, in mean part areas
        double cooling = 40;       // start temperature / end temperature

        /// Moves without a new best before the search returns to the best layout; 0: automatic.
        int patience = 0;
        double square_weight = 0.25;
        /// Chance that an entering part moves one more place towards the front.
        double earlier = 0.35;
        double weight_insert = 4;
        double weight_relocate = 2;
        double weight_exchange = 1.5;
        double weight_reorder = 1.5;
        double weight_swap = 1;
        double weight_flip = 0.25;
        double weight_turn = 1;
        double weight_corner = 0.5;
        double wish_turn = 0; // chance that an entering part is given a random orientation / corner
        double wish_corner = 0;
        /// >0: a stalled search continues from the best layout after one large random change.
        double kick = 0;

        /// Chance that an entering part goes directly behind a part of the same shape, turned the
        /// same way. Off: it lost on 7 of 12 generated jobs and won on 1.
        double follow = 0;
        bool certificates = true;

        /// Asks the geometry for the first position from the corners of the free region only.
        bool corner_query = true;
        int starts = 3; // greedy start orders tried: area, length, area x length

        /// 0 or more: starts from this greedy order alone (0 area, 1 length, 2 area x length),
        /// whatever the constructions gave.
        int start_rank = -1;

        /// The so many highest-ranked parts that the start places are never given up by a move.
        int hold = 0;

        /// Above 0: a stalled search lets a waiting part enter among the first `force` places of a
        /// sheet, whatever it displaces, and keeps it until the next stall.
        int force = 0;

        /// Orientations the greedy rule asks before it settles for one that has a position; 0:
        /// Config::variant_limit.
        int variants = 0;
        bool trace = false; // partition() reports every set it tests on stderr

        /// large_first(): the greedy rule samples among all orientations of a large part. False:
        /// among the usual ones only, which is cheaper but finds turned parts by a wish or not.
        bool rich_choice = true;
    };

    LayoutSearch(
        const Problem& problem,
        const Config& config,
        Geometry& geometry,
        const std::vector<int>& quantities,
        Stop stop,
        Publish publish,
        std::uint64_t seed,
        Options options
    )
        : problem_(problem),
          config_(config),
          geometry_(geometry),
          quantities_(quantities),
          stop_(std::move(stop)),
          publish_(std::move(publish)),
          rng_(seed),
          seed_(seed),
          options_(std::move(options)),
          sheet_area_(problem.width * problem.height) {
        if (options_.directions.empty())
            options_.directions.push_back(0);

        for (int& d : options_.directions)
            d = ((d % 8) + 8) % 8;

        for (int& d : options_.corners)
            d = ((d % 8) + 8) % 8;

        const std::size_t parts = quantities_.size();
        area_.assign(parts, 0);
        large_.assign(parts, 0);
        preferred_.assign(parts, -1);
        std::vector<double> length(parts, 0);
        std::vector<double> slender(parts, 0);

        for (std::size_t p = 0; p < parts; ++p) {
            const std::vector<int>& own = geometry_.variants_for(static_cast<int>(p));

            if (own.empty())
                continue;

            area_[p] = geometry_.variants()[own.front()].area;
            total_area_ += area_[p] * quantities_[p];
            requested_ += quantities_[p];
            double longest = std::numeric_limits<double>::infinity();
            double shortest = longest;

            for (int vi : own) {
                const Bounds& b = geometry_.variants()[vi].bounds;
                const double w = b.max_x - b.min_x;
                const double h = b.max_y - b.min_y;
                const int extra = geometry_.variants()[vi].extra;

                if (extra == 1) {
                    large_[p] = 1;
                    tiered_ = true;
                }

                if (extra)
                    extras_ = true;
                else {
                    longest = std::min(longest, std::max(w, h));
                    shortest = std::min(shortest, std::min(w, h));
                }

                if (fits_bounds(vi)) {
                    fitting_[static_cast<int>(p)].push_back(vi);

                    if (!extra)
                        base_[static_cast<int>(p)].push_back(vi);
                }
            }

            // A part that fits the sheet in an extra orientation only has no others to fall back
            // on.
            if (base_[static_cast<int>(p)].empty())
                base_[static_cast<int>(p)] = fitting_[static_cast<int>(p)];

            length[p] = longest / std::max(problem.width, problem.height);
            slender[p] = longest / std::max(shortest, 1e-12);
        }

        // Start orders: area, length (long and slender parts first), area times length.
        ranks_.assign(3, std::vector<double>(parts, 0));

        for (std::size_t p = 0; p < parts; ++p) {
            const double a = area_[p] / sheet_area_;
            ranks_[0][p] = a;
            ranks_[1][p] = length[p] * (1 + std::log1p(slender[p]));
            ranks_[2][p] = a * (1 + length[p]);
        }

        rank_ = &ranks_[0];
        // Parts of one shape: equal area and equal bounding box in the drawing orientation.
        twin_.assign(parts, -1);

        for (std::size_t p = 0; p < parts; ++p) {
            if (twin_[p] >= 0 || geometry_.variants_for(static_cast<int>(p)).empty())
                continue;

            twin_[p] = static_cast<int>(p);
            const constructive::Variant& a =
                geometry_.variants()[geometry_.variants_for(static_cast<int>(p)).front()];

            for (std::size_t q = p + 1; q < parts; ++q) {
                if (twin_[q] >= 0 || geometry_.variants_for(static_cast<int>(q)).empty())
                    continue;

                const constructive::Variant& b =
                    geometry_.variants()[geometry_.variants_for(static_cast<int>(q)).front()];
                const double tolerance = 1e-9 * std::max(problem.width, problem.height);

                if (std::abs(a.area - b.area) <= 1e-9 * std::max(a.area, b.area) &&
                    std::abs(
                        (a.bounds.max_x - a.bounds.min_x) - (b.bounds.max_x - b.bounds.min_x)
                    ) <= tolerance &&
                    std::abs(
                        (a.bounds.max_y - a.bounds.min_y) - (b.bounds.max_y - b.bounds.min_y)
                    ) <= tolerance)
                    twin_[q] = static_cast<int>(p);
            }
        }

        max_sheets_ = std::max(1, config.max_sheets);

        if (requested_ > 0)
            mean_part_ = total_area_ / requested_ / sheet_area_;
        else
            mean_part_ = 1;

        if (options_.patience > 0)
            patience_ = options_.patience;
        else
            patience_ = std::max(200, 8 * requested_);
    }

    const Counters& counters() const {
        return counters_;
    }

    bool started() const {
        return started_;
    }

    double best_objective() const {
        return top_objective_;
    }

    double best_area() const {
        return top_area_ / sheet_area_;
    }

    int best_count() const {
        return top_count_;
    }

    /// Copies that large_first() tried to place, 0: it did not run.
    int large_requested() const {
        return large_requested_;
    }

    int large_placed() const {
        return large_placed_;
    }

    /// Large parts first, before start(): greedy starts, then partition(). Ends when all large
    /// parts are placed, when `more` says so, or after `max_moves` moves.
    void large_first(const std::function<bool()>& more, long long max_moves) {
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
                    preferred_[static_cast<std::size_t>(sheet.items[i].part)] =
                        sheet.placed[i].variant;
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
    void start(const std::vector<Placement>& layout) {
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

    /// `moves` neighbourhood evaluations at the temperature that belongs to `progress` in [0,1],
    /// the consumed share of the whole budget.
    void run(int moves, double progress) {
        if (!started_)
            return;

        const double start_temperature = options_.temperature * mean_part_;
        const double temperature =
            start_temperature *
            std::pow(1 / std::max(1., options_.cooling), std::min(1., std::max(0., progress)));
        std::uniform_real_distribution<double> unit(0, 1);

        for (int m = 0; m < moves && !stop_(); ++m) {
            Layout candidate = current_;

            if (!mutate(candidate))
                continue;

            if (stop_())
                break;

            finish(candidate);
            ++counters_.moves;
            const bool lost = gives_up(candidate);
            const double delta = candidate.energy - current_.energy;

            if (!lost && (delta <= 0 || unit(rng_) < std::exp(-delta / temperature))) {
                ++counters_.accepted;
                current_ = std::move(candidate);
                consider(current_);

                if (current_.energy < best_.energy - 1e-12) {
                    best_ = current_;
                    since_best_ = 0;
                    entries_listed_ = false;
                }
            }

            if (++since_best_ >= patience_) {
                current_ = best_;
                since_best_ = 0;
                release();

                if (options_.kick > 0) {
                    kick(current_);
                    consider(current_);
                } else if (options_.force > 0 && !current_.pool.empty() && !stop_()) {
                    force(current_, options_.force);
                    consider(current_);
                }
            }
        }
    }

private:
    /// Hash of a sheet, long enough to stand for it.
    struct Key {
        std::uint64_t a = 0;
        std::uint64_t b = 0;

        bool operator==(const Key& o) const {
            return a == o.a && b == o.b;
        }
    };

    /// Hash of a key for the table.
    struct KeyHash {
        std::size_t operator()(const Key& k) const {
            return static_cast<std::size_t>(k.a ^ (k.b * 0x9e3779b97f4a7c15ULL));
        }
    };

    /// A part in the order in which a sheet is filled.
    struct Item {
        int part = 0;
        int variant = -1;
        int direction = -1;
        bool strict = false;
        bool narrow = false;
    };

    /// Variant, direction: -1 leaves the choice to the greedy rule / the sheet. For one decode
    /// only: strict, the wished orientation or no place at all; narrow, the greedy rule asks the
    /// usual orientations even while large_first() runs.
    struct Sheet {
        /// prefix[i]: hash of the first i+1 placements.
        std::vector<Placement> placed;
        std::vector<Item> items;
        std::vector<Key> prefix;
        double area = 0;
        Key hash;
        int direction = 0;
    };

    /// A whole layout, with the parts left out.
    struct Layout {
        std::vector<Sheet> sheets;
        std::vector<int> pool;
        double energy = 0;
        double objective = 0;
        double area = 0;
        bool complete = false;
        int count = 0;
    };

    /// A place found earlier.
    struct Entry {
        bool found = false;
        int variant = 0;
        double x = 0;
        double y = 0;
    };

    static std::uint64_t mix(std::uint64_t x) {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;

        return x ^ (x >> 31);
    }

    static std::uint64_t bits(double v) {
        std::uint64_t u;
        std::memcpy(&u, &v, sizeof u);

        return u;
    }

    static Key tagged(Key state, std::uint64_t tag) {
        return {state.a + mix(tag), state.b ^ mix(tag + 0x1234567)};
    }

    Sheet new_sheet(std::size_t index) const {
        Sheet s;
        s.direction = options_.directions[index % options_.directions.size()];

        return s;
    }

    /// Adds a part at a place to a sheet.
    void append(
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
        const std::uint64_t h =
            mix(mix(mix(static_cast<std::uint64_t>(variant)) ^ bits(x)) ^ bits(y));
        sheet.hash.a += h;
        sheet.hash.b += mix(h ^ 0x5851f42d4c957f2dULL);
        sheet.prefix.push_back(sheet.hash);
    }

    bool fits_bounds(int vi) const {
        const Bounds& b = geometry_.variants()[vi].bounds;
        return b.max_x - b.min_x <= problem_.width + 1e-9 &&
               b.max_y - b.min_y <= problem_.height + 1e-9;
    }

    const std::vector<int>& fitting(int part) {
        return fitting_[part];
    }

    /// Orientations the greedy rule chooses from: those a part has without Config::large_share. An
    /// extra orientation is always a wish (a turn move, a trial of turn_and_enter()): every new
    /// pair of orientations costs a no-fit polygon, and the usual ones are known from the
    /// constructions.
    const std::vector<int>& choices(int part) {
        if (rich_ && options_.rich_choice)
            return fitting_[part];

        return base_[part];
    }

    /// Greedy rule for one item on a set of placements, remembered per (set, part, direction,
    /// wish).
    Entry query(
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
    double reach(int variant, bool columns) const {
        const Bounds& b = geometry_.variants()[variant].bounds;

        if (columns)
            return b.max_x - b.min_x;

        return b.max_y - b.min_y;
    }

    /// The orientations to ask, in turn. The first `sampled` are asked in any case, the others only
    /// until one has a position.
    std::vector<int> orientations(const Item& item, bool columns, std::size_t& sampled) {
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
    std::array<double, 4> distances(int variant, Point p, int direction) const {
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
    bool nearest(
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
    bool certified(const Sheet& sheet, int part, std::size_t upto) const {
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
    std::size_t first_certified(const Sheet& sheet, int part, std::size_t upto) const {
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

    void certify(Key state, int part) {
        if (!options_.certificates)
            return;

        if (failures_.size() >= memo_capacity_)
            failures_.clear();

        failures_.insert(tagged(state, static_cast<std::uint64_t>(part)));
    }

    /// Places a part at the first free place in the order of the sheet.
    bool place(Sheet& sheet, const Item& item) {
        if (area_[item.part] > sheet_area_ - sheet.area + sheet_area_ * 1e-10)
            return false;

        // A certificate says that the free choice has no position. A wished extra orientation is
        // not part of the free choice of the main search, so it is asked.
        const bool wished_extra =
            extras_ && item.variant >= 0 &&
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
    void rebuild(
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
    std::size_t rank_position(const Sheet& sheet, int part) const {
        std::size_t position = 0;

        while (
            position < sheet.items.size() && (*rank_)[sheet.items[position].part] >= (*rank_)[part])
            ++position;

        return position;
    }

    /// Offer the pool to the sheets, highest rank first and fullest sheet first; open another sheet
    /// while the stock allows.
    void refill(Layout& layout) {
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
    bool onto_fullest(Layout& layout, int part) {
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
    void certify_failure(const Sheet& sheet, int part) {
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
    bool onto_new_sheet(Layout& layout, int part) {
        if (layout.sheets.size() >= static_cast<std::size_t>(max_sheets_))
            return false;

        Sheet sheet = new_sheet(first_direction_ + layout.sheets.size());

        if (!place(sheet, Item{part, -1, -1}))
            return false;

        layout.sheets.push_back(std::move(sheet));

        return true;
    }

    /// How far the parts reach over the sheet.
    double extent(const Sheet& sheet) const {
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
    void finish(Layout& layout) const {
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
                (config_.area_first
                        ? unplaced_area + 1e-3 * unplaced_count
                        : unplaced_count * (total_area_ / sheet_area_ + 1) + unplaced_area);
        }

        layout.energy = layout.objective - (k > 1 ? options_.square_weight * squares : 0);
    }

    static std::vector<Item> items_of(const Sheet& sheet) {
        return sheet.items;
    }

    /// Random placed part, weighted towards large ones (they decide what else fits).
    bool pick(const Layout& layout, std::size_t& s, std::size_t& i) {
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

    /// Entry place of a part in the sequence of a sheet: where it ranks, sometimes earlier. A sheet
    /// whose higher-ranked placements already exclude the part is entered before one of them.
    std::size_t entry_position(const Sheet& sheet, int part, Item* item = nullptr) {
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
                        std::abs(std::remainder(own.angle - placed.angle, 6.283185307179586)) <
                            1e-9) {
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

    /// An entering part: mostly left to the greedy rule, sometimes with a random orientation or
    /// corner.
    Item entering(int part) {
        Item item{part, -1, -1};
        std::uniform_real_distribution<double> unit(0, 1);
        const std::vector<int>& allowed = fitting(part);

        if (allowed.size() > 1 && unit(rng_) < options_.wish_turn)
            item.variant = allowed[rng_() % allowed.size()];

        if (options_.corners.size() > 1 && unit(rng_) < options_.wish_corner)
            item.direction = options_.corners[rng_() % options_.corners.size()];

        // A large part enters half of the time in the orientation that large_first() found for it.
        if (tiered_ && !rich_ && item.variant < 0 &&
            preferred_[static_cast<std::size_t>(part)] >= 0 && unit(rng_) < 0.5)
            item.variant = preferred_[static_cast<std::size_t>(part)];

        return item;
    }

    /// Index of one of the three highest-ranked placements of a sheet.
    std::size_t leading_item(const Sheet& sheet) {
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
    void release() {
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
    bool gives_up(const Layout& layout) {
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
    bool enter(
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
    void force(Layout& layout, int places) {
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
    std::vector<int> largest_waiting(const Layout& layout, std::size_t most) const {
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
    bool list_entries(const Layout& layout, int places) {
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
    bool turn_and_enter(Layout& layout, const std::function<bool()>& within, bool both = true) {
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

    /// Result of a trial.
    enum Trial {
        GAIN, // the layout was replaced
        NO_GAIN,
        STOPPED // an interrupted trial changes nothing
    };

    /// The parts of the sheet with the orientation they stand in as a wish: placed again behind a
    /// new neighbour, a part then asks for one no-fit polygon and not for one per orientation of
    /// the greedy rule (the rule still decides when the wish has no position).
    static std::vector<Item> standing(const Sheet& sheet) {
        std::vector<Item> items = sheet.items;

        for (std::size_t i = 0; i < items.size(); ++i)
            if (items[i].variant < 0)
                items[i].variant = sheet.placed[i].variant;

        return items;
    }

    /// Tries a part at every angle at the first places of a sheet.
    Trial enter_in_each_angle(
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
    Trial enter_beside_turned(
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
    Trial try_sequence(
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

    /// The layout, with what it leaves out offered to its sheets.
    Layout completed(const std::vector<Placement>& layout) {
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
    void greedy_start(bool has_given) {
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
                all.end(), static_cast<std::size_t>(std::max(0, quantities_[p])),
                static_cast<int>(p)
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

    int large_in(const Layout& layout) const {
        int n = 0;

        for (const Sheet& sheet : layout.sheets)
            for (const Placement& q : sheet.placed)
                n += large_[static_cast<std::size_t>(q.part)];

        return n;
    }

    /// The layout of the large parts, completed with the other parts in rank order. It becomes the
    /// start when it holds more large parts than the best start found without it. Otherwise the
    /// large parts were no obstacle, and nothing of the first phase is kept: no hold, no wish.
    bool start_with_large() {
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

    void no_holds() {
        limit_.assign(quantities_.size(), std::numeric_limits<int>::max());
        base_limit_ = limit_;
        waiting_.assign(quantities_.size(), 0);
        holding_ = false;
    }

    int waiting_copies(const Layout& layout, std::size_t part) const {
        return static_cast<int>(
            std::count(layout.pool.begin(), layout.pool.end(), static_cast<int>(part))
        );
    }

    /// A held part may not have more copies waiting in the pool than its limit. The first parts of
    /// the rank are held as they stand in the start.
    void hold_parts() {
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
    void hold_large_parts() {
        for (std::size_t q = 0; q < quantities_.size(); ++q)
            if (large_[q]) {
                limit_[q] = std::min(limit_[q], waiting_copies(current_, q));
                holding_ = true;
            }

        base_limit_ = limit_;
    }

    /// Greedy starts for a set of parts (one entry per copy): every start order in every decode
    /// direction.
    bool greedy_starts(const std::vector<int>& parts, Layout& best) {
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

    /// The systematic trials of turn_and_enter() on a layout of large parts, then up to `moves`
    /// moves of the main search, with the trials and forced entry at a stall. Ends when no part
    /// waits or `within` says so.
    void improve(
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
    bool leave_stall(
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

    /// Which large parts share a sheet (second step of large_first()).
    ///
    /// Moves find a better split only by chance, because it usually changes three sheets at once.
    /// But whether one set of parts fits on a sheet is a small question, and the answer can be
    /// kept.
    /// A plan is the best split into sets that fit and sets not yet given up; a set counts less the
    /// fuller it is and the more tests it has failed. The most doubtful set is tested, smaller sets
    /// inside it first, and the plan is made again. It ends when the plan has only sets that fit,
    /// when no plan can beat the layout, or when the time is up. A set has three tests: all angles
    /// in turn, then with moves, then with eight times as many. After that it is given up, with
    /// every set that contains it.
    ///
    /// False when the job is not of this kind: one sheet, more than 14 large parts, or more than
    /// 6000 sets.
    bool partition(
        const std::vector<int>& parts, Layout& best, const std::function<bool()>& within
    ) {
        if (parts.size() > SetPlan::MOST_ITEMS || max_sheets_ < 2)
            return false;

        std::vector<int> items(parts); // largest first
        std::stable_sort(items.begin(), items.end(), [&](int a, int b) {
            return area_[a] > area_[b];
        });
        std::vector<double> areas;

        for (double a : area_)
            areas.push_back(a / sheet_area_);

        SetPlan plan(
            items,
            areas,
            config_.area_first,
            static_cast<std::size_t>(max_sheets_)
        );

        if (plan.too_many())
            return false;

        SolvedSets solved;
        double in_hand = learn_from(best, plan, solved);
        std::vector<std::uint32_t> groups;
        int plans = 0;

        while (within()) {
            const double gain = plan.best_split(true, groups);
            ++plans;

            if (!(gain > in_hand + 1e-9))
                break; // nothing known or open beats the layout in hand

            const std::uint32_t doubtful = plan.doubtful(groups);

            if (!doubtful) {
                best = layout_of(groups, plan, solved);
                in_hand = gain;
                break;
            }

            test_set(
                plan.next_test(doubtful),
                plan,
                solved,
                within
            );
        }

        if (plan.best_split(false, groups) > in_hand + 1e-9)
            best = layout_of(groups, plan, solved);

        if (options_.trace)
            std::cerr << "[nc-ls] partition: items=" << parts.size() << " sets=" << plan.count()
                      << " plans=" << plans << "\n";

        return true;
    }

    using SolvedSets = std::unordered_map<std::uint32_t, Sheet>;

    /// What the layout in hand shows. Returns its gain.
    double learn_from(const Layout& layout, SetPlan& plan, SolvedSets& solved) const {
        std::vector<std::size_t> used(quantities_.size(), 0);
        double gain = 0;

        for (const Sheet& sheet : layout.sheets) {
            std::vector<int> parts;

            for (const Placement& q : sheet.placed)
                parts.push_back(q.part);

            const std::uint32_t set = plan.take(parts, used);

            if (!set)
                continue;

            gain += plan.gain(set);
            plan.fits(plan.canonical(set));
            solved[plan.canonical(set)] = sheet;
        }

        return gain;
    }

    /// The layout for a choice of groups.
    Layout layout_of(
        const std::vector<std::uint32_t>& groups, const SetPlan& plan, const SolvedSets& solved
    ) {
        Layout made;
        std::uint32_t covered = 0;

        for (std::uint32_t g : groups) {
            made.sheets.push_back(solved.at(plan.canonical(g)));
            covered |= g;
        }

        made.pool = plan.parts(plan.all() & ~covered);
        finish(made);

        return made;
    }

    /// Tries to put the set on one sheet, with the effort that belongs to its failed tests so far.
    void test_set(
        std::uint32_t set,
        SetPlan& plan,
        SolvedSets& solved,
        const std::function<bool()>& within
    ) {
        const std::vector<int> group = plan.parts(set);
        const int failures = plan.failures(set);
        const int sheets = std::exchange(max_sheets_, 1);
        const Counters before = counters_;
        Layout trial;
        const bool have = greedy_starts(group, trial);

        if (have && !trial.pool.empty() && failures == 0)
            start_from_smaller(
                set,
                plan,
                solved,
                within,
                trial
            );

        // The first test of a set is the entering part in each of its orientations; a set that
        // failed gets the turned neighbours and moves as well.
        const long long size = static_cast<long long>(group.size());
        long long moves = 0;

        if (failures > 0)
            moves = 300LL * size * (1LL << (3 * (failures - 1)));

        if (have && !trial.pool.empty())
            improve(
                trial,
                static_cast<int>(size),
                moves,
                within
            );

        max_sheets_ = sheets;
        ++counters_.group_tests;
        const bool fits = have && trial.pool.empty() && trial.sheets.size() == 1;

        if (options_.trace)
            trace_test(
                group,
                plan.area(set),
                failures,
                fits,
                before
            );

        if (fits) {
            ++counters_.group_fits;
            plan.fits(set);
            solved[set] = trial.sheets.front();
        } else if (within()) { // an interrupted test proves nothing
            plan.failed(set);
        }
    }

    /// A set with one part less that is known to fit is a start too: its layout, with the missing
    /// part waiting. What was found for the smaller set (a turned part) is kept that way.
    void start_from_smaller(
        std::uint32_t set,
        const SetPlan& plan,
        const SolvedSets& solved,
        const std::function<bool()>& within,
        Layout& trial
    ) {
        plan.without_one(set, [&](std::uint32_t inner, int missing) {
            const auto known = solved.find(inner);

            if (!inner || known == solved.end())
                return true;

            Layout from;
            from.sheets.push_back(known->second);
            Sheet& sheet = from.sheets.front();

            for (std::size_t q = 0; q < sheet.items.size(); ++q)
                sheet.items[q].variant = sheet.placed[q].variant;

            from.pool.push_back(missing);
            finish(from);

            if (!within())
                return false;

            if (turn_and_enter(from, within, false) || from.energy < trial.energy)
                trial = std::move(from);

            return !trial.pool.empty();
        });
    }

    /// Prints the test of a group.
    void trace_test(
        const std::vector<int>& group,
        double fill,
        int failures,
        bool fits,
        const Counters& before
    ) const {
        std::string names;

        for (int part : group)
            names += (names.empty() ? "" : ",") + std::to_string(part);

        std::cerr << "[nc-ls] set {" << names << "} fill=" << std::fixed << std::setprecision(3)
                  << fill << " failed_before=" << failures << " fits=" << fits
                  << " moves=" << counters_.large_moves - before.large_moves
                  << " queries=" << counters_.queries - before.queries
                  << " positions=" << counters_.positions - before.positions << "\n";
    }

    /// One large random change, accepted as it comes: the way out of a layout that no small move
    /// improves.
    void kick(Layout& layout) {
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
    int draw_from_pool(Layout& layout) {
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

    std::size_t other_than(std::size_t s, std::size_t n) {
        const std::size_t t = rng_() % (n - 1);

        if (t >= s)
            return t + 1;

        return t;
    }

    static void erase_at(std::vector<Item>& sequence, std::size_t i) {
        sequence.erase(sequence.begin() + static_cast<std::ptrdiff_t>(i));
    }

    static void insert_at(std::vector<Item>& sequence, std::size_t i, const Item& item) {
        sequence.insert(sequence.begin() + static_cast<std::ptrdiff_t>(i), item);
    }

    void enter_near_front(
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
    void lead_other_sheet(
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
    bool exchange(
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
    bool mutate(Layout& layout) {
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
            {options_.corners.size() > 1 ? options_.weight_corner : 0,
                &LayoutSearch::change_corner}};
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

    /// A part enters a sheet; what no longer fits behind it leaves.
    void enter(Layout& layout, std::size_t s, int part) {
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

    /// Sheets with more free room are tried more often.
    bool insert_from_pool(Layout& layout) {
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
    bool change_sheet(Layout& layout) {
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
    bool exchange_two(Layout& layout) {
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
    bool reorder(Layout& layout) {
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
    bool swap_two(Layout& layout) {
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
    int draw_other(const std::vector<int>& from, int current) {
        int wish = current;

        for (int attempt = 0; attempt < 8 && wish == current; ++attempt)
            wish = from[rng_() % from.size()];

        return wish;
    }

    /// A sheet is decoded in another direction.
    bool change_direction(Layout& layout) {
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
    std::vector<int> orientations_of(int part) {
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
    bool turn_one(Layout& layout) {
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
    bool change_corner(Layout& layout) {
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
    void consider(const Layout& layout) {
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
    bool offer(const Layout& layout) {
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

    const Problem& problem_;
    const Config& config_;
    Geometry& geometry_;
    const std::vector<int>& quantities_;
    Stop stop_;
    Publish publish_;
    std::mt19937_64 rng_;
    std::uint64_t seed_;
    Options options_;
    double sheet_area_;
    double total_area_ = 0;
    double mean_part_ = 1;
    int requested_ = 0;
    int max_sheets_ = 1;
    int since_best_ = 0;
    int patience_ = 200;
    std::size_t first_direction_ = 0;
    std::size_t entry_next_ = 0;

    /// A place at which a waiting part can be forced in.
    struct Forced {
        int part;
        std::size_t sheet;
        std::size_t at;
        double energy;
    };

    std::vector<Forced> entries_; // forced entries into best_, cheapest first
    bool entries_listed_ = false;
    bool started_ = false;
    bool offered_ = false;
    bool in_refill_ = false;
    bool holding_ = false;
    std::vector<int> limit_; // pool copies a held part may have; per part
    std::vector<int> base_limit_;
    std::vector<int> waiting_;
    double top_objective_ = 0;
    double top_area_ = 0;
    int top_count_ = 0;
    std::vector<double> area_;
    std::vector<int> twin_; // smallest part index of the same shape
    std::vector<std::vector<double>> ranks_;
    const std::vector<double>* rank_ = nullptr;

    /// Orientations that fit the sheet: all, and those that are not extra.
    std::unordered_map<int, std::vector<int>> fitting_;
    std::unordered_map<int, std::vector<int>> base_;
    std::vector<char> large_; // per part: it has extra orientations and is placed by large_first()
    bool extras_ = false;     // some part has extra orientations
    std::vector<int> preferred_; // per part: the orientation large_first() placed it in, -1 none
    bool tiered_ = false;
    bool rich_ = false;
    bool puzzle_ready_ = false;
    int bench_ = 0;
    int large_requested_ = 0;
    int large_placed_ = 0;
    Layout puzzle_; // the layout of the large parts alone
    std::unordered_map<Key, Entry, KeyHash> memo_;
    std::unordered_set<Key, KeyHash> failures_;
    std::size_t memo_capacity_ = 1000000;
    Layout current_;
    Layout best_;
    Counters counters_;
};
}
