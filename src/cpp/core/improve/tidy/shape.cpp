#include "shape.h"

#include "../../geometry/clearance.h"

namespace on_core::tidying {

double seg_contact(
    double ax,
    double ay,
    double bx,
    double by,
    const Edge& q,
    double tol
) {
    const double dx = q.x1 - q.x0;
    const double dy = q.y1 - q.y0;
    const double len2 = dx * dx + dy * dy;

    if (len2 < tol * tol)
        return 0;

    const double inv = 1.0 / std::sqrt(len2);

    if (std::fabs(((ax - q.x0) * dy - (ay - q.y0) * dx) * inv) > tol)
        return 0;

    if (std::fabs(((bx - q.x0) * dy - (by - q.y0) * dx) * inv) > tol)
        return 0;

    double t1 = ((ax - q.x0) * dx + (ay - q.y0) * dy) / len2;
    double t2 = ((bx - q.x0) * dx + (by - q.y0) * dy) / len2;

    if (t1 > t2)
        std::swap(t1, t2);

    const double o = std::min(t2, 1.0) - std::max(t1, 0.0);

    if (o > 0)
        return o * std::sqrt(len2);

    return 0;
}

void add_edges(const Paths64& rings, std::vector<Edge>& out, double* perimeter) {
    for (const Path64& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            out.push_back(
                {double(r[j].x),
                    double(r[j].y),
                    double(r[i].x),
                    double(r[i].y)}
            );

            if (perimeter)
                *perimeter += std::hypot(double(r[i].x - r[j].x), double(r[i].y - r[j].y));
        }
}

Paths64 oriented(Paths64 rings) {
    Paths64 out;

    for (Path64& r : rings) {
        if (r.size() >= 2 && r.front() == r.back())
            r.pop_back();

        if (r.size() >= 3)
            out.push_back(std::move(r));
    }

    if (out.empty())
        return out;

    size_t big = 0;

    for (size_t i = 1; i < out.size(); i++)
        if (std::fabs(Area(out[i])) > std::fabs(Area(out[big])))
            big = i;

    std::swap(out[0], out[big]);

    for (size_t i = 0; i < out.size(); i++)
        if ((Area(out[i]) > 0) != (i == 0))
            std::reverse(out[i].begin(), out[i].end());

    return out;
}

Path64 slim_ring(const Path64& ring, bool hole, double allowance) {
    if (ring.size() <= 24)
        return ring;

    std::vector<double> xy;

    for (const Point64& p : ring) {
        xy.push_back(double(p.x));
        xy.push_back(double(p.y));
    }

    const std::vector<double> few =
        reduce_ring(RingView{int(ring.size()), xy.data()}, allowance, hole);
    Path64 out;

    for (size_t k = 0; k + 1 < few.size(); k += 2)
        out.emplace_back(std::llround(few[k]), std::llround(few[k + 1]));

    if (out.size() >= 3 && out.size() < ring.size())
        return out;

    return ring;
}

double length_of(const Edge& e) {
    return std::hypot(e.x1 - e.x0, e.y1 - e.y0);
}

double length_of(const Path64& ring) {
    double sum = 0;

    for (size_t i = 0, k = ring.size() - 1; i < ring.size(); k = i++)
        sum += std::hypot(double(ring[i].x - ring[k].x), double(ring[i].y - ring[k].y));

    return sum;
}

Path64 slightly_smaller(const Path64& ring) {
    Path64 in = ring;
    double best = 0;

    for (Path64& p : InflatePaths(
             Paths64{ring},
             -2.0,
             JoinType::Miter,
             EndType::Polygon,
             2.0
         ))
        if (Area(p) > best) {
            best = Area(p);
            in = std::move(p);
        }

    return in;
}

Path64 sorted_points(const Paths64& rings, const Rect64& box) {
    Path64 out;

    for (const Path64& r : rings)
        for (const Point64& p : r)
            out.emplace_back(p.x - box.left, p.y - box.top);

    std::sort(out.begin(), out.end(), [](const Point64& a, const Point64& b) {
        if (a.x != b.x)
            return a.x < b.x;

        return a.y < b.y;
    });

    return out;
}

Shape make_shape(Paths64 rings, double tol) {
    Shape s;
    s.rings = std::move(rings);

    if (s.rings.empty())
        return s;

    s.box = GetBounds(s.rings[0]);
    s.keep = s.box;
    const double allowance =
        std::max(4.0, 0.002 * std::hypot(double(s.box.Width()), double(s.box.Height())));

    for (size_t r = 0; r < s.rings.size(); r++)
        s.slim.push_back(slim_ring(s.rings[r], r > 0, allowance));

    const Path64 in = slightly_smaller(s.slim[0]);
    s.inner = in[0];

    for (const Point64& p : in)
        s.pattern.emplace_back(-p.x, -p.y);

    add_edges(s.rings, s.edges, &s.perimeter);

    for (const Edge& e : s.edges)
        s.longest = std::max(s.longest, length_of(e));

    // only straight edges of some length can be shared: the many short ones of a curve are left out
    const double least = std::max(8.0 * tol, 0.015 * length_of(s.rings[0]));
    s.edges.erase(
        std::remove_if(
            s.edges.begin(), s.edges.end(),
            [&](const Edge& e) {
                return length_of(e) < least;
            }
        ),
        s.edges.end()
    );

    for (const Path64& r : s.rings) {
        s.boxes.push_back(GetBounds(r));
        s.areas.push_back(Area(r));
        s.net += s.areas.back();
    }

    s.movable = !s.edges.empty() && s.longest >= 0.04 * s.perimeter;

    // what tells two orientations apart: for outlines with many points their box and size
    if (s.rings[0].size() <= 64)
        s.canon = sorted_points(s.rings, s.box);

    return s;
}

} // namespace on_core::tidying
