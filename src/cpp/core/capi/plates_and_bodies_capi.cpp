// The C functions that make flat parts out of solids and meshes.
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../on_core_capi.h"
#include "../prepare/plates.h"

using namespace on_core;

struct on_plates {
    Plates plates;
};

/// Reads points and moves the pointer past them.
static std::vector<Point3a> plate_points(int count, const double*& from) {
    if (count < 0)
        throw std::invalid_argument("count");

    std::vector<Point3a> out(count);

    for (Point3a& p : out)
        for (double& v : p) {
            v = *from++;

            if (!std::isfinite(v))
                throw std::invalid_argument("number");
        }

    return out;
}

/// Reads one face of a solid and moves the pointers past it.
static PlateFace read_face(
    bool planar,
    int loops,
    const int*& sizes,
    const double*& xyz,
    int count,
    const double*& points,
    const double*& normals
) {
    PlateFace face;
    face.planar = planar;

    for (; loops > 0; loops--) {
        if (*sizes < 1)
            throw std::invalid_argument("loop");

        face.loops.push_back(plate_points(*sizes++, xyz));
    }

    face.points = plate_points(count, points);
    face.normals = plate_points(count, normals);

    return face;
}

ON_API on_plates* on_plates_create(
    int solid_count,
    const int* face_counts,
    const int* face_planar,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    const int* kinds,
    double tolerance,
    double equal,
    int turn,
    double x,
    double y,
    double gap
) try {
    if (solid_count < 0 || !(tolerance > 0) || !(equal > 0) || !(gap >= 0) ||
        !std::isfinite(x + y + gap + equal + tolerance))
        return nullptr;

    if (solid_count > 0 && (!face_counts || !face_planar || !loop_counts || !loop_sizes ||
                               !loop_xyz || !normal_counts || !normal_points || !normals))
        return nullptr;

    std::vector<PlateSolid> solids(solid_count);

    for (int s = 0; s < solid_count; s++) {
        if (face_counts[s] < 0)
            return nullptr;

        for (int f = 0; f < face_counts[s]; f++)
            solids[s].push_back(read_face(
                *face_planar++ != 0,
                *loop_counts++,
                loop_sizes,
                loop_xyz,
                *normal_counts++,
                normal_points,
                normals
            ));
    }

    return new on_plates{find_plates(
        solids,
        kinds,
        tolerance,
        equal,
        turn != 0,
        x,
        y,
        gap
    )};
} catch (...) {
    return nullptr;
}

ON_API void on_plates_destroy(on_plates* plates) {
    delete plates;
}

ON_API int on_plates_counts(const on_plates* plates, int* out4) {
    if (!plates || !out4)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;
    out4[0] = static_cast<int>(p.parts.size());
    out4[1] = static_cast<int>(p.groups.size());
    out4[2] = out4[3] = 0;

    for (const PlatePart& part : p.parts)
        for (const PlateRing& ring : part.rings) {
            out4[2]++;
            out4[3] += static_cast<int>(ring.points.size());
        }

    return 0;
}

ON_API int on_plates_solids(
    const on_plates* plates,
    int* out_state,
    int* out_part,
    double* out_thickness,
    double* out_moves
) {
    if (!plates)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;

    if (out_state)
        std::copy(p.state.begin(), p.state.end(), out_state);

    if (out_thickness)
        std::copy(p.thickness.begin(), p.thickness.end(), out_thickness);

    if (out_moves)
        for (const std::array<double, 16>& m : p.move)
            out_moves = std::copy(m.begin(), m.end(), out_moves);

    if (out_part) {
        std::fill(out_part, out_part + p.state.size(), -1);

        for (size_t k = 0; k < p.parts.size(); k++)
            for (int s : p.parts[k].solids)
                out_part[s] = static_cast<int>(k);
    }

    return 0;
}

