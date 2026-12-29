// One sheet on which some parts must lie and the others fill the rest.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "greedy_fill.hpp"

namespace nest_physics {

// ===== E1: fit_mode 1 with part PRIORITIES (np_nest_prio) - ONE sheet, MANDATORY parts first, then
// AREA =====
// greedy_fill's one-sheet run keeps whatever the narrowest strip leaves inside x <= sheet_w, so a
// big part that happens to sit across the cut is dropped while smaller ones stay (the COUNT
// objective). Here:
//   attempt 0  = EXACTLY the plain fit-1 run (greedy_fill's sheet 0: 65% of the budget, 3
//              warm-restart passes,
//                same seed, same LBF), so a priority run that drops nothing equals the plain call.
//                Only the choice of layout to cut differs: run_strip returns the feasible layout
//                whose CUT ranks best (cut_better: fewest mandatory parts lost, then most kept
//                area, then narrowest); when the strip fits the sheet that is the plain run's own
//                layout.
//   drop policy = if attempt 0 does not keep everything offered, BISECTION over d = how many of the
//   NORMAL
//                parts, sorted by area ascending, are dropped (a mandatory part is never dropped).
//                The first retry drops the smaller half; a retry that keeps every part it was
//                offered is FEASIBLE and the next one re-adds half of the dropped ones (smaller d),
//                an infeasible one drops half of what remains (larger d). Each retry runs:
//                  cold  a fresh LBF of the reduced set with the plain run's seed and
//                        g_prio_retry_frac x the plain run's budget (default 1.0 => exactly the
//                        plain call on that reduced set), then, only if cold did not keep
//                        everything,
//                  warm  the best-ranked earlier layout whose offered set contains the reduced set,
//                        minus the parts not offered now, on a strip fitted to them (if those
//                        already lie inside the sheet that IS the answer, no run), same budget; the
//                        better of the two counts.
//                A d whose whole offered area cannot beat the best cut that already holds every
//                mandatory part is skipped as if feasible (only smaller d can win). At most
//                g_prio_max_retries retries.
//   insertion  = finally, if the best layout holds every mandatory part but not every normal one,
//              it is frozen
//                as sheet keep-outs and the normal parts it lacks are strip-packed into the free
//                space (one run, retry budget), then every part still missing alone (largest first,
//                quarter budget, re-frozen after each success); those inside the sheet are added (each run counts as a retry;
//                off when g_prio_max_retries == 0). The joint pack can fail with parts that fit
//                once the big parts stay put, which is what this recovers.
// The best cut over every run (all mandatory parts first, then the largest area) is emitted and
// verified exactly like greedy_fill. Only np_nest_prio (fit 1) calls this; without it nothing here
// runs. NP_PRIO_RETRY_BUDGET (fraction, default 1.0) / NP_PRIO_MAX_RETRIES (default 6) are read by
// the C ABI.
inline double g_prio_retry_frac = 1.0;
inline int g_prio_max_retries = 6;
inline std::atomic<int> g_prio_retries{
    0}; // retries (drop sets evaluated) of the last solve, all starts
inline std::atomic<int> g_prio_runs{
    0}; // strip runs of the last solve (attempt 0 + cold + warm), all starts
// fit_mode 3 (solver/group_fill.hpp) caps the drop-policy retries of ITS packs per thread; -1 =>
// g_prio_max_retries.
inline thread_local int g_prio_retries_tl = -1;
// ...and how many missing normal parts its insertion stage tries ALONE (-1 => all of them, the
// default path).
inline thread_local int g_prio_alone_cap_tl = -1;

/// One call of prio_fill_one.
class PriorityFill {
    /// The parts of a strip that lie inside the sheet, and their rank.
    struct Cut {
        std::vector<KeptPart> kept;
        CutScore score;
    };

    /// One strip run: its cut, and every part of the strip for later warm starts.
    struct Run {
        Cut cut;
        std::vector<KeptPart> all;
        std::vector<char> offered;
        bool all_kept = false;
    };

    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const f32 sheet_w;
    const f32 sheet_h;
    const std::vector<Polygon>* const holes;
    const uint64_t seed;
    const bool publish_live;
    const double budget; // of the first run: greedy_fill's for sheet 0 (3 passes)
    double retry_budget;
    int max_retries;
    std::vector<usize> offered; // the parts that this sheet can take
    int mandatory = 0;
    int mandatory_too_tall = 0; // they can never be placed: not a reason to drop others
    ProgressListener progress;
    DummySolListener silent;
    Cut best;
    std::vector<Run> runs; // every run that counted, for warm starts
    int retries = 0;

public:
    PriorityFill(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        const std::vector<Polygon>* sheet_holes,
        double first_budget,
        uint64_t first_seed,
        bool live
    )
        : parts(all_parts),
          engine(config),
          sheet_w(sheet_size.first),
          sheet_h(sheet_size.second),
          holes(sheet_holes),
          seed(first_seed),
          publish_live(live),
          budget(first_budget),
          retry_budget(first_budget),
          max_retries(g_prio_max_retries) {
        if (g_prio_retry_frac > 0.0)
            retry_budget = first_budget * g_prio_retry_frac;

        if (g_prio_retries_tl >= 0)
            max_retries = g_prio_retries_tl;
    }

