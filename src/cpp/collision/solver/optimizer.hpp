// Faithful C++ port of solver/src/optimizer/* (LBF builder, separator, explore, compress).
// The workers run in the WorkerPool below in place of rayon.
#pragma once
#include "config.hpp"
#include "evaluator.hpp"
#include "sampler.hpp"
#include "overlap.hpp"
#include "rng.hpp"
#include "util.hpp"
#include "../geometry/strip_packing.hpp"
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <utility>

namespace nest_physics {
using namespace nest_physics;

inline bool g_verbose = false;
// NP_EXPL_VERBOSE=1 (diagnostic only): per-relax / per-width / per-perturb trace of the exploration
// and compression loops on stderr. Pure printing — no RNG draw, no state change — so ON or OFF the
// layout is byte-identical. (g_verbose above stays the older one-line "[EXPL] feasible width"
// trace.)
inline bool g_expl_trace = false;
// NP_EXPL_TARGET=1: run_strip publishes the width it must reach (the sheet width) here for the
// duration of its optimize() calls; exploration then clamps a shrink that would overshoot it to
// exactly that width. thread_local (parallel multi-starts each run their own strip); 0 => no clamp
// (byte-identical).
inline bool g_expl_target_on = false;
inline thread_local f32 g_expl_target = 0.0f;
// NP_EXPL_STRIKES / NP_EXPL_NOIMPR: strike_limit / iter_no_imprv_limit of the strip-exploration
// separator (run_strip, fit 0/1). 0 => the defaults (3 / 200), byte-identical.
inline usize g_expl_strikes = 0, g_expl_noimpr = 0;
// Width of the sheet when the area of all parts fits it, else 0 (set by run_strip): as long as the
// strip is longer, the exploration shrinks it in coarse steps (exploration_phase), because the
// rounds are needed near the sheet width.
inline thread_local f32 g_coarse_above = 0.0f;
inline constexpr f32 COARSE_STEP = 0.02f;
// With a target width (g_expl_target): end the search as soon as a feasible layout is that narrow.
// Set by run_strip for the passes that only have to bring a nearly fitting layout onto its sheet.
inline thread_local bool g_stop_at_fit = false;

inline bool narrow_enough(f32 width) {
    return g_stop_at_fit && g_expl_target > 0.0f && width <= g_expl_target;
}

// ===================== InitialPlacer (lbf.rs) =====================
struct InitialPlacer {
    StripInstance instance;
    StripProblem prob;
    Rng rng;
    SampleConfig sample_config;

    f32 width_limit = 0.0f;

    InitialPlacer(StripInstance inst, Rng rng_, SampleConfig sc)
        : instance(inst), prob(inst), rng(rng_), sample_config(sc) {
        for (const auto& [part, qty] : instance.parts)
            width_limit += 2.0f * part.collision_shape->diameter * (f32)qty;

        f32 keepout_end = 0.0f; // right of every keep-out the strip is free over its whole height

        for (const Polygon& hole : instance.base_strip.holes)
            keepout_end = max_f(keepout_end, hole.bbox.x_max);

        width_limit = max_f(keepout_end + width_limit, 8.0f * prob.strip_width());
    }

    std::optional<Placement> find_placement(usize part_id) {
        const Part& part = instance.part(part_id);
        InitialEvaluator evaluator(prob.layout, part);
        auto [best, nevals] = search_placement(
            prob.layout,
            part,
            std::nullopt,
            evaluator,
            sample_config,
            rng
        );
        (void)nevals;

        if (best && best->second.kind == SampleKind::Clear)
            return Placement{part_id, best->first};

        return std::nullopt;
    }

    // Limit for the growth of the strip (lbf.rs): 2 x the sum of all diameters, here from the end
    // of the last keep-out. All parts fit side by side there, so a part that does not fit is taller
    // than the strip.
    void place_item(usize part_id) {
        while (true) {
            if (std::optional<Placement> p = find_placement(part_id)) {
                prob.place_item(*p);
                return;
            }

            // The last try is at the limit itself: a step past it would give up on a strip that is
            // still too narrow.
            if (!(prob.strip_width() < width_limit))
                throw std::runtime_error("initial placement: a part does not fit the strip height");

            prob.change_strip_width(min_f(prob.strip_width() * 1.2f, width_limit));
        }
    }

    InitialPlacer& construct() {
        usize n_parts = instance.parts.size();
        std::vector<usize> ids;

        for (usize i = 0; i < n_parts; ++i)
            ids.push_back(i);

        std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
            const Polygon& sa = *instance.part(a).collision_shape;
            const Polygon& sb = *instance.part(b).collision_shape;
            f32 ka = sa.surrogate_ref().convex_hull_area * sa.diameter;
            f32 kb = sb.surrogate_ref().convex_hull_area * sb.diameter;
            return ka > kb; // descending (Reverse)
        });
        std::vector<usize> order;

        for (usize id : ids)
            for (usize q = 0; q < prob.part_demand_qtys[id]; ++q)
                order.push_back(id);

        for (usize part_id : order)
            place_item(part_id);

        prob.fit_strip();

        return *this;
    }
};

