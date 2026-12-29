// GLOBAL multi-sheet search at a FIXED sheet count (np_nest_multi, solver entry
// `multi_sheet_search`).
//
// bin_driver.hpp lays k sheets out as one strip of k columns and lets the sparrow separator move
// parts
// across sheets, but it only starts cold and its objective is "empty the last column".
// warm_repair_one
// (driver.hpp) is warm but sees a single sheet. This file combines the two ideas into a feasibility
// search over ALL sheets at once:
//
//   * k columns (same ColumnGeom / keep-out gaps as fit_mode 2), k never changes;
//   * an optional incumbent (per part: sheet + pose) is loaded as-is, overlaps allowed;
//   * parts without a seed are inserted at their least-overlap pose (big first), searched in every column;
//   * guided local search separation (sparrow Alg. 9/10) with a STRATIFIED sampler: every colliding
//     part draws samples around its pose, in its own column and in EVERY other column (the uniform
//     container sampler of fit 2 spreads 50 samples over k columns and their gaps, too thin for cross-sheet moves);
//   * when a relaxation stalls, an adaptive portfolio of large-neighbourhood moves restarts it from
//     a pool of the best infeasible layouts: sparrow's large-part swap, forced relocation of the
//     worst colliders, cluster ruin-and-recreate, cross-sheet swap of look-alike parts, evacuation
//     of the colliders of the worst sheet. Move weights adapt to how often a move led to a lower loss (ALNS);
//   * several independent chains (threads) run the same search from different seeds and stop
//     together, at deterministic round boundaries, once one is overlap-free.
//
// Temporary infeasibility is the whole point; an overlapping layout is never returned as a result.
// If no
// overlap-free layout holding every part is found, the best VALID SUBSET seen (most parts, then
// area:
// colliders dropped smallest-area first) is returned and the dropped parts are reported unplaced.
//
// Everything scales from W, H and the part geometry; there are no instance constants. Fixed seed +
// iteration budget => deterministic (chains only interact at round-count boundaries).
//
// Dev env knobs (read per solve): NP_MS_THREADS (chains, default 1), NP_MS_STRIKES (2),
// NP_MS_NOIMPR (50),
// NP_MS_FOCUS / NP_MS_OWN / NP_MS_OTHER (samples around the pose / own column / each other column:
// 20 / 15 / 6), NP_MS_STRONG (sample multiplier of insertion and relocation moves, 4), NP_MS_MOVES
// (bit
// mask of enabled moves, default all), NP_MS_POOL (infeasible pool size, 12), NP_MS_SLICE (rounds
// between
// chain sync points, 200), NP_MS_VERBOSE=1|2 (progress lines on stderr), NP_MS_STRATEGY (1 =
// squeeze, the
// default; 0 = insert at the sheet width), squeeze only: NP_MS_STEP (0.002) / NP_MS_STEP_CAP (0.02)
// shrink
// step as a fraction of W, NP_MS_BISECT (4), NP_MS_TRIES (6), NP_MS_WIDEN (0.03), NP_MS_WIDEN_MAX
// (0.35); NP_MS_BIG (off; share of a sheet above which a part does not change sheet during
// separation and forced moves), NP_MS_SCHED=1 (squeeze schedule with
// coarse-to-fine cuts and kicks: NP_MS_CUT0 0.04, NP_MS_CUT_MIN 0.002, NP_MS_KICK 0.08,
// NP_MS_KICK_EVERY 4,
// NP_MS_KICK_SWAPS 3), NP_MS_DEBUG_SUBSET=1 (print the
// colliding pairs the valid-subset rule finds).
#pragma once
#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "bin_driver.hpp"
#include "multi_sheet/settings.hpp"
#include "multi_sheet/sheet_columns.hpp"
#include "multi_sheet/overlaps.hpp"
#include "multi_sheet/chain.hpp"

