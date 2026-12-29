// fit_mode 3: GROUP-AND-FILL multi-sheet driver (C++ port of tools/bench3dm/groupfill_nfp.py).
//
// When a few large parts hold most of the material, which of them share a sheet decides the number
// of sheets. Here that is chosen first, then every sheet is filled.
//   a. Plates: parts of at least 0.05 of a sheet, at most 24. Long parts: at least 0.33 of the
//   longest side of a sheet.
//      Small parts: the rest.
//   b. For every kind of sheet, which plates fit together on one: singles, pairs, triples, four. A
//   group is tested only
//      when its smaller groups fit. The number of tests is limited, not the time, so the result can
//      be repeated.
//   c. The plates are divided into groups that fit, on the fewest sheets whose area holds all parts
//   and 0.06 more
//      (branch and bound). The splits that leave the widest free band are kept. If none holds all
//      plates, the largest ones.
//   d. Per sheet, tightest first: its plates, long parts and small parts up to 0.90 of the area in
//   one search, then more
//      small parts, at last what is left over, also into holes of parts.
//   e. The rest goes to further sheets (fit 0). The emptiest sheet is packed once more into the
//   smallest rectangle. f. The best splits run at once on n_threads threads, then fit 2 (fit 0 for
//   sheets of several sizes) as a rival. Best:
//      fewest parts left out, fewest sheets, least sheet area, least material on the emptiest
//      sheet.
// A stop at any moment gives the best checked layout so far. The numbers above are the NP_FM3_
// switches.
#pragma once
#include "bin_driver.hpp"
#include <functional>
#include <iomanip>
#include <iostream>
#include <thread>
#include <atomic>
#include <mutex>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <cstring>
#include <cstdlib>

namespace nest_physics {

/// A number from the environment, d when it is not set.
inline double gf_env_d(const char* n, double d) {
    if (const char* e = std::getenv(n)) {
        char* end = nullptr;
        double v = std::strtod(e, &end);

        if (end != e)
            return v;
    }

    return d;
}

/// A whole number from the environment, d when it is not set.
inline int gf_env_i(const char* n, int d) {
    if (const char* e = std::getenv(n)) {
        char* end = nullptr;
        long v = std::strtol(e, &end, 10);

        if (end != e)
            return (int)v;
    }

    return d;
}

inline bool gf_verbose() {
    return gf_env_i("NP_FM3_VERBOSE", 0) != 0;
}

/// A sheet in stock.
struct GfSlot {
    f32 W = 0.0f;
    f32 H = 0.0f;
    std::vector<Polygon> holes;
    int type = 0;
    double usable = 0.0;
};

/// A placed part.
struct GfPlaced {
    usize gid = 0;
    RigidTransform dt;
    std::vector<Point> verts;
};

struct GfSheet {
    int slot = -1;
    std::vector<GfPlaced> parts;
};

/// Sheets with their parts, and the parts left out.
struct GfLayout {
    std::vector<GfSheet> sheets;
    std::vector<usize> unplaced;
    std::string tag;
    bool valid = false;
};

/// Parts that fit on one sheet together.
struct GfGroup {
    uint32_t mask = 0;
    int type = 0;
    double area = 0.0;
    f32 w = 0.0f;
};

/// A choice of groups that covers the large parts.
struct GfPartition {
    std::vector<GfGroup> groups;
    std::vector<int> extra_types;
    double score = 0.0;
    int nb = 0;
};

/// What all steps of the group fill share: parts, sheets, time.
struct GfEnv {
    const std::vector<std::pair<Part, usize>>* parts = nullptr;
    const CollisionConfig* engine = nullptr;
    std::vector<GfSlot> slots;
    int n_types = 0;
    std::vector<int> type_rep;   // representative slot per type
    std::vector<int> type_count; // slots per type
    /// [type][gid]: fits the sheet bbox at some allowed orientation.
    std::vector<std::vector<char>> fits;
    std::vector<double> area; // per gid
    /// Centered part holes per gid (may be null).
    const std::vector<std::vector<Polygon>>* part_holes = nullptr;
    bool iter = true;
    double B = 4000.0;     // per-pack budget unit (rounds, or seconds in time mode)
    double deadline = 0.0; // time mode: absolute wall deadline (0 = none)
    f32 long_thr = 0.0f;
    std::vector<usize> plates; // gids, area descending
    std::vector<char> is_plate;
    std::vector<char> is_long;
    double total_area = 0.0;
    int prio_retries = 2;
    double target = 0.90;
    int knap_max = 24;

    /// contact-skin shrink of a placed outline (the C ABI's shrink_verified), so the pack re-check
    /// below speaks the final verification's "touching is not overlapping"; empty => strict
    /// brute_overlap.
    std::function<std::optional<Polygon>(const Polygon&)> shrink;

    const Part& part(usize g) const {
        return (*parts)[g].first;
    }

    bool out_of_time() const {
        if (g_cancel.load(std::memory_order_relaxed))
            return true;

        return deadline > 0.0 && now_seconds() > deadline;
    }

    /// Remaining budget for one pack: in time mode never past the deadline.
    double pack_budget(double frac) const {
        double b = B * frac;

        if (!iter && deadline > 0.0)
            b = std::max(0.05, std::min(b, deadline - now_seconds()));

        return b;
    }
};

inline double gf_area_of(const GfEnv& env, const GfSheet& s) {
    double a = 0.0;

    for (const GfPlaced& p : s.parts)
        a += env.area[p.gid];

    return a;
}

/// The outlines of placed parts; unusable ones are left out.
inline std::vector<Polygon> gf_polys(const std::vector<GfPlaced>& ps) {
    std::vector<Polygon> out;
    out.reserve(ps.size());

    for (const GfPlaced& p : ps) {
        try {
            out.push_back(Polygon::create(p.verts));
        } catch (...) {
        }
    }

    return out;
}

/// A shape for the exact test and, where the parts were enlarged, its drawn size.
struct GfTested {
    Polygon shape;
    std::optional<Polygon> drawn;

    GfTested(const GfEnv& env, Polygon polygon) : shape(std::move(polygon)) {
        if (env.shrink)
            drawn = env.shrink(shape);
    }

    bool overlaps(const GfTested& other) const {
        if (!bbox_overlap(shape.bbox, other.shape.bbox))
            return false;

        if (drawn && other.drawn)
            return brute_overlap(*drawn, *other.drawn);

        return brute_overlap(shape, other.shape);
    }

    /// True when the part lies on the sheet and clear of its holes.
    bool lies_on(const GfSlot& stock) const {
        const f32 tol = bounds_tol(stock.W, stock.H, shape.diameter);

        if (!(shape.bbox.x_min >= -tol && shape.bbox.y_min >= -tol &&
                shape.bbox.x_max <= stock.W + tol && shape.bbox.y_max <= stock.H + tol))
            return false;

        for (const Polygon& h : stock.holes)
            if (bbox_overlap(shape.bbox, h.bbox) && brute_overlap(shape, h))
                return false;

        return true;
    }
};

/// The exact test of a finished sheet: every part inside, clear of keep-outs and of the parts
/// before it. One that fails goes back to the waiting parts. That practically never happens.
inline std::vector<GfPlaced> gf_clean(
    const GfEnv& env,
    const GfSlot& stock,
    std::vector<GfPlaced> in,
    const std::vector<Polygon>& frozen
) {
    std::vector<GfPlaced> keep;
    std::vector<GfTested> there; // the frozen parts, then the kept ones

    for (const Polygon& f : frozen)
        there.emplace_back(env, f);

    for (GfPlaced& p : in) {
        Polygon poly;

        try {
            poly = Polygon::create(p.verts);
        } catch (...) {
            continue;
        }

        GfTested part(env, std::move(poly));

        if (!part.lies_on(stock) || std::any_of(there.begin(), there.end(), [&](const GfTested& t) {
                return part.overlaps(t);
            }))
            continue;

        there.push_back(std::move(part));
        keep.push_back(std::move(p));
    }

    return keep;
}

/// One-sheet pack of `ids` (gids) on `slot`: fit_mode 1 machinery. prio = E1 path (mandatory first,
/// then placed AREA, drop policy + insertion); else the plain fit-1 run (count objective). `frozen`
/// = placed parts that stay put (sheet keep-outs). Returns the kept placements (gids, sheet-local),
/// exactly re-checked.
inline std::vector<GfPlaced> gf_pack(
    const GfEnv& env,
    int slot,
    const std::vector<usize>& ids_in,
    const std::vector<char>* mand,
    const std::vector<Polygon>& frozen,
    double budget,
    uint64_t seed,
    bool prio
) {
    const GfSlot& stock = env.slots[(usize)slot];
    std::vector<usize> ids;

    for (usize g : ids_in)
        if (env.fits[(usize)stock.type][g])
            ids.push_back(g);

    if (ids.empty() || env.out_of_time())
        return {};

    std::vector<std::pair<Part, usize>> sub = subset_items(*env.parts, ids);

    for (usize i = 0; i < sub.size(); ++i)
        sub[i].first.priority = (mand && (*mand)[ids[i]]) ? 1 : 0;

    std::vector<std::vector<Polygon>> holes;

    if (!stock.holes.empty() || !frozen.empty()) {
        holes.resize(1);
        holes[0] = stock.holes;
        holes[0].insert(holes[0].end(), frozen.begin(), frozen.end());
    }

    Sheets r;

    try { // on a thread of the portfolio: an exception would end the whole program
        if (prio)
            r = prio_fill_one(
                sub,
                *env.engine,
                stock.W,
                stock.H,
                budget,
                holes,
                seed,
                false,
                nullptr
            );
        else
            r = greedy_fill(
                sub,
                *env.engine,
                stock.W,
                stock.H,
                budget,
                1,
                holes,
                seed,
                false,
                nullptr
            );
    } catch (const std::exception&) {
        // no pack, as when nothing fits
        return {};
    }

    std::vector<GfPlaced> out;

    for (SheetPlacement& pl : r.placements)
        if (pl.sheet == 0 && pl.color_id < ids.size())
            out.push_back({ids[pl.color_id], pl.d_transf, pl.verts});

    return gf_clean(
        env,
        stock,
        std::move(out),
        frozen
    );
}

/// How far the parts reach along x.
inline f32 gf_reach(const LayoutSnapshot& layout) {
    f32 m = 0.0f;
    layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        m = max_f(m, pi.shape->bbox.x_max);
    });

    return m;
}

