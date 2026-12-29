// The C functions of cut lines, kerf and labels.
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "../on_core_capi.h"
#include "../cutting/kerf.h"
#include "tools.h"

using namespace on_core;

ON_API int on_cut_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double tolerance,
    int order,
    int max_lines,
    int* out_sizes,
    int* out_sheets,
    int* out_sources,
    int max_points,
    int* out_points,
    int max_shared,
    int* out_shared,
    on_cut_report* report
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy)) || !report || std::isnan(tolerance))
        return ON_ERR_INPUT;

    CutReport r;
    const std::vector<CutLine> lines = cut_lines(
        count,
        sizes,
        xy,
        kinds,
        sheets,
        tolerance,
        order ? CutOrder::Travel : CutOrder::Input,
        r
    );
    const int n = static_cast<int>(lines.size());
    const int shared = static_cast<int>(r.shared.size() / 2);
    int points = 0;

    for (const CutLine& l : lines)
        points += static_cast<int>(l.points.size());

    *report = {r.length_before,
        r.length_after,
        r.sheet_edge,
        r.travel,
        r.tolerance,
        r.starts_before,
        n,
        points,
        shared};

    if (n > max_lines || points > max_points || shared > max_shared)
        return -n;

    if (n > 0 &&
        (!out_sizes || !out_sheets || !out_sources || !out_points || (shared > 0 && !out_shared)))
        return ON_ERR_INPUT;

    std::copy(r.shared.begin(), r.shared.end(), out_shared);

    for (int k = 0; k < n; k++) {
        out_sizes[k] = static_cast<int>(lines[k].points.size());
        out_sheets[k] = lines[k].sheet;
        out_sources[k] = lines[k].source;
        out_points = std::copy(lines[k].points.begin(), lines[k].points.end(), out_points);
    }

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

namespace {

on_label to_c(const Label& l) {
    return {l.x,
        l.y,
        l.dx,
        l.dy,
        l.height,
        static_cast<int>(l.state),
        0};
}

} // namespace