    /// Packs the mandatory parts first, then as much area as possible.
    Sheets run(std::vector<usize> can_take, const std::vector<usize>& too_tall_parts) {
        offered = std::move(can_take);

        for (usize g = 0; g < parts.size(); ++g)
            mandatory += is_mandatory(g);

        for (usize g : too_tall_parts)
            mandatory_too_tall += is_mandatory(g);

        Run first = pack(offered, budget, seed);
        log("attempt 0 (plain run): offered " + std::to_string(offered.size()), first.cut);
        best = first.cut;
        runs.push_back(std::move(first));

        if (!runs.front().all_kept)
            drop_small_parts();

        if (max_retries > 0 && holds_all_mandatory() && !cancelled())
            insert_missing();

        return emit();
    }

private:
    static bool cancelled() {
        return g_cancel.load(std::memory_order_relaxed);
    }

    bool is_mandatory(usize part) const {
        return parts[part].first.priority > 0;
    }

    f32 area_of(usize part) const {
        return parts[part].first.area();
    }

    bool holds_all_mandatory() const {
        return best.score.missing <= mandatory_too_tall;
    }

    double percent(const Cut& cut) const {
        return (double)(100.0f * cut.score.kept_area / (sheet_w * sheet_h));
    }

    void log(const std::string& what, const Cut& cut) const {
        if (!g_quiet_tl)
            std::cerr << "[np] prio " << what << " -> kept " << cut.kept.size()
                      << ", mandatory missing " << cut.score.missing << "/" << mandatory
                      << ", area " << std::fixed << std::setprecision(1) << percent(cut) << "%\n";
    }

    std::vector<char> marks(const std::vector<usize>& ids) const {
        std::vector<char> marked(parts.size(), 0);

        for (usize g : ids)
            marked[g] = 1;

        return marked;
    }

    /// Like greedy_fill: what lies inside the sheet, at least the leftmost part.
    Cut cut_of(const std::vector<KeptPart>& placed) const {
        Cut cut;
        f32 least = F32_MAX;
        usize leftmost = 0;

        for (usize i = 0; i < placed.size(); ++i) {
            f32 right = -F32_MAX;

            for (const Point& p : placed[i].verts)
                right = max_f(right, p.x);

            if (i == 0 || right < least) {
                least = right;
                leftmost = i;
            }

            if (right <= sheet_w + 1e-3f)
                cut.kept.push_back(placed[i]);
        }

        if (cut.kept.empty() && !placed.empty())
            cut.kept.push_back(placed[leftmost]);

        cut.score.missing = mandatory;

        for (const KeptPart& k : cut.kept) {
            cut.score.missing -= is_mandatory(k.part);
            add_to_score(cut.score, k);
        }

        return cut;
    }

    void add_to_score(CutScore& score, const KeptPart& added) const {
        score.kept_area += area_of(added.part);

        for (const Point& p : added.verts)
            score.width = max_f(score.width, p.x);
    }

    Run finished_run(const std::vector<usize>& ids, std::vector<KeptPart> placed) const {
        Run run;
        run.all = std::move(placed);
        run.cut = cut_of(run.all);
        run.offered = marks(ids);
        run.all_kept = run.cut.kept.size() == ids.size();

        return run;
    }

    /// Packs parts into a strip as high as the sheet and slides them to the left.
    Layout pack_strip(
        const std::vector<usize>& ids,
        const std::vector<Polygon>* keepouts,
        double run_budget,
        uint64_t run_seed,
        const std::vector<Placement>* warm = nullptr,
        f32 warm_width = 0.0f
    ) {
        const std::vector<std::pair<Part, usize>> subset = subset_items(parts, ids);
        SolutionListener* listener = &silent;

        if (publish_live) {
            listener = &progress;
            std::lock_guard<std::mutex> lock(g_live.mtx);
            g_live.sub2glob = ids;
            g_live.sheet_base = 0;
            g_live.sheet_w = sheet_w;
            g_live.max_bins = 1;
        }

        const StripResult strip = run_strip(
            subset,
            engine,
            sheet_h,
            sheet_w,
            run_budget,
            run_seed,
            3,
            keepouts,
            listener,
            sheet_w,
            warm,
            warm_width
        );
        g_prio_runs.fetch_add(1, std::memory_order_relaxed);
        Layout layout = Layout::from_snapshot(strip.sol.layout_snapshot);
        compact_left(layout, sheet_h, keepouts);

        return layout;
    }