/// `rounds` exploration rounds from the first layout of a strip.
inline StripSolution gf_explore(
    const StripInstance& instance,
    StripProblem start,
    uint64_t seed,
    usize rounds
) {
    ExplorationConfig ec = default_solver_config().expl_cfg;
    ec.max_conseq_failed_attempts = std::nullopt;
    ec.separator_config.n_workers = resolve_n_workers();
    IterationTerminator it;
    it.new_timeout((double)rounds);
    Relaxer relaxer(
        instance,
        std::move(start),
        Rng(seed),
        ec.separator_config
    );
    DummySolListener silent;

    return exploration_phase(
        instance,
        relaxer,
        silent,
        it,
        ec
    )
        .back();
}

/// Single-sheet feasibility test of a plate group on a sheet TYPE (keep-outs respected): LBF into
/// the sheet, then (if wider than W) `rounds` exploration rounds. Feasible iff every part lies left
/// of W.
inline GroupTest gf_test(
    const GfEnv& env,
    int type,
    const std::vector<usize>& gids,
    usize rounds,
    uint64_t seed
) {
    GroupTest t;
    const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)type]];

    for (usize g : gids)
        if (!env.fits[(usize)type][g])
            return t;

    std::vector<std::pair<Part, usize>> gp = subset_items(*env.parts, gids);
    Strip s(
        stock.H,
        *env.engine,
        part_modify(),
        stock.W
    );

    if (!stock.holes.empty())
        s.set_holes(stock.holes);

    StripInstance gi(gp, s);
    Rng rng(seed);
    InitialPlacer gip(gi, Rng(rng.next_u64()), INITIAL_SAMPLE_CONFIG);
    gip.construct();
    StripSolution sol = gip.prob.save();
    f32 w = gf_reach(sol.layout_snapshot);

    if (w > stock.W && rounds > 0 && w <= 1.25f * stock.W &&
        !g_cancel.load(std::memory_order_relaxed)) {
        sol = gf_explore(
            gi,
            std::move(gip.prob),
            rng.next_u64(),
            rounds
        );
        w = gf_reach(sol.layout_snapshot);
    }

    t.w = w;
    t.feasible = (w <= stock.W) && sol.layout_snapshot.placed_parts.size() == gids.size();

    return t;
}

/// Fixed-size thread pool for one batch of independent jobs. Every job runs on a pool thread with
/// ONE best-of-N worker (g_n_workers_tl) and the priority driver's lines muted, so the process
/// never exceeds n_threads.
inline void gf_parallel(
    int n_threads,
    usize n_jobs,
    const std::function<void(usize)>& job,
    unsigned workers = 1
) {
    if (n_jobs == 0)
        return;

    std::atomic<usize> next{0};
    ThreadErrors errors;
    auto run = [&]() {
        g_n_workers_tl = workers;
        g_quiet_tl = true;
        g_prio_alone_cap_tl = std::max(0, gf_env_i("NP_FM3_ALONE_CAP", 4));
        errors.guard([&] {
            for (;;) {
                usize i = next.fetch_add(1);
                if (i >= n_jobs || errors.any.load(std::memory_order_relaxed))
                    break;
                job(i);
            }
        });
        g_n_workers_tl = 0;
        g_quiet_tl = false;
        g_prio_alone_cap_tl = -1;
        g_prio_retries_tl = -1;
    };
    int nt = std::max(1, std::min<int>(n_threads, (int)n_jobs));
    std::vector<std::thread> th;

    for (int t = 0; t < nt; ++t)
        th.emplace_back(run);

    for (std::thread& t : th)
        t.join();

    errors.rethrow(); // on the calling thread, where the C interface catches it
}

/// Seed for a group, the same in every run.
inline uint64_t gf_hash(uint64_t seed, int type, const std::vector<usize>& ids) {
    uint64_t h = 1469598103934665603ull ^ (seed * 0x9E3779B97F4A7C15ull) ^
                 (uint64_t)(type + 1) * 0xBF58476D1CE4E5B9ull;

    for (usize v : ids) {
        h ^= (uint64_t)v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 1099511628211ull;
    }

    return h;
}

// ----------------------------------------------------------------------------------------------
// group tests
// A sheet type and the plates on it, one bit for each entry of GfEnv::plates.
typedef std::pair<int, uint32_t> GfGroupKey;

/// The groups tested so far.
struct GfTests {
    std::map<GfGroupKey, GroupTest> cache;
    int n_tests = 0;
    int n_upgrades = 0;
    int n_feasible = 0;
    bool capped = false;
};

/// One call of gf_group_tests: which plates fit on a sheet together. Single plates first, then
/// groups of which every smaller group fits.
class GfGroupTesting {
    const GfEnv& env;
    const int n_threads;
    const uint64_t seed;
    const usize n_plates;
    const int most_tests = std::max(1, gf_env_i("NP_FM3_MAX_TESTS", 3000));
    const int most_upgrades = std::max(0, gf_env_i("NP_FM3_MAX_UPGRADES", 400));
    const usize rounds = (usize)std::max(0, gf_env_i("NP_FM3_TEST_ROUNDS", 150));
    const int most_plates = std::max(1, std::min(4, gf_env_i("NP_FM3_GROUP_SIZE", 4)));
    GfTests result;

public:
    GfGroupTesting(const GfEnv& environment, int threads, uint64_t random_seed)
        : env(environment),
          n_threads(threads),
          seed(random_seed),
          n_plates(environment.plates.size()) {
    }

    /// Tests which large parts fit on one sheet together.
    GfTests run() {
        for (int type = 0; type < env.n_types; ++type) {
            std::vector<GfGroupKey> level = single_plates(type);
            test(level);

            for (int size = 2; size <= most_plates; ++size) {
                level = larger_groups(type, size);

                if (level.empty())
                    break;

                test(level);
            }
        }

        for (const std::pair<const GfGroupKey, GroupTest>& entry : result.cache)
            result.n_feasible += entry.second.feasible;

        return std::move(result);
    }

private:
    const GfSlot& sheet(int type) const {
        return env.slots[(usize)env.type_rep[(usize)type]];
    }

    double most_area(int type) const {
        return 0.98 * sheet(type).usable;
    }

    double area(uint32_t mask) const {
        double sum = 0;

        for (usize j = 0; j < n_plates; ++j)
            if (mask >> j & 1u)
                sum += env.area[env.plates[j]];

        return sum;
    }

    bool fits(int type, uint32_t mask) const {
        const std::map<GfGroupKey, GroupTest>::const_iterator entry =
            result.cache.find({type, mask});

        return entry != result.cache.end() && entry->second.feasible;
    }

    std::vector<GfGroupKey> single_plates(int type) const {
        std::vector<GfGroupKey> keys;

        for (usize j = 0; j < n_plates; ++j)
            if (env.fits[(usize)type][env.plates[j]] && env.area[env.plates[j]] <= most_area(type))
                keys.push_back({type, 1u << j});

        return keys;
    }

    /// Groups of the given size of which every smaller group fits.
    std::vector<GfGroupKey> larger_groups(int type, int size) const {
        std::vector<GfGroupKey> keys;
        add_groups(
            type,
            size,
            0,
            0u,
            keys
        );

        return keys;
    }

    /// Every way to add `missing` plates, from number `from` on, to those in `mask`.
    void add_groups(
        int type,
        int missing,
        usize from,
        uint32_t mask,
        std::vector<GfGroupKey>& keys
    ) const {
        if (missing == 0) {
            if (area(mask) <= most_area(type) && all_smaller_fit(type, mask))
                keys.push_back({type, mask});

            return;
        }

        for (usize j = from; j < n_plates; ++j)
            add_groups(
                type,
                missing - 1,
                j + 1,
                mask | 1u << j,
                keys
            );
    }

