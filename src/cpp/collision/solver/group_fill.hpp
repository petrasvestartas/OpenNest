// fit_mode 3: GROUP-AND-FILL multi-sheet driver (C++ port of tools/bench3dm/groupfill_nfp.py).
//
// When a few large parts hold most of the material, which of them share a sheet decides the number
// of sheets. Here that is chosen first, then every sheet is filled.
//   a. Plates: parts of at least 0.05 of a sheet, at most 24. Long parts: at least 0.33 of the longest side of a sheet.
//      Small parts: the rest.
//   b. For every kind of sheet, which plates fit together on one: singles, pairs, triples, four. A group is tested only
//      when its smaller groups fit. The number of tests is limited, not the time, so the result can be repeated.
//   c. The plates are divided into groups that fit, on the fewest sheets whose area holds all parts and 0.06 more
//      (branch and bound). The splits that leave the widest free band are kept. If none holds all plates, the largest ones.
//   d. Per sheet, tightest first: its plates, long parts and small parts up to 0.90 of the area in one search, then more
//      small parts, at last what is left over, also into holes of parts.
//   e. The rest goes to further sheets (fit 0). The emptiest sheet is packed once more into the smallest rectangle.
//   f. The best splits run at once on n_threads threads, then fit 2 (fit 0 for sheets of several sizes) as a rival. Best:
//      fewest parts left out, fewest sheets, least sheet area, least material on the emptiest sheet.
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
#include <set>
#include <string>
#include <cstring>
#include <cstdlib>

namespace nest_physics {

inline double gf_env_d(const char* n, double d) {
    if (const char* e = std::getenv(n)) {
        char* end = nullptr;
        double v = std::strtod(e, &end);

        if (end != e)
            return v;
    }

    return d;
}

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

struct GfSlot {
    f32 W = 0.0f;
    f32 H = 0.0f;
    std::vector<Polygon> holes;
    int type = 0;
    double usable = 0.0;
};

struct GfPlaced {
    usize gid = 0;
    RigidTransform dt;
    std::vector<Point> verts;
};

struct GfSheet {
    int slot = -1;
    std::vector<GfPlaced> parts;
};

struct GfLayout {
    std::vector<GfSheet> sheets;
    std::vector<usize> unplaced;
    std::string tag;
    bool valid = false;
};

struct GfGroup {
    uint32_t mask = 0;
    int type = 0;
    double area = 0.0;
    f32 w = 0.0f;
};

struct GfPartition {
    std::vector<GfGroup> groups;
    std::vector<int> extra_types;
    double score = 0.0;
    int nb = 0;
};

struct GfEnv {
    const std::vector<std::pair<Part, usize>>* parts = nullptr;
    const CollisionConfig* engine = nullptr;
    std::vector<GfSlot> slots;
    int n_types = 0;
    std::vector<int> type_rep;   // representative slot per type
    std::vector<int> type_count; // slots per type
    std::vector<std::vector<char>>
        fits;                 // [type][gid]: fits the sheet bbox at some allowed orientation
    std::vector<double> area; // per gid
    const std::vector<std::vector<Polygon>>* part_holes =
        nullptr; // centered part holes per gid (may be null)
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
    // contact-skin shrink of a placed outline (the C ABI's shrink_verified), so the pack re-check
    // below speaks the final verification's "touching is not overlapping"; empty => strict
    // brute_overlap.
    std::function<std::optional<Polygon>(const Polygon&)> shrink;

    const Part& part(usize g) const {
        return (*parts)[g].first;
    }

    bool out_of_time() const {
        if (g_cancel.load(std::memory_order_relaxed))
            return true;

        return deadline > 0.0 && now_seconds() > deadline;
    }

    // remaining budget for one pack: in time mode never past the deadline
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

// The exact test of a finished sheet: every part inside, clear of keep-outs and of the parts before
// it. One that fails goes back to the waiting parts. That practically never happens.
inline std::vector<GfPlaced> gf_clean(
    const GfEnv& env,
    const GfSlot& stock,
    std::vector<GfPlaced> in,
    const std::vector<Polygon>& frozen
) {
    std::vector<GfPlaced> keep;
    std::vector<Polygon> kp;
    std::vector<std::optional<Polygon>> ks;
    std::vector<std::optional<Polygon>> fs;

    for (const Polygon& f : frozen)
        fs.push_back(env.shrink ? env.shrink(f) : std::nullopt);

    auto pair_hit = [](const Polygon& a,
                        const std::optional<Polygon>& sa,
                        const Polygon& b,
                        const std::optional<Polygon>& sb) {
        if (!bbox_overlap(a.bbox, b.bbox))
            return false;

        if (sa && sb)
            return brute_overlap(*sa, *sb);

        return brute_overlap(a, b);
    };

    for (GfPlaced& p : in) {
        Polygon poly;

        try {
            poly = Polygon::create(p.verts);
        } catch (...) {
            continue;
        }

        std::optional<Polygon> sp;

        if (env.shrink)
            sp = env.shrink(poly);
        else
            sp = std::nullopt;

        const f32 tol = bounds_tol(stock.W, stock.H, poly.diameter);
        bool ok = poly.bbox.x_min >= -tol && poly.bbox.y_min >= -tol &&
                  poly.bbox.x_max <= stock.W + tol && poly.bbox.y_max <= stock.H + tol;

        for (const Polygon& h : stock.holes)
            if (ok && bbox_overlap(poly.bbox, h.bbox) && brute_overlap(poly, h))
                ok = false;

        for (usize i = 0; i < frozen.size() && ok; ++i)
            if (pair_hit(
                    poly,
                    sp,
                    frozen[i],
                    fs[i]
                ))
                ok = false;

        for (usize i = 0; i < kp.size() && ok; ++i)
            if (pair_hit(
                    poly,
                    sp,
                    kp[i],
                    ks[i]
                ))
                ok = false;

        if (!ok)
            continue;

        kp.push_back(std::move(poly));
        ks.push_back(std::move(sp));
        keep.push_back(std::move(p));
    }

    return keep;
}

// One-sheet pack of `ids` (gids) on `slot`: fit_mode 1 machinery. prio = E1 path (mandatory first,
// then placed AREA, drop policy + insertion); else the plain fit-1 run (count objective). `frozen`
// = placed parts that stay put (sheet keep-outs). Returns the kept placements (gids, sheet-local),
// exactly re-checked.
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

// Single-sheet feasibility test of a plate group on a sheet TYPE (keep-outs respected): LBF into
// the sheet, then (if wider than W) `rounds` exploration rounds. Feasible iff every part lies left
// of W.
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
    auto xmax_of = [](const LayoutSnapshot& ls) {
        f32 m = 0.0f;
        ls.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            m = max_f(m, pi.shape->bbox.x_max);
        });

