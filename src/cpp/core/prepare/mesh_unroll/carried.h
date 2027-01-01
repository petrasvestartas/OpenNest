// Lines and points drawn on a mesh, laid flat with it.
//
// Every point goes to the nearest place on the mesh. Between two points that lie on different
// triangles the line is halved until each piece of it lies on one: so it crosses the edges where
// the mesh is nearest to it, and it parts where an edge is cut.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <vector>

#include "face_graph.h"

namespace on_core::mesh_unrolling {

using Triangle3 = std::array<Point3a, 3>;

inline Point3a between(const Point3a& a, const Point3a& b, double t) {
    return {a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]), a[2] + t * (b[2] - a[2])};
}

/// The place nearest to p on a line from a to b, 0 to 1.
inline double nearest_on_side(const Point3a& p, const Point3a& a, const Point3a& b) {
    const Point3a along = minus(b, a);
    const double size = inner(along, along);

    return size > 0 ? std::clamp(inner(minus(p, a), along) / size, 0.0, 1.0) : 0.0;
}

/// The shares of the corners at the place of a triangle that is nearest to p.
inline Point3a nearest_shares(const Point3a& p, const Triangle3& t) {
    const Point3a normal = outer(minus(t[1], t[0]), minus(t[2], t[0]));
    const double size = inner(normal, normal);

    if (size > 0) {
        Point3a shares;

        for (int k = 0; k < 3; k++)
            shares[k] =
                inner(
                    outer(minus(t[(k + 2) % 3], t[(k + 1) % 3]), minus(p, t[(k + 1) % 3])), normal
                ) /
                size;

        if (shares[0] >= 0 && shares[1] >= 0 && shares[2] >= 0)
            return shares;
    }

    Point3a best{1, 0, 0};
    double near = std::numeric_limits<double>::max();

    for (int k = 0; k < 3; k++) {
        const int next = (k + 1) % 3;
        const double at = nearest_on_side(p, t[k], t[next]);
        const double apart = length(minus(between(t[k], t[next], at), p));

        if (apart < near) {
            near = apart;
            best = {0, 0, 0};
            best[k] = 1 - at;
            best[next] = at;
        }
    }

    return best;
}

inline Point3a mixed(const Triangle3& t, const Point3a& shares) {
    Point3a sum{0, 0, 0};

    for (int k = 0; k < 3; k++)
        for (int i = 0; i < 3; i++)
            sum[i] += shares[k] * t[k][i];

    return sum;
}

/// Finds the triangle nearest to a point: a tree of boxes, halved at the middle triangle.
class NearestTriangle {
    struct Node {
        Point3a low;
        Point3a high;
        int first; // place in order_
        int count;
    };

    const std::vector<Triangle3>& triangles_;
    std::vector<int> order_;
    std::vector<Node> nodes_; // the children of node n are 2 n + 1 and 2 n + 2

public:
    explicit NearestTriangle(const std::vector<Triangle3>& triangles) : triangles_(triangles) {
        order_.resize(triangles.size());
        std::iota(order_.begin(), order_.end(), 0);

        if (!triangles.empty())
            build(0, 0, static_cast<int>(triangles.size()));
    }

    /// The number of the nearest triangle, -1 without triangles.
    int find(const Point3a& p) const {
        int best = -1;
        double near = std::numeric_limits<double>::max();

        if (!nodes_.empty())
            search(
                0,
                p,
                best,
                near
            );

        return best;
    }

private:
    static constexpr int LEAF = 4;

    void build(size_t n, int first, int count) {
        if (nodes_.size() <= n)
            nodes_.resize(
                n + 1, Node{{}, {},
                           0,
                           0}
            );

        Node node{triangles_[order_[first]][0],
            triangles_[order_[first]][0],
            first,
            count};

        for (int k = first; k < first + count; k++)
            for (const Point3a& p : triangles_[order_[k]])
                for (int i = 0; i < 3; i++) {
                    node.low[i] = std::min(node.low[i], p[i]);
                    node.high[i] = std::max(node.high[i], p[i]);
                }

        nodes_[n] = node;

        if (count <= LEAF)
            return;

        const Point3a size = minus(node.high, node.low);
        const int axis =
            static_cast<int>(std::max_element(size.begin(), size.end()) - size.begin());
        const auto middle = order_.begin() + first + count / 2;
        std::nth_element(
            order_.begin() + first,
            middle,
            order_.begin() + first + count, [&](int a, int b) {
                const auto sum = [&](int t) {
                    return triangles_[t][0][axis] + triangles_[t][1][axis] + triangles_[t][2][axis];
                };
                return sum(a) < sum(b);
            }
        );
        build(2 * n + 1, first, count / 2);
        build(2 * n + 2, first + count / 2, count - count / 2);
    }

    double apart(size_t n, const Point3a& p) const {
        Point3a d;

        for (int i = 0; i < 3; i++)
            d[i] = std::max({nodes_[n].low[i] - p[i], 0.0, p[i] - nodes_[n].high[i]});

        return length(d);
    }