    bool all_smaller_fit(int type, uint32_t mask) const {
        for (usize j = 0; j < n_plates; ++j)
            if ((mask >> j & 1u) && !fits(type, mask & ~(1u << j)))
                return false;

        return true;
    }

    /// Without a search first; then with `rounds` those that were only a little too wide.
    void test(std::vector<GfGroupKey> level) {
        limit(level, most_tests, result.n_tests);
        const std::vector<GroupTest> quick = pack(level, 0);

        for (usize i = 0; i < level.size(); ++i)
            result.cache[level[i]] = quick[i];

        if (rounds == 0)
            return;

        std::vector<GfGroupKey> close;

        for (usize i = 0; i < level.size(); ++i)
            if (!quick[i].feasible && quick[i].w > 0.0f &&
                quick[i].w <= 1.25f * sheet(level[i].first).W)
                close.push_back(level[i]);

        limit(close, most_upgrades, result.n_upgrades);
        const std::vector<GroupTest> searched = pack(close, rounds);

        for (usize i = 0; i < close.size(); ++i)
            if (searched[i].feasible)
                result.cache[close[i]] = searched[i];
    }

    /// The largest area first; what is over the limit is left out.
    void limit(std::vector<GfGroupKey>& keys, int most, int& done) {
        std::stable_sort(keys.begin(), keys.end(), [&](const GfGroupKey& a, const GfGroupKey& b) {
            const double area_a = area(a.second);
            const double area_b = area(b.second);

            if (area_a != area_b)
                return area_a > area_b;

            return a < b;
        });

        if ((int)keys.size() > most - done) {
            keys.resize((usize)std::max(0, most - done));
            result.capped = true;
        }

        done += (int)keys.size();
    }

    /// Packs the groups, several at a time.
    std::vector<GroupTest> pack(const std::vector<GfGroupKey>& keys, usize search_rounds) const {
        std::vector<GroupTest> packed(keys.size());
        gf_parallel(n_threads, keys.size(), [&](usize i) {
            if (env.out_of_time())
                return;

            std::vector<usize> ids;

            for (usize j = 0; j < n_plates; ++j)
                if (keys[i].second >> j & 1u)
                    ids.push_back(env.plates[j]);

            // A plate that fits the sheet by its size but nowhere between the keep-outs makes the
            // first placement give up: such a group does not fit, the solve goes on.
            try {
                packed[i] = gf_test(
                    env,
                    keys[i].first,
                    ids,
                    search_rounds,
                    gf_hash(seed, keys[i].first, ids)
                );
            } catch (const std::exception&) {
                packed[i] = GroupTest();
            }
        });

        return packed;
    }
};

inline GfTests gf_group_tests(const GfEnv& env, int n_threads, uint64_t seed) {
    return GfGroupTesting(env, n_threads, seed).run();
}

// ----------------------------------------------------------------------------------------------

/// Cover (B&B).
inline int gf_lowest_bit(uint32_t mask) {
    int bit = 0;

    while (!(mask >> bit & 1u))
        ++bit;

    return bit;
}

/// One call of gf_covers: ways to put the largest plates into groups that fit, one for each sheet.
class GfCovering {
    static constexpr long long MOST_NODES = 300000; // of one search

    const GfEnv& env;
    const usize most_covers;
    const double needed_area; // of all sheets together
    std::vector<int> types;   // of sheets, the largest first
    std::vector<GfGroup> groups;
    int largest_group = 1;                       // number of plates
    std::vector<std::vector<int>> starting_with; // per plate the groups with it as the first one

    /// A plate that fits no sheet alone is not in it: it would block every way.
    std::vector<usize> coverable;

    /// The search that runs.
    int most_sheets = 0;
    uint32_t wanted = 0; // the plates to cover
    long long nodes = 0;
    std::vector<int> chosen; // groups
    std::vector<int> used;   // sheets of every type
    std::vector<GfPartition> found;

public:
    GfCovering(
        const GfEnv& environment,
        const GfTests& tests,
        int most,
        double slack
    )
        : env(environment),
          most_covers((usize)std::max(0, most)),
          needed_area(environment.total_area * (1.0 + slack)),
          starting_with(environment.plates.size()) {
        for (int t = 0; t < env.n_types; ++t)
            types.push_back(t);

        std::stable_sort(types.begin(), types.end(), [&](int a, int b) {
            return sheet(a).usable > sheet(b).usable;
        });
        collect_groups(tests);
    }

    /// Chooses groups so that every large part is on one sheet.
    std::vector<GfPartition> run(int max_bins) {
        const int fewest = std::max(1, (int)std::ceil(needed_area / sheet(types[0]).usable - 1e-9));
        const int most = std::max(fewest, max_bins);
        std::vector<GfPartition> first;
        std::vector<GfPartition> complete;
        usize covered = 0;
        int k = fewest;

        // The fewest sheets, and on them as many plates as possible.
        for (; k <= most; ++k) {
            covered = coverable.size();

            while (covered > 0 && (first = search(k, covered)).empty())
                --covered;

            if (!first.empty())
                break;
        }

        // If plates are left, also ways for all of them with at most one sheet more.
        if (!first.empty() && covered < coverable.size()) {
            complete = search(k, coverable.size());

            if (complete.empty() && k < most)
                complete = search(k + 1, coverable.size());
        }

        return in_turn(first, complete);
    }

private:
    const GfSlot& sheet(int type) const {
        return env.slots[(usize)env.type_rep[(usize)type]];
    }

    /// Collects the groups that fit.
    void collect_groups(const GfTests& tests) {
        for (const std::pair<const GfGroupKey, GroupTest>& entry : tests.cache) {
            if (!entry.second.feasible)
                continue;

            GfGroup g;
            g.type = entry.first.first;
            g.mask = entry.first.second;
            g.w = entry.second.w;

            for (usize j = 0; j < env.plates.size(); ++j)
                if (g.mask >> j & 1u)
                    g.area += env.area[env.plates[j]];

            largest_group = std::max(largest_group, bin_popcount(g.mask));
            starting_with[(usize)gf_lowest_bit(g.mask)].push_back((int)groups.size());
            groups.push_back(g);
        }

        for (std::vector<int>& list : starting_with)
            std::stable_sort(list.begin(), list.end(), [&](int x, int y) {
                const GfGroup& a = groups[(usize)x];
                const GfGroup& b = groups[(usize)y];

                if (a.area != b.area)
                    return a.area > b.area;

                return a.w < b.w;
            });

        for (usize j = 0; j < env.plates.size(); ++j)
            if (std::any_of(groups.begin(), groups.end(), [&](const GfGroup& g) {
                    return g.mask == 1u << j;
                }))
                coverable.push_back(j);
    }

    /// The ways to put the first n coverable plates on at most k sheets that also hold the area of
    /// all other parts, those with the largest free bands first.
    std::vector<GfPartition> search(int k, usize n) {
        most_sheets = k;
        wanted = 0;

        for (usize i = 0; i < n; ++i)
            wanted |= 1u << coverable[i];

        nodes = 0;
        chosen.clear();
        used.assign((usize)env.n_types, 0);
        found.clear();
        cover(0u, 0.0);

        for (GfPartition& p : found)
            p.nb = (int)n;

        return found;
    }

    /// Extends the choice by every group that covers the next open part.
    void cover(uint32_t covered, double score) {
        if (++nodes > MOST_NODES)
            return;

        if (covered == wanted) {
            keep(score);
            return;
        }

        const uint32_t open = wanted & ~covered;
        const int groups_left = (bin_popcount(open) + largest_group - 1) / largest_group;

        if ((int)chosen.size() + groups_left > most_sheets)
            return;

        for (int number : starting_with[(usize)gf_lowest_bit(open)]) {
            const GfGroup& g = groups[(usize)number];

            if ((g.mask & ~open) || used[(usize)g.type] >= env.type_count[(usize)g.type])
                continue;

            used[(usize)g.type]++;
            chosen.push_back(number);
            cover(covered | g.mask, score + free_band(g));
            chosen.pop_back();
            used[(usize)g.type]--;
        }
    }

    double free_band(const GfGroup& g) const {
        return (double)std::max(0.0f, sheet(g.type).W - g.w) * (double)sheet(g.type).H;
    }

    /// Adds sheets for the small parts, the largest first, until the area is enough.
    void keep(double score) {
        GfPartition p;
        p.score = score;
        double area = 0.0;

        for (int number : chosen) {
            p.groups.push_back(groups[(usize)number]);
            area += sheet(groups[(usize)number].type).usable;
        }

        for (int t : types) {
            int n = used[(usize)t];

            while (area < needed_area && n < env.type_count[(usize)t] &&
                   (int)(chosen.size() + p.extra_types.size()) < most_sheets) {
                ++n;
                p.extra_types.push_back(t);
                p.score += (double)sheet(t).usable;
                area += sheet(t).usable;
            }
        }

        if (area < needed_area)
            return;

        found.push_back(std::move(p));
        std::stable_sort(
            found.begin(), found.end(), [](const GfPartition& a, const GfPartition& b) {
                return a.score > b.score;
            }
        );

        if (found.size() > most_covers)
            found.pop_back();
    }

