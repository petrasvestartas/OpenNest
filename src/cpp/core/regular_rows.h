#pragma once
// Many equal parts in regular rows, as a person lays them: the densest repeat of one part, or of a
// part and a copy turned by half, and as many of them as wanted on a rectangle.
//
// A repeat is a cell (one part, or two with the second moved by q) moved by all whole multiples of
// two steps v and w. Two parts meet when their distance lies in the no-fit polygon, so a cell moved
// by t is free when t is in none of three polygons: part on part, part on turned part, and the
// reverse. For a given v (the step in a row) the row above may come down until it touches: the
// lowest free height over all shifts along the row gives w. The steps v and the places q are taken
// along the borders of the polygons, the best ones are then moved in smaller and smaller steps.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>
#include <vector>

#include "ClipperFast.h"
#include "OuterSimplify.h"

namespace on_core {

// A copy: x' = R(angle) x + (x, y), radians.
struct RowSeat {
    double angle;
    double x;
    double y;
};

struct RowLayout {
    std::vector<RowSeat>
        seats;         // from left to right; the box of all of them stands at 0, 0 or above
    double length = 0; // how far they reach along the length (upwards: the height) of the rectangle
    double density = 0; // share of the plane the repeat fills
};

// Whether rows are worth a try: many copies of a part that is no rectangle and that cover much of a
// sheet, or of what is used of a single one. used: sheets in use, the last one up to a straight
// cut.
inline bool rowsMayHelp(
    int copies,
    double area,
    double width,
    double height,
    double sheet_area,
    double used
) {
    constexpr int kMany = 6;
    constexpr double kCover = 0.25;

    return copies >= kMany && area <= 0.999 * width * height &&
           area * copies >= kCover * sheet_area * std::min(1.0, used);
}

class RegularRows {
public:
    // ring: x,y without holes. rotations: the part turns by steps of 360 / rotations; any_angle: by
    // any angle as well.
    RegularRows(
        const std::vector<double>& ring,
        int rotations,
        bool any_angle,
        double gap
    )
        : rotations_(std::max(1, rotations)), any_(any_angle), gap_(std::max(0.0, gap)) {
        using namespace Clipper2Lib;
        const int n = static_cast<int>(ring.size() / 2);

        if (n < 3)
            return;

        double x0 = ring[0];
        double x1 = x0;
        double y0 = ring[1];
        double y1 = y0;

        for (int k = 1; k < n; k++) {
            x0 = std::min(x0, ring[2 * k]);
            x1 = std::max(x1, ring[2 * k]);
            y0 = std::min(y0, ring[2 * k + 1]);
            y1 = std::max(y1, ring[2 * k + 1]);
        }

        size_ = std::hypot(x1 - x0, y1 - y0);

        if (!(size_ > 0))
            return;

        const double scale = 1e8 / (size_ + gap_);
        Path64 drawn;

        for (int k = 0; k < n; k++)
            drawn.emplace_back(
                std::llround(ring[2 * k] * scale), std::llround(ring[2 * k + 1] * scale)
            );

        if (Area(drawn) < 0)
            std::reverse(drawn.begin(), drawn.end());

        area_ = Area(drawn) / (scale * scale);
        // Grown by half the distance, by what the chords of a round corner cut off (2000), and by a
        // little more than the tolerance of the tests below.
        const Paths64 grown = InflatePaths(
            {drawn},
            0.5 * gap_ * scale + (gap_ > 0 ? 2200 : 200),
            JoinType::Round,
            EndType::Polygon,
            2.0,
            2000
        );
        const Path64* outer = nullptr;

        for (const Path64& p : grown)
            if (!outer || Area(p) > Area(*outer))
                outer = &p;

        if (!outer)
            return;

        std::vector<nest::Point> few;

        for (const Point64& p : *outer)
            few.emplace_back(p.x / scale, p.y / scale);

        for (double tol = 0.001 * size_;;
            tol *= 2) { // never smaller than the part; at most about 60 points
            shape_ = nest::outersimplify::simplify(few, tol);

            if (shape_.size() <= 60 || tol > 0.007 * size_)
                break;
        }

        Path64 a;
        Path64 minus;
        Path64 turned;

        for (const nest::Point& p : shape_) {
            a.emplace_back(std::llround(p.x * scale), std::llround(p.y * scale));
            minus.emplace_back(-a.back().x, -a.back().y);
        }

        turned = a; // minus the part turned by half is the part itself
        ok_ = sum(a,
                  minus,
                  scale,
                  same_) &&
              sum(a,
                  turned,
                  scale,
                  other_);
        eps_ = 1e-6 * size_;
    }

    bool ok() const {
        return ok_;
    }

