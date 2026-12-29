#include "tool_room.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>

#include "clipper2/clipper.h"

namespace on_core {
namespace {

using namespace Clipper2Lib;
using Ring = std::vector<Point2a>;

constexpr int PASSES = 8;
constexpr double SPARE =
    10; // so many tolerances the outline is larger where it grows: far fewer points

Point2a mix(const Point2a& a, const Point2a& b, double f) {
    return {a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f};
}

double apart(const Point2a& a, const Point2a& b) {
    return std::hypot(a[0] - b[0], a[1] - b[1]);
}

/// Finds the room a part needs around it for the tool.
class Roomer {
public:
    Roomer(const ToolPathInput& in, const ToolPath& path)
        : in_(in),
          path_(path),
          d_(in.diameter),
          tol_(in.tolerance > 0 ? in.tolerance : in.diameter / 1000),
          scale_(std::exp2(std::ceil(std::log2(1024 / tol_)))) {
    }

    /// The outline with room for the tool, then the openings others may lie in.
    ToolRoom run() {
        const bool upright = is_upright(0);

        if (upright)
            plate_ = Paths64{positive(in_.below[0])};
        else
            plate_ = from_above();

        std::vector<Paths64> rings = {plate_}; // the outline, then the openings that may stay
        std::vector<int> number = {0};

        for (size_t k = 1; k < in_.below.size(); k++) {
            if (!is_upright(k))
                continue;

            rings.push_back({positive(in_.below[k])});
            number.push_back(static_cast<int>(k));
        }

        ToolRoom out;
        std::vector<char> larger(rings.size(), 0);
        out.most = grow(rings, larger);

        for (size_t k = 0; k < rings.size(); k++) {
            if (!larger[k] && (k || upright))
                add(out, number[k], in_.below[number[k]]);
            else if (!k)
                add_rings(out, larger[0] ? outer(clean({plain(rings[0][0])})) : rings[0]);
        }

        return out;
    }

private:
    bool is_upright(size_t k) const {
        for (size_t i = 0; i < in_.below[k].size(); i++)
            if (apart(in_.below[k][i], in_.above[k][i]) > tol_ / 4)
                return false;

        return true;
    }

    static void add(ToolRoom& out, int number, Ring ring) {
        out.rings.push_back(std::move(ring));
        out.ring.push_back(number);
    }

    /// Adds the rings, without the smallest ones.
    void add_rings(ToolRoom& out, const Paths64& outline) const {
        for (const Path64& p : outline) {
            if (std::fabs(Area(p)) < tol_ * tol_ * scale_ * scale_)
                continue;

            Ring r;

            for (const Point64& q : p)
                r.push_back(back(q));

            add(out, 0, std::move(r));
        }
    }

    /// Until no place of the tool is more than a diameter and a tolerance away. Returns the most
    /// that was missing.
    double grow(std::vector<Paths64>& rings, std::vector<char>& larger) const {
        Paths64 swept; // in slices, not simplified by more than an eighth of the tolerance

        for (const Ring& r : tool_sweep(
                 path_.moves,
                 in_.thickness,
                 d_ / 2,
                 tol_ / 4
             ))
            swept.push_back(to_path(r));

        double most = 0;
        double beyond = 0;

        for (int pass = 0; pass < PASSES;
            pass++) { // after the first one rarely more than a pocket is left
            beyond = 0;
            const std::vector<Paths64> pulls = pull(rings, swept, beyond);
            most = std::max(most, beyond);

            if (std::all_of(pulls.begin(), pulls.end(), [](const Paths64& p) {
                    return p.empty();
                }))
                return most;

            for (size_t k = 0; k < rings.size(); k++) {
                if (pulls[k].empty())
                    continue;

                larger[k] = 1;

                // an opening is filled then
                if (k)
                    rings[k] = Paths64{};
                else
                    rings[k] = outer(clean(unite(rings[k], pulls[k])));
            }
        }

        // never seen: all of it larger by what is still missing
        rings.resize(1);
        rings[0] = outer(InflatePaths(
            rings[0], (beyond + tol_) * scale_,
            JoinType::Miter,
            EndType::Polygon
        ));

        return most;
    }

    Point64 to_grid(const Point2a& p) const {
        return Point64(std::llround(p[0] * scale_), std::llround(p[1] * scale_));
    }

    Path64 to_path(const Ring& r) const {
        Path64 out;

        for (const Point2a& p : r)
            out.push_back(to_grid(p));

        return out;
    }

    /// A ring of the plate; its points are found again as given.
    Path64 positive(const Ring& r) {
        Path64 out = to_path(r);

        for (size_t i = 0; i < r.size(); i++)
            given_.emplace(std::make_pair(out[i].x, out[i].y), r[i]);

        if (Area(out) < 0)
            std::reverse(out.begin(), out.end());

        return out;
    }