    /// Merges two lists, one from each in turn.
    std::vector<GfPartition> in_turn(
        const std::vector<GfPartition>& a, const std::vector<GfPartition>& b
    ) const {
        std::vector<GfPartition> out;

        for (usize i = 0; i < std::max(a.size(), b.size()); ++i) {
            if (i < a.size())
                out.push_back(a[i]);

            if (i < b.size())
                out.push_back(b[i]);
        }

        if (out.size() > most_covers)
            out.resize(most_covers);

        return out;
    }
};

/// The best `pool_n` ways to spread the large plates over the sheets. slack: share of the area that
/// the sheets must have to spare.
inline std::vector<GfPartition> gf_covers(
    const GfEnv& env,
    const GfTests& tests,
    int max_bins,
    int pool_n,
    double slack
) {
    return GfCovering(
        env,
        tests,
        pool_n,
        slack
    )
        .run(max_bins);
}

// ---- parts in holes

/// The angles tried in a hole: all allowed ones, at most 36, or 36 even ones when any is allowed.
inline std::vector<f32> gf_hole_angles(const Part& part) {
    const usize most = 36;
    std::vector<f32> angles = part.allowed_rotation.discrete;

    if (part.allowed_rotation.kind == RotationKind::None)
        return {0.0f};

    if (part.allowed_rotation.kind == RotationKind::Continuous) {
        angles.clear();

        for (usize i = 0; i < most; ++i)
            angles.push_back(6.28318530718f * (f32)i / (f32)most);
    }

    angles.resize(std::min(angles.size(), most));

    return angles;
}

/// A hole of a placed part, with the parts already in it.
struct GfCavity {
    usize sheet;
    Polygon outline;
    std::vector<Polygon> occupied; // the parts in it

    /// True when the shape lies in the hole and touches nothing there.
    bool takes(const Polygon& shape) const {
        for (const Point& corner : shape.vertices)
            if (!collides(outline, corner))
                return false;

        for (usize a = 0; a < shape.n_vertices(); ++a)
            for (usize b = 0; b < outline.n_vertices(); ++b)
                if (collides(shape.edge(a), outline.edge(b)))
                    return false;

        for (const Polygon& other : occupied)
            if (bbox_overlap(other.bbox, shape.bbox) && brute_overlap(shape, other))
                return false;

        return true;
    }

    /// Tries 25 x 25 places at every angle. True when the part was put on its sheet.
    bool seat(const GfEnv& env, usize gid, std::vector<GfPlaced>& placed) {
        const int steps = 24;
        const Polygon& shape = *env.part(gid).collision_shape;

        if (shape.area >= outline.area)
            return false;

        for (f32 angle : gf_hole_angles(env.part(gid))) {
            const Polygon turned =
                shape.transform_clone(RigidTransform(angle, 0.0f, 0.0f).compose());
            const f32 room_x = outline.bbox.width() - turned.bbox.width();
            const f32 room_y = outline.bbox.height() - turned.bbox.height();

            if (room_x < 0.0f || room_y < 0.0f)
                continue;

            for (int place = 0; place < (steps + 1) * (steps + 1); ++place) {
                const int ix = place % (steps + 1);
                const int iy = place / (steps + 1);
                const f32 x =
                    outline.bbox.x_min - turned.bbox.x_min + room_x * (f32)ix / (f32)steps;
                const f32 y =
                    outline.bbox.y_min - turned.bbox.y_min + room_y * (f32)iy / (f32)steps;
                Polygon moved = turned.transform_clone(AffineTransform::from_translation(x, y));

                if (!takes(moved))
                    continue;

                placed.push_back({gid, RigidTransform(angle, x, y), moved.vertices});
                occupied.push_back(std::move(moved));

                return true;
            }
        }

        return false;
    }
};

/// The holes of all placed parts, the largest first.
inline std::vector<GfCavity> gf_cavities(const GfEnv& env, const std::vector<GfSheet>& sheets) {
    std::vector<GfCavity> cavities;

    for (usize s = 0; s < sheets.size(); ++s) {
        const std::vector<Polygon> shapes = gf_polys(sheets[s].parts);

        for (usize host = 0; host < shapes.size(); ++host) {
            const GfPlaced& p = sheets[s].parts[host];

            if (p.gid >= env.part_holes->size())
                continue;

            for (const Polygon& hole : (*env.part_holes)[p.gid]) {
                GfCavity cavity{s, hole.transform_clone(p.dt.compose()), {}};

                // The outline of the host is solid here, it covers its own hole.
                for (usize k = 0; k < shapes.size(); ++k)
                    if (k != host && bbox_overlap(shapes[k].bbox, cavity.outline.bbox) &&
                        brute_overlap(shapes[k], cavity.outline))
                        cavity.occupied.push_back(shapes[k]);

                cavities.push_back(std::move(cavity));
            }
        }
    }

    std::stable_sort(cavities.begin(), cavities.end(), [](const GfCavity& a, const GfCavity& b) {
        return a.outline.area > b.outline.area;
    });

    return cavities;
}

/// Puts waiting parts into holes of placed ones (part_holes_mode >= 1), the largest first. Returns
/// those that found no place.
inline std::vector<usize> gf_seat_in_holes(
    const GfEnv& env, std::vector<GfSheet>& sheets, const std::vector<usize>& left
) {
    if (!env.part_holes || left.empty())
        return left;

    std::vector<GfCavity> cavities = gf_cavities(env, sheets);

    if (cavities.empty())
        return left;

    std::vector<usize> order = left;
    std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
    std::vector<usize> rest;

    for (usize gid : order) {
        const bool seated = std::any_of(cavities.begin(), cavities.end(), [&](GfCavity& cavity) {
            return cavity.seat(env, gid, sheets[cavity.sheet].parts);
        });

        if (!seated)
            rest.push_back(gid);
    }

    return rest;
}

// ---- the rest of a sheet

/// Width times height, from the origin, of what the parts take.
inline double gf_used_rectangle(const std::vector<GfPlaced>& parts) {
    f32 x = 0.0f;
    f32 y = 0.0f;

    for (const GfPlaced& p : parts)
        for (const Point& corner : p.verts) {
            x = max_f(x, corner.x);
            y = max_f(y, corner.y);
        }

    return (double)x * (double)y;
}

/// The parts `ids` in a band of the sheet, `holes` with the part above it. Empty when they do not
/// fit there, nullopt when lower bands cannot work either.
inline std::optional<std::vector<GfPlaced>> gf_pack_band(
    const GfEnv& env,
    const GfSlot& stock,
    const std::vector<usize>& ids,
    const std::vector<Polygon>& holes,
    uint64_t seed
) {
    StripResult strip;

    try {
        strip = run_strip(
            subset_items(*env.parts, ids),
            *env.engine,
            stock.H,
            stock.W,
            env.pack_budget(0.35),
            seed,
            2,
            &holes,
            nullptr
        );
    }
    // a part does not fit the band at its allowed angles
    catch (const std::exception&) {
        return std::nullopt;
    }

    if (!strip.fits)
        return std::nullopt;

    Layout layout = Layout::from_snapshot(strip.sol.layout_snapshot);
    compact_left(layout, stock.H, &holes);
    std::vector<GfPlaced> placed;
    layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
        placed.push_back({ids[p.part_id], p.d_transf, p.shape->vertices});
    });

    if (placed.size() == ids.size())
        placed = gf_clean(
            env,
            stock,
            std::move(placed), {}
        );

    if (placed.size() != ids.size())
        placed.clear();

    return placed;
}

/// Packs the parts of one sheet into the smallest rectangle at its origin: tries lower and lower
/// bands and keeps the least width x height.
inline GfSheet gf_remnant(const GfEnv& env, const GfSheet& sh, uint64_t seed) {
    if (sh.parts.empty())
        return sh;

    const GfSlot& stock = env.slots[(usize)sh.slot];
    GfSheet out = sh;
    double best = gf_used_rectangle(sh.parts);
    std::vector<usize> ids;
    double area = 0.0;
    f32 least_height = 0.0f;

    for (const GfPlaced& p : sh.parts) {
        ids.push_back(p.gid);
        area += env.area[p.gid];
        least_height =
            max_f(least_height, min_bounding_height(*env.part(p.gid).collision_shape, 90));
    }

    uint64_t tries = 0;

    for (double share : {0.875,
             0.75,
             0.625,
             0.5,
             0.4375,
             0.375,
             0.3125,
             0.25,
             0.1875,
             0.125}) {
        if (env.out_of_time())
            break;

        const f32 h = (f32)(share * stock.H);

        if (h < least_height * 1.001f || (double)h * stock.W < area)
            continue;

        if ((double)h * std::max((double)least_height, area / (double)h) >= best)
            continue;

        ++tries;
        std::vector<Polygon> holes = stock.holes;
        const Rect above{-1.0f,
            h,
            stock.W + 1.0f,
            stock.H + 1.0f};
        holes.push_back(Polygon::from_rect(above));
        std::optional<std::vector<GfPlaced>> placed = gf_pack_band(
            env,
            stock,
            ids,
            holes,
            seed + 31ull * tries
        );

        if (!placed)
            break;

        if (placed->empty() || gf_used_rectangle(*placed) >= best)
            continue;

        best = gf_used_rectangle(*placed);
        out.parts = std::move(*placed);
    }

    return out;
}