namespace nest_physics {

/// Emit the layout `sol` (parts with keep[part_id] != 0; nullptr => all) as per-sheet placements.
inline Sheets ms_emit(
    const StripSolution& sol,
    const StripInstance& inst,
    const ColumnGeom& cg,
    int k,
    const std::vector<char>* keep,
    const MsSeedInfo* si = nullptr
) {
    Sheets out;
    Layout wide = Layout::from_snapshot(sol.layout_snapshot);
    std::vector<std::vector<Polygon>> shapes((usize)k);
    out.counts.assign((usize)k, 0);
    out.widths.assign((usize)k, 0.0f);
    wide.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
        if (keep && !(*keep)[pi.part_id])
            return;
        const int c = column_of(cg, pi.shape->centroid().x, k);
        SheetPlacement p;
        p.color_id = pi.part_id;
        p.sheet = c;
        p.d_transf = ms_local_dt(
            pi,
            cg,
            c,
            si
        );
        const Polygon& true_shape = si && pi.part_id < si->exact.size() && si->exact[pi.part_id]
                                        ? *si->exact[pi.part_id]
                                        : *inst.part(pi.part_id).collision_shape;
        p.verts = true_shape.transform_clone(p.d_transf.compose()).vertices;
        try {
            shapes[(usize)c].push_back(Polygon::create(p.verts));
        } catch (...) {
        }
        for (const Point& pt : p.verts)
            out.widths[(usize)c] = max_f(out.widths[(usize)c], pt.x);
        out.counts[(usize)c]++;
        out.placements.push_back(std::move(p));
    });

    for (int c = 0; c < k; ++c) {
        for (const Polygon& sh : shapes[(usize)c])
            if (sh.bbox.x_max > cg.W + 1e-2f || sh.bbox.x_min < -1e-2f ||
                sh.bbox.y_max > cg.H + 1e-2f || sh.bbox.y_min < -1e-2f)
                out.inf++;

        for (usize i = 0; i < shapes[(usize)c].size(); ++i)
            for (usize j = i + 1; j < shapes[(usize)c].size(); ++j)
                if (brute_overlap(shapes[(usize)c][i], shapes[(usize)c][j]))
                    out.bf++;
    }

    int last_used = 0;

    for (const SheetPlacement& p : out.placements)
        last_used = std::max(last_used, p.sheet + 1);

    out.n_sheets = last_used;
    out.counts.resize((usize)last_used);
    out.widths.resize((usize)last_used);
    out.ok = (out.inf == 0 && out.bf == 0 && out.placements.size() == inst.parts.size());

    return out;
}

/// One call of multi_sheet_search. Parts that fit no sheet at any orientation never enter the
/// search (they stay unplaced); the others are numbered 0..n-1 here, `index` leads back to the
/// caller's numbers.
class MultiSheetSearch {
    /// What every chain starts from.
    struct Start {
        StripProblem prob;
        std::vector<f32> walls; // the column widths the layout needs
        MsPartial valid;        // the valid part of the seeds
    };

    const f32 W;
    const f32 H;
    const int k;
    const std::vector<std::vector<Polygon>>& sheet_holes;
    const double budget;
    const uint64_t seed;
    const bool resume_subset; // bit 0
    const bool seed_only;     // bit 2
    const bool by_work;       // bit 3
    const MsParams mp = ms_params_from_env();
    ColumnGeom cg;
    std::vector<usize> index;
    bool all_usable = true;
    std::vector<MsSeed> seeds; // usable ones, in the numbers of this search
    bool has_seeds = false;
    MsSeedInfo seed_info;
    std::optional<Strip> strip;
    std::unique_ptr<StripInstance> inst;
    std::vector<std::unique_ptr<MsChain>> chains;
    MsSync sync;

public:
    MultiSheetSearch(
        std::pair<f32, f32> size,
        int n_sheets,
        const std::vector<std::vector<Polygon>>& per_sheet_holes,
        double search_budget,
        uint64_t search_seed,
        int flags
    )
        : W(size.first),
          H(size.second),
          k(n_sheets),
          sheet_holes(per_sheet_holes),
          budget(search_budget),
          seed(search_seed),
          resume_subset((flags & 1) != 0),
          seed_only((flags & 4) != 0),
          by_work((flags & 8) != 0) {
        // The squeeze strategy needs a gap that holds the widest column; strategy 0 keeps the
        // geometry of fit 2.
        if (mp.strategy == 1)
            cg = ms_column_geom(
                W,
                H,
                k,
                mp.widen_max
            );
        else
            cg = make_column_geom(W, H, k);
    }

