// Where does a part still fit on a finished sheet? Built and called by missed.py; shares no code
// with the solvers.
//
// free space F = sheet - (sheet edge and holes grown by the margin) - (placed parts grown by the
// spacing), all grown less by a third of the tolerance, so that a place without any play is found
// as well. For a part P at one angle the places are the moves t with P + t inside F: no edge of P +
// t crosses an edge of F, one point of P + t lies in F, and no ring of F lies in the material of P
// + t. The moves for which two edges cross form a parallelogram, so the places are a window minus
// all parallelograms. The windows come from a raster that only leaves out moves that are
// impossible.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
#include "clipper2/clipper.h"
using namespace Clipper2Lib;

namespace {
struct P2 {
    double x;
    double y;
};

typedef std::vector<P2> Ring;
const double PI = 3.14159265358979323846, INF = 1e300;

double ring_area(const Ring& r) {
    double a = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        a += r[j].x * r[i].y - r[i].x * r[j].y;

    return 0.5 * a;
}

double edge_distance(P2 p, P2 a, P2 b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double n = dx * dx + dy * dy;
    double t;

    if (n > 0)
        t = std::min(1.0, std::max(0.0, ((p.x - a.x) * dx + (p.y - a.y) * dy) / n));
    else
        t = 0.0;

    return std::hypot(p.x - a.x - t * dx, p.y - a.y - t * dy);
}

bool inside(const std::vector<Ring>& rings, P2 p) {
    bool in = false;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            if ((r[i].y > p.y) != (r[j].y > p.y) &&
                p.x < r[i].x + (p.y - r[i].y) * (r[j].x - r[i].x) / (r[j].y - r[i].y))
                in = !in;

    return in;
}

// Squared distance to the nearest zero of f, one row after the other (Felzenszwalb and
// Huttenlocher).
void transform_1d(
    const float* f,
    float* d,
    int n,
    int step,
    std::vector<int>& v,
    std::vector<double>& z
) {
    int k = 0;
    v[0] = 0;
    z[0] = -INF;
    z[1] = INF;

    for (int q = 1; q < n; q++) {
        double s;

        for (;;) {
            const int p = v[k];
            s = ((double(f[q * step]) + double(q) * q) - (double(f[p * step]) + double(p) * p)) /
                (2.0 * q - 2.0 * p);

            if (s > z[k] || k == 0)
                break;

            k--;
        }

        if (s <= z[k]) {
            v[k] = q;
            z[k + 1] = INF;
            continue;
        }

        v[++k] = q;
        z[k] = s;
        z[k + 1] = INF;
    }

    k = 0;

    for (int q = 0; q < n; q++) {
        while (z[k + 1] < q)
            k++;

        d[q] = float(double(q - v[k]) * (q - v[k]) + f[v[k] * step]);
    }
}

void distances(std::vector<float>& f, int w, int h) {
    std::vector<int> v(std::max(w, h) + 1);
    std::vector<double> z(std::max(w, h) + 2);
    std::vector<float> line(std::max(w, h));

    for (int x = 0; x < w; x++) {
        transform_1d(
            &f[x],
            line.data(),
            h,
            w,
            v,
            z
        );

        for (int y = 0; y < h; y++)
            f[size_t(y) * w + x] = line[y];
    }

    for (int y = 0; y < h; y++) {
        transform_1d(
            &f[size_t(y) * w],
            line.data(),
            w,
            1,
            v,
            z
        );
        std::copy(line.begin(), line.begin() + w, &f[size_t(y) * w]);
    }
}

struct Space {
    double unit = 1; // unit: integer units per length; raster origin and step
    double tol = 0;
    double x0 = 0;
    double y0 = 0;
    double h = 1;
    int w = 0;
    int ht = 0;
    std::vector<Ring> rings; // free space, in lengths
    std::vector<float> room; // upper bound of the signed distance to its edge, in lengths
};

Path64 to_path(const double* xy, int n, double unit) {
    Path64 p;

    for (int i = 0; i < n; i++)
        p.emplace_back(std::llround(xy[2 * i] * unit), std::llround(xy[2 * i + 1] * unit));

    return p;
}

void raster(Space& s, double step) {
    double lo_x = INF;
    double lo_y = INF;
    double hi_x = -INF;
    double hi_y = -INF;

    for (const Ring& r : s.rings)
        for (P2 p : r) {
            lo_x = std::min(lo_x, p.x);
            lo_y = std::min(lo_y, p.y);
            hi_x = std::max(hi_x, p.x);
            hi_y = std::max(hi_y, p.y);
        }

    if (s.rings.empty())
        return;

    s.h = step;
    s.x0 = lo_x - step;
    s.y0 = lo_y - step;
    s.w = int((hi_x - lo_x) / step) + 4;
    s.ht = int((hi_y - lo_y) / step) + 4;
    const size_t n = size_t(s.w) * s.ht;
    const float far = 1e12f;
    std::vector<char> in(n, 0);

    for (int y = 0; y < s.ht; y++) {
        std::vector<double> cuts;
        const double py = s.y0 + y * step;

        for (const Ring& r : s.rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                if ((r[i].y > py) != (r[j].y > py))
                    cuts.push_back(r[i].x + (py - r[i].y) * (r[j].x - r[i].x) / (r[j].y - r[i].y));

        std::sort(cuts.begin(), cuts.end());

        for (size_t c = 0; c + 1 < cuts.size(); c += 2)
            for (int x = std::max(0, int(std::ceil((cuts[c] - s.x0) / step)));
                x < s.w && s.x0 + x * step <= cuts[c + 1]; x++)
                in[size_t(y) * s.w + x] = 1;
    }

    std::vector<float> free_side(n);
    std::vector<float> edge(n, far);

    for (size_t i = 0; i < n; i++)
        free_side[i] = in[i] ? far : 0.f;

    for (const Ring& r : s.rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const int m = 1 + int(2 * std::hypot(r[i].x - r[j].x, r[i].y - r[j].y) / step);

            for (int k = 0; k <= m; k++) {
                const int x = int(std::lround((r[j].x + (r[i].x - r[j].x) * k / m - s.x0) / step));
                const int y = int(std::lround((r[j].y + (r[i].y - r[j].y) * k / m - s.y0) / step));
                edge[size_t(y) * s.w + x] = 0.f;
            }
        }

    distances(free_side, s.w, s.ht);
    distances(edge, s.w, s.ht);
    s.room.resize(n);

    for (size_t i = 0; i < n; i++) // a marked node lies less than one step from the true edge
        s.room[i] = float(
            in[i] ? step * std::sqrt(double(free_side[i]))
                  : -std::max(0.0, step * std::sqrt(double(edge[i])) - step)
        );
}

struct Probe {
    double x;
    double y;
    double r;
}; // a circle inside the part, or a point of its edge with r = 0

std::vector<Probe> probes(const std::vector<Ring>& rings) {
    double lo_x = INF;
    double lo_y = INF;
    double hi_x = -INF;
    double hi_y = -INF;
    double around = 0;

    for (P2 p : rings[0]) {
        lo_x = std::min(lo_x, p.x);
        lo_y = std::min(lo_y, p.y);
        hi_x = std::max(hi_x, p.x);
        hi_y = std::max(hi_y, p.y);
    }

    const double step = std::max(hi_x - lo_x, hi_y - lo_y) / 90;
    const double thin = std::min(hi_x - lo_x, hi_y - lo_y) / 12;
    std::vector<Probe> all;
    std::vector<Probe> out;

    for (double y = lo_y + 0.5 * std::min(step, thin); y < hi_y; y += std::min(step, thin * 1.01))
        for (double x = lo_x + 0.5 * std::min(step, thin); x < hi_x;
            x += std::min(step, thin * 1.01)) {
            if (!inside(rings, {x, y}))
                continue;

            double d = INF;

            for (const Ring& r : rings)
                for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                    d = std::min(d, edge_distance({x, y}, r[j], r[i]));

            all.push_back({x, y, d});
        }

    while (out.size() < 20 && !all.empty()) {
        const Probe best =
            *std::max_element(all.begin(), all.end(), [](const Probe& a, const Probe& b) {
                return a.r < b.r;
            });
        out.push_back(best);
        all.erase(
            std::remove_if(
                all.begin(), all.end(),
                [&](const Probe& a) {
                    return std::hypot(a.x - best.x, a.y - best.y) < 0.9 * best.r + 1e-12 ||
                           &a == &best;
                }
            ),
            all.end()
        );

        if (best.r <= 0)
            break;
    }

    if (out.empty())
        return out;

    for (size_t i = 0, j = rings[0].size() - 1; i < rings[0].size(); j = i++)
        around += std::hypot(rings[0][i].x - rings[0][j].x, rings[0][i].y - rings[0][j].y);

    for (size_t i = 0, j = rings[0].size() - 1; i < rings[0].size(); j = i++) {
        const P2 a = rings[0][j];
        const P2 b = rings[0][i];
        const int m = std::max(1, int(std::hypot(b.x - a.x, b.y - a.y) / (around / 40)));

        for (int k = 0; k < m; k++)
            out.push_back({a.x + (b.x - a.x) * k / m, a.y + (b.y - a.y) * k / m, 0});
    }

    return out;
}

std::vector<double> angles_of(
    const Space& s,
    const std::vector<Ring>& part,
    int steps,
    const double* first,
    int n_first,
    int most
) {
    std::vector<double> out(first, first + n_first);

    if (steps < 0)
        return out;

    if (steps > 0) {
        for (int k = 0; k < steps; k++)
            out.push_back(2 * PI * k / steps);

        return out;
    }

    std::vector<char> taken(7200, 0); // one angle per twentieth of a degree
    const auto add = [&](double a) {
        a = std::fmod(a, 2 * PI);

        if (a < 0)
            a += 2 * PI;

        const int k = int(std::lround(a / (2 * PI) * 7200)) % 7200;

        if (!taken[k]) {
            taken[k] = 1;
            out.push_back(a);
        }
    };

    for (int k = 0; k < 4; k++)
        add(k * PI / 2);

    double size = 0;

    for (P2 p : part[0])
        for (P2 q : {part[0][0]})
            size = std::max(size, std::hypot(p.x - q.x, p.y - q.y));

    struct Pair {
        double angle;
        double weight;
    };

    std::vector<Pair> pairs;

    for (size_t i = 0, j = part[0].size() - 1; i < part[0].size(); j = i++) {
        const double ax = part[0][i].x - part[0][j].x;
        const double ay = part[0][i].y - part[0][j].y;
        const double la = std::hypot(ax, ay);

        if (la < 0.08 * size)
            continue;

        for (const Ring& r : s.rings)
            for (size_t k = 0, l = r.size() - 1; k < r.size(); l = k++) {
                const double bx = r[k].x - r[l].x;
                const double by = r[k].y - r[l].y;
                const double lb = std::hypot(bx, by);

                if (lb < 0.08 * size)
                    continue;

                pairs.push_back(
                    {std::atan2(by, bx) - std::atan2(ay, ax), std::min(la, lb)}
                ); // material left of both
            }
    }

    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        return a.weight > b.weight;
    });

