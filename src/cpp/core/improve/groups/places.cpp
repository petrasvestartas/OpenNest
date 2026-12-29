// Filler: places edge to edge with a part or with the sheet, and how much is shared there.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <tuple>
#include <unordered_set>
#include <vector>

#include "filler.h"

namespace on_core::grouping {

/// Length along which the part runs beside these edges, moved by `by`; a small distance counts
/// less.
double Filler::contact(
    const Turned& m,
    Vec at,
    const std::vector<Edge>& edges,
    Vec by
) {
    double sum = 0;

    for (const Edge& e : m.guide)
        for (const Edge& f : edges) { // both with free space on the left: they face each other
            if (dot(e.dir, f.dir) > -0.9986)
                continue; // three degrees

            const Vec a = e.a + at - by - f.a;
            const Vec b = e.b + at - by - f.a;
            const double da = cross(f.dir, a);
            const double db = cross(f.dir, b);
            const double d = 0.5 * std::fabs(da + db);

            if (d > near_ || std::fabs(da - db) > 2 * near_)
                continue;

            const double ta = dot(a, f.dir);
            const double tb = dot(b, f.dir);
            const double l = std::min(std::max(ta, tb), f.len) - std::max(std::min(ta, tb), 0.0);

            if (l > 0)
                sum += l * (1 - d / near_);
        }

    work += static_cast<double>(m.guide.size() * edges.size());

    return sum;
}

/// Length a part shares with the sheet and the placed parts.
double Filler::contact(const Turned& m, Vec at, const State& state) {
    double sum = contact(
        m,
        at,
        sheet_edges_, {}
    );

    for (const Pose& o : state.placed)
        if (close(m, at, o))
            sum += contact(
                m,
                at,
                o.part->guide,
                o.at
            );

    return sum;
}

/// How far the part can slide along `dir` before it runs into something.
double Filler::slide(
    const Turned& m,
    Vec by,
    Vec dir,
    const State& state
) {
    double best = 1e300;
    const auto hit = [&](Vec p, Vec d, const Edge& f) { // f: free space on the left
        const double into = cross(f.dir, d);

        if (into > -1e-6)
            return;

        const double t = cross(f.dir, p - f.a) / -into;

        if (t < -eps_ || t >= best)
            return;

        const double u = dot(p + d * t - f.a, f.dir);

        if (u > eps_ && u < f.len - eps_)
            best = std::max(0.0, t);
    };
    const auto against = [&](const std::vector<Vec>& points,
                             Vec shift,
                             Vec d,
                             const std::vector<Edge>& edges) {
        for (const Edge& f : edges)
            if (cross(f.dir, d) < -1e-6)
                for (Vec v : points)
                    hit(v + shift, d, f);

        work += static_cast<double>(points.size() * edges.size());
    };
    against(
        m.probes,
        by,
        dir,
        sheet_edges_
    );

    for (const Pose& o : state.placed) {
        against(
            m.probes,
            by - o.at,
            dir,
            o.part->guide
        );
        against(
            o.part->probes,
            o.at - by,
            dir * -1,
            m.guide
        );
    }

    return best;
}

void Filler::offer(State& state, const std::shared_ptr<const Turned>& m, Vec at) {
    state.open.push_back(
        {m,
            at,
            contact(*m, at, state),
            name(m->group, m->angle, at)}
    );
}

/// Where a part at `base` that moves along `dir`, to either side, touches the outline of the
/// sheet.
void Filler::meet_sheet(
    const Turned& m,
    Vec base,
    Vec dir,
    std::vector<Vec>& spots
) const {
    const auto meet = [&](Vec p,
                          Vec way,
                          const Edge& f,
                          double sign) {
        const double into = cross(f.dir, way);

        if (std::fabs(into) < 1e-6)
            return;

        const double t = cross(f.dir, f.a - p) / into;
        const double u = dot(p + way * t - f.a, f.dir);

        if (u > -eps_ && u < f.len + eps_)
            spots.push_back(base + dir * (sign * t));
    };

    for (const Edge& f : sheet_edges_)
        for (const Edge& e : m.guide)
            meet(
                e.a + base,
                dir,
                f,
                1
            );

    for (Vec corner : inner_corners_)
        for (const Edge& e : m.guide)
            meet(
                corner - base,
                dir,
                e,
                -1
            );
}

/// Places at which a part lies edge to edge with a placed one, or with the sheet.
std::shared_ptr<const std::vector<Filler::Place>> Filler::places(
    const Pose* by, int group, bool half
) {
    std::shared_ptr<const std::vector<Place>>& known = places_[mix(
        (by ? by->name
            : half ? 1
                   : 2) +
        static_cast<std::uint64_t>(group) * 0x9e3779b1u
    )];

    if (known)
        return known;

    std::shared_ptr<std::vector<Place>> made = std::make_shared<std::vector<Place>>();
    const Part& part = parts_[group];
    const bool bent = by && parts_[by->part->group].bent;
    std::unordered_set<std::uint64_t> tried;
    const auto free = [&](const Turned& m, Vec at) {
        return on_sheet(m, at) && !(by && overlap(m, at, *by));
    };

    for (const Edge& f : by ? beside(*by) : sheet_edges_) {
        if (f.len < 0.02 * size_ || (by && !f.lean))
            continue;

        for (const Edge& e : part.guide) {
            if (!e.lean)
                continue;

            double angle = std::atan2(f.dir.y, f.dir.x) - std::atan2(e.dir.y, e.dir.x);

            if (part.rotations > 0) {
                const double step = 2 * kPi / part.rotations;
                const double k = std::round(angle / step);

                if (std::fabs(angle - k * step) > 1e-6)
                    continue;

                angle = k * step;
            }

            angle = std::remainder(angle, 2 * kPi);

            if (half && part.rotations % 2 == 0 && (angle <= -1e-9 || angle > kPi - 1e-9))
                continue;

            const std::shared_ptr<const Turned> m = turned(group, angle);
            const Box& box = m->box;

            if (box.x1 - box.x0 > sheet_box_.x1 - sheet_box_.x0 + 2 * eps_ ||
                box.y1 - box.y0 > sheet_box_.y1 - sheet_box_.y0 + 2 * eps_)
                continue;

            const double c = std::cos(angle);
            const double s = std::sin(angle);
            const auto turn = [&](Vec v) {
                return Vec{c * v.x - s * v.y, s * v.x + c * v.y};
            };
            const bool curves = bent && part.bent; // they only meet middle on middle
            std::vector<Vec> spots;

            if (!curves)
                spots = {f.first - turn(e.first), f.last - turn(e.last)};

            if (bent || part.bent)
                spots.push_back((f.a + f.b - turn(e.a) - turn(e.b)) * 0.5);

            const size_t aligned = spots.size();
            // along the line of the edge until the part's box meets the side of the sheet, or
            // the part an edge or inner corner of it
            const Vec base = spots[0];

            if (!curves && !rect_) {
                meet_sheet(
                    *m,
                    base,
                    f.dir,
                    spots
                );
                extra += static_cast<double>(
                    (sheet_edges_.size() + inner_corners_.size()) * m->guide.size()
                );
            } else if (!curves)
                for (const auto& [lo, hi, d] :
                    {std::tuple<double, double, double>{
                         sheet_box_.x0 - box.x0 - base.x, sheet_box_.x1 - box.x1 - base.x, f.dir.x},
                        std::tuple<double, double, double>{sheet_box_.y0 - box.y0 - base.y,
                            sheet_box_.y1 - box.y1 - base.y, f.dir.y}})
                    if (std::fabs(d) > 0.1) {
                        spots.push_back(base + f.dir * (lo / d));
                        spots.push_back(base + f.dir * (hi / d));
                    }

            for (size_t n = 0; n < spots.size(); n++) {
                Vec at = spots[n];
                extra += TRY_WORK;

                if (!tried.insert(name(group, angle, at)).second)
                    continue;

                bool ok = free(*m, at);

                if (!ok && (bent || part.bent))
                    for (double k : {0.25,
                             0.5,
                             1.0,
                             2.0}) {
                        at = spots[n] + Vec{-f.dir.y, f.dir.x} * (k * 5e-4 * size_);

                        if ((ok = free(*m, at)))
                            break;
                    }

                if (!ok)
                    continue;

                const double touch = contact(
                                         *m,
                                         at,
                                         sheet_edges_, {}
                                     ) +
                                     (by ? contact(
                                               *m,
                                               at,
                                               by->part->guide,
                                               by->at
                                           )
                                         : 0.0);
                made->push_back(
                    {{m,
                         at,
                         touch,
                         name(group, angle, at)},
                        f.dir, n < aligned && !curves}
                );
            }
        }
    }

    held_ += 8 * made->size() + 8;

    return known = made;
}

/// The edges of a placed part.
std::vector<Edge> Filler::beside(const Pose& p) const {
    std::vector<Edge> edges = p.part->guide;

    for (Edge& f : edges) {
        f.a = f.a + p.at;
        f.b = f.b + p.at;
        f.first = f.first + p.at;
        f.last = f.last + p.at;
    }

    return edges;
}

} // namespace on_core::grouping