// ===================== RelaxWorker (worker.rs) =====================
struct SepStats {
    usize total_moves = 0;
    usize total_evals = 0;

    SepStats& operator+=(const SepStats& o) {
        total_moves += o.total_moves;
        total_evals += o.total_evals;

        return *this;
    }
};

struct RelaxWorker {
    StripInstance instance;
    StripProblem prob;
    OverlapTracker ct;
    Rng rng;
    SampleConfig sample_config;
    Neighbours neighbours{}; // only memory that is used again for every part

    void load(const StripSolution& sol, const OverlapTracker& ct_) {
        prob.restore(sol);
        ct = ct_;
    }

    // Algorithm 5
    SepStats relax_parts() {
        std::vector<PartKey> candidates;
        const std::vector<char> with_loss = ct.parts_with_loss();
        prob.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (with_loss[ct.idx_of(pk)])
                candidates.push_back(pk);
        });
        rng.shuffle(candidates);

        SepStats stats;

        for (PartKey pk : candidates) {
            if (ct.has_loss(pk)) {
                usize part_id = prob.layout.placed_parts[pk].part_id;
                const Part& part = instance.part(part_id);
                RelaxEvaluator evaluator(
                    prob.layout,
                    part,
                    pk,
                    ct,
                    neighbours
                );
                auto [best, n_evals] = search_placement(
                    prob.layout,
                    part,
                    std::optional<PartKey>(pk),
                    evaluator,
                    sample_config,
                    rng
                );
                RigidTransform new_dt = best->first; // search always returns a sample
                relocate_part(pk, new_dt);
                NP_COUNT(moves);
                stats.total_moves += 1;
                stats.total_evals += n_evals;
            }
        }

        return stats;
    }

    PartKey relocate_part(PartKey pk, RigidTransform d_transf) {
        usize part_id = prob.layout.placed_parts[pk].part_id;
        prob.remove_item(pk);
        PartKey new_pk = prob.place_item(Placement{part_id, d_transf});
        ct.register_part_move(prob.layout, pk, new_pk);

        return new_pk;
    }
};

// Threads of one relaxer: 75 % of the cores (all of them would leave none for the host and slow
// each other down); a portfolio thread of fit_mode 3 has its own share. With an iteration budget
// the number of threads changes the time, never the result. NP_THREADS sets it (tests, shared
// machines).
inline unsigned worker_threads() {
    if (g_n_workers_tl > 0)
        return g_n_workers_tl;

    if (const char* e = std::getenv("NP_THREADS")) {
        const int v = std::atoi(e);

        if (v > 0)
            return (unsigned)v;
    }

    const unsigned cores = std::thread::hardware_concurrency();

    if (cores == 0)
        return 8u;

    return cores - cores / 4;
}

// ===================== WorkerPool =====================
// Runs the N workers of a round on threads that stay. Every worker has its own copy of the problem,
// and the choice of the best does not depend on their order, so the result is the same as one after
// another.
#ifdef OPENNEST_WEB
// The build for the documentation runs in a browser without threads: the same jobs, one after
// another.
struct WorkerPool {
    int n;

    WorkerPool(int n_, int) : n(n_) {
    }

    void run(std::function<void(int)> f) {
        for (int i = 0; i < n; ++i)
            f(i);
    }
};

void web_round(const StripProblem& problem, f32 overlap); // tools/web/collision_web.cpp
#else
// `n` jobs per batch on at most `max_threads` threads. The threads take the jobs one by one; which
// thread runs which job does not matter, so the result depends on `n` alone, never on the number of
// cores.
struct WorkerPool {
    int n;
    std::vector<std::thread> threads;
    std::mutex m;
    std::condition_variable cv;
    std::condition_variable cv_done;
    std::function<void(int)> job;
    int next = 0; // next job of the batch that no thread has taken
    int done = 0; // jobs of the batch that are finished
    bool stop = false;
    std::exception_ptr
        error; // first exception of a job, thrown again by run() on the caller's thread

    WorkerPool(int n_, int max_threads) : n(n_), next(n_), done(n_) {
        for (int i = 0; i < std::min(n, std::max(1, max_threads)); ++i)
            threads.emplace_back([this] {
                loop();
            });
    }

    ~WorkerPool() {
        {
            std::unique_lock<std::mutex> l(m);
            stop = true;
        }
        cv.notify_all();

        for (std::thread& t : threads)
            if (t.joinable())
                t.join();
    }

    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    void loop() {
        std::unique_lock<std::mutex> l(m);

        for (;;) {
            cv.wait(l, [&] {
                return stop || next < n;
            });

            if (stop)
                return;

            const int i = next++;
            l.unlock();
            std::exception_ptr failed;

            try {
                job(i);
            } catch (...) {
                failed = std::current_exception();
            }

            l.lock();

            if (failed && !error)
                error = failed;

            if (++done == n)
                cv_done.notify_one();
        }
    }

    void run(std::function<void(int)> f) {
        if (n <= 0)
            return;

        std::unique_lock<std::mutex> l(m);
        job = std::move(f);
        next = 0;
        done = 0;
        cv.notify_all();
        cv_done.wait(l, [&] {
            return done == n;
        });

        if (error)
            std::rethrow_exception(std::exchange(error, nullptr));
    }
};
#endif