    /// One run with the given parts; warm: the layout to start from.
    Run pack(
        const std::vector<usize>& ids,
        double run_budget,
        uint64_t run_seed,
        const std::vector<Placement>* warm = nullptr,
        f32 warm_width = 0.0f
    ) {
        const Layout layout = pack_strip(
            ids,
            holes,
            run_budget,
            run_seed,
            warm,
            warm_width
        );
        std::vector<KeptPart> placed;
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            placed.push_back({ids[p.part_id], p.shape->vertices, p.d_transf});
        });

        return finished_run(ids, std::move(placed));
    }

    // ---- drop policy: bisection over the number of small normal parts left out ----

    void drop_small_parts() {
        std::vector<usize> normals;
        f32 offered_area = 0.0f;

        for (usize g : offered) {
            offered_area += area_of(g);

            if (!is_mandatory(g))
                normals.push_back(g);
        }

        std::stable_sort(normals.begin(), normals.end(), [&](usize a, usize b) {
            return area_of(a) < area_of(b);
        });
        std::vector<f32> dropped_area{0.0f}; // of the first n parts

        for (usize g : normals)
            dropped_area.push_back(dropped_area.back() + area_of(g));

        int low = 1;
        int high = (int)normals.size();

        while (low <= high && retries < max_retries && !cancelled()) {
            const int n_drop = (low + high) / 2;

            // It cannot beat the best: only dropping less can.
            if (holds_all_mandatory() &&
                offered_area - dropped_area[(usize)n_drop] <= best.score.kept_area) {
                high = n_drop - 1;
                continue;
            }

            if (retry_without({normals.begin(), normals.begin() + n_drop}))
                high = n_drop - 1;
            else
                low = n_drop + 1;
        }
    }

    /// Whether everything that is still offered found a place.
    bool retry_without(const std::vector<usize>& dropped) {
        ++retries;
        g_prio_retries.fetch_add(1, std::memory_order_relaxed);
        const std::vector<char> drop = marks(dropped);
        std::vector<usize> ids;

        for (usize g : offered)
            if (!drop[g])
                ids.push_back(g);

        const std::string name = "retry " + std::to_string(retries) + ": ";
        Run chosen = pack(ids, retry_budget, seed);
        log(name + "drop " + std::to_string(dropped.size()) + " smallest normal(s) (offered " +
                std::to_string(ids.size()) + ") cold",
            chosen.cut);

        if (!chosen.all_kept && !cancelled())
            if (const Run* source = best_run_with(ids)) {
                Run warm = pack_from(*source, ids, name);

                if (cut_better(warm.cut.score, chosen.cut.score))
                    chosen = std::move(warm);
            }

        if (cut_better(chosen.cut.score, best.score))
            best = chosen.cut;

        runs.push_back(std::move(chosen));

        return runs.back().all_kept;
    }

    /// The best run so far that was offered all these parts, or none.
    const Run* best_run_with(const std::vector<usize>& ids) const {
        const Run* found = nullptr;

        for (const Run& run : runs) {
            const bool has_all = std::all_of(ids.begin(), ids.end(), [&](usize g) {
                return run.offered[g];
            });

            if (has_all && (!found || cut_better(run.cut.score, found->cut.score)))
                found = &run;
        }

        return found;
    }

    /// Goes on from an earlier layout without the parts that are not offered now.
    Run pack_from(const Run& source, const std::vector<usize>& ids, const std::string& name) {
        const usize none = (usize)-1;
        std::vector<usize> index_of(parts.size(), none);

        for (usize i = 0; i < ids.size(); ++i)
            index_of[ids[i]] = i;

        std::vector<Placement> start;
        std::vector<KeptPart> placed;
        f32 width = 0.0f;

        for (const KeptPart& k : source.all) {
            if (index_of[k.part] == none)
                continue;

            start.push_back(Placement{index_of[k.part], k.transform});
            placed.push_back(k);

            for (const Point& p : k.verts)
                width = max_f(width, p.x);
        }

        if (start.size() == ids.size() && width <= sheet_w + 1e-3f) {
            Run run = finished_run(ids, std::move(placed));
            log(name + "warm (subset already fits, no run)", run.cut);
            return run;
        }

        Run run = pack(
            ids,
            retry_budget,
            seed + (uint64_t)retries * 7919ull,
            &start,
            width * 1.00001f
        );
        log(name + "warm", run.cut);

        return run;
    }

    // ---- insertion: missing normal parts between the parts of the best layout, which stay put
    // ----

    std::vector<usize> missing_normals() const {
        std::vector<char> kept(parts.size(), 0);

        for (const KeptPart& k : best.kept)
            kept[k.part] = 1;

        std::vector<usize> ids;

        for (usize g : offered)
            if (!kept[g] && !is_mandatory(g))
                ids.push_back(g);

        return ids;
    }

    /// The best layout and those of `ids` that fit between its parts.
    Cut insert(const std::vector<usize>& ids, double run_budget) {
        std::vector<Polygon> frozen;

        if (holes)
            frozen = *holes;

        for (const KeptPart& k : best.kept) {
            try {
                frozen.push_back(Polygon::create(k.verts));
            } catch (...) {
            }
        }

        g_prio_retries.fetch_add(1, std::memory_order_relaxed);
        const Layout layout = pack_strip(
            ids,
            &frozen,
            run_budget,
            seed
        );
        Cut cut = best;
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            if (p.shape->bbox.x_max > sheet_w + 1e-3f)
                return;

            cut.kept.push_back({ids[p.part_id], p.shape->vertices, p.d_transf});
            add_to_score(cut.score, cut.kept.back());
        });

        return cut;
    }

    /// All together first, then each one still missing alone, the largest first: one hopeless part
    /// must not hide a small one that fits.
    void insert_missing() {
        std::vector<usize> ids = missing_normals();

        if (ids.empty())
            return;

        const Cut together = insert(ids, retry_budget);

        if (!g_quiet_tl)
            std::cerr << "[np] prio insert: " << ids.size()
                      << " normal part(s) into the frozen best layout -> "
                      << together.kept.size() - best.kept.size() << " inserted, area " << std::fixed
                      << std::setprecision(1) << percent(together) << "%\n";

        if (cut_better(together.score, best.score))
            best = together;

        if (ids.size() == 1)
            return;

        ids = missing_normals();
        std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
            return area_of(a) > area_of(b);
        });

        if (g_prio_alone_cap_tl >= 0 && ids.size() > (usize)g_prio_alone_cap_tl)
            ids.resize((usize)g_prio_alone_cap_tl);

        for (usize g : ids) {
            if (cancelled())
                return;

            insert_alone(g);
        }
    }

    /// Tries to add one more part to the best layout.
    void insert_alone(usize part) {
        const Cut cut = insert({part}, retry_budget * 0.25);
        const bool inserted = cut.kept.size() > best.kept.size();

        if (!g_quiet_tl)
            std::cerr << "[np] prio insert part " << part << " alone -> "
                      << (inserted ? "inserted" : "no fit") << ", area " << std::fixed
                      << std::setprecision(1) << percent(cut) << "%\n";

        if (inserted && cut_better(cut.score, best.score))
            best = cut;
    }

    /// The best layout as result.
    Sheets emit() const {
        Sheets out;
        emit_sheet(
            out,
            0,
            best.kept, {sheet_w, sheet_h}
        );
        out.n_sheets = !best.kept.empty();
        out.ok = out.inf == 0 && out.bf == 0 && best.kept.size() == parts.size();

        return out;
    }
};

