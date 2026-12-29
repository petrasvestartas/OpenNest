// Pair_block: two equal parts as one block.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// pair_block of tidy_layout.h for group 0. There are no sheets and no copies.
PairBlock Tidy::block() {
    PairBlock out;
    const double area = set_grid_for_block();

    if (!(area > 0))
        return out;

    const double units = area * scale_ * scale_;
    BestPair best;

    for (const double base : main_edge_turns())
        try_pairs(
            base,
            units,
            best,
            out
        );

    if (best.a < 0)
        return out;

    const Shape A = shapes_[best.a];
    const Shape B = shapes_[best.b];
    seat_on_part(
        B,
        best.x,
        best.y,
        A
    );
    const int64_t mx = std::llround(best.x);
    const int64_t my = std::llround(best.y);
    const Rect64 box = around(
        A.keep,
        B.keep,
        mx,
        my
    );
    out.fill = 2 * units / (double(box.Width()) * double(box.Height()));
    const Path64 ring = block_ring(
        A,
        B,
        mx,
        my,
        box,
        out.rectangle
    );

    if (ring.empty())
        return out;

    for (const Point64& q : ring) {
        out.outline.push_back(double(q.x) / scale_);
        out.outline.push_back(double(q.y) / scale_);
    }

    out.dx = best.x / scale_;
    out.dy = best.y / scale_;

    if (!on_steps(out.angle, groups_[0].rotations))
        turn_to_drawn(out);

    out.ok = true;

    return out;
}

Rect64 Tidy::around(
    const Rect64& a,
    const Rect64& b,
    int64_t x,
    int64_t y
) {
    return {std::min(a.left, b.left + x),
        std::min(a.top, b.top + y),
        std::max(a.right, b.right + x),
        std::max(a.bottom, b.bottom + y)};
}

/// Grid and tolerance for the part of group 0. The area of the part, 0 when it has none.
double Tidy::set_grid_for_block() {
    if (groups_.empty() || groups_[0].rings.empty() || groups_[0].rings[0].size() < 6)
        return 0;

    const std::vector<double>& r = groups_[0].rings[0];
    const Extent e(r);
    const double size = e.diagonal();
    double area = 0;

    for (size_t i = 0; i + 1 < r.size(); i += 2) {
        const size_t j = (i + 2) % r.size();
        area += 0.5 * (r[i] * r[j + 1] - r[j] * r[i + 1]);
    }

    if (!(size > 0))
        return 0;

    scale_ = std::ldexp(
        1.0, int(std::floor(std::log2(double(1 << 28) / (3 * e.reach + 2 * size + set_.gap))))
    );
    tol_ = std::max(2.0, usual_tolerance(size) * scale_);
    limit_ = 2e7;

    return std::fabs(area);
}

/// The turns that lay a main edge direction of the part along an axis, whether or not its steps
/// allow it to stand so. At most three, the longest first; none when the part is round.
std::vector<double> Tidy::main_edge_turns() {
    const Shape& drawn = shapes_[shape_of(0, false, 0.0)];

    if (drawn.edges.empty() || drawn.longest < 0.04 * drawn.perimeter)
        return {};

    struct Way {
        double snap;
        double length;
    };

    std::vector<Way> ways;

    for (const Edge& e : drawn.edges) {
        const double phi = std::atan2(e.y1 - e.y0, e.x1 - e.x0);
        double snap = std::round(phi / (kPi / 2)) * (kPi / 2) - phi;

        if (std::fabs(snap) <= 1e-7)
            snap = 0.0;

        auto same = std::find_if(ways.begin(), ways.end(), [&](const Way& w) {
            return std::fabs(w.snap - snap) <= 1e-7;
        });

        if (same == ways.end())
            same = ways.insert(ways.end(), {snap, 0.0});

        same->length += std::hypot(e.x1 - e.x0, e.y1 - e.y0);
    }

    std::stable_sort(ways.begin(), ways.end(), [](const Way& a, const Way& b) {
        return a.length > b.length;
    });

    if (ways.size() > 3)
        ways.resize(3);

    std::vector<double> turned;

    for (const Way& w : ways)
        if (w.length >= 0.15 * drawn.perimeter)
            turned.push_back(w.snap);

    return turned;
}

