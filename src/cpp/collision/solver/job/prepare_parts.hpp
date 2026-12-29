// From the outlines of the parts as given to the parts of the solver.
#pragma once
#include "nest_input.hpp"
#include "outlines.hpp"
#include "settings.hpp"
#include <iomanip>
#include <iostream>
#include <map>
#include <optional>

namespace nest_physics {

/// One entry in every list per part that can be placed. The solver knows a part by its place in
/// these lists.
struct PreparedParts {
    /// The outline is centred on the origin; every part once.
    std::vector<std::pair<Part, usize>> parts;
    std::vector<Point> centre; // the point of the given outline that lies on the origin
    std::vector<int> input_index;

    /// Beside the parts and not in them: for the search a part is solid. Only the passes that seat
    /// parts in holes and the final check read them. Empty unless parts may lie in holes.
    std::vector<std::vector<Polygon>> holes;
};

/// Builds the solver's part for an outline. Equal outlines are prepared once: copies of a part come
/// as the same outline n times, and cleaning, simplifying and filling it with circles is a quarter
/// of a short run with 300 parts. The key is every bit of the input, so a reused part is the one
/// build_part would have returned. Its shapes are shared and never changed.
class PartBuilder {
    const ShapeModifyConfig& outlines;
    std::map<std::vector<uint32_t>, std::pair<Part, Point>> known;

public:
    explicit PartBuilder(const ShapeModifyConfig& outlines_) : outlines(outlines_) {
    }