// ===================== Relaxer (separator.rs) =====================
struct Relaxer {
    StripInstance instance;
    Rng rng;
    StripProblem prob;
    OverlapTracker ct;
    std::vector<RelaxWorker> workers;
    RelaxConfig config;
    std::unique_ptr<WorkerPool> pool;

    Relaxer(
        StripInstance inst,
        StripProblem prob_,
        Rng rng_,
        RelaxConfig cfg
    )
        : instance(inst), rng(rng_), prob(std::move(prob_)), ct(prob.layout), config(cfg) {
        for (usize i = 0; i < config.n_workers; ++i)
            workers.push_back(
                RelaxWorker{instance,
                    prob,
                    ct,
                    Rng(rng.next_u64()),
                    config.sample_config}
            );

        pool = std::make_unique<WorkerPool>((int)config.n_workers, (int)worker_threads());
    }

    // Algorithm 9
    std::pair<StripSolution, OverlapSnapshot> relax(
        const Terminator& term, SolutionListener& listener
    ) {
        std::pair<StripSolution, OverlapSnapshot> min_loss_sol{prob.save(), ct.save()};
        f32 min_loss = ct.get_total_loss();

        usize n_strikes = 0;
        bool relaxed = false;

        while (n_strikes < config.strike_limit && !term.kill() && !relaxed) {
            usize n_iter_no_improvement = 0;
            f32 initial_strike_loss = ct.get_total_loss();

            while (n_iter_no_improvement < config.iter_no_imprv_limit) {
                relax_round();
                f32 loss = ct.get_total_loss();

                if (loss == 0.0f) {
                    min_loss_sol = {prob.save(), ct.save()};
                    relaxed = true;
                    break;
                } else if (loss < min_loss) {
                    listener.report(ReportType::ExplImproving, prob.save(), instance);

                    if (loss < min_loss * 0.98f)
                        n_iter_no_improvement = 0;

                    min_loss_sol = {prob.save(), ct.save()};
                    min_loss = loss;
                } else {
                    n_iter_no_improvement += 1;
                }

                ct.update_gls_weights();

                if (g_iter_mode && term.kill())
                    break; // iteration mode: stop promptly at the budget
                // (Time mode keeps Rust fidelity: kill() is checked only in the OUTER loop; the
                // inner batch runs to iter_no_imprv_limit. The guarded break above is
                // iteration-mode only.)
            }

            if (relaxed)
                break;

            if (initial_strike_loss * 0.98f <= min_loss)
                n_strikes += 1;
            else
                n_strikes = 0;

            rollback(min_loss_sol.first, &min_loss_sol.second);

            if (g_expl_trace)
                std::cerr << "[TRACE] strike end W=" << std::fixed << std::setprecision(2)
                          << prob.strip_width() << " strikes=" << n_strikes
                          << " strike_start_loss=" << std::defaultfloat << std::setprecision(6)
                          << initial_strike_loss << " min_loss=" << std::defaultfloat
                          << std::setprecision(6) << min_loss
                          << " round=" << (unsigned long long)g_iter_count << "\n";
        }

        return min_loss_sol;
    }

    // Algorithm 10 (sequential best-of-N; see file header)
    SepStats relax_round() {
        NP_COUNT(rounds);
        // one relaxation round (the unit of iteration-based termination); thread_local => per-start
        // budget
        ++g_iter_count;
        g_iter_pub.fetch_add(
            1, std::memory_order_relaxed
        ); // global sum, host progress readout only

        // One worker needs no copy and no choice: it works on the master itself, with the same
        // result.
        if (workers.size() == 1) {
            RelaxWorker& w = workers[0];
            w.prob = std::move(prob);
            w.ct = std::move(ct);
            SepStats report = w.relax_parts();
            prob = std::move(w.prob);
            ct = std::move(w.ct);
#ifdef OPENNEST_WEB
            web_round(prob, ct.get_total_loss());
#endif
            return report;
        }

        StripSolution master_sol = prob.save();
        // Run the N independent workers in parallel (result-identical to serial best-of-N).
        std::vector<SepStats> per_worker(workers.size());
        pool->run([&](int i) {
            workers[i].load(master_sol, ct);
            per_worker[i] = workers[i].relax_parts();
        });
        SepStats report;

        for (SepStats& s : per_worker)
            report += s;

        f32 best_wl = std::numeric_limits<f32>::infinity();
        int best_i = 0;

        for (usize i = 0; i < workers.size(); ++i) {
            f32 wl = workers[i].ct.get_total_weighted_loss();

            if (wl < best_wl) {
                best_wl = wl;
                best_i = (int)i;
            }
        }

        StripSolution best_sol = workers[best_i].prob.save();
        prob.restore(best_sol);
        ct = workers[best_i].ct;

        return report;
    }

    void rollback(const StripSolution& sol, const OverlapSnapshot* ots) {
        prob.restore(sol);

        if (ots)
            ct.restore_but_keep_weights(*ots, prob.layout);
        else
            ct = OverlapTracker(prob.layout);
    }

