// The lines of a part: outline, holes, creases and rulings.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "joints.h"

namespace on_core::unrolling {

inline void cut_into_pieces(Work& work) {
    work.pieces.clear();

    for (const FlatLoop& loop : work.flat) {
        const int n = static_cast<int>(loop.vertex_at.size());
        std::vector<Ring> edges;

        for (int i = 0; i < n; i++)
            edges.push_back(flat_of(
                run_samples(
                    work, Run{0,
                              static_cast<int>(work.pieces.size()),
                              i,
                              2}
                ),
                work.move
            ));

        work.pieces.push_back(std::move(edges));
    }
}

/// The points of a run as they are now, creases already taken over included.
inline Ring run_points(const Work& work, const Run& r) {
    const std::vector<Ring>& edges = work.pieces[r.loop];
    Ring out;

    for (int k = 0; k + 1 < r.count; k++)
        for (const Point2a& p : edges[(r.first + k) % edges.size()])
            if (out.empty() || distance(out.back(), p) > 0)
                out.push_back(p);

    return out;
}

/// Gives the run of a face the points of its neighbour: the first edge takes them all, the other
/// edges of the run are emptied, and the edges before and behind are tied to the new ends.
inline void take_over(Work& work, const Run& r, const Ring& points) {
    std::vector<Ring>& edges = work.pieces[r.loop];
    const int n = static_cast<int>(edges.size());

    for (int k = 0; k + 1 < r.count; k++)
        edges[(r.first + k) % n].clear();

    edges[r.first] = points;

    if (r.count - 1 >= n)
        return; // the run is the whole loop

    Ring& before = edges[(r.first + n - 1) % n];
    Ring& behind = edges[(r.first + r.count - 1) % n];

    if (!before.empty())
        before.back() = points.front();

    if (!behind.empty())
        behind.front() = points.back();
}

/// A joint whose two edges lie on each other in the part is a crease: one line, shared by both
/// faces.
inline void find_creases(
    std::vector<Work>& works,
    const std::vector<UnrollJoint>& joints,
    int part,
    const Limits& limits,
    UnrollPart& out
) {
    for (const UnrollJoint& q : joints) {
        const auto [a, b] = sides_of(q, q.face_a);

        if (!run_exists(works, a) || !run_exists(works, b) || a.face == b.face)
            continue;

        if (works[a.face].report.part != part || works[b.face].report.part != part)
            continue;

        const Ring line = run_points(works[a.face], a);
        Ring other = run_points(works[b.face], b);

        if (line.size() < 2 || other.size() < 2 || open_length(line) <= limits.join)
            continue;

        const bool opposed =
            distance(line.front(), other.back()) + distance(line.back(), other.front()) <
            distance(line.front(), other.front()) + distance(line.back(), other.back());

        if (opposed)
            std::reverse(other.begin(), other.end());

        if (apart(line, other) > limits.join)
            continue;

        take_over(works[b.face], b, opposed ? Ring(line.rbegin(), line.rend()) : line);
        out.lines.push_back({UNROLL_CREASE, a.face, thinned_line(line, 0.5 * limits.tolerance)});
    }
}

/// The rings of a face, put together from its pieces.
inline std::vector<Ring> rings_of_pieces(const Work& work) {
    std::vector<Ring> rings;

    for (const std::vector<Ring>& edges : work.pieces) {
        Ring ring;

        for (const Ring& edge : edges)
            for (size_t i = 0; i + 1 < edge.size(); i++)
                ring.push_back(edge[i]);

        turn_ring(ring, rings.empty()); // outline counter-clockwise, holes clockwise
        rings.push_back(std::move(ring));
    }

    return rings;
}

inline void add_ring(
    UnrollPart& part,
    Ring ring,
    int face,
    double tolerance
) {
    const bool outline = signed_area(ring) > 0;
    ring = thinned_ring(ring, 0.5 * tolerance);

    if (ring.size() >= 3)
        part.lines.push_back({outline ? UNROLL_OUTLINE : UNROLL_HOLE, face, std::move(ring)});
}

/// The outline of several joined faces: their union. The creases were made equal point by point
/// before, so the faces meet without a gap on the grid.
inline void add_union(
    const std::vector<Work>& works,
    const std::vector<int>& faces,
    const Limits& limits,
    UnrollPart& part
) {
    Paths64 all;

    for (int f : faces)
        for (Path64& path : on_grid(rings_of_pieces(works[f]), limits.scale))
            all.push_back(std::move(path));

    for (const Path64& path : Clipper2Lib::Union(all, Clipper2Lib::FillRule::Positive)) {
        Ring ring;

        for (const Clipper2Lib::Point64& p : path)
            ring.push_back({p.x / limits.scale, p.y / limits.scale});

        // Corners where three faces meet may differ by the tolerance and leave a hair of a hole.
        if (std::fabs(signed_area(ring)) > limits.join * closed_length(ring))
            add_ring(
                part,
                std::move(ring),
                -1,
                limits.tolerance
            );
    }
}

/// The piece of the line origin + s * (dx, dy) around s = 0 that lies in the face: up to the
/// nearest edge on each side. A corner of a loop the line passes within `touch` ends it too; the
/// rulings of a cone end in its tip, where the flat line would run on into another part of the
/// face.
inline bool cut_to_rings(
    const std::vector<Ring>& rings,
    const Point2a& origin,
    double dx,
    double dy,
    double touch,
    double& back,
    double& front
) {
    const double BIG = std::numeric_limits<double>::max();
    const double length = std::hypot(dx, dy);
    back = -BIG;
    front = BIG;
    const auto meet = [&](double s) {
        if (s > 0)
            front = std::min(front, s);
        else
            back = std::max(back, s);
    };

    for (const Ring& ring : rings)
        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const double px = ring[j][0] - origin[0];
            const double py = ring[j][1] - origin[1];

            if (std::fabs(px * dy - py * dx) <= touch * length)
                meet((px * dx + py * dy) / (length * length));

            const double ex = ring[i][0] - ring[j][0];
            const double ey = ring[i][1] - ring[j][1];
            const double det = dx * ey - dy * ex;

            if (det == 0)
                continue;

            const double on_edge = (px * dy - py * dx) / det;

            if (on_edge >= 0 && on_edge < 1)
                meet((px * ey - py * ex) / det);
        }

