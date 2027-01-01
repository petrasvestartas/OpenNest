// The C functions that lay a mesh flat.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

#include "../mesh_unroll_capi.h"
#include "../prepare/mesh_unroll.h"

using namespace on_core;

struct on_mesh_unroll {
    MeshUnrolled result;
    std::vector<int> face_sizes;
};

namespace {

/// The settings from the C interface.
MeshUnrollSettings from_c(const on_mesh_unroll_settings& settings) {
    if (settings.struct_size != static_cast<int>(sizeof(on_mesh_unroll_settings)) ||
        !std::isfinite(
            settings.max_angle + settings.regular + settings.straightness + settings.max_stretch +
            settings.sheet_width + settings.sheet_height + settings.tolerance + settings.gap
        ))
        throw std::invalid_argument("settings");

    if (settings.method < MESH_UNFOLD || settings.method > MESH_FLATTEN ||
        settings.weight < MESH_WEIGHT_BEST || settings.weight > MESH_WEIGHT_SIZE ||
        settings.shape < MESH_SHAPE_FREE || settings.shape > MESH_SHAPE_BEST)
        throw std::invalid_argument("method");

    MeshUnrollSettings s;
    s.method = settings.method;
    s.weight = settings.weight;
    s.max_faces = settings.max_faces;
    s.max_angle = settings.max_angle;
    s.shape = settings.shape;
    s.regular = settings.regular;
    s.straightness = std::clamp(settings.straightness, 0.0, 1.0);
    s.max_stretch = settings.max_stretch;
    s.sheet_width = settings.sheet_width;
    s.sheet_height = settings.sheet_height;
    s.tolerance = settings.tolerance;
    s.gap = settings.gap;

    return s;
}

PolygonMesh read_mesh(
    int point_count,
    const double* xyz,
    int face_count,
    const int* face_sizes,
    const int* corners
) {
    PolygonMesh mesh;

    for (int p = 0; p < point_count; p++)
        mesh.points.push_back({xyz[3 * p], xyz[3 * p + 1], xyz[3 * p + 2]});

    for (int f = 0; f < face_count; f++) {
        if (face_sizes[f] < 0)
            throw std::invalid_argument("face");

        mesh.faces.emplace_back(corners, corners + face_sizes[f]);
        corners += face_sizes[f];
    }

    return mesh;
}

} // namespace

ON_API on_mesh_unroll* on_mesh_unroll_create(
    int point_count,
    const double* xyz,
    int face_count,
    const int* face_sizes,
    const int* corners,
    int wish_count,
    const int* wish_points,
    const double* wish_weights,
    int carried_count,
    const int* carried_sizes,
    const double* carried_xyz,
    const on_mesh_unroll_settings* settings
) try {
    if (point_count < 0 || face_count < 0 || wish_count < 0 || carried_count < 0 || !settings)
        return nullptr;

    if ((point_count > 0 && !xyz) || (face_count > 0 && (!face_sizes || !corners)) ||
        (wish_count > 0 && (!wish_points || !wish_weights)) ||
        (carried_count > 0 && (!carried_sizes || !carried_xyz)))
        return nullptr;

    std::vector<MeshEdgeWish> wishes;

    for (int k = 0; k < wish_count; k++)
        wishes.push_back({wish_points[2 * k], wish_points[2 * k + 1], wish_weights[k]});

    std::vector<std::vector<Point3a>> carried(carried_count);

    for (int k = 0; k < carried_count; k++) {
        if (carried_sizes[k] < 0)
            return nullptr;

        for (int p = 0; p < carried_sizes[k]; p++, carried_xyz += 3)
            carried[k].push_back({carried_xyz[0], carried_xyz[1], carried_xyz[2]});
    }

    const PolygonMesh mesh = read_mesh(
        point_count,
        xyz,
        face_count,
        face_sizes,
        corners
    );

    return new on_mesh_unroll{mesh_unroll(
                                  mesh,
                                  wishes,
                                  carried,
                                  from_c(*settings)
                              ),
        std::vector<int>(face_sizes, face_sizes + face_count)};
} catch (...) {
    return nullptr;
}