    PartKey relocate_part(PartKey pk, RigidTransform d_transf) {
        usize part_id = prob.layout.placed_parts[pk].part_id;
        prob.remove_item(pk);
        PartKey new_pk = prob.place_item(Placement{part_id, d_transf});
        ct.register_part_move(prob.layout, pk, new_pk);

        return new_pk;
    }

    // new_holes: other keep-outs in the same step, null = as before. The short update below is
    // exact only when the holes taken away lie wholly beyond the new wall; for any other change
    // call rollback(sol, nullptr).
    void change_strip_width(
        f32 new_width, std::optional<f32> split_position,
        const std::vector<Polygon>* new_holes = nullptr
    ) {
        f32 split = split_position.value_or(prob.strip_width() / 2.0f);
        f32 delta = new_width - prob.strip_width();

        std::vector<std::pair<PartKey, RigidTransform>> to_shift;
        prob.layout.placed_parts.for_each([&](PartKey k, const PlacedPart& pi) {
            if (pi.shape->centroid().x > split)
                to_shift.emplace_back(k, pi.d_transf);
        });
        // Moves the parts without computing their losses: that is done once for all below.
        std::vector<std::pair<PartKey, PartKey>> remaps;
        remaps.reserve(to_shift.size());

        for (auto& [pik, dtransf] : to_shift) {
            AffineTransform existing = dtransf.compose();
            AffineTransform nt = existing.translate(delta, 0.0f);
            usize part_id = prob.layout.placed_parts[pik].part_id;
            prob.remove_item(pik);
            PartKey new_pk = prob.place_item(Placement{part_id, nt.decompose()});
            remaps.emplace_back(pik, new_pk);
        }

        if (new_holes)
            prob.strip.set_holes(*new_holes);

        prob.change_strip_width(new_width);
        // Incremental tracker rebuild: only shifted parts + wall-straddlers are re-queried;
        // unshifted pair/hole losses are bit-unchanged (see rebuild_after_width_change).
        ct.rebuild_after_width_change(prob.layout, remaps);
#if defined(VERIFY_INCREMENTAL)
        {
            OverlapTracker fresh(prob.layout);
            std::vector<PartKey> pks;
            prob.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
                pks.push_back(pk);
            });

            for (usize a = 0; a < pks.size(); ++a) {
                f32 ci = ct.get_container_loss(pks[a]), cf = fresh.get_container_loss(pks[a]);

                if (std::fabs(ci - cf) > 1e-4f * max_f(1.0f, cf))
                    std::cerr << "[VERIFY] container loss mismatch part " << a
                              << ": inc=" << std::defaultfloat << std::setprecision(6) << ci
                              << " fresh=" << std::defaultfloat << std::setprecision(6) << cf
                              << "\n";

                for (usize b = a + 1; b < pks.size(); ++b) {
                    f32 pi_ = ct.get_pair_loss(pks[a], pks[b]),
                        pf = fresh.get_pair_loss(pks[a], pks[b]);

                    if (std::fabs(pi_ - pf) > 1e-4f * max_f(1.0f, pf))
                        std::cerr << "[VERIFY] pair loss mismatch (" << a << "," << b
                                  << "): inc=" << std::defaultfloat << std::setprecision(6) << pi_
                                  << " fresh=" << std::defaultfloat << std::setprecision(6) << pf
                                  << "\n";
                }
            }
        }
#endif
        // A single worker is overwritten before it is read, so it needs only its new seed. The
        // random numbers stay the same.
        for (RelaxWorker& w : workers) {
            if (workers.size() == 1)
                w.rng = Rng(rng.next_u64());
            else
                w = RelaxWorker{instance,
                    prob,
                    ct,
                    Rng(rng.next_u64()),
                    config.sample_config};
        }
    }
};

// Diagnostic dump (g_expl_trace only): every part's (id, rotation deg, bbox) + every non-zero pair
// / container loss with its GLS weight. Read-only.
inline void trace_state(const char* tag, const Relaxer& r) {
    const Layout& l = r.prob.layout;
    std::vector<PartKey> pks;
    l.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
        pks.push_back(pk);
    });
    std::cerr << "[TRACE] " << tag << " W=" << std::fixed << std::setprecision(2)
              << r.prob.strip_width() << " round=" << (unsigned long long)g_iter_count
              << " loss=" << std::defaultfloat << std::setprecision(6) << r.ct.get_total_loss()
              << " wloss=" << std::defaultfloat << std::setprecision(6)
              << r.ct.get_total_weighted_loss() << " |";

    for (PartKey pk : pks) {
        const PlacedPart& pi = l.placed_parts[pk];
        f32 deg = normalize_rotation(pi.d_transf.rotation) * 180.0f / PI_F;
        std::cerr << " p" << pi.part_id << " r=" << std::fixed << std::setprecision(2) << deg
                  << " x[" << std::fixed << std::setprecision(1) << pi.shape->bbox.x_min << ","
                  << std::fixed << std::setprecision(1) << pi.shape->bbox.x_max << "] y["
                  << std::fixed << std::setprecision(1) << pi.shape->bbox.y_min << "," << std::fixed
                  << std::setprecision(1) << pi.shape->bbox.y_max << "]";
        f32 cl = r.ct.get_container_loss(pk);

        if (cl > 0.0f)
            std::cerr << " C(" << std::defaultfloat << std::setprecision(4) << cl << " w"
                      << std::defaultfloat << std::setprecision(3) << r.ct.get_container_weight(pk)
                      << ")";
    }

    for (usize a = 0; a < pks.size(); ++a)
        for (usize b = a + 1; b < pks.size(); ++b) {
            f32 pl = r.ct.get_pair_loss(pks[a], pks[b]);

            if (pl > 0.0f)
                std::cerr << " P(" << l.placed_parts[pks[a]].part_id << ","
                          << l.placed_parts[pks[b]].part_id << ")=" << std::defaultfloat
                          << std::setprecision(4) << pl << " w" << std::defaultfloat
                          << std::setprecision(3) << r.ct.get_pair_weight(pks[a], pks[b]);
        }

    std::cerr << "\n";
}

