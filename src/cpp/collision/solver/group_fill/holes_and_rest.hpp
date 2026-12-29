// Small parts in holes, and the rest that a sheet leaves.
#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "pack_sheet.hpp"

namespace nest_physics {

/// The angles tried in a hole: all allowed ones, at most 36, or 36 even ones when any is allowed.
inline std::vector<f32> gf_hole_angles(const Part& part) {
    const usize most = 36;
    std::vector<f32> angles = part.allowed_rotation.discrete;

    if (part.allowed_rotation.kind == RotationKind::None)
        return {0.0f};

    if (part.allowed_rotation.kind == RotationKind::Continuous) {
        angles.clear();

        for (usize i = 0; i < most; ++i)
            angles.push_back(6.28318530718f * (f32)i / (f32)most);
    }

    angles.resize(std::min(angles.size(), most));

    return angles;
}

/// A hole of a placed part, with the parts already in it.
struct GfCavity {
    usize sheet;
    Polygon outline;
    std::vector<Polygon> occupied; // the parts in it

    /// True when the shape lies in the hole and touches nothing there.
    bool takes(const Polygon& shape) const {
        for (const Point& corner : shape.vertices)
            if (!collides(outline, corner))
                return false;

        for (usize a = 0; a < shape.n_vertices(); ++a)
            for (usize b = 0; b < outline.n_vertices(); ++b)
                if (collides(shape.edge(a), outline.edge(b)))
                    return false;

        for (const Polygon& other : occupied)
            if (bbox_overlap(other.bbox, shape.bbox) && brute_overlap(shape, other))
                return false;

        return true;
    }

    /// Tries 25 x 25 places at every angle. True when the part was put on its sheet.
    bool seat(const GfEnv& env, usize gid, std::vector<GfPlaced>& placed) {
        const int steps = 24;
        const Polygon& shape = *env.part(gid).collision_shape;

        if (shape.area >= outline.area)
            return false;

        for (f32 angle : gf_hole_angles(env.part(gid))) {
            const Polygon turned =
                shape.transform_clone(RigidTransform(angle, 0.0f, 0.0f).compose());
            const f32 room_x = outline.bbox.width() - turned.bbox.width();
            const f32 room_y = outline.bbox.height() - turned.bbox.height();

            if (room_x < 0.0f || room_y < 0.0f)
                continue;

            for (int place = 0; place < (steps + 1) * (steps + 1); ++place) {
                const int ix = place % (steps + 1);
                const int iy = place / (steps + 1);
                const f32 x =
                    outline.bbox.x_min - turned.bbox.x_min + room_x * (f32)ix / (f32)steps;
                const f32 y =
                    outline.bbox.y_min - turned.bbox.y_min + room_y * (f32)iy / (f32)steps;
                Polygon moved = turned.transform_clone(AffineTransform::from_translation(x, y));

                if (!takes(moved))
                    continue;

                placed.push_back({gid, RigidTransform(angle, x, y), moved.vertices});
                occupied.push_back(std::move(moved));

                return true;
            }
        }

        return false;
    }
};

/// The holes of all placed parts, the largest first.
inline std::vector<GfCavity> gf_cavities(const GfEnv& env, const std::vector<GfSheet>& sheets) {
    std::vector<GfCavity> cavities;

    for (usize s = 0; s < sheets.size(); ++s) {
        const std::vector<Polygon> shapes = gf_polys(sheets[s].parts);

        for (usize host = 0; host < shapes.size(); ++host) {
            const GfPlaced& p = sheets[s].parts[host];

            if (p.gid >= env.part_holes->size())
                continue;

            for (const Polygon& hole : (*env.part_holes)[p.gid]) {
                GfCavity cavity{s, hole.transform_clone(p.dt.compose()), {}};

                // The outline of the host is solid here, it covers its own hole.
                for (usize k = 0; k < shapes.size(); ++k)
                    if (k != host && bbox_overlap(shapes[k].bbox, cavity.outline.bbox) &&
                        brute_overlap(shapes[k], cavity.outline))
                        cavity.occupied.push_back(shapes[k]);

                cavities.push_back(std::move(cavity));
            }
        }
    }

    std::stable_sort(cavities.begin(), cavities.end(), [](const GfCavity& a, const GfCavity& b) {
        return a.outline.area > b.outline.area;
    });

    return cavities;
}

/// Puts waiting parts into holes of placed ones (part_holes_mode >= 1), the largest first. Returns
/// those that found no place.
inline std::vector<usize> gf_seat_in_holes(
    const GfEnv& env, std::vector<GfSheet>& sheets, const std::vector<usize>& left
) {
    if (!env.part_holes || left.empty())
        return left;

    std::vector<GfCavity> cavities = gf_cavities(env, sheets);

    if (cavities.empty())
        return left;

    std::vector<usize> order = left;
    std::stable_sort(order.begin(), order.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
    std::vector<usize> rest;

    for (usize gid : order) {
        const bool seated = std::any_of(cavities.begin(), cavities.end(), [&](GfCavity& cavity) {
            return cavity.seat(env, gid, sheets[cavity.sheet].parts);
        });

        if (!seated)
            rest.push_back(gid);
    }

    return rest;
}

// ---- the rest of a sheet

/// Width times height, from the origin, of what the parts take.
inline double gf_used_rectangle(const std::vector<GfPlaced>& parts) {
    f32 x = 0.0f;
    f32 y = 0.0f;

    for (const GfPlaced& p : parts)
        for (const Point& corner : p.verts) {
            x = max_f(x, corner.x);
            y = max_f(y, corner.y);
        }

    return (double)x * (double)y;
}

/// The parts `ids` in a band of the sheet, `holes` with the part above it. Empty when they do not
/// fit there, nullopt when lower bands cannot work either.
inline std::optional<std::vector<GfPlaced>> gf_pack_band(
    const GfEnv& env,
    const GfSlot& stock,
    const std::vector<usize>& ids,
    const std::vector<Polygon>& holes,
    uint64_t seed
) {
    StripResult strip;

    try {
        strip = run_strip(
            subset_items(*env.parts, ids),
            *env.engine,
            stock.H,
            stock.W,
            env.pack_budget(0.35),
            seed,
            2,
            &holes,
            nullptr
        );
    }
    // a part does not fit the band at its allowed angles
    catch (const std::exception&) {
        return std::nullopt;
    }

    if (!strip.fits)
        return std::nullopt;

    Layout layout = Layout::from_snapshot(strip.sol.layout_snapshot);
    compact_left(layout, stock.H, &holes);
    std::vector<GfPlaced> placed;
    layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
        placed.push_back({ids[p.part_id], p.d_transf, p.shape->vertices});
    });

