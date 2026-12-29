#include "kerf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

#include "clipper2/clipper.h"
#include "../geometry/point_tree.h"
#include "../geometry/ring_index.h"

namespace on_core {
namespace {

using Clipper2Lib::Path64;

using Clipper2Lib::Paths64;

using Clipper2Lib::Point64;

constexpr double ARC_STEP =
    0.0894; // radians per chord of a round corner: a thousandth of the radius beside the arc
constexpr double SHARPEST =
    -0.5; // cosine of the turn at a corner of 60 degrees: twice half the kerf away

RingView view(const std::vector<double>& xy) {
    return {static_cast<int>(xy.size() / 2), xy.data()};
}

/// A ring on a grid of a thousand-millionth of its size, counter-clockwise, without repeated points
/// and spikes.
struct Grid {
    double cx = 0; // half: of the kerf, in grid units
    double cy = 0;
    double scale = 1;
    double half = 0;
    Path64 path;

    Grid(const std::vector<double>& ring, double kerf) {
        Box box;

        for (size_t i = 0; i + 1 < ring.size(); i += 2)
            box.add({ring[i], ring[i + 1]});

        if (ring.size() < 6)
            return;

        cx = 0.5 * (box.x0 + box.x1);
        cy = 0.5 * (box.y0 + box.y1);
        scale = 1e9 / (box.diagonal() + kerf);
        half = 0.5 * kerf * scale;

        for (size_t i = 0; i + 1 < ring.size(); i += 2)
            path.emplace_back(
                std::llround((ring[i] - cx) * scale), std::llround((ring[i + 1] - cy) * scale)
            );

        path = Clipper2Lib::TrimCollinear(path);

        if (Clipper2Lib::Area(path) < 0)
            std::reverse(path.begin(), path.end());
    }

    Pt model(double x, double y) const {
        return {x / scale + cx, y / scale + cy};
    }