// ===================== parts_contained_in / disrupt (explore.rs) =====================
inline std::vector<PartKey> parts_contained_in(const Layout& layout, PartKey pk_c) {
    const PlacedPart& pi_c = layout.placed_parts[pk_c];
    ObstacleCollector collector;
    layout.engine_ref().collect_poly_collisions(*pi_c.shape, collector);
    std::vector<PartKey> out;
    collector.for_each([&](ObstacleKey, const ObstacleRef& he) {
        if (he.kind == ObstacleKind::PlacedPart && !(he.pk == pk_c)) {
            const Circle& poi = layout.placed_parts[he.pk].shape->poi;
            if (collides(*pi_c.shape, poi.center))
                out.push_back(he.pk);
        }
    });

    return out;
}

// The parts with the largest hulls: those that hold the first share (percentile of the config) of the
// hull area of all.
inline std::vector<PartKey> large_parts(const StripProblem& problem, f32 share) {
    std::vector<std::pair<f32, usize>> hulls; // area, copies
    f32 total = 0.0f;

    for (const std::pair<Part, usize>& entry : problem.instance.parts) {
        const f32 area = entry.first.collision_shape->surrogate_ref().convex_hull_area;
        hulls.emplace_back(area, entry.second);
        total += area * (f32)entry.second;
    }

    std::stable_sort(
        hulls.begin(), hulls.end(),
        [](const std::pair<f32, usize>& a, const std::pair<f32, usize>& b) {
            return a.first > b.first;
        }
    );
    f32 sum = 0.0f;
    f32 least = 0.0f;

    for (const std::pair<f32, usize>& hull : hulls) {
        sum += hull.first * (f32)hull.second;

        if (sum > total * share) {
            least = hull.first;
            break;
        }
    }

    std::vector<PartKey> large;
    problem.layout.placed_parts.for_each([&](PartKey pk, const PlacedPart& placed) {
        if (placed.shape->surrogate_ref().convex_hull_area >= least)
            large.push_back(pk);
    });

    return large;
}

// The other part of a swap: a large one that differs by 1 % in area and diameter, else any.
inline std::optional<PartKey> swap_partner(
    Relaxer& relaxer, const std::vector<PartKey>& large, PartKey first
) {
    const Layout& layout = relaxer.prob.layout;
    const Polygon& shape = *layout.placed_parts[first].shape;
    std::vector<PartKey> candidates;

    for (PartKey pk : large) {
        const Polygon& other = *layout.placed_parts[pk].shape;

        if (std::fabs(other.area - shape.area) > shape.area * 0.01f &&
            std::fabs(other.diameter - shape.diameter) > shape.diameter * 0.01f)
            candidates.push_back(pk);
    }

    if (candidates.empty())
        layout.placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (!(pk == first))
                candidates.push_back(pk);
        });

    if (candidates.empty())
        return std::nullopt;

    return relaxer.rng.choose(candidates);
}

// The parts within the outline of `host`, which came from `before`, go to where it was.
inline void send_contained_back(
    Relaxer& relaxer,
    PartKey host,
    const RigidTransform& before,
    const RigidTransform& now,
    PartKey partner
) {
    const AffineTransform way = now.compose().inverse().transform(before.compose());

    for (PartKey pk : parts_contained_in(relaxer.prob.layout, host)) {
        if (pk == partner)
            continue;

        const PlacedPart& placed = relaxer.prob.layout.placed_parts[pk];
        const RigidTransform place = placed.d_transf.compose().transform(way).decompose();
        relaxer.relocate_part(
            pk,
            convert_sample_to_closest_feasible(place, relaxer.prob.instance.part(placed.part_id))
        );
    }
}