inline bool gf_fits_any(const GfEnv& env, usize part) {
    for (int type = 0; type < env.n_types; ++type)
        if (env.fits[(usize)type][part])
            return true;

    return false;
}

inline void gf_sort_largest_first(const GfEnv& env, std::vector<usize>& ids) {
    std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
}

/// How many of `ids` are not among the placed parts.
inline int gf_missing(const std::vector<usize>& ids, const std::vector<GfPlaced>& placed) {
    int missing = 0;

    for (usize g : ids)
        if (std::none_of(placed.begin(), placed.end(), [&](const GfPlaced& p) {
                return p.gid == g;
            }))
            ++missing;

    return missing;
}

// ----------------------------------------------------------------------------------------------

/// One chain Fills the sheets of one partition, one after another.
class GfChain {
    /// A sheet that is being filled.
    struct OpenSheet {
        GfSheet sheet;
        std::vector<usize> plates;
        std::vector<usize> longs;
        double plate_area = 0.0;
    };

    const GfEnv& env;
    const uint64_t seed;
    const int id;
    const bool verbose = gf_verbose();
    std::vector<char> used_slot;
    std::vector<char> in_pool;  // parts still to be placed
    std::vector<char> released; // long parts whose own sheet is finished
    std::vector<usize> carried; // of these, the ones without a place: offered to the next sheet
    std::vector<OpenSheet> open;
    std::vector<GfSheet> sheets;
    std::vector<usize> unplaced;

public:
    GfChain(const GfEnv& environment, uint64_t seed, int id)
        : env(environment),
          seed(seed),
          id(id),
          used_slot(environment.slots.size(), 0),
          in_pool(environment.parts->size(), 0),
          released(environment.parts->size(), 0) {
    }

    /// Turns a choice of groups into a whole layout.
    GfLayout run(const GfPartition& partition) {
        open_sheets(partition);
        assign_long_parts();

        for (usize i = 0; i < open.size() && !env.out_of_time(); ++i)
            fill_sheet(i);

        repack_leftovers();
        close_sheets();
        seat_leftovers_in_holes();
        fill_further_sheets();
        pack_remnant();
        renumber_sheets();

        for (usize g : pool())
            unplaced.push_back(g);

        std::sort(unplaced.begin(), unplaced.end());

        GfLayout layout;
        layout.sheets = std::move(sheets);
        layout.unplaced = std::move(unplaced);
        layout.valid = true;

        return layout;
    }

private:
    const GfSlot& stock_of(const GfSheet& sheet) const {
        return env.slots[(usize)sheet.slot];
    }

    bool fits(const GfSlot& stock, usize part) const {
        return env.fits[(usize)stock.type][part];
    }

    double free_area(const GfSheet& sheet) const {
        return stock_of(sheet).usable - gf_area_of(env, sheet);
    }

    std::vector<usize> pool() const {
        std::vector<usize> ids;

        for (usize g = 0; g < in_pool.size(); ++g)
            if (in_pool[g])
                ids.push_back(g);

        return ids;
    }

    /// The first unused sheet of a type, or -1.
    int take_slot(int type) {
        for (usize s = 0; s < env.slots.size(); ++s)
            if (!used_slot[s] && env.slots[s].type == type) {
                used_slot[s] = 1;
                return (int)s;
            }

        return -1;
    }

    /// Opens a sheet per group of plates and the extra ones, the fullest first. Every other part
    /// that fits a sheet goes into the pool.
    void open_sheets(const GfPartition& partition) {
        std::vector<char> in_group(in_pool.size(), 0);

        for (const GfGroup& group : partition.groups) {
            OpenSheet next;
            next.sheet.slot = take_slot(group.type);

            if (next.sheet.slot < 0)
                continue;

            for (usize j = 0; j < env.plates.size(); ++j)
                if (group.mask >> j & 1u) {
                    next.plates.push_back(env.plates[j]);
                    in_group[env.plates[j]] = 1;
                    next.plate_area += env.area[env.plates[j]];
                }

            open.push_back(std::move(next));
        }

        for (int type : partition.extra_types) {
            OpenSheet next;
            next.sheet.slot = take_slot(type);

            if (next.sheet.slot >= 0)
                open.push_back(std::move(next));
        }

        std::stable_sort(open.begin(), open.end(), [&](const OpenSheet& a, const OpenSheet& b) {
            const double fill_a = a.plate_area / stock_of(a.sheet).usable;
            const double fill_b = b.plate_area / stock_of(b.sheet).usable;

            if (fill_a != fill_b)
                return fill_a > fill_b;

            return a.sheet.slot < b.sheet.slot;
        });

        for (usize g = 0; g < in_pool.size(); ++g) {
            if (in_group[g])
                continue;

            if (gf_fits_any(env, g))
                in_pool[g] = 1;
            else
                unplaced.push_back(g);
        }
    }

    /// Longest first, each to the sheet with the most free area. It may take 0.6 of that at most.
    void assign_long_parts() {
        std::vector<usize> longs;

        for (usize g : pool())
            if (env.is_long[g])
                longs.push_back(g);

        std::stable_sort(longs.begin(), longs.end(), [&](usize a, usize b) {
            return env.part(a).collision_shape->diameter > env.part(b).collision_shape->diameter;
        });
        std::vector<double> free(open.size());

        for (usize i = 0; i < open.size(); ++i)
            free[i] = stock_of(open[i].sheet).usable - open[i].plate_area;

        for (usize g : longs) {
            int best = -1;

            for (usize i = 0; i < open.size(); ++i) {
                if (!fits(stock_of(open[i].sheet), g) || env.area[g] > 0.6 * free[i])
                    continue;

                if (best < 0 || free[i] > free[(usize)best])
                    best = (int)i;
            }

            if (best >= 0) {
                open[(usize)best].longs.push_back(g);
                free[(usize)best] -= env.area[g];
            }
        }
    }

    void place(OpenSheet& target, const std::vector<GfPlaced>& parts) {
        for (const GfPlaced& p : parts) {
            in_pool[p.gid] = 0;
            target.sheet.parts.push_back(p);
        }
    }

    std::vector<char> marks(const std::vector<usize>& ids) const {
        std::vector<char> marked(in_pool.size(), 0);

        for (usize g : ids)
            marked[g] = 1;

        return marked;
    }

    /// Plates, long parts and small parts up to the target share of the sheet.
    std::vector<usize> offer_for(const OpenSheet& target) const {
        const GfSlot& stock = stock_of(target.sheet);
        const double most = env.target * stock.usable;
        std::vector<usize> offer = target.plates;
        std::vector<char> offered = marks(offer);
        double area = target.plate_area;
        auto add = [&](usize g) {
            if (!in_pool[g] || offered[g] || !fits(stock, g))
                return false;

            offer.push_back(g);
            offered[g] = 1;
            area += env.area[g];

            return true;
        };

        for (usize g : target.longs)
            add(g);

        for (usize g : carried)
            if (area + env.area[g] <= most)
                add(g);

        int n_small = 0;
        std::vector<usize> waiting = pool();
        gf_sort_largest_first(env, waiting);

        for (usize g : waiting) {
            if (n_small >= env.knap_max)
                break;

            if (env.is_long[g] || offered[g])
                continue;

            if (area + env.area[g] <= most && add(g))
                ++n_small;
        }

        return offer;
    }

    /// One search over the whole offer; when plates are missing, one more with the plates and long
    /// parts alone.
    std::vector<GfPlaced> pack_offer(
        const OpenSheet& target,
        const std::vector<usize>& offer,
        uint64_t sheet_seed,
        int& missing
    ) const {
        const std::vector<char> mandatory = marks(target.plates);
        g_prio_retries_tl = env.prio_retries;
        std::vector<GfPlaced> placed = gf_pack(
            env,
            target.sheet.slot,
            offer,
            &mandatory, {},
            env.pack_budget(1.0),
            sheet_seed,
            true
        );
        missing = gf_missing(target.plates, placed);

        if (missing == 0 || env.out_of_time())
            return placed;

        std::vector<usize> large = target.plates;

        for (usize g : target.longs)
            if (in_pool[g] && fits(stock_of(target.sheet), g))
                large.push_back(g);

        std::vector<GfPlaced> second = gf_pack(
            env,
            target.sheet.slot,
            large,
            &mandatory, {},
            env.pack_budget(1.0),
            sheet_seed + 1,
            true
        );
        const int still_missing = gf_missing(target.plates, second);

        if (still_missing < missing) {
            missing = still_missing;
            return second;
        }

        return placed;
    }

