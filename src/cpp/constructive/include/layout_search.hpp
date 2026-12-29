#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "constructive.hpp"
#include "set_plan.hpp"
#include "variant_sampling.hpp"

namespace constructive::detail {
/// Improves whole layouts by small moves.
///
/// A layout is a sequence of parts per sheet and a pool of parts without a place. A move changes
/// one or two sequences; the sheet keeps what comes before the change and places the rest again,
/// each part at the first position in the packing direction. What no longer fits goes to the pool,
/// which is offered to every sheet.
///
/// Smaller is better: the parts left out, then the sheets and how full the emptiest one is.
///
/// After Burke, Hellier, Kendall and Whitwell (Operations Research 54, 2006, and 58, 2010); the sum
/// of squared fills is from Falkenauer (1996).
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
    void large_first(const std::function<bool()>& more, long long max_moves);
    /// Start from a valid layout (placements in insertion order). Greedy constructions from the
    /// empty layout are built too, and the best of all becomes the start.
    void start(const std::vector<Placement>& layout);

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

    /// Result of a trial.
    enum Trial {
        GAIN, // the layout was replaced
        NO_GAIN,
        STOPPED // an interrupted trial changes nothing
    };

    using SolvedSets = std::unordered_map<std::uint32_t, Sheet>;

    // layout_search/start.hpp: the first layouts: greedy ones, the given one, the large parts alone
    Layout completed(const std::vector<Placement>& layout);
    void greedy_start(bool has_given);
    int large_in(const Layout& layout) const;
    bool start_with_large();
    void no_holds();
    int waiting_copies(const Layout& layout, std::size_t part) const;
    void hold_parts();
    void hold_large_parts();
    bool greedy_starts(const std::vector<int>& parts, Layout& best);

    // layout_search/sheet_memory.hpp: a sheet as a sequence: places asked for once are remembered, and what is known not to fit
    static std::uint64_t mix(std::uint64_t x);
    static std::uint64_t bits(double v);
    static Key tagged(Key state, std::uint64_t tag);
    Sheet new_sheet(std::size_t index) const;
    void append(
        Sheet& sheet,
        const Item& item,
        int variant,
        double x,
        double y
    ) const;
    bool fits_bounds(int vi) const;
    const std::vector<int>& fitting(int part);
    const std::vector<int>& choices(int part);
    Entry query(
        const std::vector<Placement>& placed,
        Key state,
        const Item& item,
        int sheet_direction
    );
    double reach(int variant, bool columns) const;
    std::vector<int> orientations(const Item& item, bool columns, std::size_t& sampled);
    std::array<double, 4> distances(int variant, Point p, int direction) const;
    bool nearest(
        const std::vector<Placement>& placed,
        const Item& item,
        int direction,
        Entry& entry
    );
    bool certified(const Sheet& sheet, int part, std::size_t upto) const;
    std::size_t first_certified(const Sheet& sheet, int part, std::size_t upto) const;
    void certify(Key state, int part);
    bool place(Sheet& sheet, const Item& item);
    void rebuild(
        Layout& layout,
        std::size_t s,
        const std::vector<Item>& sequence,
        std::size_t keep
    );
    std::size_t rank_position(const Sheet& sheet, int part) const;
    double extent(const Sheet& sheet) const;
    void finish(Layout& layout) const;
    static std::vector<Item> items_of(const Sheet& sheet);
    std::size_t entry_position(const Sheet& sheet, int part, Item* item = nullptr);

    // layout_search/fill_sheets.hpp: waiting parts go onto the sheets, by themselves or by force
    void refill(Layout& layout);
    bool onto_fullest(Layout& layout, int part);
    void certify_failure(const Sheet& sheet, int part);
    bool onto_new_sheet(Layout& layout, int part);
    bool pick(const Layout& layout, std::size_t& s, std::size_t& i);
    Item entering(int part);
    std::size_t leading_item(const Sheet& sheet);
    void release();
    bool gives_up(const Layout& layout);
    bool enter(
        Layout& layout,
        int part,
        std::size_t s,
        std::size_t at
    );
    void force(Layout& layout, int places);
    std::vector<int> largest_waiting(const Layout& layout, std::size_t most) const;
    bool list_entries(const Layout& layout, int places);
    bool turn_and_enter(Layout& layout, const std::function<bool()>& within, bool both = true);
    static std::vector<Item> standing(const Sheet& sheet);
    Trial enter_in_each_angle(
        Layout& layout,
        int part,
        std::size_t s,
        const std::function<bool()>& within
    );
    Trial enter_beside_turned(
        Layout& layout,
        int part,
        std::size_t s,
        const std::function<bool()>& within
    );
    Trial try_sequence(
        Layout& layout,
        int part,
        std::size_t s,
        const std::vector<Item>& sequence,
        std::size_t keep
    );
    void enter(Layout& layout, std::size_t s, int part);

    // layout_search/part_sets.hpp: which parts share a sheet: sets are chosen, tested and learned from
    bool partition(
        const std::vector<int>& parts, Layout& best, const std::function<bool()>& within
    );
    double learn_from(const Layout& layout, SetPlan& plan, SolvedSets& solved) const;
    Layout layout_of(
        const std::vector<std::uint32_t>& groups, const SetPlan& plan, const SolvedSets& solved
    );
    void test_set(
        std::uint32_t set,
        SetPlan& plan,
        SolvedSets& solved,
        const std::function<bool()>& within
    );
    void start_from_smaller(
        std::uint32_t set,
        const SetPlan& plan,
        const SolvedSets& solved,
        const std::function<bool()>& within,
        Layout& trial
    );
    void trace_test(
        const std::vector<int>& group,
        double fill,
        int failures,
        bool fits,
        const Counters& before
    ) const;

    // layout_search/moves.hpp: the small moves of the search, and what is done when none helps
    void improve(
        Layout& best,
        int items,
        long long moves,
        const std::function<bool()>& within
    );
    bool leave_stall(
        Layout& best,
        Layout& current,
        bool& tried,
        const std::function<bool()>& go
    );
    void kick(Layout& layout);
    int draw_from_pool(Layout& layout);
    std::size_t other_than(std::size_t s, std::size_t n);
    static void erase_at(std::vector<Item>& sequence, std::size_t i);
    static void insert_at(std::vector<Item>& sequence, std::size_t i, const Item& item);
    void enter_near_front(
        Layout& layout,
        std::size_t s,
        std::vector<Item> sequence,
        int part
    );
    void lead_other_sheet(
        Layout& layout,
        std::size_t s,
        std::size_t i,
        std::size_t t
    );
    bool exchange(
        Layout& layout,
        std::size_t s,
        std::vector<Item> a,
        std::size_t i,
        std::size_t t,
        std::vector<Item> b,
        std::size_t j
    );
    bool mutate(Layout& layout);
    bool insert_from_pool(Layout& layout);
    bool change_sheet(Layout& layout);
    bool exchange_two(Layout& layout);
    bool reorder(Layout& layout);
    bool swap_two(Layout& layout);
    int draw_other(const std::vector<int>& from, int current);
    bool change_direction(Layout& layout);
    std::vector<int> orientations_of(int part);
    bool turn_one(Layout& layout);
    bool change_corner(Layout& layout);
    void consider(const Layout& layout);
    bool offer(const Layout& layout);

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

#include "layout_search/start.hpp"
#include "layout_search/sheet_memory.hpp"
#include "layout_search/fill_sheets.hpp"
#include "layout_search/part_sets.hpp"
#include "layout_search/moves.hpp"
