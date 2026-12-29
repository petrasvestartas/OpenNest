// What follows the search: the passes in their order, the verdict, and the poses for the caller.
#pragma once
#include <iomanip>
#include <iostream>
#include "../passes/drop_invalid.hpp"
#include "../passes/fill_cavities.hpp"
#include "../passes/fill_gaps.hpp"
#include "../passes/hole_pairs.hpp"
#include "../passes/verify_layout.hpp"
#include "prepare_parts.hpp"

namespace nest_physics {

/// Puts the riders into the holes of their hosts. One whose host has no sheet has none either.
inline void seat_riders(
    Sheets& layout, const std::vector<HolePair>& riders, const PreparedParts& prepared
) {
    for (const HolePair& rider : riders) {
        const auto host = std::find_if(
            layout.placements.begin(), layout.placements.end(), [&](const SheetPlacement& p) {
                return (int)p.color_id == rider.host;
            }
        );

        if (host == layout.placements.end() || host->sheet < 0)
            continue;

        RigidTransform in_host = rider.rel;
#if defined(NP_TEST_SEAMS)
        if (g_test_poke > 0.0f)
            in_host.tx += g_test_poke * rider.hole_w; // as in fill_cavities
#endif
        SheetPlacement seated;
        seated.color_id = (usize)rider.small;
        seated.sheet = host->sheet;
        seated.d_transf = in_host.compose().transform(host->d_transf.compose()).decompose();
        seated.verts = prepared.parts[(usize)rider.small]
                           .first.collision_shape->transform_clone(seated.d_transf.compose())
                           .vertices;
        layout.placements.push_back(std::move(seated));
    }
}

/// Every pass moves or adds a part only to a place that is checked, so none can make a layout
/// invalid.
inline void run_passes(
    Sheets& layout,
    const NestInput& in,
    const SolveSettings& settings,
    const PreparedParts& prepared,
    const SheetSet& sheets
) {
    // The searches from given poses move the parts themselves, or report them as missing.
    const bool from_poses = in.warm || in.multi;

    if (!from_poses && settings.fill_holes && !g_options.holes_first)
        fill_cavities(
            layout,
            prepared.parts,
            prepared.holes,
            sheets
        );

    if (!from_poses)
        fill_sheet_gaps(layout, prepared.parts, sheets);
#if defined(NP_TEST_SEAMS)
    shift_rightmost(layout, prepared.parts, sheets);
#endif
    // The state np_nest_multi continues from is no result: it may overlap or stand out of its
    // sheet.
    if (!(in.multi && in.multi->emit))
        drop_invalid_placements(layout, prepared.parts, sheets);

    if (!from_poses)
        place_leftovers(
            layout,
            prepared.parts,
            sheets,
            settings.max_sheets
        );
}

inline int count_mandatory(const NestInput& in) {
    int count = 0;

    if (in.part_priority)
        for (int i = 0; i < in.part_count; ++i)
            count += in.part_priority[i] > 0;

    return count;
}

/// For np_last_quality: measured on the layout the caller gets, after all passes.
inline void publish_quality(
    const Sheets& layout,
    const NestInput& in,
    const PreparedParts& prepared,
    const SheetSet& sheets
) {
    const LayoutFaults faults = verify_layout(
        layout,
        prepared.parts,
        prepared.holes,
        sheets
    );
    int unplaced = in.part_count;

    for (const SheetPlacement& p : layout.placements)
        unplaced -= p.sheet >= 0;

    g_q_overlap_pairs.store(faults.overlaps, std::memory_order_relaxed);
    g_q_out_of_bounds.store(faults.off_sheet, std::memory_order_relaxed);
    g_q_unplaced.store(std::max(unplaced, 0), std::memory_order_relaxed);
    g_q_cancelled.store(
        g_cancel.load(std::memory_order_relaxed) ? 1 : 0, std::memory_order_relaxed
    );
}

/// For np_last_prio: the mandatory parts of the input without a sheet, whatever the reason, and the
/// areas.
inline void publish_priority(
    const Sheets& layout,
    const NestInput& in,
    const SolveSettings& settings,
    const PreparedParts& prepared,
    const SheetSet& sheets
) {
    double offered = 0.0;
    double placed = 0.0;

    for (const auto& [part, demand] : prepared.parts)
        offered += (double)part.area();

    const int mandatory = count_mandatory(in);
    int on_sheet = 0;

    for (const SheetPlacement& p : layout.placements) {
        if (p.sheet < 0 || p.color_id >= prepared.parts.size())
            continue;

        placed += (double)prepared.parts[p.color_id].first.area();
        on_sheet += in.part_priority && in.part_priority[prepared.input_index[p.color_id]] > 0;
    }

    g_p_missing.store(mandatory - on_sheet, std::memory_order_relaxed);
    g_p_placed_area.store(placed, std::memory_order_relaxed);
    g_p_offered_area.store(offered, std::memory_order_relaxed);

    if (settings.by_priority)
        std::cerr << "[np] prio verdict: mandatory placed " << on_sheet << "/" << mandatory
                  << " (missing " << mandatory - on_sheet << "), placed area " << std::fixed
                  << std::setprecision(1)
                  << 100.0 * placed / ((double)sheets.width * (double)sheets.height)
                  << "% of sheet 0, " << layout.placements.size() << "/" << in.part_count
                  << " parts, retries " << g_prio_retries.load(std::memory_order_relaxed)
                  << ", strip runs " << g_prio_runs.load(std::memory_order_relaxed) << "\n";
}

/// One rigid move for the outline as given: to its centre, then to its place.
inline RigidTransform pose_as_given(const RigidTransform& placed, Point centre) {
    return AffineTransform::from_translation(-centre.x, -centre.y)
        .transform(placed.compose())
        .decompose();
}

/// No part placed.
inline void clear_poses(int part_count, const NestOutput& out) {
    for (int i = 0; i < part_count; ++i) {
        if (out.tx)
            out.tx[i] = 0.0;

        if (out.ty)
            out.ty[i] = 0.0;

        if (out.angle)
            out.angle[i] = 0.0;

        if (out.sheet)
            out.sheet[i] = -1;
    }

    if (out.sheets_used)
        *out.sheets_used = 0;
}

/// Writes the layout for the parts as given.
inline void write_result(
    const Sheets& layout, const PreparedParts& prepared, const NestOutput& out
) {
    for (const SheetPlacement& p : layout.placements) {
        if (p.color_id >= prepared.input_index.size())
            continue;

        const int i = prepared.input_index[p.color_id];
        const RigidTransform pose = pose_as_given(p.d_transf, prepared.centre[p.color_id]);

        if (out.angle)
            out.angle[i] = (double)pose.rotation;

        if (out.tx)
            out.tx[i] = (double)pose.tx;

        if (out.ty)
            out.ty[i] = (double)pose.ty;

        if (out.sheet)
            out.sheet[i] = p.sheet;
    }

    if (out.sheets_used)
        *out.sheets_used = layout.n_sheets;
}

} // namespace nest_physics