    Point2a back(const Point64& p) const {
        const auto it = given_.find({p.x, p.y});

        if (it != given_.end())
            return it->second;

        return from_grid(p);
    }

    Point2a from_grid(const Point64& p) const {
        return {static_cast<double>(p.x) / scale_, static_cast<double>(p.y) / scale_};
    }

    static Paths64 unite(const Paths64& a, const Paths64& b) {
        Clipper64 c;
        c.PreserveCollinear(true); // the points of the plate stay
        c.AddSubject(a);
        c.AddClip(b);
        Paths64 out;
        c.Execute(ClipType::Union, FillRule::NonZero, out);

        return out;
    }

    /// The largest path alone.
    static Paths64 outer(const Paths64& all) {
        const Path64* best = nullptr;

        for (const Path64& p : all)
            if (!best || Area(p) > Area(*best))
                best = &p;

        if (best)
            return Paths64{*best};

        return Paths64{};
    }

    /// Both faces and the walls between them.
    Paths64 from_above() {
        const Ring& low = in_.below[0];
        const Ring& high = in_.above[0];
        Paths64 faces = {positive(low), positive(high)};
        Paths64 walls;

        for (size_t i = 0, j = low.size() - 1; i < low.size(); j = i++) {
            const Path64 w = hull(
                {to_grid(low[j]),
                    to_grid(low[i]),
                    to_grid(high[j]),
                    to_grid(high[i])}
            );

            if (w.size() > 2)
                walls.push_back(w);
        }

        return outer(unite(faces, walls));
    }

    /// Convex hull of the points.
    static Path64 hull(Path64 p) {
        std::sort(p.begin(), p.end(), [](const Point64& a, const Point64& b) {
            return a.x < b.x || (a.x == b.x && a.y < b.y);
        });
        p.erase(std::unique(p.begin(), p.end()), p.end());

        if (p.size() < 3)
            return {};

        Path64 h(2 * p.size());
        size_t k = 0;
        auto add = [&](const Point64& q, size_t lower) {
            while (k >= lower && CrossProduct(h[k - 2], h[k - 1], q) <= 0)
                k--;

            h[k++] = q;
        };

        for (const Point64& q : p)
            add(q, 2);

        const size_t lower = k + 1;

        for (size_t i = p.size() - 1; i-- > 0;)
            add(p[i], lower);

        h.resize(k - 1);

        if (h.size() > 2)
            return h;

        return Path64{};
    }

    /// How far the tool reaches at one place of the outline.
    struct Sample {
        /// A place of the tool; from just inside the nearest edge to where the outline has to be.
        Point2a far{};
        Point2a in{};
        Point2a tip{};
        Point2a near{};
        int ring = 0;
        double more = 0; // beyond one diameter
    };

    /// Measures the reach at one place.
    Sample sample(const std::vector<Paths64>& rings, const Point2a& far) const {
        Sample s;
        s.far = far;
        const double x = far[0] * scale_;
        const double y = far[1] * scale_;
        double best = 1e300;

        for (size_t k = 0; k < rings.size(); k++)
            for (const Path64& p : rings[k])
                for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
                    const double ax = static_cast<double>(p[j].x);
                    const double ay = static_cast<double>(p[j].y);
                    const double ux = static_cast<double>(p[i].x) - ax;
                    const double uy = static_cast<double>(p[i].y) - ay;
                    const double l = ux * ux + uy * uy;
                    double f;

                    if (l > 0)
                        f = std::clamp(((x - ax) * ux + (y - ay) * uy) / l, 0.0, 1.0);
                    else
                        f = 0.0;

                    const double qx = ax + f * ux;
                    const double qy = ay + f * uy;
                    const double e = (x - qx) * (x - qx) + (y - qy) * (y - qy);

                    if (e >= best)
                        continue;

                    best = e;
                    s.near = {qx / scale_, qy / scale_};
                    s.ring = static_cast<int>(k);
                }

        const double l = std::sqrt(best) / scale_;
        s.more = l - d_;
        s.in = mix(s.near, far, -tol_ / l);
        s.tip =
            mix(s.near, far,
                s.more > tol_ ? (s.more + SPARE * tol_) / l : std::max(s.more, 0.0) / l);

        return s;
    }