    // The best layout of at most `count` copies on length x height: all of them on the least
    // length, or as many as fit. upwards: on the least height.
    RowLayout fill(
        double length,
        double height,
        int count,
        bool upwards = false
    ) {
        RowLayout best;

        if (!ok_ || count < 1)
            return best;

        if (pool_.empty())
            search();

        const double grow = 0.5 * gap_; // the grown parts may reach over the edge by this much
        const int steps = std::min(rotations_, 24);

        for (const Repeat& r : pool_) {
            std::vector<double> turns;

            for (int k = 0; k < steps; k++) {
                const double a =
                    2 * kPi * (static_cast<long long>(k) * rotations_ / steps) / rotations_;

                if (!r.pair || a < kPi - 1e-9)
                    turns.push_back(a);
            }

            if (any_)
                for (const Vec& s : {r.v, r.w})
                    for (double to : {0.0,
                             0.5 * kPi,
                             kPi,
                             1.5 * kPi})
                        turns.push_back(to - std::atan2(s.y, s.x));

            for (double a : turns)
                place(
                    r,
                    a,
                    length + 2 * grow,
                    height + 2 * grow,
                    count,
                    upwards,
                    best
                );
        }

        for (RowSeat& s : best.seats) {
            s.x -= grow;
            s.y -= grow;
        }

        best.length = std::max(0.0, best.length - 2 * grow);

        return best;
    }

    // The same on a sheet of any shape: rings, the outline first, then its holes; `edge` is the
    // distance to all of them. The seats are in the coordinates of the rings. The repeat is laid
    // over the sheet and the copies that fit stay.
    RowLayout fill(
        const std::vector<std::vector<double>>& sheet,
        double edge,
        int count,
        bool upwards
    ) {
        RowLayout best;

        if (!ok_ || count < 1)
            return best;

        if (pool_.empty())
            search();

        std::vector<Repeat> tried = pool_;
        std::stable_sort(tried.begin(), tried.end(), [](const Repeat& a, const Repeat& b) {
            return a.cell < b.cell;
        });

        if (tried.size() > 80)
            tried.resize(80);

        const int steps = std::min(rotations_, 24);
        Region region(
            *this, sheet, std::max(0.0, edge - 0.5 * gap_)
        ); // with a smaller edge: half the gap

        struct Laid {
            const Repeat* r;
            double turn;
            Vec v;
            Vec w;
            Vec at;
            size_t taken;
            double reach;
        };

        const auto more = [&](size_t taken,
                              double reach,
                              size_t than,
                              double least) {
            if (taken != than)
                return taken > than;

            return taken > 0 && reach < least - 1e-9 * size_;
        };
        std::vector<Laid> laid;

        for (size_t k = 0; k < tried.size(); k++) {
            const Repeat& r = tried[k];
            std::vector<double> turns;

            for (int t = 0; t < steps; t++) {
                const double a =
                    2 * kPi * (static_cast<long long>(t) * rotations_ / steps) / rotations_;

                if (!r.pair || a < kPi - 1e-9)
                    turns.push_back(a);
            }

            if (any_ && k < 12)
                for (const Vec& s : {r.v, r.w})
                    for (double to : {0.0,
                             0.5 * kPi,
                             kPi,
                             1.5 * kPi})
                        turns.push_back(to - std::atan2(s.y, s.x));

            for (double a : turns) {
                Laid l{&r,
                    a,
                    turned(r.v, a),
                    turned(r.w, a), {0, 0},
                    0,
                    0};
                shorten(l.v, l.w);

                for (int i = 0; i < 9; i++) {
                    const Vec at{
                        (i / 3 * l.v.x + i % 3 * l.w.x) / 3, (i / 3 * l.v.y + i % 3 * l.w.y) / 3};
                    const auto [taken, reach] = region.lay(
                        r,
                        a,
                        l.v,
                        l.w,
                        at,
                        count,
                        upwards
                    );

                    if (more(
                            taken,
                            reach,
                            l.taken,
                            l.reach
                        )) {
                        l.at = at;
                        l.taken = taken;
                        l.reach = reach;
                    }
                }

                if (l.taken > 0)
                    laid.push_back(l);
            }
        }

        std::stable_sort(laid.begin(), laid.end(), [&](const Laid& a, const Laid& b) {
            return more(
                a.taken,
                a.reach,
                b.taken,
                b.reach
            );
        });

        if (laid.size() > 16)
            laid.resize(16);

        for (Laid& l : laid) {
            for (double step = 0.25; step > 0.003; step *= 0.5)
                for (int move = 0; move < 9; move++) {
                    const double dv = step * (move / 3 - 1);
                    const double dw = step * (move % 3 - 1);
                    const Vec at{
                        l.at.x + dv * l.v.x + dw * l.w.x, l.at.y + dv * l.v.y + dw * l.w.y};
                    const auto [taken, reach] = region.lay(
                        *l.r,
                        l.turn,
                        l.v,
                        l.w,
                        at,
                        count,
                        upwards
                    );

                    if (more(
                            taken,
                            reach,
                            l.taken,
                            l.reach
                        )) {
                        l.at = at;
                        l.taken = taken;
                        l.reach = reach;
                    }
                }

            if (!more(
                    l.taken,
                    l.reach,
                    best.seats.size(),
                    best.length
                ))
                continue;

            region.lay(
                *l.r,
                l.turn,
                l.v,
                l.w,
                l.at,
                count,
                upwards
            );
            best.seats.clear();

            for (size_t k = 0; k < l.taken; k++)
                best.seats.push_back(seats_[k].second);

            best.length = l.reach;
            best.density = area_ / l.r->cell;
        }

        return best;
    }

private:
    static constexpr size_t kStraight = 60;
    static constexpr size_t kMore = 200;
    static constexpr double kPi = 3.14159265358979323846;

    struct Vec {
        double x;
        double y;
    };

