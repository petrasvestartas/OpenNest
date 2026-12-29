#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

// Plane geometry and a point search for cut_lines and cut_order.
namespace on_core {

struct Pt {
    double x = 0;
    double y = 0;
};

inline Pt operator-(Pt a, Pt b) {
    return {a.x - b.x, a.y - b.y};
}

inline double dot(Pt a, Pt b) {
    return a.x * b.x + a.y * b.y;
}

inline double cross(Pt a, Pt b) {
    return a.x * b.y - a.y * b.x;
}

inline double dist(Pt a, Pt b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = x0;
    double x1 = -x0;
    double y1 = -x0;

    void add(Pt p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }

    bool holds(const Box& b) const {
        return b.x0 >= x0 && b.y0 >= y0 && b.x1 <= x1 && b.y1 <= y1;
    }

    bool holds(Pt p) const {
        return p.x >= x0 && p.y >= y0 && p.x <= x1 && p.y <= y1;
    }

    double diagonal() const {
        if (x1 >= x0)
            return std::hypot(x1 - x0, y1 - y0);

        return 0;
    }

    double area() const {
        return (x1 - x0) * (y1 - y0);
    }
};

/// k-d tree. Unlike a grid it stays fast when tiny and huge parts are mixed.
class PointTree {
public:
    explicit PointTree(std::vector<Pt> points)
        : pts(std::move(points)), order(pts.size()), leaf(pts.size()), on(pts.size(), 0) {
        std::iota(order.begin(), order.end(), 0);

        if (!pts.empty())
            build(0, static_cast<int>(pts.size()), -1);
    }

    /// Calls found(i) for all points in the box around a-b widened by r on both sides of the
    /// segment, and maybe more.
    template <class F>
    void near_segment(
        Pt a,
        Pt b,
        double r,
        F&& found
    ) const {
        if (nodes.empty())
            return;

        std::vector<int> open{0};

        while (!open.empty()) {
            const Node& n = nodes[open.back()];
            open.pop_back();

            if (!meets(
                    n.box,
                    a,
                    b,
                    r
                ))
                continue;

            if (n.left < 0) {
                for (int i = n.lo; i < n.hi; i++)
                    found(order[i]);
            } else {
                open.push_back(n.right);
                open.push_back(n.left);
            }
        }
    }

    void switch_on(int i, bool state) {
        if (static_cast<bool>(on[i]) == state)
            return;

        on[i] = state;

        for (int n = leaf[i]; n >= 0; n = nodes[n].up)
            nodes[n].count += state ? 1 : -1;
    }

    /// Nearest point that is switched on, the lowest index among equals; -1 when all are off.
    int nearest(Pt p) const {
        int best = -1;
        double best_d = std::numeric_limits<double>::infinity();
        std::vector<std::pair<double, int>> open;

        if (!nodes.empty())
            open.push_back({0.0, 0});

        while (!open.empty()) {
            const auto [d, k] = open.back();
            open.pop_back();
            const Node& n = nodes[k];

            if (!n.count || d > best_d)
                continue;

            if (n.left < 0) {
                for (int i = n.lo; i < n.hi; i++) {
                    const int q = order[i];
                    double e;

                    if (on[q])
                        e = dist(p, pts[q]);
                    else
                        e = best_d;

                    if (on[q] && (e < best_d || (e == best_d && q < best))) {
                        best = q;
                        best_d = e;
                    }
                }

                continue;
            }

            std::pair<double, int> l{away(nodes[n.left].box, p), n.left};
            std::pair<double, int> r{away(nodes[n.right].box, p), n.right};

            if (l.first < r.first)
                std::swap(l, r);

            open.push_back(l);
            open.push_back(r);
        }

        return best;
    }

private:
    /// A box of the tree, with the points in it or two smaller boxes.
    struct Node {
        Box box;
        int lo;
        int hi;
        int up;
        int left = -1;
        int right = -1;
        int count = 0;
    };

    std::vector<Pt> pts;
    std::vector<int> order;
    std::vector<int> leaf;
    std::vector<char> on;
    std::vector<Node> nodes;

    /// Builds the tree over the points lo to hi.
    int build(int lo, int hi, int up) {
        const int k = static_cast<int>(nodes.size());
        nodes.push_back(
            {Box(),
                lo,
                hi,
                up}
        );
        Box box;

        for (int i = lo; i < hi; i++)
            box.add(pts[order[i]]);

        nodes[k].box = box;

        if (hi - lo <= 8) {
            for (int i = lo; i < hi; i++)
                leaf[order[i]] = k;

            return k;
        }

        const bool wide = box.x1 - box.x0 > box.y1 - box.y0;
        const int mid = (lo + hi) / 2;
        std::nth_element(
            order.begin() + lo,
            order.begin() + mid,
            order.begin() + hi, [&](int a, int b) {
                double u;

                if (wide)
                    u = pts[a].x;
                else
                    u = pts[a].y;

                double v;

                if (wide)
                    v = pts[b].x;
                else
                    v = pts[b].y;

                if (u != v)
                    return u < v;

                return a < b;
            }
        );
        const int left = build(lo, mid, k);
        const int right = build(mid, hi, k);
        nodes[k].left = left;
        nodes[k].right = right;

        return k;
    }

    static double away(const Box& b, Pt p) {
        return std::hypot(
            std::max({b.x0 - p.x, 0.0, p.x - b.x1}), std::max({b.y0 - p.y, 0.0, p.y - b.y1})
        );
    }

    /// True when a segment comes closer to the box than r.
    static bool meets(
        const Box& b,
        Pt p,
        Pt q,
        double r
    ) {
        if (std::max(p.x, q.x) < b.x0 - r || std::min(p.x, q.x) > b.x1 + r ||
            std::max(p.y, q.y) < b.y0 - r || std::min(p.y, q.y) > b.y1 + r)
            return false;

        // side of the line
        const Pt d = q - p;
        const Pt c{(b.x0 + b.x1) / 2 - p.x, (b.y0 + b.y1) / 2 - p.y};

        return std::fabs(cross(d, c)) <=
               std::fabs(d.y) * ((b.x1 - b.x0) / 2 + r) + std::fabs(d.x) * ((b.y1 - b.y0) / 2 + r);
    }
};

} // namespace on_core
