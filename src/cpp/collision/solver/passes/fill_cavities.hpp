// Pass after the nest: smaller parts go into the holes of larger ones.
#pragma once
#include <algorithm>
#include "grid_search.hpp"
#include "test_seams.hpp"

namespace nest_physics {

/// A hole of a placed part, with what lies in it.
struct Cavity {
    int host;            // its place in the layout
    const Polygon* hole; // as drawn
    int sheet;
    Polygon ring;
    std::vector<Polygon> taken;
};

/// Every hole of a placed part, with the parts that reach into it already.
inline std::vector<Cavity> find_cavities(
    const Sheets& layout, const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes
) {
    std::vector<Cavity> cavities;
    const std::vector<SheetPlacement>& placed = layout.placements;

    for (usize host = 0; host < placed.size(); ++host)
        for (const Polygon& hole : part_holes[placed[host].color_id]) {
            Cavity cavity{(int)host,
                &hole,
                placed[host].sheet,
                hole.transform_clone(placed[host].d_transf.compose()), {}};

            for (usize k = 0; k < placed.size(); ++k) {
                if (k == host || placed[k].sheet != cavity.sheet)
                    continue;

                Polygon outline = placed_outline(parts, placed[k]);

                if (brute_overlap(outline, cavity.ring))
                    cavity.taken.push_back(std::move(outline));
            }

            cavities.push_back(std::move(cavity));
        }

    return cavities;
}

inline bool holds_parts(const std::vector<Cavity>& cavities, int host) {
    return std::any_of(cavities.begin(), cavities.end(), [&](const Cavity& c) {
        return c.host == host && !c.taken.empty();
    });
}

/// The holes of a moved part go with it (a ring in a larger ring).
inline void move_cavities(std::vector<Cavity>& cavities, int host, const SheetPlacement& moved) {
    for (Cavity& cavity : cavities) {
        if (cavity.host != host)
            continue;

        cavity.ring = cavity.hole->transform_clone(moved.d_transf.compose());
        cavity.sheet = moved.sheet;
    }
}

/// The search uses a hole only when that makes the strip shorter. On a sheet with room to spare the
/// small parts lie in the open; here they move into the holes, longest first: a long part needs a
/// slot in one piece, and fillers follow.
inline void fill_cavities(
    Sheets& layout,
    const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes,
    const SheetSet& sheets
) {
    std::vector<Cavity> cavities = find_cavities(layout, parts, part_holes);

    if (cavities.empty())
        return;

    const auto longer = [](const Polygon& a, const Polygon& b) {
        if (a.diameter != b.diameter)
            return a.diameter > b.diameter;

        return a.area > b.area;
    };

    for (const int i : placements_in_order(layout, parts, longer)) {
        if (post_expired())
            break;

        if (holds_parts(cavities, i))
            continue; // they would be left behind

        SheetPlacement& moved = layout.placements[(usize)i];
        const Part& part = parts[moved.color_id].first;
        const std::vector<f32> angles = post_pass_angles(part, HOLE_ANGLES);

        for (Cavity& cavity : cavities) {
            if (cavity.host == i || part.collision_shape->area >= cavity.ring.area)
                continue;

            HoleRoom room{cavity.ring, cavity.taken};
            std::optional<FreePlace> place = find_place(
                *part.collision_shape,
                angles,
                cavity.ring.bbox,
                HOLE_SLACK,
                HOLE_STEPS,
                room
            );

            if (!place)
                continue;
#if defined(NP_TEST_SEAMS)
            if (g_test_poke > 0.0f) {
                place->pose.tx += g_test_poke * cavity.ring.bbox.width();
                place->outline = part.collision_shape->transform_clone(place->pose.compose());
            }
#endif
            move_to(moved, cavity.sheet, *place);

            cavity.taken.push_back(std::move(place->outline));
            move_cavities(cavities, i, moved);
            break;
        }
    }

    recount_sheets(layout, sheets);
}

} // namespace nest_physics