inline void perturb_layout(Relaxer& relaxer, const ExplorationConfig& config) {
    if (relaxer.prob.layout.placed_parts.size() < 2)
        return;

    const std::vector<PartKey> large =
        large_parts(relaxer.prob, config.large_item_ch_area_cutoff_percentile);

    if (large.empty())
        return;

    const PartKey first = relaxer.rng.choose(large);
    const std::optional<PartKey> second = swap_partner(relaxer, large, first);

    if (!second)
        return;

    const PlacedPart& placed1 = relaxer.prob.layout.placed_parts[first];
    const PlacedPart& placed2 = relaxer.prob.layout.placed_parts[*second];

    if (g_expl_trace)
        std::cerr << "[TRACE] perturb swap p" << placed1.part_id << " <-> p" << placed2.part_id
                  << " (n_large=" << large.size() << ")\n";

    const RigidTransform before1 = placed1.d_transf;
    const RigidTransform before2 = placed2.d_transf;
    const RigidTransform now1 =
        convert_sample_to_closest_feasible(before2, relaxer.prob.instance.part(placed1.part_id));
    const RigidTransform now2 =
        convert_sample_to_closest_feasible(before1, relaxer.prob.instance.part(placed2.part_id));
    const PartKey new1 = relaxer.relocate_part(first, now1);
    const PartKey new2 = relaxer.relocate_part(*second, now2);
    send_contained_back(
        relaxer,
        new1,
        before1,
        now1,
        new2
    );
    send_contained_back(
        relaxer,
        new2,
        before2,
        now2,
        new1
    );
}

// ===================== conservative minimum strip width (sparrow PR #162) =====================
// NP_MIN_WIDTH_STOP (0 = off): a width below which no layout can exist; the search stops there.
//   1 = the larger of: total area / height; the narrowest width of any part with fixed angles that fits the height.
//   2 = also parts with any angle: least width over 3600 angles, less diameter * step / 2, so that no angle between them
//       is narrower.
// Holes are ignored and 1e-4 taken off, so the bound is never too large.
inline int g_min_width_stop = 0;

inline f32 strip_min_width_bound(const StripInstance& instance, f32 height) {
    if (!g_min_width_stop || !(height > 0.0f))
        return 0.0f;

    double area = 0.0;
    f32 part_lb = 0.0f;
    auto extent = [](const Polygon& p,
                      f32 a,
                      f32& w,
                      f32& h) {
        f32 c = std::cos(a);
        f32 s = std::sin(a);
        f32 x0 = F32_MAX;
        f32 x1 = -F32_MAX;
        f32 y0 = F32_MAX;
        f32 y1 = -F32_MAX;

        for (const Point& v : p.vertices) {
            f32 x = c * v.x - s * v.y;
            f32 y = s * v.x + c * v.y;
            x0 = min_f(x0, x);
            x1 = max_f(x1, x);
            y0 = min_f(y0, y);
            y1 = max_f(y1, y);
        }

        w = x1 - x0;
        h = y1 - y0;
    };

    for (const auto& [part, qty] : instance.parts) {
        const Polygon& cs = *part.collision_shape;
        area += (double)cs.area * (double)qty;

        if (qty == 0)
            continue;

        f32 best = F32_MAX;

        if (part.allowed_rotation.kind == RotationKind::Discrete ||
            part.allowed_rotation.kind == RotationKind::None) {
            std::vector<f32> angs;

            if (part.allowed_rotation.kind == RotationKind::None)
                angs = std::vector<f32>{0.0f};
            else
                angs = part.allowed_rotation.discrete;

            for (f32 a : angs) {
                f32 w;
                f32 h;
                extent(
                    cs,
                    a,
                    w,
                    h
                );

                if (h <= height * (1.0f + 1e-4f))
                    best = min_f(best, w);
            }
        } else if (g_min_width_stop >= 2) {
            const int N = 3600;
            const f32 step = 2.0f * PI_F / (f32)N;
            const f32 slack = cs.diameter * step * 0.5f;

            for (int k = 0; k < N; ++k) {
                f32 w;
                f32 h;
                extent(
                    cs,
                    step * (f32)k,
                    w,
                    h
                );

                if (h <= height * (1.0f + 1e-4f) + slack)
                    best = min_f(best, w - slack);
            }
        } else
            continue;

        if (best == F32_MAX)
            return F32_MAX; // no admissible orientation fits the strip height

        part_lb = max_f(part_lb, best);
    }

    f32 lb = max_f((f32)(area / (double)height), part_lb);

    return lb * (1.0f - 1e-4f);
}

// true => do not shrink to `next` (below the bound, or no actual reduction of `cur`)
inline bool min_width_stop(f32 next, f32 cur, f32 lb) {
    return g_min_width_stop && (next < lb || !(next < cur));
}

// ===================== exploration_phase (explore.rs : Algorithm 12) =====================
// One call of exploration_phase: a strip that gets narrower step by step.
class Exploration {
    static constexpr int MOST_HALVINGS = 6;

    const StripInstance& instance;
    Relaxer& relaxer;
    SolutionListener& listener;
    const Terminator& terminator;
    const ExplorationConfig& config;
    const f32 least_width; // no layout can be narrower, 0 when off
    f32 width;
    f32 best_width;
    // g_expl_bisect: the step grows after a success and is halved after a failure, up to
    // MOST_HALVINGS times from the best layout, before the layout is disturbed. Off: always
    // shrink_step.
    f32 step;
    int halvings = 0;
    // Above the width g_coarse_above: begin with a large step and halve it after every failure down
    // to the normal one. Dunnock (arXiv:2612.29492) goes from 4 % to 0.2 %; Umetani & Murakami
    // (arXiv:2104.04525) shrink 2 % on success. sparrow's 0.1 % is meant for runs of 20 minutes.
    bool coarse;
    std::vector<StripSolution> feasible;
    std::vector<std::pair<StripSolution, f32>> pool; // layouts with overlap, the least first

public:
    Exploration(
        const StripInstance& strip_instance,
        Relaxer& strip_relaxer,
        SolutionListener& solution_listener,
        const Terminator& end,
        const ExplorationConfig& exploration
    )
        : instance(strip_instance),
          relaxer(strip_relaxer),
          listener(solution_listener),
          terminator(end),
          config(exploration),
          least_width(strip_min_width_bound(strip_instance, strip_relaxer.prob.strip.fixed_height)),
          width(strip_relaxer.prob.strip_width()),
          best_width(width),
          step(exploration.shrink_step),
          coarse(g_coarse_above > 0.0f && width > g_coarse_above),
          feasible{strip_relaxer.prob.save()} {
        if (coarse)
            step = COARSE_STEP;
    }

