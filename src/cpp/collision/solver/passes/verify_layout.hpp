// The final check of a layout on the outlines themselves.
#pragma once
#include "../contact_skin.hpp"
#include "off_sheet.hpp"
#include <algorithm>
#include <map>
#include <optional>

namespace nest_physics {

struct LayoutFaults {
    int overlaps = 0;  // pairs of parts
    int off_sheet = 0; // parts over the edge or on a keep-out
};

/// A placed part, and the same smaller by the contact skin, so that touching is no overlap
/// (contact_skin.hpp).
struct CheckedPart {
    Polygon outline;
    std::optional<Polygon> shrunk; // none: the part is too thin for it, and the strict test holds
    std::vector<Polygon> holes;    // where they lie on the sheet

    const Polygon* shrunk_or_null() const {
        if (shrunk)
            return &*shrunk;

        return nullptr;
    }
};

/// Does `inner` lie in `hole`? The check sees outlines as solid, so a part in the hole of another
/// one is an overlap until this excuses it. It is found anew from the final poses and not taken
/// from
/// the pass that put the part there: a part that sticks out through the wall of the hole is a fault
/// and stays one.
///
/// The shrunk outline is tested, also for the quick test of the boxes: a part flush with the wall
/// is
/// off by the rounding of single precision. The shrunk one has to lie inside the given one. When it
/// was scaled towards the centroid instead, the inner walls of a U moved outward, and a U in a
/// U-shaped hole 460 wide counted as an overlap at every clearance up to 1.0.
///
/// A part has to move by about 2.6 to 3.1 times its clearance through the wall before it is
/// reported
/// (np_bench --frames=2
/// --parts=8 --fshape=u --cl=C --poke=F; quiet up to / reported from: cl 0.1: 0.27 / 0.29, cl 1:
/// 2.77 / 2.79, cl 5:
/// 13.00 / 13.05 units). That is slightly before material meets, because then the solid outline of
/// the host counts.
inline bool lies_in_hole(const CheckedPart& inner, const Polygon& hole) {
    const Polygon& p = inner.shrunk ? *inner.shrunk : inner.outline;

    if (p.bbox.x_min < hole.bbox.x_min || p.bbox.x_max > hole.bbox.x_max ||
        p.bbox.y_min < hole.bbox.y_min || p.bbox.y_max > hole.bbox.y_max)
        return false;

    return poly_subset(p, hole);
}

inline bool lies_in_hole_of(const CheckedPart& inner, const CheckedPart& host) {
    return std::any_of(host.holes.begin(), host.holes.end(), [&](const Polygon& hole) {
        return lies_in_hole(inner, hole);
    });
}

inline bool overlap(const CheckedPart& a, const CheckedPart& b) {
    return bbox_overlap(a.outline.bbox, b.outline.bbox) &&
           real_overlap(
               a.outline,
               b.outline,
               a.shrunk_or_null(),
               b.shrunk_or_null()
           ) &&
           !lies_in_hole_of(a, b) && !lies_in_hole_of(b, a);
}

/// Tests every pair on every sheet. For the verdict on what the caller gets, and in fit 3 for every
/// candidate.
inline LayoutFaults verify_layout(
    const Sheets& layout,
    const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes,
    const SheetSet& sheets
) {
    std::map<int, std::vector<CheckedPart>> by_sheet;

    for (const SheetPlacement& p : layout.placements) {
        if (p.sheet < 0)
            continue;

        const AffineTransform pose = p.d_transf.compose();
        CheckedPart part{
            parts[p.color_id].first.collision_shape->transform_clone(pose), std::nullopt, {}};
        part.shrunk = shrink_verified(part.outline);

        for (const Polygon& hole : part_holes[p.color_id])
            part.holes.push_back(hole.transform_clone(pose));

        by_sheet[p.sheet].push_back(std::move(part));
    }

    LayoutFaults faults;

    for (const auto& [sheet, placed] : by_sheet)
        for (usize i = 0; i < placed.size(); ++i) {
            faults.off_sheet += off_sheet(placed[i].outline, sheet, sheets);

            for (usize j = i + 1; j < placed.size(); ++j)
                faults.overlaps += overlap(placed[i], placed[j]);
        }

    return faults;
}

} // namespace nest_physics
