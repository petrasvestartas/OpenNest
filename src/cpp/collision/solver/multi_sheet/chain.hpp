// One search over all sheets at once, from its start to its best layout.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "sheet_columns.hpp"
#include "overlaps.hpp"

namespace nest_physics {

/// One search on a fixed number of sheets; several run side by side.
struct MsChain {
    int id = 0;
    const StripInstance* inst = nullptr;
    ColumnGeom cg;
    int k = 1;
    MsParams mp;
    std::unique_ptr<Relaxer> rx;
    const Terminator* term = nullptr;
    MsSync* sync = nullptr;
    unsigned long long next_sync = 0;
    bool halt = false;

    bool solved = false;
    StripSolution solved_sol;
    f32 best_loss = std::numeric_limits<f32>::infinity();
    StripSolution best_sol;
    MsPartial partial;
    std::vector<std::pair<StripSolution, f32>> pool;

    std::array<double, MS_N_MOVES> mv_try{};
    std::array<double, MS_N_MOVES> mv_win{};
    unsigned long long n_relax = 0;
    unsigned long long n_evals = 0;
    unsigned long long round0 = 0;
    double t0 = 0.0;

    /// Squeeze strategy: column c currently ends at walls[c] (>= cg.W); `feas_x` / `feas_sol` /
    /// `feas_walls` = the overlap-free complete layout of least total excess width so far (infinity
    /// = none yet).
    std::vector<f32> walls;
    const std::vector<std::vector<Polygon>>* sheet_holes = nullptr;
    const MsSeedInfo* seed_info = nullptr;
    f32 feas_x = std::numeric_limits<f32>::infinity();
    StripSolution feas_sol;
    std::vector<f32> feas_walls;
    unsigned long long n_shrink_ok = 0;
    unsigned long long n_shrink_fail = 0;

    f32 wall_max() const {
        return cg.W + cg.G - 8.0f * cg.guard;
    }

    bool has_feas() const {
        return feas_x < std::numeric_limits<f32>::infinity();
    }

    /// Total excess width of the columns, in sheet widths (0 = all columns at the sheet width).
    f32 excess() const {
        return excess_of(walls);
    }

    f32 excess_of(const std::vector<f32>& column_walls) const {
        double over = 0.0;

        for (f32 w : column_walls)
            over += (double)w - (double)cg.W;

        return (f32)(over / (double)cg.W);
    }

    bool at_sheet() const {
        for (f32 w : walls)
            if (w > cg.W)
                return false;

        return true;
    }

    /// Install the column widths `nw`. `shift_col` >= 0: the parts of that column right of a random
    /// split line move by its width change first (sparrow's strip shrink, applied to one column).
    /// The keep-out set changes, so the tracker is rebuilt from scratch (GLS weights restart) and
    /// the pool is dropped.
    void set_walls(std::vector<f32> nw, int shift_col) {
        for (f32& w : nw)
            w = std::min(std::max(w, cg.W), wall_max());

        if (shift_col >= 0 && shift_col < k) {
            const usize c = (usize)shift_col;
            const f32 delta = nw[c] - walls[c];
            const f32 split =
                (f32)((double)shift_col * cg.P) + walls[c] * (0.1f + 0.8f * rx->rng.gen_f32());
            std::vector<std::pair<PartKey, RigidTransform>> mv;
            layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
                const Point ct = pi.shape->centroid();
                if (column_of(cg, ct.x, k) == shift_col && ct.x > split)
                    mv.emplace_back(pk, pi.d_transf);
            });

            for (auto& [pk, dt] : mv) {
                const usize part_id = layout().placed_parts[pk].part_id;
                rx->prob.remove_item(pk);
                RigidTransform nd = dt;
                nd.tx += delta;
                rx->prob.place_item(Placement{part_id, nd});
            }
        }