    struct Line {
        double x0;
        double y0;
        double x1;
        double y1;
    }; // material on the left

    struct Repeat {
        Vec v;
        Vec w;
        Vec q;
        bool pair;
        double cell;
    }; // cell: area per part

    struct Try {
        double q;
        int curve;
        double v;
    }; // places along the borders

    static double cross(const Vec& a, const Vec& b) {
        return a.x * b.y - a.y * b.x;
    }

    static Vec turned(const Vec& p, double a) {
        return {std::cos(a) * p.x - std::sin(a) * p.y, std::sin(a) * p.x + std::cos(a) * p.y};
    }

    // The shortest steps of the same repeat.
    static void shorten(Vec& v, Vec& w) {
        for (int k = 0; k < 60; k++) {
            if (v.x * v.x + v.y * v.y > w.x * w.x + w.y * w.y)
                std::swap(v, w);

            const double m = std::round((v.x * w.x + v.y * w.y) / (v.x * v.x + v.y * v.y));

            if (m == 0)
                break;

            w.x -= m * v.x;
            w.y -= m * v.y;
        }
    }

    // A sheet of any shape, and where on it a copy may stand at each angle.
    class Region {
    public:
        Region(const RegularRows& of, const std::vector<std::vector<double>>& sheet, double edge)
            : rows_(of) {
            using namespace Clipper2Lib;
            double most = of.size_;

            for (const std::vector<double>& r : sheet)
                for (double c : r)
                    most = std::max(most, std::fabs(c));

            scale_ = 1e8 / most;

            for (size_t k = 0; k < sheet.size(); k++) {
                Path64 p;

                for (size_t c = 0; c + 1 < sheet[k].size(); c += 2)
                    p.emplace_back(
                        std::llround(sheet[k][c] * scale_), std::llround(sheet[k][c + 1] * scale_)
                    );

                if (Area(p) < 0)
                    std::reverse(p.begin(), p.end());

                Paths64 moved{p};

                if (edge > 0)
                    moved = InflatePaths(
                        moved, (k ? edge : -edge) * scale_,
                        JoinType::Round,
                        EndType::Polygon,
                        2.0,
                        1e-4 * of.size_ * scale_
                    );

                for (Path64& m : moved)
                    (k ? holes_ : outer_).push_back(fewer(std::move(m), k > 0));
            }
        }

        // Lays the repeat with one copy at `at` and leaves the copies that fit, at most `count` of
        // them, in seats_: how many, and how far they reach.
        std::pair<size_t, double> lay(
            const Repeat& r,
            double turn,
            const Vec& v,
            const Vec& w,
            const Vec& at,
            int count,
            bool upwards
        ) {
            std::vector<std::pair<double, RowSeat>>& seats = rows_.seats_;
            seats.clear();
            const double len = std::hypot(v.x, v.y);
            const double ux = v.x / len;
            const double uy = v.y / len;
            const double high = std::fabs(cross(v, w)) / len;

            for (int k = 0; k < (r.pair ? 2 : 1); k++) {
                const Places& p = places(turn + k * kPi);

                if (p.lines.empty())
                    continue;

                Vec q;

                if (k)
                    q = turned(r.q, turn);
                else
                    q = Vec{0, 0};

                const Vec o{at.x + q.x, at.y + q.y};
                // rows j whose line crosses the places
                double side;

                if (cross(v, w) > 0)
                    side = 1;
                else
                    side = -1;

                const double from = o.y * ux - o.x * uy;
                double lo = 1e300;
                double hi = -1e300;

                for (const Line& l : p.lines) {
                    const double h = side * (l.y0 * ux - l.x0 * uy - from);
                    lo = std::min(lo, h);
                    hi = std::max(hi, h);
                }

                if (!((hi - lo) / high < 2000))
                    return {0, 0};

                for (int j = static_cast<int>(std::ceil(lo / high - 1e-9)); j <= hi / high + 1e-9;
                    j++) {
                    const double x = o.x + j * w.x;
                    const double y = o.y + j * w.y;
                    cuts_.clear();

                    for (const Line& l : p.lines) {
                        const double h0 = (l.y0 - y) * ux - (l.x0 - x) * uy;
                        const double h1 = (l.y1 - y) * ux - (l.x1 - x) * uy;

                        if ((h0 > 0) == (h1 > 0))
                            continue;

                        const double f = h0 / (h0 - h1);
                        cuts_.push_back(
                            (l.x0 + f * (l.x1 - l.x0) - x) * ux +
                            (l.y0 + f * (l.y1 - l.y0) - y) * uy
                        );
                    }

                    std::sort(cuts_.begin(), cuts_.end());

                    for (size_t c = 0; c + 1 < cuts_.size(); c += 2) {
                        const double a = cuts_[c] / len - 1e-9;
                        const double b = cuts_[c + 1] / len + 1e-9;

                        if (!(b - a < 5000))
                            return {0, 0};

                        for (int i = static_cast<int>(std::ceil(a)); i <= b; i++) {
                            const Vec t{x + i * v.x, y + i * v.y};
                            seats.push_back(
                                {upwards ? t.y + p.up : t.x + p.along, {turn + k * kPi, t.x, t.y}}
                            );
                        }
                    }
                }
            }

            const size_t take = std::min<size_t>(count, seats.size());

            if (take == 0)
                return {0, 0};

            std::sort(seats.begin(), seats.end(), [](const auto& a, const auto& b) {
                return a.first < b.first;
            });

            return {take, seats[take - 1].first};
        }