    /// Runs the chains and returns the best layout.
    Sheets run(
        const std::vector<std::pair<Part, usize>>& parts,
        const CollisionConfig& engine,
        const std::vector<MsSeed>& given,
        Sheets* resume_out
    ) {
        for (usize i = 0; i < parts.size(); ++i)
            if (parts[i].first.collision_shape &&
                fits_column(parts[i].first, W - 2.0f * cg.guard, H))
                index.push_back(i);

        if (index.empty())
            return nothing();

        all_usable = index.size() == parts.size();
        has_seeds = !given.empty();
        prepare(parts, engine);
        take_seeds(given, parts.size());
        run_chains();

        if (mp.verbose)
            for (const std::unique_ptr<MsChain>& chain : chains)
                report(*chain);

        return result(resume_out);
    }

    static Sheets nothing() {
        Sheets none;
        none.ok = false;

        return none;
    }

private:
    /// Builds the strip and the parts.
    void prepare(const std::vector<std::pair<Part, usize>>& parts, const CollisionConfig& engine) {
        strip.emplace(
            H,
            engine,
            part_modify(),
            columns_width(cg, k)
        );
        strip->set_holes(column_holes(cg, k, sheet_holes));
        (void)strip->to_container(); // the shared keep-out zone once, before the chains copy it
        std::vector<std::pair<Part, usize>> items = subset_items(parts, index);

        if (has_seeds && mp.inset > 0.0f)
            draw_in(items);

        inst = std::make_unique<StripInstance>(std::move(items), *strip);

        if (!mp.verbose)
            return;

        usize n_vertices = 0;

        for (const std::pair<Part, usize>& item : inst->parts)
            n_vertices += item.first.collision_shape->vertices.size();

        std::cerr << "[ms] outlines: " << inst->parts.size() << " parts, " << n_vertices
                  << " vertices\n";
    }

    /// Makes the outlines smaller by a few rounding steps when the search starts from a given
    /// layout: its parts touch exactly, which would count as overlap. Results are judged with the
    /// true outlines.
    void draw_in(std::vector<std::pair<Part, usize>>& items) {
        const f32 length = (f32)((double)k * cg.P);
        const f32 next = std::nextafter(length, std::numeric_limits<f32>::infinity());
        const f32 inset = mp.inset * (next - length);

        for (std::pair<Part, usize>& item : items) {
            Part& part = item.first;
            seed_info.exact.push_back(part.collision_shape);

            try {
                Polygon inner = Polygon::create(ms_inset(part.collision_shape->vertices, inset));
                inner.generate_surrogate(part.surrogate_config);
                part.collision_shape = std::make_shared<Polygon>(std::move(inner));
            } catch (...) {
                part.collision_shape = seed_info.exact.back();
            }
        }
    }

    RigidTransform strip_pose(const MsSeed& s) const {
        RigidTransform pose = s.dt;
        pose.tx += (f32)((double)s.sheet * cg.P);

        return pose;
    }

    /// The first seed of every part of this search that names a sheet of it.
    void take_seeds(const std::vector<MsSeed>& given, usize n_given_parts) {
        std::vector<int> number(n_given_parts, -1);

        for (usize i = 0; i < index.size(); ++i)
            number[index[i]] = (int)i;

        seed_info.has.assign(index.size(), 0);
        seed_info.strip.resize(index.size());
        seed_info.local.resize(index.size());

        for (const MsSeed& s : given) {
            if (s.part_id >= n_given_parts || number[s.part_id] < 0 || s.sheet < 0 || s.sheet >= k)
                continue;

            const usize id = (usize)number[s.part_id];

            if (seed_info.has[id])
                continue;

            seeds.push_back({id, s.sheet, s.dt});
            seed_info.has[id] = 1;
            seed_info.local[id] = s.dt;
            seed_info.strip[id] = strip_pose(s);
        }
    }

