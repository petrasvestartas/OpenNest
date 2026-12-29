#include "tool_path.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>

#include "clipper2/clipper.h"

namespace on_core {
namespace {

using namespace Clipper2Lib;

constexpr double PI = 3.14159265358979323846;
constexpr double TURN = 0.02; // the axis leans by no more than this between two poses

struct Vec {
    double x = 0;
    double y = 0;
};

Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y};
}

Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y};
}

Vec operator*(Vec a, double s) {
    return {a.x * s, a.y * s};
}

double cross(Vec a, Vec b) {
    return a.x * b.y - a.y * b.x;
}

double dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y;
}

double length(Vec a) {
    return std::hypot(a.x, a.y);
}

Vec mix(Vec a, Vec b, double f) {
    return a * (1 - f) + b * f;
}

/// A vector in space.
struct Vec3 {
    double x = 0;
    double y = 0;
    double z = 0;
};

Vec3 operator+(Vec3 a, Vec3 b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3 operator*(Vec3 a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}

Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 unit(Vec3 a) {
    return a * (1 / std::sqrt(dot(a, a)));
}

/// Distance from the origin to a segment.
double to_origin(Vec a, Vec b) {
    const Vec d = b - a;
    const double l = dot(d, d);
    double f;

    if (l > 0)
        f = std::clamp(-dot(a, d) / l, 0.0, 1.0);
    else
        f = 0.0;

    return length(a + d * f);
}

/// The axis of the tool, by where it passes both faces.
struct Axis {
    Vec low;
    Vec high;

    Vec at(double f) const {
        return mix(low, high, f);
    }
};

struct Corner {
    Vec low;
    Vec high;
};

/// One side of the part, between two corner lines.
struct Wall {
    Corner a; // in the direction of the tool, the part on the left
    Corner b;
    int edge = 0; // as given
    bool twisted = false;
    double length = 0; // the longer and the shorter one of both sides
    double least = 0;
};

/// Seen along the axis every point of a wall lies on a fixed place, and a wall is a quadrilateral:
/// how far it is from the axis.
class View {
public:
    View(const Axis& axis, double thickness) : axis_(axis) {
        const Vec lean = axis.high - axis.low;
        const double l = length(lean);

        if (l <= 1e-12 * thickness)
            return;

        along_ = lean * (1 / l);
        short_ = thickness / std::hypot(thickness, l);
    }

    Vec place(const Corner& c, double f) const {
        const Vec p = mix(c.low, c.high, f) - axis_.at(f);
        return {dot(p, along_) * short_, cross(along_, p)};
    }

    /// least: nearest point. most: the largest distance of one height.
    double distance(const Wall& w, double* most = nullptr) const {
        const Vec q[4] = {place(w.a, 0),
            place(w.b, 0),
            place(w.b, 1),
            place(w.a, 1)};
        double least = std::min(to_origin(q[0], q[3]), to_origin(q[1], q[2]));
        int levels;

        if (w.twisted)
            levels = 16;
        else
            levels = 1;

        for (int k = 0; k <= levels; k++) {
            const double f = static_cast<double>(k) / levels;
            const double d = to_origin(mix(q[0], q[3], f), mix(q[1], q[2], f));
            least = std::min(least, d);

            if (most)
                *most = std::max(*most, d);
        }

        if (!w.twisted) {
            int left = 0;
            int right = 0;

            for (int i = 0; i < 4; i++) {
                const double s = cross(q[i], q[(i + 1) % 4]);
                left += s > 0;
                right += s < 0;
            }

            if ((left == 0) != (right == 0) && left + right == 4)
                return 0; // the axis goes through the wall
        }

        return least;
    }

private:
    Axis axis_;
    Vec along_{1, 0};
    double short_ = 1;
};

struct Span {
    double from;
    double to;
};

/// Finds the path of a tool that leans along slanted edges.
class Planner {
public:
    explicit Planner(const ToolPathInput& in)
        : area_(in.area),
          T_(in.thickness),
          r_(in.diameter / 2),
          through_(in.through),
          tol_(in.tolerance > 0 ? in.tolerance : in.diameter / 1000) {
        for (size_t k = 0; k < in.below.size(); k++)
            add_ring(in.below[k], in.above[k], k == 0);
    }

    /// The path of all rings, openings first, with the area it covers.
    ToolPath run() {
        for (size_t k = rings_.size(); k-- > 0;)
            follow(static_cast<int>(k));

        if (area_)
            out_.area = tool_sweep(
                out_.moves,
                T_,
                r_ + tol_,
                tol_
            );

        return std::move(out_);
    }

private:
    struct Point {
        Corner at;
        int number = 0;
    }; // number: as given

    struct Ring {
        std::vector<Wall> walls;
        bool forward;
    };

    /// Prepares a ring, the part on the left.
    void add_ring(const std::vector<Point2a>& low, const std::vector<Point2a>& high, bool outline) {
        const int n = static_cast<int>(low.size());
        const bool forward = (twice_area(low, high) > 0) == outline;
        const std::vector<Point> points = corner_lines(low, high, forward);
        const size_t m = points.size();
        std::vector<Wall> walls;

        for (size_t i = 0; i < m && m > 2; i++) {
            int edge;

            if (forward)
                edge = points[i].number;
            else
                edge = (points[i].number + n - 1) % n;

            walls.push_back(make_wall(points[i].at, points[(i + 1) % m].at, edge));
        }

        rings_.push_back({walls, forward});
    }

    static double twice_area(const std::vector<Point2a>& low, const std::vector<Point2a>& high) {
        double area = 0;

        for (size_t i = 0, j = low.size() - 1; i < low.size(); j = i++)
            for (const std::vector<std::array<double, 2>>* p : {&low, &high})
                area += (*p)[j][0] * (*p)[i][1] - (*p)[j][1] * (*p)[i][0];

        return area;
    }

    /// In the direction of the tool, without edges that have no length.
    std::vector<Point> corner_lines(
        const std::vector<Point2a>& low, const std::vector<Point2a>& high, bool forward
    ) const {
        const int n = static_cast<int>(low.size());
        std::vector<Point> out;

        for (int k = 0; k < n; k++) {
            int i;

            if (forward)
                i = k;
            else
                i = n - 1 - k;

            const Corner c{{low[i][0], low[i][1]}, {high[i][0], high[i][1]}};

            if (!out.empty() && same(out.back().at, c)) {
                out.back().number = i; // what follows starts here
                continue;
            }

            out.push_back({c, i});
        }

        while (out.size() > 1 && same(out.back().at, out.front().at))
            out.pop_back();

        return out;
    }

    /// The side between two corners.
    Wall make_wall(const Corner& a, const Corner& b, int edge) const {
        const Vec u = b.low - a.low;
        const Vec v = b.high - a.high;
        Wall w{a, b, edge};
        w.length = std::max(length(u), length(v));
        w.least = std::min(length(u), length(v));
        // out of plane: how far the second diagonal passes the first
        const Vec3 d1{b.high.x - a.low.x, b.high.y - a.low.y, T_};
        const Vec3 d2{a.high.x - b.low.x, a.high.y - b.low.y, T_};
        const Vec3 c = cross(d1, d2);
        const double s = std::sqrt(dot(c, c));
        w.twisted = dot(u, v) < 0 || (s > 0 && std::fabs(
                                                   dot(c, Vec3{u.x,
                                                              u.y,
                                                              0})
                                               ) / s >
                                                   tol_ / 8);

        return w;
    }

    bool same(const Corner& a, const Corner& b) const {
        return std::max(length(a.low - b.low), length(a.high - b.high)) < tol_ / 4;
    }

    /// The outside of a wall at the share q of its length, at a right angle to the line that the
    /// tool follows there.
    Vec3 outside(const Wall& w, double q) const {
        const Vec u = (w.b.low + w.b.high - w.a.low - w.a.high) * 0.5;
        const Vec l = mix(w.a.high - w.a.low, w.b.high - w.b.low, q);
        const Vec3 n = cross(Vec3{u.x, u.y, 0}, Vec3{l.x, l.y, T_});

        if (dot(n, n) > 0)
            return unit(n);

        return Vec3{0, 0, 1};
    }

    /// The axis along the line from low to high, moved by `far` along the normal n of that line.
    Axis beside(
        Vec low,
        Vec high,
        Vec3 n,
        double far
    ) const {
        const Vec lean = high - low; // where the moved line passes the faces
        const Vec d = Vec{n.x, n.y} * far - lean * (n.z * far / T_);

        return {low + d, high + d};
    }

    /// The axis of a tool of this radius that touches the wall at the share q of its length. left:
    /// what stays of a twisted wall.
    Axis on_edge(
        const Wall& w,
        double q,
        double radius,
        double* left = nullptr
    ) const {
        const Vec low = mix(w.a.low, w.b.low, q);
        const Vec high = mix(w.a.high, w.b.high, q);
        const Vec3 n = outside(w, q);
        double far = radius;
        Axis axis = beside(
            low,
            high,
            n,
            far
        );

        if (!w.twisted)
            return axis;

        double most = 0;
        double before = 0;
        double step = 0;

        for (int k = 0; k < 16; k++) { // away from the wall until the tool is nowhere in it
            most = 0;
            const double in = radius - View(axis, T_).distance(w, &most);

            if (in <= tol_ / 16)
                break;

            double gain;

            if (step > 0)
                gain = std::clamp((before - in) / step, 0.05, 1.0);
            else
                gain = 1.0;

            before = in;
            step = in / gain;
            far += step;
            axis = beside(
                low,
                high,
                n,
                far
            );
        }

        if (left)
            *left = most - radius;

        return axis;
    }

    /// Free space around the tool, with the tolerance taken off. Only the walls that can come near.
    double room(const Axis& axis, const std::vector<const Wall*>& near) const {
        const View view(axis, T_);
        double d = 1e300;

        for (const Wall* w : near)
            d = std::min(d, view.distance(*w));

        return d - (r_ - tol_);
    }

    /// True when the axis of the tool lies inside the part.
    bool in_wood(const Axis& axis) const {
        const Vec p = axis.at(0.5);
        bool in = false;

        for (const Ring& ring : rings_)
            for (const Wall& w : ring.walls) {
                const Vec a = (w.a.low + w.a.high) * 0.5;
                const Vec b = (w.b.low + w.b.high) * 0.5;

                if ((a.y > p.y) != (b.y > p.y) &&
                    p.x < a.x + (b.x - a.x) * (p.y - a.y) / (b.y - a.y))
                    in = !in;
            }

        return in;
    }

    /// The walls near the given places of the tool, without its own.
    std::vector<const Wall*> walls_near(const std::vector<Axis>& axes, const Wall* own) const {
        Vec lo{1e300, 1e300};
        Vec hi{-1e300, -1e300};
        double reach = 0;

        for (const Axis& x : axes) {
            for (const Vec p : {x.low, x.high})
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)},
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};

            reach = std::max(reach, 1.5 * r_ * std::hypot(1.0, length(x.high - x.low) / T_));
        }

        std::vector<const Wall*> out;

        for (const Ring& ring : rings_)
            for (const Wall& w : ring.walls) {
                if (&w == own)
                    continue;

                const auto x = std::minmax(
                    {w.a.low.x,
                        w.a.high.x,
                        w.b.low.x,
                        w.b.high.x}
                );
                const auto y = std::minmax(
                    {w.a.low.y,
                        w.a.high.y,
                        w.b.low.y,
                        w.b.high.y}
                );

                if (x.first <= hi.x + reach && x.second >= lo.x - reach &&
                    y.first <= hi.y + reach && y.second >= lo.y - reach)
                    out.push_back(&w);
            }

        return out;
    }

    /// Where the tool fits between 0 and 1. speed: no point of the axis moves faster. It goes ahead
    /// by the room it has; along a wall that it just touches by a step in which it cannot enter a
    /// corner by more than a quarter of the tolerance.
    std::vector<Span> free_spans(
        const std::function<Axis(double)>& at, const std::vector<const Wall*>& near, double speed
    ) const {
        std::vector<Span> out;

        if (speed <= 0)
            speed = 1e-12;

        const double glide = std::sqrt(2 * r_ * tol_);
        const double creep = std::max(tol_ / 2, speed / 4000);
        double before = 0;
        double room_before = 0;

        for (double q = 0;;) {
            const double c = room(at(q), near);

            if (q > 0 && (c >= 0) != (room_before >= 0)) {
                double yes;

                if (c >= 0)
                    yes = q;
                else
                    yes = before;

                double no;

                if (c >= 0)
                    no = before;
                else
                    no = q;

                while (std::fabs(yes - no) * speed > tol_ / 16) {
                    const double m = (yes + no) / 2;
                    (room(at(m), near) >= 0 ? yes : no) = m;
                }

                if (c >= 0)
                    out.push_back({yes, yes});
                else
                    out.back().to = yes;
            } else if (q == 0 && c >= 0) {
                out.push_back({0, 0});
            }

            if (c >= 0)
                out.back().to = std::max(out.back().to, q);

            if (q >= 1)
                break;

            before = q;
            room_before = c;
            q = std::min(1.0, q + std::max(std::fabs(c) - tol_, c >= 0 ? glide : creep) / speed);
        }

        out.erase(
            std::remove_if(
                out.begin(), out.end(),
                [&](const Span& s) {
                    return in_wood(at((s.from + s.to) / 2));
                }
            ),
            out.end()
        );

        return out;
    }

    ToolPose pose(const Axis& x) const {
        const Vec lean = x.high - x.low;
        const Vec3 a = unit({lean.x, lean.y, T_});
        const double z = -r_ * std::hypot(a.x, a.y) - through_;
        const Vec p = x.at(z / T_);

        return {{p.x, p.y, z}, {a.x, a.y, a.z}};
    }

    static double turn_between(const Axis& a, const Axis& b, double T) {
        const Vec p = a.high - a.low;
        const Vec q = b.high - b.low;

        return length(p - q) / T;
    }

    /// A move with its axes.
    struct Made {
        ToolMove move;
        std::vector<Axis> axes;
        int wall = 0;
    };

    Made start_move(int kind, int k, int wall) const {
        Made m;
        m.move.kind = kind;
        m.move.ring = k;
        m.move.edge = rings_[k].walls[wall].edge;
        m.wall = wall;

        return m;
    }

    /// Follows ring k with the tool.
    void follow(int k) {
        std::vector<Made> made;
        std::vector<std::vector<Span>> cut;

        for (size_t i = 0; i < rings_[k].walls.size(); i++) {
            cut.push_back(cut_edge(k, static_cast<int>(i), made));
            round_corner(k, static_cast<int>(i), made);
        }

        join(k, made, cut);
    }

    /// The moves along an edge. Returns the shares of it that are cut.
    std::vector<Span> cut_edge(int k, int i, std::vector<Made>& made) {
        const Wall& w = rings_[k].walls[i];
        const bool forward = rings_[k].forward;
        auto along = [&](double q) {
            return on_edge(w, q, r_);
        };
        std::vector<Axis> ends = {along(0), along(1)};
        const double turn = turn_between(ends[0], ends[1], T_);

        if (w.twisted)
            ends.push_back(along(0.5));

        const std::vector<const Wall*> near = walls_near(ends, w.twisted ? nullptr : &w);
        const std::vector<Span> spans = free_spans(along, near, w.length + 4 * r_ * turn);
        double twist = 0;
        double where = 0;

        for (const Span& s : spans) {
            Made m = start_move(TOOL_EDGE, k, i);

            if (forward)
                m.move.from = s.from;
            else
                m.move.from = 1 - s.from;

            if (forward)
                m.move.to = s.to;
            else
                m.move.to = 1 - s.to;

            const int steps = std::max(
                w.twisted ? 16 : 1, static_cast<int>(std::ceil(turn * (s.to - s.from) / TURN))
            );

            for (int j = 0; j <= steps; j++) {
                const double q = s.from + (s.to - s.from) * j / steps;
                double left = 0;
                m.axes.push_back(on_edge(
                    w,
                    q,
                    r_,
                    &left
                ));

                if (left <= twist)
                    continue;

                twist = left;
                where = q;
            }

            made.push_back(std::move(m));
        }

        if (twist > 2 * tol_)
            gap(TOOL_GAP_TWIST,
                k,
                w,
                where,
                twist);

        return spans;
    }

    /// The moves round the outer corner at the end of an edge, if it is one.
    void round_corner(int k, int i, std::vector<Made>& made) {
        const std::vector<Wall>& walls = rings_[k].walls;
        const Wall& w = walls[i];
        const Wall& next = walls[(i + 1) % walls.size()];
        const Vec line = w.b.high - w.b.low;
        const Vec3 a = unit({line.x, line.y, T_});
        const Vec3 n1 = outside(w, 1);
        const Vec3 n2 = outside(next, 0);
        const double angle = std::atan2(dot(cross(n1, n2), a), dot(n1, n2));

        if (angle < 1e-3)
            return;

        const Vec3 side = cross(a, n1);
        auto round = [&](double q) {
            return beside(
                w.b.low,
                w.b.high,
                n1 * std::cos(q * angle) + side * std::sin(q * angle),
                r_
            );
        };
        std::vector<Axis> some;

        for (int j = 0; j <= 4; j++)
            some.push_back(round(j / 4.0));

        double open = 1;

        for (const Span& s : free_spans(round, walls_near(some, nullptr), 1.1 * r_ * angle)) {
            open -= s.to - s.from;
            Made m = start_move(TOOL_CORNER, k, i);
            const double chord = 2 * std::acos(1 - tol_ / r_); // off the circle by the tolerance
            const int steps =
                std::max(1, static_cast<int>(std::ceil(angle * (s.to - s.from) / chord)));

            for (int j = 0; j <= steps; j++)
                m.axes.push_back(round(s.from + (s.to - s.from) * j / steps));

            made.push_back(std::move(m));
        }

        if (open * angle * r_ > 4 * tol_)
            gap(TOOL_GAP_CORNER,
                k,
                w,
                1,
                open * angle * 180 / PI);
    }

    /// From the end of every move to the next one. Where the tool gets there without entering the
    /// part, an inner corner stays round; elsewhere the way is broken, and what is missing of the
    /// edges is said.
    void join(int k, std::vector<Made>& made, const std::vector<std::vector<Span>>& cut) {
        const size_t n = rings_[k].walls.size();
        const size_t count = made.size();
        std::vector<char> head(n, 0);
        std::vector<char> tail(
            n, 0
        ); // the missing piece at the start or end of an edge lies in a round corner
        std::vector<Made> all;
        bool joined = false;

        for (size_t i = 0; i < count; i++) {
            const Made& a = made[i];
            const Made& b = made[(i + 1) % count];
            const bool last = i == count - 1;
            const Axis p = a.axes.back();
            const Axis q = b.axes.front();
            all.push_back(a);
            joined = between(p, q) <= 4 * tol_ || (count > 1 && link(
                                                                    k,
                                                                    a.wall,
                                                                    p,
                                                                    q,
                                                                    all
                                                                ));

            if (joined && (last || b.wall != a.wall || b.move.kind != a.move.kind))
                mark_round(
                    k,
                    a,
                    b,
                    head,
                    tail
                );

            if (!joined && !overlap(p, q))
                open_between(
                    k,
                    &a,
                    &b,
                    last
                );

            if (!last)
                made[i + 1].move.joined = joined;
        }

        if (!count)
            open_between(
                k,
                nullptr,
                nullptr,
                true
            );

        if (!all.empty())
            all.front().move.joined = count > 1 && joined;

        missing_edges(
            k,
            cut,
            head,
            tail
        );

        for (Made& m : all) {
            for (const Axis& x : m.axes)
                m.move.poses.push_back(pose(x));

            out_.moves.push_back(std::move(m.move));
        }
    }

    static double between(const Axis& p, const Axis& q) {
        return std::max(length(p.low - q.low), length(p.high - q.high));
    }

    /// A straight move from p to q, when the tool stays out of the part on it.
    bool link(
        int k,
        int wall,
        const Axis& p,
        const Axis& q,
        std::vector<Made>& all
    ) const {
        const double far = between(p, q);

        if (far >= 8 * r_ + 2 * std::max(length(p.high - p.low), length(q.high - q.low)))
            return false;

        auto on_way = [&](double f) {
            return Axis{mix(p.low, q.low, f), mix(p.high, q.high, f)};
        };
        const std::vector<const Wall*> near = walls_near({p, q}, nullptr);
        const int steps = 4 + static_cast<int>(std::ceil(4 * far / r_));

        for (int j = 0; j <= steps; j++)
            if (room(on_way(static_cast<double>(j) / steps), near) < -tol_)
                return false;

        Made m = start_move(TOOL_LINK, k, wall);
        m.move.joined = true;
        const int poses = std::max(1, static_cast<int>(std::ceil(turn_between(p, q, T_) / TURN)));

        for (int j = 0; j <= poses; j++)
            m.axes.push_back(on_way(static_cast<double>(j) / poses));

        all.push_back(std::move(m));

        return true;
    }

    /// Reports the stretches of edges that are not cut.
    void missing_edges(
        int k,
        const std::vector<std::vector<Span>>& cut,
        const std::vector<char>& head,
        const std::vector<char>& tail
    ) {
        for (size_t i = 0; i < cut.size(); i++) {
            const std::vector<Span>& s = cut[i];
            const Wall& w = rings_[k].walls[i];

            if (s.empty()) {
                if (!head[i])
                    gap(TOOL_GAP_EDGE,
                        k,
                        w,
                        0.5,
                        w.length);

                continue;
            }

            auto missing = [&](double from, double to) {
                if ((to - from) * w.length > 4 * tol_)
                    gap(TOOL_GAP_EDGE,
                        k,
                        w, (from + to) / 2, (to - from) * w.length);
            };

            if (!head[i])
                missing(0, s.front().from);

            for (size_t j = 1; j < s.size(); j++)
                missing(s[j - 1].to, s[j].from);

            if (!tail[i])
                missing(s.back().to, 1);
        }
    }

    /// Reports an inner corner that stays round.
    void mark_round(
        int k,
        const Made& a,
        const Made& b,
        std::vector<char>& head,
        std::vector<char>& tail
    ) {
        const std::vector<Wall>& walls = rings_[k].walls;
        const int n = static_cast<int>(walls.size());
        const View p(a.axes.back(), T_);
        const View q(b.axes.front(), T_);
        double size = 0;
        const Wall* worst = nullptr;
        int edges = 0;

        for (int i = a.wall; edges <= n; i = (i + 1) % n) {
            if (i == a.wall)
                tail[i] = 1;
            else
                head[i] = 1;

            edges++;

            if (i == b.wall && (edges > 1 || b.move.kind == TOOL_CORNER))
                break;

            if (a.move.kind == TOOL_CORNER && i == a.wall)
                continue; // it has been round this corner

            for (const double f : {0.0, 1.0}) {
                const double d =
                    std::min(length(p.place(walls[i].b, f)), length(q.place(walls[i].b, f))) - r_;

                if (d <= size)
                    continue;

                size = d;
                worst = &walls[i];
            }
        }

        if (size > 2 * tol_ && worst) {
            gap(TOOL_GAP_ROUND,
                k,
                *worst,
                1,
                size);
            out_.gaps.back().edges = edges;
        }
    }

    /// The sections of the tool at two places touch on every height: nothing is left between them.
    bool overlap(const Axis& a, const Axis& b) const {
        auto reach = [&](const Axis& x, Vec n) {
            const double s = dot(x.high - x.low, n) / T_;
            return r_ * std::sqrt(1 + s * s);
        };

        for (int k = 0; k <= 16; k++)
            for (int j = 0; j < 64; j++) {
                const Vec n{std::cos(PI * j / 32), std::sin(PI * j / 32)};

                if (dot(b.at(k / 16.0) - a.at(k / 16.0), n) > reach(a, n) + reach(b, n) - tol_)
                    return false;
            }

        return true;
    }

    /// The edges that are not cut between the end of one move and the start of the next one;
    /// without moves the whole ring.
    void open_between(
        int k,
        const Made* a,
        const Made* b,
        bool around
    ) {
        const Ring& ring = rings_[k];
        const int n = static_cast<int>(ring.walls.size());
        const size_t before = out_.holds.size();
        auto stretch = [&](int i, double from, double to) {
            if ((to - from) * ring.walls[i].length > 4 * tol_)
                hold(
                    k,
                    ring.walls[i],
                    from,
                    to,
                    0
                );
        };
        auto share = [&](const Made& m, double q) {
            if (m.move.kind == TOOL_CORNER)
                return 1.0;

            if (ring.forward)
                return q;

            return 1 - q;
        };

        if (!a) {
            for (int i = 0; i < n; i++)
                stretch(i, 0, 1);

            return;
        }

        const double from = share(*a, a->move.to);
        const double to = share(*b, b->move.from);

        if (a->wall == b->wall && !around) {
            stretch(a->wall, from, to);
        } else {
            stretch(a->wall, from, 1);

            for (int i = (a->wall + 1) % n; i != b->wall; i = (i + 1) % n)
                stretch(i, 0, 1);

            stretch(b->wall, 0, to);
        }

        if (out_.holds.size() == before)
            hold(
                k,
                ring.walls[a->wall],
                1,
                1,
                TOOL_HOLD_ROUND
            );

        const auto from_here = out_.holds.begin() + static_cast<std::ptrdiff_t>(before);
        const bool point = std::any_of(from_here, out_.holds.end(), [&](const ToolHold& h) {
            return runs_to_a_point(ring, h.edge);
        });

        if (point)
            std::for_each(from_here, out_.holds.end(), [](ToolHold& h) {
                h.reason = TOOL_HOLD_POINT;
            });
    }

    bool runs_to_a_point(const Ring& ring, int edge) const {
        return std::any_of(ring.walls.begin(), ring.walls.end(), [&](const Wall& w) {
            return w.edge == edge && w.least < 2 * r_ && 2 * w.least < w.length;
        });
    }

    /// reason 0: to be found.
    void hold(
        int k,
        const Wall& w,
        double from,
        double to,
        int reason
    ) {
        const bool forward = rings_[k].forward;
        const double q = (from + to) / 2;
        const Vec p = mix(w.a.low + w.a.high, w.b.low + w.b.high, q) * 0.5;
        ToolHold h;
        h.ring = k;
        h.edge = w.edge;

        if (forward)
            h.from = from;
        else
            h.from = 1 - to;

        if (forward)
            h.to = to;
        else
            h.to = 1 - from;

        h.reason = reason;
        h.at = {p.x, p.y};
        h.size = (to - from) * w.length;

        if (!reason)
            find_reason(h, w, q);

        out_.holds.push_back(h);
    }

    /// Finds the wall that keeps the tool from an edge.
    void find_reason(ToolHold& h, const Wall& w, double q) const {
        const std::vector<const Wall*> near = walls_near({on_edge(w, q, r_)}, &w);
        const Wall* by = entered(
            w,
            q,
            r_,
            near
        );
        double yes = 0;
        double no = r_;

        while (no - yes > tol_ / 8) {
            const double m = (yes + no) / 2;
            const Wall* v = entered(
                w,
                q,
                m,
                near
            );
            (v ? no : yes) = m;

            if (v)
                by = v; // in the end the one that touches first
        }

        h.fits = 2 * yes;
        h.reason = TOOL_HOLD_NARROW;

        if (!by)
            return;

        h.by_ring = ring_of(by);
        h.by_edge = by->edge;

        if (h.by_ring == h.ring && round_outside(h.ring, &w, by))
            h.reason = TOOL_HOLD_LEAN;
    }

    /// The wall that a tool of this radius enters most when it cuts w at q, or null.
    const Wall* entered(
        const Wall& w,
        double q,
        double radius,
        const std::vector<const Wall*>& near
    ) const {
        const View view(on_edge(w, q, radius), T_);
        const Wall* worst = nullptr;
        double least = radius;

        for (const Wall* v : near) {
            const double d = view.distance(*v);

            if (d >= least - tol_ / 16)
                continue;

            least = d;
            worst = v;
        }

        return worst;
    }

    int ring_of(const Wall* wall) const {
        for (size_t j = 0; j < rings_.size(); j++)
            for (const Wall& w : rings_[j].walls)
                if (&w == wall)
                    return static_cast<int>(j);

        return -1;
    }

    /// Only outer corners on the short way between two edges of a ring.
    bool round_outside(int k, const Wall* a, const Wall* b) const {
        const std::vector<Wall>& walls = rings_[k].walls;
        const int n = static_cast<int>(walls.size());
        int i = static_cast<int>(a - walls.data());
        int j = static_cast<int>(b - walls.data());

        if ((j - i + n) % n > n / 2)
            std::swap(i, j);

        for (; i != j; i = (i + 1) % n) {
            const Vec line = walls[i].b.high - walls[i].b.low;

            if (dot(cross(outside(walls[i], 1), outside(walls[(i + 1) % n], 0)),
                    Vec3{line.x, line.y, T_}) < -1e-3 * T_)
                return false;
        }

        return true;
    }

    void gap(
        int kind,
        int ring,
        const Wall& w,
        double q,
        double size
    ) {
        const Vec p = mix(w.a.low + w.a.high, w.b.low + w.b.high, q) * 0.5;
        ToolGap g;
        g.kind = kind;
        g.ring = ring;
        g.edge = w.edge;
        g.at = {p.x, p.y};
        g.size = size;
        out_.gaps.push_back(g);
    }

    bool area_;
    double T_;
    double r_;
    double through_;
    double tol_;
    std::vector<Ring> rings_;
    ToolPath out_;
};