    private:
        // An outline with many points, as a finely drawn round sheet has them, with about 100:
        // never larger, a hole never smaller. The work grows with the points: 30 s for one filling
        // at 1000 points, 0.2 s at 72.
        Clipper2Lib::Path64 fewer(Clipper2Lib::Path64 ring, bool hole) const {
            using namespace Clipper2Lib;

            for (double tol = 2e-4 * rows_.size_ * scale_;
                ring.size() > 100 && tol < 6e-3 * rows_.size_ * scale_; tol *= 2) {
                const Paths64 moved = InflatePaths(
                    {ring},
                    hole ? 1.05 * tol : -1.05 * tol,
                    JoinType::Round,
                    EndType::Polygon,
                    2.0,
                    0.25 * tol
                );

                if (moved.size() != 1)
                    break;

                Path64 few = RamerDouglasPeucker(moved[0], tol);

                if (few.size() <= 100 || tol > 3e-3 * rows_.size_ * scale_)
                    return few;
            }

            return ring;
        }

        struct Places {
            std::vector<Line> lines;
            double along = 0;
            double up = 0;
        }; // borders of the places; reach of the part from its place

        const Places& places(double angle) {
            using namespace Clipper2Lib;
            const long long key = std::llround(std::remainder(angle, 2 * kPi) * 1e9);
            const auto known = places_.find(key);

            if (known != places_.end())
                return known->second;

            Places& out = places_[key];
            Path64 back; // the part turned, with its sign changed
            Vec first{};
            out.along = out.up = -1e300;

            for (const nest::Point& p : rows_.shape_) {
                const Vec c = turned({p.x, p.y}, angle);

                if (back.empty())
                    first = c;

                out.along = std::max(out.along, c.x);
                out.up = std::max(out.up, c.y);
                back.emplace_back(-std::llround(c.x * scale_), -std::llround(c.y * scale_));
            }

            if (Area(back) < 0)
                std::reverse(back.begin(), back.end());

            // its first point lies on the sheet, its border crosses no border, and it covers no
            // hole
            const Point64 to(-std::llround(first.x * scale_), -std::llround(first.y * scale_));
            Paths64 free;
            Paths64 taken;
            std::vector<Paths64> covered; // by each hole; they have pockets, so one after another

            for (const Path64& p : outer_) {
                free.push_back(TranslatePath(p, to.x, to.y));
                const Paths64 band = MinkowskiSum(back, p, true);
                taken.insert(taken.end(), band.begin(), band.end());
            }

            for (const Path64& p : holes_) {
                Paths64 filled;

                if (nest::clipfast::minkowskiFilled(p, back, filled)) {
                    covered.push_back(std::move(filled));
                    continue;
                }

                const Paths64 band = MinkowskiSum(back, p, true);
                taken.insert(taken.end(), band.begin(), band.end());
                taken.push_back(TranslatePath(p, to.x, to.y));
                Path64 whole = back; // a hole that lies inside the part

                for (Point64& c : whole) {
                    c.x += p[0].x;
                    c.y += p[0].y;
                }

                taken.push_back(std::move(whole));
            }

            free = Difference(free, Union(taken, FillRule::NonZero), FillRule::NonZero);

            for (const Paths64& p : covered)
                free = Difference(free, p, FillRule::NonZero);

            for (const Path64& p : free)
                for (size_t k = 0; k < p.size(); k++) {
                    const Point64& a = p[k];
                    const Point64& b = p[(k + 1) % p.size()];
                    out.lines.push_back(
                        {a.x / scale_,
                            a.y / scale_,
                            b.x / scale_,
                            b.y / scale_}
                    );
                }

            return out;
        }

        const RegularRows& rows_;
        Clipper2Lib::Paths64 outer_;
        Clipper2Lib::Paths64 holes_;
        double scale_ = 1;
        std::map<long long, Places> places_;
        std::vector<double> cuts_;
    };

    static bool sum(
        const Clipper2Lib::Path64& a,
        const Clipper2Lib::Path64& b,
        double scale,
        std::vector<Line>& out
    ) {
        using namespace Clipper2Lib;
        Paths64 rings;

        if (!nest::clipfast::minkowskiFilled(a, b, rings))
            return false;

        for (const Path64& p : rings)
            for (size_t k = 0; k < p.size(); k++) {
                const Point64& u = p[k];
                const Point64& v = p[(k + 1) % p.size()];

                if (!(u == v))
                    out.push_back(
                        {u.x / scale,
                            u.y / scale,
                            v.x / scale,
                            v.y / scale}
                    );
            }

        return out.size() >= 3;
    }