    /// A loop of the grid in model units.
    std::vector<double> model(const Path64& loop) const {
        std::vector<double> xy;

        for (const Point64& p : loop) {
            const Pt q = model(static_cast<double>(p.x), static_cast<double>(p.y));
            xy.push_back(q.x);
            xy.push_back(q.y);
        }

        return xy;
    }
};

/// A corner of an outline with the normals of its two edges.
struct Turn {
    Pt p;
    Pt n1;
    Pt n2;
    double cosine;
    double before;
    double after;
    bool opens;
}; // corner, normals to the outside and lengths of its edges

/// opens: the line goes around the corner; otherwise it cuts it short.
std::vector<Turn> turns_of(const Path64& path, bool hole) {
    std::vector<Turn> out;
    const size_t n = path.size();

    for (size_t i = 0; i < n; i++) {
        const Point64& p = path[(i + n - 1) % n];
        const Point64& v = path[i];
        const Point64& q = path[(i + 1) % n];
        const Pt a{static_cast<double>(v.x - p.x), static_cast<double>(v.y - p.y)};
        const Pt b{static_cast<double>(q.x - v.x), static_cast<double>(q.y - v.y)};
        const double la = std::hypot(a.x, a.y);
        const double lb = std::hypot(b.x, b.y);
        const Pt n1{a.y / la, -a.x / la};
        const Pt n2{b.y / lb, -b.x / lb};
        out.push_back(
            {{static_cast<double>(v.x), static_cast<double>(v.y)},
                n1,
                n2,
                dot(n1, n2),
                la,
                lb,
                hole ? cross(n1, n2) < 0 : cross(n1, n2) > 0}
        );
    }

    return out;
}

Pt tip_of(const Turn& t, double by) {
    const double far = by / (1.0 + t.cosine);
    return {t.p.x + far * (t.n1.x + t.n2.x), t.p.y + far * (t.n1.y + t.n2.y)};
}

/// The ring moved by half a kerf, before the union: it crosses itself at some corners. rounded:
/// corners that must not be sharp.
Path64 raw_loop(
    const Grid& grid,
    const std::vector<Turn>& turns,
    bool hole,
    const std::vector<char>& rounded
) {
    double by = grid.half;

    if (hole)
        by = -grid.half;

    Path64 raw;
    const auto add = [&raw](double x, double y) {
        raw.emplace_back(std::llround(x), std::llround(y));
    };

    for (size_t i = 0; i < turns.size(); i++) {
        const Turn& t = turns[i];
        bool sharp;

        if (t.opens)
            sharp = t.cosine >= SHARPEST && !rounded[i];
        else
            sharp = t.cosine > 0 && grid.half * std::sqrt((1 - t.cosine) / (1 + t.cosine)) <
                                        0.5 * std::min(t.before, t.after);

        if (sharp) {
            const Pt tip = tip_of(t, by);
            add(tip.x, tip.y);
        } else if (t.opens) {
            const double from = std::atan2(t.n1.y, t.n1.x);
            const double turn = std::atan2(cross(t.n1, t.n2), t.cosine);
            const int steps = std::max(1, static_cast<int>(std::ceil(std::fabs(turn) / ARC_STEP)));

            for (int k = 0; k <= steps; k++)
                add(t.p.x + by * std::cos(from + turn * k / steps),
                    t.p.y + by * std::sin(from + turn * k / steps));
        } else { // the line crosses itself here, and the union cuts the piece off
            add(t.p.x + by * t.n1.x, t.p.y + by * t.n1.y);
            add(t.p.x, t.p.y);
            add(t.p.x + by * t.n2.x, t.p.y + by * t.n2.y);
        }
    }

    return raw;
}

/// The loops of one ring.
Paths64 loops_of(
    const Grid& grid,
    const std::vector<Turn>& turns,
    bool hole,
    const std::vector<char>& rounded
) {
    std::vector<double> drawn;

    for (const Point64& p : grid.path) {
        drawn.push_back(static_cast<double>(p.x));
        drawn.push_back(static_cast<double>(p.y));
    }

    RingIndex ring(view(drawn));
    const Path64 raw = raw_loop(
        grid,
        turns,
        hole,
        rounded
    );
    Paths64 out;

    for (const Path64& loop : Clipper2Lib::Union(Paths64{raw}, Clipper2Lib::FillRule::Positive)) {
        const Path64 clean = Clipper2Lib::SimplifyPath(loop, 2.0);

        if (clean.size() < 3)
            continue;

        // A ring that is turned inside out by the offset leaves loops which are none.
        Box box;
        bool real = true;

        for (const Point64& p : clean) {
            const double x = static_cast<double>(p.x);
            const double y = static_cast<double>(p.y);
            double edge;
            box.add({x, y});
            real = real && ring.distance(x, y, edge) > grid.half * (1 - 2e-3) - 4 &&
                   ring.inside(x, y) == hole;
        }

        if (real && box.diagonal() > 1e-3 * grid.half)
            out.push_back(clean);
    }

    return out;
}

struct Segment {
    Pt a;
    Pt b;
};

struct Edges {
    std::vector<Segment> all;
    Box box;
};

/// Distance between two segments, 0 when they cross.
double distance(const Segment& s, const Segment& t) {
    const Pt u = s.b - s.a;
    const Pt v = t.b - t.a;

    if (cross(u, t.a - s.a) * cross(u, t.b - s.a) < 0 &&
        cross(v, s.a - t.a) * cross(v, s.b - t.a) < 0)
        return 0;

    const auto to = [](Pt p, const Segment& e) {
        return dist_to_segment(
            p.x,
            p.y,
            e.a.x,
            e.a.y,
            e.b.x,
            e.b.y
        );
    };

    return std::min(
        {to(s.a, t),
            to(s.b, t),
            to(t.a, s),
            to(t.b, s)}
    );
}

/// The middle between the points of two edges that are nearest to each other, or the point where
/// they cross.
Pt between(const Segment& s, const Segment& t) {
    const Pt u = s.b - s.a;
    const Pt v = t.b - t.a;

    if (distance(s, t) == 0 && cross(u, v) != 0) {
        const double k = std::clamp(cross(t.a - s.a, v) / cross(u, v), 0.0, 1.0);
        return {s.a.x + k * u.x, s.a.y + k * u.y};
    }

    Pt best;
    double least = std::numeric_limits<double>::max();
    const auto look = [&best, &least](Pt p, const Segment& e) {
        const Pt d = e.b - e.a;
        const double length = dot(d, d);
        double k;

        if (length > 0)
            k = std::clamp(dot(p - e.a, d) / length, 0.0, 1.0);
        else
            k = 0.0;

        const Pt q{e.a.x + k * d.x, e.a.y + k * d.y};

        if (dist(p, q) < least) {
            least = dist(p, q);
            best = {(p.x + q.x) / 2, (p.y + q.y) / 2};
        }
    };
    look(s.a, t);
    look(s.b, t);
    look(t.a, s);
    look(t.b, s);

    return best;
}

Box around(const Segment& s, double by) {
    return {std::min(s.a.x, s.b.x) - by,
        std::min(s.a.y, s.b.y) - by,
        std::max(s.a.x, s.b.x) + by,
        std::max(s.a.y, s.b.y) + by};
}

bool meet(const Box& a, const Box& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

/// A line around a corner: from beside it to the tip and back.
struct Spike {
    size_t ring;
    size_t corner;
    Segment before;
    Segment after;
};

/// Whether a sharp line comes nearer than half the kerf to an edge.
bool touches(const Spike& s, const Segment& edge, double half) {
    const double by = half * (1 - KERF_SLACK);
    const Box e = around(edge, 0);

    return (meet(around(s.before, by), e) && distance(s.before, edge) < by) ||
           (meet(around(s.after, by), e) && distance(s.after, edge) < by);
}

/// A ring of a part, prepared for the offset by half the kerf.
struct Ring {
    Grid grid;
    std::vector<Turn> turns;
    std::vector<char> rounded;
    int part = 0;
    int ring = 0;
    std::vector<Segment> edges;
    std::vector<Spike> spikes;
};

/// The corners of a ring. Two of them on both sides of a narrow notch are round: so the tool gets
/// as deep into it as it can.
Ring ring_of(
    const std::vector<double>& xy,
    bool hole,
    double kerf,
    size_t number
) {
    Ring out{Grid(xy, kerf), {}, {},
        0,
        0, {}, {}};
    const Grid& g = out.grid;
    const size_t n = g.path.size();

    if (n < 3)
        return out;

    out.turns = turns_of(g.path, hole);
    out.rounded.assign(n, 0);
    double by;

    if (hole)
        by = -g.half;
    else
        by = g.half;

    for (size_t i = 0; i < n; i++) {
        const Turn& t = out.turns[i];
        const Turn& next = out.turns[(i + 1) % n];
        out.edges.push_back({g.model(t.p.x, t.p.y), g.model(next.p.x, next.p.y)});

        if (!t.opens || t.cosine < SHARPEST || t.cosine > 0.998)
            continue; // turns below 3.6 degrees: as good as round

        const Pt tip = tip_of(t, by);
        const Pt end = g.model(tip.x, tip.y);
        out.spikes.push_back(
            {number,
                i, {g.model(t.p.x + by * t.n1.x, t.p.y + by * t.n1.y), end},
                {end, g.model(t.p.x + by * t.n2.x, t.p.y + by * t.n2.y)}}
        );
    }

    for (const Spike& s : out.spikes)
        for (size_t k = 0; k < n && !out.rounded[s.corner]; k++)
            out.rounded[s.corner] =
                k != s.corner && (k + 1) % n != s.corner && touches(s, out.edges[k], 0.5 * kerf);

    return out;
}

/// The line of the tool as segments, for distances.
struct ToolLine {
    std::vector<Segment> edges;

    explicit ToolLine(const Paths64& loops) {
        for (const Path64& loop : loops)
            for (size_t i = 0; i < loop.size(); i++) {
                const Point64& p = loop[i];
                const Point64& q = loop[(i + 1) % loop.size()];
                edges.push_back(
                    {{static_cast<double>(p.x), static_cast<double>(p.y)},
                        {static_cast<double>(q.x), static_cast<double>(q.y)}}
                );
            }
    }

    bool reaches(const Segment& s, double by) const {
        return std::any_of(edges.begin(), edges.end(), [&](const Segment& e) {
            return meet(around(s, by), around(e, 0)) && distance(s, e) < by;
        });
    }
};

/// Whether the tool passes over the `count` edges from corner i on: it touches none of them, and a
/// corner in between stays uncut.
bool passed_over(
    const Ring& ring,
    size_t i,
    size_t count,
    const ToolLine& line
) {
    const std::vector<Turn>& turns = ring.turns;
    const double half = ring.grid.half;
    const double near_corner = 0.1 * half;
    bool deep = false;

    for (size_t k = 0; k < count; k++) {
        const Pt p = turns[(i + k) % turns.size()].p;
        const Pt d = turns[(i + k + 1) % turns.size()].p - p;
        const double length = std::hypot(d.x, d.y);
        double from = 0;
        double to = 1;

        if (k > 0 && !deep)
            deep = !line.reaches({p, p}, 1.04 * half); // a fiftieth of the kerf stays

        if (k == 0)
            from = near_corner / length;

        if (k + 1 == count)
            to = 1 - near_corner / length;

        const Segment middle{
            {p.x + from * d.x, p.y + from * d.y}, {p.x + to * d.x, p.y + to * d.y}};

        if (from < to && line.reaches(middle, 1.002 * half))
            return false;
    }

    return deep;
}

/// Shallow notches the tool passes over: from one corner to the next one less than a kerf away,
/// with nothing in between touched. Gentle corners do not count, or fine curves would be full of
/// notches.
Paths64 bridged(const Ring& ring, const Paths64& loops) {
    const std::vector<Turn>& turns = ring.turns;
    const size_t n = turns.size();
    const ToolLine line(loops);
    Paths64 out;

    for (size_t i = 0; i < n; i++) {
        if (!turns[i].opens || turns[i].cosine > 0.9)
            continue;

        size_t count = 1; // edges to the next corner that opens

        while (count < n && !turns[(i + count) % n].opens)
            count++;

        const Turn& end = turns[(i + count) % n];

        if (count < 2 || count == n || end.cosine > 0.9 ||
            dist(turns[i].p, end.p) >= 2 * ring.grid.half)
            continue;

        if (!passed_over(
                ring,
                i,
                count,
                line
            ))
            continue;

        Path64 notch;

        for (size_t k = 0; k <= count; k++) {
            const Pt p = turns[(i + k) % n].p;
            notch.emplace_back(std::llround(p.x), std::llround(p.y));
        }

        out.push_back(notch);
    }

    return out;
}

/// What the parts look like to their neighbours.
struct Outline {
    std::vector<Segment> edges;
    std::vector<Spike> spikes;
    Box box;
};

/// Spikes that would come too near to another part get round corners.
void round_near_others(
    const std::vector<KerfPart>& parts,
    const std::vector<Outline>& outlines,
    double kerf,
    std::vector<Ring>& rings
) {
    for (size_t p = 0; p < parts.size(); p++) {
        const Box& box = outlines[p].box;
        const Box reach{box.x0 - 2 * kerf,
            box.y0 - 2 * kerf,
            box.x1 + 2 * kerf,
            box.y1 + 2 * kerf};

        for (size_t q = 0; q < parts.size(); q++) {
            if (p == q || parts[p].sheet != parts[q].sheet || !meet(reach, outlines[q].box))
                continue;

            std::vector<Segment> close; // edges of the other part around this one

            for (const Segment& e : outlines[q].edges)
                if (meet(reach, around(e, 0)))
                    close.push_back(e);

            for (const Spike& s : outlines[p].spikes) {
                char& blunt = rings[s.ring].rounded[s.corner];

                for (size_t k = 0; k < close.size() && !blunt; k++)
                    blunt = touches(s, close[k], 0.5 * kerf);
            }
        }
    }
}

} // namespace

std::vector<KerfLoop> kerf_loops(const std::vector<KerfPart>& parts, double kerf) {
    std::vector<Ring> rings;
    std::vector<Outline> outlines(parts.size());

    for (size_t p = 0; p < parts.size(); p++)
        for (size_t r = 0; r < parts[p].rings.size(); r++) {
            Ring ring = ring_of(
                parts[p].rings[r],
                r > 0,
                kerf,
                rings.size()
            );

            if (ring.turns.empty())
                continue;

            ring.part = static_cast<int>(p);
            ring.ring = static_cast<int>(r);
            Outline& o = outlines[p];

            for (const Segment& e : ring.edges)
                o.box.add(e.a);

            o.edges.insert(o.edges.end(), ring.edges.begin(), ring.edges.end());
            o.spikes.insert(o.spikes.end(), ring.spikes.begin(), ring.spikes.end());
            rings.push_back(std::move(ring));
        }

    round_near_others(
        parts,
        outlines,
        kerf,
        rings
    );
    std::vector<KerfLoop> out;

    for (const Ring& r : rings) {
        const bool hole = r.ring > 0;

        for (Path64& loop : loops_of(
                 r.grid,
                 r.turns,
                 hole,
                 r.rounded
             )) {
            if (hole)
                std::reverse(loop.begin(), loop.end());

            out.push_back(
                {r.grid.model(loop),
                    r.part,
                    r.ring,
                    hole}
            );
        }
    }

    return out;
}

std::vector<KerfGap> kerf_gaps(const std::vector<KerfPart>& parts, double kerf) {
    std::vector<Edges> edges(parts.size());

    for (size_t p = 0; p < parts.size(); p++)
        for (const std::vector<double>& ring : parts[p].rings)
            for (size_t i = 0, n = ring.size() / 2, k = n - 1; i < n; k = i++) {
                edges[p].all.push_back(
                    {{ring[2 * k], ring[2 * k + 1]}, {ring[2 * i], ring[2 * i + 1]}}
                );
                edges[p].box.add(edges[p].all.back().b);
            }

    std::vector<KerfGap> out;

    for (size_t p = 0; p < parts.size(); p++)
        for (size_t q = p + 1; q < parts.size(); q++) {
            const Box& b = edges[p].box;
            const Box reach{b.x0 - 2 * kerf,
                b.y0 - 2 * kerf,
                b.x1 + 2 * kerf,
                b.y1 + 2 * kerf};

            if (parts[p].sheet != parts[q].sheet || edges[p].all.empty() || edges[q].all.empty() ||
                !meet(reach, edges[q].box))
                continue;

            std::vector<Segment> close;

            for (const Segment& e : edges[q].all)
                if (meet(reach, around(e, 0)))
                    close.push_back(e);

            KerfGap gap{static_cast<int>(p),
                static_cast<int>(q),
                2 * kerf,
                0,
                0};
            bool found = false;

            for (const Segment& s : edges[p].all) {
                const Box wide = around(s, gap.width);

                for (const Segment& e : close) {
                    if (!meet(wide, around(e, 0)))
                        continue;

                    const double width = distance(s, e);

                    if (width >= gap.width)
                        continue;

                    const Pt at = between(s, e);
                    gap.width = width;
                    gap.x = at.x;
                    gap.y = at.y;
                    found = true;
                }
            }

            if (found)
                out.push_back(gap);
        }

    return out;
}

bool small_core(const std::vector<double>& hole, double kerf) {
    const Grid grid(hole, kerf);

    if (grid.path.size() < 3)
        return false;

    const auto left = [&grid](double kerfs) {
        return !Clipper2Lib::InflatePaths(
            Clipper2Lib::Paths64{grid.path},
            -kerfs * grid.half,
            Clipper2Lib::JoinType::Miter,
            Clipper2Lib::EndType::Polygon
        )
                    .empty();
    };

    return left(2 + 2 * KERF_SLACK) && !left(3);
}

int narrow_places(const std::vector<double>& ring, bool hole, double kerf) {
    using namespace Clipper2Lib;
    const Ring corners = ring_of(
        ring,
        hole,
        kerf,
        0
    );
    const Grid& grid = corners.grid;

    if (corners.turns.empty())
        return hole ? -1 : 0;

    const Paths64 loops = loops_of(
        grid,
        corners.turns,
        hole,
        corners.rounded
    );

    if (loops.empty())
        return hole ? -1 : 0;

    // Drawn edges further than half the kerf and a quarter of it from the line: outside a wider
    // line in a hole, inside a narrower one around an outline.
    const Paths64 cut = InflatePaths(
        loops, (hole ? 1.5 : -1.5) * grid.half,
        JoinType::Round,
        EndType::Polygon,
        2.0,
        1e-3 * grid.half
    );
    Path64 drawn = grid.path;
    drawn.push_back(drawn.front());
    Clipper64 clipper;
    clipper.AddOpenSubject({drawn});
    clipper.AddClip(cut);
    Paths64 closed;
    Paths64 left;
    clipper.Execute(
        hole ? ClipType::Difference : ClipType::Intersection,
        FillRule::NonZero,
        closed,
        left
    );

    for (Path64& notch : bridged(corners, loops))
        left.push_back(std::move(notch));

    if (left.empty())
        return 0;

    int places = 0; // both sides of a notch are one place

    for (const Path64& area : InflatePaths(
             left,
             grid.half,
             JoinType::Round,
             EndType::Round,
             2.0,
             0.01 * grid.half
         ))
        places += Area(area) > 0;

    return places;
}

namespace {

/// Reads the polylines of the C interface and refuses unusable ones.
std::vector<KerfPolyline> read_polylines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds
) {
    std::vector<KerfPolyline> given;

    for (int i = 0; i < count; i++) {
        int kind = 0;

        if (kinds)
            kind = kinds[i];

        if (sizes[i] < 0 || kind < 0 || kind > 3)
            throw std::invalid_argument("polyline");

        const size_t numbers = 2 * static_cast<size_t>(sizes[i]);
        given.push_back({std::vector<double>(xy, xy + numbers), i, static_cast<CutKind>(kind)});
        xy += numbers;
    }

    return given;
}

/// The one cut_lines would take; 0 without parts and lines.
double usual_tolerance(const std::vector<KerfPolyline>& lines) {
    std::vector<double> diagonals;
    double largest = 0;

    for (const KerfPolyline& line : lines) {
        Box box;

        for (size_t k = 0; k < line.xy.size(); k += 2) {
            box.add({line.xy[k], line.xy[k + 1]});
            largest = std::max({largest, std::fabs(line.xy[k]), std::fabs(line.xy[k + 1])});
        }

        if (line.kind == CutKind::Ring || line.kind == CutKind::Open)
            diagonals.push_back(box.diagonal());
    }

    if (diagonals.empty())
        return 0;

    std::nth_element(diagonals.begin(), diagonals.begin() + diagonals.size() / 2, diagonals.end());

    return tolerance_for(diagonals[diagonals.size() / 2], largest);
}

/// Drops the last point when it repeats the first.
void open_ring(std::vector<double>& ring) {
    if (ring.size() >= 4 && ring[0] == ring[ring.size() - 2] && ring[1] == ring.back())
        ring.resize(ring.size() - 2);
}

/// The rings sorted to parts, with the polyline each one came from.
struct SortedParts {
    std::vector<KerfPart> parts;
    std::vector<std::vector<int>> from; // input polyline of every ring