ON_API int on_place_labels(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const double* text_boxes,
    double height,
    double min_height,
    on_label* out,
    double* out_heights
) try {
    if (part_count < 0 ||
        (part_count > 0 && (!line_counts || !sizes || !xy || !text_boxes || !out)))
        return ON_ERR_INPUT;

    if (std::isnan(height) || std::isnan(min_height))
        return ON_ERR_INPUT;

    const std::vector<LabelPart> parts = label_parts(
        part_count,
        line_counts,
        sizes,
        xy,
        kinds
    );

    if (height <= 0)
        height = label_height(parts);

    if (min_height <= 0)
        min_height = height / 4;

    min_height = std::min(min_height, height);
    int placed = 0;

    for (int i = 0; i < part_count; i++) {
        const Label label = place_label(
            parts[i], {text_boxes[2 * i], text_boxes[2 * i + 1]},
            height,
            min_height
        );
        placed += label.state == LabelState::Inside;
        out[i] = to_c(label);
    }

    if (out_heights) {
        out_heights[0] = height;
        out_heights[1] = min_height;
    }

    return placed;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_move_label(const on_label* label, const on_placement* move, on_label* out) {
    if (!label || !move || !out)
        return ON_ERR_INPUT;

    Label l;
    l.x = label->x;
    l.y = label->y;
    l.dx = label->dx;
    l.dy = label->dy;
    l.height = label->height;
    l.state = static_cast<LabelState>(label->state);
    *out = to_c(move_label(
        l,
        move->m00,
        move->m01,
        move->m10,
        move->m11,
        move->tx,
        move->ty
    ));

    return 0;
}

ON_API int on_labels_beside(
    int part_count,
    const int* line_counts,
    const int* sizes,
    const double* xy,
    int label_count,
    const int* label_parts_of,
    const double* text_boxes,
    on_label* labels
) try {
    if (part_count < 0 || label_count < 0 || (part_count > 0 && (!line_counts || !sizes || !xy)))
        return ON_ERR_INPUT;

    if (label_count > 0 && (!label_parts_of || !text_boxes || !labels))
        return ON_ERR_INPUT;

    const std::vector<LabelPart> parts = label_parts(
        part_count,
        line_counts,
        sizes,
        xy,
        nullptr
    );
    std::vector<Label> taken;
    std::vector<TextBox> boxes;

    for (int k = 0; k < label_count; k++) {
        if (label_parts_of[k] < 0 || label_parts_of[k] >= part_count)
            return ON_ERR_INPUT;

        const TextBox box{text_boxes[2 * k], text_boxes[2 * k + 1]};
        const Label label = label_beside(
            parts,
            label_parts_of[k],
            box,
            labels[k].height,
            taken,
            boxes
        );
        labels[k] = to_c(label);

        if (label.state != LabelState::Beside)
            continue;

        taken.push_back(label);
        boxes.push_back(box);
    }

    return static_cast<int>(taken.size());
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}

ON_API int on_nest_cuts(
    on_nest* job,
    int* out_counts,
    on_cut_ring* out_rings,
    double* out_xyz
) {
    return guarded(job, [&] {
        if (!out_counts)
            throw std::invalid_argument("on_nest_cuts needs out_counts.");
        int stride;

        if (out_rings)
            stride = out_rings->struct_size;
        else
            stride = 0;

        if (out_rings && stride < static_cast<int>(sizeof(on_cut_ring)))
            throw std::invalid_argument("on_cut_ring.struct_size is not set.");
        out_counts[0] = out_counts[1] = 0;
        for (const NestJob::CutRing& ring : job->lines_to_cut()) {
            const int points = static_cast<int>(ring.points.size());
            if (out_rings) {
                const on_cut_ring entry{stride,
                    ring.part,
                    ring.copy,
                    ring.sheet,
                    ring.hole,
                    points};
                std::memcpy(
                    reinterpret_cast<char*>(out_rings) +
                        static_cast<size_t>(stride) * static_cast<size_t>(out_counts[0]),
                    &entry, sizeof entry
                );
            }
            if (out_xyz)
                for (const Point3& p : ring.points) {
                    *out_xyz++ = p.x;
                    *out_xyz++ = p.y;
                    *out_xyz++ = p.z;
                }
            out_counts[0]++;
            out_counts[1] += points;
        }
        return 0;
    });
}

ON_API int on_kerf_room(
    double kerf,
    double* spacing,
    double* margin,
    int max_out,
    char* out
) try {
    if (!(kerf >= 0) || std::isinf(kerf) || !spacing || !margin || std::isnan(*spacing) ||
        std::isnan(*margin))
        return ON_ERR_INPUT;

    double s = *spacing;
    double m = *margin;
    std::string text;
    kerf_room(
        kerf,
        s,
        m,
        text
    );
    const int size = static_cast<int>(text.size());

    if (size > max_out || (size > 0 && !out))
        return -size;

    std::copy(text.begin(), text.end(), out);
    *spacing = s;
    *margin = m;

    return size;
} catch (...) {
    return ON_ERR_SOLVE;
}

namespace {

/// Writes the report on the kerf.
void put_report(
    on_kerf_report& out,
    const KerfReport& r,
    double kerf,
    int lines,
    int points
) {
    out = {out.struct_size,
        0,
        r.tolerance,
        lines,
        points,
        2 * kerf,
        0,
        0,
        -1,
        -1,
        0,
        r.cores};

    for (const KerfGap& gap : r.gaps) {
        out.gaps += gap.tight(kerf);

        if (gap.width >= out.smallest_gap)
            continue;

        out.smallest_gap = gap.width;
        out.gap_x = gap.x;
        out.gap_y = gap.y;
        out.gap_a = gap.a;
        out.gap_b = gap.b;
    }
}

} // namespace

ON_API int on_kerf_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    int* out_states,
    int max_lines,
    int* out_sizes,
    int* out_sources,
    int* out_kinds,
    int max_points,
    double* out_xy,
    on_kerf_report* report
) try {
    if (count < 0 || (count > 0 && (!sizes || !xy)) || !report ||
        report->struct_size < static_cast<int>(sizeof(on_kerf_report)) || !(kerf >= 0) ||
        std::isinf(kerf))
        return ON_ERR_INPUT;

    KerfReport r;
    const std::vector<KerfPolyline> lines = kerf_polylines(
        count,
        sizes,
        xy,
        kinds,
        sheets,
        kerf,
        r
    );
    const int n = static_cast<int>(lines.size());
    int points = 0;

    for (const KerfPolyline& line : lines)
        points += static_cast<int>(line.xy.size() / 2);

    put_report(
        *report,
        r,
        kerf,
        n,
        points
    );

    if (n > max_lines || points > max_points)
        return -n;

    if (n > 0 && (!out_sizes || !out_sources || !out_kinds || !out_xy))
        return ON_ERR_INPUT;

    if (out_states)
        std::copy(r.states.begin(), r.states.end(), out_states);

    for (int k = 0; k < n; k++) {
        out_sizes[k] = static_cast<int>(lines[k].xy.size() / 2);
        out_sources[k] = lines[k].source;
        out_kinds[k] = static_cast<int>(lines[k].kind);
        out_xy = std::copy(lines[k].xy.begin(), lines[k].xy.end(), out_xy);
    }

    return n;
} catch (const std::invalid_argument&) {
    return ON_ERR_INPUT;
} catch (...) {
    return ON_ERR_SOLVE;
}
