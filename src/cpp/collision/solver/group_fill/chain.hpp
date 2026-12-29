// One choice of groups filled up with the small parts, sheet after sheet.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <map>
#include <utility>
#include <vector>

#include "holes_and_rest.hpp"

namespace nest_physics {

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

} // namespace nest_physics