    if (placed.size() == ids.size())
        placed = gf_clean(
            env,
            stock,
            std::move(placed), {}
        );

    if (placed.size() != ids.size())
        placed.clear();

    return placed;
}

/// Packs the parts of one sheet into the smallest rectangle at its origin: tries lower and lower
/// bands and keeps the least width x height.
inline GfSheet gf_remnant(const GfEnv& env, const GfSheet& sh, uint64_t seed) {
    if (sh.parts.empty())
        return sh;

    const GfSlot& stock = env.slots[(usize)sh.slot];
    GfSheet out = sh;
    double best = gf_used_rectangle(sh.parts);
    std::vector<usize> ids;
    double area = 0.0;
    f32 least_height = 0.0f;

    for (const GfPlaced& p : sh.parts) {
        ids.push_back(p.gid);
        area += env.area[p.gid];
        least_height =
            max_f(least_height, min_bounding_height(*env.part(p.gid).collision_shape, 90));
    }

    uint64_t tries = 0;

    for (double share : {0.875,
             0.75,
             0.625,
             0.5,
             0.4375,
             0.375,
             0.3125,
             0.25,
             0.1875,
             0.125}) {
        if (env.out_of_time())
            break;

        const f32 h = (f32)(share * stock.H);

        if (h < least_height * 1.001f || (double)h * stock.W < area)
            continue;

        if ((double)h * std::max((double)least_height, area / (double)h) >= best)
            continue;

        ++tries;
        std::vector<Polygon> holes = stock.holes;
        const Rect above{-1.0f,
            h,
            stock.W + 1.0f,
            stock.H + 1.0f};
        holes.push_back(Polygon::from_rect(above));
        std::optional<std::vector<GfPlaced>> placed = gf_pack_band(
            env,
            stock,
            ids,
            holes,
            seed + 31ull * tries
        );

        if (!placed)
            break;

        if (placed->empty() || gf_used_rectangle(*placed) >= best)
            continue;

        best = gf_used_rectangle(*placed);
        out.parts = std::move(*placed);
    }

    return out;
}

inline bool gf_fits_any(const GfEnv& env, usize part) {
    for (int type = 0; type < env.n_types; ++type)
        if (env.fits[(usize)type][part])
            return true;

    return false;
}

inline void gf_sort_largest_first(const GfEnv& env, std::vector<usize>& ids) {
    std::stable_sort(ids.begin(), ids.end(), [&](usize a, usize b) {
        return env.area[a] > env.area[b];
    });
}

/// How many of `ids` are not among the placed parts.
inline int gf_missing(const std::vector<usize>& ids, const std::vector<GfPlaced>& placed) {
    int missing = 0;

    for (usize g : ids)
        if (std::none_of(placed.begin(), placed.end(), [&](const GfPlaced& p) {
                return p.gid == g;
            }))
            ++missing;

    return missing;
}

// ----------------------------------------------------------------------------------------------

} // namespace nest_physics