    // All layouts without overlap, the narrowest last.
    std::vector<StripSolution> run() {
        listener.report(ReportType::ExplFeas, feasible[0], instance);

        while (!terminator.kill()) {
            const std::pair<StripSolution, OverlapSnapshot> found =
                relaxer.relax(terminator, listener);
            const f32 loss = found.second.get_total_loss();

            if (g_expl_trace)
                trace_state(loss == 0.0f ? "EXPL feasible" : "EXPL infeasible", relaxer);

            bool goes_on;

            if (loss == 0.0f)
                goes_on = after_success(found.first);
            else
                goes_on = after_failure(found.first, loss);

            if (!goes_on)
                break;
        }

        return std::move(feasible);
    }

private:
    bool after_success(const StripSolution& layout) {
        if (width < best_width)
            keep(layout);

        if (g_expl_bisect && !coarse) {
            step = std::min(config.shrink_step, step * 2.0f);
            halvings = 0;
        }

        if (narrow_enough(width))
            return false;

        if (coarse && width <= g_coarse_above)
            end_coarse_steps();

        f32 next = width * (1.0f - step);

        if (coarse)
            next = std::max(next, g_coarse_above);

        // NP_EXPL_TARGET: not past the width the caller needs (that of the sheet): one step beyond
        // it the search would fight a strip that is tighter than asked for.
        if (g_expl_target > 0.0f && width > g_expl_target && next < g_expl_target)
            next = g_expl_target;

        if (min_width_stop(next, width, least_width)) {
            if (g_expl_trace)
                std::cerr << "[TRACE] EXPL min-width stop: next " << std::fixed
                          << std::setprecision(3) << next << " lb " << least_width << "\n";

            return false;
        }

        shrink_to(next);
        pool.clear();

        return true;
    }

    void keep(const StripSolution& layout) {
        best_width = width;
        feasible.push_back(layout);
        listener.report(ReportType::ExplFeas, layout, instance);

        if (g_verbose)
            std::cerr << "[EXPL] feasible width " << std::fixed << std::setprecision(3) << width
                      << " dens " << std::setprecision(2) << relaxer.prob.density() * 100.0
                      << "%\n";
    }

    void shrink_to(f32 next) {
        relaxer.change_strip_width(next, std::nullopt);
        width = next;
    }

    void end_coarse_steps() {
        coarse = false;
        step = config.shrink_step;
    }

    bool after_failure(const StripSolution& layout, f32 loss) {
        listener.report(ReportType::ExplInfeas, layout, instance);
        const std::vector<std::pair<StripSolution, f32>>::iterator place = std::lower_bound(
            pool.begin(),
            pool.end(),
            loss, [](const std::pair<StripSolution, f32>& entry, f32 value) {
                return entry.second < value;
            }
        );
        pool.insert(place, {layout, loss});

        if (config.max_conseq_failed_attempts && pool.size() >= *config.max_conseq_failed_attempts)
            return false;

        if (coarse) {
            pool.clear();
            step *= 0.5f;

            if (step <= config.shrink_step)
                end_coarse_steps();

            return retry_from_best();
        }

        if (g_expl_bisect && halvings < MOST_HALVINGS) {
            halvings++;
            step *= 0.5f;

            return retry_from_best();
        }

        if (g_expl_bisect) {
            step = config.shrink_step;
            halvings = 0;
        }

        perturb_one_of_pool();

        return true;
    }

    // Nearer to the best width the search is more likely to end without overlap.
    bool retry_from_best() {
        relaxer.rollback(feasible.back(), nullptr);
        const f32 next = best_width * (1.0f - step);

        if (min_width_stop(next, best_width, least_width))
            return false;

        shrink_to(next);

        return true;
    }

    void perturb_one_of_pool() {
        const f32 sample = std::min(
            std::fabs(config.solution_pool_distribution_stddev * relaxer.rng.gen_normal()), 0.999f
        );
        relaxer.rollback(pool[(usize)(sample * (f32)pool.size())].first, nullptr);
        perturb_layout(relaxer, config);
    }
};

inline std::vector<StripSolution> exploration_phase(
    const StripInstance& instance,
    Relaxer& relaxer,
    SolutionListener& listener,
    const Terminator& term,
    const ExplorationConfig& config
) {
    return Exploration(
        instance,
        relaxer,
        listener,
        term,
        config
    )
        .run();
}