    /// Long parts of finished sheets that found no place.
    void carry_long_parts(const OpenSheet& finished) {
        for (usize g : finished.longs)
            released[g] = 1;

        carried.clear();

        for (usize g : pool())
            if (env.is_long[g] && released[g])
                carried.push_back(g);

        gf_sort_largest_first(env, carried);
    }

    /// The 40 largest waiting parts that the free area holds, between the parts that stay put.
    void insert_small_parts(OpenSheet& target, uint64_t sheet_seed) {
        const double free = free_area(target.sheet);
        std::vector<usize> ids;

        for (usize g : pool())
            if (fits(stock_of(target.sheet), g) && env.area[g] <= free)
                ids.push_back(g);

        gf_sort_largest_first(env, ids);

        if (ids.size() > 40)
            ids.resize(40);

        if (ids.empty())
            return;

        g_prio_retries_tl = 1;
        place(
            target, gf_pack(
                        env,
                        target.sheet.slot,
                        ids,
                        nullptr,
                        gf_polys(target.sheet.parts),
                        env.pack_budget(0.5),
                        sheet_seed + 2,
                        true
                    )
        );
    }

    /// Packs a sheet with its group and the small parts that may join.
    void fill_sheet(usize index) {
        OpenSheet& target = open[index];
        const uint64_t sheet_seed = seed + 7919ull * (uint64_t)(index + 1);
        const std::vector<usize> offer = offer_for(target);
        int missing = 0;
        const std::vector<GfPlaced> placed = pack_offer(
            target,
            offer,
            sheet_seed,
            missing
        );

        // plates that did not land go back to the pool as ordinary parts
        for (usize g : target.plates)
            in_pool[g] = 1;

        place(target, placed);
        carry_long_parts(target);

        if (!env.out_of_time())
            insert_small_parts(target, sheet_seed);

        if (verbose) {
            const double usable = stock_of(target.sheet).usable;
            std::cerr << "[fm3] chain " << id << " sheet " << index << " (slot "
                      << target.sheet.slot << "): plates " << target.plates.size() << " ("
                      << std::fixed << std::setprecision(1) << 100.0 * target.plate_area / usable
                      << "%) + offered " << offer.size() << " -> kept " << target.sheet.parts.size()
                      << ", missing plates " << missing << ", util "
                      << 100.0 * gf_area_of(env, target.sheet) / usable << "%, pool "
                      << pool().size() << "\n";
        }
    }

    /// Packs a sheet once more with the waiting parts beside its own. Kept only when all its own
    /// parts are still there and the area is larger.
    void repack(usize index) {
        GfSheet& sheet = open[index].sheet;
        const double free = free_area(sheet);
        std::vector<usize> own;

        for (const GfPlaced& p : sheet.parts)
            own.push_back(p.gid);

        std::vector<usize> offer = own;

        for (usize g : pool())
            if (fits(stock_of(sheet), g) && env.area[g] <= free)
                offer.push_back(g);

        if (offer.size() == own.size())
            return;

        const std::vector<char> mandatory = marks(own);
        g_prio_retries_tl = 1;
        const std::vector<GfPlaced> placed = gf_pack(
            env,
            sheet.slot,
            offer,
            &mandatory, {},
            env.pack_budget(1.0),
            seed + 104729ull * (index + 1),
            true
        );
        double area = 0.0;

        for (const GfPlaced& p : placed)
            area += env.area[p.gid];

        if (gf_missing(own, placed) > 0 || area <= gf_area_of(env, sheet) + 1e-9)
            return;

        sheet.parts = placed;

        for (const GfPlaced& p : placed)
            in_pool[p.gid] = 0;

        if (verbose)
            std::cerr << "[fm3] chain " << id << " repack sheet slot " << sheet.slot << ": now "
                      << placed.size() << " parts, util " << std::fixed << std::setprecision(1)
                      << 100.0 * area / stock_of(sheet).usable << "%\n";
    }

    /// The sheet with the most free area first.
    void repack_leftovers() {
        std::vector<usize> order(open.size());

        for (usize i = 0; i < open.size(); ++i)
            order[i] = i;

        std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
            return free_area(open[a].sheet) > free_area(open[b].sheet);
        });

        for (usize index : order) {
            if (pool().empty() || env.out_of_time())
                return;

            repack(index);
        }
    }

    void close_sheets() {
        for (OpenSheet& finished : open) {
            if (finished.sheet.parts.empty())
                used_slot[(usize)finished.sheet.slot] = 0;
            else
                sheets.push_back(std::move(finished.sheet));
        }

        open.clear();
    }

    /// Puts parts that are left into holes of placed parts.
    void seat_leftovers_in_holes() {
        const std::vector<usize> left = pool();

        if (left.empty())
            return;

        std::fill(in_pool.begin(), in_pool.end(), 0);

        for (usize g : gf_seat_in_holes(env, sheets, left))
            in_pool[g] = 1;
    }

    /// Unused sheets: the smallest that holds all waiting parts first, then by size.
    std::vector<int> unused_slots() const {
        double area = 0.0;

        for (usize g : pool())
            area += env.area[g];

        std::vector<int> unused;

        for (usize s = 0; s < env.slots.size(); ++s)
            if (!used_slot[s])
                unused.push_back((int)s);

        std::stable_sort(unused.begin(), unused.end(), [&](int a, int b) {
            const double usable_a = env.slots[(usize)a].usable;
            const double usable_b = env.slots[(usize)b].usable;
            const bool holds_a = usable_a >= 1.15 * area;
            const bool holds_b = usable_b >= 1.15 * area;

            if (holds_a != holds_b)
                return holds_a;

            if (holds_a)
                return usable_a < usable_b;

            return usable_a > usable_b;
        });

        return unused;
    }

    /// Packs parts on the given sheets of the stock.
    Sheets pack_on(const std::vector<int>& slots, const std::vector<usize>& ids) const {
        SheetDims sizes;
        std::vector<std::vector<Polygon>> holes;
        bool any_hole = false;

        for (int s : slots) {
            const GfSlot& stock = env.slots[(usize)s];
            sizes.push_back({stock.W, stock.H});
            holes.push_back(stock.holes);
            any_hole |= !stock.holes.empty();
        }

        if (!any_hole)
            holes.clear();

        const std::vector<std::pair<Part, usize>> parts = subset_items(*env.parts, ids);

        return greedy_fill(
            parts,
            *env.engine,
            sizes[0].first,
            sizes[0].second,
            env.pack_budget(1.0), (int)slots.size(),
            holes,
            seed + 17ull,
            false,
            &sizes
        );
    }

    /// Puts what is left on sheets that are not used yet.
    void fill_further_sheets() {
        if (pool().empty())
            return;

        const std::vector<int> unused = unused_slots();

        if (unused.empty() || env.out_of_time())
            return;

        std::vector<usize> ids;

        for (usize g : pool())
            if (std::any_of(unused.begin(), unused.end(), [&](int s) {
                    return fits(env.slots[(usize)s], g);
                }))
                ids.push_back(g);

        const Sheets packed = pack_on(unused, ids);
        std::map<int, usize> sheet_at; // slot: index in `sheets`

        for (const SheetPlacement& p : packed.placements) {
            if (p.sheet < 0 || p.sheet >= (int)unused.size() || p.color_id >= ids.size())
                continue;

            const int slot = unused[(usize)p.sheet];

            if (!sheet_at.count(slot)) {
                sheet_at[slot] = sheets.size();
                GfSheet next;
                next.slot = slot;
                sheets.push_back(std::move(next));
            }

            sheets[sheet_at[slot]].parts.push_back({ids[p.color_id], p.d_transf, p.verts});
        }

        for (const std::pair<const int, usize>& entry : sheet_at) {
            GfSheet& sheet = sheets[entry.second];
            sheet.parts = gf_clean(
                env,
                stock_of(sheet),
                std::move(sheet.parts), {}
            );

            for (const GfPlaced& p : sheet.parts)
                in_pool[p.gid] = 0;
        }
    }

    /// The least filled sheet once more, into the smallest rectangle.
    void pack_remnant() {
        if (sheets.empty() || env.out_of_time() || gf_env_i("NP_FM3_REMNANT", 1) == 0)
            return;

        usize least = 0;
        double least_fill = 2.0;

        for (usize i = 0; i < sheets.size(); ++i) {
            const double fill = gf_area_of(env, sheets[i]) / stock_of(sheets[i]).usable;

            if (fill < least_fill) {
                least_fill = fill;
                least = i;
            }
        }

        sheets[least] = gf_remnant(env, sheets[least], seed + 3ull);
    }

    /// Sheets of one type can change places. They go to the lowest numbers of their type, fullest
    /// first, so that no empty sheet lies in between and the remnant is last.
    void renumber_sheets() {
        for (int type = 0; type < env.n_types; ++type) {
            std::vector<usize> order;

            for (usize i = 0; i < sheets.size(); ++i)
                if (stock_of(sheets[i]).type == type)
                    order.push_back(i);

            std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
                return gf_area_of(env, sheets[a]) > gf_area_of(env, sheets[b]);
            });
            usize next = 0;

            for (usize s = 0; s < env.slots.size() && next < order.size(); ++s)
                if (env.slots[s].type == type)
                    sheets[order[next++]].slot = (int)s;
        }

        std::stable_sort(sheets.begin(), sheets.end(), [](const GfSheet& a, const GfSheet& b) {
            return a.slot < b.slot;
        });
    }
};

