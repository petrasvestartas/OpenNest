// The search itself: one driver for every kind of solve, and runs with several seeds.
#pragma once
#include "../bin_driver.hpp"
#include "../group_fill.hpp"
#include "../multi_sheet.hpp"
#include "../passes/verify_layout.hpp"
#include "search_list.hpp"
#include <iomanip>
#include <iostream>
#include <thread>

namespace nest_physics {

// Where the last np_nest_multi search stopped. The next one can continue from it.
inline Sheets g_ms_resume;

/// Runs the solver that fits the job and keeps the best of several starts.
class Search {
    /// The ways to solve a job.
    enum class Driver {
        sheet_by_sheet,
        by_priority,
        all_sheets,
        groups,
        insertion,
        fixed_sheets
    };

    const NestInput& in;
    const SolveSettings& settings;
    const PreparedParts& prepared;
    const SheetSet& sheets;
    const SearchList& list;
    const double budget; // rounds or seconds of one run
    const Driver driver;

    /// Chooses the way to solve the job.
    Driver choose_driver() const {
        if (in.multi)
            return Driver::fixed_sheets;

        if (in.warm)
            return Driver::insertion;

        if (settings.fit == 3 && !settings.preview)
            return Driver::groups;

        if (settings.fit == 2 && !settings.preview && same_size(sheets.dims))
            return Driver::all_sheets;

        if (settings.by_priority)
            return Driver::by_priority;

        return Driver::sheet_by_sheet;
    }

    void say_fallback() const {
        const bool alike = same_size(sheets.dims);

        if (settings.fit == 2 && (!alike || settings.preview))
            std::cerr << "[np] fit_mode 2 -> greedy fallback ("
                      << (!alike ? "mixed sheet sizes" : "preview budget") << ")\n";

        if (settings.fit == 3 && driver != Driver::groups)
            std::cerr << "[np] fit_mode 3 -> greedy fallback (preview budget)\n";
    }

    // ---- the drivers ----

    Sheets sheet_by_sheet(double run_budget, uint64_t seed, bool live) const {
        return greedy_fill(
            list.parts,
            settings.engine,
            sheets.width,
            sheets.height,
            run_budget,
            settings.max_sheets,
            sheets.keepouts,
            seed,
            live,
            &sheets.dims
        );
    }

    /// Packs all sheets at once as columns.
    Sheets all_sheets(double run_budget, uint64_t seed, bool live) const {
        return bin_pack_columns(
            list.parts,
            settings.engine,
            sheets.width,
            sheets.height,
            run_budget,
            settings.max_sheets,
            sheets.keepouts,
            seed,
            live
        );
    }

    /// np_nest_multi: all sheets at once, their number fixed, from the poses the caller gave.
    Sheets fixed_sheets(uint64_t seed) const {
        const MultiSeed& start = *in.multi;

        if (start.emit)
            return g_ms_resume;

        std::vector<MsSeed> seeds;

        for (usize r = 0; r < list.parts.size(); ++r) {
            const usize i = (usize)list.index[r];
            const int from = prepared.input_index[i];

            if (!start.sheet || start.sheet[from] < 0)
                continue;

            seeds.push_back(
                {r, start.sheet[from],
                    centred_pose(
                        start.angle[from],
                        start.tx[from],
                        start.ty[from],
                        prepared.centre[i]
                    )}
            );
        }

        Sheets resume;
        Sheets found = multi_sheet_search(
            list.parts,
            settings.engine,
            sheets.width,
            sheets.height,
            in.sheet_count,
            sheets.keepouts,
            seeds,
            budget,
            seed,
            start.flags,
            &resume
        );
        g_ms_resume = std::move(resume);

        return found;
    }

    /// np_nest_warm_one: the missing parts go between those that lie on the sheet.
    Sheets insertion(uint64_t seed) const {
        std::vector<Placement> initial;

        for (usize i = 0; i < list.parts.size(); ++i) {
            const int from = prepared.input_index[i];

            if (!in.warm->present[from])
                continue;

            initial.push_back(
                {i, centred_pose(
                        in.warm->angle[from],
                        in.warm->tx[from],
                        in.warm->ty[from],
                        prepared.centre[i]
                    )}
            );
        }

        return warm_repair_one(
            list.parts,
            settings.engine,
            sheets.width,
            sheets.height,
            budget,
            seed,
            initial,
            sheets.keepouts_of(0)
        );
    }

    /// Counts what is wrong with a layout.
    int defects(Sheets layout) const {
        name_by_prepared(layout);
        const LayoutFaults faults = verify_layout(
            layout,
            prepared.parts,
            prepared.holes,
            sheets
        );

        return faults.overlaps + faults.off_sheet;
    }

