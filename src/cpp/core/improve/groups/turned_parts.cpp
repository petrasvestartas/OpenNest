// Filler: parts at an angle, their edges, the angles worth a try.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <vector>

#include "../../geometry/ring_math.h"
#include "filler.h"

namespace on_core::grouping {

/// Prepares a part for the search.
Part Filler::make_part(const TidyGroup& g) {
    Part p;

    for (size_t k = 0; k < g.rings.size(); k++)
        if (g.rings[k].size() >= 6)
            p.rings.push_back(to_ring(g.rings[k], k == 0));

    p.rotations = g.rotations;

    for (const std::vector<Vec>& r : p.rings) {
        p.area += signed_area(r);
        p.points += static_cast<int>(r.size());

        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            p.perimeter += length(r[i] - r[j]);

        const std::vector<Edge> own = guides(r, p.bent);
        p.guide.insert(p.guide.end(), own.begin(), own.end());
    }

    for (Vec v : p.rings[0])
        for (Vec w : p.rings[0])
            p.reach = std::max(p.reach, length(v - w));

    p.inner = point_inside(p.rings);
    p.angles = free_angles(p);

    return p;
}

/// The edges of a ring that others lie against. Straight edges as they are, short ones between
/// them are round corners; a curve is straightened first. Sets bent when points were left out.
std::vector<Edge> Filler::guides(const std::vector<Vec>& r, bool& bent) const {
    double straight = 0;
    double around = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
        const double l = length(r[i] - r[j]);
        around += l;

        if (l >= 0.05 * size_)
            straight += l;
    }

    const bool curve = straight < 0.7 * around;
    std::vector<int> keep(r.size());
    std::iota(keep.begin(), keep.end(), 0);

    if (curve)
        keep = few_points(r);

    if (keep.size() < r.size())
        bent = true;

    std::vector<Edge> own;

    if (keep.size() >= 3)
        for (size_t i = 0, j = keep.size() - 1; i < keep.size(); j = i++)
            own.push_back(edge(r[keep[j]], r[keep[i]]));

    drop_round_corners(own);
    // of a curve edges from all around, of anything else the longest ones
    std::vector<int> order(own.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (curve)
            return bits(a) < bits(b);

        return own[a].len > own[b].len;
    });

    for (size_t k = 0; k < order.size() && k < 8; k++)
        own[order[k]].lean = true;

    return own;
}

/// The points of a ring that are kept for the search.
std::vector<int> Filler::few_points(const std::vector<Vec>& ring) const {
    std::vector<double> xy;

    for (Vec v : ring) {
        xy.push_back(v.x);
        xy.push_back(v.y);
    }

    const std::vector<unsigned char> free(ring.size(), 0);

    return rdp_ring({static_cast<int>(ring.size()), xy.data()}, 5e-4 * size_, free.data());
}

/// Leaves out the short edges when three others stay, and gives those the corner they meet in.
void Filler::drop_round_corners(std::vector<Edge>& own) const {
    const auto small = [&](const Edge& e) {
        return e.len < 0.02 * size_;
    };
    const long count = std::count_if(own.begin(), own.end(), small);

    if (count + 3 > static_cast<long>(own.size()))
        return;

    const bool round = own.size() > 4 && count > 0;
    own.erase(std::remove_if(own.begin(), own.end(), small), own.end());

    if (!round)
        return;

    for (size_t i = 0, j = own.size() - 1; i < own.size(); j = i++) {
        Edge& e = own[j];
        Edge& f = own[i]; // the corner between e and f
        const double turn = cross(e.dir, f.dir);

        if (std::fabs(turn) < 0.05)
            continue;

        const Vec corner = e.b + e.dir * (cross(f.a - e.b, f.dir) / turn);

        if (length(corner - e.b) < 0.03 * size_ && length(corner - f.a) < 0.03 * size_)
            e.last = f.first = corner;
    }
}