    // t lies deeper than the tolerance inside the polygon
    bool inside(const std::vector<Line>& polygon, double x, double y) const {
        int winding = 0;

        for (const Line& l : polygon) {
            const double side = (l.x1 - l.x0) * (y - l.y0) - (x - l.x0) * (l.y1 - l.y0);

            if (l.y0 <= y) {
                if (l.y1 > y && side > 0)
                    winding++;
            } else if (l.y1 <= y && side < 0)
                winding--;
        }

        if (winding == 0)
            return false;

        for (const Line& l : polygon) {
            const double dx = l.x1 - l.x0;
            const double dy = l.y1 - l.y0;
            const double t =
                std::clamp(((x - l.x0) * dx + (y - l.y0) * dy) / (dx * dx + dy * dy), 0.0, 1.0);

            if (std::hypot(l.x0 + t * dx - x, l.y0 + t * dy - y) <= eps_)
                return false;
        }

        return true;
    }

    // The cell moved by t meets the cell. t and -t give the same answer.
    bool meets(const Vec& t, const Vec& q, bool pair) const {
        return inside(same_, t.x, t.y) || (pair && (inside(other_, q.x + t.x, q.y + t.y) ||
                                                       inside(other_, q.x - t.x, q.y - t.y)));
    }

    bool valid(
        Vec v,
        Vec w,
        const Vec& q,
        bool pair
    ) const {
        // the shortest steps of the same repeat, then every multiple within reach
        shorten(v, w);
        const double reach = 2.2 * size_ + 2 * gap_ + (pair ? std::hypot(q.x, q.y) : 0.0);
        const double len = std::hypot(v.x, v.y);
        const double high = std::fabs(cross(v, w)) / len;
        const double along = (v.x * w.x + v.y * w.y) / (len * len);

        if (!(reach < 60 * high && reach < 60 * len))
            return false;

        const int rows = static_cast<int>(reach / high);
        const int cols = static_cast<int>(reach / len) + 1;

        for (int n = 0; n <= rows; n++) {
            const int middle = static_cast<int>(std::lround(-n * along));

            for (int m = middle - cols; m <= middle + cols; m++)
                if ((n > 0 || m > 0) && meets({m * v.x + n * w.x, m * v.y + n * w.y}, q, pair))
                    return false;
        }

        return true;
    }

    // The borders around which a cell may not lie, for the place q of the second part.
    void borders(const Vec& q, bool pair, std::vector<Line>& out) const {
        out = same_;

        if (!pair)
            return;

        for (const Line& l : other_)
            out.push_back(
                {l.x0 - q.x,
                    l.y0 - q.y,
                    l.x1 - q.x,
                    l.y1 - q.y}
            );

        for (const Line& l : other_)
            out.push_back(
                {q.x - l.x0,
                    q.y - l.y0,
                    q.x - l.x1,
                    q.y - l.y1}
            );
    }

    // The lowest valid row above the row with step v: w with the least height, below `limit`. The
    // shifts from + k * width / n along the row are tried. Along each the borders are crossed one
    // after another; where as many were left as entered the row is free.
    bool lowest(
        const std::vector<Line>& lines,
        const Vec& v,
        const Vec& q,
        bool pair,
        double from,
        double width,
        int n,
        double limit,
        Vec& w,
        double& at
    ) const {
        const double len = std::hypot(v.x, v.y);
        const double ux = v.x / len;
        const double uy = v.y / len;
        const double floor = 0.999 * (pair ? 2 : 1) * area_ / len;
        std::vector<std::vector<std::pair<double, int>>> hits(n);
        const double step = width / n;

        for (const Line& l : lines) {
            double a0 = l.x0 * ux + l.y0 * uy - from;
            double a1 = l.x1 * ux + l.y1 * uy - from;
            double h0 = l.y0 * ux - l.x0 * uy;
            double h1 = l.y1 * ux - l.x1 * uy;

            if (std::max(h0, h1) <= 0 || a0 == a1)
                continue;

            int sign;

            if (a1 > a0)
                sign = 1;
            else
                sign = -1;

            if (sign < 0) {
                std::swap(a0, a1);
                std::swap(h0, h1);
            }

            for (long long k = std::llround(std::floor(a0 / len)); k * len < a1; k++)
                for (int j = std::max(0, static_cast<int>(std::ceil((a0 - k * len) / step)));
                    j < n && k * len + j * step < a1; j++)
                    hits[j].emplace_back(
                        h0 + (h1 - h0) * (k * len + j * step - a0) / (a1 - a0), sign
                    );
        }

        std::vector<std::pair<double, int>> order; // height, shift

        for (int j = 0; j < n; j++) {
            std::vector<std::pair<double, int>>& h = hits[j];
            std::sort(h.begin(), h.end(), [](const auto& a, const auto& b) {
                return a.first > b.first;
            });
            int depth = 0; // from above: free, then down to the first border and on
            double top = std::numeric_limits<double>::infinity();

            for (const auto& [height, sign] : h) {
                if (depth == 0) {
                    if (height < limit && height >= floor && height < top)
                        order.emplace_back(height, j);
                }

                depth -= sign;

                if (height < floor)
                    break;

                top = height;
            }
        }

        std::sort(order.begin(), order.end());
        int tried = 0;

        for (const auto& [height, j] : order) {
            if (++tried > 24)
                break;

            const double a = from + j * step;
            const Vec up{a * ux - height * uy, a * uy + height * ux};

            if (!valid(
                    v,
                    up,
                    q,
                    pair
                ))
                continue;

            w = up;
            at = a;

            return true;
        }

        return false;
    }