ON_API void on_mesh_unroll_destroy(on_mesh_unroll* unrolled) {
    delete unrolled;
}

ON_API int on_mesh_unroll_counts(const on_mesh_unroll* unrolled, int* out6) {
    if (!unrolled || !out6)
        return ON_ERR_INPUT;

    const MeshUnrolled& u = unrolled->result;
    std::fill(out6, out6 + 6, 0);
    out6[0] = static_cast<int>(u.pieces.size());

    for (const MeshPiece& piece : u.pieces) {
        out6[1] += static_cast<int>(piece.lines.size());
        out6[5] += static_cast<int>(piece.faces.size());

        for (const MeshLine& line : piece.lines)
            out6[2] += static_cast<int>(line.points.size());
    }

    out6[3] = static_cast<int>(u.edges.size());
    out6[4] = static_cast<int>(u.points.size());

    return 0;
}

ON_API int on_mesh_unroll_pieces(
    const on_mesh_unroll* unrolled, on_mesh_piece* out, int* out_faces
) {
    if (!unrolled)
        return ON_ERR_INPUT;

    for (const MeshPiece& piece : unrolled->result.pieces) {
        if (out)
            *out++ = {static_cast<int>(piece.faces.size()),
                static_cast<int>(piece.lines.size()),
                piece.fits ? 1 : 0,
                0,
                piece.length_error,
                piece.area_error};

        if (out_faces)
            out_faces = std::copy(piece.faces.begin(), piece.faces.end(), out_faces);
    }

    return 0;
}

ON_API int on_mesh_unroll_lines(
    const on_mesh_unroll* unrolled,
    int* out_kinds,
    int* out_carried,
    int* out_sizes,
    double* out_xy
) {
    if (!unrolled)
        return ON_ERR_INPUT;

    for (const MeshPiece& piece : unrolled->result.pieces)
        for (const MeshLine& line : piece.lines) {
            if (out_kinds)
                *out_kinds++ = line.kind;

            if (out_carried)
                *out_carried++ = line.carried;

            if (out_sizes)
                *out_sizes++ = static_cast<int>(line.points.size());

            if (out_xy)
                for (const Point2a& p : line.points)
                    out_xy = std::copy(p.begin(), p.end(), out_xy);
        }

    return 0;
}

ON_API int on_mesh_unroll_edges(const on_mesh_unroll* unrolled, on_mesh_edge* out) {
    if (!unrolled || !out)
        return ON_ERR_INPUT;

    for (const MeshUnrollEdge& e : unrolled->result.edges)
        *out++ = {e.face_a,
            e.side_a,
            e.face_b,
            e.side_b,
            e.state,
            e.angle};

    return 0;
}

ON_API int on_mesh_unroll_mesh(const on_mesh_unroll* unrolled, double* out_xy, int* out_corners) {
    if (!unrolled)
        return ON_ERR_INPUT;

    if (out_xy)
        for (const Point2a& p : unrolled->result.points)
            out_xy = std::copy(p.begin(), p.end(), out_xy);

    if (out_corners)
        for (size_t f = 0; f < unrolled->face_sizes.size(); f++) {
            const std::vector<int>& points = unrolled->result.face_points[f];

            if (points.empty())
                out_corners = std::fill_n(out_corners, unrolled->face_sizes[f], -1);
            else
                out_corners = std::copy(points.begin(), points.end(), out_corners);
        }

    return 0;
}

ON_API int on_mesh_unroll_tries(const on_mesh_unroll* unrolled, on_mesh_try* out) {
    if (!unrolled)
        return ON_ERR_INPUT;

    if (out)
        for (const MeshTry& t : unrolled->result.tries)
            *out++ = {t.shape,
                t.pieces,
                t.taken ? 1 : 0,
                0,
                t.regular,
                t.sheets,
                t.fill};

    return static_cast<int>(unrolled->result.tries.size());
}
