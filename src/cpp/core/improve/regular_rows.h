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

/// A copy: x' = R(angle) x + (x, y), radians.
struct RowSeat {
    double angle;
    double x;
    double y;
};

/// Rows of parts on a sheet.
struct RowLayout {
    /// From left to right; the box of all of them stands at 0, 0 or above.
    std::vector<RowSeat> seats;
    double length = 0; // how far they reach along the length (upwards: the height) of the rectangle
    double density = 0; // share of the plane the repeat fills
};

/// Whether rows are worth a try: many copies of a part that is no rectangle and that cover much of
/// a sheet, or of what is used of a single one. used: sheets in use, the last one up to a straight
/// cut.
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

/// Finds the densest regular rows of one part.
class RegularRows {
public:
    /// ring: x,y without holes. rotations: the part turns by steps of 360 / rotations; any_angle:
    /// by any angle as well.
    RegularRows(
        const std::vector<double>& ring,
        int rotations,
        bool any_angle,
        double gap
    )
        : rotations_(std::max(1, rotations)), any_(any_angle), gap_(std::max(0.0, gap)) {
        using namespace Clipper2Lib;
        size_ = diagonal(ring);

        if (!(size_ > 0))
            return;

        const double scale = 1e8 / (size_ + gap_);
        shape_ = few_points(grown(ring, scale));

        if (shape_.empty())
            return;

        Path64 a;
        Path64 minus; // the part turned by half is minus the part

        for (const nest::Point& p : shape_) {
            a.emplace_back(std::llround(p.x * scale), std::llround(p.y * scale));
            minus.emplace_back(-a.back().x, -a.back().y);
        }

        ok_ = sum(a,
                  minus,
                  scale,
                  same_) &&
              sum(a,
                  a,
                  scale,
                  other_);
        eps_ = 1e-6 * size_;
    }

    bool ok() const {
        return ok_;
    }

    /// The best layout of at most `count` copies on length x height: all of them on the least
    /// length, or as many as fit. upwards: on the least height.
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
        const Rectangle on{length + 2 * grow,
            height + 2 * grow,
            count,
            upwards};

        for (const Repeat& r : pool_)
            for (double turn : turns_of(r, any_))
                place(
                    r,
                    turn,
                    on,
                    best
                );

        for (RowSeat& s : best.seats) {
            s.x -= grow;
            s.y -= grow;
        }

        best.length = std::max(0.0, best.length - 2 * grow);

        return best;
    }

    /// The same on a sheet of any shape: rings, the outline first, then its holes; `edge` is the
    /// distance to all of them. The seats are in the coordinates of the rings. The repeat is laid
    /// over the sheet and the copies that fit stay.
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

        // with a smaller edge: half the gap
        Region region(*this, sheet, std::max(0.0, edge - 0.5 * gap_));

        for (Laid& l : best_laid(region, count, upwards)) {
            move_closer(
                l,
                region,
                count,
                upwards
            );

            if (!more(l.score, {best.seats.size(), best.length}))
                continue;

            region.lay(
                l,
                l.at,
                count,
                upwards
            );
            best.seats.clear();

            for (size_t k = 0; k < l.score.taken; k++)
                best.seats.push_back(seats_[k].second);

            best.length = l.score.reach;
            best.density = area_ / l.r->cell;
        }

        return best;
    }