    static Vec along(const std::vector<Line>& lines, double t) {
        const double n = static_cast<double>(lines.size());
        t = std::fmod(t, n);

        if (t < 0)
            t += n;

        const size_t k = std::min(lines.size() - 1, static_cast<size_t>(t));
        const Line& l = lines[k];
        const double f = t - static_cast<double>(k);

        return {l.x0 + f * (l.x1 - l.x0), l.y0 + f * (l.y1 - l.y0)};
    }

    // Places along a border, by its length, with every corner as well. In units of along().
    static std::vector<double> samples(const std::vector<Line>& lines, int count) {
        double total = 0;
        double walked = 0;

        for (const Line& l : lines)
            total += std::hypot(l.x1 - l.x0, l.y1 - l.y0);

        std::vector<double> out;

        for (size_t k = 0; k < lines.size(); k++) {
            const double len = std::hypot(lines[k].x1 - lines[k].x0, lines[k].y1 - lines[k].y0);
            const double before = walked;
            walked += len;
            const long long first = static_cast<long long>(before / total * count) + 1;
            const long long last = static_cast<long long>(walked / total * count);

            if (len > 0.3 * total / count)
                out.push_back(static_cast<double>(k));

            for (long long s = first; s <= last; s++)
                out.push_back(
                    static_cast<double>(k) + std::min(0.999999, (s * total / count - before) / len)
                );
        }

        return out;
    }

    bool repeat(
        const std::vector<Line>& lines,
        const Vec& v,
        const Vec& q,
        bool pair,
        int n,
        double limit,
        Repeat& out
    ) const {
        const double len = std::hypot(v.x, v.y);

        if (!(len > 0.05 * size_))
            return false;

        for (int k = 1; k <= 3; k++)
            if (meets({k * v.x, k * v.y}, q, pair))
                return false;

        Vec w{};
        double at = 0;

        if (!lowest(
                lines,
                v,
                q,
                pair,
                0,
                len,
                n,
                limit / len,
                w,
                at
            ))
            return false;

        for (double wide = 2 * len / n; wide > 1e-3 * len; wide /= 6) {
            Vec closer{};
            const double height = std::fabs(cross(v, w)) / len;
            lowest(
                lines,
                v,
                q,
                pair,
                at - 0.5 * wide,
                wide,
                12,
                height,
                closer,
                at
            )
                ? void(w = closer)
                : void();
        }

        out = {v,
            w,
            q,
            pair,
            std::fabs(cross(v, w)) / (pair ? 2 : 1)};

        return true;
    }

    void search() {
        std::vector<Line> lines;

        for (int two = 0; two < (rotations_ % 2 == 0 || any_ ? 2 : 1); two++) {
            const bool pair = two == 1;
            std::vector<std::pair<Repeat, Try>> found;
            std::vector<double> places;

            if (pair)
                places = samples(other_, 40);
            else
                places = std::vector<double>{0.0};

            double best = std::numeric_limits<double>::infinity();

            for (double t : places) {
                Vec q;

                if (pair)
                    q = along(other_, t);
                else
                    q = Vec{0, 0};

                borders(q, pair, lines);
                const std::vector<double> steps = samples(lines, pair ? 60 : 160);

                for (double s : steps) {
                    const Vec v = along(lines, s);

                    if (v.y < 0)
                        continue; // v and -v give the same row

                    Repeat r;

                    if (!repeat(
                            lines,
                            v,
                            q,
                            pair,
                            24,
                            1.4 * best * (pair ? 2 : 1),
                            r
                        ))
                        continue;

                    best = std::min(best, r.cell);
                    found.push_back({r, {t, 0, s}});
                }

                // rows along the edges of the sheet
                const int turns = std::min(rotations_, 8);

                for (int k = 0; k < std::max(2, turns); k++) {
                    const double a = kPi * k / std::max(2, turns);
                    Vec v{};

                    if (!first_free(lines, a, v))
                        continue;

                    Repeat r;

                    if (repeat(
                            lines,
                            v,
                            q,
                            pair,
                            24,
                            1.5 * best * (pair ? 2 : 1),
                            r
                        ))
                        straight_.push_back(r);
                }
            }

            std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
                return a.first.cell < b.first.cell;
            });
            // the best ones, not all from the same place, in smaller steps
            std::vector<std::pair<Repeat, Try>> chosen;

            for (const std::pair<Repeat, Try>& f : found) {
                const bool near = std::any_of(chosen.begin(), chosen.end(), [&](const auto& c) {
                    return std::hypot(c.first.v.x - f.first.v.x, c.first.v.y - f.first.v.y) +
                               std::hypot(c.first.q.x - f.first.q.x, c.first.q.y - f.first.q.y) <
                           0.05 * size_;
                });

                if (!near)
                    chosen.push_back(f);

                if (chosen.size() >= 12)
                    break;
            }

            for (auto& [r, t] : chosen) {
                for (double step = 0.5; step > 0.002; step *= 0.5)
                    for (int move = 0; move < 4; move++) {
                        Try next = t;
                        (move < 2 ? next.v : next.q) += move % 2 ? step : -step;

                        if (move >= 2 && !pair)
                            break;

                        Vec q;

                        if (pair)
                            q = along(other_, next.q);
                        else
                            q = Vec{0, 0};

                        borders(q, pair, lines);
                        Repeat better;

                        if (repeat(
                                lines,
                                along(lines, next.v),
                                q,
                                pair,
                                24,
                                r.cell * (pair ? 2 : 1) * (1 - 1e-9),
                                better
                            )) {
                            r = better;
                            t = next;
                        }
                    }

                pool_.push_back(r);
            }

