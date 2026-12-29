// Every large part in exactly one group that fits: the choices with the fewest sheets.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include "group_tests.hpp"

namespace nest_physics {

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

} // namespace nest_physics