    /// Prepares a part, or takes the one with the same outline.
    std::optional<Part> build(
        usize id,
        std::vector<Point> outline,
        int rotations,
        Point& centre
    ) {
        std::vector<uint32_t> key = outline_bits(outline, rotations);

        if (auto hit = known.find(key); hit != known.end()) {
            centre = hit->second.second;
            Part part = hit->second.first;
            part.id = id;

            return part;
        }

        std::optional<Part> part = build_part(
            id,
            std::move(outline),
            &centre,
            &outlines,
            rotations
        );

        if (part)
            known.emplace(std::move(key), std::make_pair(*part, centre));

        return part;
    }
};

/// The holes of input part `i`, centred like its outline. `hole` and `at` count through the arrays
/// of all holes.
inline std::vector<std::vector<Point>> read_part_holes(
    const NestInput& in,
    int i,
    int& hole,
    int& at
) {
    std::vector<std::vector<Point>> rings;

    if (!in.part_hole_counts || !in.part_hole_sizes || !in.part_hole_xy)
        return rings;

    for (int h = 0; h < in.part_hole_counts[i]; ++h)
        rings.push_back(read_poly(in.part_hole_xy, in.part_hole_sizes[hole++], at));

    return rings;
}

/// The holes of a part relative to its centre.
inline std::vector<Polygon> centred_holes(std::vector<std::vector<Point>> rings, Point centre) {
    std::vector<Polygon> holes;

    for (std::vector<Point>& ring : rings) {
        for (Point& p : ring)
            p = Point(p.x - centre.x, p.y - centre.y);

        add_polygon(holes, std::move(ring));
    }

    return holes;
}

/// How many angles a part may have, 0 = any. A solve with one angle means that parts are not
/// turned, so it holds for every part without its own number.
inline int rotations_of(const NestInput& in, int i) {
    if (in.part_rotations && in.part_rotations[i] > 0)
        return in.part_rotations[i];

    if (in.params->num_rotations == 1)
        return 1;

    return 0;
}

/// Parts without a usable outline are left out, and with that stay without a sheet.
inline PreparedParts prepare_parts(const NestInput& in, const SolveSettings& settings) {
    PreparedParts out;
    PartBuilder builder(settings.outlines);
    int outline_at = 0;
    int hole = 0;
    int hole_at = 0;

    for (int i = 0; i < in.part_count; ++i) {
        std::vector<Point> outline = read_poly(in.part_xy, in.part_sizes[i], outline_at);
        std::vector<std::vector<Point>> holes = read_part_holes(
            in,
            i,
            hole,
            hole_at
        );
        Point centre;
        std::optional<Part> part = builder.build(
            out.parts.size(),
            std::move(outline),
            rotations_of(in, i),
            centre
        );

        if (!part)
            continue;

        if (settings.by_priority && in.part_priority && in.part_priority[i] > 0)
            part->priority = 1;

        out.parts.emplace_back(std::move(*part), 1);
        out.centre.push_back(centre);
        out.input_index.push_back(i);

        if (!settings.fill_holes)
            holes.clear();

        out.holes.push_back(centred_holes(std::move(holes), centre));
    }

    return out;
}

/// NP_SIMPL_REPORT=1, prints only: how far the outline of the search is from the given one.
inline void report_outlines(const PreparedParts& prepared) {
    for (usize k = 0; k < prepared.parts.size(); ++k) {
        const Part& part = prepared.parts[k].first;
        const Polygon exact =
            part.source_shape->shape.transform_clone(part.source_shape->pre_transform.compose());
        const Polygon& used = *part.collision_shape;
        const f32 step = exact.diameter * 1e-4f;
        const f32 deviation = outline_deviation(used, exact, step);
        const f32 lost = outline_deviation(exact, used, step); // the deepest feature that is gone
        const f32 outside = max_f(
            max_f(exact.bbox.x_min - used.bbox.x_min, used.bbox.x_max - exact.bbox.x_max),
            max_f(exact.bbox.y_min - used.bbox.y_min, used.bbox.y_max - exact.bbox.y_max)
        );
        std::cerr << "[np] simpl part " << prepared.input_index[k] << ": verts "
                  << exact.n_vertices() << " -> " << used.n_vertices() << ", max outline dev "
                  << std::fixed << std::setprecision(4) << (double)deviation
                  << ", lost feature depth " << std::fixed << std::setprecision(4) << (double)lost
                  << ", cap " << std::fixed << std::setprecision(4) << (double)g_simpl_maxdev
                  << ", bbox excursion " << std::fixed << std::setprecision(3)
                  << (double)max_f(outside, 0.0f) << ", area +" << std::fixed
                  << std::setprecision(4)
                  << 100.0 * ((double)used.area - (double)exact.area) / (double)exact.area << "%\n";
    }
}

/// NP_SMART_ROT_BIG=1 (with NP_SMART_ROT): parts whose convex hull covers at least
/// NP_SMART_ROT_BIG_FRAC (0.08) of the first sheet turn only to the directions of their own edges,
/// give or take NP_SMART_ROT_TILT (3) degrees.
inline void restrict_large_parts(PreparedParts& prepared, const SheetSet& sheets) {
    g_smart_tilt = env_between(
                       "NP_SMART_ROT_TILT",
                       0.0f,
                       INFINITY,
                       3.0f
                   ) *
                   PI_F / 180.0f;

    if (!g_smart_rot || !env_flag("NP_SMART_ROT_BIG", false))
        return;

    f32 share = 0.08f;

    if (const char* e = std::getenv("NP_SMART_ROT_BIG_FRAC"))
        if (std::atof(e) > 0.0)
            share = (f32)std::atof(e);

    const f32 large = share * sheets.width * sheets.height;
    int count = 0;

    for (auto& [part, demand] : prepared.parts)
        if (part.smart_rots && !part.smart_rots->empty() &&
            part.collision_shape->surrogate_ref().convex_hull_area >= large) {
            part.smart_only = true;
            ++count;
        }

    if (env_flag("NP_BIN_VERBOSE", false))
        std::cerr << "[np] smart_rot_big: " << count << " of " << prepared.parts.size()
                  << " parts rotate only to smart angles +-" << std::fixed << std::setprecision(1)
                  << (double)(g_smart_tilt * 180.0f / PI_F) << " deg\n";
}

} // namespace nest_physics