        return m;
    };
    StripSolution sol = gip.prob.save();
    f32 w = xmax_of(sol.layout_snapshot);

    if (w > stock.W && rounds > 0 && w <= 1.25f * stock.W &&
        !g_cancel.load(std::memory_order_relaxed)) {
        SolverConfig sc = default_solver_config();
        ExplorationConfig ec = sc.expl_cfg;
        ec.max_conseq_failed_attempts = std::nullopt;
        ec.separator_config.n_workers = resolve_n_workers();
        IterationTerminator it;
        it.new_timeout((double)rounds);
        Relaxer rr(
            gi,
            std::move(gip.prob),
            Rng(rng.next_u64()),
            ec.separator_config
        );
        DummySolListener dl;
        std::vector<StripSolution> sols = exploration_phase(
            gi,
            rr,
            dl,
            it,
            ec
        );
        sol = sols.back();
        w = xmax_of(sol.layout_snapshot);
    }

    t.w = w;
    t.feasible = (w <= stock.W) && sol.layout_snapshot.placed_parts.size() == gids.size();

    return t;
}

// Fixed-size thread pool for one batch of independent jobs. Every job runs on a pool thread with
// ONE best-of-N worker (g_n_workers_tl) and the priority driver's lines muted, so the process never
// exceeds n_threads.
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

inline uint64_t gf_hash(uint64_t seed, int type, const std::vector<usize>& ids) {
    uint64_t h = 1469598103934665603ull ^ (seed * 0x9E3779B97F4A7C15ull) ^
                 (uint64_t)(type + 1) * 0xBF58476D1CE4E5B9ull;

    for (usize v : ids) {
        h ^= (uint64_t)v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
        h *= 1099511628211ull;
    }

    return h;
}

// ---------------------------------------------------------------------------------------------- group tests
struct GfTests {
    std::map<std::pair<int, uint32_t>, GroupTest> cache; // (type, plate-index mask) -> result
    int n_tests = 0;
    int n_upgrades = 0;
    int n_feasible = 0;
    bool capped = false;
};

inline GfTests gf_group_tests(const GfEnv& env, int n_threads, uint64_t seed) {
    GfTests result;
    const usize m = env.plates.size();

    if (m == 0)
        return result;

    const int max_tests = std::max(1, gf_env_i("NP_FM3_MAX_TESTS", 3000));
    const int max_up = std::max(0, gf_env_i("NP_FM3_MAX_UPGRADES", 400));
    const usize rounds = (usize)std::max(0, gf_env_i("NP_FM3_TEST_ROUNDS", 150));
    const int gmax = std::max(1, std::min(4, gf_env_i("NP_FM3_GROUP_SIZE", 4)));
    auto mask_area = [&](uint32_t mk) {
        double a = 0;

        for (usize j = 0; j < m; ++j)
            if (mk >> j & 1u)
                a += env.area[env.plates[j]];

        return a;
    };
    auto feasible = [&](int t, uint32_t mk) {
        auto it = result.cache.find({t, mk});
        return it != result.cache.end() && it->second.feasible;
    };
    auto run_batch = [&](std::vector<std::pair<int, uint32_t>>& todo, usize rnds) {
        // largest area first; deterministic order; cap
        std::stable_sort(todo.begin(), todo.end(), [&](const auto& a, const auto& b) {
            double xa = mask_area(a.second);
            double xb = mask_area(b.second);
            if (xa != xb)
                return xa > xb;
            return a < b;
        });

        if (rnds == 0) {
            if ((int)todo.size() > max_tests - result.n_tests) {
                todo.resize((usize)std::max(0, max_tests - result.n_tests));
                result.capped = true;
            }

            result.n_tests += (int)todo.size();
        } else {
            if ((int)todo.size() > max_up - result.n_upgrades) {
                todo.resize((usize)std::max(0, max_up - result.n_upgrades));
                result.capped = true;
            }

            result.n_upgrades += (int)todo.size();
        }

        std::vector<GroupTest> res(todo.size());
        gf_parallel(n_threads, todo.size(), [&](usize i) {
            if (env.out_of_time())
                return;
            std::vector<usize> ids;
            for (usize j = 0; j < m; ++j)
                if (todo[i].second >> j & 1u)
                    ids.push_back(env.plates[j]);
            // A group that cannot be laid out (a plate that fits the sheet by its size but nowhere
            // between the keep-outs makes the first placement give up) is a group that does not
            // fit, not a failed solve.
            try {
                res[i] = gf_test(
                    env,
                    todo[i].first,
                    ids,
                    rnds,
                    gf_hash(seed, todo[i].first, ids)
                );
            } catch (const std::exception&) {
                res[i] = GroupTest();
            }
        });

        for (usize i = 0; i < todo.size(); ++i) {
            nest_physics::GroupTest& slot = result.cache[todo[i]];

            if (rnds == 0 || res[i].feasible)
                slot = res[i];
        }
    };
    auto upgrade = [&](const std::vector<std::pair<int, uint32_t>>& level) {
        if (rounds == 0)
            return;

        std::vector<std::pair<int, uint32_t>> todo;

        for (const std::pair<int, unsigned int>& key : level) {
            auto it = result.cache.find(key);

            if (it == result.cache.end() || it->second.feasible)
                continue;

            const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)key.first]];

            if (it->second.w > 0.0f && it->second.w <= 1.25f * stock.W)
                todo.push_back(key);
        }

        run_batch(todo, rounds);
    };

    for (int t = 0; t < env.n_types; ++t) {
        const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)t]];
        const double cap = 0.98 * stock.usable;
        std::vector<std::pair<int, uint32_t>> lvl;

        for (usize i = 0; i < m; ++i)
            if (env.fits[(usize)t][env.plates[i]] && env.area[env.plates[i]] <= cap)
                lvl.push_back({t, 1u << i});

        run_batch(lvl, 0);
        upgrade(lvl);

        for (int size = 2; size <= gmax; ++size) {
            lvl.clear();
            std::vector<usize> g((usize)size);
            std::function<void(usize, int)> gen = [&](usize from, int d) {
                if (d == size) {
                    uint32_t mk = 0;

                    for (usize j : g)
                        mk |= 1u << j;

                    if (mask_area(mk) > cap)
                        return;

                    for (int drop = 0; drop < size; ++drop)
                        if (!feasible(t, mk & ~(1u << g[(usize)drop])))
                            return;

                    lvl.push_back({t, mk});

                    return;
                }

                for (usize i = from; i < m; ++i) {
                    g[(usize)d] = i;
                    gen(i + 1, d + 1);
                }
            };
            gen(0, 0);

            if (lvl.empty())
                break;

            run_batch(lvl, 0);
            upgrade(lvl);
        }
    }

    for (const auto& [k, v] : result.cache)
        if (v.feasible)
            result.n_feasible++;

    return result;
}