private:
    static constexpr size_t kStraight = 60;
    static constexpr size_t kMore = 200;
    static constexpr int kShifts = 24; // places along a row where the next one is tried first
    static constexpr double kPi = 3.14159265358979323846;

    struct Vec {
        double x;
        double y;
    };

    /// A segment with material on its left.
    struct Line {
        double x0;
        double y0;
        double x1;
        double y1;
    };

    /// One part, or a part and a turned one at q.
    struct Cell {
        Vec q;
        bool pair;
        std::vector<Line> lines; // the borders around which another cell may not lie

        int parts() const {
            if (pair)
                return 2;

            return 1;
        }
    };

    /// A regular repeat: two steps, and the turned part at q for pairs.
    struct Repeat {
        Vec v;
        Vec w;
        Vec q;
        bool pair;
        double cell; // area per part
    };

    /// A repeat with its places along the borders.
    struct Found {
        Repeat repeat;
        double q; // places along the borders
        double v;
    };

    struct Score {
        size_t taken = 0;
        double reach = 0;
    };

    /// A repeat on a sheet, one copy at `at`.
    struct Laid {
        const Repeat* r;
        double turn;
        Vec v;
        Vec w;
        Vec at;
        Score score;
    };

    /// A rectangle to be filled.
    struct Rectangle {
        double length;
        double height;
        int count;
        bool upwards;
    };

    static double cross(const Vec& a, const Vec& b) {
        return a.x * b.y - a.y * b.x;
    }

    static double length_of(const Line& l) {
        return std::hypot(l.x1 - l.x0, l.y1 - l.y0);
    }

    static Vec turned(const Vec& p, double a) {
        return {std::cos(a) * p.x - std::sin(a) * p.y, std::sin(a) * p.x + std::cos(a) * p.y};
    }

    /// The shortest steps of the same repeat.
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

    // ---- the part -------------------------------------------------------------------------------

    /// Of the box around a ring; 0 when it is no outline.
    static double diagonal(const std::vector<double>& ring) {
        if (ring.size() < 6)
            return 0;

        double x0 = ring[0];
        double x1 = x0;
        double y0 = ring[1];
        double y1 = y0;

        for (size_t k = 2; k + 1 < ring.size(); k += 2) {
            x0 = std::min(x0, ring[k]);
            x1 = std::max(x1, ring[k]);
            y0 = std::min(y0, ring[k + 1]);
            y1 = std::max(y1, ring[k + 1]);
        }

        return std::hypot(x1 - x0, y1 - y0);
    }

    /// The part grown by half the distance, by what the chords of a round corner cut off (2000),
    /// and by a little more than the tolerance of the tests. Sets its area as drawn.
    std::vector<nest::Point> grown(const std::vector<double>& ring, double scale) {
        using namespace Clipper2Lib;
        Path64 drawn;

        for (size_t k = 0; k + 1 < ring.size(); k += 2)
            drawn.emplace_back(std::llround(ring[k] * scale), std::llround(ring[k + 1] * scale));

        if (Area(drawn) < 0)
            std::reverse(drawn.begin(), drawn.end());

        area_ = Area(drawn) / (scale * scale);
        double by = 200;

        if (gap_ > 0)
            by = 0.5 * gap_ * scale + 2200;

        const Paths64 pieces = InflatePaths(
            {drawn},
            by,
            JoinType::Round,
            EndType::Polygon,
            2.0,
            2000
        );
        const Path64* outer = nullptr;

        for (const Path64& p : pieces)
            if (!outer || Area(p) > Area(*outer))
                outer = &p;

        std::vector<nest::Point> out;

        if (outer)
            for (const Point64& p : *outer)
                out.emplace_back(p.x / scale, p.y / scale);

        return out;
    }

    /// At most about 60 points, never smaller than the part.
    std::vector<nest::Point> few_points(const std::vector<nest::Point>& ring) const {
        if (ring.empty())
            return {};

        double tol = 0.001 * size_;
        std::vector<nest::Point> few = nest::outersimplify::simplify(ring, tol);

        while (few.size() > 60 && tol <= 0.007 * size_) {
            tol *= 2;
            few = nest::outersimplify::simplify(ring, tol);
        }

        return few;
    }

    /// The border of the places at which two parts overlap; false when it cannot be computed.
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

    // ---- a sheet of any shape -------------------------------------------------------------------

    /// The sheet, and where on it a copy may stand at each angle.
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

        /// Lays the repeat with one copy at `at` and leaves the copies that fit in seats_, sorted:
        /// how many of them count, at most `count`, and how far those reach.
        Score lay(
            const Laid& l,
            const Vec& at,
            int count,
            bool upwards
        ) {
            std::vector<std::pair<double, RowSeat>>& seats = rows_.seats_;
            seats.clear();

            for (int k = 0; k < (l.r->pair ? 2 : 1); k++)
                if (!add_copies(
                        l,
                        k,
                        at,
                        upwards
                    ))
                    return {};

            const size_t take = std::min<size_t>(count, seats.size());

            if (take == 0)
                return {};

            std::sort(seats.begin(), seats.end(), [](const auto& a, const auto& b) {
                return a.first < b.first;
            });

            return {take, seats[take - 1].first};
        }

    private:
        /// Where one part may lie on the sheet at one angle.
        struct Places {
            std::vector<Line> lines; // borders of the places
            double along = 0;        // reach of the part from its place
            double up = 0;
        };

        /// Part k of the cell in every row; false when there are far too many.
        bool add_copies(
            const Laid& l,
            int k,
            const Vec& at,
            bool upwards
        ) {
            const double angle = l.turn + k * kPi;
            const Places& p = places(angle);

            if (p.lines.empty())
                return true;

            const double len = std::hypot(l.v.x, l.v.y);
            const Vec u{l.v.x / len, l.v.y / len};
            const double high = std::fabs(cross(l.v, l.w)) / len;
            Vec q{0, 0};

            if (k)
                q = turned(l.r->q, l.turn);

            const Vec o{at.x + q.x, at.y + q.y};
            const auto [lo, hi] = heights(
                p,
                o,
                u,
                cross(l.v, l.w) > 0
            );

            if (!((hi - lo) / high < 2000))
                return false;

            for (int j = static_cast<int>(std::ceil(lo / high - 1e-9)); j <= hi / high + 1e-9;
                j++) {
                const Vec row{o.x + j * l.w.x, o.y + j * l.w.y};
                cut_row(p, row, u);

                for (size_t c = 0; c + 1 < cuts_.size(); c += 2) {
                    const double a = cuts_[c] / len - 1e-9;
                    const double b = cuts_[c + 1] / len + 1e-9;

                    if (!(b - a < 5000))
                        return false;

                    for (int i = static_cast<int>(std::ceil(a)); i <= b; i++) {
                        const Vec t{row.x + i * l.v.x, row.y + i * l.v.y};
                        double reach = t.x + p.along;

                        if (upwards)
                            reach = t.y + p.up;

                        rows_.seats_.push_back({reach, {angle, t.x, t.y}});
                    }
                }
            }

            return true;
        }

        /// Between which heights over the line through o along u the places lie.
        static std::pair<double, double> heights(
            const Places& p,
            const Vec& o,
            const Vec& u,
            bool upwards
        ) {
            const double from = o.y * u.x - o.x * u.y;
            double lo = 1e300;
            double hi = -1e300;

            for (const Line& l : p.lines) {
                double h = l.y0 * u.x - l.x0 * u.y - from;

                if (!upwards)
                    h = -h;

                lo = std::min(lo, h);
                hi = std::max(hi, h);
            }

            return {lo, hi};
        }

        /// Where the line through `at` along u enters and leaves the places, into cuts_.
        void cut_row(const Places& p, const Vec& at, const Vec& u) {
            cuts_.clear();

            for (const Line& l : p.lines) {
                const double h0 = (l.y0 - at.y) * u.x - (l.x0 - at.x) * u.y;
                const double h1 = (l.y1 - at.y) * u.x - (l.x1 - at.x) * u.y;

                if ((h0 > 0) == (h1 > 0))
                    continue;

                const double f = h0 / (h0 - h1);
                cuts_.push_back(
                    (l.x0 + f * (l.x1 - l.x0) - at.x) * u.x +
                    (l.y0 + f * (l.y1 - l.y0) - at.y) * u.y
                );
            }

            std::sort(cuts_.begin(), cuts_.end());
        }

        /// An outline with many points, as a finely drawn round sheet has them, with about 100:
        /// never larger, a hole never smaller. The work grows with the points: 30 s for one filling
        /// at 1000 points, 0.2 s at 72.
        Clipper2Lib::Path64 fewer(Clipper2Lib::Path64 ring, bool hole) const {
            using namespace Clipper2Lib;
            const double most = 6e-3 * rows_.size_ * scale_;

            for (double tol = 2e-4 * rows_.size_ * scale_; ring.size() > 100 && tol < most;
                tol *= 2) {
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

        /// The places for an angle; each angle is computed once.
        const Places& places(double angle) {
            using namespace Clipper2Lib;
            const long long key = std::llround(std::remainder(angle, 2 * kPi) * 1e9);
            const auto known = places_.find(key);

            if (known != places_.end())
                return known->second;

            Places& out = places_[key];
            Path64 back; // the part turned, with its sign changed
            out.along = out.up = -1e300;

            for (const nest::Point& p : rows_.shape_) {
                const Vec c = turned({p.x, p.y}, angle);
                out.along = std::max(out.along, c.x);
                out.up = std::max(out.up, c.y);
                back.emplace_back(-std::llround(c.x * scale_), -std::llround(c.y * scale_));
            }

            const Point64 first = back[0];

            if (Area(back) < 0)
                std::reverse(back.begin(), back.end());

            for (const Path64& p : free_places(back, first))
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

        /// Where the part may stand: its first point lies on the sheet, its border crosses no
        /// border, and it covers no hole.
        Clipper2Lib::Paths64 free_places(
            const Clipper2Lib::Path64& back, const Clipper2Lib::Point64& first
        ) const {
            using namespace Clipper2Lib;
            Paths64 free;
            Paths64 taken;
            std::vector<Paths64> covered; // by each hole; they have pockets, so one after another

            for (const Path64& p : outer_) {
                free.push_back(TranslatePath(p, first.x, first.y));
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
                taken.push_back(TranslatePath(p, first.x, first.y));
                // a hole that lies inside the part
                taken.push_back(TranslatePath(back, p[0].x, p[0].y));
            }

            free = Difference(free, Union(taken, FillRule::NonZero), FillRule::NonZero);

            for (const Paths64& p : covered)
                free = Difference(free, p, FillRule::NonZero);

            return free;
        }

        const RegularRows& rows_;
        Clipper2Lib::Paths64 outer_;
        Clipper2Lib::Paths64 holes_;
        double scale_ = 1;
        std::map<long long, Places> places_;
        std::vector<double> cuts_;
    };

    /// More copies, or as many on less length.
    bool more(const Score& a, const Score& b) const {
        if (a.taken != b.taken)
            return a.taken > b.taken;

        return a.taken > 0 && a.reach < b.reach - 1e-9 * size_;
    }

    /// The turns a repeat may have; along_edges: also those that lay one of its steps along an
    /// edge.
    std::vector<double> turns_of(const Repeat& r, bool along_edges) const {
        const int steps = std::min(rotations_, 24);
        std::vector<double> turns;

        for (int k = 0; k < steps; k++) {
            const double a =
                2 * kPi * (static_cast<long long>(k) * rotations_ / steps) / rotations_;

            if (!r.pair || a < kPi - 1e-9)
                turns.push_back(a);
        }

        if (along_edges)
            for (const Vec& s : {r.v, r.w})
                for (double to : {0.0,
                         0.5 * kPi,
                         kPi,
                         1.5 * kPi})
                    turns.push_back(to - std::atan2(s.y, s.x));

        return turns;
    }

    /// Lays the repeat with one copy at a place and keeps it if it is better.
    void try_at(
        Laid& l,
        const Vec& at,
        Region& region,
        int count,
        bool upwards
    ) const {
        const Score score = region.lay(
            l,
            at,
            count,
            upwards
        );

        if (more(score, l.score)) {
            l.at = at;
            l.score = score;
        }
    }

    /// The 80 densest repeats at every turn and nine places each: the 16 best.
    std::vector<Laid> best_laid(Region& region, int count, bool upwards) const {
        std::vector<const Repeat*> tried;

        for (const Repeat& r : pool_)
            tried.push_back(&r);

        std::stable_sort(tried.begin(), tried.end(), [](const Repeat* a, const Repeat* b) {
            return a->cell < b->cell;
        });

        if (tried.size() > 80)
            tried.resize(80);

        std::vector<Laid> laid;

        for (size_t k = 0; k < tried.size(); k++)
            for (double turn : turns_of(*tried[k], any_ && k < 12)) {
                Laid l{tried[k],
                    turn,
                    turned(tried[k]->v, turn),
                    turned(tried[k]->w, turn), {0, 0}, {}};
                shorten(l.v, l.w);

                for (int i = 0; i < 9; i++) {
                    const Vec at{
                        (i / 3 * l.v.x + i % 3 * l.w.x) / 3, (i / 3 * l.v.y + i % 3 * l.w.y) / 3};
                    try_at(
                        l,
                        at,
                        region,
                        count,
                        upwards
                    );
                }

                if (l.score.taken > 0)
                    laid.push_back(l);
            }

        std::stable_sort(laid.begin(), laid.end(), [&](const Laid& a, const Laid& b) {
            return more(a.score, b.score);
        });

        if (laid.size() > 16)
            laid.resize(16);

        return laid;
    }

    /// In smaller and smaller steps, as long as it gets better.
    void move_closer(
        Laid& l,
        Region& region,
        int count,
        bool upwards
    ) const {
        for (double step = 0.25; step > 0.003; step *= 0.5)
            for (int move = 0; move < 9; move++) {
                const double dv = step * (move / 3 - 1);
                const double dw = step * (move % 3 - 1);
                const Vec at{l.at.x + dv * l.v.x + dw * l.w.x, l.at.y + dv * l.v.y + dw * l.w.y};
                try_at(
                    l,
                    at,
                    region,
                    count,
                    upwards
                );
            }
    }

    // ---- which repeats are free -----------------------------------------------------------------

    /// T lies deeper than the tolerance inside the polygon.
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

    /// The cell moved by t meets the cell. t and -t give the same answer.
    bool meets(const Vec& t, const Cell& c) const {
        return inside(same_, t.x, t.y) || (c.pair && (inside(other_, c.q.x + t.x, c.q.y + t.y) ||
                                                         inside(other_, c.q.x - t.x, c.q.y - t.y)));
    }

    /// True when no two copies of the repeat overlap.
    bool valid(const Cell& c, Vec v, Vec w) const {
        // the shortest steps of the same repeat, then every multiple within reach
        shorten(v, w);
        double reach = 2.2 * size_ + 2 * gap_;

        if (c.pair)
            reach += std::hypot(c.q.x, c.q.y);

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
                if ((n > 0 || m > 0) && meets({m * v.x + n * w.x, m * v.y + n * w.y}, c))
                    return false;
        }

        return true;
    }

    /// One part, or a pair with the second one at place t along the border.
    Cell cell_at(bool pair, double t) const {
        Cell c{{0, 0}, pair, same_};

        if (!pair)
            return c;

        c.q = along(other_, t);

        for (const Line& l : other_)
            c.lines.push_back(
                {l.x0 - c.q.x,
                    l.y0 - c.q.y,
                    l.x1 - c.q.x,
                    l.y1 - c.q.y}
            );

        for (const Line& l : other_)
            c.lines.push_back(
                {c.q.x - l.x0,
                    c.q.y - l.y0,
                    c.q.x - l.x1,
                    c.q.y - l.y1}
            );

        return c;
    }

    /// n places along a row.
    struct Shifts {
        double from;
        double width;
        int n;
    };

    struct Row { // the row above: its step, and the shift along the row
        Vec w;
        double at;
    };

    struct Crossing {
        double height;
        int sign;
    };

    /// The lowest valid row above the row with step v, below `limit`. Along each shift the borders
    /// are crossed one after another; where as many were left as entered the row is free.
    bool lowest(
        const Cell& c,
        const Vec& v,
        const Shifts& shifts,
        double limit,
        Row& row
    ) const {
        const double len = std::hypot(v.x, v.y);
        const double ux = v.x / len;
        const double uy = v.y / len;
        const double floor = 0.999 * c.parts() * area_ / len;
        std::vector<std::vector<Crossing>> hits = crossings(c, v, shifts);
        std::vector<std::pair<double, int>> order; // height, shift

        for (int j = 0; j < shifts.n; j++)
            for (double height : free_heights(hits[j], floor, limit))
                order.emplace_back(height, j);

        std::sort(order.begin(), order.end());

        if (order.size() > 24)
            order.resize(24);

        for (const auto& [height, j] : order) {
            const double a = shifts.from + j * (shifts.width / shifts.n);
            const Vec up{a * ux - height * uy, a * uy + height * ux};

            if (!valid(c, v, up))
                continue;

            row = {up, a};

            return true;
        }

        return false;
    }

    /// Per shift: the borders over the row, repeated along it.
    static std::vector<std::vector<Crossing>> crossings(
        const Cell& c, const Vec& v, const Shifts& shifts
    ) {
        const double len = std::hypot(v.x, v.y);
        const double ux = v.x / len;
        const double uy = v.y / len;
        const double step = shifts.width / shifts.n;
        std::vector<std::vector<Crossing>> hits(shifts.n);

        for (const Line& l : c.lines) {
            double a0 = l.x0 * ux + l.y0 * uy - shifts.from;
            double a1 = l.x1 * ux + l.y1 * uy - shifts.from;
            double h0 = l.y0 * ux - l.x0 * uy;
            double h1 = l.y1 * ux - l.x1 * uy;

            if (std::max(h0, h1) <= 0 || a0 == a1)
                continue;

            int sign = 1;

            if (a1 < a0) {
                sign = -1;
                std::swap(a0, a1);
                std::swap(h0, h1);
            }

            for (long long k = std::llround(std::floor(a0 / len)); k * len < a1; k++)
                for (int j = std::max(0, static_cast<int>(std::ceil((a0 - k * len) / step)));
                    j < shifts.n && k * len + j * step < a1; j++)
                    hits[j].push_back(
                        {h0 + (h1 - h0) * (k * len + j * step - a0) / (a1 - a0), sign}
                    );
        }

        return hits;
    }

    /// The free heights above the floor, from the crossings of a line with the borders.
    static std::vector<double> free_heights(std::vector<Crossing>& h, double floor, double limit) {
        std::sort(h.begin(), h.end(), [](const Crossing& a, const Crossing& b) {
            return a.height > b.height;
        });
        std::vector<double> out;
        int depth = 0; // from above: free, then down to the first border and on
        double top = std::numeric_limits<double>::infinity();

        for (const Crossing& c : h) {
            if (depth == 0 && c.height < limit && c.height >= floor && c.height < top)
                out.push_back(c.height);

            if (c.height < floor)
                break;

            depth -= c.sign;
            top = c.height;
        }

        return out;
    }

    /// The point at length t of the lines, counted in lines.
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

    /// Places along a border, by its length, with every corner as well. In units of along().
    static std::vector<double> samples(const std::vector<Line>& lines, int count) {
        double total = 0;
        double walked = 0;

        for (const Line& l : lines)
            total += length_of(l);

        std::vector<double> out;

        for (size_t k = 0; k < lines.size(); k++) {
            const double len = length_of(lines[k]);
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

    /// The densest repeat with step v; limit: the area of a cell it must stay below.
    bool repeat(
        const Cell& c,
        const Vec& v,
        double limit,
        Repeat& out
    ) const {
        const double len = std::hypot(v.x, v.y);

        if (!(len > 0.05 * size_))
            return false;

        for (int k = 1; k <= 3; k++)
            if (meets({k * v.x, k * v.y}, c))
                return false;

        Row row{};

        if (!lowest(
                c,
                v, {0, len, kShifts},
                limit / len,
                row
            ))
            return false;

        for (double wide = 2 * len / kShifts; wide > 1e-3 * len; wide /= 6)
            lowest(
                c,
                v, {row.at - 0.5 * wide, wide, 12},
                std::fabs(cross(v, row.w)) / len,
                row
            );

        out = {v,
            row.w,
            c.q,
            c.pair,
            std::fabs(cross(v, row.w)) / c.parts()};

        return true;
    }

    // ---- the search for repeats -----------------------------------------------------------------
    void search() {
        search_kind(false);

        if (rotations_ % 2 == 0 || any_)
            search_kind(true);
    }

    /// Searches the densest repeats of single parts or of pairs.
    void search_kind(bool pair) {
        std::vector<Repeat> straight;
        std::vector<Found> found = all_repeats(pair, straight);
        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) {
            return a.repeat.cell < b.repeat.cell;
        });

        for (const Found& f : best_ones(found))
            pool_.push_back(refined(f));

        std::sort(straight.begin(), straight.end(), [](const Repeat& a, const Repeat& b) {
            return a.cell < b.cell;
        });

        for (size_t k = 0; k < std::min(kStraight, straight.size()); k++)
            pool_.push_back(straight[k]);

        size_t added = 0;

        for (size_t k = 0; k < found.size() && added < kMore; k++) {
            const Repeat& f = found[k].repeat;

            if (std::any_of(pool_.begin(), pool_.end(), [&](const Repeat& c) {
                    return c.pair == f.pair && alike(c, f);
                }))
                continue;

            pool_.push_back(f);
            added++;
        }
    }

    bool alike(const Repeat& a, const Repeat& b) const {
        return std::hypot(a.v.x - b.v.x, a.v.y - b.v.y) + std::hypot(a.q.x - b.q.x, a.q.y - b.q.y) <
               0.05 * size_;
    }

    /// For every place of the second part all steps along the borders; straight: rows along the
    /// edges of the sheet.
    std::vector<Found> all_repeats(bool pair, std::vector<Repeat>& straight) const {
        std::vector<Found> found;
        std::vector<double> places{0.0};
        int count = 160;

        if (pair) {
            places = samples(other_, 40);
            count = 60;
        }

        double best = std::numeric_limits<double>::infinity();
        const int turns = std::max(2, std::min(rotations_, 8));

        for (double t : places) {
            const Cell c = cell_at(pair, t);
            Repeat r;

            for (double s : samples(c.lines, count)) {
                const Vec v = along(c.lines, s);

                if (v.y < 0)
                    continue; // v and -v give the same row

                if (!repeat(
                        c,
                        v,
                        1.4 * best * c.parts(),
                        r
                    ))
                    continue;

                best = std::min(best, r.cell);
                found.push_back({r, t, s});
            }

            for (int k = 0; k < turns; k++) {
                Vec v{};

                if (first_free(c.lines, kPi * k / turns, v) && repeat(
                                                                   c,
                                                                   v,
                                                                   1.5 * best * c.parts(),
                                                                   r
                                                               ))
                    straight.push_back(r);
            }
        }

        return found;
    }

    /// The first ones, not all from the same place.
    std::vector<Found> best_ones(const std::vector<Found>& found) const {
        std::vector<Found> chosen;

        for (const Found& f : found) {
            if (chosen.size() >= 12)
                break;

            if (std::none_of(chosen.begin(), chosen.end(), [&](const Found& c) {
                    return alike(c.repeat, f.repeat);
                }))
                chosen.push_back(f);
        }

        return chosen;
    }

    /// Moved along the borders in smaller and smaller steps.
    Repeat refined(Found f) const {
        for (double step = 0.5; step > 0.002; step *= 0.5) {
            try_moved(f, 0, -step);
            try_moved(f, 0, step);

            if (f.repeat.pair) {
                try_moved(f, -step, 0);
                try_moved(f, step, 0);
            }
        }

        return f.repeat;
    }

    /// Tries a repeat beside the one found.
    void try_moved(Found& f, double dq, double dv) const {
        const Cell c = cell_at(f.repeat.pair, f.q + dq);
        Repeat better;

        if (repeat(
                c,
                along(c.lines, f.v + dv),
                f.repeat.cell * c.parts() * (1 - 1e-9),
                better
            ))
            f = {better, f.q + dq, f.v + dv};
    }

    /// The shortest free step in one direction.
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

    // ---- on a rectangle -------------------------------------------------------------------------
    struct Member { // a part of the cell and its box
        Vec at;
        double angle;
        double x0 = 1e300;
        double y0 = 1e300;
        double x1 = -1e300;
        double y1 = -1e300;
    };

    /// The copies of a repeat that can lie on the rectangle.
    struct Grid {
        Vec v;
        Vec w;
        int far_v; // multiples that can lie on the rectangle
        int far_w;
        double slack;
    };

    /// One copy stands at the left edge, one at the lower edge: every such choice is a layout.
    void place(
        const Repeat& r,
        double turn,
        const Rectangle& on,
        RowLayout& best
    ) const {
        const std::vector<Member> members = members_of(r, turn, on);
        Grid g;

        if (members.empty() || !make_grid(
                                   r,
                                   turn,
                                   on,
                                   g
                               ))
            return;

        std::vector<double> tried;
        const int near = 6;

        for (const Member& left : members)
            for (const Member& low : members)
                for (int m = -near; m <= near; m++)
                    for (int n = -near; n <= near; n++) {
                        // (m, n) of `low` stands on the lower edge, (0, 0) of `left` at the left
                        // edge
                        const Vec o{-left.x0, -(low.y0 + m * g.v.y + n * g.w.y)};
                        const double lx = low.x0 + m * g.v.x + n * g.w.x + o.x;

                        if (lx < -g.slack || lx > on.length || left.y0 + o.y < -g.slack ||
                            left.y1 + o.y > on.height + g.slack)
                            continue;

                        const double key = o.x * 1.7 + o.y;

                        if (std::any_of(tried.begin(), tried.end(), [&](double k) {
                                return std::fabs(k - key) < 1e-6 * size_;
                            }))
                            continue;

                        tried.push_back(key);

                        if (tried.size() > 60)
                            return;

                        lay_on(
                            on,
                            members,
                            g,
                            o
                        );
                        keep_better(on.count, area_ / r.cell, best);
                    }
    }

    /// Empty when one is larger than the rectangle.
    std::vector<Member> members_of(const Repeat& r, double turn, const Rectangle& on) const {
        std::vector<Member> members;

        for (int k = 0; k < (r.pair ? 2 : 1); k++) {
            Member m;
            m.at = Vec{0, 0};
            m.angle = turn + k * kPi;

            if (k)
                m.at = turned(r.q, turn);

            for (const nest::Point& p : shape_) {
                const Vec c = turned({p.x, p.y}, m.angle);
                m.x0 = std::min(m.x0, c.x + m.at.x);
                m.x1 = std::max(m.x1, c.x + m.at.x);
                m.y0 = std::min(m.y0, c.y + m.at.y);
                m.y1 = std::max(m.y1, c.y + m.at.y);
            }

            if (m.x1 - m.x0 > on.length || m.y1 - m.y0 > on.height)
                return {};

            members.push_back(m);
        }

        return members;
    }

    /// False when far too many copies would have to be looked at.
    bool make_grid(
        const Repeat& r,
        double turn,
        const Rectangle& on,
        Grid& g
    ) const {
        g.v = turned(r.v, turn);
        g.w = turned(r.w, turn);
        shorten(g.v, g.w);
        const double cell = std::fabs(cross(g.v, g.w));
        const double room = std::hypot(on.length, on.height) + std::hypot(r.q.x, r.q.y) + size_;
        const double most_v = room * std::hypot(g.w.x, g.w.y) / cell + 1;
        const double most_w = room * std::hypot(g.v.x, g.v.y) / cell + 1;

        if (!(most_v * most_w < 2e5))
            return false;

        g.far_v = static_cast<int>(most_v);
        g.far_w = static_cast<int>(most_w);
        g.slack = 1e-9 * (on.length + on.height);

        return true;
    }

    /// All copies on the rectangle, the grid moved by o, into seats_.
    void lay_on(
        const Rectangle& on,
        const std::vector<Member>& members,
        const Grid& g,
        const Vec& o
    ) const {
        seats_.clear();

        for (const Member& c : members)
            for (int j = -g.far_w; j <= g.far_w; j++) {
                std::pair<double, double> of_v(-g.far_v, g.far_v);
                clip(
                    c.x0 + o.x + j * g.w.x,
                    g.v.x,
                    -g.slack,
                    on.length - (c.x1 - c.x0) + g.slack,
                    of_v
                );
                clip(
                    c.y0 + o.y + j * g.w.y,
                    g.v.y,
                    -g.slack,
                    on.height - (c.y1 - c.y0) + g.slack,
                    of_v
                );

                if (of_v.first > of_v.second)
                    continue; // with a v nearly along an edge it can be beyond the range of int

                for (int i = static_cast<int>(std::ceil(of_v.first)); i <= of_v.second; i++) {
                    const double dx = i * g.v.x + j * g.w.x + o.x;
                    const double dy = i * g.v.y + j * g.w.y + o.y;
                    double reach = c.x1 + dx;

                    if (on.upwards)
                        reach = c.y1 + dy;

                    seats_.push_back({reach, {c.angle, c.at.x + dx, c.at.y + dy}});
                }
            }
    }

    /// Limits the multiples of a step `by` from `at` to those between least and most.
    void clip(
        double at,
        double by,
        double least,
        double most,
        std::pair<double, double>& range
    ) const {
        if (std::fabs(by) < 1e-12 * size_) {
            if (at < least || at > most)
                range.second = range.first - 1;

            return;
        }

        double a = (least - at) / by;
        double b = (most - at) / by;

        if (a > b)
            std::swap(a, b);

        range.first = std::max(range.first, a);
        range.second = std::min(range.second, b);
    }

    /// Takes the copies in seats_ that reach least when they are more or reach less than the best.
    void keep_better(int count, double density, RowLayout& best) const {
        const auto less = [](const auto& a, const auto& b) {
            return a.first < b.first;
        };
        const size_t take = std::min<size_t>(count, seats_.size());

        if (take == 0 || take < best.seats.size())
            return;

        std::nth_element(
            seats_.begin(),
            seats_.begin() + (take - 1),
            seats_.end(),
            less
        );
        const double reach = seats_[take - 1].first;

        if (take == best.seats.size() && reach >= best.length - 1e-9 * size_)
            return;

        std::sort(seats_.begin(), seats_.begin() + take, less);
        best.seats.clear();

        for (size_t k = 0; k < take; k++)
            best.seats.push_back(seats_[k].second);

        best.length = reach;
        best.density = density;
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
    mutable std::vector<std::pair<double, RowSeat>> seats_;
};

/// The largest distance from the first point of a ring.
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

/// The parts of a row on the grid of Clipper2.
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

/// The copies as holes of their sheet, `grow` larger. Slits between them that are narrow against
/// the part are closed.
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