ON_API int on_plates_parts(
    const on_plates* plates,
    int* out_groups,
    int* out_twins,
    int* out_ring_counts,
    int* out_ring_sizes,
    int* out_ring_faces,
    int* out_ring_loops,
    double* out_xy,
    double* out_group_thickness
) {
    if (!plates)
        return ON_ERR_INPUT;

    const Plates& p = plates->plates;

    for (const PlatePart& part : p.parts) {
        if (out_groups)
            *out_groups++ = part.group;

        if (out_twins)
            *out_twins++ = part.turned_twin;

        if (out_ring_counts)
            *out_ring_counts++ = static_cast<int>(part.rings.size());

        for (const PlateRing& ring : part.rings) {
            if (out_ring_sizes)
                *out_ring_sizes++ = static_cast<int>(ring.points.size());

            if (out_ring_faces)
                *out_ring_faces++ = ring.face;

            if (out_ring_loops)
                *out_ring_loops++ = ring.loop;

            if (out_xy)
                for (const std::array<double, 2>& q : ring.points) {
                    *out_xy++ = q[0];
                    *out_xy++ = q[1];
                }
        }
    }

    if (out_group_thickness)
        std::copy(p.groups.begin(), p.groups.end(), out_group_thickness);

    return 0;
}

struct on_bodies {
    std::vector<PlateSolid> solids;
    std::vector<BodyInput> inputs;
};

ON_API on_bodies* on_bodies_new(void) try { return new on_bodies; } catch (...) {
    return nullptr;
}

ON_API void on_bodies_destroy(on_bodies* bodies) {
    delete bodies;
}

