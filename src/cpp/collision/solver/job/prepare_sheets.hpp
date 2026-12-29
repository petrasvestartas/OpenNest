// From the outlines of the sheets as given to the sheets of the solver.
#pragma once
#include "../passes/sheet_set.hpp"
#include "nest_input.hpp"
#include "outlines.hpp"

namespace nest_physics {

/// Every sheet is the box around its outline, with the lower left corner as its origin; its holes
/// are keep-outs.
inline SheetSet prepare_sheets(const NestInput& in) {
    SheetSet sheets;
    sheets.dims.reserve((usize)in.sheet_count);
    sheets.keepouts.resize((usize)in.sheet_count);
    bool any_keepout = false;
    int outline_at = 0;
    int hole_at = 0;
    int hole = 0;

    for (int s = 0; s < in.sheet_count; ++s) {
        f32 x0 = F32_MAX;
        f32 y0 = F32_MAX;
        f32 x1 = F32_MIN;
        f32 y1 = F32_MIN;

        for (const Point& p : read_poly(in.sheet_xy, in.sheet_sizes[s], outline_at)) {
            x0 = min_f(x0, p.x);
            y0 = min_f(y0, p.y);
            x1 = max_f(x1, p.x);
            y1 = max_f(y1, p.y);
        }

        sheets.dims.push_back({x1 - x0, y1 - y0});
        int holes;

        if (in.sheet_hole_counts)
            holes = in.sheet_hole_counts[s];
        else
            holes = 0;

        for (int h = 0; h < holes; ++h) {
            std::vector<Point> ring =
                read_poly(in.sheet_hole_xy, in.sheet_hole_sizes[hole++], hole_at);

            for (Point& p : ring) {
                p.x -= x0;
                p.y -= y0;
            }

            any_keepout |= add_polygon(sheets.keepouts[(usize)s], std::move(ring));
        }
    }

    sheets.width = sheets.dims[0].first;
    sheets.height = sheets.dims[0].second;

    if (!any_keepout)
        sheets.keepouts.clear();

    return sheets;
}

} // namespace nest_physics