    /// What every ring has to give: from the nearest edge towards each place of the tool that is
    /// too far away.
    std::vector<Paths64> pull(
        const std::vector<Paths64>& rings, const Paths64& swept, double& most
    ) const {
        Paths64 solid = rings[0];

        for (size_t k = 1; k < rings.size(); k++)
            for (Path64 p : rings[k]) {
                std::reverse(p.begin(), p.end());
                solid.push_back(std::move(p));
            }

        const Paths64 reach = InflatePaths(
            solid, (d_ + tol_ / 2) * scale_,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            tol_ * scale_ / 8
        );
        std::vector<Paths64> out(rings.size());

        for (const Path64& p : Difference(swept, reach, FillRule::NonZero)) {
            std::vector<Sample> all = samples_around(rings, p);

            if (furthest(all) <= tol_)
                all = samples_inside(rings, p);

            if (furthest(all) <= tol_)
                continue;

            most = std::max(most, furthest(all));
            add_pieces(all, out);
        }

        return out;
    }

    static double furthest(const std::vector<Sample>& all) {
        double most = 0;

        for (const Sample& s : all)
            most = std::max(most, s.more);

        return most;
    }

    /// Measures the reach all around a path.
    std::vector<Sample> samples_around(const std::vector<Paths64>& rings, const Path64& p) const {
        std::vector<Sample> all;

        for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++) {
            const Point2a a = from_grid(p[j]);
            const Point2a b = from_grid(p[i]);
            const int n = std::max(1, static_cast<int>(std::ceil(apart(a, b) / (d_ / 8))));

            if (all.empty())
                all.push_back(sample(rings, a));

            for (int k = 1; k <= n; k++)
                refine(rings, all, sample(rings, mix(a, b, static_cast<double>(k) / n)));
        }

        return all;
    }

    /// In a pocket the place that is furthest from every edge can lie inside.
    std::vector<Sample> samples_inside(const std::vector<Paths64>& rings, const Path64& p) const {
        std::vector<Sample> all;

        for (const Point2a& q : inside(p)) {
            const Sample s = sample(rings, q);

            if (s.more > tol_)
                all.push_back(s);
        }

        return all;
    }

    /// A stretch as one piece while its points lie on two lines.
    void add_pieces(const std::vector<Sample>& all, std::vector<Paths64>& out) const {
        for (size_t i = 0; i < all.size();) {
            size_t end = i;

            while (end + 1 < all.size() && together(all[end], all[end + 1]) &&
                   straight(all, i, end + 1))
                end++;

            Path64 h = hull(
                end == i ? strip(all[i])
                         : Path64{to_grid(all[i].in),
                               to_grid(all[i].tip),
                               to_grid(all[end].in),
                               to_grid(all[end].tip)}
            );

            if (!h.empty())
                out[all[i].ring].push_back(std::move(h));

            const bool more = end + 1 < all.size() && together(all[end], all[end + 1]);

            if (more && end > i)
                i = end;
            else
                i = end + 1;
        }
    }

    /// One place alone: the corners of a thin strip.
    Path64 strip(const Sample& s) const {
        const int64_t w = std::max<int64_t>(1, std::llround(tol_ * scale_ / 4));
        Path64 out;

        for (const Point64& q : {to_grid(s.in), to_grid(s.tip)})
            for (const int64_t x : {-w, w})
                for (const int64_t y : {-w, w})
                    out.push_back(Point64(q.x + x, q.y + y));

        return out;
    }

    /// Places inside a small region, on four levels down to its deepest one.
    std::vector<Point2a> inside(const Path64& p) const {
        double yes = 0;
        double no = std::sqrt(std::fabs(Area(p)));
        auto level = [&](double m) {
            return InflatePaths(
                Paths64{p},
                -m,
                JoinType::Miter,
                EndType::Polygon
            );
        };

        while (no - yes > tol_ * scale_ / 16) {
            const double m = (yes + no) / 2;
            (level(m).empty() ? no : yes) = m;
        }

        std::vector<Point2a> out;
        const double step = std::sqrt(
            SPARE * tol_ * d_ / 2
        ); // so near to each other that the spare reaches to the next one

        for (const double f : {0.25,
                 0.5,
                 0.75,
                 1.0})
            for (const Path64& in : level(f * yes))
                for (size_t i = 0, j = in.size() - 1; i < in.size(); j = i++) {
                    const Point2a a = from_grid(in[j]);
                    const Point2a b = from_grid(in[i]);
                    const int n = std::max(1, static_cast<int>(std::ceil(apart(a, b) / step)));

                    for (int k = 1; k <= n; k++)
                        out.push_back(mix(a, b, static_cast<double>(k) / n));
                }

        return out;
    }

    bool together(const Sample& a, const Sample& b) const {
        return a.ring == b.ring && apart(a.near, b.near) <= 3 * d_ / 8 + apart(a.far, b.far);
    }

