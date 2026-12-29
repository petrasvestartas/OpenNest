// Pass after the nest: a part that does not lie wholly on its sheet is taken off.
#pragma once
#include "off_sheet.hpp"
#include "verdict.hpp"

namespace nest_physics {

/// The search can leave a part that fits nowhere on a sheet all the same, hanging over the edge or
/// on a keep-out. The host lays parts without a sheet out beside the sheets.
inline void drop_invalid_placements(
    Sheets& layout, const std::vector<std::pair<Part, usize>>& parts, const SheetSet& sheets
) {
    if (!g_options.drop_invalid)
        return;

    const usize before = layout.placements.size();
    std::erase_if(layout.placements, [&](const SheetPlacement& p) {
        return off_sheet(
            parts[p.color_id].first.collision_shape->transform_clone(p.d_transf.compose()), p.sheet,
            sheets
        );
    });
    const usize dropped = before - layout.placements.size();
    g_q_demoted.fetch_add((int)dropped, std::memory_order_relaxed);

    if (dropped > 0)
        recount_sheets(layout, sheets);
}

} // namespace nest_physics