/// Convex hull of the points.
std::vector<Vec> hull(std::vector<Vec>& p) {
    std::sort(p.begin(), p.end(), [](Vec a, Vec b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    std::vector<Vec> h(2 * p.size());
    size_t k = 0;

    for (size_t i = 0; i < p.size(); i++) {
        while (k >= 2 && cross(h[k - 1] - h[k - 2], p[i] - h[k - 1]) <= 0)
            k--;

        h[k++] = p[i];
    }

    for (size_t i = p.size() - 1, lower = k + 1; i-- > 0;) {
        while (k >= lower && cross(h[k - 1] - h[k - 2], p[i] - h[k - 1]) <= 0)
            k--;

        h[k++] = p[i];
    }

    h.resize(k > 1 ? k - 1 : k);

    return h;
}

/// Computes the area the moving tool covers, seen from above.
class Sweeper {
public:
    Sweeper(double thickness, double radius, double tolerance)
        : thickness_(thickness),
          tol_(tolerance),
          sides_(
              4 * static_cast<int>(std::ceil(PI / std::acos(radius / (radius + tolerance)) / 4))
          ),
          around_(radius / std::cos(PI / sides_)),
          scale_(std::exp2(std::ceil(std::log2(1024 / tolerance)))) {
    }

    /// Between two poses the tool covers the hull of its sections with both faces at the start and
    /// at the end.
    Paths64 cover(const ToolMove& move) const {
        Paths64 pieces;
        const size_t last = move.poses.size() - 1;

        for (size_t i = 0; i < std::max<size_t>(last, 1); i++) {
            std::vector<Vec> points;
            add_sections(move.poses[i], points);
            add_sections(move.poses[std::min(i + 1, last)], points);
            Path64 path;

            for (const Vec& p : hull(points))
                path.push_back(Point64(std::llround(p.x * scale_), std::llround(p.y * scale_)));

            pieces.push_back(std::move(path));
        }

        if (pieces.size() > 1)
            return Union(pieces, FillRule::NonZero);

        return pieces;
    }

    /// Neighbours first: small unions stay small.
    static Paths64 unite(std::vector<Paths64> groups) {
        while (groups.size() > 1) {
            std::vector<Paths64> next;

            for (size_t i = 0; i < groups.size(); i += 2) {
                if (i + 1 < groups.size())
                    groups[i].insert(groups[i].end(), groups[i + 1].begin(), groups[i + 1].end());

                next.push_back(Union(groups[i], FillRule::NonZero));
            }

            groups = std::move(next);
        }

        if (groups.empty())
            return Paths64{};

        return groups[0];
    }

    /// The area in model units, with fewer points.
    std::vector<std::vector<Point2a>> rings(const Paths64& paths) const {
        std::vector<std::vector<Point2a>> out;

        for (const Path64& path : SimplifyPaths(paths, tol_ * scale_ / 8)) {
            if (path.size() < 3 || std::fabs(Area(path)) < tol_ * tol_ * scale_ * scale_)
                continue;

            std::vector<Point2a> ring;

            for (const Point64& p : path)
                ring.push_back(
                    {static_cast<double>(p.x) / scale_, static_cast<double>(p.y) / scale_}
                );

            out.push_back(std::move(ring));
        }

        return out;
    }

private:
    /// The ellipses in which the tool passes both faces, as polygons around them.
    void add_sections(const ToolPose& pose, std::vector<Vec>& points) const {
        auto at = [&](double z) {
            return Vec{pose.end[0], pose.end[1]} +
                   Vec{pose.axis[0], pose.axis[1]} * ((z - pose.end[2]) / pose.axis[2]);
        };
        const Vec low = at(0);
        const Vec high = at(thickness_);
        const Vec lean = high - low;
        const double l = length(lean);
        const double stretch = std::hypot(1.0, l / thickness_);
        Vec e;

        if (l > 0)
            e = lean * (1 / l);
        else
            e = Vec{1, 0};

        for (int j = 0; j < sides_; j++) {
            const double t = 2 * PI * (j + 0.5) / sides_;
            const Vec s =
                e * (around_ * stretch * std::cos(t)) + Vec{-e.y, e.x} * (around_ * std::sin(t));
            points.push_back(low + s);
            points.push_back(high + s);
        }
    }

    double thickness_;
    double tol_;
    int sides_;
    double around_;
    double scale_;
};

/// What is wrong with the input, empty when nothing.
std::string problem(const ToolPathInput& in) {
    if (!(in.thickness > 0) || !(in.diameter > 0) || !std::isfinite(in.thickness + in.diameter))
        return "Thickness and diameter must be above 0.";

    if (!(in.through >= 0) || !(in.tolerance >= 0) || in.tolerance > in.diameter / 10)
        return "Through and tolerance must be 0 or more, the tolerance at most a tenth of the diameter.";

    if (in.below.empty() || in.below.size() != in.above.size())
        return "Both faces need the same rings.";

    for (size_t k = 0; k < in.below.size(); k++) {
        if (in.below[k].size() != in.above[k].size() || in.below[k].size() < 3)
            return "Ring " + std::to_string(k) +
                   ": both faces need the same points, three or more.";

        for (const std::vector<std::array<double, 2>>* ring : {&in.below[k], &in.above[k]})
            for (const Point2a& p : *ring)
                if (!std::isfinite(p[0]) || !std::isfinite(p[1]))
                    return "Ring " + std::to_string(k) + ": a coordinate is not a number.";
    }

    return "";
}

} // namespace

ToolPath tool_path(const ToolPathInput& input) {
    ToolPath out;
    out.error = problem(input);

    if (out.error.empty())
        return Planner(input).run();

    return out;
}

std::vector<std::vector<Point2a>> tool_sweep(
    const std::vector<ToolMove>& moves,
    double thickness,
    double radius,
    double tolerance
) {
    const Sweeper sweeper(thickness, radius, tolerance);
    std::vector<Paths64> groups;

    for (const ToolMove& move : moves)
        groups.push_back(sweeper.cover(move));

    return sweeper.rings(Sweeper::unite(std::move(groups)));
}

} // namespace on_core