    // ---- the start layout ----

    Start build_start(Rng& rng) const {
        Start start{StripProblem(*inst), std::vector<f32>((usize)k, W), MsPartial()};

        for (const MsSeed& s : seeds)
            start.prob.place_item(Placement{s.part_id, strip_pose(s)});

        if (has_seeds) {
            // the valid part of the incumbent itself is the result to beat: never return less
            OverlapTracker tracker(start.prob.layout);
            ms_valid_subset(
                start.prob,
                tracker,
                *inst,
                start.valid,
                cg,
                k,
                !sheet_holes.empty(),
                &seed_info
            );
        }

        if (mp.strategy == 1)
            widen_to_parts(start);

        std::vector<usize> missing;

        for (usize id : lbf_order(*inst))
            if (!seed_info.has[id])
                missing.push_back(id);

        if (!has_seeds && !missing.empty())
            fill_without_overlap(start.prob, missing, rng);

        for (usize id : missing)
            insert(start, id, rng);

        return start;
    }

    f32 widest_column() const {
        return W + cg.G - 8.0f * cg.guard;
    }

    /// Seeds may come from a wider layout (resume): the columns get the widths that hold them.
    void widen_to_parts(Start& start) const {
        const f32 widest = widest_column();
        start.prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            const usize c = (usize)column_of(cg, p.shape->centroid().x, k);
            const f32 need =
                (f32)((double)p.shape->bbox.x_max - (double)c * cg.P) * 1.00001f + 2.0f * cg.guard;
            start.walls[c] = std::min(max_f(start.walls[c], need), widest);
        });
    }

    /// Best fit, the largest parts first. `missing` keeps the parts that found no free place.
    void fill_without_overlap(StripProblem& prob, std::vector<usize>& missing, Rng& rng) const {
        int n_columns = k;
        std::vector<double> placed_area((usize)k, 0.0);
        bfd_fill(
            prob,
            rng,
            *inst,
            cg,
            missing,
            n_columns,
            k,
            placed_area
        );
        missing.erase(
            std::remove_if(
                missing.begin(), missing.end(),
                [&](usize id) {
                    return prob.part_demand_qtys[id] == 0;
                }
            ),
            missing.end()
        );
    }

    int emptiest_column(const StripProblem& prob) const {
        std::vector<double> area((usize)k, 0.0);
        prob.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            area[(usize)column_of(cg, p.shape->centroid().x, k)] += inst->part(p.part_id).area();
        });

        return (int)(std::min_element(area.begin(), area.end()) - area.begin());
    }

    /// Puts a part into the emptiest column, then to the pose of least overlap over all columns.
    void insert(Start& start, usize id, Rng& rng) const {
        StripProblem& prob = start.prob;
        const int c = emptiest_column(prob);

        if (mp.strategy == 1 && has_seeds && stand_at_end(start, id, c))
            return;

        const Rect column = ms_column_rect(cg, c, start.walls[(usize)c]);
        RigidTransform pose = convert_sample_to_closest_feasible(
            RigidTransform(0.0f, 0.5f * (column.x_min + column.x_max), 0.5f * H), inst->part(id)
        );

        if (std::optional<UniformBBoxSampler> sampler =
                UniformBBoxSampler::make(column, inst->part(id), column))
            pose = sampler->sample(rng);

        const PartKey key = prob.place_item(Placement{id, pose});
        OverlapTracker tracker(prob.layout);
        const std::optional<std::pair<RigidTransform, SampleEval>> best = ms_search(
            prob.layout,
            tracker,
            *inst,
            key,
            cg,
            k,
            start.walls,
            mp,
            rng,
            1,
            mp.strong
        );

        if (best) {
            prob.remove_item(key);
            prob.place_item(Placement{id, best->first});
        }
    }

    /// Squeeze: the part stands at its narrowest in a new strip at the end of the column, without
    /// overlap; the column is squeezed back to the sheet width afterwards. False without room.
    bool stand_at_end(Start& start, usize id, int c) const {
        const Part& part = inst->part(id);
        std::optional<RigidTransform> pose;
        Rect box;
        f32 width = std::numeric_limits<f32>::infinity();

        for (int degrees = 0; degrees < 180; ++degrees) {
            RigidTransform turned = convert_sample_to_closest_feasible(
                RigidTransform((f32)((double)degrees * 3.14159265358979323846 / 180.0), 0.0f, 0.0f),
                part
            );
            turned.tx = 0.0f;
            turned.ty = 0.0f;
            const Rect b = part.collision_shape->transform_clone(turned.compose()).bbox;

            if (b.height() <= H - 4.0f * cg.guard && b.width() < width) {
                width = b.width();
                pose = turned;
                box = b;
            }
        }

        f32& wall = start.walls[(usize)c];
        const f32 left = wall + 2.0f * cg.guard;

        if (!pose || left + width + 4.0f * cg.guard > widest_column())
            return false;

        pose->tx = (f32)((double)c * cg.P + (double)left - (double)box.x_min);
        pose->ty = 0.5f * (H - box.height()) - box.y_min;
        start.prob.place_item(Placement{id, *pose});
        wall = (left + width) * 1.00001f + 4.0f * cg.guard;

        return true;
    }

    // ---- the chains ----

    void run_chains() {
        unsigned n_chains = 1;

        if (!seed_only)
            n_chains = std::max(1u, mp.threads);

        sync.n = (int)n_chains;

        for (unsigned i = 0; i < n_chains; ++i) {
            chains.push_back(std::make_unique<MsChain>());
            MsChain& chain = *chains.back();
            chain.id = (int)i;
            chain.inst = inst.get();
            chain.cg = cg;
            chain.k = k;
            chain.mp = mp;

            if (n_chains > 1)
                chain.sync = &sync;
        }

        if (n_chains == 1)
            run_chain(*chains[0]);
        else
            run_on_threads();
    }

    /// Runs every chain on its own thread.
    void run_on_threads() {
        ThreadErrors errors;
        std::vector<std::thread> threads;

        for (const std::unique_ptr<MsChain>& chain : chains)
            threads.emplace_back([&] {
                errors.guard([&] {
                    try {
                        run_chain(*chain);
                    } catch (...) {
                        // The chain never reached the end of MsChain::run, where it signs off;
                        // the others would wait for it at the next rendezvous for ever.
                        sync.finish(false);
                        throw;
                    }
                });
            });

        for (std::thread& t : threads)
            t.join();

        errors.rethrow();
    }

    /// Runs one chain until its limit.
    void run_chain(MsChain& chain) const {
        BasicTerminator by_time;
        IterationTerminator by_rounds;
        WorkTerminator by_samples;
        Terminator* term = &by_time;

        if (g_iter_mode && by_work)
            term = &by_samples;
        else if (g_iter_mode)
            term = &by_rounds;

        term->new_timeout(budget);
        chain.term = term;
        Rng rng(seed + 0x9E3779B97F4A7C15ull * (uint64_t)chain.id);
        Start start = build_start(rng);
        chain.partial = std::move(start.valid);
        RelaxConfig config = default_solver_config().expl_cfg.separator_config;
        config.n_workers = 1;
        chain.rx = std::make_unique<Relaxer>(
            *inst,
            std::move(start.prob),
            Rng(rng.next_u64()),
            config
        );
        chain.walls.assign((usize)k, W);
        chain.sheet_holes = &sheet_holes;
        chain.seed_info = &seed_info;

        if (*std::max_element(start.walls.begin(), start.walls.end()) > W)
            chain.set_walls(start.walls, -1);

        if (mp.verbose)
            std::cerr << "[ms] chain " << chain.id
                      << " start: " << chain.rx->prob.layout.placed_parts.size()
                      << " parts, k=" << k << ", start loss " << std::defaultfloat
                      << std::setprecision(5) << (double)chain.rx->ct.get_total_loss()
                      << ", colliders " << chain.colliders().size() << "\n";

        if (!seed_only)
            chain.run();
    }

    /// Prints what a chain has reached.
    static void report(const MsChain& chain) {
        std::cerr << "[ms] chain " << chain.id << " done: solved=" << (int)chain.solved
                  << " best_loss=" << std::defaultfloat << std::setprecision(5)
                  << (double)chain.best_loss << " partial=" << chain.partial.kept
                  << " feas_excess=" << std::fixed << (double)chain.feas_x
                  << " shrinks(ok/fail)=" << chain.n_shrink_ok << "/" << chain.n_shrink_fail
                  << " relax=" << chain.n_relax << " evals=" << chain.n_evals
                  << " moves(win/try):" << std::setprecision(0);

        for (int m = 0; m < MS_N_MOVES; ++m)
            std::cerr << " " << ms_move_name(m) << " " << chain.mv_win[(usize)m] << "/"
                      << chain.mv_try[(usize)m];

        std::cerr << " load " << chain.n_load_ok << "/" << chain.n_load_try << " repack "
                  << chain.n_repack_ok << "/" << chain.n_repack_try << "\n";
    }

    // ---- the result ----

    /// `keep`: only these parts.
    Sheets emit(const StripSolution& layout, const std::vector<char>* keep = nullptr) const {
        Sheets out = ms_emit(
            layout,
            *inst,
            cg,
            k,
            keep,
            &seed_info
        );

        for (SheetPlacement& p : out.placements)
            p.color_id = index[p.color_id];

        return out;
    }

    /// The solved layout, or the largest valid part of one.
    Sheets result(Sheets* resume_out) const {
        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->solved) {
                Sheets out = emit(chain->solved_sol);
                out.ok = out.ok && all_usable;

                if (resume_out)
                    *resume_out = out;

                return out;
            }

        const MsChain* subset = largest_subset();

        if (resume_out) {
            *resume_out = to_resume(subset);
            resume_out->ok = false;
        }

        if (!subset)
            return nothing();

        Sheets out = emit(subset->partial.sol, &subset->partial.keep);
        out.ok = false;

        return out;
    }

    /// The chain with the most valid parts.
    const MsChain* largest_subset() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains) {
            const MsPartial& p = chain->partial;

            if (p.kept < 0)
                continue;

            if (!best || p.area > best->partial.area ||
                (p.area == best->partial.area && p.kept > best->partial.kept))
                best = chain.get();
        }

        return best;
    }

    const MsChain* narrowest() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->has_feas() && (!best || chain->feas_x < best->feas_x))
                best = chain.get();

        return best;
    }

    const MsChain* least_loss() const {
        const MsChain* best = nullptr;

        for (const std::unique_ptr<MsChain>& chain : chains)
            if (chain->best_loss < std::numeric_limits<f32>::infinity() &&
                (!best || chain->best_loss < best->best_loss))
                best = chain.get();

        return best;
    }

    /// The complete layout that a later call goes on from.
    Sheets to_resume(const MsChain* subset) const {
        if (resume_subset && subset)
            return emit(subset->partial.sol);

        const MsChain* narrow = narrowest();

        if (mp.strategy == 1 && narrow)
            return emit(narrow->feas_sol);

        if (const MsChain* least = least_loss())
            return emit(least->best_sol);

        if (subset)
            return emit(subset->partial.sol);

        return nothing();
    }
};

/// Searches a layout on k sheets of W x H without overlap, else the largest valid part of one.
///   seeds       places to start from, of any of the parts; they may overlap
///   resume_out  may be null: the layout to go on from in a later call, which may still overlap
///   flags       bit 0: resume_out has the largest valid part instead of the least overlap;
///               bit 2: no search, only the valid part of the seeds
///               bit 3: budget is work, not rounds
inline Sheets multi_sheet_search(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 W,
    f32 H,
    int k,
    const std::vector<std::vector<Polygon>>& per_sheet_holes,
    const std::vector<MsSeed>& seeds,
    double budget,
    uint64_t seed,
    int flags,
    Sheets* resume_out
) {
    if (k < 1 || parts.empty())
        return MultiSheetSearch::nothing();

    MultiSheetSearch search(
        {W, H},
        k,
        per_sheet_holes,
        budget,
        seed,
        flags
    );

    return search.run(
        parts,
        engine,
        seeds,
        resume_out
    );
}

}