// ----------------------------------------------------------------------------------------------

/// Portfolio.
struct GfRank {
    int unplaced = 0;
    int sheets = 0;
    double used_area = 0.0;
    double min_fill = 0.0;
};

/// True when layout a is better than b: parts first, then sheets, then area.
inline bool gf_rank_better(const GfRank& a, const GfRank& b) {
    if (a.unplaced != b.unplaced)
        return a.unplaced < b.unplaced;

    if (a.sheets != b.sheets)
        return a.sheets < b.sheets;

    if (std::fabs(a.used_area - b.used_area) > 1e-6 * std::max(1.0, b.used_area))
        return a.used_area < b.used_area;

    return a.min_fill < b.min_fill - 1e-9 * std::max(1.0, b.min_fill);
}

/// The numbers by which layouts are compared.
inline GfRank gf_rank_sheets(
    const Sheets& r,
    usize n_parts,
    const std::vector<double>& area,
    const std::function<std::pair<f32, f32>(int)>& dims_of
) {
    GfRank k;
    std::map<int, double> a;
    usize placed = 0;

    for (const SheetPlacement& p : r.placements)
        if (p.sheet >= 0 && p.color_id < area.size()) {
            a[p.sheet] += area[p.color_id];
            ++placed;
        }

    k.unplaced = (int)(n_parts - placed);
    k.sheets = (int)a.size();

    if (a.empty())
        k.min_fill = 0.0;
    else
        k.min_fill = 1e300;

    for (auto& [s, v] : a) {
        std::pair<float, float> d = dims_of(s);
        k.used_area += (double)d.first * d.second;
        k.min_fill = std::min(k.min_fill, v);
    }

    return k;
}

/// The layout in the form all solvers return.
inline Sheets gf_to_sheets(const GfEnv& env, const GfLayout& chain_layout) {
    Sheets out;
    int ns = 0;

    for (const GfSheet& s : chain_layout.sheets)
        ns = std::max(ns, s.slot + 1);

    out.counts.assign((usize)ns, 0);
    out.widths.assign((usize)ns, 0.0f);

    for (const GfSheet& s : chain_layout.sheets)
        for (const GfPlaced& p : s.parts) {
            SheetPlacement sp;
            sp.verts = p.verts;
            sp.color_id = p.gid;
            sp.sheet = s.slot;
            sp.d_transf = p.dt;
            out.counts[(usize)s.slot]++;

            for (const Point& v : p.verts)
                out.widths[(usize)s.slot] = max_f(out.widths[(usize)s.slot], v.x);

            out.placements.push_back(std::move(sp));
        }

    out.n_sheets = ns;
    out.ok = chain_layout.unplaced.empty();
    (void)env;

    return out;
}

// ---- the job
inline bool gf_same_outline(const Polygon& a, const Polygon& b) {
    if (a.n_vertices() != b.n_vertices())
        return false;

    for (usize k = 0; k < a.n_vertices(); ++k)
        if (!(a.vertices[k] == b.vertices[k]))
            return false;

    return true;
}

/// Same size and same keep-outs.
inline bool gf_same_type(const GfSlot& a, const GfSlot& b) {
    if (std::fabs(a.W - b.W) > 1e-4f || std::fabs(a.H - b.H) > 1e-4f ||
        a.holes.size() != b.holes.size())
        return false;

    for (usize i = 0; i < a.holes.size(); ++i)
        if (!gf_same_outline(a.holes[i], b.holes[i]))
            return false;

    return true;
}

/// Adds a sheet to the stock and finds its type.
inline void gf_add_slot(GfEnv& env, std::pair<f32, f32> size, std::vector<Polygon> holes) {
    GfSlot stock;
    stock.W = size.first;
    stock.H = size.second;
    stock.holes = std::move(holes);
    const double area = (double)stock.W * stock.H;
    double hole_area = 0.0;

    for (const Polygon& h : stock.holes)
        hole_area += h.area;

    stock.usable = std::max(0.05 * (double)stock.W * stock.H, area - hole_area);
    stock.type = -1;

    for (usize type = 0; type < env.type_rep.size() && stock.type < 0; ++type)
        if (gf_same_type(env.slots[(usize)env.type_rep[type]], stock))
            stock.type = (int)type;

    if (stock.type < 0) {
        stock.type = (int)env.type_rep.size();
        env.type_rep.push_back((int)env.slots.size());
        env.type_count.push_back(0);
    }

    env.type_count[(usize)stock.type]++;
    env.slots.push_back(std::move(stock));
    env.n_types = (int)env.type_rep.size();
}

/// Computes the areas and which part fits which type of sheet.
inline void gf_measure_parts(GfEnv& env) {
    const usize n_parts = env.parts->size();
    env.area.resize(n_parts);

    for (usize g = 0; g < n_parts; ++g) {
        env.area[g] = env.part(g).area();
        env.total_area += env.area[g];
    }

    env.fits.assign((usize)env.n_types, std::vector<char>(n_parts, 0));

    for (int type = 0; type < env.n_types; ++type) {
        const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)type]];

        for (usize g = 0; g < n_parts; ++g)
            if (env.part(g).collision_shape && env.area[g] <= stock.usable &&
                fits_column(env.part(g), stock.W, stock.H))
                env.fits[(usize)type][g] = 1;
    }
}

/// Sorts the parts into plates, long parts and the rest.
inline void gf_classify(GfEnv& env, double max_usable, f32 max_dim) {
    const usize n_parts = env.parts->size();
    const double plate_frac = gf_env_d("NP_FM3_PLATE_FRAC", 0.05);
    const int group_max = std::max(0, std::min(24, gf_env_i("NP_FM3_GROUP_MAX", 24)));
    env.long_thr = (f32)(gf_env_d("NP_FM3_LONG_FRAC", 0.33) * (double)max_dim);
    env.is_plate.assign(n_parts, 0);
    env.is_long.assign(n_parts, 0);
    std::vector<usize> by_area(n_parts);

    for (usize g = 0; g < n_parts; ++g)
        by_area[g] = g;

    gf_sort_largest_first(env, by_area);

    for (usize g : by_area)
        if (env.area[g] >= plate_frac * max_usable && (int)env.plates.size() < group_max) {
            env.plates.push_back(g);
            env.is_plate[g] = 1;
        }

    for (usize g = 0; g < n_parts; ++g)
        if (!env.is_plate[g] && env.part(g).collision_shape &&
            env.part(g).collision_shape->diameter >= env.long_thr)
            env.is_long[g] = 1;
}

/// With iterations every pack gets the caller's number. With seconds they are the whole run
/// (`deadline`), split over the expected number of packs. When a baseline follows, the chains get
/// NP_FM3_CHAIN_FRAC (0.5) of them. g_time_limit_at stops every strip run at the end of its phase,
/// retries too; without both a request of 10 s took 22 s.
inline void gf_set_budget(
    GfEnv& env,
    double budget,
    double start,
    int least_sheets,
    bool use_baseline
) {
    if (env.iter) {
        env.B = budget * gf_env_d("NP_FM3_PACK_FRAC", 1.0);
    } else {
        double share = 1.0;

        if (use_baseline)
            share = std::min(1.0, std::max(0.05, gf_env_d("NP_FM3_CHAIN_FRAC", 0.5)));

        env.deadline = start + budget * share;
        env.B = budget * share / (double)(3 * least_sheets + 10);
        g_time_limit_at.store(env.deadline);
    }

    env.prio_retries = std::max(0, gf_env_i("NP_FM3_PRIO_RETRIES", 2));
    env.target = gf_env_d("NP_FM3_TARGET", 0.90);
    env.knap_max = std::max(1, gf_env_i("NP_FM3_KNAP_MAX", 24));
}

/// Without a division of the plates: sheets for all the material and 0.06 more, the largest first.
inline GfPartition gf_sheets_for_area(const GfEnv& env) {
    std::vector<int> types(env.n_types);

    for (int type = 0; type < env.n_types; ++type)
        types[(usize)type] = type;

    auto usable = [&](int type) {
        return env.slots[(usize)env.type_rep[(usize)type]].usable;
    };
    std::stable_sort(types.begin(), types.end(), [&](int a, int b) {
        return usable(a) > usable(b);
    });
    GfPartition partition;
    double capacity = 0.0;

    for (int type : types)
        for (int k = 0; k < env.type_count[(usize)type] && capacity < env.total_area * 1.06; ++k) {
            partition.extra_types.push_back(type);
            capacity += usable(type);
        }

    return partition;
}

/// Keeps the best of the candidates that pass the exact final check.
class GfContest {
    const GfEnv& env;
    const std::function<int(const Sheets&)>& defects;