    /// Where the nearest edge changes, up to half a tolerance from that place.
    void refine(
        const std::vector<Paths64>& rings, std::vector<Sample>& all, const Sample& next
    ) const {
        if (!together(all.back(), next) && apart(all.back().far, next.far) > tol_ / 2) {
            const Sample middle = sample(rings, mix(all.back().far, next.far, 0.5));
            refine(rings, all, middle);
            refine(rings, all, next);
        } else {
            all.push_back(next);
        }
    }

    /// The hull of the two ends has all that is needed between them, and little more.
    bool straight(const std::vector<Sample>& all, size_t from, size_t to) const {
        if (to - from > 64)
            return false;

        auto along = [](const Point2a& p, const Point2a& a, const Point2a& b) {
            const double l = apart(a, b);

            if (l > 0)
                return mix(
                    a, b,
                    std::clamp(
                        ((p[0] - a[0]) * (b[0] - a[0]) + (p[1] - a[1]) * (b[1] - a[1])) / (l * l),
                        0.0, 1.0
                    )
                );

            return a;
        };

        for (size_t i = from + 1; i < to; i++) {
            const Sample& s = all[i];
            const Point2a need = mix(s.near, s.far, std::max(s.more, 0.0) / apart(s.near, s.far));
            const Point2a there = along(need, all[from].tip, all[to].tip);
            const double off = apart(need, there);
            const bool inside = (there[0] - need[0]) * (s.far[0] - s.near[0]) +
                                    (there[1] - need[1]) * (s.far[1] - s.near[1]) >=
                                0;

            if (off > (inside ? 2 * SPARE * tol_ : tol_ / 8))
                return false;

            if (apart(s.in, along(s.in, all[from].in, all[to].in)) > tol_ / 2)
                return false;
        }

        return true;
    }

    /// Fewer points where the outline has grown, never less of it than before by more than an
    /// eighth of the tolerance. The points of the plate and those on its edges stay.
    Path64 plain(const Path64& p) const {
        struct Node {
            Point64 at;
            bool keep;
            double moved;
        };

        std::vector<Node> v;

        for (const Point64& q : p)
            v.push_back({q, on_plate(q), 0});

        const double grow = SPARE * tol_ * scale_;
        const double less = tol_ * scale_ / 8;

        for (bool again = true; again && v.size() > 4;) {
            again = false;

            for (size_t i = 0; i < v.size() && v.size() > 4;
                i++) { // after one is gone the next one stays: even steps
                Node& a = v[(i + v.size() - 1) % v.size()];
                Node& b = v[i];
                Node& c = v[(i + 1) % v.size()];
                const double moved =
                    std::sqrt(PerpendicDistFromLineSqrd(b.at, a.at, c.at)) + b.moved;
                const bool out =
                    CrossProduct(a.at, b.at, c.at) < 0; // without this point the outline is larger

                if (b.keep || moved > (out ? grow : less) || !on_segment(b.at, a.at, c.at))
                    continue;

                a.moved = std::max(a.moved, moved);
                c.moved = std::max(c.moved, moved);
                v.erase(v.begin() + static_cast<std::ptrdiff_t>(i));
                again = true;
            }
        }

        Path64 out;

        for (const Node& n : v)
            out.push_back(n.at);

        return out;
    }

    /// True when a point lies on the outline of the plate.
    bool on_plate(const Point64& q) const {
        if (given_.count({q.x, q.y}))
            return true;

        for (const Path64& r : plate_)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                if (PerpendicDistFromLineSqrd(q, r[j], r[i]) <= 4 && on_segment(q, r[j], r[i]))
                    return true;

        return false;
    }

    static bool on_segment(const Point64& p, const Point64& a, const Point64& b) {
        const double x = static_cast<double>(b.x - a.x);
        const double y = static_cast<double>(b.y - a.y);
        const double f = static_cast<double>(p.x - a.x) * x + static_cast<double>(p.y - a.y) * y;

        return f >= -2 * (std::fabs(x) + std::fabs(y)) &&
               f <= x * x + y * y + 2 * (std::fabs(x) + std::fabs(y));
    }

    /// Clipper may leave spikes and rings that touch themselves; a second look at its own result
    /// takes them away.
    static Paths64 clean(Paths64 all) {
        for (int k = 0; k < 4; k++) {
            Paths64 next = unite(all, {});
            const bool same = next == all;
            all = std::move(next);

            if (same)
                break;
        }

        return all;
    }

    const ToolPathInput& in_;
    const ToolPath& path_;
    double d_;
    double tol_;
    double scale_;
    Paths64 plate_;
    std::map<std::pair<int64_t, int64_t>, Point2a> given_;
};

} // namespace

ToolRoom tool_room(const ToolPathInput& input, const ToolPath& path) {
    ToolRoom out;
    out.error = path.error;

    if (out.error.empty())
        return Roomer(input, path).run();

    return out;
}

} // namespace on_core