// ---------------------------------------------------------------------------------------------- cover (B&B)
inline std::vector<GfPartition> gf_covers(
    const GfEnv& env,
    const GfTests& tests,
    int max_bins,
    int pool_n,
    double slack
) {
    const usize m = env.plates.size();
    // filler-only sheets take the largest remaining types first
    std::vector<int> types_by_area(env.n_types);

    for (int t = 0; t < env.n_types; ++t)
        types_by_area[(usize)t] = t;

    std::stable_sort(types_by_area.begin(), types_by_area.end(), [&](int a, int b) {
        return env.slots[(usize)env.type_rep[(usize)a]].usable >
               env.slots[(usize)env.type_rep[(usize)b]].usable;
    });
    const std::vector<int>& avail = env.type_count;
    double max_usable = env.slots[(usize)env.type_rep[(usize)types_by_area[0]]].usable;
    const int k_lb =
        std::max(1, (int)std::ceil(env.total_area * (1.0 + slack) / max_usable - 1e-9));
    std::vector<GfGroup> groups;
    int gsz = 1;

    for (const auto& [key, t] : tests.cache)
        if (t.feasible) {
            GfGroup g;
            g.type = key.first;
            g.mask = key.second;
            g.w = t.w;

            for (usize j = 0; j < m; ++j)
                if (g.mask >> j & 1u)
                    g.area += env.area[env.plates[j]];

            gsz = std::max(gsz, bin_popcount(g.mask));
            groups.push_back(g);
        }

    std::vector<std::vector<int>> by_low(m);

    for (int gi = 0; gi < (int)groups.size(); ++gi) {
        uint32_t mk = groups[(usize)gi].mask;
        int low = 0;

        while (!((mk >> low) & 1u))
            ++low;

        by_low[(usize)low].push_back(gi);
    }

    for (std::vector<int>& v : by_low)
        std::stable_sort(v.begin(), v.end(), [&](int x, int y) {
            if (groups[(usize)x].area != groups[(usize)y].area)
                return groups[(usize)x].area > groups[(usize)y].area;
            return groups[(usize)x].w < groups[(usize)y].w;
        });

    auto band = [&](const GfGroup& g) {
        const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)g.type]];
        return (double)std::max(0.0f, stock.W - g.w) * (double)stock.H;
    };
    // All ways to put the nb largest plates into at most k groups that fit, on sheets that hold
    // every part and `slack` more; the best pool_n by free band. A plate that fits no sheet alone
    // is left out here, it would block every way.
    std::vector<usize> coverable;

    for (usize j = 0; j < m; ++j) {
        bool ok = false;

        for (const GfGroup& g : groups)
            if (g.mask == (1u << j)) {
                ok = true;
                break;
            }

        if (ok)
            coverable.push_back(j);
    }

    const usize mc = coverable.size();
    auto search = [&](int k, usize nb) {
        std::vector<GfPartition> pool;
        uint32_t full = 0;

        for (usize i = 0; i < nb && i < mc; ++i)
            full |= 1u << coverable[i];

        std::vector<int> chosen;
        std::vector<int> used(env.n_types, 0);
        long long nodes = 0;
        std::function<void(uint32_t, double)> dfs = [&](uint32_t cov, double score) {
            if (++nodes > 300000)
                return;

            if (cov == full) {
                std::vector<int> u = used;
                double cap = 0.0;

                for (int gi : chosen)
                    cap += env.slots[(usize)env.type_rep[(usize)groups[(usize)gi].type]].usable;

                std::vector<int> extra;
                int n_sh = (int)chosen.size();
                const double need = env.total_area * (1.0 + slack);

                for (int t : types_by_area)
                    while (cap < need && n_sh < k && u[(usize)t] < avail[(usize)t]) {
                        u[(usize)t]++;
                        n_sh++;
                        extra.push_back(t);
                        cap += env.slots[(usize)env.type_rep[(usize)t]].usable;
                    }

                if (cap < need)
                    return;

                GfPartition p;
                p.nb = (int)nb;
                p.extra_types = extra;

                for (int gi : chosen)
                    p.groups.push_back(groups[(usize)gi]);

                p.score = score;

                for (int t : extra)
                    p.score += (double)env.slots[(usize)env.type_rep[(usize)t]].usable;

                pool.push_back(std::move(p));
                std::stable_sort(
                    pool.begin(), pool.end(), [](const GfPartition& a, const GfPartition& b) {
                        return a.score > b.score;
                    }
                );

                if ((int)pool.size() > pool_n)
                    pool.pop_back();

                return;
            }

            const uint32_t open = full & ~cov;
            int rem = bin_popcount(open);

            if ((int)chosen.size() + (rem + gsz - 1) / gsz > k)
                return;

            int low = 0;

            while (!((open >> low) & 1u))
                ++low;

            for (int gi : by_low[(usize)low]) {
                const GfGroup& g = groups[(usize)gi];

                if (g.mask & (cov | ~full))
                    continue;

                if (used[(usize)g.type] >= avail[(usize)g.type])
                    continue;

                used[(usize)g.type]++;
                chosen.push_back(gi);
                dfs(cov | g.mask, score + band(g));
                chosen.pop_back();
                used[(usize)g.type]--;
            }
        };
        dfs(0u, 0.0);

        return pool;
    };
    std::vector<GfPartition> A;
    std::vector<GfPartition> B;
    int kA = -1;
    usize nbA = 0;
    const int k_max = std::max(k_lb, max_bins);

    // A: the fewest sheets first; at that k the most (largest-first) plates covered
    for (int k = k_lb; k <= k_max && A.empty(); ++k)
        for (usize nb = mc; nb >= 1; --nb) {
            A = search(k, nb);

            if (!A.empty()) {
                kA = k;
                nbA = nb;
                break;
            }
        }

    // B: when A leaves plates uncovered, also a FULL cover with at most one more sheet (portfolio
    // diversity)
    if (!A.empty() && nbA < mc)
        for (int k = kA; k <= std::min(k_max, kA + 1) && B.empty(); ++k)
            B = search(k, mc);

    std::vector<GfPartition> out;

    for (usize i = 0; i < std::max(A.size(), B.size()) && (int)out.size() < pool_n; ++i) {
        if (i < A.size())
            out.push_back(A[i]);

        if (i < B.size() && (int)out.size() < pool_n)
            out.push_back(B[i]);
    }

    return out;
}

