// The C functions of the tidy finish, of fewer sheets and of pairs.
#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../on_core_capi.h"
#include "../cutting/check_cuts.h"
#include "tools.h"

using namespace on_core;

namespace {

/// The rings of `count` owners, one after the other.
std::vector<PartRings> read_rings(
    int count,
    const int* ring_counts,
    const int* sizes,
    const double* at
) {
    std::vector<PartRings> out(count);

    for (int k = 0; k < count; k++)
        for (int r = 0; r < ring_counts[k]; r++) {
            const int size = *sizes++;

            if (size < 0)
                throw std::invalid_argument("ring size");

            out[k].emplace_back(at, at + 2 * size);
            at += 2 * size;
        }

    return out;
}

/// The settings of the tidy finish from the C interface.
TidySettings from_c(const on_tidy_settings& settings) {
    TidySettings s;
    s.gap = settings.gap;
    s.edge_gap = settings.edge_gap;
    s.tolerance = settings.tolerance;
    s.passes = settings.passes;
    s.pairs = settings.pairs != 0;
    s.work = settings.work;
    s.solid_parts = (settings.reserved & 1) != 0;

    return s;
}

} // namespace

ON_API int on_tidy_layout(
    int group_count,
    const int* group_ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* group_rotations,
    int sheet_count,
    const int* sheet_ring_counts,
    const int* sheet_ring_sizes,
    const double* sheet_xy,
    int copy_count,
    const int* copy_groups,
    const int* copy_sheets,
    const int* copy_mirrored,
    double* angle,
    double* tx,
    double* ty,
    const on_tidy_settings* settings,
    on_tidy_report* report
) try {
    if (group_count < 0 || sheet_count < 0 || copy_count < 0 || !settings ||
        settings->struct_size < static_cast<int>(sizeof(on_tidy_settings)) ||
        (group_count > 0 && (!group_ring_counts || !ring_sizes || !xy)) ||
        (sheet_count > 0 && (!sheet_ring_counts || !sheet_ring_sizes || !sheet_xy)) ||
        (copy_count > 0 && (!copy_groups || !copy_sheets || !angle || !tx || !ty)))
        return ON_ERR_INPUT;

    std::vector<PartRings> rings = read_rings(
        group_count,
        group_ring_counts,
        ring_sizes,
        xy
    );
    std::vector<TidyGroup> groups(group_count);

    for (int g = 0; g < group_count; g++)
        groups[g] = {std::move(rings[g]), group_rotations ? group_rotations[g] : 0};

    rings = read_rings(
        sheet_count,
        sheet_ring_counts,
        sheet_ring_sizes,
        sheet_xy
    );
    std::vector<TidySheet> sheets(sheet_count);

    for (int s = 0; s < sheet_count; s++)
        sheets[s].rings = std::move(rings[s]);

    std::vector<TidyCopy> copies(copy_count);

    for (int k = 0; k < copy_count; k++) {
        if (std::isnan(angle[k]) || std::isnan(tx[k]) || std::isnan(ty[k]))
            return ON_ERR_INPUT;

        copies[k] = {copy_groups[k],
            copy_sheets[k],
            copy_mirrored && copy_mirrored[k] != 0,
            angle[k],
            tx[k],
            ty[k]};
    }

    const TidyReport r = tidy_layout(
        groups,
        sheets,
        copies,
        from_c(*settings)
    );

    for (int k = 0; k < copy_count; k++) {
        angle[k] = copies[k].angle;
        tx[k] = copies[k].tx;
        ty[k] = copies[k].ty;
    }

    if (report)
        *report = {r.contact_before,
            r.contact_after,
            r.moved,
            r.paired};

    return r.moved;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_nest_tidy(
    on_nest* job,
    const on_tidy_settings* settings,
    int rotations,
    on_tidy_report* report
) {
    return guarded(job, [&] {
        if (!settings || settings->struct_size < static_cast<int>(sizeof(on_tidy_settings)))
            throw std::invalid_argument("on_tidy_settings.struct_size is not set.");
        TidySettings s;
        s.gap = settings->gap;
        s.edge_gap = settings->edge_gap;
        s.tolerance = settings->tolerance;
        s.passes = settings->passes;
        s.pairs = settings->pairs != 0;
        s.work = settings->work;
        s.solid_parts = (settings->reserved & 1) != 0;
        s.fill = static_cast<TidyFill>((settings->reserved >> 1) & 3);
        s.free_sheets = (settings->reserved & 8) != 0;
        const TidyReport r = job->tidy(s, rotations);
        if (report)
            *report = {r.contact_before,
                r.contact_after,
                r.moved,
                r.paired};
        return r.moved;
    });
}

ON_API int on_nest_few_parts(on_nest* job, int input_order) {
    return guarded(job, [&] {
        if (input_order == 0 && job->few_parts())
            return 1;

        return 0;
    });
}

ON_API int on_nest_fewer_sheets(on_nest* job, const on_groups_settings* settings) {
    return guarded(job, [&] {
        if (!settings || settings->struct_size < static_cast<int>(sizeof(on_groups_settings)))
            throw std::invalid_argument("on_groups_settings.struct_size is not set.");
        if (settings->input_order)
            return 0;
        FewPartsSettings s;
        s.search.seed = settings->seed;
        s.search.seconds = settings->seconds;
        s.search.work = settings->work;
        s.rotations = settings->rotations;
        s.solid_parts = settings->solid_parts != 0;
        s.nc_solve = settings->nc_solve;
        s.together = (settings->reserved & 1) != 0;
        return job->fewer_sheets(s);
    });
}

ON_API int on_pair_block(
    int ring_count,
    const int* ring_sizes,
    const double* xy,
    int rotations,
    double gap,
    int max_points,
    double* out_xy,
    double* out8
) try {
    if (ring_count <= 0 || !ring_sizes || !xy || !out8 || max_points < 0 ||
        (max_points > 0 && !out_xy))
        return ON_ERR_INPUT;

    TidyGroup group;
    group.rotations = rotations;

    for (int r = 0; r < ring_count; xy += 2 * ring_sizes[r++]) {
        if (ring_sizes[r] < 0)
            return ON_ERR_INPUT;

        group.rings.emplace_back(xy, xy + 2 * ring_sizes[r]);
    }

    const PairBlock b = pair_block(group, gap);
    const double values[8] = {b.angle,
        b.turn,
        b.dx,
        b.dy,
        b.fill,
        b.single_fill,
        b.rectangle ? 1.0 : 0.0,
        0.0};
    std::copy(values, values + 8, out8);

    if (!b.ok)
        return 0;

    const int n = static_cast<int>(b.outline.size() / 2);

    if (n > max_points)
        return -n;

    std::copy(b.outline.begin(), b.outline.end(), out_xy);

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}
