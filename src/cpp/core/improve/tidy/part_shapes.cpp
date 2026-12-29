// Shapes of the parts, and where two of them may not lie.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// True once the caller asked to stop or the clock ran out; from then on no work is left for
/// any sheet.
bool Tidy::halted() {
    if (halt_)
        return true;

    if ((set_.stopped && set_.stopped()) || std::chrono::steady_clock::now() >= deadline_) {
        halt_ = true;
        work_ = std::max(work_, limit_);
    }

    return halt_;
}

/// Asked in every loop that does geometry.
bool Tidy::over() {
    return work_ >= limit_ || halted();
}

/// Half of a sheet's work is for straightening, the rest for the moves that follow.
bool Tidy::half_over() {
    return work_ >= begin_ + 0.5 * (limit_ - begin_) || halted();
}

// ---- shapes ---------------------------------------------------------------------------------
long long Tidy::angle_key(double a) {
    a = std::fmod(a, 2 * kPi);

    if (a < 0)
        a += 2 * kPi;

    long long k = std::llround(a * 1e8);

    if (k >= std::llround(2 * kPi * 1e8))
        return 0;

    return k;
}

/// The shape of a part at an angle, prepared once.
int Tidy::shape_of(int group, bool mirrored, double angle) {
    const auto key = std::make_tuple(group, mirrored ? 1 : 0, angle_key(angle));
    const auto known = shape_ids_.find(key);

    if (known != shape_ids_.end())
        return known->second;

    Paths64 rings = turned_rings(group, mirrored, angle);

    for (const Path64& r : rings)
        work_ += 30.0 * double(r.size());

    if (rings.empty()) {
        shapes_.push_back(make_shape({}, tol_));
        return shape_ids_[key] = int(shapes_.size()) - 1;
    }

    const Rect64 drawn = GetBounds(rings[0]);
    Paths64 edge = edge_rings(rings);

    if (set_.gap > 0)
        rings = oriented(InflatePaths(
            rings,
            0.5 * set_.gap * scale_,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        ));

    Shape shape = make_shape(std::move(rings), tol_);
    shape.edge = std::move(edge);

    if (set_.gap > 0 && !shape.rings.empty())
        shape.keep = drawn;

    shapes_.push_back(std::move(shape));

    return shape_ids_[key] = int(shapes_.size()) - 1;
}

/// The rings of a part at an angle, on the grid.
Paths64 Tidy::turned_rings(int group, bool mirrored, double angle) const {
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    Paths64 rings;

    for (const std::vector<double>& r : groups_[group].rings) {
        Path64 p;

        for (size_t i = 0; i + 1 < r.size(); i += 2) {
            double x = r[i];

            if (mirrored)
                x = -x;

            const double y = r[i + 1];
            p.emplace_back(
                std::llround((c * x - s * y) * scale_), std::llround((s * x + c * y) * scale_)
            );
        }

        rings.push_back(std::move(p));
    }

    rings = oriented(std::move(rings));

    if (set_.solid_parts) // holes of parts are not to be used: the part is its outline, filled
        rings.erase(
            std::remove_if(
                rings.begin(), rings.end(),
                [](const Path64& r) {
                    return Area(r) < 0;
                }
            ),
            rings.end()
        );

    return rings;
}

/// The part as it is tested against the edge of the sheet; empty when that is the shape itself.
Paths64 Tidy::edge_rings(const Paths64& rings) const {
    if (!own_edge())
        return {};

    const double gap = set_.edge_gap * scale_;

    if (gap < 1.0)
        return rings;

    return InflatePaths(
        rings,
        gap,
        JoinType::Round,
        EndType::Polygon,
        2.0,
        1.0 // chords of the round corners stay within one grid step of the gap
    );
}

/// Work of a Minkowski sum and its union: it grows faster than the number of edge pairs.
double Tidy::sum_work(size_t a, size_t b) {
    const double pairs = double(a) * double(b);
    return 10.0 * pairs * (1.0 + pairs / 400.0);
}

