// Filler: whether a part may lie at a place, on the sheet and beside the others.
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "ClipperFast.h"
#include "../../geometry/ring_math.h"
#include "filler.h"

namespace on_core::grouping {

/// The edges of `rings`, moved by `by`, that reach into the box.
void Filler::reaching(
    const std::vector<std::vector<Vec>>& rings,
    Vec by,
    const Box& box,
    std::vector<std::pair<Vec, Vec>>& out
) {
    out.clear();
    // eps to all sides: an edge on the side of the box may not be lost by rounding
    const double x0 = box.x0 - by.x - eps_;
    const double x1 = box.x1 - by.x + eps_;
    const double y0 = box.y0 - by.y - eps_;
    const double y1 = box.y1 - by.y + eps_;

    for (const std::vector<Vec>& r : rings) {
        work += static_cast<double>(r.size());
        Vec u = r.back();

        for (const Vec v : r) {
            if (!((u.x < x0 && v.x < x0) || (u.x > x1 && v.x > x1) || (u.y < y0 && v.y < y0) ||
                    (u.y > y1 && v.y > y1)))
                out.push_back({u + by, v + by});

            u = v;
        }
    }
}

/// Do the two boundaries cross deeper than eps, where both can be? `a` is moved by `by`.
bool Filler::crossing(
    const std::vector<std::vector<Vec>>& a,
    Vec by,
    const std::vector<std::vector<Vec>>& b,
    const Box& both
) {
    reaching(
        a,
        by,
        both,
        near_a_
    );

    if (near_a_.empty())
        return false;

    reaching(
        b, {},
        both,
        near_b_
    );
    work += static_cast<double>(near_a_.size() * near_b_.size());

    for (const auto& [p, q] : near_a_) {
        const Vec d = q - p;
        const double tol = eps_ * std::sqrt(dot(d, d));

        for (const auto& [u, v] : near_b_) {
            const double cu = cross(d, u - p);
            const double cv = cross(d, v - p);

            if (!((cu > tol && cv < -tol) || (cu < -tol && cv > tol)))
                continue;

            const Vec e = v - u;
            const double tol2 = eps_ * std::sqrt(dot(e, e));
            const double cp = cross(e, p - u);
            const double cq = cross(e, q - u);

            if ((cp > tol2 && cq < -tol2) || (cp < -tol2 && cq > tol2))
                return true;
        }
    }

    return false;
}

/// Is one of the points, moved by `by`, inside `b` deeper than eps?
bool Filler::deep_inside(
    const std::vector<Vec>& points,
    Vec by,
    const std::vector<std::vector<Vec>>& b,
    const Box& bb
) {
    for (const Vec v : points) {
        const Vec p = v + by;

        if (p.x <= bb.x0 + eps_ || p.x >= bb.x1 - eps_ || p.y <= bb.y0 + eps_ ||
            p.y >= bb.y1 - eps_)
            continue;

        for (const std::vector<Vec>& s : b)
            work += static_cast<double>(s.size());

        if (!inside(b, p))
            continue;

        double nearest = 1e300;

        for (const std::vector<Vec>& s : b)
            for (size_t k = 0, l = s.size() - 1; k < s.size(); l = k++)
                nearest = std::min(
                    nearest, dist_to_segment(
                                 p.x,
                                 p.y,
                                 s[l].x,
                                 s[l].y,
                                 s[k].x,
                                 s[k].y
                             )
                );

        if (nearest > eps_)
            return true;
    }

    return false;
}

/// True when the part overlaps a placed one.
bool Filler::overlap(const Turned& m, Vec at, const Pose& o) {
    const Turned& p = *o.part;
    const Vec by = at - o.at;
    const Box& a = m.box;
    const Box& b = p.box;

    if (a.x1 + by.x <= b.x0 + eps_ || b.x1 <= a.x0 + by.x + eps_ || a.y1 + by.y <= b.y0 + eps_ ||
        b.y1 <= a.y0 + by.y + eps_)
        return false;

    const Box both{std::max(a.x0 + by.x, b.x0),
        std::max(a.y0 + by.y, b.y0),
        std::min(a.x1 + by.x, b.x1),
        std::min(a.y1 + by.y, b.y1)};

    return crossing(
               m.rings,
               by,
               p.rings,
               both
           ) ||
           inside(p.rings, m.inner + by) ||
           deep_inside(
               m.probes,
               by,
               p.rings,
               p.box
           ) ||
           deep_inside(
               p.probes,
               by * -1,
               m.rings,
               m.box
           );
}

/// A sheet of another engine keeps to the sheet and the other parts as exactly as one of
/// fill(): sound() compares areas only, and a long edge a little too far out is a small area.
/// Not counted as work.
bool Filler::exact(const std::vector<Pose>& placed) {
    const double before = work;
    bool good = true;

    for (size_t k = 0; k < placed.size() && good; k++) {
        good = on_sheet(*placed[k].part, placed[k].at);

        for (size_t l = 0; l < k && good; l++)
            good = !overlap(*placed[k].part, placed[k].at, placed[l]);
    }

    work = before;

    return good && sound(placed);
}

/// The last word on a sheet, with code of its own: no two parts share more area than eps along
/// their outline.
bool Filler::sound(const std::vector<Pose>& placed) {
    using namespace Clipper2Lib;
    const double scale = 16 / eps_;
    std::vector<Paths64> shapes;
    const auto whole = [&](const std::vector<std::vector<Vec>>& rings, Vec at) {
        Paths64 paths;

        for (const std::vector<Vec>& r : rings) {
            paths.emplace_back();

            for (Vec v : r)
                paths.back().emplace_back(
                    std::llround((v.x + at.x) * scale), std::llround((v.y + at.y) * scale)
                );
        }

        return paths;
    };
    const auto shared = [&](const Paths64& a, const Paths64& b, bool rest) {
        return std::fabs(Area(
                   rest ? Difference(a, b, FillRule::NonZero) : Intersect(a, b, FillRule::NonZero)
               )) /
               (scale * scale);
    };
    const Paths64 stock = whole(sheet_, {});

    for (const Pose& p : placed) {
        const double most = eps_ * parts_[p.part->group].perimeter;
        shapes.push_back(whole(p.part->rings, p.at));
        extra += POINT_WORK * parts_[p.part->group].points;

        if (shared(shapes.back(), stock, true) > most)
            return false;

        for (size_t k = 0; k + 1 < shapes.size(); k++)
            if (GetBounds(shapes[k]).Intersects(GetBounds(shapes.back())) &&
                shared(shapes[k], shapes.back(), false) > most)
                return false;
    }

    return true;
}

/// True when the part lies on the sheet and clear of its holes.
bool Filler::on_sheet(const Turned& m, Vec at) {
    if (m.box.x0 + at.x < sheet_box_.x0 - eps_ || m.box.y0 + at.y < sheet_box_.y0 - eps_ ||
        m.box.x1 + at.x > sheet_box_.x1 + eps_ || m.box.y1 + at.y > sheet_box_.y1 + eps_)
        return false;

    if (rect_)
        return true;

    if (!inside(sheet_, m.inner + at) || crossing(
                                             m.rings,
                                             at,
                                             sheet_,
                                             sheet_box_
                                         ))
        return false;

    for (const std::vector<Vec>& r : m.rings)
        for (Vec v : r) {
            const Vec p = v + at;

            if (inside(sheet_, p))
                continue;

            double nearest = 1e300;

            for (const Edge& e : sheet_edges_)
                nearest = std::min(
                    nearest, dist_to_segment(
                                 p.x,
                                 p.y,
                                 e.a.x,
                                 e.a.y,
                                 e.b.x,
                                 e.b.y
                             )
                );

            if (nearest > eps_)
                return false;
        }

    return true;
}

bool Filler::free_at(const Turned& m, Vec at, const State& state) {
    if (!on_sheet(m, at))
        return false;

    for (const Pose& o : state.placed)
        if (overlap(m, at, o))
            return false;

    return true;
}

bool Filler::close(const Turned& m, Vec at, const Pose& o) const {
    const Box& a = m.box;
    const Box& b = o.part->box;

    return a.x1 + at.x > b.x0 + o.at.x - near_ && b.x1 + o.at.x > a.x0 + at.x - near_ &&
           a.y1 + at.y > b.y0 + o.at.y - near_ && b.y1 + o.at.y > a.y0 + at.y - near_;
}

} // namespace on_core::grouping
