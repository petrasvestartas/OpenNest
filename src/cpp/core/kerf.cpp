#include "kerf.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

#include "clipper2/clipper.h"
#include "point_tree.h"
#include "ring_index.h"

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

// A ring on a grid of a thousand-millionth of its size, counter-clockwise, without repeated points
// and spikes.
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

struct Turn {
    Pt p;
    Pt n1;
    Pt n2;
    double cosine;
    double before;
    double after;
    bool opens;
}; // corner, normals to the outside and lengths of its edges

// opens: the line goes around the corner; otherwise it cuts it short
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

// The loops of one ring. rounded: corners that must not be sharp.
Paths64 loops_of(
    const Grid& grid,
    const std::vector<Turn>& turns,
    bool hole,
    const std::vector<char>& rounded
) {
    double by;

    if (hole)
        by = -grid.half;
    else
        by = grid.half;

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

    const std::vector<double> drawn = [&grid] {
        std::vector<double> xy;

        for (const Point64& p : grid.path) {
            xy.push_back(static_cast<double>(p.x));
            xy.push_back(static_cast<double>(p.y));
        }

        return xy;
    }();
    RingIndex ring(view(drawn));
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

// The middle between the points of two edges that are nearest to each other, or the point where
// they cross.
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

struct Spike {
    size_t ring;
    size_t corner;
    Segment before;
    Segment after;
}; // a line around a corner: from beside it to the tip and back

// Whether a sharp line comes nearer than half the kerf to an edge.
bool touches(const Spike& s, const Segment& edge, double half) {
    const double by = half * (1 - KERF_SLACK);
    const Box e = around(edge, 0);

    return (meet(around(s.before, by), e) && distance(s.before, edge) < by) ||
           (meet(around(s.after, by), e) && distance(s.after, edge) < by);
}

struct Ring {
    Grid grid;
    std::vector<Turn> turns;
    std::vector<char> rounded;
    int part = 0;
    int ring = 0;
    std::vector<Segment> edges;
    std::vector<Spike> spikes;
};

// The corners of a ring. Two of them on both sides of a narrow notch are round: so the tool gets as
// deep into it as it can.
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

// Shallow notches the tool passes over: from one corner to the next one less than a kerf away, with
// nothing in between touched. Gentle corners do not count, or fine curves would be full of notches.
Paths64 bridged(const Ring& ring, const Paths64& loops) {
    const std::vector<Turn>& turns = ring.turns;
    const double half = ring.grid.half;
    const double near_corner = 0.1 * half;
    const double touching = half * 1.002;
    const size_t n = turns.size();
    std::vector<Segment> line;

    for (const Path64& loop : loops)
        for (size_t i = 0; i < loop.size(); i++) {
            const Point64& p = loop[i];
            const Point64& q = loop[(i + 1) % loop.size()];
            line.push_back(
                {{static_cast<double>(p.x), static_cast<double>(p.y)},
                    {static_cast<double>(q.x), static_cast<double>(q.y)}}
            );
        }

    const auto reached = [&line](const Segment& s, double by) {
        return std::any_of(line.begin(), line.end(), [&](const Segment& e) {
            return meet(around(s, by), around(e, 0)) && distance(s, e) < by;
        });
    };
    Paths64 out;

    for (size_t i = 0; i < n; i++) {
        if (!turns[i].opens || turns[i].cosine > 0.9)
            continue;

        size_t count = 1; // edges to the next corner that opens

        while (count < n && !turns[(i + count) % n].opens)
            count++;

        const Turn& end = turns[(i + count) % n];

        if (count < 2 || count == n || end.cosine > 0.9 || dist(turns[i].p, end.p) >= 2 * half)
            continue;

        Path64 notch;
        bool untouched = true;
        bool deep = false;

        for (size_t k = 0; k <= count; k++) {
            const Pt p = turns[(i + k) % n].p;
            notch.emplace_back(std::llround(p.x), std::llround(p.y));

            if (k == count)
                break;

            deep = deep || (k > 0 && !reached({p, p}, 1.04 * half)); // a fiftieth of the kerf stays
            Segment edge{p, turns[(i + k + 1) % n].p};
            const Pt d = edge.b - edge.a;
            const double length = std::hypot(d.x, d.y);
            double from;

            if (k == 0)
                from = near_corner / length;
            else
                from = 0;

            double to;

            if (k + 1 == count)
                to = 1 - near_corner / length;
            else
                to = 1;

            if (from < to)
                untouched = untouched && !reached(
                                             {{p.x + from * d.x, p.y + from * d.y},
                                                 {p.x + to * d.x, p.y + to * d.y}},
                                             touching
                                         );
        }

        if (untouched && deep)
            out.push_back(notch);
    }

    return out;
}

} // namespace

