// Faces laid against their neighbours across the joints, and so grouped into parts.
#pragma once
#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

#include "one_face.h"

namespace on_core::unrolling {

struct Run {
    int face;
    int loop;
    int first;
    int count;
};

/// True when the edges of a joint exist in the flat pattern.
inline bool run_exists(const std::vector<Work>& works, const Run& r) {
    if (r.face < 0 || r.face >= static_cast<int>(works.size()))
        return false;

    const Work& w = works[r.face];

    if (!laid_flat(w.report) || r.loop < 0 || r.loop >= static_cast<int>(w.flat.size()))
        return false;

    const int n = static_cast<int>(w.loops[r.loop].size());

    return r.first >= 0 && r.first < n && r.count >= 2 && r.count <= n + 1;
}

/// The samples of a run, in the order of the loop.
inline std::vector<Sample> run_samples(const Work& work, const Run& r) {
    const FlatLoop& loop = work.flat[r.loop];
    const int n = static_cast<int>(loop.vertex_at.size());
    const int total = static_cast<int>(loop.samples.size());
    const int from = loop.vertex_at[r.first];
    const int to = loop.vertex_at[(r.first + r.count - 1) % n];
    std::vector<Sample> out{loop.samples[from]};

    for (int i = (from + 1) % total;; i = (i + 1) % total) {
        out.push_back(loop.samples[i]);

        if (i == to)
            break;
    }

    return out;
}

inline Ring flat_of(const std::vector<Sample>& samples, const Move& move) {
    Ring out;

    for (const Sample& s : samples)
        out.push_back(move({s.flat.x, s.flat.y}));

    return out;
}

/// True when run b goes against run a in space.
inline bool runs_opposed(
    const Work& a,
    const std::vector<Sample>& sa,
    const Work& b,
    const std::vector<Sample>& sb
) {
    const V3 a0 = a.surface.at(sa.front().u, sa.front().v).s;
    const V3 a1 = a.surface.at(sa.back().u, sa.back().v).s;
    const V3 b0 = b.surface.at(sb.front().u, sb.front().v).s;
    const V3 b1 = b.surface.at(sb.back().u, sb.back().v).s;

    return norm(a0 - b1) + norm(a1 - b0) < norm(a0 - b0) + norm(a1 - b1);
}

/// The rigid move that lays polyline p on polyline q as well as possible (least squares over points
/// at equal shares of the length), p turned over first when `mirror` is set.
inline Move fit(const Ring& p, const Ring& q, bool mirror) {
    const int PROBES = 33;
    Ring from = at_equal_steps(p, PROBES);
    const Ring to = at_equal_steps(q, PROBES);
    Move move;
    move.mirror = mirror;
    Point2a pc{0, 0};
    Point2a qc{0, 0};

    for (int k = 0; k < PROBES; k++) {
        if (mirror)
            from[k][1] = -from[k][1];

        pc = {pc[0] + from[k][0] / PROBES, pc[1] + from[k][1] / PROBES};
        qc = {qc[0] + to[k][0] / PROBES, qc[1] + to[k][1] / PROBES};
    }

    double along = 0;
    double across = 0;

    for (int k = 0; k < PROBES; k++) {
        const double px = from[k][0] - pc[0];
        const double py = from[k][1] - pc[1];
        const double qx = to[k][0] - qc[0];
        const double qy = to[k][1] - qc[1];
        along += px * qx + py * qy;
        across += px * qy - py * qx;
    }

    const double angle = std::atan2(across, along);
    move.c = std::cos(angle);
    move.s = std::sin(angle);
    move.tx = qc[0] - (move.c * pc[0] - move.s * pc[1]);
    move.ty = qc[1] - (move.s * pc[0] + move.c * pc[1]);

    return move;
}

inline std::vector<Ring> moved_rings(const Work& work, const Move& move) {
    std::vector<Ring> rings;

    for (const FlatLoop& loop : work.flat)
        rings.push_back(flat_of(loop.samples, move));

    return rings;
}

/// Lays face b against the placed face a along their joint, if the two flat edges agree and b does
/// not come to lie on a face of the part. Two candidates: b as it is, and b turned over (its normal
/// points the other way).
inline bool attach(
    std::vector<Work>& works,
    const std::vector<int>& part,
    const Run& ra,
    const Run& rb,
    const Limits& limits
) {
    const Work& a = works[ra.face];
    Work& b = works[rb.face];
    const std::vector<Sample> sa = run_samples(a, ra);
    std::vector<Sample> sb = run_samples(b, rb);

    if (runs_opposed(
            a,
            sa,
            b,
            sb
        ))
        std::reverse(sb.begin(), sb.end());

    const Ring edge_a = flat_of(sa, a.move);
    const Ring edge_b = flat_of(sb, Move{});

    if (open_length(edge_a) <= limits.join)
        return false; // a tip: nothing to lay against

    for (bool mirror : {false, true}) {
        const Move move = fit(edge_b, edge_a, mirror);

        if (apart(flat_of(sb, move), edge_a) > limits.join)
            continue;

        const std::vector<Ring> rings = moved_rings(b, move);
        const Box box = box_of(rings);
        const double sliver =
            limits.join * closed_length(rings[0]); // what two edges within the tolerance can share
        bool free = true;

        for (int other : part) {
            const std::vector<Ring> placed = moved_rings(works[other], works[other].move);
            free = free && (box.apart_from(box_of(placed)) ||
                               shared_area(rings, placed, limits.scale) <= sliver);
        }

        if (!free)
            continue;

        b.move = move;

        return true;
    }

    return false;
}

struct Sides {
    Run a;
    Run b;
};

/// The two sides of a joint, the side of `face` first.
inline Sides sides_of(const UnrollJoint& q, int face) {
    const Run a{q.face_a,
        q.loop_a,
        q.first_a,
        q.count_a};
    const Run b{q.face_b,
        q.loop_b,
        q.first_b,
        q.count_b};

    if (a.face == face)
        return {a, b};

    return {b, a};
}

/// The usable joints of every face.
inline std::vector<std::vector<int>> joints_of_faces(
    const std::vector<Work>& works, const std::vector<UnrollJoint>& joints
) {
    std::vector<std::vector<int>> of_face(works.size());

    for (size_t j = 0; j < joints.size(); j++) {
        const Sides sides = sides_of(joints[j], joints[j].face_a);

        if (!run_exists(works, sides.a) || !run_exists(works, sides.b) ||
            sides.a.face == sides.b.face)
            continue;

        of_face[sides.a.face].push_back(static_cast<int>(j));
        of_face[sides.b.face].push_back(static_cast<int>(j));
    }

    return of_face;
}

/// Groups the faces into parts: from the largest face on, neighbours are laid on across the joints.
inline std::vector<std::vector<int>> group_faces(
    std::vector<Work>& works,
    const std::vector<UnrollJoint>& joints,
    bool separate,
    const Limits& limits
) {
    std::vector<std::vector<int>> of_face(works.size());

    if (!separate)
        of_face = joints_of_faces(works, joints);

    std::vector<int> order;

    for (size_t f = 0; f < works.size(); f++)
        if (laid_flat(works[f].report) && works[f].report.part < 0)
            order.push_back(static_cast<int>(f));

    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        return works[a].report.area > works[b].report.area;
    });
    std::vector<std::vector<int>> parts;
    std::vector<char> placed(works.size(), 0);

    for (int seed : order) {
        if (placed[seed])
            continue;

        std::vector<int> part{seed};
        placed[seed] = 1;
        works[seed].move = Move{};

        for (size_t next = 0; next < part.size(); next++)
            for (int j : of_face[part[next]]) {
                const Sides sides = sides_of(joints[j], part[next]);
                const int other = sides.b.face;

                if (placed[other] || !attach(
                                         works,
                                         part,
                                         sides.a,
                                         sides.b,
                                         limits
                                     ))
                    continue;

                placed[other] = 1;
                part.push_back(other);
            }

        parts.push_back(std::move(part));
    }

    return parts;
}

} // namespace on_core::unrolling