            std::sort(straight_.begin(), straight_.end(), [](const Repeat& a, const Repeat& b) {
                return a.cell < b.cell;
            });

            for (size_t k = 0; k < std::min<size_t>(kStraight, straight_.size()); k++)
                pool_.push_back(straight_[k]);

            size_t more = 0;

            for (size_t k = 0; k < found.size() && more < kMore; k++) {
                const Repeat& f = found[k].first;

                if (std::any_of(pool_.begin(), pool_.end(), [&](const Repeat& c) {
                        return c.pair == f.pair &&
                               std::hypot(c.v.x - f.v.x, c.v.y - f.v.y) +
                                       std::hypot(c.q.x - f.q.x, c.q.y - f.q.y) <
                                   0.05 * size_;
                    }))
                    continue;

                pool_.push_back(f);
                more++;
            }

            straight_.clear();
        }
    }

    // The shortest free step in one direction.
    static bool first_free(const std::vector<Line>& lines, double angle, Vec& v) {
        const double ux = std::cos(angle);
        const double uy = std::sin(angle);
        double far = 0; // beyond the last border nothing is met any more

        for (const Line& l : lines) {
            const double s0 = l.y0 * ux - l.x0 * uy;
            const double s1 = l.y1 * ux - l.x1 * uy;

            if ((s0 > 0) == (s1 > 0))
                continue;

            const double f = s0 / (s0 - s1);
            far = std::max(far, (l.x0 + f * (l.x1 - l.x0)) * ux + (l.y0 + f * (l.y1 - l.y0)) * uy);
        }

        v = {far * ux, far * uy};

        return far > 0;
    }

    void place(
        const Repeat& r,
        double turn,
        double length,
        double height,
        int count,
        bool upwards,
        RowLayout& best
    ) const {
        struct Member {
            Vec at;
            double angle;
            double x0;
            double y0;
            double x1;
            double y1;
        };

        std::vector<Member> members;

        for (int k = 0; k < (r.pair ? 2 : 1); k++) {
            Member m{k ? turned(r.q, turn) : Vec{0, 0},
                turn + k * kPi,
                1e300,
                1e300,
                -1e300,
                -1e300};

            for (const nest::Point& p : shape_) {
                const Vec c = turned({p.x, p.y}, m.angle);
                m.x0 = std::min(m.x0, c.x + m.at.x);
                m.x1 = std::max(m.x1, c.x + m.at.x);
                m.y0 = std::min(m.y0, c.y + m.at.y);
                m.y1 = std::max(m.y1, c.y + m.at.y);
            }

            if (m.x1 - m.x0 > length || m.y1 - m.y0 > height)
                return;

            members.push_back(m);
        }

        Vec v = turned(r.v, turn);
        Vec w = turned(r.w, turn);
        shorten(v, w);
        const double det = cross(v, w);
        const double cell = std::fabs(det);
        const double room = std::hypot(length, height) + std::hypot(r.q.x, r.q.y) + size_;
        const double most_v = room * std::hypot(w.x, w.y) / cell + 1;
        const double most_w = room * std::hypot(v.x, v.y) / cell + 1;

        if (!(most_v * most_w < 2e5))
            return;

        const int far_v = static_cast<int>(most_v);
        const int far_w = static_cast<int>(most_w);
        const double slack = 1e-9 * (length + height);
        // One copy stands at the left edge, one at the lower edge: every such choice is a layout.
        std::vector<double> lows;
        const int near = 6;

        for (const Member& left : members)
            for (const Member& low : members)
                for (int m = -near; m <= near; m++)
                    for (int n = -near; n <= near; n++) {
                        // (m, n) of `low` stands on the lower edge, (0, 0) of `left` at the left
                        // edge
                        const double ox = -left.x0;
                        const double oy = -(low.y0 + m * v.y + n * w.y);
                        const double lx = low.x0 + m * v.x + n * w.x + ox;

                        if (lx < -slack || lx > length || left.y0 + oy < -slack ||
                            left.y1 + oy > height + slack)
                            continue;

                        const double key = ox * 1.7 + oy;

                        if (std::any_of(lows.begin(), lows.end(), [&](double k) {
                                return std::fabs(k - key) < 1e-6 * size_;
                            }))
                            continue;

                        lows.push_back(key);

                        if (lows.size() > 60)
                            return;

                        seats_.clear();

                        for (const Member& c : members)
                            for (int j = -far_w; j <= far_w; j++) {
                                // the multiples of v within the rectangle
                                double lo = -far_v;
                                double hi = far_v;
                                const auto clip = [&](double at,
                                                      double by,
                                                      double least,
                                                      double most) {
                                    if (std::fabs(by) < 1e-12 * size_) {
                                        if (at < least || at > most)
                                            hi = lo - 1;

                                        return;
                                    }

                                    double a = (least - at) / by;
                                    double b = (most - at) / by;

                                    if (a > b)
                                        std::swap(a, b);

                                    lo = std::max(lo, a);
                                    hi = std::min(hi, b);
                                };
                                clip(
                                    c.x0 + ox + j * w.x,
                                    v.x,
                                    -slack,
                                    length - (c.x1 - c.x0) + slack
                                );
                                clip(
                                    c.y0 + oy + j * w.y,
                                    v.y,
                                    -slack,
                                    height - (c.y1 - c.y0) + slack
                                );

                                if (lo > hi)
                                    continue; // with a v nearly along an edge lo can be beyond the range of int

                                for (int i = static_cast<int>(std::ceil(lo)); i <= hi; i++) {
                                    const double dx = i * v.x + j * w.x + ox;
                                    const double dy = i * v.y + j * w.y + oy;
                                    seats_.push_back(
                                        {upwards ? c.y1 + dy : c.x1 + dx,
                                            {c.angle, c.at.x + dx, c.at.y + dy}}
                                    );
                                }
                            }

                        const size_t take = std::min<size_t>(count, seats_.size());

                        if (take == 0 || take < best.seats.size())
                            continue;

                        std::nth_element(
                            seats_.begin(),
                            seats_.begin() + (take - 1),
                            seats_.end(), [](const auto& a, const auto& b) {
                                return a.first < b.first;
                            }
                        );
                        const double reach = seats_[take - 1].first;

                        if (take == best.seats.size() && reach >= best.length - 1e-9 * size_)
                            continue;

                        std::sort(
                            seats_.begin(), seats_.begin() + take,
                            [](const auto& a, const auto& b) {
                                return a.first < b.first;
                            }
                        );
                        best.seats.clear();

                        for (size_t k = 0; k < take; k++)
                            best.seats.push_back(seats_[k].second);

                        best.length = reach;
                        best.density = area_ / r.cell;
                    }
    }

    int rotations_;
    bool any_;
    bool ok_ = false;
    double gap_;
    double size_ = 0;
    double area_ = 0;
    double eps_ = 0;
    std::vector<nest::Point> shape_; // the part grown by half the distance, with few points
    std::vector<Line> same_; // borders of the no-fit polygons: part on part, turned part on part
    std::vector<Line> other_;
    std::vector<Repeat> pool_;
    std::vector<Repeat> straight_;
    mutable std::vector<std::pair<double, RowSeat>> seats_;
};