std::vector<KerfLoop> kerf_loops(const std::vector<KerfPart>& parts, double kerf) {
    const double half = 0.5 * kerf;
    std::vector<Ring> rings;
    std::vector<std::vector<Segment>> edges(parts.size());
    std::vector<std::vector<Spike>> spikes(parts.size());
    std::vector<Box> boxes(parts.size());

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

            for (const Segment& e : ring.edges)
                boxes[p].add(e.a);

            edges[p].insert(edges[p].end(), ring.edges.begin(), ring.edges.end());
            spikes[p].insert(spikes[p].end(), ring.spikes.begin(), ring.spikes.end());
            rings.push_back(std::move(ring));
        }

    for (size_t p = 0; p < parts.size(); p++) {
        const Box reach{boxes[p].x0 - 2 * kerf,
            boxes[p].y0 - 2 * kerf,
            boxes[p].x1 + 2 * kerf,
            boxes[p].y1 + 2 * kerf};

        for (size_t q = 0; q < parts.size(); q++) {
            if (p == q || parts[p].sheet != parts[q].sheet || !meet(reach, boxes[q]))
                continue;

            std::vector<Segment> close; // edges of the other part around this one

            for (const Segment& e : edges[q])
                if (meet(reach, around(e, 0)))
                    close.push_back(e);

            for (const Spike& s : spikes[p]) {
                char& blunt = rings[s.ring].rounded[s.corner];

                for (size_t k = 0; k < close.size() && !blunt; k++)
                    blunt = touches(s, close[k], half);
            }
        }
    }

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

std::vector<KerfPolyline> kerf_polylines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double kerf,
    KerfReport& report
) {
    std::vector<KerfPolyline> given;
    std::vector<KerfPolyline> out;
    std::map<int, std::vector<int>> outlines; // closed ones, sheet by sheet
    std::vector<double> diagonals;
    double largest = 0;
    report.states.assign(count, 0);

    for (int i = 0; i < count; i++) {
        int kind;

        if (kinds)
            kind = kinds[i];
        else
            kind = 0;

        if (sizes[i] < 0 || kind < 0 || kind > 3)
            throw std::invalid_argument("polyline");

        given.push_back(
            {std::vector<double>(xy, xy + 2 * static_cast<size_t>(sizes[i])), i,
                static_cast<CutKind>(kind)}
        );
        xy += 2 * static_cast<size_t>(sizes[i]);
        Box box;
        std::vector<double>& ring = given.back().xy;

        for (size_t k = 0; k < ring.size(); k += 2) {
            box.add({ring[k], ring[k + 1]});
            largest = std::max({largest, std::fabs(ring[k]), std::fabs(ring[k + 1])});
        }

        if (kind == 0 || kind == 1)
            diagonals.push_back(box.diagonal());

        if (kind != 0)
            continue;

        if (ring.size() >= 4 && ring[0] == ring[ring.size() - 2] && ring[1] == ring.back())
            ring.resize(ring.size() - 2);

        if (ring.size() >= 6)
            outlines[sheets ? sheets[i] : 0].push_back(i);
    }

    if (!diagonals.empty()) {
        std::nth_element(
            diagonals.begin(), diagonals.begin() + diagonals.size() / 2, diagonals.end()
        );
        report.tolerance = tolerance_for(diagonals[diagonals.size() / 2], largest);
    }

    if (!(kerf > 0))
        return given;

    report.tolerance = std::min(report.tolerance, 0.1 * kerf);

    // Which outline is a hole of which part follows from what lies inside what.
    std::vector<KerfPart> parts;
    std::vector<std::vector<int>> from;

    for (const auto& [sheet, members] : outlines) {
        PartRings rings;

        for (const int i : members)
            rings.push_back(given[i].xy);

        const std::vector<int> part = sheets_of_rings(rings);
        const size_t first = parts.size();

        for (size_t k = 0; k < members.size(); k++) {
            const size_t p = first + static_cast<size_t>(part[k]);

            if (p >= parts.size()) {
                parts.resize(p + 1);
                from.resize(p + 1);
            }

            parts[p].sheet = sheet;
            parts[p].rings.push_back(rings[k]);
            from[p].push_back(members[k]);
            const size_t last = from[p].size() -
                                1; // the outline of a part comes first; it is larger than its holes

            if (last > 0 &&
                ring_area(view(parts[p].rings[last])) > ring_area(view(parts[p].rings[0]))) {
                std::swap(parts[p].rings[0], parts[p].rings[last]);
                std::swap(from[p][0], from[p][last]);
            }
        }
    }

    std::vector<char> tight(parts.size(), 0);

    for (KerfGap& gap : report.gaps = kerf_gaps(parts, kerf)) {
        if (gap.tight(kerf))
            tight[gap.a] = tight[gap.b] = 1;

        gap.a = from[gap.a][0];
        gap.b = from[gap.b][0];
    }

    std::map<int, std::vector<std::vector<double>>> lines; // of every input polyline

    for (KerfLoop& loop : kerf_loops(parts, kerf))
        lines[from[loop.part][loop.ring]].push_back(std::move(loop.xy));

    for (size_t p = 0; p < parts.size(); p++)
        for (size_t r = 0; r < parts[p].rings.size(); r++) {
            const int places = narrow_places(parts[p].rings[r], r > 0, kerf);
            report.cores += r > 0 && small_core(parts[p].rings[r], kerf);
            report.states[from[p][r]] = (places < 0 ? 1 : places > 0 ? 2 : 0) + (tight[p] ? 4 : 0);
        }

    for (KerfPolyline& line : given) {
        if (line.kind != CutKind::Ring) {
            // A line on the edge of the sheet belongs to a part that needs it: the edge lies half
            // the kerf beside the part.
            if (line.kind == CutKind::SheetEdge)
                line.kind = CutKind::SheetArea;

            out.push_back(std::move(line));
        } else
            for (std::vector<double>& loop : lines[line.source])
                out.push_back({std::move(loop), line.source, CutKind::Ring});
    }

    return out;
}

} // namespace on_core
