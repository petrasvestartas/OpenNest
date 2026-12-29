// The sheets of one solve: their sizes, the places on them that have to stay free, and which of
// them are alike.
#pragma once
#include "../driver.hpp"

namespace nest_physics {

/// The sheets of a job.
struct SheetSet {
    SheetDims dims;
    f32 width = 0.0f; // of the first sheet
    f32 height = 0.0f;
    /// Of every sheet, in its own frame. Empty when no sheet has any.
    std::vector<std::vector<Polygon>> keepouts;

    /// A sheet beyond the given ones is like the last one.
    std::pair<f32, f32> size_of(int sheet) const {
        return dims_for(
            &dims,
            sheet,
            width,
            height
        );
    }

    const std::vector<Polygon>* keepouts_of(int sheet) const {
        if (keepouts.empty())
            return nullptr;

        return &keepouts
            [sheet >= 0 && sheet < (int)keepouts.size() ? (usize)sheet : keepouts.size() - 1];
    }
};

inline bool same_size(const SheetDims& dims) {
    for (usize i = 1; i < dims.size(); ++i)
        if (std::fabs(dims[i].first - dims[0].first) > 1e-4f ||
            std::fabs(dims[i].second - dims[0].second) > 1e-4f)
            return false;

    return true;
}

/// True when two sheets have the same holes.
inline bool same_keepouts(const std::vector<Polygon>& a, const std::vector<Polygon>& b) {
    if (a.size() != b.size())
        return false;

    for (usize i = 0; i < a.size(); ++i) {
        if (a[i].n_vertices() != b[i].n_vertices())
            return false;

        for (usize k = 0; k < a[i].n_vertices(); ++k)
            if (std::fabs(a[i].vertices[k].x - b[i].vertices[k].x) > 1e-4f ||
                std::fabs(a[i].vertices[k].y - b[i].vertices[k].y) > 1e-4f)
                return false;
    }

    return true;
}

/// May the parts of one sheet lie on any other one? The same size is not enough: with other
/// keep-outs on three equal sheets, 9 of 10 parts ended on a keep-out after their sheet got another
/// number, and the check before had passed.
inline bool interchangeable(const SheetSet& sheets) {
    if (!same_size(sheets.dims))
        return false;

    for (usize i = 1; i < sheets.keepouts.size(); ++i)
        if (!same_keepouts(sheets.keepouts[0], sheets.keepouts[i]))
            return false;

    return true;
}

/// After parts have moved between sheets or were taken off: counts the sheets anew. Sheets that are
/// interchangeable are numbered without the empty ones; of others an empty one stays in the count,
/// since the number says which sheet it is.
inline void recount_sheets(Sheets& layout, const SheetSet& sheets) {
    if (!interchangeable(sheets)) {
        int last = 0;

        for (const SheetPlacement& p : layout.placements)
            last = std::max(last, p.sheet + 1);

        layout.n_sheets = last;

        return;
    }

    const int count = std::max(layout.n_sheets, 1);
    std::vector<int> number((usize)count, -1);

    for (const SheetPlacement& p : layout.placements)
        if (p.sheet >= 0 && p.sheet < count)
            number[(usize)p.sheet] = 0;

    int next = 0;

    for (int& n : number)
        if (n == 0)
            n = next++;

    for (SheetPlacement& p : layout.placements)
        if (p.sheet >= 0 && p.sheet < count)
            p.sheet = number[(usize)p.sheet];

    layout.n_sheets = next;
}

} // namespace nest_physics