// The largest distance from the first point of a ring.
inline double extent(const std::vector<double>& ring) {
    double size = 0;

    for (size_t v = 0; v + 1 < ring.size(); v += 2)
        size = std::max(size, std::hypot(ring[v] - ring[0], ring[v + 1] - ring[1]));

    return size;
}

inline double gridOf(const std::vector<double>& ring, const std::vector<RowSeat>& seats) {
    double reach = 0;

    for (const RowSeat& s : seats)
        reach = std::max({reach, std::fabs(s.x), std::fabs(s.y)});

    return 1e9 / (reach + extent(ring) + std::hypot(ring[0], ring[1]));
}

inline Clipper2Lib::Paths64 copiesAt(
    const std::vector<double>& ring, const std::vector<RowSeat>& seats, double scale
) {
    using namespace Clipper2Lib;
    Paths64 copies;

    for (const RowSeat& s : seats) {
        const double co = std::cos(s.angle);
        const double si = std::sin(s.angle);
        Path64 p;

        for (size_t v = 0; v + 1 < ring.size(); v += 2)
            p.emplace_back(
                std::llround((co * ring[v] - si * ring[v + 1] + s.x) * scale),
                std::llround((si * ring[v] + co * ring[v + 1] + s.y) * scale)
            );

        if (Area(p) < 0)
            std::reverse(p.begin(), p.end());

        copies.push_back(std::move(p));
    }

    return copies;
}

// The copies as holes of their sheet, `grow` larger. Slits between them that are narrow against the
// part are closed.
inline std::vector<std::vector<double>> asHoles(
    const std::vector<double>& ring,
    const std::vector<RowSeat>& seats,
    double gap,
    double grow
) {
    using namespace Clipper2Lib;
    const double size = extent(ring);
    const double scale = gridOf(ring, seats);
    const double close = 0.5 * gap + 0.01 * size;
    const double arc = 0.002 * size * scale;
    Paths64 whole = Union(copiesAt(ring, seats, scale), FillRule::NonZero);
    Paths64 closed = InflatePaths(
        InflatePaths(
            whole,
            close * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            arc
        ),
        -close * scale,
        JoinType::Round,
        EndType::Polygon,
        2.0,
        arc
    );
    whole.insert(whole.end(), closed.begin(), closed.end());
    whole = Union(whole, FillRule::NonZero);

    if (grow > 0)
        whole = InflatePaths(
            whole,
            grow * scale,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            arc
        );

    std::vector<std::vector<double>> out;

    for (const Path64& p : whole) {
        if (Area(p) <= 0)
            continue;

        std::vector<nest::Point> points;

        for (const Point64& c : p)
            points.emplace_back(c.x / scale, c.y / scale);

        out.emplace_back();

        for (const nest::Point& c : nest::outersimplify::simplify(points, 0.002 * size)) {
            out.back().push_back(c.x);
            out.back().push_back(c.y);
        }
    }

    return out;
}

} // namespace on_core
