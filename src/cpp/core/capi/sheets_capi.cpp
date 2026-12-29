// The C functions that lay out sheets, and of boxes.
#include <algorithm>
#include <cmath>
#include <vector>

#include "../on_core_capi.h"
#include "../geometry/box_packing.h"
#include "../geometry/oriented_box.h"
#include "../job/sheet_layout.h"
#include "tools.h"

using namespace on_core;

ON_API int on_frame_keepouts(
    int n,
    const double* xy,
    int max_out,
    int* out_counts,
    double* out_xy
) try {
    if (n < 0 || !xy || !out_counts || !out_xy)
        return ON_ERR_INPUT;

    const std::vector<std::vector<double>> pieces = frame_keepouts(n, xy);
    const int count = static_cast<int>(pieces.size());

    if (count > max_out)
        return -count;

    for (int k = 0; k < count; k++) {
        out_counts[k] = static_cast<int>(pieces[k].size() / 2);
        std::copy(pieces[k].begin(), pieces[k].end(), out_xy + 8 * k);
    }

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_grid(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
) try {
    if (source_count < 1 || !widths || !heights || row_count_count < 1 || !row_counts ||
        count < 0 || !out_dx || !out_dy)
        return ON_ERR_INPUT;

    sheet_grid(
        std::vector<double>(widths, widths + source_count),
        std::vector<double>(heights, heights + source_count),
        gap_x,
        std::vector<int>(row_counts, row_counts + row_count_count),
        count,
        out_dx,
        out_dy
    );

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_grid_clear(
    int source_count,
    const double* widths,
    const double* heights,
    double gap_x,
    int row_count_count,
    const int* row_counts,
    int count,
    double* out_dx,
    double* out_dy
) try {
    if (source_count < 1 || !widths || !heights || row_count_count < 1 || !row_counts ||
        count < 0 || !out_dx || !out_dy)
        return ON_ERR_INPUT;

    sheet_grid(
        std::vector<double>(widths, widths + source_count),
        std::vector<double>(heights, heights + source_count),
        gap_x,
        std::vector<int>(row_counts, row_counts + row_count_count),
        count,
        out_dx,
        out_dy,
        true
    );

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_places(
    int kept,
    int source_count,
    const on_sheet_source* sources,
    const int* row_counts,
    const int* ring_sizes,
    const double* xy,
    int max_out,
    double* out_moves
) try {
    if (kept < 0 || source_count < 0 || (source_count && !sources) || !ring_sizes || !xy ||
        !out_moves)
        return ON_ERR_INPUT;

    std::vector<SheetSource> all;
    int rings_count = kept;

    for (int s = 0; s < source_count; s++) {
        const on_sheet_source& o = sources[s];

        if (o.offcuts < 0 || o.sheets < 0 || o.row_count_count < 0 ||
            (o.row_count_count && !row_counts))
            return ON_ERR_INPUT;

        all.push_back(
            {o.offcuts,
                o.sheets,
                o.count,
                o.likely,
                o.as_drawn != 0,
                o.gap_x,
                o.gap_y,
                std::vector<int>(row_counts, row_counts + o.row_count_count)}
        );

        if (o.row_count_count)
            row_counts += o.row_count_count;

        rings_count += o.offcuts + o.sheets;
    }

    std::vector<std::vector<double>> rings;

    for (int r = 0; r < rings_count; r++) {
        if (ring_sizes[r] < 3)
            return ON_ERR_INPUT;

        rings.emplace_back(xy, xy + 2 * ring_sizes[r]);
        xy += 2 * ring_sizes[r];
    }

    return emit(
        sheet_places(rings, kept, all),
        2,
        max_out,
        out_moves
    );
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheets_as_needed(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    const int* open,
    const double* gaps,
    double margin,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int max_out,
    int* out_sheets,
    double* out_moves
) try {
    if (sheet_count < 1 || !ring_counts || !ring_sizes || !xy || !open || !(margin >= 0) ||
        part_count < 1 || !part_boxes || !copies || !out_sheets || !out_moves)
        return ON_ERR_INPUT;

    std::vector<std::vector<std::vector<double>>> sheets(sheet_count);

    for (int s = 0; s < sheet_count; s++) {
        if (ring_counts[s] < 1)
            return ON_ERR_INPUT;

        for (int r = 0; r < ring_counts[s]; r++, xy += 2 * *ring_sizes++) {
            if (*ring_sizes < 3)
                return ON_ERR_INPUT;

            sheets[s].emplace_back(xy, xy + 2 * *ring_sizes);
        }
    }

    const std::vector<SheetCopy> all = sheets_as_needed(
        sheets,
        std::vector<char>(open, open + sheet_count),
        gaps ? std::vector<double>(gaps, gaps + sheet_count)
             : std::vector<double>(sheet_count, -1.0),
        margin,
        part_count,
        part_boxes,
        copies,
        strict != 0
    );
    const int count = static_cast<int>(all.size());

    if (count > max_out)
        return -count;

    for (const SheetCopy& c : all) {
        *out_sheets++ = c.sheet;
        *out_moves++ = c.dx;
        *out_moves++ = c.dy;
    }

    return count;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_usable_sheets(
    int sheet_count,
    const int* ring_counts,
    const int* ring_sizes,
    const double* xy,
    double margin,
    int* out_problem
) try {
    if (sheet_count < 1 || !ring_counts || !ring_sizes || !xy || !out_problem)
        return ON_ERR_INPUT;

    int usable = 0;

    for (int s = 0; s < sheet_count; s++) {
        std::vector<std::vector<double>> rings;

        for (int r = 0; r < ring_counts[s]; r++, xy += 2 * *ring_sizes++) {
            if (*ring_sizes < 3)
                return ON_ERR_INPUT;

            rings.emplace_back(xy, xy + 2 * *ring_sizes);
        }

        out_problem[s] = sheet_problem(rings, margin);
        usable += out_problem[s] == 0;
    }

    return usable;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_oriented_box(
    int n,
    const double* xyz,
    const double* plane,
    int plane_ok,
    double* out_xyz
) try {
    if (n < 1 || !xyz || !plane || !out_xyz)
        return ON_ERR_INPUT;

    const auto axis = [&](int i) {
        return Vec3{plane[3 * i], plane[3 * i + 1], plane[3 * i + 2]};
    };

    for (const Vec3& c : oriented_box(
             n,
             xyz,
             {axis(0),
                 axis(1),
                 axis(2),
                 axis(3)},
             plane_ok != 0
         ))
        out_xyz = std::copy(c.begin(), c.end(), out_xyz);

    return 0;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_pack_boxes(
    const double* bin,
    int n,
    const double* boxes,
    int tilt,
    int shuffles,
    int max_bins,
    int* out_bin,
    double* out_placed
) try {
    if (!bin || n < 0 || !boxes || shuffles < 0 || max_bins < 1 || !out_bin || !out_placed)
        return ON_ERR_INPUT;

    for (int k = 0; k < 3; k++)
        if (!(bin[k] > 0) || !std::isfinite(bin[k]))
            return ON_ERR_INPUT;

    std::vector<PackItem> items(n);

    for (int i = 0; i < n; i++, boxes += 3) {
        for (int k = 0; k < 3; k++)
            if (!(boxes[k] >= 0) || !std::isfinite(boxes[k]))
                return ON_ERR_INPUT;

        items[i].width = boxes[0];
        items[i].height = boxes[1];
        items[i].depth = boxes[2];
    }

    const int bins = pack_boxes(
        bin[0],
        bin[1],
        bin[2],
        items,
        tilt != 0,
        shuffles,
        max_bins
    );

    for (int i = 0; i < n; i++) {
        const PackItem& p = items[i];
        out_bin[i] = p.bin;

        for (const double v : {p.x,
                 p.y,
                 p.z,
                 p.width,
                 p.height,
                 p.depth})
            *out_placed++ = v;
    }

    return bins;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_sheet_copies(double part_area, double sheet_area) {
    return sheet_copies(part_area, sheet_area);
}

ON_API int on_sheet_supply(
    int sheet_count,
    const double* sheet_boxes,
    const double* sheet_fill,
    int part_count,
    const double* part_boxes,
    const int* copies,
    int strict,
    int at_least,
    int* out_expected
) {
    if (sheet_count < 1 || part_count < 0 || !sheet_boxes || !sheet_fill ||
        (part_count && (!part_boxes || !copies)))
        return ON_ERR_INPUT;

    int expected = 0;
    const int count = sheet_supply(
        sheet_count,
        sheet_boxes,
        sheet_fill,
        part_count,
        part_boxes,
        copies,
        strict != 0,
        at_least,
        expected
    );

    if (out_expected)
        *out_expected = expected;

    return count;
}

ON_API int on_overflow_row(
    const double* sheets_box,
    int count,
    const double* part_boxes,
    double* out_moves
) {
    if (count < 0 || !part_boxes || !out_moves)
        return ON_ERR_INPUT;

    overflow_row(
        sheets_box,
        count,
        part_boxes,
        out_moves
    );

    return count;
}

ON_API int on_slit_cuts(
    double p0,
    double p1,
    double q0,
    double q1,
    int* out_cut_p,
    int* out_cut_q
) {
    SlitCut p;
    SlitCut q;
    const bool meet = slit_cuts(
        p0,
        p1,
        q0,
        q1,
        p,
        q
    );

    if (out_cut_p)
        *out_cut_p = static_cast<int>(p);

    if (out_cut_q)
        *out_cut_q = static_cast<int>(q);

    if (meet)
        return 1;

    return 0;
}
