// The C functions of drawings.
#include <cmath>
#include <vector>

#include "../on_core_capi.h"
#include "../prepare/drawing.h"

using namespace on_core;

struct on_drawing {
    Drawing drawing;
    Pt origin;
};

ON_API on_drawing* on_drawing_create(
    int piece_count,
    const int* kinds,
    const int* closed,
    const int* sizes,
    const double* xy,
    double tolerance,
    double gap,
    int keep_notes
) try {
    if (piece_count < 0 || !(tolerance > 0) || !(gap >= 0) || !std::isfinite(tolerance + gap) ||
        (piece_count > 0 && (!kinds || !closed || !sizes || !xy)))
        return nullptr;

    // Far from the origin the products of coordinates lose digits.
    Pt origin;

    if (piece_count > 0 && sizes[0] > 0)
        origin = Pt{xy[0], xy[1]};
    else
        origin = Pt{};

    std::vector<DrawingPiece> pieces(piece_count);

    for (int i = 0; i < piece_count; i++) {
        if (sizes[i] < 0 || kinds[i] < 0 || kinds[i] > 2 || (kinds[i] == 0 && sizes[i] != 2) ||
            (kinds[i] == 1 && sizes[i] < 3))
            return nullptr;

        pieces[i].kind = kinds[i];
        pieces[i].source = i;
        pieces[i].closed_curve = closed[i];

        for (int k = 0; k < sizes[i]; k++, xy += 2) {
            if (!std::isfinite(xy[0] + xy[1]))
                return nullptr;

            pieces[i].points.push_back(Pt{xy[0], xy[1]} - origin);
        }
    }

    return new on_drawing{repair_drawing(
                              pieces,
                              tolerance,
                              gap,
                              keep_notes != 0
                          ),
        origin};
} catch (...) {
    return nullptr;
}

ON_API void on_drawing_destroy(on_drawing* drawing) {
    delete drawing;
}

ON_API double on_drawing_dashes(const on_drawing* drawing) {
    if (drawing)
        return drawing->drawing.dashes;

    return 0;
}

ON_API int on_drawing_counts(const on_drawing* drawing, int* out3) {
    if (!drawing || !out3)
        return ON_ERR_INPUT;

    out3[0] = static_cast<int>(drawing->drawing.chains.size());
    out3[1] = 0;

    for (const DrawingChain& c : drawing->drawing.chains)
        out3[1] += static_cast<int>(c.pieces.size());

    out3[2] = static_cast<int>(drawing->drawing.marks.size());

    return 0;
}

ON_API int on_drawing_result(
    const on_drawing* drawing,
    int* out_roles,
    int* out_outlines,
    int* out_sizes,
    int* out_kinds,
    int* out_sources,
    double* out_xy6,
    int* out_marks,
    double* out_places
) {
    if (!drawing || !out_roles || !out_outlines || !out_sizes || !out_kinds || !out_sources ||
        !out_xy6 || !out_marks || !out_places)
        return ON_ERR_INPUT;

    const auto put = [&](double*& to, Pt p) {
        *to++ = p.x + drawing->origin.x;
        *to++ = p.y + drawing->origin.y;
    };

    for (const DrawingChain& c : drawing->drawing.chains) {
        *out_roles++ = c.role;
        *out_outlines++ = c.outline;
        *out_sizes++ = static_cast<int>(c.pieces.size());

        for (int i : c.pieces) {
            const DrawingPiece& p = drawing->drawing.pieces[i < 0 ? ~i : i];
            Pt middle;

            if (p.points.size() == 2)
                middle = Pt{
                    0.5 * (p.points[0].x + p.points[1].x), 0.5 * (p.points[0].y + p.points[1].y)};
            else
                middle = p.points[p.points.size() / 2];

            *out_kinds++ = p.kind + (i < 0 ? 4 : 0) + (p.changed ? 8 : 0);
            *out_sources++ = p.source;
            put(out_xy6, i < 0 ? p.points.back() : p.points.front());
            put(out_xy6, middle);
            put(out_xy6, i < 0 ? p.points.front() : p.points.back());
        }
    }

    for (const DrawingMark& m : drawing->drawing.marks) {
        *out_marks++ = m.kind;
        put(out_places, m.at);
    }

    return 0;
}