    return back > -BIG && front < BIG;
}

/// Straight lines of the surface across a curved face, through points on the diagonal of its
/// parameter box.
inline void add_rulings(
    const Work& work,
    int face,
    int count,
    const Limits& limits,
    UnrollPart& part
) {
    const FlatMap map(work.surface, 0.1 * limits.tolerance);
    Box box;

    for (const std::array<double, 2>& p : work.loops[0])
        box.add(p);

    const std::vector<Ring> rings = moved_rings(work, work.move);

    for (int k = 0; k < count; k++) {
        const double t = (k + 0.5) / count;
        const double u = box.x0 + t * (box.x1 - box.x0);
        const double v = box.y0 + t * (box.y1 - box.y0);
        double du;
        double dv;
        double back;
        double front;
        Sample at;

        if (!inside_loops(work.loops, u, v) || !ruling_at(
                                                   work.surface.at(u, v),
                                                   work.report.size,
                                                   du,
                                                   dv
                                               ))
            continue;

        if (!flat_sample(
                work,
                map,
                u,
                v,
                nullptr,
                at
            ))
            continue;

        const Point2a along = map.direction(
            u,
            v,
            at.flat,
            du,
            dv
        );
        const Point2a origin = work.move({at.flat.x, at.flat.y});
        const Point2a ahead = work.move({at.flat.x + along[0], at.flat.y + along[1]});
        const double dx = ahead[0] - origin[0];
        const double dy = ahead[1] - origin[1];

        if (!cut_to_rings(
                rings,
                origin,
                dx,
                dy,
                limits.join,
                back,
                front
            ))
            continue;

        part.lines.push_back(
            {UNROLL_RULING, face,
                {{origin[0] + back * dx, origin[1] + back * dy},
                    {origin[0] + front * dx, origin[1] + front * dy}}}
        );
    }
}

/// The outlines, holes, creases and rulings of one part.
inline UnrollPart lines_of_part(
    std::vector<Work>& works,
    const std::vector<int>& faces,
    const std::vector<UnrollJoint>& joints,
    int index,
    const UnrollSettings& settings,
    const Limits& limits
) {
    UnrollPart part;
    UnrollPart inner; // creases and rulings come behind outlines and holes

    for (int f : faces)
        cut_into_pieces(works[f]);

    if (faces.size() == 1) {
        for (Ring& ring : rings_of_pieces(works[faces[0]]))
            add_ring(
                part,
                std::move(ring),
                faces[0],
                limits.tolerance
            );
    } else {
        find_creases(
            works,
            joints,
            index,
            limits,
            inner
        );
        add_union(
            works,
            faces,
            limits,
            part
        );
    }

    std::stable_sort(
        part.lines.begin(), part.lines.end(), [](const UnrollPolyline& a, const UnrollPolyline& b) {
            return a.kind < b.kind;
        }
    );

    for (int f : faces)
        if (settings.rulings > 0)
            add_rulings(
                works[f],
                f,
                settings.rulings,
                limits,
                inner
            );

    part.lines.insert(part.lines.end(), inner.lines.begin(), inner.lines.end());

    return part;
}

} // namespace on_core::unrolling