    std::pair<f32, f32> size_of(int slot) const {
        if (slot >= 0 && slot < (int)env.slots.size())
            return {env.slots[(usize)slot].W, env.slots[(usize)slot].H};

        return {env.slots.back().W, env.slots.back().H};
    }

public:
    struct Verdict {
        GfRank rank;
        int faults = 0;
    };

    bool found = false;
    Sheets sheets;
    GfRank rank;
    std::string winner = "none";

    GfContest(const GfEnv& environment, const std::function<int(const Sheets&)>& final_check)
        : env(environment), defects(final_check) {
    }

    /// Compares a layout with the best so far and keeps the better one.
    Verdict offer(Sheets&& candidate, const std::string& name) {
        Verdict verdict;

        if (defects)
            verdict.faults = defects(candidate);

        verdict.rank = gf_rank_sheets(
            candidate,
            env.parts->size(),
            env.area, [&](int slot) {
                return size_of(slot);
            }
        );

        if (verdict.faults == 0 && (!found || gf_rank_better(verdict.rank, rank))) {
            found = true;
            sheets = std::move(candidate);
            rank = verdict.rank;
            winner = name;
        }

        return verdict;
    }

    /// Nothing can beat a layout that holds all parts on the fewest sheets the area allows.
    bool perfect(int least_sheets) const {
        return found && rank.unplaced == 0 && rank.sheets <= least_sheets;
    }
};

/// Prints groups and choices.
inline void gf_report_plan(
    const GfEnv& env,
    const GfTests& tests,
    const std::vector<GfPartition>& partitions,
    int least_sheets,
    double test_seconds
) {
    std::cerr << "[fm3] " << env.parts->size() << " parts: plates " << env.plates.size()
              << ", long " << std::count(env.is_long.begin(), env.is_long.end(), 1) << ", slots "
              << env.slots.size() << ", types " << env.n_types << ", k_lb " << least_sheets
              << " | tests " << tests.n_tests << " LBF + " << tests.n_upgrades << " upgraded, "
              << tests.n_feasible << " feasible";

    if (tests.capped)
        std::cerr << " [capped]";

    std::cerr << ", " << std::fixed << std::setprecision(1) << test_seconds << "s | "
              << partitions.size() << " cover(s):";

    for (const GfPartition& p : partitions)
        std::cerr << " [" << p.groups.size() << " groups + " << p.extra_types.size()
                  << " extra, nb " << p.nb << ", score " << std::defaultfloat
                  << std::setprecision(3) << p.score << "]";

    std::cerr << "\n";
}

inline void gf_report_chain(
    const GfEnv& env, const GfLayout& layout, const GfContest::Verdict& verdict
) {
    std::cerr << "[fm3] " << layout.tag << ": " << verdict.rank.sheets << " sheet(s), unplaced "
              << verdict.rank.unplaced << ", defects " << verdict.faults << ", util";

    for (const GfSheet& sheet : layout.sheets)
        std::cerr << " " << std::fixed << std::setprecision(1)
                  << 100.0 * gf_area_of(env, sheet) / env.slots[(usize)sheet.slot].usable;

    std::cerr << "\n";
}

/// The best partitions, each filled on its own thread with one worker.
inline std::vector<GfLayout> gf_run_chains(
    const GfEnv& env,
    const std::vector<GfPartition>& partitions,
    int n_chains,
    int n_threads,
    uint64_t seed
) {
    std::vector<GfLayout> layouts((usize)n_chains);
    gf_parallel(n_threads, (usize)n_chains, [&](usize c) {
        const GfPartition& partition = partitions[c % partitions.size()];
        const uint64_t round = (uint64_t)(c / partitions.size());
        const uint64_t chain_seed = seed + 1000003ull * round + 7ull * (uint64_t)c;

        // A chain that fails is left out (valid stays false); the other chains and the plain run
        // still answer.
        try {
            layouts[c] = GfChain(env, chain_seed, (int)c).run(partition);
            layouts[c].tag = "chain" + std::to_string(c);
        } catch (const std::exception&) {
            layouts[c] = GfLayout();
        }
    });

    return layouts;
}

/// The plain search of fit 2 or fit 0, with every thread as a worker. In time mode it gets what is
/// left of the budget.
inline Sheets gf_run_baseline(
    const std::function<Sheets(double)>& baseline,
    int n_threads,
    double budget,
    bool iter_mode,
    double start
) {
    const unsigned saved = g_n_workers;
    g_n_workers = (unsigned)n_threads;
    double left = budget;

    if (!iter_mode) {
        g_time_limit_at.store(start + budget);
        left = std::max(0.05, start + budget - now_seconds());
    }

    Sheets layout = baseline(left);
    g_n_workers = saved;

    return layout;
}

/// Entry point. `slot_dims`, `slot_holes`: every sheet the job may use (size and keep-outs in the
/// sheet's own frame). `baseline(budget)` runs the plain fit 2 / fit 0 solve with that budget, on
/// this thread with all n_threads workers. `defects`: the exact final check of a candidate (overlap
/// pairs and parts out of bounds), in this part index space.
inline Sheets group_fill(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    const std::vector<std::pair<f32, f32>>& slot_dims,
    const std::vector<std::vector<Polygon>>& slot_holes,
    double budget,
    uint64_t seed,
    int n_threads,
    bool iter_mode,
    const std::vector<std::vector<Polygon>>* part_holes,
    const std::function<Sheets(double)>& baseline,
    const std::function<int(const Sheets&)>& defects,
    const std::function<std::optional<Polygon>(const Polygon&)>& shrink = {}
) {
    const double start = now_seconds();
    const bool use_baseline = baseline && gf_env_i("NP_FM3_BASELINE", 1) != 0;
    n_threads = std::max(1, n_threads);
    GfEnv env;
    env.parts = &parts;
    env.engine = &engine;
    env.iter = iter_mode;
    env.part_holes = part_holes;
    env.shrink = shrink;
    double max_usable = 0.0;
    f32 max_dim = 0.0f;

    for (usize s = 0; s < slot_dims.size(); ++s) {
        std::vector<Polygon> holes;

        if (s < slot_holes.size())
            holes = slot_holes[s];

        gf_add_slot(env, slot_dims[s], std::move(holes));
        const GfSlot& stock = env.slots.back();
        max_usable = std::max(max_usable, stock.usable);
        max_dim = max_f(max_dim, max_f(stock.W, stock.H));
    }

    gf_measure_parts(env);
    gf_classify(env, max_usable, max_dim);
    const int least_sheets = std::max(1, (int)std::ceil(env.total_area / max_usable - 1e-9));
    gf_set_budget(
        env,
        budget,
        start,
        least_sheets,
        use_baseline
    );

    const GfTests tests = gf_group_tests(env, n_threads, seed);
    const double test_seconds = now_seconds() - start;
    const int n_chains = std::max(1, gf_env_i("NP_FM3_CHAINS", std::max(1, n_threads - 1)));
    std::vector<GfPartition> partitions = gf_covers(
        env,
        tests, (int)env.slots.size(),
        n_chains,
        gf_env_d("NP_FM3_SLACK", 0.06)
    );

    if (partitions.empty())
        partitions.push_back(gf_sheets_for_area(env));

    if (gf_verbose())
        gf_report_plan(
            env,
            tests,
            partitions,
            least_sheets,
            test_seconds
        );

    GfContest contest(env, defects);
    const std::vector<GfLayout> chains = gf_run_chains(
        env,
        partitions,
        n_chains,
        n_threads,
        seed
    );

    for (const GfLayout& chain : chains) {
        if (!chain.valid)
            continue;

        const GfContest::Verdict verdict = contest.offer(gf_to_sheets(env, chain), chain.tag);

        if (gf_verbose())
            gf_report_chain(env, chain, verdict);
    }

    const double chain_seconds = now_seconds() - start;
    std::string baseline_result = "skipped";

    if (use_baseline && !contest.perfect(least_sheets) && !g_cancel.load()) {
        Sheets layout = gf_run_baseline(
            baseline,
            n_threads,
            budget,
            iter_mode,
            start
        );
        const int n_sheets = contest.offer(std::move(layout), "baseline").rank.sheets;

        if (n_sheets > 0)
            baseline_result = std::to_string(n_sheets) + " sheet(s)";
        else
            baseline_result = "ran";
    }

    if (!iter_mode)
        g_time_limit_at.store(0.0);

    if (!contest.found)
        contest.sheets.ok = false;

    std::cerr << "[np] fit_mode 3: winner " << contest.winner << ": " << contest.rank.sheets
              << " sheet(s), unplaced " << contest.rank.unplaced << " | plates "
              << env.plates.size() << " long "
              << std::count(env.is_long.begin(), env.is_long.end(), 1) << ", tests "
              << tests.n_tests << "+" << tests.n_upgrades << " (" << tests.n_feasible
              << " feasible), covers " << partitions.size() << ", chains " << n_chains
              << ", baseline " << baseline_result << " | " << std::fixed << std::setprecision(1)
              << now_seconds() - start << "s (tests " << test_seconds << "s, chains "
              << chain_seconds << "s)\n";

    return std::move(contest.sheets);
}
}