// ---- parts in holes
// Puts waiting parts into holes of placed ones (part_holes_mode >= 1), largest first: 36 angles, 24
// x 24 places. A part must lie wholly inside the hole and clear of what is in it.
inline std::vector<usize> gf_seat_in_holes(
    const GfEnv& env, std::vector<GfSheet>& sheets, const std::vector<usize>& left
) {
    if (!env.part_holes || left.empty())
        return left;

    struct Cav {
        usize sheet;
        Polygon poly;
        std::vector<Polygon> occ;
    };

    std::vector<Cav> cavs;

    for (usize si = 0; si < sheets.size(); ++si) {
        std::vector<Polygon> placed = gf_polys(sheets[si].parts);

        for (const GfPlaced& p : sheets[si].parts) {
            if (p.gid >= env.part_holes->size())
                continue;

            for (const Polygon& h : (*env.part_holes)[p.gid]) {
                Cav c{si, h.transform_clone(p.dt.compose()), {}};

                for (const Polygon& q : placed)
                    if (bbox_overlap(q.bbox, c.poly.bbox) && brute_overlap(q, c.poly))
                        c.occ.push_back(q);

                cavs.push_back(std::move(c));
            }
        }
    }

    if (cavs.empty())
        return left;

    std::stable_sort(cavs.begin(), cavs.end(), [](const Cav& a, const Cav& b) {
        return a.poly.area > b.poly.area;
    });
    std::vector<usize> order = left;
    std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
    std::vector<usize> rest;
    const f32 TWO_PI = 6.28318530718f;
    const int NROT = 36;
    const int G = 24;

    for (usize g : order) {
        const Polygon& shp = *env.part(g).collision_shape;
        bool done = false;

        for (Cav& cv : cavs) {
            if (done)
                break;

            if (shp.area >= cv.poly.area)
                continue;

            for (int r = 0; r < NROT && !done; ++r) {
                f32 ang = TWO_PI * (f32)r / (f32)NROT;

                if (env.part(g).allowed_rotation.kind != RotationKind::Continuous) {
                    const std::vector<f32>& d = env.part(g).allowed_rotation.discrete;

                    if (env.part(g).allowed_rotation.kind == RotationKind::None) {
                        if (r)
                            break;

                        ang = 0.0f;
                    } else {
                        if ((usize)r >= d.size())
                            break;

                        ang = d[(usize)r];
                    }
                }

                Polygon srot = shp.transform_clone(RigidTransform(ang, 0.0f, 0.0f).compose());

                if (srot.bbox.width() > cv.poly.bbox.width() ||
                    srot.bbox.height() > cv.poly.bbox.height())
                    continue;

                f32 sx = cv.poly.bbox.width() - srot.bbox.width();
                f32 sy = cv.poly.bbox.height() - srot.bbox.height();

                for (int iy = 0; iy <= G && !done; ++iy)
                    for (int ix = 0; ix <= G && !done; ++ix) {
                        f32 tx = cv.poly.bbox.x_min - srot.bbox.x_min + sx * (f32)ix / (f32)G;
                        f32 ty = cv.poly.bbox.y_min - srot.bbox.y_min + sy * (f32)iy / (f32)G;
                        Polygon cand =
                            srot.transform_clone(AffineTransform::from_translation(tx, ty));
                        bool ok = true;

                        for (const Point& v : cand.vertices)
                            if (!collides(cv.poly, v)) {
                                ok = false;
                                break;
                            }

                        if (!ok)
                            continue;

                        for (usize a = 0; a < cand.n_vertices() && ok; ++a)
                            for (usize b = 0; b < cv.poly.n_vertices(); ++b)
                                if (collides(cand.edge(a), cv.poly.edge(b))) {
                                    ok = false;
                                    break;
                                }

                        if (!ok)
                            continue;

                        for (const Polygon& o : cv.occ)
                            if (bbox_overlap(o.bbox, cand.bbox) && brute_overlap(cand, o)) {
                                ok = false;
                                break;
                            }

                        if (!ok)
                            continue;

                        sheets[cv.sheet].parts.push_back(
                            {g, RigidTransform(ang, tx, ty), cand.vertices}
                        );
                        cv.occ.push_back(std::move(cand));
                        done = true;
                    }
            }
        }

        if (!done)
            rest.push_back(g);
    }

    return rest;
}

// ---- the rest of a sheet
// Packs the parts of one sheet into the smallest rectangle at its origin: tries lower heights, the
// part of the sheet above as a keep-out, and keeps the least width x height.
inline GfSheet gf_remnant(const GfEnv& env, const GfSheet& sh, uint64_t seed) {
    if (sh.parts.empty() || env.out_of_time())
        return sh;

    const GfSlot& stock = env.slots[(usize)sh.slot];
    auto bbox_of = [](const std::vector<GfPlaced>& ps) {
        f32 x = 0.0f;
        f32 y = 0.0f;

        for (const GfPlaced& p : ps)
            for (const Point& v : p.verts) {
                x = max_f(x, v.x);
                y = max_f(y, v.y);
            }

        return std::make_pair(x, y);
    };
    auto [x0, y0] = bbox_of(sh.parts);
    double best = (double)x0 * (double)y0;
    GfSheet out = sh;
    std::vector<usize> ids;
    double A = 0.0;
    f32 hmin = 0.0f;

    for (const GfPlaced& p : sh.parts) {
        ids.push_back(p.gid);
        A += env.area[p.gid];
        hmin = max_f(hmin, min_bounding_height(*env.part(p.gid).collision_shape, 90));
    }

    const double fr[] = {0.875,
        0.75,
        0.625,
        0.5,
        0.4375,
        0.375,
        0.3125,
        0.25,
        0.1875,
        0.125};
    int k = 0;

    for (double f : fr) {
        if (env.out_of_time())
            break;

        f32 h = (f32)(f * stock.H);

        if (h < hmin * 1.001f || (double)h * stock.W < A)
            continue;

        if ((double)h * std::max((double)hmin, A / (double)h) >= best)
            continue;

        ++k;
        std::vector<std::pair<Part, usize>> sub = subset_items(*env.parts, ids);
        std::vector<Polygon> holes = stock.holes;

        try {
            holes.push_back(
                Polygon::create(
                    {Point(-1.0f, h),
                        Point(stock.W + 1.0f, h),
                        Point(stock.W + 1.0f, stock.H + 1.0f),
                        Point(-1.0f, stock.H + 1.0f)}
                )
            );
        } catch (...) {
            continue;
        }

        StripResult strip;

        try {
            strip = run_strip(
                sub,
                *env.engine,
                stock.H,
                stock.W,
                env.pack_budget(0.35),
                seed + 31ull * (uint64_t)k,
                2,
                &holes,
                nullptr
            );
        }
        // a part does not fit the band at its allowed angles
        catch (const std::exception&) {
            break;
        }

        if (!strip.fits)
            break; // a lower band will not fit either

        Layout live = Layout::from_snapshot(strip.sol.layout_snapshot);
        compact_left(
            live,
            stock.W,
            stock.H,
            &holes
        );
        std::vector<GfPlaced> ps;
        live.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            ps.push_back({ids[pi.part_id], pi.d_transf, pi.shape->vertices});
        });

        if (ps.size() != ids.size())
            continue;

        ps = gf_clean(
            env,
            stock,
            std::move(ps), {}
        );

        if (ps.size() != ids.size())
            continue;

        auto [x, y] = bbox_of(ps);

        if ((double)x * (double)y < best) {
            best = (double)x * (double)y;
            out.parts = std::move(ps);
        }
    }

    return out;
}

