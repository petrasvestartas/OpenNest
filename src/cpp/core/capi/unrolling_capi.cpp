// The C functions of curved faces.
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "../on_core_capi.h"
#include "../prepare/unroll.h"

using namespace on_core;

struct on_unroll {
    Unrolled result;
};

namespace {

/// Reads points and moves the pointer past them.
std::vector<Point3a> read_points(int count, const double*& from) {
    if (count < 0)
        throw std::invalid_argument("count");

    std::vector<Point3a> out(count);

    for (Point3a& p : out)
        for (double& v : p)
            v = *from++;

    return out;
}

/// Reads one face to unroll and moves the pointers past it.
UnrollFace read_unroll_face(
    const int* degrees,
    const int* counts,
    const double*& knots,
    const double*& control_points,
    int loop_count,
    const int*& loop_sizes,
    const double*& loop_points
) {
    UnrollFace face;
    face.planar = degrees[0] == 0;

    if (!face.planar) {
        NurbsSurface& s = face.surface;
        s.degree_u = degrees[0];
        s.degree_v = degrees[1];
        s.count_u = counts[0];
        s.count_v = counts[1];

        if (s.degree_u < 1 || s.degree_v < 1 || s.count_u <= s.degree_u || s.count_v <= s.degree_v)
            throw std::invalid_argument("surface");

        s.knots_u.assign(knots, knots + s.count_u + s.degree_u + 1);
        knots += s.knots_u.size();
        s.knots_v.assign(knots, knots + s.count_v + s.degree_v + 1);
        knots += s.knots_v.size();
        s.points.assign(
            control_points, control_points + static_cast<size_t>(s.count_u) * s.count_v * 4
        );
        control_points += s.points.size();
    }

    if (loop_count < 0)
        throw std::invalid_argument("loops");

    for (int l = 0; l < loop_count; l++)
        face.loops.push_back(read_points(*loop_sizes++, loop_points));

    return face;
}

} // namespace

namespace {

bool usable(const on_unroll_settings& s) {
    return s.struct_size == static_cast<int>(sizeof(on_unroll_settings)) &&
           std::isfinite(s.tolerance + s.join_tolerance + s.curvature_limit + s.gap);
}

/// The settings of Unroll from the C interface.
UnrollSettings from_c(const on_unroll_settings& settings) {
    UnrollSettings s;
    s.tolerance = settings.tolerance;
    s.join_tolerance = settings.join_tolerance;
    s.curvature_limit = settings.curvature_limit;
    s.gap = settings.gap;
    s.separate = settings.separate != 0;
    s.rulings = settings.rulings;

    return s;
}

} // namespace

ON_API on_unroll* on_unroll_create(
    int face_count,
    const int* degrees,
    const int* counts,
    const double* knots,
    const double* control_points,
    const int* loop_counts,
    const int* loop_sizes,
    const double* loop_points,
    int joint_count,
    const int* joints,
    int carried_count,
    const int* carried_faces,
    const int* carried_sizes,
    const double* carried_xyz,
    const on_unroll_settings* settings
) try {
    if (face_count < 0 || joint_count < 0 || carried_count < 0)
        return nullptr;

    if (!settings || !usable(*settings))
        return nullptr;

    if (face_count > 0 && (!degrees || !counts || !loop_counts || !loop_sizes || !loop_points))
        return nullptr;

    if ((joint_count > 0 && !joints) ||
        (carried_count > 0 && (!carried_faces || !carried_sizes || !carried_xyz)))
        return nullptr;

    std::vector<UnrollFace> faces;

    for (int f = 0; f < face_count; f++) {
        if (degrees[2 * f] != 0 && (!knots || !control_points))
            return nullptr;

        faces.push_back(read_unroll_face(
            degrees + 2 * f,
            counts + 2 * f,
            knots,
            control_points,
            loop_counts[f],
            loop_sizes,
            loop_points
        ));
    }

    std::vector<UnrollJoint> joined(joint_count);

    for (int j = 0; j < joint_count; j++) {
        const int* q = joints + 8 * j;
        joined[j] = {q[0],
            q[1],
            q[2],
            q[3],
            q[4],
            q[5],
            q[6],
            q[7]};
    }

    std::vector<UnrollCarried> carried(carried_count);

    for (int k = 0; k < carried_count; k++) {
        carried[k].face = carried_faces[k];
        carried[k].points = read_points(carried_sizes[k], carried_xyz);
    }

    return new on_unroll{unroll(
        faces,
        joined,
        carried,
        from_c(*settings)
    )};
} catch (...) {
    return nullptr;
}

ON_API void on_unroll_destroy(on_unroll* unrolled) {
    delete unrolled;
}

ON_API int on_unroll_counts(const on_unroll* unrolled, int* out5) {
    if (!unrolled || !out5)
        return ON_ERR_INPUT;

    const Unrolled& u = unrolled->result;
    std::fill(out5, out5 + 5, 0);
    out5[0] = static_cast<int>(u.parts.size());

    for (const UnrollPart& part : u.parts)
        for (const UnrollPolyline& line : part.lines) {
            out5[1]++;
            out5[2] += static_cast<int>(line.points.size());
        }

    out5[3] = static_cast<int>(u.faces.size());

    for (const std::vector<std::array<double, 2>>& item : u.carried)
        out5[4] += static_cast<int>(item.size());

    return 0;
}

ON_API int on_unroll_faces(const on_unroll* unrolled, on_unroll_face* out) {
    if (!unrolled || !out)
        return ON_ERR_INPUT;

    for (const UnrollFaceReport& r : unrolled->result.faces)
        *out++ = {r.state,
            r.part,
            r.size,
            r.area,
            r.total_curvature,
            r.ruling_bend,
            r.closure,
            r.length_error,
            r.area_error};

    return 0;
}

ON_API int on_unroll_parts(
    const on_unroll* unrolled,
    int* out_line_counts,
    int* out_kinds,
    int* out_faces,
    int* out_sizes,
    double* out_xy
) {
    if (!unrolled)
        return ON_ERR_INPUT;

    for (const UnrollPart& part : unrolled->result.parts) {
        if (out_line_counts)
            *out_line_counts++ = static_cast<int>(part.lines.size());

        for (const UnrollPolyline& line : part.lines) {
            if (out_kinds)
                *out_kinds++ = line.kind;

            if (out_faces)
                *out_faces++ = line.face;

            if (out_sizes)
                *out_sizes++ = static_cast<int>(line.points.size());

            if (out_xy)
                for (const Point2a& p : line.points) {
                    *out_xy++ = p[0];
                    *out_xy++ = p[1];
                }
        }
    }

    return 0;
}

/// Writes the carried points; returns their number.
static int carried_out(
    const std::vector<std::vector<Point2a>>& carried, int* out_sizes, double* out_xy
) {
    for (const std::vector<std::array<double, 2>>& item : carried) {
        if (out_sizes)
            *out_sizes++ = static_cast<int>(item.size());

        if (out_xy)
            for (const Point2a& p : item) {
                *out_xy++ = p[0];
                *out_xy++ = p[1];
            }
    }

    return 0;
}

ON_API int on_unroll_carried(const on_unroll* unrolled, int* out_sizes, double* out_xy) {
    if (unrolled)
        return carried_out(unrolled->result.carried, out_sizes, out_xy);

    return ON_ERR_INPUT;
}

ON_API int on_unroll_carried_all(const on_unroll* unrolled, int* out_sizes, double* out_xy) {
    if (unrolled)
        return carried_out(unrolled->result.carried_all, out_sizes, out_xy);

    return ON_ERR_INPUT;
}