    /// Adds a ring to part p.
    void add(size_t p, std::vector<double> ring, int source) {
        if (p >= parts.size()) {
            parts.resize(p + 1);
            from.resize(p + 1);
        }

        PartRings& rings = parts[p].rings;
        rings.push_back(std::move(ring));
        from[p].push_back(source);

        // the outline of a part comes first; it is larger than its holes
        if (ring_area(view(rings.back())) > ring_area(view(rings[0]))) {
            std::swap(rings[0], rings.back());
            std::swap(from[p][0], from[p].back());
        }
    }
};

/// Which outline is a hole of which part follows from what lies inside what.
SortedParts sorted_parts(const std::vector<KerfPolyline>& lines, const int* sheets) {
    std::map<int, std::vector<int>> outlines; // sheet by sheet

    for (const KerfPolyline& line : lines) {
        if (line.kind != CutKind::Ring || line.xy.size() < 6)
            continue;

        int sheet = 0;

        if (sheets)
            sheet = sheets[line.source];

        outlines[sheet].push_back(line.source);
    }

    SortedParts out;

    for (const auto& [sheet, members] : outlines) {
        PartRings rings;

        for (const int i : members)
            rings.push_back(lines[i].xy);

        const std::vector<int> part = sheets_of_rings(rings);
        const size_t first = out.parts.size();

        for (size_t k = 0; k < members.size(); k++) {
            const size_t p = first + static_cast<size_t>(part[k]);
            out.add(p, rings[k], members[k]);
            out.parts[p].sheet = sheet;
        }
    }

    return out;
}

/// Fills gaps, cores and states of the report.
void report_problems(const SortedParts& sorted, double kerf, KerfReport& report) {
    std::vector<char> tight(sorted.parts.size(), 0);
    report.gaps = kerf_gaps(sorted.parts, kerf);

    for (KerfGap& gap : report.gaps) {
        if (gap.tight(kerf))
            tight[gap.a] = tight[gap.b] = 1;

        gap.a = sorted.from[gap.a][0];
        gap.b = sorted.from[gap.b][0];
    }

    for (size_t p = 0; p < sorted.parts.size(); p++)
        for (size_t r = 0; r < sorted.parts[p].rings.size(); r++) {
            const std::vector<double>& ring = sorted.parts[p].rings[r];
            const int places = narrow_places(ring, r > 0, kerf);
            int& state = report.states[sorted.from[p][r]];

            if (places < 0)
                state = 1;
            else if (places > 0)
                state = 2;

            if (tight[p])
                state += 4;

            report.cores += r > 0 && small_core(ring, kerf);
        }
}

} // namespace

std::vector<KerfPolyline> kerf_polylines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    KerfReport& report
) {
    std::vector<KerfPolyline> given = read_polylines(
        count,
        sizes,
        xy,
        kinds
    );
    report.states.assign(count, 0);
    report.tolerance = usual_tolerance(given);

    for (KerfPolyline& line : given)
        if (line.kind == CutKind::Ring)
            open_ring(line.xy);

    if (!(kerf > 0))
        return given;

    report.tolerance = std::min(report.tolerance, 0.1 * kerf);
    const SortedParts sorted = sorted_parts(given, sheets);
    report_problems(sorted, kerf, report);
    std::map<int, std::vector<std::vector<double>>> lines; // of every input polyline

    for (KerfLoop& loop : kerf_loops(sorted.parts, kerf))
        lines[sorted.from[loop.part][loop.ring]].push_back(std::move(loop.xy));

    std::vector<KerfPolyline> out;

    for (KerfPolyline& line : given) {
        if (line.kind == CutKind::Ring) {
            for (std::vector<double>& loop : lines[line.source])
                out.push_back({std::move(loop), line.source, CutKind::Ring});

            continue;
        }

        // A line on the edge of the sheet belongs to a part that needs it: the edge lies half the
        // kerf beside the part.
        if (line.kind == CutKind::SheetEdge)
            line.kind = CutKind::SheetArea;

        out.push_back(std::move(line));
    }

    return out;
}

} // namespace on_core