// ---------------------------------------------------------------------------------------------- one chain
inline GfLayout gf_chain(
    const GfEnv& env,
    const GfPartition& partition,
    uint64_t seed,
    int chain_id
) {
    GfLayout chain_layout;
    const usize N = env.parts->size();
    const bool verbose = gf_verbose();
    std::vector<char> used_slot(env.slots.size(), 0);
    auto take_slot = [&](int type) -> int {
        for (usize s = 0; s < env.slots.size(); ++s)
            if (!used_slot[s] && env.slots[s].type == type) {
                used_slot[s] = 1;
                return (int)s;
            }

        return -1;
    };

    struct WS {
        GfSheet sh;
        std::vector<usize> plates;
        std::vector<usize> longs;
        double plate_area = 0.0;
    };

    std::vector<WS> ws;
    std::vector<char> in_group(N, 0);

    for (const GfGroup& g : partition.groups) {
        WS w;
        w.sh.slot = take_slot(g.type);

        if (w.sh.slot < 0)
            continue;

        for (usize j = 0; j < env.plates.size(); ++j)
            if (g.mask >> j & 1u) {
                w.plates.push_back(env.plates[j]);
                in_group[env.plates[j]] = 1;
                w.plate_area += env.area[env.plates[j]];
            }

        ws.push_back(std::move(w));
    }

    for (int t : partition.extra_types) {
        WS w;
        w.sh.slot = take_slot(t);

        if (w.sh.slot >= 0)
            ws.push_back(std::move(w));
    }

    // tightest first (plate area / usable), then by slot index
    std::stable_sort(ws.begin(), ws.end(), [&](const WS& a, const WS& b) {
        double fa = a.plate_area / env.slots[(usize)a.sh.slot].usable;
        double fb = b.plate_area / env.slots[(usize)b.sh.slot].usable;
        if (fa != fb)
            return fa > fb;
        return a.sh.slot < b.sh.slot;
    });
    // pool = every part not in a group that fits at least one sheet type
    std::vector<char> in_pool(N, 0);

    for (usize g = 0; g < N; ++g) {
        if (in_group[g])
            continue;

        bool any = false;

        for (int t = 0; t < env.n_types; ++t)
            if (env.fits[(usize)t][g]) {
                any = true;
                break;
            }

        if (any)
            in_pool[g] = 1;
        else
            chain_layout.unplaced.push_back(g);
    }
    // long parts -> sheets, longest first, worst-fit by free area, area <= 0.6 x free, must fit the
    // sheet
    {
        std::vector<usize> longs;

        for (usize g = 0; g < N; ++g)
            if (in_pool[g] && env.is_long[g])
                longs.push_back(g);

        std::stable_sort(longs.begin(), longs.end(), [&](usize a, usize b) {
            return env.part(a).collision_shape->diameter > env.part(b).collision_shape->diameter;
        });
        std::vector<double> fr(ws.size());

        for (usize i = 0; i < ws.size(); ++i)
            fr[i] = env.slots[(usize)ws[i].sh.slot].usable - ws[i].plate_area;

        for (usize g : longs) {
            int bi = -1;

            for (usize i = 0; i < ws.size(); ++i) {
                if (!env.fits[(usize)env.slots[(usize)ws[i].sh.slot].type][g])
                    continue;

                if (env.area[g] > 0.6 * fr[i])
                    continue;

                if (bi < 0 || fr[i] > fr[(usize)bi])
                    bi = (int)i;
            }

            if (bi >= 0) {
                ws[(usize)bi].longs.push_back(g);
                fr[(usize)bi] -= env.area[g];
            }
        }
    }

    std::vector<char> mand(N, 0);
    std::vector<usize> carried;
    std::vector<char> released(N, 0);
    auto pool_list = [&]() {
        std::vector<usize> v;

        for (usize g = 0; g < N; ++g)
            if (in_pool[g])
                v.push_back(g);

        return v;
    };
    auto commit = [&](WS& w, const std::vector<GfPlaced>& ps) {
        for (const GfPlaced& p : ps) {
            in_pool[p.gid] = 0;
            w.sh.parts.push_back(p);
        }
    };

    for (usize wi = 0; wi < ws.size(); ++wi) {
        if (env.out_of_time())
            break;

        WS& w = ws[wi];
        const GfSlot& stock = env.slots[(usize)w.sh.slot];
        uint64_t sd = seed + 7919ull * (uint64_t)(wi + 1);
        // offer: plates (mandatory) + assigned / carried long parts + small parts by area to the
        // target
        std::vector<usize> offer = w.plates;
        double acc = w.plate_area;
        std::fill(mand.begin(), mand.end(), 0);

        for (usize g : w.plates)
            mand[g] = 1;

        std::set<usize> offered(offer.begin(), offer.end());
        auto add = [&](usize g) {
            if (!in_pool[g] || offered.count(g) || !env.fits[(usize)stock.type][g])
                return false;

            offer.push_back(g);
            offered.insert(g);
            acc += env.area[g];

            return true;
        };

        for (usize g : w.longs)
            add(g);

        for (usize g : carried)
            if (acc + env.area[g] <= env.target * stock.usable)
                add(g);

        int n_small = 0;
        std::vector<usize> pl = pool_list();
        std::stable_sort(pl.begin(), pl.end(), [&](usize a, usize b) {
            return env.area[a] > env.area[b];
        });

        for (usize g : pl) {
            if (n_small >= env.knap_max)
                break;

            if (env.is_long[g] || offered.count(g))
                continue;

            if (acc + env.area[g] <= env.target * stock.usable && add(g))
                ++n_small;
        }

        g_prio_retries_tl = env.prio_retries;
        std::vector<GfPlaced> got = gf_pack(
            env,
            w.sh.slot,
            offer,
            &mand, {},
            env.pack_budget(1.0),
            sd,
            true
        );
        int miss = 0;

        for (usize g : w.plates) {
            bool f = false;

            for (GfPlaced& p : got)
                if (p.gid == g) {
                    f = true;
                    break;
                }

            if (!f)
                ++miss;
        }

        if (miss > 0 && !env.out_of_time()) {
            // plates + long parts only (the robust floor of the prototype's pack_plates)
            std::vector<usize> o2 = w.plates;

            for (usize g : w.longs)
                if (in_pool[g] && env.fits[(usize)stock.type][g])
                    o2.push_back(g);

            std::vector<GfPlaced> g2 = gf_pack(
                env,
                w.sh.slot,
                o2,
                &mand, {},
                env.pack_budget(1.0),
                sd + 1,
                true
            );
            int miss2 = 0;

            for (usize g : w.plates) {
                bool f = false;

                for (GfPlaced& p : g2)
                    if (p.gid == g) {
                        f = true;
                        break;
                    }

                if (!f)
                    ++miss2;
            }

            if (miss2 < miss) {
                got = std::move(g2);
                miss = miss2;
            }
        }

        // plates that did not land go back to the pool as ordinary parts
        for (usize g : w.plates)
            in_pool[g] = 1;

        commit(w, got);

        // long parts assigned to a finished sheet but not placed: carry them to the next sheet's
        // joint pack
        for (usize g : w.longs)
            released[g] = 1;

        carried.clear();

        for (usize g = 0; g < N; ++g)
            if (in_pool[g] && env.is_long[g] && released[g])
                carried.push_back(g);

        std::stable_sort(carried.begin(), carried.end(), [&](usize a, usize b) {
            return env.area[a] > env.area[b];
        });
        double area_now = gf_area_of(env, w.sh);

        // insertion of the remaining (non-long) parts into the frozen layout
        if (!env.out_of_time()) {
            double free = stock.usable - area_now;
            std::vector<usize> ins;

            for (usize g : pool_list())
                if (env.fits[(usize)stock.type][g] && env.area[g] <= free)
                    ins.push_back(g);

            std::stable_sort(ins.begin(), ins.end(), [&](usize a, usize b) {
                return env.area[a] > env.area[b];
            });

            if (ins.size() > 40)
                ins.resize(40);

            if (!ins.empty()) {
                std::vector<Polygon> frozen = gf_polys(w.sh.parts);
                g_prio_retries_tl = 1;
                std::vector<GfPlaced> add2 = gf_pack(
                    env,
                    w.sh.slot,
                    ins,
                    nullptr,
                    frozen,
                    env.pack_budget(0.5),
                    sd + 2,
                    true
                );
                commit(w, add2);
            }
        }

        if (verbose)
            std::cerr << "[fm3] chain " << chain_id << " sheet " << wi << " (slot " << w.sh.slot
                      << "): plates " << w.plates.size() << " (" << std::fixed
                      << std::setprecision(1) << 100.0 * w.plate_area / stock.usable
                      << "%) + offered " << offer.size() << " -> kept " << w.sh.parts.size()
                      << ", missing plates " << miss << ", util " << std::fixed
                      << std::setprecision(1) << 100.0 * gf_area_of(env, w.sh) / stock.usable
                      << "%, pool " << pool_list().size() << "\n";
    }

    // leftover repack: every current part mandatory + leftovers normal, most free sheet first
    std::vector<usize> left = pool_list();

    if (!left.empty() && !env.out_of_time()) {
        std::vector<usize> order(ws.size());

        for (usize i = 0; i < ws.size(); ++i)
            order[i] = i;

        std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
            return env.slots[(usize)ws[a].sh.slot].usable - gf_area_of(env, ws[a].sh) >
                   env.slots[(usize)ws[b].sh.slot].usable - gf_area_of(env, ws[b].sh);
        });

        for (usize oi : order) {
            left = pool_list();

            if (left.empty() || env.out_of_time())
                break;

            WS& w = ws[oi];
            const GfSlot& stock = env.slots[(usize)w.sh.slot];
            double free = stock.usable - gf_area_of(env, w.sh);
            std::vector<usize> cand;

            for (usize g : left)
                if (env.fits[(usize)stock.type][g] && env.area[g] <= free)
                    cand.push_back(g);

            if (cand.empty())
                continue;

            std::fill(mand.begin(), mand.end(), 0);
            std::vector<usize> offer;

            for (const GfPlaced& p : w.sh.parts) {
                offer.push_back(p.gid);
                mand[p.gid] = 1;
            }

            offer.insert(offer.end(), cand.begin(), cand.end());
            g_prio_retries_tl = 1;
            std::vector<GfPlaced> got = gf_pack(
                env,
                w.sh.slot,
                offer,
                &mand, {},
                env.pack_budget(1.0),
                seed + 104729ull * (oi + 1),
                true
            );
            bool all_cur = true;

            for (const GfPlaced& p : w.sh.parts) {
                bool f = false;

                for (GfPlaced& q : got)
                    if (q.gid == p.gid) {
                        f = true;
                        break;
                    }

                if (!f) {
                    all_cur = false;
                    break;
                }
            }

            double a_new = 0.0;

            for (GfPlaced& q : got)
                a_new += env.area[q.gid];

            if (all_cur && a_new > gf_area_of(env, w.sh) + 1e-9) {
                w.sh.parts = got;

                for (GfPlaced& q : got)
                    in_pool[q.gid] = 0;

                if (verbose)
                    std::cerr << "[fm3] chain " << chain_id << " repack sheet slot " << w.sh.slot
                              << ": now " << got.size() << " parts, util " << std::fixed
                              << std::setprecision(1) << 100.0 * a_new / stock.usable << "%\n";
            }
        }
    }

    std::vector<GfSheet> sheets;

    for (WS& w : ws)
        if (!w.sh.parts.empty())
            sheets.push_back(std::move(w.sh));
        else
            used_slot[(usize)w.sh.slot] = 0;

    left = pool_list();

    // part-in-hole seating of the leftovers
    if (!left.empty()) {
        std::vector<usize> rest = gf_seat_in_holes(env, sheets, left);

        for (usize g : left)
            in_pool[g] = 0;

        for (usize g : rest)
            in_pool[g] = 1;

        left = rest;
    }

    // leftovers -> further sheets (greedy strip-and-cut over the unused slots, smallest that holds
    // them first)
    if (!left.empty()) {
        std::vector<int> unused;

        for (usize s = 0; s < env.slots.size(); ++s)
            if (!used_slot[s])
                unused.push_back((int)s);

        double la = 0.0;

        for (usize g : left)
            la += env.area[g];

        std::stable_sort(unused.begin(), unused.end(), [&](int a, int b) {
            bool ha = env.slots[(usize)a].usable >= 1.15 * la;
            bool hb = env.slots[(usize)b].usable >= 1.15 * la;
            if (ha != hb)
                return ha;
            if (ha)
                return env.slots[(usize)a].usable < env.slots[(usize)b].usable;
            return env.slots[(usize)a].usable > env.slots[(usize)b].usable;
        });

        if (!unused.empty() && !env.out_of_time()) {
            SheetDims dims;
            std::vector<std::vector<Polygon>> hs;
            bool any_h = false;

            for (int s : unused) {
                dims.push_back({env.slots[(usize)s].W, env.slots[(usize)s].H});
                hs.push_back(env.slots[(usize)s].holes);
                any_h |= !env.slots[(usize)s].holes.empty();
            }

            if (!any_h)
                hs.clear();

            std::vector<usize> fit_any;

            for (usize g : left) {
                bool f = false;

                for (int s : unused)
                    if (env.fits[(usize)env.slots[(usize)s].type][g]) {
                        f = true;
                        break;
                    }

                if (f)
                    fit_any.push_back(g);
            }

            std::vector<std::pair<Part, usize>> sub = subset_items(*env.parts, fit_any);
            Sheets r = greedy_fill(
                sub,
                *env.engine,
                dims[0].first,
                dims[0].second,
                env.pack_budget(1.0), (int)unused.size(),
                hs,
                seed + 17ull,
                false,
                &dims
            );
            std::map<int, usize> at;

            for (SheetPlacement& pl : r.placements) {
                if (pl.sheet < 0 || pl.sheet >= (int)unused.size() || pl.color_id >= fit_any.size())
                    continue;

                int slot = unused[(usize)pl.sheet];

                if (!at.count(slot)) {
                    at[slot] = sheets.size();
                    GfSheet s;
                    s.slot = slot;
                    sheets.push_back(std::move(s));
                }

                sheets[at[slot]].parts.push_back({fit_any[pl.color_id], pl.d_transf, pl.verts});
            }

            for (auto& [slot, idx] : at) {
                std::vector<GfPlaced> c = gf_clean(
                    env,
                    env.slots[(usize)slot],
                    std::move(sheets[idx].parts), {}
                );
                sheets[idx].parts = std::move(c);

                for (GfPlaced& p : sheets[idx].parts)
                    in_pool[p.gid] = 0;
            }
        }

        left = pool_list();
    }

    // remnant: least-filled sheet -> minimal bounding rectangle of its used region
    if (!sheets.empty() && !env.out_of_time() && gf_env_i("NP_FM3_REMNANT", 1) != 0) {
        usize li = 0;
        double lf = 2.0;

        for (usize i = 0; i < sheets.size(); ++i) {
            double f = gf_area_of(env, sheets[i]) / env.slots[(usize)sheets[i].slot].usable;

            if (f < lf) {
                lf = f;
                li = i;
            }
        }

        sheets[li] = gf_remnant(env, sheets[li], seed + 3ull);
    }

    // Same-type sheets are interchangeable (same size, same keep-outs): renumber each type's sheets
    // onto its lowest slot indices, fullest first, so the output has no empty sheet in between and
    // the remnant is last.
    for (int t = 0; t < env.n_types; ++t) {
        std::vector<usize> idx;
        std::vector<int> slots_t;

        for (usize i = 0; i < sheets.size(); ++i)
            if (env.slots[(usize)sheets[i].slot].type == t)
                idx.push_back(i);

        for (usize sl = 0; sl < env.slots.size() && slots_t.size() < idx.size(); ++sl)
            if (env.slots[sl].type == t)
                slots_t.push_back((int)sl);

        std::stable_sort(idx.begin(), idx.end(), [&](usize a, usize b) {
            return gf_area_of(env, sheets[a]) > gf_area_of(env, sheets[b]);
        });

        for (usize q = 0; q < idx.size(); ++q)
            sheets[idx[q]].slot = slots_t[q];
    }

    std::stable_sort(sheets.begin(), sheets.end(), [](const GfSheet& a, const GfSheet& b) {
        return a.slot < b.slot;
    });
    chain_layout.sheets = std::move(sheets);

    for (usize g : left)
        chain_layout.unplaced.push_back(g);

    std::sort(chain_layout.unplaced.begin(), chain_layout.unplaced.end());
    chain_layout.valid = true;

    return chain_layout;
}