/// All touching positions of a second copy, in each of its turns, beside the first one turned
/// by `base`. Keeps the pair that fills its box best, of equal ones that with the longest
/// shared edges.
void Tidy::try_pairs(
    double base,
    double units,
    BestPair& best,
    PairBlock& out
) {
    const int a = shape_of(0, false, base);
    const Rect64 alone = shapes_[a].keep;
    out.single_fill =
        std::max(out.single_fill, units / (double(alone.Width()) * double(alone.Height())));

    for (double turn : turns(0)) {
        if (work_ >= limit_)
            break;

        const int b = shape_of(0, false, base + turn);
        const Paths64& places = nfp(a, b);
        const Shape& A = shapes_[a];
        const Shape& B = shapes_[b];

        for (const Path64& path : places) {
            if (Area(path) < 0)
                continue; // not inside a hole of the other copy

            for (const Point64& p : path) {
                const Rect64 box = around(
                    A.keep,
                    B.keep,
                    p.x,
                    p.y
                );
                const double fill = 2 * units / (double(box.Width()) * double(box.Height()));

                if (fill < out.fill - 1e-6)
                    continue;

                const double m = mutual_contact(A, B, p);

                if (m < 0.1 * A.perimeter)
                    continue;

                if (!(fill > out.fill + 1e-6 || m > best.mutual + 2 * tol_))
                    continue;

                best = {a,
                    b,
                    double(p.x),
                    double(p.y),
                    m};
                out.fill = fill;
                out.angle = base;
                out.turn = turn;
            }
        }
    }
}

/// The outline around both copies, or their box when they fill it; empty when they are not one
/// piece.
Path64 Tidy::block_ring(
    const Shape& A,
    const Shape& B,
    int64_t mx,
    int64_t my,
    const Rect64& box,
    bool& rectangle
) const {
    Paths64 both = A.rings;

    for (const Path64& q : B.rings)
        both.push_back(TranslatePath(q, mx, my));

    // closed over the few units left between the two, then drawn in again by the distance grown
    // onto them
    const double grown = 0.5 * set_.gap * scale_;
    Paths64 joined = InflatePaths(
        InflatePaths(
            Union(both, FillRule::NonZero),
            4.0,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        ),
        -4.0 - grown,
        JoinType::Miter,
        EndType::Polygon,
        4.0
    );
    Paths64 outer;

    for (Path64& q : joined)
        if (Area(q) > 0)
            outer.push_back(std::move(q));

    if (outer.size() != 1)
        return {};

    const Path64 ring = TrimCollinear(outer[0]);

    if (ring.size() < 3)
        return {};

    const Rect64 bounds = GetBounds(ring);

    if (Area(ring) < 0.985 * double(bounds.Width()) * double(bounds.Height()))
        return ring;

    rectangle = true;
    const Rect64 all = around(
        bounds,
        box,
        0,
        0
    ); // also holds both copies

    return {
        {all.left, all.top}, {all.right, all.top}, {all.right, all.bottom}, {all.left, all.bottom}};
}

/// The part may not stand as measured: the block is given with the first copy as drawn.
void Tidy::turn_to_drawn(PairBlock& block) {
    const double c = std::cos(-block.angle);
    const double sn = std::sin(-block.angle);
    const auto turn_back = [&](double& x, double& y) {
        const double u = c * x - sn * y;
        y = sn * x + c * y;
        x = u;
    };

    for (size_t k = 0; k + 1 < block.outline.size(); k += 2)
        turn_back(block.outline[k], block.outline[k + 1]);

    turn_back(block.dx, block.dy);
    block.angle = 0;
    block.rectangle = false;
}

} // namespace on_core::tidying