/// Where the origin of b may not lie when a has its origin at 0, 0.
const Paths64& Tidy::nfp(int a, int b) {
    const auto key = std::make_pair(a, b);
    auto it = nfps_.find(key);

    if (it != nfps_.end())
        return it->second;

    const Shape& A = shapes_[a];
    const Shape& B = shapes_[b];

    for (const Path64& ring : A.slim)
        work_ += sum_work(ring.size(), B.pattern.size());

    // Small shapes keep the plain sum: it is quick there, and its corners are the places the
    // finish tries.
    const size_t pairs = std::accumulate(
                             A.slim.begin(),
                             A.slim.end(),
                             size_t(0),
                             [](size_t n, const Path64& r) {
                                 return n + r.size();
                             }
                         ) *
                         B.pattern.size();
    Paths64 all;

    if (pairs < 256 || !nest::clipfast::minkowskiMaterial(
                           A.slim,
                           B.pattern,
                           all
                       )) {
        for (const Path64& ring : A.slim) {
            for (Path64& p : MinkowskiSum(B.pattern, ring, true))
                all.push_back(std::move(p));

            all.push_back(TranslatePath(ring, -B.inner.x, -B.inner.y));
        }

        all = Union(all, FillRule::NonZero);
    }

    // A hole is a position in which b lies in a pocket of a. Rounding also leaves holes where b
    // lies on a itself.
    Paths64 out;

    for (Path64& p : all) {
        if (Area(p) < 0 && !p.empty()) {
            work_ += 40.0 * double(A.slim[0].size() + B.slim[0].size());

            if (Area(Intersect(A.slim, TranslatePaths(B.slim, p[0].x, p[0].y), FillRule::NonZero)) >
                8.0 * B.perimeter)
                continue;
        }

        out.push_back(std::move(p));
    }

    return nfps_[key] = std::move(out);
}

/// True when the edge distance is below half the gap. The parts are then grown by more than the
/// sheet shrinks, and could end in a corner of a hole; so the edge is tested by itself as well.
bool Tidy::own_edge() const {
    return (set_.edge_gap - 0.5 * set_.gap) * scale_ <= -1.0;
}

/// Is `over`, what lies where it must not, no more than rounding? An area alone lets the tip of
/// a sharp corner through, on a long outline far into its neighbour: it must also be thinner
/// than `width` units everywhere.
bool Tidy::only_rounding(const Paths64& over, double slack, double width) {
    return over.empty() || (Area(over) <= slack && InflatePaths(
                                                       over,
                                                       -0.5 * width,
                                                       JoinType::Miter,
                                                       EndType::Polygon,
                                                       2.0
                                                   )
                                                       .empty());
}

/// True when a shape lies free at a place; skip1, skip2: copies that do not count.
bool Tidy::clear(
    const Shape& b,
    double px,
    double py,
    int skip1,
    int skip2
) {
    const Paths64 at = TranslatePaths(b.rings, std::llround(px), std::llround(py));
    const double slack = 8.0 * b.perimeter;
    work_ += 20.0 * double(b.rings[0].size());

    if (!only_rounding(Difference(at, sheet_, FillRule::NonZero), slack, 2 * kReach))
        return false;

    if (!b.edge.empty()) {
        work_ += 20.0 * double(b.edge[0].size());
        const Paths64 edge = TranslatePaths(b.edge, std::llround(px), std::llround(py));

        if (!only_rounding(Difference(edge, sheet_drawn_, FillRule::NonZero), slack, 4))
            return false;
    }

    for (size_t k = 0; k < items_.size(); k++) {
        if (int(k) == skip1 || int(k) == skip2 || out_[k])
            continue;

        const Item& q = items_[k];
        const Rect64& qb = shapes_[q.shape].box;

        if (qb.left + q.px > b.box.right + px || qb.right + q.px < b.box.left + px ||
            qb.top + q.py > b.box.bottom + py || qb.bottom + q.py < b.box.top + py)
            continue;

        const Paths64 other =
            TranslatePaths(shapes_[q.shape].rings, std::llround(q.px), std::llround(q.py));
        work_ += 20.0 * double(b.rings[0].size() + other[0].size());

        if (!only_rounding(Intersect(at, other, FillRule::NonZero), slack, 2 * kReach))
            return false;
    }

    return true;
}

} // namespace on_core::tidying