/// Fills one sheet with the mandatory parts first.
inline Sheets prio_fill_one(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 sheet_w,
    f32 sheet_h,
    double total_budget,
    const std::vector<std::vector<Polygon>>& per_sheet_holes = {},
    uint64_t base_seed = 100,
    bool publish_live = true,
    const SheetDims* per_sheet_dims = nullptr
) {
    const std::pair<f32, f32> size = dims_for(
        per_sheet_dims,
        0,
        sheet_w,
        sheet_h
    );
    const bool several_sizes = per_sheet_dims && !per_sheet_dims->empty();
    std::vector<usize> offered;
    std::vector<usize> deferred; // too tall for this sheet, as in greedy_fill

    for (usize i = 0; i < parts.size(); ++i) {
        if (several_sizes && too_tall(parts[i].first, size.second, 90))
            deferred.push_back(i);
        else
            offered.push_back(i);
    }

    // A stop that already came, or nothing that fits: greedy_fill answers both.
    if (g_cancel.load(std::memory_order_relaxed) || offered.empty())
        return greedy_fill(
            parts,
            engine,
            sheet_w,
            sheet_h,
            total_budget,
            1,
            per_sheet_holes,
            base_seed,
            publish_live,
            per_sheet_dims
        );

    const std::vector<Polygon>* holes = nullptr;

    if (!per_sheet_holes.empty())
        holes = &per_sheet_holes[0];

    return PriorityFill(
        parts,
        engine,
        size,
        holes,
        total_budget * 0.65,
        base_seed,
        publish_live
    )
        .run(std::move(offered), deferred);
}

} // namespace nest_physics
