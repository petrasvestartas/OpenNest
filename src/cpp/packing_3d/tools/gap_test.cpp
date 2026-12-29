// The clearance of nest_spectral, measured on the meshes themselves and not on their voxels: exact
// distances between triangles, how deep one part reaches into another, and the distance to the
// walls. Exit code 1 when a layout fails.
//     gap_test [--quick]
#include "../nest_spectral_capi.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

static const double PI = std::acos(-1.0);
using V = std::array<double, 3>;

static V operator-(const V& a, const V& b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

static V operator+(const V& a, const V& b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}

static V operator*(double s, const V& a) {
    return {s * a[0], s * a[1], s * a[2]};
}

static double dot(const V& a, const V& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static V cross(const V& a, const V& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

static double norm(const V& a) {
    return std::sqrt(dot(a, a));
}

struct Mesh {
    std::vector<V> v;
    std::vector<std::array<int, 3>> t;
    V lo{};
    V hi{};

    void bound() {
        lo = {1e300, 1e300, 1e300};
        hi = {-1e300, -1e300, -1e300};

        for (const V& p : v)
            for (int d = 0; d < 3; d++) {
                lo[d] = std::min(lo[d], p[d]);
                hi[d] = std::max(hi[d], p[d]);
            }
    }
};

// ---- distances ----------------------------------------------------------------------------------
static double point_triangle(
    const V& p,
    const V& a,
    const V& b,
    const V& c
) {
    const V n = cross(b - a, c - a);
    const V* q[3] = {&a, &b, &c};
    bool above = dot(n, n) > 0;
    double best = 1e300;

    for (int i = 0; i < 3; i++) {
        const V& s = *q[i];
        const V& e = *q[(i + 1) % 3];
        const V u = e - s;

        if (dot(cross(n, u), p - s) < 0)
            above = false;

        const double l = dot(u, u);
        double k;

        if (l > 0)
            k = std::clamp(dot(p - s, u) / l, 0.0, 1.0);
        else
            k = 0;

        best = std::min(best, norm(p - (s + k * u)));
    }

    if (above)
        return std::fabs(dot(n, p - a)) / norm(n);

    return best;
}

static double segments(
    const V& p,
    const V& u,
    const V& q,
    const V& w
) { // p..p+u and q..q+w
    const V r = p - q;
    const double a = dot(u, u);
    const double e = dot(w, w);
    const double f = dot(w, r);
    const double c = dot(u, r);
    const double b = dot(u, w);
    const double den = a * e - b * b;
    double s;

    if (den > 1e-14 * a * e)
        s = std::clamp((b * f - c * e) / den, 0.0, 1.0);
    else
        s = 0;

    double t;

    if (e > 0)
        t = (b * s + f) / e;
    else
        t = 0;

    if (t < 0) {
        t = 0;

        if (a > 0)
            s = std::clamp(-c / a, 0.0, 1.0);
        else
            s = 0;
    } else if (t > 1) {
        t = 1;

        if (a > 0)
            s = std::clamp((b - c) / a, 0.0, 1.0);
        else
            s = 0;
    }

    return norm((p + s * u) - (q + t * w));
}

static double box_gap(
    const V& alo,
    const V& ahi,
    const V& blo,
    const V& bhi
) {
    V g{};

    for (int d = 0; d < 3; d++)
        g[d] = std::max({0.0, blo[d] - ahi[d], alo[d] - bhi[d]});

    return norm(g);
}

// Smallest distance between the surfaces, or `best` when it is not smaller.
static double surface_gap(const Mesh& a, const Mesh& b, double best) {
    auto bounds = [](const Mesh& m,
                      const std::array<int, 3>& t,
                      V& lo,
                      V& hi) {
        for (int d = 0; d < 3; d++) {
            lo[d] = std::min({m.v[t[0]][d], m.v[t[1]][d], m.v[t[2]][d]});
            hi[d] = std::max({m.v[t[0]][d], m.v[t[1]][d], m.v[t[2]][d]});
        }
    };

    for (const std::array<int, 3>& s : a.t) {
        V slo;
        V shi;
        bounds(
            a,
            s,
            slo,
            shi
        );

        if (box_gap(
                slo,
                shi,
                b.lo,
                b.hi
            ) >= best)
            continue;

        for (const std::array<int, 3>& t : b.t) {
            V tlo;
            V thi;
            bounds(
                b,
                t,
                tlo,
                thi
            );

            if (box_gap(
                    slo,
                    shi,
                    tlo,
                    thi
                ) >= best)
                continue;

            for (int i = 0; i < 3; i++) {
                best = std::min(
                    best, point_triangle(
                              a.v[s[i]],
                              b.v[t[0]],
                              b.v[t[1]],
                              b.v[t[2]]
                          )
                );
                best = std::min(
                    best, point_triangle(
                              b.v[t[i]],
                              a.v[s[0]],
                              a.v[s[1]],
                              a.v[s[2]]
                          )
                );

                for (int j = 0; j < 3; j++)
                    best = std::min(
                        best, segments(
                                  a.v[s[i]],
                                  a.v[s[(i + 1) % 3]] - a.v[s[i]],
                                  b.v[t[j]],
                                  b.v[t[(j + 1) % 3]] - b.v[t[j]]
                              )
                    );
            }
        }
    }

    return best;
}

static bool inside(const V& p, const Mesh& m) {
    const V dir = {0.5377, 0.3129, 0.7831};
    int hits = 0;

    for (const std::array<int, 3>& t : m.t) {
        const V e = m.v[t[1]] - m.v[t[0]];
        const V f = m.v[t[2]] - m.v[t[0]];
        const V h = cross(dir, f);
        const V s = p - m.v[t[0]];
        const double a = dot(e, h);

        if (std::fabs(a) < 1e-14)
            continue;

        const double u = dot(s, h) / a;
        const V q = cross(s, e);
        const double w = dot(dir, q) / a;

        if (u >= 0 && w >= 0 && u + w <= 1 && dot(f, q) / a > 0)
            hits++;
    }

    return hits & 1;
}

// How far points of a lie below the surface of b: along its edges, and just under each of its
// faces.
static double depth(const Mesh& a, const Mesh& b) {
    double worst = 0;
    auto look = [&](const V& p) {
        for (int d = 0; d < 3; d++)
            if (p[d] <= b.lo[d] + worst || p[d] >= b.hi[d] - worst)
                return;

        if (!inside(p, b))
            return;

        double near = 1e300;

        for (const std::array<int, 3>& t : b.t)
            near = std::min(
                near, point_triangle(
                          p,
                          b.v[t[0]],
                          b.v[t[1]],
                          b.v[t[2]]
                      )
            );

        worst = std::max(worst, near);
    };

    for (const std::array<int, 3>& t : a.t) {
        for (int i = 0; i < 3; i++)
            for (int k = 0; k < 16; k++)
                look(a.v[t[i]] + (k / 16.0) * (a.v[t[(i + 1) % 3]] - a.v[t[i]]));

        look((1.0 / 3) * (a.v[t[0]] + a.v[t[1]] + a.v[t[2]]));
    }

    return worst;
}

// ---- parts --------------------------------------------------------------------------------------
using Ring = std::vector<std::array<double, 2>>;

static Mesh prism(const Ring& r, double h) {
    Mesh m;
    const int n = (int)r.size();

    for (double z : {0.0, h})
        for (const std::array<double, 2>& p : r)
            m.v.push_back({p[0], p[1], z});

    for (int i = 1; i < n - 1; i++) {
        m.t.push_back({0, i + 1, i});
        m.t.push_back({n, n + i, n + i + 1});
    }

    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        m.t.push_back({i, j, n + j});
        m.t.push_back({i, n + j, n + i});
    }

    return m;
}

static Ring circle(double r, int n) {
    Ring c;

    for (int i = 0; i < n; i++)
        c.push_back({r * std::cos(2 * PI * i / n), r * std::sin(2 * PI * i / n)});

    return c;
}

static Mesh box(double a, double b, double c) {
    return prism({{0, 0}, {a, 0}, {a, b}, {0, b}}, c);
}

static Mesh pipe(const Ring& out, const Ring& in, double h) { // a plate with a hole
    Mesh m;
    const int n = (int)out.size();

    for (double z : {0.0, h})
        for (const Ring* r : {&out, &in})
            for (const std::array<double, 2>& p : *r)
                m.v.push_back({p[0], p[1], z});

    auto quad = [&](int a,
                    int b,
                    int c,
                    int d) {
        m.t.push_back({a, b, c});
        m.t.push_back({a, c, d});
    };

    for (int i = 0; i < n; i++) {
        const int j = (i + 1) % n;
        quad(
            i,
            n + i,
            n + j,
            j
        );
        quad(
            2 * n + i,
            2 * n + j,
            3 * n + j,
            3 * n + i
        );
        quad(
            i,
            j,
            2 * n + j,
            2 * n + i
        );
        quad(
            n + i,
            3 * n + i,
            3 * n + j,
            n + j
        );
    }

    return m;
}

static void tilt(Mesh& m, std::mt19937& g) {
    std::uniform_real_distribution<double> u(-1, 1);
    V x = {u(g), u(g), u(g)};
    V y = {u(g), u(g), u(g)};
    x = (1 / norm(x)) * x;
    V z = cross(x, y);
    z = (1 / norm(z)) * z;
    y = cross(z, x);

    for (V& p : m.v)
        p = {dot(x, p), dot(y, p), dot(z, p)};
}

struct Job {
    std::vector<Mesh> parts;
    std::vector<int> copies;
    V room;
    int resolution;
    int turns;
    double clearance;
};

struct Outcome {
    int placed = 0;
    int wanted = 0;
    double gap = 1e300;
    double depth = 0;
    double wall = 1e300;
    double height = 0;
    double ms = 0;
};

static Outcome run(const Job& job) {
    std::vector<int> nv;
    std::vector<int> nt;
    std::vector<int> tris;
    std::vector<double> xyz;
    Outcome o;

    for (size_t p = 0; p < job.parts.size(); p++) {
        nv.push_back((int)job.parts[p].v.size());
        nt.push_back((int)job.parts[p].t.size());

        for (const V& q : job.parts[p].v)
            xyz.insert(xyz.end(), q.begin(), q.end());

        for (const std::array<int, 3>& t : job.parts[p].t)
            tris.insert(tris.end(), t.begin(), t.end());

        o.wanted += job.copies[p];
    }

    const size_t n = (size_t)o.wanted;
    std::vector<double> x(n);
    std::vector<double> y(n);
    std::vector<double> z(n);
    std::vector<double> r(9 * n);
    std::vector<int> id(n);
    std::vector<int> part(n);
    NsParams q{job.resolution,
        job.turns,
        0,
        1,
        1,
        job.clearance};
    int used = 0;
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    o.placed = nest_spectral(
        (int)nv.size(),
        nv.data(),
        xyz.data(),
        nt.data(),
        tris.data(),
        job.copies.data(),
        job.room[0],
        job.room[1],
        job.room[2],
        &q,
        x.data(),
        y.data(),
        z.data(),
        r.data(),
        id.data(),
        part.data(),
        &used,
        nullptr
    );
    o.ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::vector<Mesh> at;

    for (size_t i = 0; i < n; i++) {
        if (id[i] < 0)
            continue;

        Mesh m = job.parts[part[i]];
        const double* R = &r[9 * i];

        for (V& p : m.v)
            p = {R[0] * p[0] + R[1] * p[1] + R[2] * p[2] + x[i],
                R[3] * p[0] + R[4] * p[1] + R[5] * p[2] + y[i],
                R[6] * p[0] + R[7] * p[1] + R[8] * p[2] + z[i]};

        m.bound();

        for (int d = 0; d < 3; d++)
            o.wall = std::min({o.wall, m.lo[d], job.room[d] - m.hi[d]});

        o.height = std::max(o.height, m.hi[2]);

        for (const Mesh& k : at) {
            const double near = box_gap(
                m.lo,
                m.hi,
                k.lo,
                k.hi
            );

            if (near < o.gap)
                o.gap = surface_gap(m, k, o.gap);

            if (near == 0)
                o.depth = std::max({o.depth, depth(m, k), depth(k, m)});
        }

        at.push_back(std::move(m));
    }

    return o;
}

int main(int argc, char** argv) {
    const bool quick = argc > 1 && !std::strcmp(argv[1], "--quick");
    int bad = 0;
    int jobs = 0;
    std::cout << std::right << std::setw(10) << "resolution" << " " << std::right << std::setw(10)
              << "clearance" << " " << std::right << std::setw(8) << "voxel" << " " << std::right
              << std::setw(9) << "gap" << " " << std::right << std::setw(9) << "overlap" << " "
              << std::right << std::setw(9) << "wall" << " " << std::right << std::setw(9)
              << "placed" << " " << std::right << std::setw(8) << "height" << " " << std::right
              << std::setw(9) << "ms" << "\n";

    for (int resolution : quick ? std::vector<int>{20}
                                : std::vector<int>{16,
                                      24,
                                      32,
                                      48})
        for (double clearance : {0.0,
                 1.0,
                 3.0,
                 7.0}) {
            Outcome all;
            const double voxel = 100.0 / resolution;

            for (unsigned seed = 1; seed <= (quick ? 2u : 5u); seed++) {
                std::mt19937 g(seed * 7919);
                auto u = [&](double a, double b) {
                    return std::uniform_real_distribution<double>(a, b)(g);
                };
                Job job{{}, {}, {100, u(70, 95), u(60, 90)},
                    resolution,
                    24,
                    clearance};
                const double a = u(16, 30);
                const double b = u(16, 30);
                job.parts = {prism(circle(u(8, 16), 24), u(8, 20)),
                    prism({{0, 0}, {a, 0}, {0, b}}, u(10, 24)),
                    box(u(10, 24), u(10, 24), u(10, 24)),
                    box(u(20, 36), u(16, 28), u(0.4, 1.5)),
                    pipe(circle(u(14, 20), 20), circle(u(6, 12), 20), u(4, 12)),
                    pipe(
                        {{0, 0}, {a, 0}, {a, b}, {0, b}},
                        {{5, 5}, {a - 5, 5}, {a - 5, b - 5}, {5, b - 5}}, u(3, 9)
                    ),
                    box(u(8, 24), u(8, 24), u(8, 24))};
                tilt(job.parts[2], g);
                tilt(job.parts[3], g);

                if (seed % 2)
                    tilt(job.parts[4], g);

                for (Mesh& m : job.parts) {
                    const V move = {u(-900, 900), u(-900, 900), u(-900, 900)};

                    for (V& p : m.v)
                        for (int d = 0; d < 3; d++)
                            p[d] = (float)(p[d] + move[d]); // as Rhino keeps them

                    job.copies.push_back(3);
                }

                const Outcome o = run(job);
                all.placed += o.placed;
                all.wanted += o.wanted;
                all.height += o.height;
                all.ms += o.ms;
                all.gap = std::min(all.gap, o.gap);
                all.wall = std::min(all.wall, o.wall);
                all.depth = std::max(all.depth, o.depth);
                jobs++;
            }

            const double noise = 1e-3; // single-precision vertices about 900 from the origin, twice
            const bool ok = all.placed && all.depth <= noise && all.gap >= clearance - noise &&
                            all.wall >= clearance - noise;
            bad += !ok;
            std::cout << std::right << std::setw(10) << resolution << " " << std::right
                      << std::setw(10) << std::fixed << std::setprecision(1) << clearance << " "
                      << std::right << std::setw(8) << std::fixed << std::setprecision(3) << voxel
                      << " " << std::right << std::setw(9) << std::fixed << std::setprecision(4)
                      << all.gap << " " << std::right << std::setw(9) << std::fixed
                      << std::setprecision(4) << all.depth << " " << std::right << std::setw(9)
                      << std::fixed << std::setprecision(4) << all.wall << " " << std::right
                      << std::setw(5) << all.placed << "/" << std::left << std::setw(3)
                      << all.wanted << " " << std::right << std::setw(8) << std::fixed
                      << std::setprecision(1) << all.height / (quick ? 2 : 5) << " " << std::right
                      << std::setw(9) << std::fixed << std::setprecision(1) << all.ms << "  "
                      << (ok ? "ok" : "FAIL") << "\n";
        }

    // Boxes of whole voxels fill the container to the last voxel, whatever rounding does to their
    // size and place.
    for (double side : {24.0, 10.0, 0.7}) {
        Job job{{box(side / 6, side / 4, side / 3)}, {72}, {side, side, side},
            24,
            1,
            0};

        for (V& p : job.parts[0].v)
            for (double& c : p)
                c = (float)(c + 13.7 * side);

        const Outcome o = run(job);
        const bool ok = o.placed == 72 && o.depth <= 1e-4 * side && o.wall >= -1e-4 * side;
        bad += !ok;
        std::cout << "whole voxels, side " << std::fixed << std::setprecision(1) << side << ": "
                  << o.placed << " of 72 placed, overlap " << std::fixed << std::setprecision(6)
                  << o.depth << "  " << (ok ? "ok" : "FAIL") << "\n";
    }

    // A container thinner than a voxel still takes a flat part, and no thicker one.
    for (double thick : {1.0, 1.2}) {
        const Outcome o =
            run(Job{{box(30, 20, thick)}, {6}, {100, 100, 1.1},
                24,
                1,
                0});
        const bool ok = o.placed == (thick < 1.1 ? 6 : 0);
        bad += !ok;
        std::cout << "flat container, part " << std::fixed << std::setprecision(1) << thick
                  << " in 1.1: " << o.placed << " of 6 placed  " << (ok ? "ok" : "FAIL") << "\n";
    }

    std::cout << jobs << " jobs, " << bad << " failed checks\n";

    if (bad)
        return 1;

    return 0;
}