    /// Fit 3: a portfolio. One of its members is the search of fit 2, or of fit 0 when the sizes
    /// differ.
    Sheets groups(uint64_t seed, bool live) const {
        std::vector<std::pair<f32, f32>> sizes; // of every sheet the job may use
        std::vector<std::vector<Polygon>> keepouts;
        std::vector<std::vector<Polygon>> part_holes;

        for (int s = 0; s < settings.max_sheets; ++s) {
            sizes.push_back(sheets.size_of(s));
            const std::vector<Polygon>* k = sheets.keepouts_of(s);
            keepouts.push_back(k ? *k : std::vector<Polygon>{});
        }

        // Holes first: they are kept for the parts paired with them.
        const bool holes_open = settings.fill_holes && !g_holes_first;

        if (holes_open)
            for (int i : list.index)
                part_holes.push_back(prepared.holes[(usize)i]);

        const int threads =
            env_above_zero("NP_FM3_THREADS", in.params->n_threads > 0 ? in.params->n_threads : 4);
        const auto member = [&](double share) {
            if (same_size(sheets.dims))
                return all_sheets(share, seed, live);

            return sheet_by_sheet(share, seed, live);
        };

        return group_fill(
            list.parts,
            settings.engine,
            sizes,
            keepouts,
            budget,
            seed,
            threads,
            g_iter_mode,
            holes_open ? &part_holes : nullptr,
            member,
            [&](const Sheets& layout) {
                return defects(layout);
            },
            [](const Polygon& p) {
                return shrink_verified(p);
            }
        );
    }

    /// One search from one seed. `live`: np_poll_layout shows it.
    Sheets run(uint64_t seed, bool live) const {
        switch (driver) {
            case Driver::fixed_sheets:
                return fixed_sheets(seed);
            case Driver::insertion:
                return insertion(seed);
            case Driver::groups:
                return groups(seed, live);
            case Driver::all_sheets:
                return all_sheets(budget, seed, live);
            case Driver::by_priority:
                return prio_fill_one(
                    list.parts,
                    settings.engine,
                    sheets.width,
                    sheets.height,
                    budget,
                    sheets.keepouts,
                    seed,
                    live,
                    &sheets.dims
                );
            case Driver::sheet_by_sheet:
                break;
        }

        return sheet_by_sheet(budget, seed, live);
    }

    // ---- several starts ----

    static double last_width(const Sheets& layout) {
        if (layout.widths.empty())
            return 0.0;

        return layout.widths.back();
    }

    /// Lower is better. Fit 1: fewest parts left out, then the shorter layout. Else: everything
    /// placed, fewest sheets, the shorter last sheet.
    double score(const Sheets& layout) const {
        if (settings.fit == 1) {
            const long left_out =
                std::max(0L, (long)list.parts.size() - (long)layout.placements.size());
            return (double)left_out * 1e9 + last_width(layout);
        }

        return (layout.ok ? 0.0 : 1e15) + (double)layout.n_sheets * 1e9 + last_width(layout);
    }

    /// With priorities: mandatory parts that are missing, then the placed area, then the width.
    CutScore priority_score(const Sheets& layout) const {
        CutScore s;

        for (const auto& [part, demand] : list.parts)
            s.missing += part.priority > 0;

        for (const SheetPlacement& p : layout.placements) {
            if (p.color_id >= list.parts.size())
                continue;

            const Part& part = list.parts[p.color_id].first;
            s.kept_area += part.area();
            s.missing -= part.priority > 0;
        }

        if (layout.widths.empty())
            s.width = 0.0f;
        else
            s.width = layout.widths.back();

        return s;
    }

    bool better(const Sheets& a, const Sheets& b) const {
        if (settings.by_priority)
            return cut_better(priority_score(a), priority_score(b));

        return score(a) < score(b);
    }

    /// No further start can gain anything that counts.
    bool good_enough(const Sheets& layout) const {
        if (settings.fit == 1)
            return layout.placements.size() >= list.parts.size();

        return layout.n_sheets <= 1;
    }

    uint64_t seed_of(int start) const {
        return settings.seed + (uint64_t)start * 1009ull;
    }