// ===================== compression_phase (compress.rs : Algorithm 13) =====================
inline std::optional<StripSolution> attempt_to_compress(
    Relaxer& relaxer,
    const StripSolution& init_sol,
    f32 r_shrink,
    const Terminator& term,
    SolutionListener& listener
) {
    relaxer.change_strip_width(init_sol.strip_width(), std::nullopt);
    relaxer.rollback(init_sol, nullptr);
    f32 new_width = init_sol.strip_width() * (1.0f - r_shrink);
    f32 split_pos = relaxer.rng.random_range_f32(0.0f, relaxer.prob.strip_width());
    relaxer.change_strip_width(new_width, split_pos);
    auto [compacted, ot] = relaxer.relax(term, listener);

    if (g_expl_trace)
        std::cerr << "[TRACE] CMPR attempt " << std::fixed << std::setprecision(2)
                  << init_sol.strip_width() << " -> " << std::fixed << std::setprecision(2)
                  << new_width << " split=" << std::fixed << std::setprecision(1) << split_pos
                  << " loss=" << std::defaultfloat << std::setprecision(6) << ot.get_total_loss()
                  << " round=" << (unsigned long long)g_iter_count << "\n";

    if (ot.get_total_loss() == 0.0f)
        return compacted;

    return std::nullopt;
}

inline StripSolution compression_phase(
    const StripInstance& instance,
    Relaxer& relaxer,
    const StripSolution& init_sol,
    SolutionListener& listener,
    const Terminator& term,
    const CompressionConfig& config
) {
    StripSolution best_sol = init_sol;
    // Progress clock: wall-seconds in time mode, relaxation-round count in iteration mode (so the
    // time-based shrink schedule is deterministic + reproducible when running by iterations).
    auto progress_now = []() -> double {
        if (g_iter_mode)
            return (double)g_iter_count;

        return now_seconds();
    };
    double start = progress_now();
    int n_failed = 0;

    auto shrink_step_size = [&](int n_failed_attempts) -> f32 {
        if (config.shrink_decay.kind == ShrinkDecayKind::TimeBased) {
            f32 range = config.shrink_range.second - config.shrink_range.first;
            f32 ratio = (f32)((progress_now() - start) / config.time_limit_secs);

            return config.shrink_range.first + ratio * range;
        } else {
            return config.shrink_range.first *
                   std::pow(config.shrink_decay.failure_ratio, (f32)n_failed_attempts);
        }
    };

    const f32 min_w_lb =
        strip_min_width_bound(instance, relaxer.prob.strip.fixed_height); // 0 when off

    while (!term.kill() && !narrow_enough(best_sol.strip_width())) {
        f32 step = shrink_step_size(n_failed);

        if (step < config.shrink_range.second)
            break;

        if (min_width_stop(
                best_sol.strip_width() * (1.0f - step), best_sol.strip_width(), min_w_lb
            )) {
            if (g_expl_trace)
                std::cerr << "[TRACE] CMPR min-width stop: width " << std::fixed
                          << std::setprecision(3) << best_sol.strip_width() << " lb " << std::fixed
                          << std::setprecision(3) << min_w_lb << "\n";

            break;
        }

        std::optional<StripSolution> compacted = attempt_to_compress(
            relaxer,
            best_sol,
            step,
            term,
            listener
        );

        if (compacted) {
            listener.report(ReportType::CmprFeas, *compacted, instance);
            best_sol = *compacted;
        } else
            n_failed += 1;
    }

    return best_sol;
}

// ===================== optimize (mod.rs : Algorithm 11) =====================
inline StripSolution optimize(
    StripInstance instance,
    Rng rng,
    SolutionListener& listener,
    Terminator& terminator,
    const ExplorationConfig& expl_config,
    const CompressionConfig& cmpr_config,
    const StripSolution* initial_solution
) {
    auto next_rng = [&]() {
        return Rng(rng.next_u64());
    };

    StripProblem start_prob = [&]() {
        if (!initial_solution) {
            InitialPlacer builder(instance, next_rng(), INITIAL_SAMPLE_CONFIG);
            builder.construct();

            return builder.prob;
        } else {
            StripProblem p(instance);
            p.restore(*initial_solution);

            return p;
        }
    }();

    terminator.new_timeout(expl_config.time_limit_secs);
    Relaxer expl_relaxer(
        instance,
        std::move(start_prob),
        next_rng(),
        expl_config.separator_config
    );
    std::vector<StripSolution> solutions = exploration_phase(
        instance,
        expl_relaxer,
        listener,
        terminator,
        expl_config
    );
    StripSolution final_explore_sol = solutions.back();

    terminator.new_timeout(cmpr_config.time_limit_secs);
    Relaxer cmpr_relaxer(
        expl_relaxer.instance,
        expl_relaxer.prob,
        next_rng(),
        cmpr_config.separator_config
    );
    StripSolution cmpr_sol = compression_phase(
        instance,
        cmpr_relaxer,
        final_explore_sol,
        listener,
        terminator,
        cmpr_config
    );

    listener.report(ReportType::Final, cmpr_sol, instance);

    return cmpr_sol;
}

} // namespace nest_physics