    for (const Pair& p : pairs) {
        if (int(out.size()) >= most)
            break;

        add(p.angle);
    }

    for (int k = 0; k < 72; k++)
        add(k * PI / 36);

    return out;
}
} // namespace

extern "C" {
// rings: all rings one after the other, sizes[n_rings]. keep[k]: distance ring k keeps from parts;
// kind[k]: 0 sheet edge, 1 sheet hole, 2 outer ring of a placed part, 3 hole of the part before it.
// step: raster.
void* mf_space(
    int n_rings,
    const int* sizes,
    const int* kind,
    const double* keep,
    const double* xy,
    double tol,
    double step
) {
    Space* s = new Space;
    s->tol = tol;
    s->unit = 8.0 / tol;
    Paths64 solid;
    Paths64 edge;
    const auto grow = [&](const Paths64& p, double by) {
        const double d = (by - 0.35 * tol) * s->unit;

        if (by > tol)
            return InflatePaths(
                p,
                d,
                JoinType::Round,
                EndType::Polygon,
                2.0,
                0.2 * tol * s->unit
            );

        return InflatePaths(
            p,
            d,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        );
    };

    for (int k = 0; k < n_rings; k++) {
        Path64 ring = to_path(xy, sizes[k], s->unit);
        xy += 2 * sizes[k];

        if (kind[k] == 0) {
            const Rect64 b = GetBounds(ring);
            const int64_t m =
                std::max(b.Width(), b.Height()) / 4 + int64_t(4 * (keep[k] + tol) * s->unit);
            edge = Difference(
                {Path64{{b.left - m, b.top - m}, {b.right + m, b.top - m},
                    {b.right + m, b.bottom + m}, {b.left - m, b.bottom + m}}},
                {ring}, FillRule::NonZero
            );
            const Paths64 g = grow(edge, keep[k]);
            solid.insert(solid.end(), g.begin(), g.end());
            edge = {ring};
            continue;
        }

        Paths64 one = {ring};
        double by = keep[k];

        while (k + 1 < n_rings && kind[k + 1] == 3) {
            k++;
            one.push_back(to_path(xy, sizes[k], s->unit));
            xy += 2 * sizes[k];
        }

        one = Union(one, FillRule::EvenOdd);
        const Paths64 g = grow(one, by);
        solid.insert(solid.end(), g.begin(), g.end());
    }

    const Rect64 b = GetBounds(edge);
    const Paths64 frame = {Path64{{b.left - 9, b.top - 9}, {b.right + 9, b.top - 9},
        {b.right + 9, b.bottom + 9}, {b.left - 9, b.bottom + 9}}};

    for (const Path64& p : Difference(frame, Union(solid, FillRule::Positive), FillRule::NonZero)) {
        if (p.size() < 3)
            continue;

        Ring r;

        for (const Point64& q : p)
            r.push_back({q.x / s->unit, q.y / s->unit});

        s->rings.push_back(r);
    }

    raster(*s, step);

    return s;
}

void mf_free(void* s) {
    delete static_cast<Space*>(s);
}

double mf_area(void* v) {
    double a = 0;

    for (const Ring& r : static_cast<Space*>(v)->rings)
        a += ring_area(r);

    return a;
}

// Looks for places of a part (rings as drawn, outer first). steps: allowed turns, 0 = any angle.
// first: angles tried before.
// steps < 0: only the angles of first. box: the part must stay within x0, y0, x1, y1. goal: 0 = the
// first place found, 1 / 2 / 3 / 4 = smallest right end / smallest top / largest left end / largest
// bottom, over all angles. out: angle, tx, ty, area of the places at that angle.
// Returns the number of angles tried until the place was found, 0 = the part fits nowhere.
int mf_fit(
    void* space,
    int n_rings,
    const int* sizes,
    const double* xy,
    int steps,
    int n_first,
    const double* first,
    int most_angles,
    const double* box,
    int goal,
    double* out
) {
    const Space& s = *static_cast<Space*>(space);

    if (s.rings.empty() || s.room.empty())
        return 0;

    std::vector<Ring> part(n_rings);
    double material = 0;
    double room = 0;

    for (int k = 0; k < n_rings; k++) {
        for (int i = 0; i < sizes[k]; i++, xy += 2)
            part[k].push_back({xy[0], xy[1]});

        if ((ring_area(part[k]) > 0) != (k == 0))
            std::reverse(part[k].begin(), part[k].end());

        material += ring_area(part[k]);
    }

    for (const Ring& r : s.rings)
        room += ring_area(r);

    if (room < material * 0.999)
        return 0;

    const std::vector<Probe> probe = probes(part);

    if (probe.empty())
        return 0;

    const double slack = 1.4143 * s.h + 2 * s.tol;
    std::vector<int> nodes;

    for (size_t i = 0; i < s.room.size(); i++)
        if (s.room[i] >= probe[0].r - slack)
            nodes.push_back(int(i));

    if (nodes.empty())
        return 0;

    const std::vector<double> angles = angles_of(
        s,
        part,
        steps,
        first,
        n_first,
        most_angles
    );
    double best = INF;
    int found = 0;
    int tried = 0;

    for (double angle : angles) {
        tried++;
        const double c = std::cos(angle);
        const double sn = std::sin(angle);
        double lo_x = INF;
        double lo_y = INF;
        double hi_x = -INF;
        double hi_y = -INF;
        std::vector<Ring> turned = part;

        for (Ring& r : turned)
            for (P2& p : r) {
                p = {c * p.x - sn * p.y, sn * p.x + c * p.y};
                lo_x = std::min(lo_x, p.x);
                hi_x = std::max(hi_x, p.x);
                lo_y = std::min(lo_y, p.y);
                hi_y = std::max(hi_y, p.y);
            }

        // moves that keep the part in the box
        double min_x = box[0] - lo_x;
        double max_x = box[2] - hi_x;
        double min_y = box[1] - lo_y;
        double max_y = box[3] - hi_y;

        if (goal == 1)
            max_x = std::min(max_x, best - hi_x);

        if (goal == 2)
            max_y = std::min(max_y, best - hi_y);

        if (goal == 3)
            min_x = std::max(min_x, -best - lo_x);

        if (goal == 4)
            min_y = std::max(min_y, -best - lo_y);

        if (min_x > max_x || min_y > max_y)
            continue;

        std::vector<Probe> q = probe;

        for (Probe& p : q)
            p = {c * p.x - sn * p.y, sn * p.x + c * p.y, p.r};

        std::vector<int> left;
        std::vector<char> on(s.room.size(), 0);

        for (int n : nodes) {
            const double tx = s.x0 + (n % s.w) * s.h - q[0].x;
            const double ty = s.y0 + (n / s.w) * s.h - q[0].y;

            if (tx < min_x - s.h || tx > max_x + s.h || ty < min_y - s.h || ty > max_y + s.h)
                continue;

            bool ok = true;

            for (size_t k = 1; ok && k < q.size(); k++) {
                const int x = int(std::lround((q[k].x + tx - s.x0) / s.h));
                const int y = int(std::lround((q[k].y + ty - s.y0) / s.h));
                ok = x >= 0 && y >= 0 && x < s.w && y < s.ht &&
                     s.room[size_t(y) * s.w + x] >= q[k].r - slack;
            }

            if (ok) {
                left.push_back(n);
                on[n] = 1;
            }
        }

        for (int start : left) { // groups of neighbouring nodes, at most 12 wide, each a window
            if (on[start] != 1)
                continue;

            const int from_x = start % s.w;
            const int from_y = start / s.w;
            std::vector<int> stack = {start};
            on[start] = 2;
            int x_a = s.w;
            int x_b = 0;
            int y_a = s.ht;
            int y_b = 0;

            while (!stack.empty()) {
                const int n = stack.back();
                const int x = n % s.w;
                const int y = n / s.w;
                stack.pop_back();
                x_a = std::min(x_a, x);
                x_b = std::max(x_b, x);
                y_a = std::min(y_a, y);
                y_b = std::max(y_b, y);

                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++)
                        if (x + dx >= 0 && x + dx < s.w && y + dy >= 0 && y + dy < s.ht &&
                            std::abs(x + dx - from_x) <= 6 && std::abs(y + dy - from_y) <= 6 &&
                            on[n + dy * s.w + dx] == 1) {
                            on[n + dy * s.w + dx] = 2;
                            stack.push_back(n + dy * s.w + dx);
                        }
            }

            const double wx0 = std::max(min_x, s.x0 + (x_a - 1) * s.h - q[0].x);
            const double wx1 = std::min(max_x, s.x0 + (x_b + 1) * s.h - q[0].x);
            const double wy0 = std::max(min_y, s.y0 + (y_a - 1) * s.h - q[0].y);
            const double wy1 = std::min(max_y, s.y0 + (y_b + 1) * s.h - q[0].y);

            if (wx0 > wx1 || wy0 > wy1)
                continue;

            const auto I = [&](double v) {
                return int64_t(std::llround(v * s.unit));
            };
            Paths64 crossing;

            for (const Ring& fr : s.rings)
                for (size_t i = 0, j = fr.size() - 1; i < fr.size(); j = i++) {
                    const double fx0 = std::min(fr[i].x, fr[j].x);
                    const double fx1 = std::max(fr[i].x, fr[j].x);
                    const double fy0 = std::min(fr[i].y, fr[j].y);
                    const double fy1 = std::max(fr[i].y, fr[j].y);

                    if (fx1 - lo_x < wx0 || fx0 - hi_x > wx1 || fy1 - lo_y < wy0 ||
                        fy0 - hi_y > wy1)
                        continue;

                    for (const Ring& pr : turned)
                        for (size_t k = 0, l = pr.size() - 1; k < pr.size(); l = k++) {
                            if (fx1 - std::min(pr[k].x, pr[l].x) < wx0 ||
                                fx0 - std::max(pr[k].x, pr[l].x) > wx1 ||
                                fy1 - std::min(pr[k].y, pr[l].y) < wy0 ||
                                fy0 - std::max(pr[k].y, pr[l].y) > wy1)
                                continue;

                            Path64 quad = {{I(fr[j].x) - I(pr[l].x), I(fr[j].y) - I(pr[l].y)},
                                {I(fr[i].x) - I(pr[l].x), I(fr[i].y) - I(pr[l].y)},
                                {I(fr[i].x) - I(pr[k].x), I(fr[i].y) - I(pr[k].y)},
                                {I(fr[j].x) - I(pr[k].x), I(fr[j].y) - I(pr[k].y)}};

                            if (!IsPositive(quad))
                                std::reverse(quad.begin(), quad.end());

                            crossing.push_back(std::move(quad));
                        }
                }

            const int64_t p0 = int64_t(std::floor(wx0 * s.unit));
            const int64_t p1 = int64_t(std::ceil(wx1 * s.unit)) + 1;
            const int64_t r0 = int64_t(std::floor(wy0 * s.unit));
            const int64_t r1 = int64_t(std::ceil(wy1 * s.unit)) + 1;
            const Paths64 window = {Path64{{p0, r0}, {p1, r0}, {p1, r1}, {p0, r1}}};
            PolyTree64 places;
            Clipper64 clip;
            clip.AddSubject(window);
            clip.AddClip(crossing);
            clip.Execute(ClipType::Difference, FillRule::NonZero, places);
            std::vector<const PolyPath64*> open = {&places};

            while (!open.empty()) {
                const PolyPath64* node = open.back();
                open.pop_back();

                for (const std::unique_ptr<Clipper2Lib::PolyPath64>& child : *node)
                    open.push_back(child.get());

                if (node == &places || node->IsHole() || node->Polygon().size() < 3)
                    continue;

                Paths64 piece = {node->Polygon()};

                for (const std::unique_ptr<Clipper2Lib::PolyPath64>& child : *node)
                    piece.push_back(child->Polygon());

                const double size = std::fabs(Area(piece));

                if (size < 2)
                    continue; // rounding

                // one point well inside the piece decides for all of it
                Paths64 core = piece;

                for (double by = std::sqrt(size) / 4; by > 0.4; by /= 2) {
                    const Paths64 in = InflatePaths(
                        piece,
                        -by,
                        JoinType::Miter,
                        EndType::Polygon
                    );

                    if (!in.empty()) {
                        core = in;
                        break;
                    }
                }

                const P2 t = {core[0][0].x / s.unit, core[0][0].y / s.unit};

                if (!inside(s.rings, {q[0].x + t.x, q[0].y + t.y}))
                    continue;

                bool holds_ring = false;

                for (const Ring& r : s.rings)
                    holds_ring = holds_ring || inside(turned, {r[0].x - t.x, r[0].y - t.y});

                if (holds_ring)
                    continue;

                if (goal == 0) {
                    out[0] = angle;
                    out[1] = t.x;
                    out[2] = t.y;
                    out[3] = size / s.unit / s.unit;

                    return tried;
                }

                for (const Point64& v : node->Polygon()) {
                    const double x = v.x / s.unit;
                    const double y = v.y / s.unit;
                    double value;

                    if (goal == 1)
                        value = hi_x + x;
                    else if (goal == 2)
                        value = hi_y + y;
                    else if (goal == 3)
                        value = -(lo_x + x);
                    else
                        value = -(lo_y + y);

                    if (value < best - s.tol) {
                        best = value;
                        found = tried;
                        out[0] = angle;
                        out[1] = x;
                        out[2] = y;
                        out[3] = size / s.unit / s.unit;
                    }
                }
            }
        }
    }

    return found;
}
}