    /// Prints what a start has found.
    void say_start(
        int start,
        int used,
        double width,
        const CutScore& found,
        const Sheets& best
    ) const {
        std::cerr << "[np] multistart " << start + 1 << "/" << settings.starts
                  << " seed=" << (unsigned long long)seed_of(start) << " -> " << used
                  << " sheet(s) w=" << std::fixed << std::setprecision(1) << width << " ";

        if (!settings.by_priority) {
            std::cerr << "(best so far=" << best.n_sheets << ")\n";
            return;
        }

        const CutScore top = priority_score(best);
        const double percent = 100.0 / ((double)sheets.width * (double)sheets.height);
        std::cerr << "mandatory missing " << found.missing << " area " << std::fixed
                  << std::setprecision(1) << (double)found.kept_area * percent
                  << "% (best so far: missing " << top.missing << " area " << std::fixed
                  << std::setprecision(1) << (double)top.kept_area * percent << "%)\n";
    }

    /// One start after the other, each with all workers. Where one start in six reaches a single
    /// sheet, about six are needed, and the first that does ends it.
    Sheets starts_in_turn() const {
        g_n_workers = (unsigned)env_above_zero("NP_STARTS_WORKERS", settings.preview ? 4 : 0);
        Sheets best;

        for (int s = 0; s < settings.starts && !g_cancel.load(); ++s) {
            Sheets layout = run(seed_of(s), true);
            const int used = layout.n_sheets;
            const double width = last_width(layout);
            CutScore found;

            if (settings.by_priority)
                found = priority_score(layout);
            else
                found = CutScore{};

            if (s == 0 || better(layout, best))
                best = std::move(layout);

            say_start(
                s,
                used,
                width,
                found,
                best
            );

            if (good_enough(best))
                break;
        }

        return best;
    }

    /// NP_PARALLEL_STARTS: starts side by side on three quarters of the cores. Sooner done, but
    /// every start has fewer workers and is weaker for it.
    Sheets starts_side_by_side() const {
        const unsigned all = std::thread::hardware_concurrency(); // 0 = not known
        const unsigned cores = std::max(1u, (all ? all : 4) * 3 / 4);
        int at_once = (int)std::min((unsigned)settings.starts, cores);

        if (!settings.preview)
            g_n_workers = std::max(1u, cores / (unsigned)at_once);

        if (const int workers = env_above_zero("NP_STARTS_WORKERS", 0)) {
            g_n_workers = (unsigned)workers;
            at_once = (int)std::min((unsigned)settings.starts, std::max(1u, cores / g_n_workers));
        }

        Sheets best;

        for (int first = 0; first < settings.starts && !g_cancel.load(); first += at_once) {
            std::vector<Sheets> found((usize)std::min(at_once, settings.starts - first));
            std::vector<std::thread> threads;
            ThreadErrors errors;

            for (usize k = 0; k < found.size(); ++k)
                threads.emplace_back([&, k] {
                    const int start = first + (int)k;
                    errors.guard([&] {
                        found[k] = run(seed_of(start), start == 0);
                    });
                });

            for (std::thread& t : threads)
                t.join();

            errors.rethrow();

            for (usize k = 0; k < found.size(); ++k)
                if (first + k == 0 || better(found[k], best))
                    best = std::move(found[k]);

            if (good_enough(best))
                break;
        }

        return best;
    }

    /// NP_WORKERS, 1 to 256: a program that runs several solves at once shares out the cores with
    /// it.
    static void read_worker_limit() {
        const char* e = std::getenv("NP_WORKERS");

        if (!e)
            return;

        char* end = nullptr;
        const long workers = std::strtol(e, &end, 10);

        if (end != e && *end == '\0' && workers >= 1 && workers <= 256)
            g_n_workers = (unsigned)workers;
    }

    /// From the numbers of the search list to those of PreparedParts.
    void name_by_prepared(Sheets& layout) const {
        for (SheetPlacement& p : layout.placements)
            if (p.color_id < list.index.size())
                p.color_id = (usize)list.index[p.color_id];
    }

public:
    Search(
        const NestInput& in_,
        const SolveSettings& settings_,
        const PreparedParts& prepared_,
        const SheetSet& sheets_,
        const SearchList& list_,
        double budget_
    )
        : in(in_),
          settings(settings_),
          prepared(prepared_),
          sheets(sheets_),
          list(list_),
          budget(budget_),
          driver(choose_driver()) {
    }

    /// The best layout found. Its parts are named by their place in PreparedParts.
    Sheets best_layout() const {
        say_fallback();
        Sheets best;

        if (settings.starts > 1) {
            if (std::getenv("NP_PARALLEL_STARTS"))
                best = starts_side_by_side();
            else
                best = starts_in_turn();
        } else {
            if (!in.warm)
                read_worker_limit(); // np_nest_warm_one has NP_WARM_WORKERS

            best = run(settings.seed, true);
        }

        name_by_prepared(best);

        return best;
    }
};

} // namespace nest_physics
