// The C functions that lay a mesh flat.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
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

/// The settings as they are today, from a caller that may be older.
on_mesh_unroll_settings complete(const on_mesh_unroll_settings& given) {
    if (given.struct_size < static_cast<int>(offsetof(on_mesh_unroll_settings, rivet_size)))
        throw std::invalid_argument("struct_size");

    on_mesh_unroll_settings settings{};
    std::memcpy(
        &settings, &given, std::min(sizeof(settings), static_cast<size_t>(given.struct_size))
    );

    return settings;
}

/// The settings from the C interface.
MeshUnrollSettings from_c(const on_mesh_unroll_settings& given) {
    const on_mesh_unroll_settings settings = complete(given);

    if (!std::isfinite(
            settings.max_angle + settings.regular + settings.straightness + settings.max_stretch +
            settings.sheet_width + settings.sheet_height + settings.tolerance + settings.gap +
            settings.stripe_width + settings.stripe_length + settings.flap_width +
            settings.flap_angle + settings.rivet_size + settings.rivet_spacing
        ))
        throw std::invalid_argument("settings");

    if (settings.method < MESH_UNFOLD || settings.method > MESH_FLATTEN ||
        settings.weight < MESH_WEIGHT_BEST || settings.weight > MESH_WEIGHT_SIZE ||
        settings.shape < MESH_SHAPE_FREE || settings.shape > MESH_SHAPE_STRIPES ||
        settings.stripe_direction < MESH_STRIPES_BEST ||
        settings.stripe_direction > MESH_STRIPES_DIAGONAL || settings.flaps < 0 ||
        settings.flaps > 3)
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
    s.min_faces = settings.min_faces;
    s.stripe_direction = settings.stripe_direction;
    s.stripe_width = settings.stripe_width;
    s.stripe_length = settings.stripe_length;
    s.flaps = settings.flaps;
    s.flap_width = settings.flap_width;
    s.flap_angle = settings.flap_angle;
    s.rivet_size = settings.rivet_size;
    s.rivet_spacing = settings.rivet_spacing;

    return s;
}

/// Lines as their sizes and then all points. Throws for a size below 0.
std::vector<std::vector<Point3a>> read_lines(int count, const int* sizes, const double* xyz) {
    std::vector<std::vector<Point3a>> lines(count);

    for (int k = 0; k < count; k++) {
        if (sizes[k] < 0)
            throw std::invalid_argument("line");

        for (int p = 0; p < sizes[k]; p++, xyz += 3)
            lines[k].push_back({xyz[0], xyz[1], xyz[2]});
    }

    return lines;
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
    int guide_count,
    const int* guide_sizes,
    const double* guide_xyz,
    const on_mesh_unroll_settings* settings
) try {
    if (point_count < 0 || face_count < 0 || wish_count < 0 || carried_count < 0 ||
        guide_count < 0 || !settings)
        return nullptr;

    if ((point_count > 0 && !xyz) || (face_count > 0 && (!face_sizes || !corners)) ||
        (wish_count > 0 && (!wish_points || !wish_weights)) ||
        (carried_count > 0 && (!carried_sizes || !carried_xyz)) ||
        (guide_count > 0 && (!guide_sizes || !guide_xyz)))
        return nullptr;

    std::vector<MeshEdgeWish> wishes;

    for (int k = 0; k < wish_count; k++)
        wishes.push_back({wish_points[2 * k], wish_points[2 * k + 1], wish_weights[k]});

    const PolygonMesh mesh = read_mesh(
        point_count,
        xyz,
        face_count,
        face_sizes,
        corners
    );

    MeshUnrolled result = mesh_unroll(
        mesh,
        wishes,
        read_lines(carried_count, carried_sizes, carried_xyz),
        read_lines(guide_count, guide_sizes, guide_xyz),
        from_c(*settings)
    );
    std::vector<int> sizes(face_sizes, face_sizes + face_count);

    if (!result.stripes.faces.empty())
        sizes.assign(result.stripes.faces.size(), 3);

    return new on_mesh_unroll{std::move(result), std::move(sizes)};
} catch (...) {
    return nullptr;
}

ON_API void on_mesh_unroll_destroy(on_mesh_unroll* unrolled) {
    delete unrolled;
}

ON_API int on_mesh_unroll_counts(const on_mesh_unroll* unrolled, int* out8) {
    if (!unrolled || !out8)
        return ON_ERR_INPUT;

    const MeshUnrolled& u = unrolled->result;
    std::fill(out8, out8 + 8, 0);
    out8[0] = static_cast<int>(u.pieces.size());

    for (const MeshPiece& piece : u.pieces) {
        out8[1] += static_cast<int>(piece.lines.size());
        out8[5] += static_cast<int>(piece.faces.size());

        for (const MeshLine& line : piece.lines)
            out8[2] += static_cast<int>(line.points.size());
    }

    out8[3] = static_cast<int>(u.edges.size());
    out8[4] = static_cast<int>(u.points.size());
    out8[6] = static_cast<int>(u.stripes.points.size());
    out8[7] = static_cast<int>(u.stripes.faces.size());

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

ON_API int on_mesh_unroll_stripes(
    const on_mesh_unroll* unrolled, double* out_xyz, int* out_triangles
) {
    if (!unrolled)
        return ON_ERR_INPUT;

    if (out_xyz)
        for (const Point3a& p : unrolled->result.stripes.points)
            out_xyz = std::copy(p.begin(), p.end(), out_xyz);

    if (out_triangles)
        for (const std::vector<int>& f : unrolled->result.stripes.faces)
            out_triangles = std::copy(f.begin(), f.end(), out_triangles);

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