    void search(
        size_t n,
        const Point3a& p,
        int& best,
        double& near
    ) const {
        if (apart(n, p) >= near)
            return;

        const Node& node = nodes_[n];

        if (node.count <= LEAF) {
            for (int k = node.first; k < node.first + node.count; k++) {
                const Triangle3& t = triangles_[order_[k]];
                const double d = length(minus(mixed(t, nearest_shares(p, t)), p));

                if (d < near) {
                    near = d;
                    best = order_[k];
                }
            }

            return;
        }

        const size_t left = 2 * n + 1;
        const bool left_first = apart(left, p) <= apart(left + 1, p);

        for (size_t child : {left_first ? left : left + 1, left_first ? left + 1 : left})
            search(
                child,
                p,
                best,
                near
            );
    }
};

/// A flat line with the piece it lies in.
struct FlatLine {
    int piece;
    std::vector<Point2a> points;
};

/// Lays lines flat that are drawn on a mesh.
class Carrier {
    const double tolerance_;
    std::vector<Triangle3> space_;
    std::vector<std::array<Point2a, 3>> flat_;
    std::vector<int> piece_;
    NearestTriangle nearest_;

    /// A point as it was given, and its nearest place on the mesh.
    struct Place {
        Point3a given;
        Point3a point;
        int triangle;
    };

public:
    /// The same triangles in space and flat, and the piece each lies in.
    Carrier(
        std::vector<Triangle3> space,
        std::vector<std::array<Point2a, 3>> flat,
        std::vector<int> piece,
        double tolerance
    )
        : tolerance_(tolerance),
          space_(std::move(space)),
          flat_(std::move(flat)),
          piece_(std::move(piece)),
          nearest_(space_) {
    }

    Carrier(const Carrier&) = delete;

    /// The flat lines of one line, in its order; one point for a single point.
    std::vector<FlatLine> carry(const std::vector<Point3a>& line) const {
        std::vector<FlatLine> out;

        if (space_.empty() || line.empty())
            return out;

        Place before = place_of(line[0]);

        if (line.size() == 1)
            add(before.triangle,
                before.point,
                before.point,
                out);

        for (size_t k = 1; k < line.size(); k++) {
            const Place next = place_of(line[k]);
            follow(
                before,
                next,
                0,
                out
            );
            before = next;
        }

        if (line.size() == 1)
            out[0].points.resize(1);

        return out;
    }

private:
    Place place_of(const Point3a& p) const {
        const int t = nearest_.find(p);

        return {p, mixed(space_[t], nearest_shares(p, space_[t])), t};
    }

    bool lies_on(const Point3a& p, int triangle) const {
        const Triangle3& t = space_[triangle];

        return length(minus(mixed(t, nearest_shares(p, t)), p)) <= tolerance_;
    }

    bool on_mesh(const Place& place) const {
        return length(minus(place.given, place.point)) <= tolerance_;
    }

    /// True when the nearest places of the line between a and b lie on a straight line too. Always so
    /// when both are on the mesh; a line that runs past the mesh has a corner at its border.
    bool goes_straight(const Place& a, const Place& b) const {
        if (on_mesh(a) && on_mesh(b))
            return true;

        for (double t : {0.3, 0.55, 0.8}) {
            const Place there = place_of(between(a.given, b.given, t));

            if (length(minus(there.point, between(a.point, b.point, t))) > tolerance_)
                return false;
        }

        return true;
    }

    /// Adds the way from a to b, halved until both ends lie on one triangle.
    void follow(
        const Place& a,
        const Place& b,
        int depth,
        std::vector<FlatLine>& out
    ) const {
        const int MOST_HALVES = 40; // over the size of a mesh that is far below any tolerance

        for (int t : {a.triangle, b.triangle})
            if (lies_on(a.point, t) && lies_on(b.point, t) && goes_straight(a, b)) {
                add(t,
                    a.point,
                    b.point,
                    out);
                return;
            }

        if (depth == MOST_HALVES || length(minus(a.given, b.given)) <= tolerance_)
            return; // the line jumps here: nothing of the mesh lies between

        Place middle = place_of(between(a.given, b.given, 0.5));

        // between two places on the mesh the line cuts through the body: it goes on from the surface
        if (on_mesh(a) && on_mesh(b))
            middle.given = middle.point;

        follow(
            a,
            middle,
            depth + 1,
            out
        );
        follow(
            middle,
            b,
            depth + 1,
            out
        );
    }

    Point2a flat_at(int triangle, const Point3a& p) const {
        const Point3a shares = nearest_shares(p, space_[triangle]);
        Point2a at{0, 0};

        for (int k = 0; k < 3; k++)
            for (int i = 0; i < 2; i++)
                at[i] += shares[k] * flat_[triangle][k][i];

        return at;
    }

    /// Adds a straight bit on one triangle: to the last line where it goes on, else as a new one.
    void add(
        int triangle,
        const Point3a& a,
        const Point3a& b,
        std::vector<FlatLine>& out
    ) const {
        const double SAME = 4; // times the tolerance: the two sides of an edge, each that far off
        const Point2a from = flat_at(triangle, a);
        const Point2a to = flat_at(triangle, b);
        const int piece = piece_[triangle];

        if (out.empty() || out.back().piece != piece ||
            std::hypot(
                out.back().points.back()[0] - from[0], out.back().points.back()[1] - from[1]
            ) > SAME * tolerance_)
            out.push_back({piece, {from}});

        out.back().points.push_back(to);
    }
};

} // namespace on_core::mesh_unrolling