ON_API int on_bodies_add(
    on_bodies* bodies,
    int face_count,
    const int* face_kinds,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_xyz,
    const int* normal_counts,
    const double* normal_points,
    const double* normals,
    int edge_count,
    const int* edge_sizes,
    const double* edge_xyz
) try {
    if (!bodies || face_count < 0 || edge_count < 0 ||
        (edge_count > 0 && (!edge_sizes || !edge_xyz)) ||
        (face_count > 0 && (!face_kinds || !loop_counts || !loop_sizes || !loop_xyz ||
                               !normal_counts || !normal_points || !normals)))
        return ON_ERR_INPUT;

    PlateSolid solid;
    BodyInput input;

    for (int f = 0; f < face_count; f++) {
        solid.push_back(read_face(
            face_kinds[f] == 1,
            loop_counts[f],
            loop_sizes,
            loop_xyz,
            normal_counts[f],
            normal_points,
            normals
        ));
        solid.back().facets = face_kinds[f] == 2;
    }

    for (int e = 0; e < edge_count; e++)
        input.edges.push_back(plate_points(edge_sizes[e], edge_xyz));

    bodies->solids.push_back(std::move(solid));
    bodies->inputs.push_back(std::move(input));

    return static_cast<int>(bodies->solids.size()) - 1;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_bodies_add_mesh(
    on_bodies* bodies,
    int point_count,
    const double* xyz,
    int triangle_count,
    const int* corners,
    double tolerance
) try {
    if (!bodies || point_count < 0 || triangle_count < 0 || !(tolerance > 0) ||
        (point_count > 0 && !xyz) || (triangle_count > 0 && !corners))
        return ON_ERR_INPUT;

    std::vector<std::array<int, 3>> triangles(triangle_count);

    for (std::array<int, 3>& t : triangles)
        for (int& v : t) {
            v = *corners++;

            if (v < 0 || v >= point_count)
                return ON_ERR_INPUT;
        }

    BodyInput input;
    input.mesh = true;
    PlateSolid solid = mesh_faces(
        plate_points(point_count, xyz),
        triangles,
        tolerance,
        input.edges
    );
    bodies->solids.push_back(std::move(solid));
    bodies->inputs.push_back(std::move(input));

    return static_cast<int>(bodies->solids.size()) - 1;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_bodies_side_up(
    on_bodies* bodies,
    int body,
    int flags,
    const double* point3,
    const double* normal3
) {
    if (!bodies || body < 0 || body >= static_cast<int>(bodies->inputs.size()) ||
        ((flags & 1) && !point3) || ((flags & 6) && !normal3))
        return ON_ERR_INPUT;

    BodyInput& input = bodies->inputs[body];
    input.has_point = (flags & 1) != 0;
    input.has_normal = (flags & 6) != 0;
    input.drawing = (flags & 4) != 0;

    if (input.has_point)
        std::copy(point3, point3 + 3, input.point.begin());

    if (!input.has_normal)
        return 0;

    const double l =
        std::sqrt(normal3[0] * normal3[0] + normal3[1] * normal3[1] + normal3[2] * normal3[2]);

    if (!(l > 0) || !std::isfinite(l))
        return ON_ERR_INPUT;

    for (int k = 0; k < 3; k++)
        input.normal[k] = normal3[k] / l;

    return 0;
}

ON_API on_plates* on_bodies_solve(
    const on_bodies* bodies,
    const int* kinds,
    double tolerance,
    double equal,
    int face_outline,
    double x,
    double y,
    double gap
) try {
    if (!bodies || !(tolerance > 0) || !(equal > 0) || !(gap >= 0) ||
        !std::isfinite(x + y + gap + equal + tolerance))
        return nullptr;

    const BodyOptions options{&bodies->inputs, face_outline != 0};

    return new on_plates{find_plates(
        bodies->solids,
        kinds,
        tolerance,
        equal,
        false,
        x,
        y,
        gap,
        &options
    )};
} catch (...) {
    return nullptr;
}

ON_API int on_bodies_counts(const on_plates* plates, int* out4) {
    if (!plates || !out4)
        return ON_ERR_INPUT;

    std::fill(out4, out4 + 4, 0);

    for (const PlatePart& part : plates->plates.parts)
        for (const PlateMark& m : part.marks) {
            out4[0]++;
            out4[1] += static_cast<int>(m.points.size());
        }

    for (const BodySide& side : plates->plates.sides)
        for (const std::vector<std::array<double, 3>>& loop : side.loops) {
            out4[2]++;
            out4[3] += static_cast<int>(loop.size());
        }

    return 0;
}

ON_API int on_bodies_marks(
    const on_plates* plates,
    int* out_mark_counts,
    int* out_sizes,
    int* out_edges,
    double* out_xy
) {
    if (!plates || !out_mark_counts || !out_sizes || !out_edges || !out_xy)
        return ON_ERR_INPUT;

    for (const PlatePart& part : plates->plates.parts) {
        *out_mark_counts++ = static_cast<int>(part.marks.size());

        for (const PlateMark& m : part.marks) {
            *out_sizes++ = static_cast<int>(m.points.size());
            *out_edges++ = m.edge;

            for (const std::array<double, 2>& p : m.points)
                out_xy = std::copy(p.begin(), p.end(), out_xy);
        }
    }

    return 0;
}

ON_API int on_bodies_sides(
    const on_plates* plates,
    int* out_flags,
    double* out_normals,
    int* out_loop_counts,
    int* out_loop_sizes,
    double* out_xyz
) {
    if (!plates || !out_flags || !out_normals || !out_loop_counts || !out_loop_sizes || !out_xyz)
        return ON_ERR_INPUT;

    for (const BodySide& side : plates->plates.sides) {
        *out_flags++ = side.flags;
        out_normals = std::copy(side.normal.begin(), side.normal.end(), out_normals);
        *out_loop_counts++ = static_cast<int>(side.loops.size());

        for (const std::vector<std::array<double, 3>>& loop : side.loops) {
            *out_loop_sizes++ = static_cast<int>(loop.size());

            for (const Point3a& p : loop)
                out_xyz = std::copy(p.begin(), p.end(), out_xyz);
        }
    }

    return 0;
}

ON_API int on_bodies_slants(const on_plates* plates, double* out_degrees) {
    if (!plates || !out_degrees)
        return ON_ERR_INPUT;

    for (const BodySide& side : plates->plates.sides)
        *out_degrees++ = side.slant;

    return 0;
}