// ---------------------------------------------------------------------------------------------- portfolio
struct GfRank {
    int unplaced = 0;
    int sheets = 0;
    double used_area = 0.0;
    double min_fill = 0.0;
};

inline bool gf_rank_better(const GfRank& a, const GfRank& b) {
    if (a.unplaced != b.unplaced)
        return a.unplaced < b.unplaced;

    if (a.sheets != b.sheets)
        return a.sheets < b.sheets;

    if (std::fabs(a.used_area - b.used_area) > 1e-6 * std::max(1.0, b.used_area))
        return a.used_area < b.used_area;

    return a.min_fill < b.min_fill - 1e-9 * std::max(1.0, b.min_fill);
}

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

// Entry point. `slots_in` = every sheet the job may use (size + sheet-local keep-outs).
// `baseline(budget)` runs the
// plain fit 2 / fit 0 solve with that budget (called on this thread with all n_threads workers);
// `defects` = the C ABI's exact final verification (overlap pairs + out-of-bounds) of a candidate
// in this part index space.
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
    const double t0 = now_seconds();
    const bool verbose = gf_verbose();
    n_threads = std::max(1, n_threads);
    GfEnv env;
    env.parts = &parts;
    env.engine = &engine;
    env.iter = iter_mode;
    env.part_holes = part_holes;
    env.shrink = shrink;
    const usize N = parts.size();

    // slots and types (identical size + identical keep-outs => same type)
    for (usize s = 0; s < slot_dims.size(); ++s) {
        GfSlot stock;
        stock.W = slot_dims[s].first;
        stock.H = slot_dims[s].second;

        if (s < slot_holes.size())
            stock.holes = slot_holes[s];

        double ha = 0.0;

        for (const Polygon& h : stock.holes)
            ha += h.area;

        stock.usable = std::max(0.05 * (double)stock.W * stock.H, (double)stock.W * stock.H - ha);
        stock.type = -1;

        for (usize r = 0; r < env.type_rep.size() && stock.type < 0; ++r) {
            const GfSlot& Q = env.slots[(usize)env.type_rep[r]];

            if (std::fabs(Q.W - stock.W) > 1e-4f || std::fabs(Q.H - stock.H) > 1e-4f ||
                Q.holes.size() != stock.holes.size())
                continue;

            bool same = true;

            for (usize i = 0; i < stock.holes.size() && same; ++i) {
                if (Q.holes[i].n_vertices() != stock.holes[i].n_vertices()) {
                    same = false;
                    break;
                }

                for (usize k = 0; k < stock.holes[i].n_vertices(); ++k)
                    if (!(Q.holes[i].vertices[k] == stock.holes[i].vertices[k])) {
                        same = false;
                        break;
                    }
            }

            if (same)
                stock.type = (int)r;
        }

        if (stock.type < 0) {
            stock.type = (int)env.type_rep.size();
            env.type_rep.push_back((int)s);
            env.type_count.push_back(0);
        }

        env.type_count[(usize)stock.type]++;
        env.slots.push_back(std::move(stock));
    }

    env.n_types = (int)env.type_rep.size();
    env.area.resize(N);

    for (usize g = 0; g < N; ++g) {
        env.area[g] = parts[g].first.area();
        env.total_area += env.area[g];
    }

    env.fits.assign((usize)env.n_types, std::vector<char>(N, 0));

    for (int t = 0; t < env.n_types; ++t) {
        const GfSlot& stock = env.slots[(usize)env.type_rep[(usize)t]];

        for (usize g = 0; g < N; ++g)
            env.fits[(usize)t][g] =
                (parts[g].first.collision_shape && env.area[g] <= stock.usable &&
                    fits_column(parts[g].first, stock.W, stock.H))
                    ? 1
                    : 0;
    }

    // budget: in iteration mode every joint pack gets the caller's iteration budget (a fit-1 call's
    // worth); in time mode the caller's seconds are the WHOLE run (deadline), split over the
    // expected number of packs.
    double max_usable = 0.0;
    f32 max_dim = 0.0f;

    for (const GfSlot& stock : env.slots) {
        max_usable = std::max(max_usable, stock.usable);
        max_dim = max_f(max_dim, max_f(stock.W, stock.H));
    }

    const int k_lb = std::max(1, (int)std::ceil(env.total_area / max_usable - 1e-9));
    // The seconds are shared: NP_FM3_CHAIN_FRAC (0.5) for the chains when a baseline member
    // follows, the rest for the baseline. g_time_limit_at stops every strip run at the end of its
    // phase, retries too; without both a request of 10 s took 22 s.
    const double chain_secs =
        budget * (baseline && gf_env_i("NP_FM3_BASELINE", 1) != 0
                         ? std::min(1.0, std::max(0.05, gf_env_d("NP_FM3_CHAIN_FRAC", 0.5)))
                         : 1.0);

    if (iter_mode)
        env.B = budget * gf_env_d("NP_FM3_PACK_FRAC", 1.0);
    else {
        env.deadline = t0 + chain_secs;
        env.B = chain_secs / (double)(3 * k_lb + 10);
        g_time_limit_at.store(env.deadline);
    }

    env.prio_retries = std::max(0, gf_env_i("NP_FM3_PRIO_RETRIES", 2));
    env.target = gf_env_d("NP_FM3_TARGET", 0.90);
    env.knap_max = std::max(1, gf_env_i("NP_FM3_KNAP_MAX", 24));
    // classes
    const double plate_frac = gf_env_d("NP_FM3_PLATE_FRAC", 0.05);
    const int group_max = std::max(0, std::min(24, gf_env_i("NP_FM3_GROUP_MAX", 24)));
    env.long_thr = (f32)(gf_env_d("NP_FM3_LONG_FRAC", 0.33) * (double)max_dim);
    std::vector<usize> by_area(N);

    for (usize g = 0; g < N; ++g)
        by_area[g] = g;

    std::stable_sort(by_area.begin(), by_area.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
    env.is_plate.assign(N, 0);
    env.is_long.assign(N, 0);

    for (usize g : by_area)
        if (env.area[g] >= plate_frac * max_usable && (int)env.plates.size() < group_max) {
            env.plates.push_back(g);
            env.is_plate[g] = 1;
        }

    for (usize g = 0; g < N; ++g)
        if (!env.is_plate[g] && parts[g].first.collision_shape &&
            parts[g].first.collision_shape->diameter >= env.long_thr)
            env.is_long[g] = 1;

    int n_long = 0;

    for (usize g = 0; g < N; ++g)
        n_long += env.is_long[g];

    // a. group tests (shared, parallel)
    GfTests tests = gf_group_tests(env, n_threads, seed);
    const double t_tests = now_seconds() - t0;
    // b. covers
    const int n_chains = std::max(1, gf_env_i("NP_FM3_CHAINS", std::max(1, n_threads - 1)));
    std::vector<GfPartition> parts_pool = gf_covers(
        env,
        tests, (int)env.slots.size(),
        n_chains,
        gf_env_d("NP_FM3_SLACK", 0.06)
    );

    if (parts_pool.empty()) {
        // no plate cover (no plates, or none fits): a single partition of filler-only sheets
        GfPartition p;
        std::vector<int> tb(env.n_types);

        for (int t = 0; t < env.n_types; ++t)
            tb[(usize)t] = t;

        std::stable_sort(tb.begin(), tb.end(), [&](int a, int b) {
            return env.slots[(usize)env.type_rep[(usize)a]].usable >
                   env.slots[(usize)env.type_rep[(usize)b]].usable;
        });
        double cap = 0.0;
        std::vector<int> u(env.n_types, 0);

        for (int t : tb)
            while (cap < env.total_area * 1.06 && u[(usize)t] < env.type_count[(usize)t]) {
                u[(usize)t]++;
                p.extra_types.push_back(t);
                cap += env.slots[(usize)env.type_rep[(usize)t]].usable;
            }

        parts_pool.push_back(p);
    }

    if (verbose) {
        std::cerr << "[fm3] " << N << " parts: plates " << env.plates.size() << ", long " << n_long
                  << ", slots " << env.slots.size() << ", types " << env.n_types << ", k_lb "
                  << k_lb << " | tests " << tests.n_tests << " LBF + " << tests.n_upgrades
                  << " upgraded, " << tests.n_feasible << " feasible"
                  << (tests.capped ? " [capped]" : "") << ", " << std::fixed << std::setprecision(1)
                  << t_tests << "s | " << parts_pool.size() << " cover(s):";

        for (const GfPartition& p : parts_pool)
            std::cerr << " [" << p.groups.size() << " groups + " << p.extra_types.size()
                      << " extra, nb " << p.nb << ", score " << std::defaultfloat
                      << std::setprecision(3) << p.score << "]";

        std::cerr << "\n";
    }

    // c-e. chains in parallel (one worker each)
    std::vector<GfLayout> chains((usize)n_chains);
    gf_parallel(n_threads, (usize)n_chains, [&](usize c) {
        const GfPartition& partition = parts_pool[c % parts_pool.size()];
        uint64_t sd = seed + 1000003ull * (uint64_t)(c / parts_pool.size()) + 7ull * (uint64_t)c;
        // A chain that fails is left out (valid stays false); the other chains and the plain run
        // still answer.
        try {
            chains[c] = gf_chain(
                env,
                partition,
                sd, (int)c
            );
            chains[c].tag = "chain" + std::to_string(c);
        } catch (const std::exception&) {
            chains[c] = GfLayout();
        }
    });
    auto dims_of = [&](int s) -> std::pair<f32, f32> {
        if (s >= 0 && s < (int)env.slots.size())
            return {env.slots[(usize)s].W, env.slots[(usize)s].H};

        return {env.slots.back().W, env.slots.back().H};
    };
    bool have = false;
    Sheets best;
    GfRank best_rank;
    std::string best_tag;

    for (GfLayout& chain_layout : chains) {
        if (!chain_layout.valid)
            continue;

        Sheets s = gf_to_sheets(env, chain_layout);
        int d;

        if (defects)
            d = defects(s);
        else
            d = 0;

        GfRank rk = gf_rank_sheets(
            s,
            N,
            env.area,
            dims_of
        );

        if (verbose) {
            std::cerr << "[fm3] " << chain_layout.tag.c_str() << ": " << rk.sheets
                      << " sheet(s), unplaced " << rk.unplaced << ", defects " << d << ", util";

            for (const GfSheet& sh : chain_layout.sheets)
                std::cerr << " " << std::fixed << std::setprecision(1)
                          << 100.0 * gf_area_of(env, sh) / env.slots[(usize)sh.slot].usable;

            std::cerr << "\n";
        }

        if (d > 0)
            continue;

        if (!have || gf_rank_better(rk, best_rank)) {
            best = std::move(s);
            best_rank = rk;
            best_tag = chain_layout.tag;
            have = true;
        }
    }

    const double t_chains = now_seconds() - t0;
    // f. baseline member: the plain fit 2 / fit 0 solve with every thread as workers, unless a
    // chain already sits on the area lower bound with nothing left over (nothing can beat it on the
    // sheet count).
    bool ran_base = false;
    GfRank base_rank;
    const bool want_base = gf_env_i("NP_FM3_BASELINE", 1) != 0 && baseline &&
                           (!have || best_rank.unplaced > 0 || best_rank.sheets > k_lb) &&
                           !g_cancel.load();

    if (want_base) {
        unsigned saved = g_n_workers;
        g_n_workers = (unsigned)n_threads;

        if (!iter_mode)
            g_time_limit_at.store(t0 + budget);

        Sheets b = baseline(iter_mode ? budget : std::max(0.05, t0 + budget - now_seconds()));
        g_n_workers = saved;
        ran_base = true;
        int d;

        if (defects)
            d = defects(b);
        else
            d = 0;

        base_rank = gf_rank_sheets(
            b,
            N,
            env.area,
            dims_of
        );

        if (d == 0 && (!have || gf_rank_better(base_rank, best_rank))) {
            best = std::move(b);
            best_rank = base_rank;
            best_tag = "baseline";
            have = true;
        }
    }

    if (!iter_mode)
        g_time_limit_at.store(0.0);

    if (!have) {
        best = Sheets();
        best.ok = false;
    }

    std::cerr << "[np] fit_mode 3: winner " << (have ? best_tag.c_str() : "none") << ": "
              << best_rank.sheets << " sheet(s), unplaced " << best_rank.unplaced << " | plates "
              << env.plates.size() << " long " << n_long << ", tests " << tests.n_tests << "+"
              << tests.n_upgrades << " (" << tests.n_feasible << " feasible), covers "
              << parts_pool.size() << ", chains " << n_chains << ", baseline "
              << (ran_base ? (base_rank.sheets
                                     ? (std::to_string(base_rank.sheets) + " sheet(s)").c_str()
                                     : "ran")
                           : "skipped")
              << " | " << std::fixed << std::setprecision(1) << now_seconds() - t0 << "s (tests "
              << std::fixed << std::setprecision(1) << t_tests << "s, chains " << std::fixed
              << std::setprecision(1) << t_chains << "s)\n";

    return best;
}

} // namespace nest_physics