/// The part at an angle, computed once.
std::shared_ptr<const Turned> Filler::turned(int group, double angle, bool placed) {
    const std::uint64_t key = mix(static_cast<std::uint64_t>(group) + 1) ^ grid(angle * size_);
    std::shared_ptr<const Turned>& known = turned_[key];

    // An almost equal angle will do for a part that gets its place here, not for one that has
    // it already. The angle of such a one is not kept either: an engine rounds it, and beside
    // it no part would fit without play.
    if (known && known->group == group && (!placed || known->angle == angle))
        return known;

    const Part& p = parts_[group];
    held_ += static_cast<size_t>(p.points) + 10 * p.guide.size();
    std::shared_ptr<Turned> q = std::make_shared<Turned>();
    q->group = group;
    q->angle = angle;
    const double c = std::cos(angle);
    const double s = std::sin(angle);
    const auto turn = [&](Vec v) {
        return Vec{c * v.x - s * v.y, s * v.x + c * v.y};
    };

    for (const std::vector<Vec>& r : p.rings) {
        q->rings.emplace_back();
        q->rings.back().reserve(r.size());

        for (Vec v : r)
            q->rings.back().push_back(turn(v));
    }

    for (Vec v : q->rings[0])
        q->box.add(v);

    q->inner = turn(p.inner);

    for (const Edge& e : p.guide) {
        Edge f = edge(turn(e.b), turn(e.a));
        f.lean = e.lean;
        f.first = turn(e.last);
        f.last = turn(e.first);
        q->guide.push_back(f);

        for (Vec v : {f.a, f.b, (f.a + f.b) * 0.5})
            q->probes.push_back(v);
    }

    if (placed)
        return q;

    return known = q;
}

/// Angles for a part that leans on nothing yet: the ends and the middle of every range of
/// angles in which it fits the sheet.
std::vector<double> Filler::free_angles(const Part& part) const {
    std::vector<double> angles;

    if (part.rotations > 0) {
        for (int k = 0; k < std::min(part.rotations, 8); k++)
            angles.push_back(2 * kPi * k / part.rotations);

        return angles;
    }

    const auto fits = [&](double a) {
        const double c = std::cos(a);
        const double s = std::sin(a);
        Box b;

        for (Vec v : part.rings[0])
            b.add({c * v.x - s * v.y, s * v.x + c * v.y});

        return b.x1 - b.x0 <= sheet_box_.x1 - sheet_box_.x0 &&
               b.y1 - b.y0 <= sheet_box_.y1 - sheet_box_.y0;
    };
    const auto border = [&](double in, double off) {
        for (int k = 0; k < 30; k++) {
            const double m = 0.5 * (in + off);
            (fits(m) ? in : off) = m;
        }

        return in;
    };
    const int n = 360;
    const double step = 2 * kPi / n;
    int first = 0;

    while (first < n && fits(first * step))
        first++;

    if (first == n)
        return angles; // fits at any angle: its edges say enough

    for (int k = first; k < first + n; k++) {
        if (!fits(k * step))
            continue;

        const double lo = border(k * step, (k - 1) * step);

        while (fits((k + 1) * step))
            k++;

        const double hi = border(k * step, (k + 1) * step);

        for (double t : {0.0,
                 0.25,
                 0.5,
                 0.75,
                 1.0})
            angles.push_back(lo + t * (hi - lo));
    }

    return angles;
}

/// Adds what is free of all other parts, and where it runs into them when it slides along the
/// edge.
void Filler::lean(State& state, const Pose* by) {
    const bool half = state.placed.empty() && rect_;
    std::uint64_t own;

    if (by)
        own = by->name;
    else
        own = 0;

    for (size_t g = 0; g < parts_.size() && !out(); g++) {
        if (state.left[g] <= 0 || parts_[g].area > sheet_area_ - state.area + eps_ * size_)
            continue;

        const std::shared_ptr<const std::vector<Place>> list =
            places(by, static_cast<int>(g), half);
        work += static_cast<double>(list->size());
        extra += FOUND_WORK;

        for (const Place& l : *list) {
            Pose p = l.pose;
            bool ok = true;

            for (const Pose& o : state.placed)
                if (o.name != own && overlap(*p.part, p.at, o)) {
                    ok = false;
                    break;
                }

            if (!ok)
                continue;

            for (const Pose& o : state.placed)
                if (o.name != own && close(*p.part, p.at, o))
                    p.contact += contact(
                        *p.part,
                        p.at,
                        o.part->guide,
                        o.at
                    );

            state.open.push_back(p);

            if (l.aligned && !state.placed.empty())
                for (double way : {1.0, -1.0}) {
                    const double t = slide(
                        *p.part,
                        p.at,
                        l.dir * way,
                        state
                    );
                    const Vec at = p.at + l.dir * (way * t);

                    if (t > 1e-4 * size_ && t < 4 * size_ &&
                        free_at(
                            *p.part,
                            at,
                            state
                        ))
                        offer(state, p.part, at);
                }
        }
    }
}

} // namespace on_core::grouping
