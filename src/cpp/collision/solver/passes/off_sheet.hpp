// Does a placed part lie on its sheet? One rule for the pass that takes parts off and for the final
// check.
#pragma once
#include "sheet_set.hpp"

namespace nest_physics {

/// Over the edge of the sheet it lies on (not of the first one, sizes may differ), or on one of its
/// keep-outs.
inline bool off_sheet(const Polygon& outline, int sheet, const SheetSet& sheets) {
    const auto [width, height] = sheets.size_of(sheet);
    const f32 slack = bounds_tol(width, height, outline.diameter);
    const Rect& b = outline.bbox;

    if (b.x_min < -slack || b.y_min < -slack || b.x_max > width + slack || b.y_max > height + slack)
        return true;

    if (const std::vector<Polygon>* keepouts = sheets.keepouts_of(sheet))
        for (const Polygon& k : *keepouts)
            if (bbox_overlap(b, k.bbox) && brute_overlap(outline, k))
                return true;

    return false;
}

} // namespace nest_physics