        walls = std::move(nw);
        static const std::vector<std::vector<Polygon>> no_holes;
        rx->prob.strip.set_holes(column_holes(
            cg,
            k,
            sheet_holes ? *sheet_holes : no_holes,
            &walls
        ));
        rx->prob.change_strip_width((f32)((double)(k - 1) * (double)cg.P + (double)walls.back() -
                                          (double)cg.guard));
        rx->ct = OverlapTracker(layout());
        pool.clear();
    }

    Layout& layout() {
        return rx->prob.layout;
    }

    /// Counts a round and looks whether to stop.
    void tick() {
        ++g_iter_count;
        g_iter_pub.fetch_add(1, std::memory_order_relaxed);

        if (term->kill())
            halt = true;

        if (sync && g_iter_count >= next_sync) {
            next_sync += mp.slice;

            if (sync->arrive())
                halt = true;
        }
    }

    /// One separation round: every colliding part moves to its best stratified sample.
    void round() {
        std::vector<PartKey> cand;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (rx->ct.has_loss(pk))
                cand.push_back(pk);
        });
        rx->rng.shuffle(cand);

        for (PartKey pk : cand)
            if (rx->ct.has_loss(pk))
                settle(pk);

        tick();
    }

    /// Sparrow Alg. 9 with the stratified round. Leaves the relaxer at the least-loss state;
    /// returns its loss.
    f32 relax() {
        ++n_relax;
        std::pair<StripSolution, OverlapSnapshot> min_sol{rx->prob.save(), rx->ct.save()};
        f32 min_loss = rx->ct.get_total_loss();

        if (min_loss == 0.0f)
            return 0.0f;

        usize n_strikes = 0;

        while (n_strikes < mp.strikes && !halt) {
            usize no_impr = 0;
            const f32 strike_start = rx->ct.get_total_loss();

            while (no_impr < mp.noimpr && !halt) {
                round();
                const f32 loss = rx->ct.get_total_loss();

                if (loss == 0.0f)
                    return 0.0f;

                if (loss < min_loss) {
                    if (loss < min_loss * 0.98f)
                        no_impr = 0;

                    min_sol = {rx->prob.save(), rx->ct.save()};
                    min_loss = loss;
                } else {
                    ++no_impr;
                }

                rx->ct.update_gls_weights();
            }

            if (strike_start * 0.98f <= min_loss)
                ++n_strikes;
            else
                n_strikes = 0;

            rx->rollback(min_sol.first, &min_sol.second);
        }

        return min_loss;
    }

    double best_drop_est = std::numeric_limits<double>::infinity();

    /// Colliding parts of the current state, heaviest weighted loss first.
    std::vector<PartKey> colliders() {
        std::vector<std::pair<f32, PartKey>> v;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
            if (rx->ct.has_loss(pk))
                v.emplace_back(rx->ct.get_loss(pk), pk);
        });
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) {
            return a.first > b.first;
        });
        std::vector<PartKey> out;

        for (std::pair<float, SlotKey>& e : v)
            out.push_back(e.second);

        return out;
    }

    /// Moves an overlapping part to the best place found on any sheet.
    PartKey strong_move(PartKey pk, int mode) {
        usize ne = 0;
        std::optional<std::pair<RigidTransform, SampleEval>> best = ms_search(
            layout(),
            rx->ct,
            *inst,
            pk,
            cg,
            k,
            walls,
            mp,
            rx->rng,
            mode,
            mp.strong,
            &ne
        );
        n_evals += ne;

        if (best)
            return rx->relocate_part(pk, best->first);

        return pk;
    }

    /// Keeps the present layout if more of it is valid than before.
    void record_partial() {
        ms_valid_subset(
            rx->prob,
            rx->ct,
            *inst,
            partial,
            cg,
            k,
            sheet_holes && !sheet_holes->empty(),
            seed_info
        );
    }

    /// Chooses a move; those that helped before are more likely.
    int pick_move() {
        double w[MS_N_MOVES];
        double tot = 0.0;

        for (int m = 0; m < MS_N_MOVES; ++m) {
            w[m] = (1.0 + mv_win[(usize)m]) / (2.0 + mv_try[(usize)m]) + 0.05;
            tot += w[m];
        }

        double r = (double)rx->rng.gen_f32() * tot;

        for (int m = 0; m < MS_N_MOVES; ++m) {
            if (r < w[m])
                return m;

            r -= w[m];
        }

        for (int m = MS_N_MOVES - 1; m >= 0; --m)
            if (w[m] > 0.0)
                return m;

        return 0;
    }

    /// Carries out a move.
    void apply_move(int m) {
        const std::vector<PartKey> colliding = colliders();

        if (colliding.empty())
            return;

        switch (m) {
            case MS_SWAP_LARGE:
                perturb_layout(*rx, default_solver_config().expl_cfg);
                break;
            case MS_RELOCATE:
                relocate_some(colliding, 1);
                break;
            case MS_CLUSTER:
                reinsert_cluster(one_of_first(colliding));
                break;
            case MS_CROSS_SWAP:
                cross_swap(one_of_first(colliding));
                break;
            case MS_EVACUATE:
                evacuate_worst(colliding);
                break;
            default:
                break;
        }
    }

    PartKey one_of_first(const std::vector<PartKey>& keys) {
        return keys[rx->rng.random_range_usize(0, std::min<usize>(4, keys.size()))];
    }

    int column_of_part(PartKey pk) {
        return column_of(cg, layout().placed_parts[pk].shape->centroid().x, k);
    }

    /// The first one to three. The other keys stay valid: only the moved part gets a new one.
    void relocate_some(const std::vector<PartKey>& keys, int mode) {
        const usize n = 1 + rx->rng.random_range_usize(0, std::min<usize>(3, keys.size()));

        for (usize i = 0; i < n && i < keys.size(); ++i)
            strong_move(keys[i], mode);
    }

    /// A part and its nearest neighbours on the same sheet, the largest first.
    void reinsert_cluster(PartKey seed) {
        const Rect box = layout().placed_parts[seed].shape->bbox;
        const int column = column_of_part(seed);
        std::vector<std::pair<f32, PartKey>> near;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            if (pk == seed || column_of(cg, pi.shape->centroid().x, k) != column)
                return;

            const Rect& b = pi.shape->bbox;
            const f32 dx = max_f(0.0f, max_f(b.x_min - box.x_max, box.x_min - b.x_max));
            const f32 dy = max_f(0.0f, max_f(b.y_min - box.y_max, box.y_min - b.y_max));
            near.emplace_back(dx * dx + dy * dy, pk);
        });
        sort_by_first(near);
        const usize n = 2 + rx->rng.random_range_usize(0, 4);
        std::vector<PartKey> cluster{seed};

        for (usize i = 0; i < n && i < near.size(); ++i)
            cluster.push_back(near[i].second);

        std::stable_sort(cluster.begin(), cluster.end(), [&](PartKey a, PartKey b) {
            return layout().placed_parts[a].shape->area > layout().placed_parts[b].shape->area;
        });

        for (PartKey pk : cluster)
            strong_move(pk, 1);
    }

    static void sort_by_first(std::vector<std::pair<f32, PartKey>>& entries) {
        std::stable_sort(
            entries.begin(), entries.end(),
            [](const std::pair<f32, PartKey>& a, const std::pair<f32, PartKey>& b) {
                return a.first < b.first;
            }
        );
    }

    /// The part trades places with a look-alike (closest diameter and area) on another sheet. Their
    /// new keys, or nothing when there is none.
    std::optional<std::pair<PartKey, PartKey>> trade_places(PartKey p1) {
        const PlacedPart& first = layout().placed_parts[p1];
        const int column = column_of_part(p1);
        std::vector<std::pair<f32, PartKey>> alike;
        layout().placed_parts.for_each([&](PartKey pk, const PlacedPart& pi) {
            if (column_of(cg, pi.shape->centroid().x, k) == column)
                return;

            alike.emplace_back(
                std::fabs(pi.shape->diameter - first.shape->diameter) / first.shape->diameter +
                    std::fabs(pi.shape->area - first.shape->area) / first.shape->area,
                pk
            );
        });

        if (alike.empty())
            return std::nullopt;

        sort_by_first(alike);
        const PartKey p2 =
            alike[rx->rng.random_range_usize(0, std::min<usize>(4, alike.size()))].second;
        const RigidTransform place1 = first.d_transf;
        const RigidTransform place2 = layout().placed_parts[p2].d_transf;
        const Part& part1 = inst->part(first.part_id);
        const Part& part2 = inst->part(layout().placed_parts[p2].part_id);
        const PartKey new1 =
            rx->relocate_part(p1, convert_sample_to_closest_feasible(place2, part1));
        const PartKey new2 =
            rx->relocate_part(p2, convert_sample_to_closest_feasible(place1, part2));

        return std::make_pair(new1, new2);
    }

    /// Both settle at the place with the least overlap near where they landed.
    void cross_swap(PartKey p1) {
        const std::optional<std::pair<PartKey, PartKey>> traded = trade_places(p1);

        if (!traded) {
            strong_move(p1, 1);
            return;
        }

        settle(traded->first);
        settle(traded->second);
    }

    /// Gives one part the best place at once.
    void settle(PartKey pk) {
        usize evaluated = 0;
        const std::optional<std::pair<RigidTransform, SampleEval>> place = ms_search(
            layout(),
            rx->ct,
            *inst,
            pk,
            cg,
            k,
            walls,
            mp,
            rx->rng,
            0,
            1,
            &evaluated
        );
        n_evals += evaluated;

        if (place)
            rx->relocate_part(pk, place->first);
    }

    /// The sheet with the most loss sends some of its colliding parts, the smallest first, to the
    /// others.
    void evacuate_worst(const std::vector<PartKey>& colliding) {
        std::vector<f32> loss((usize)k, 0.0f);

        for (PartKey pk : colliding)
            loss[(usize)column_of_part(pk)] += rx->ct.get_loss(pk);

        const int worst = (int)(std::max_element(loss.begin(), loss.end()) - loss.begin());
        std::vector<PartKey> leaving;

        for (PartKey pk : colliding)
            if (column_of_part(pk) == worst)
                leaving.push_back(pk);

        std::stable_sort(leaving.begin(), leaving.end(), [&](PartKey a, PartKey b) {
            return layout().placed_parts[a].shape->area < layout().placed_parts[b].shape->area;
        });
        relocate_some(leaving, 2);
    }

    /// Feasibility search at the current walls: relax, then restart from the pool of the best
    /// infeasible layouts with a move of the portfolio, until overlap-free (true), `max_relax`
    /// relaxations are spent (0 = no limit) or the chain is halted. `at_sheet`: the walls are at
    /// the sheet width, so the best infeasible layout and the best valid subset are tracked.
    bool attempt(usize max_relax, bool at_sheet) {
        f32 base_loss = std::numeric_limits<f32>::infinity();
        int last_move = -1;
        usize n = 0;

        while (!halt) {
            const f32 loss = relax();
            ++n;

            if (last_move >= 0) {
                mv_try[(usize)last_move] += 1.0;

                if (loss < base_loss)
                    mv_win[(usize)last_move] += 1.0;
            }

            if (loss == 0.0f)
                return true;

            // (while squeezing without any overlap-free layout yet, the least-loss wide layout is
            // kept as well: it is what a resumed leg continues from)
            if (at_sheet || (mp.strategy == 1 && !has_feas()))
                if (loss < best_loss) {
                    best_loss = loss;
                    best_sol = rx->prob.save();
                }

            if (at_sheet)
                record_partial();

            auto pos = std::lower_bound(
                pool.begin(),
                pool.end(),
                loss, [](const std::pair<StripSolution, f32>& e, f32 v) {
                    return e.second < v;
                }
            );
            pool.insert(pos, {rx->prob.save(), loss});

            if (pool.size() > mp.pool_cap)
                pool.pop_back();

            if (mp.verbose >= 2 || (mp.verbose == 1 && at_sheet && loss <= best_loss))
                std::cerr << "[ms] chain " << id
                          << " round=" << (unsigned long long)(g_iter_count - round0)
                          << " t=" << std::fixed << std::setprecision(1) << now_seconds() - t0
                          << " relax=" << n_relax << " loss=" << std::defaultfloat
                          << std::setprecision(5) << (double)loss << " best=" << std::defaultfloat
                          << std::setprecision(5) << (double)best_loss
                          << " partial=" << partial.kept << " move=" << ms_move_name(last_move)
                          << " colliders=" << colliders().size() << " excess=" << std::fixed
                          << std::setprecision(5) << (double)excess() << "\n";

            if (halt || (max_relax > 0 && n >= max_relax))
                break;

            const f32 sample = std::min(std::fabs(mp.pool_std * rx->rng.gen_normal()), 0.999f);
            const usize idx = (usize)(sample * (f32)pool.size());
            base_loss = pool[idx].second;
            rx->rollback(pool[idx].first, nullptr);
            last_move = pick_move();
            apply_move(last_move);
        }

        return false;
    }

    /// Prints a step of the squeeze.
    void log_squeeze(const char* what, int c, f32 step) {
        if (!mp.verbose)
            return;

        std::cerr << "[ms] chain " << id << " squeeze " << what
                  << " round=" << (unsigned long long)(g_iter_count - round0) << " t=" << std::fixed
                  << std::setprecision(1) << now_seconds() - t0 << " col=" << c
                  << " excess=" << std::fixed << std::setprecision(5) << (double)excess()
                  << " feas=" << std::fixed << std::setprecision(5) << (double)feas_x
                  << " step=" << std::fixed << std::setprecision(5) << (double)(step / cg.W)
                  << " relax=" << n_relax << " walls=";

        for (f32 w : walls)
            std::cerr << " " << std::fixed << std::setprecision(4) << (double)(w / cg.W);

        std::cerr << "\n";
    }

    /// SQUEEZE (strategy 1; sparrow's exploration, applied to the columns of a fixed-k layout). The
    /// start is overlap-free in columns that are as wide as needed (parts without a seed stand in a
    /// widened strip at the end of a column). Then one over-wide column at a time is shrunk by an
    /// adaptive step and the layout is separated over ALL columns, until every column is back at
    /// the sheet width.
    void run_squeeze() {
        widen_until_free();

        if (!has_feas())
            return;

        log_squeeze("start", -1, 0.0f);

        if (mp.sched == 1)
            run_schedule_kick();
        else
            shrink_columns();

        if (feas_x <= 0.0f) {
            solved = true;
            solved_sol = feas_sol;
            return;
        }

        // best valid subset of the narrowest layout at the real sheet width
        rx->rollback(feas_sol, nullptr);
        walls = feas_walls;
        set_walls(std::vector<f32>((usize)k, cg.W), -1);
        record_partial();
    }

    /// Widens the sheets until the parts lie free.
    void widen_until_free() {
        while (!halt) {
            const bool at_max = std::none_of(walls.begin(), walls.end(), [&](f32 w) {
                return w < wall_max();
            });
            usize most = 1;

            // a seeded wide layout gets the full number of tries before it is widened further
            if (at_max)
                most = 0;
            else if (n_relax == 0)
                most = mp.tries;

            if (attempt(most, at_sheet())) {
                feas_x = excess();
                feas_sol = rx->prob.save();
                feas_walls = walls;
                return;
            }

            if (halt)
                return;

            if (!pool.empty())
                rx->rollback(pool.front().first, nullptr);

            std::vector<f32> wider = walls;

            for (f32& w : wider)
                w += mp.widen * cg.W;

            set_walls(std::move(wider), -1);
            log_squeeze("widen", -1, mp.widen * cg.W);
        }
    }

    /// How far every column is over the width of the sheet.
    std::vector<double> excesses(const std::vector<f32>& column_walls) const {
        std::vector<double> over;

        for (f32 w : column_walls)
            over.push_back((double)w - (double)cg.W);

        return over;
    }

    /// Cuts one column of an overlap-free layout and separates the parts again, over all columns.
    bool cut_column(
        const StripSolution& sol,
        const std::vector<f32>& column_walls,
        int column,
        f32 step
    ) {
        rx->rollback(sol, nullptr);
        walls = column_walls;
        std::vector<f32> cut = column_walls;
        cut[(usize)column] = std::max(cg.W, cut[(usize)column] - step);
        set_walls(std::move(cut), column);

        return attempt(mp.tries, at_sheet());
    }

    /// Shrinks the over-wide columns, drawn by their excess, until all have the width of the sheet.
    void shrink_columns() {
        const f32 base = mp.step * cg.W;
        f32 least = base;

        for (usize i = 0; i < mp.bisect; ++i)
            least *= 0.5f;

        std::vector<f32> steps((usize)k, base);

        while (!halt && feas_x > 0.0f) {
            const int c = draw_column(excesses(feas_walls));

            if (c < 0)
                break;

            f32& step = steps[(usize)c];

            if (cut_column(
                    feas_sol,
                    feas_walls,
                    c,
                    step
                )) {
                feas_x = excess();
                feas_sol = rx->prob.save();
                feas_walls = walls;
                ++n_shrink_ok;
                log_squeeze("ok", c, step);
                step = std::min(step * 1.5f, mp.step_cap * cg.W);
            } else if (!halt) {
                ++n_shrink_fail;
                log_squeeze("fail", c, step);
                step = std::max(step * 0.5f, least);
            }
        }
    }

    /// Makes the columns narrower in steps that get smaller. Now and then one gets wider again and
    /// similar parts change sheets. After the squeeze of Dunnock (Fornlund, arXiv:2612.29492,
    /// 2026), written from the description in the paper.
    void run_schedule_kick() {
        std::vector<f32> steps((usize)k, mp.cut0 * cg.W);

        if (id == 0 && g_ms_step_carry.size() == (usize)k)
            for (int j = 0; j < k; ++j)
                steps[(usize)j] =
                    std::min(mp.cut0, std::max(mp.cut_min, 2.0f * g_ms_step_carry[(usize)j])) *
                    cg.W;

        cut_and_kick(steps);

        if (id != 0)
            return;

        g_ms_step_carry.clear();

        for (f32 step : steps)
            g_ms_step_carry.push_back(step / cg.W);
    }

    /// steps: the next cut of every column.
    void cut_and_kick(std::vector<f32>& steps) {
        StripSolution cur_sol = feas_sol;
        std::vector<f32> cur_walls = feas_walls;
        usize fails = 0;

        while (!halt && feas_x > 0.0f && excess_of(cur_walls) > 0.0) {
            const int c = draw_column(excesses(cur_walls));
            f32& step = steps[(usize)c];

            if (cut_column(
                    cur_sol,
                    cur_walls,
                    c,
                    step
                )) {
                cur_sol = rx->prob.save();
                cur_walls = walls;
                ++n_shrink_ok;
                keep_if_narrower(cur_sol);
                log_squeeze("ok", c, step);
                continue;
            }

            if (halt)
                break;

            ++n_shrink_fail;
            ++fails;
            log_squeeze("fail", c, step);
            step = std::max(step * 0.5f, mp.cut_min * cg.W);

            if (mp.kick_every > 0 && fails % mp.kick_every == 0 &&
                kick_column(cur_sol, cur_walls, c)) {
                step = mp.cut0 * cg.W;
                log_squeeze("kick", c, mp.kick * cg.W);
            }
        }
    }

    /// More width for the column, and pairs of look-alikes trade places. Any part may be the first
    /// of a pair, the layout has no colliders yet.
    bool kick_column(StripSolution& cur_sol, std::vector<f32>& cur_walls, int column) {
        rx->rollback(cur_sol, nullptr);
        walls = cur_walls;
        std::vector<f32> wider = cur_walls;
        wider[(usize)column] += mp.kick * cg.W;
        set_walls(std::move(wider), -1);

        for (usize i = 0; i < mp.kick_swaps; ++i) {
            std::vector<PartKey> all;
            layout().placed_parts.for_each([&](PartKey pk, const PlacedPart&) {
                all.push_back(pk);
            });

            if (all.empty())
                break;

            trade_places(all[rx->rng.random_range_usize(0, all.size())]);
        }

        if (!attempt(mp.tries, false))
            return false;

        cur_sol = rx->prob.save();
        cur_walls = walls;

        return true;
    }

    /// A column with a chance as large as its weight, -1 when all weights are 0.
    int draw_column(const std::vector<double>& weights) {
        double total = 0.0;

        for (double weight : weights)
            total += weight;

        double left = (double)rx->rng.gen_f32() * total;
        int drawn = -1;

        for (int j = 0; j < (int)weights.size(); ++j) {
            if (weights[(usize)j] <= 0.0)
                continue;

            drawn = j;

            if (left < weights[(usize)j])
                break;

            left -= weights[(usize)j];
        }

        return drawn;
    }

    void keep_if_narrower(const StripSolution& sol) {
        if (!(excess() < feas_x))
            return;

        feas_x = excess();
        feas_sol = sol;
        feas_walls = walls;
    }

    /// The search from start to end.
    void run() {
        round0 = g_iter_count;
        t0 = now_seconds();
        next_sync = g_iter_count + mp.slice;

        if (mp.verbose >= 2)
            for (PartKey pk : colliders()) {
                const PlacedPart& pi = layout().placed_parts[pk];
                std::cerr << "[ms] start collider: part " << pi.part_id << " column "
                          << column_of(cg, pi.shape->centroid().x, k) << " container "
                          << std::defaultfloat << std::setprecision(4)
                          << (double)rx->ct.get_container_loss(pk) << " keep-out "
                          << std::defaultfloat << std::setprecision(4)
                          << (double)rx->ct.hole_collisions[rx->ct.idx_of(pk)].loss << " pairs:";
                layout().placed_parts.for_each([&](PartKey o, const PlacedPart& po) {
                    if (o != pk && rx->ct.get_pair_loss(pk, o) > 0.0f)
                        std::cerr << " " << po.part_id << "(" << std::defaultfloat
                                  << std::setprecision(4) << (double)rx->ct.get_pair_loss(pk, o)
                                  << ")";
                });
                std::cerr << " bbox x " << std::fixed << std::setprecision(1)
                          << (double)pi.shape->bbox.x_min << ".." << std::fixed
                          << std::setprecision(1) << (double)pi.shape->bbox.x_max << "\n";
            }

        if (mp.strategy == 1)
            run_squeeze();
        else if (attempt(0, true)) {
            solved = true;
            solved_sol = rx->prob.save();
        }

        if (solved && mp.verbose)
            std::cerr << "[ms] chain " << id
                      << " SOLVED round=" << (unsigned long long)(g_iter_count - round0)
                      << " relax=" << n_relax << " t=" << std::fixed << std::setprecision(1)
                      << now_seconds() - t0 << "s\n";

        if (sync)
            sync->finish(solved);
    }
};

} // namespace nest_physics
