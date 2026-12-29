#include "drawing.h"

#include <array>
#include <map>
#include <set>

#include "drawing_chains.h"
#include "drawing_lines.h"
#include "drawing_notes.h"

namespace on_core {
namespace {

using namespace drawing_lines;

/// Turns loose lines of a drawing into closed outlines, holes and engravings.
class Repair {
public:
    Repair(double tolerance, double gap, bool keep_notes)
        : tol_(tolerance), gap_(std::max(gap, tolerance)), keep_(keep_notes) {
    }

    /// All steps, from the loose pieces to the sorted chains.
    Drawing run(const std::vector<DrawingPiece>& input) {
        std::map<int, std::vector<int>> whole;
        std::vector<int> loose;

        for (const DrawingPiece& p : input) {
            if (p.points.size() < 2 || length(p.points) <= tol_)
                continue;

            const int i = static_cast<int>(out_.pieces.size());
            out_.pieces.push_back(p);

            if (p.closed_curve >= 0)
                whole[p.closed_curve].push_back(i);
            else if (dist(p.points.front(), p.points.back()) <= tol_)
                whole[-1 - i].push_back(i);
            else
                loose.push_back(i);
        }

        for (const std::pair<const int, std::vector<int>>& w : whole)
            add_loop(w.second);

        drop_doubles(loose);
        drop_covered(loose);
        merge(loose);
        split(loose);
        drop_covered(loose);
        join_ends(loose);
        trace(loose);
        find_crossings();
        sort();

        return std::move(out_);
    }

private:
    const std::vector<Pt>& at(int piece) const {
        return out_.pieces[piece < 0 ? ~piece : piece].points;
    }

    void mark(int kind, Pt p) {
        out_.marks.push_back({kind, p});
    }

    /// The points of several pieces as one line.
    std::vector<Pt> line_of(const std::vector<int>& pieces) const {
        std::vector<Pt> line;

        for (int p : pieces) {
            std::vector<Pt> own = at(p);

            if (p < 0)
                std::reverse(own.begin(), own.end());

            line.insert(
                line.end(),
                own.begin() + (line.empty() || dist(line.back(), own.front()) > 0 ? 0 : 1),
                own.end()
            );
        }

        return line;
    }

    /// A closed chain, unless the same one is there already.
    void add_loop(const std::vector<int>& pieces) {
        std::vector<Pt> line = line_of(pieces);
        const Box own = box_of(line);
        const Box wide = box_of(line, tol_);

        for (size_t l = 0; l < loops_.size(); l++)
            if (wide.holds(loop_boxes_[l]) && box_of(loops_[l], tol_).holds(own) &&
                same(line, loops_[l])) {
                mark(MARK_DOUBLE, line[0]);
                return;
            }

        loops_.push_back(std::move(line));
        loop_boxes_.push_back(own);
        chains_.push_back(pieces);
    }

    bool on(const std::vector<Pt>& a, const std::vector<Pt>& b) const {
        for (size_t i = 0; i < a.size(); i++)
            if (away(a[i], b) > tol_ || (i > 0 && away(0.5 * (a[i] + a[i - 1]), b) > tol_))
                return false;

        return true;
    }

    bool same(const std::vector<Pt>& a, const std::vector<Pt>& b) const {
        return on(a, b) && on(b, a);
    }

    /// Loose lines that lie on a closed curve.
    void drop_doubles(std::vector<int>& loose) {
        std::vector<Box> boxes;

        for (const std::vector<Pt>& l : loops_)
            boxes.push_back(box_of(l, tol_));

        loose.erase(
            std::remove_if(
                loose.begin(), loose.end(),
                [&](int p) {
                    const Box own = box_of(at(p));
                    for (size_t l = 0; l < loops_.size(); l++)
                        if (boxes[l].holds(own) && on(at(p), loops_[l])) {
                            mark(MARK_DOUBLE, at(p)[at(p).size() / 2]);
                            return true;
                        }
                    return false;
                }
            ),
            loose.end()
        );
    }

    /// The loose pieces run by run, each run in order: pieces that follow each other where exactly
    /// two ends meet. Long runs first.
    std::vector<int> runs(const std::vector<int>& loose) const {
        std::vector<Pt> ends;

        for (int p : loose) {
            ends.push_back(at(p).front());
            ends.push_back(at(p).back());
        }

        std::vector<Box> boxes;

        for (Pt e : ends)
            boxes.push_back(box_of({e}, 0.5 * tol_));

        std::vector<int> other(ends.size(), -1);
        std::vector<int> met(ends.size(), 0);
        pairs(boxes, [&](int a, int b) {
            if (dist(ends[a], ends[b]) <= tol_) {
                met[a]++;
                met[b]++;
                other[a] = b;
                other[b] = a;
            }
        });
        const auto next = [&](int e) {
            if (met[e] == 1 && met[other[e]] == 1)
                return other[e];

            return -1;
        };
        std::vector<std::vector<int>> found;
        std::vector<char> used(loose.size(), 0);

        for (size_t i = 0; i < loose.size(); i++) {
            if (used[i])
                continue;

            int e = static_cast<int>(2 * i);

            // to the beginning of the run
            for (int back = next(e); back >= 0 && back / 2 != static_cast<int>(i); back = next(e))
                e = back ^ 1;

            std::vector<int> run;

            for (; e >= 0 && !used[e / 2]; e = next(e ^ 1)) {
                used[e / 2] = 1;
                run.push_back(loose[e / 2]);
            }

            found.push_back(run);
        }

        std::stable_sort(
            found.begin(), found.end(), [](const std::vector<int>& a, const std::vector<int>& b) {
                return a.size() > b.size();
            }
        );
        std::vector<int> out;

        for (const std::vector<int>& run : found)
            out.insert(out.end(), run.begin(), run.end());

        return out;
    }

    /// Lines that lie on several others together: the same curve drawn twice as polylines with
    /// different corners. Whole runs go, or the rest would be bits of both curves.
    void drop_covered(std::vector<int>& loose) {
        loose = runs(loose);
        std::vector<Box> boxes;

        for (int p : loose)
            boxes.push_back(box_of(at(p), tol_));

        std::vector<std::vector<Cover>> covers(loose.size());
        pairs(boxes, [&](int i, int k) {
            if (out_.pieces[loose[i]].kind == PIECE_LINE &&
                out_.pieces[loose[k]].kind == PIECE_LINE) {
                cover(
                    at(loose[i]),
                    at(loose[k]),
                    k,
                    covers[i]
                );
                cover(
                    at(loose[k]),
                    at(loose[i]),
                    i,
                    covers[k]
                );
            }
        });
        std::vector<char> gone(loose.size(), 0);
        Pt last{std::numeric_limits<double>::infinity(), 0};
        Pt along;

        for (size_t i = 0; i < loose.size(); i++) {
            const Pt a = at(loose[i])[0];
            const Pt b = at(loose[i])[1];

            if (!covered(dist(a, b), covers[i], gone))
                continue;

            gone[i] = 1;
            // One mark for a run of short lines, a new one after a corner.
            const bool ahead = dist(last, a) <= tol_;
            const bool reverse = !ahead && dist(last, b) <= tol_;
            const Pt d = (reverse ? -1 : 1) / dist(a, b) * (b - a);

            if (!(ahead || reverse) || dot(d, along) < 0.98)
                mark(MARK_DOUBLE, 0.5 * (a + b));

            if (reverse)
                last = a;
            else
                last = b;

            along = d;
        }

        drop(gone, loose);
    }

    /// A stretch of a piece that another piece covers.
    struct Cover {
        int by;
        double from;
        double to;
    };

    /// Adds the part of a line that another one, number `by`, lies on.
    void cover(
        const std::vector<Pt>& line,
        const std::vector<Pt>& other,
        int by,
        std::vector<Cover>& covers
    ) const {
        const Pt a = line[0];
        const Pt b = line[1];
        const Pt p = other[0];
        const Pt q = other[1];
        const Pt d = (1 / dist(a, b)) * (b - a);
        const double u = dot(p - a, d);
        const double v = dot(q - a, d);
        const double from = std::max(0.0, std::min(u, v));
        const double to = std::min(dist(a, b), std::max(u, v));

        if (to <= from)
            return;

        for (double t : {from, to})
            if (std::fabs(cross(d, p + ((t - u) / (v - u)) * (q - p) - a)) > tol_)
                return;

        covers.push_back({by, from, to});
    }

    /// Whether the lines that are not gone cover most of a line of this length, up to its end.
    bool covered(double whole, std::vector<Cover>& c, const std::vector<char>& gone) const {
        c.erase(
            std::remove_if(
                c.begin(), c.end(),
                [&](const Cover& x) {
                    return gone[x.by];
                }
            ),
            c.end()
        );

        if (c.empty())
            return false;

        std::sort(c.begin(), c.end(), [](const Cover& x, const Cover& y) {
            if (x.from != y.from)
                return x.from < y.from;

            return x.by < y.by;
        });
        double reach = 0;
        double open = 0;

        for (const Cover& x : c) {
            if (x.from - reach > tol_)
                break;

            open += std::max(0.0, x.from - reach);
            reach = std::max(reach, x.to);
        }

        return !(whole - reach > tol_ || 2 * (open + whole - reach) > whole);
    }

    static void drop(const std::vector<char>& gone, std::vector<int>& loose) {
        size_t n = 0;

        for (size_t i = 0; i < loose.size(); i++)
            if (!gone[i])
                loose[n++] = loose[i];

        loose.resize(n);
    }

    /// Lines and arcs that lie on each other become one; of equal curves one stays.
    void merge(std::vector<int>& loose) {
        for (bool again = true; again;) {
            again = false;
            std::vector<Box> boxes;

            for (int p : loose)
                boxes.push_back(box_of(at(p), tol_));

            std::vector<char> gone(loose.size(), 0);
            pairs(boxes, [&](int i, int k) {
                if (gone[i] || gone[k])
                    return;

                if (length(at(loose[i])) < length(at(loose[k])))
                    std::swap(i, k);

                DrawingPiece& a = out_.pieces[loose[i]];
                const DrawingPiece& b = out_.pieces[loose[k]];
                const Pt middle = 0.5 * (b.points.front() + b.points.back());

                if (on(b.points, a.points)) {
                    gone[k] = 1;
                    mark(
                        MARK_DOUBLE, b.kind == PIECE_LINE ? middle : b.points[b.points.size() / 2]
                    );
                    return;
                }

                std::vector<Pt> longer = united(a, b);

                if (longer.empty())
                    return;

                a.points = std::move(longer);
                a.changed = true;
                gone[k] = 1;
                again = true;
                mark(MARK_MERGED, middle);
            });
            drop(gone, loose);
        }

        loose.erase(
            std::remove_if(
                loose.begin(), loose.end(),
                [&](int p) {
                    if (dist(at(p).front(), at(p).back()) > 0 || at(p).size() < 3)
                        return false;

                    add_loop({p});
                    return true;
                }
            ),
            loose.end()
        );
    }

    /// Two lines or two arcs as one, empty where they do not lie on each other.
    std::vector<Pt> united(const DrawingPiece& a, const DrawingPiece& b) const {
        if (a.kind != b.kind || a.kind == PIECE_CURVE)
            return {};

        if (a.kind == PIECE_LINE)
            return united_lines(a.points, b.points);

        return united_arcs(circle_of(a.points), circle_of(b.points));
    }

    /// Two lines on each other as one, empty when they do not overlap.
    std::vector<Pt> united_lines(const std::vector<Pt>& a, const std::vector<Pt>& b) const {
        const Pt o = a[0];
        const Pt d = (1 / dist(a[0], a[1])) * (a[1] - o);
        const double end = dot(a[1] - o, d);
        const double u = dot(b[0] - o, d);
        const double v = dot(b[1] - o, d);
        const double both = std::min(end, std::max(u, v)) - std::max(0.0, std::min(u, v));

        if (both <= tol_ || std::fabs(cross(b[0] - o, d)) > tol_ ||
            std::fabs(cross(b[1] - o, d)) > tol_)
            return {};

        return {o + std::min({0.0, u, v}) * d, o + std::max({end, u, v}) * d};
    }

    /// Two arcs of one circle as one, empty when they do not overlap.
    std::vector<Pt> united_arcs(Circle c, const Circle& e) const {
        if (!(c.radius > 0) || dist(c.middle, e.middle) > 4 * tol_ ||
            std::fabs(c.radius - e.radius) > 4 * tol_)
            return {};

        const double slack = tol_ / c.radius;
        const double after = std::fmod(e.from - c.from + 2 * TURN, TURN);

        if (after < c.sweep - slack) {
            c.sweep = std::max(c.sweep, after + e.sweep);
        } else if (after + e.sweep > TURN + slack) {
            c.sweep = std::max(e.sweep, TURN - after + c.sweep);
            c.from = e.from;
        } else {
            return {};
        }

        c.sweep = std::min(c.sweep, TURN);

        if (c.sweep > TURN - slack)
            c.sweep = TURN;

        return points_of(c, tol_);
    }

    /// An end that touches a line or an arc between its ends divides it there.
    void split(std::vector<int>& loose) {
        std::vector<Box> boxes;

        for (int p : loose)
            boxes.push_back(box_of(at(p), tol_));

        std::vector<std::vector<Pt>> cuts(loose.size());
        std::vector<std::array<char, 2>> held(
            loose.size(), {0, 0}
        ); // ends that have another end on them
        pairs(boxes, [&](int i, int k) {
            for (int s = 0; s < 2; s++)
                for (int t = 0; t < 2; t++)
                    if (dist(
                            s ? at(loose[i]).back() : at(loose[i]).front(),
                            t ? at(loose[k]).back() : at(loose[k]).front()
                        ) <= tol_)
                        held[i][s] = held[k][t] = 1;
        });
        // A line drawn a little too long is no line that ends in the middle: join_ends shortens it.
        const auto too_long = [&](int i, Pt e) {
            return (!held[i][0] && dist(e, at(loose[i]).front()) <= gap_) ||
                   (!held[i][1] && dist(e, at(loose[i]).back()) <= gap_);
        };
        pairs(boxes, [&](int i, int k) {
            for (int turn = 0; turn < 2; turn++, std::swap(i, k)) {
                const DrawingPiece& a = out_.pieces[loose[i]];
                if (a.kind == PIECE_CURVE)
                    continue;
                for (Pt e : {at(loose[k]).front(), at(loose[k]).back()})
                    if (dist(e, a.points.front()) > tol_ && dist(e, a.points.back()) > tol_ &&
                        away(e, a.points) <= tol_ && !too_long(i, e))
                        cuts[i].push_back(e);
            }
        });

        for (size_t i = 0, n = loose.size(); i < n; i++) {
            if (cuts[i].empty())
                continue;

            const std::vector<int> parts = divide(loose[i], cuts[i]);
            loose.insert(loose.end(), parts.begin() + 1, parts.end());
        }
    }

    /// Cuts a line or an arc at these places. The parts in order, the first keeps the number of the
    /// piece.
    std::vector<int> divide(int piece, const std::vector<Pt>& cuts) {
        const DrawingPiece whole = out_.pieces[piece];
        Circle c;

        if (whole.kind == PIECE_ARC)
            c = circle_of(whole.points);
        else
            c = Circle{};

        const Pt o = whole.points[0];
        const Pt d =
            (1 / std::max(1e-300, dist(o, whole.points.back()))) * (whole.points.back() - o);
        double end;

        if (whole.kind == PIECE_ARC)
            end = c.sweep;
        else
            end = dist(o, whole.points.back());

        double least;

        if (whole.kind == PIECE_ARC)
            least = tol_ / c.radius;
        else
            least = tol_;

        std::vector<double> places{0, end};

        for (Pt p : cuts)
            places.push_back(
                whole.kind == PIECE_ARC
                    ? std::fmod(
                          std::atan2(p.y - c.middle.y, p.x - c.middle.x) - c.from + 2 * TURN, TURN
                      )
                    : dot(p - o, d)
            );

        std::sort(places.begin(), places.end());
        std::vector<int> parts;

        for (size_t k = 1, from = 0; k < places.size(); k++) {
            if (places[k] - places[from] <= least)
                continue;

            DrawingPiece part{whole.kind,
                whole.source,
                true,
                -1, {o + places[from] * d, o + places[k] * d}};

            if (whole.kind == PIECE_ARC)
                part.points = points_of(
                    {c.middle,
                        c.radius,
                        c.from + places[from],
                        places[k] - places[from]},
                    tol_
                );

            if (parts.empty()) {
                out_.pieces[piece] = part;
                parts.push_back(piece);
            } else {
                parts.push_back(static_cast<int>(out_.pieces.size()));
                out_.pieces.push_back(part);
            }

            from = k;
        }

        if (parts.empty())
            return std::vector<int>{piece};

        return parts;
    }

    /// Moves the end of a line to a point on the same straight line.
    bool reaches(DrawingPiece& line, Pt& end, Pt to) const {
        if (line.kind != PIECE_LINE)
            return false;

        const Pt d = line.points[1] - line.points[0];

        if (std::fabs(cross(to - line.points[0], d)) > tol_ * std::sqrt(dot(d, d)) ||
            dot(d, d) < 4 * gap_ * gap_)
            return false;

        end = to;
        line.changed = true;

        return true;
    }

    /// node_[2 i] and node_[2 i + 1]: where loose piece i begins and ends.
    void join_ends(std::vector<int>& loose) {
        std::vector<Pt> ends;

        for (int p : loose) {
            ends.push_back(at(p).front());
            ends.push_back(at(p).back());
        }

        Union same(ends.size());
        const std::vector<Near> near = near_ends(ends, same);
        std::vector<int> count(ends.size(), 0);

        for (size_t e = 0; e < ends.size(); e++)
            count[same.root(static_cast<int>(e))]++;

        for (const Near& n : near) {
            if (count[same.root(n.a)] != 1 || count[same.root(n.b)] != 1)
                continue;

            const int i = loose[n.a / 2];
            const int k = loose[n.b / 2];

            if (i == k && length(at(i)) < 4 * gap_)
                continue;

            DrawingPiece& a = out_.pieces[i];
            DrawingPiece& b = out_.pieces[k];
            Pt& p = n.a % 2 ? a.points.back() : a.points.front();
            Pt& q = n.b % 2 ? b.points.back() : b.points.front();
            mark(MARK_CLOSED, 0.5 * (p + q));
            count[same.root(n.a)] = count[same.root(n.b)] = 2;

            // A line that points to the other end is made longer or shorter, two lines meet in
            // their corner, anything else gets a short line in between.
            if (i != k && (reaches(a, p, q) || reaches(b, q, p) ||
                              meet_in_corner(
                                  a,
                                  p,
                                  b,
                                  q
                              ))) {
                same.join(n.a, n.b);
                continue;
            }

            const DrawingPiece bridge{PIECE_LINE,
                -1,
                true,
                -1, {p, q}};
            loose.push_back(static_cast<int>(out_.pieces.size()));
            same.up.push_back(same.root(n.a));
            same.up.push_back(same.root(n.b));
            out_.pieces.push_back(bridge);
        }

        for (size_t e = 0; e < 2 * loose.size(); e++)
            node_.push_back(same.root(static_cast<int>(e)));
    }

    /// A distance and the two ends it lies between.
    struct Near {
        double d;
        int a;
        int b;
    };

    /// Pairs of ends with a small gap, the nearest first; ends without one are joined in `same`.
    std::vector<Near> near_ends(const std::vector<Pt>& ends, Union& same) const {
        std::vector<Near> near;
        std::vector<Box> boxes;

        for (Pt e : ends)
            boxes.push_back(box_of({e}, 0.5 * gap_));

        pairs(boxes, [&](int a, int b) {
            const double d = dist(ends[a], ends[b]);

            if (d <= tol_)
                same.join(a, b);
            else if (d <= gap_)
                near.push_back({d, std::min(a, b), std::max(a, b)});
        });
        std::sort(near.begin(), near.end(), [](const Near& x, const Near& y) {
            if (x.d != y.d)
                return x.d < y.d;

            if (x.a != y.a)
                return x.a < y.a;

            return x.b < y.b;
        });

        return near;
    }

    /// p and q: the ends of two lines, moved into the corner when it is near.
    bool meet_in_corner(
        DrawingPiece& a,
        Pt& p,
        DrawingPiece& b,
        Pt& q
    ) const {
        if (a.kind != PIECE_LINE || b.kind != PIECE_LINE)
            return false;

        const Pt u = a.points[1] - a.points[0];
        const Pt v = b.points[1] - b.points[0];
        const double c = cross(u, v);

        if (!(std::fabs(c) > 0.05 * std::sqrt(dot(u, u) * dot(v, v))))
            return false;

        const Pt corner = p + (cross(q - p, v) / c) * u;

        if (!(dist(corner, p) <= 2 * gap_ && dist(corner, q) <= 2 * gap_))
            return false;

        p = q = corner;
        a.changed = b.changed = true;

        return true;
    }

    /// Closed chains out of the loose pieces, and the rest as open ones.
    void trace(const std::vector<int>& loose) {
        std::vector<std::vector<Pt>> lines;

        for (int p : loose)
            lines.push_back(at(p));

        ChainTracer tracer(lines, node_);
        tracer.trace();
        const auto pieces_of = [&](const std::vector<int>& ends) {
            std::vector<int> pieces;

            for (int e : ends)
                pieces.push_back(e % 2 ? ~loose[e / 2] : loose[e / 2]);

            return pieces;
        };

        for (const std::vector<int>& chain : tracer.closed)
            add_loop(pieces_of(chain));

        for (const std::vector<int>& chain : tracer.open)
            open_.push_back(pieces_of(chain));

        for (Pt p : tracer.branches)
            mark(MARK_BRANCH, p);
    }

    /// Marks the places where closed outlines cross.
    void find_crossings() {
        struct Step {
            int loop;
            int i;
        };

        std::vector<Step> steps;
        std::vector<Box> boxes;

        for (size_t l = 0; l < loops_.size(); l++)
            for (size_t i = 1; i < loops_[l].size(); i++) {
                steps.push_back({static_cast<int>(l), static_cast<int>(i)});
                boxes.push_back(box_of({loops_[l][i - 1], loops_[l][i]}));
            }

        crossing_.assign(loops_.size(), 0);
        pairs(boxes, [&](int s, int t) {
            const Pt a = loops_[steps[s].loop][steps[s].i - 1];
            const Pt b = loops_[steps[s].loop][steps[s].i];
            const Pt c = loops_[steps[t].loop][steps[t].i - 1];
            const Pt d = loops_[steps[t].loop][steps[t].i];
            const double u = dist(a, b);
            const double v = dist(c, d);
            if (!(u > 0) || !(v > 0))
                return;
            const double c1 = cross(b - a, c - a) / u;
            const double d1 = cross(b - a, d - a) / u;
            const double a1 = cross(d - c, a - c) / v;
            const double b1 = cross(d - c, b - c) / v;
            if (c1 * d1 >= 0 || a1 * b1 >= 0 ||
                std::min(
                    {std::fabs(c1),
                        std::fabs(d1),
                        std::fabs(a1),
                        std::fabs(b1)}
                ) <= 0.01 * tol_)
                return;
            if (steps[s].loop == steps[t].loop)
                crossing_[steps[s].loop] = 1;
            else
                crossed_.insert(std::minmax(steps[s].loop, steps[t].loop));
            mark(MARK_CROSSING, a + (a1 / (a1 - b1)) * (b - a));
        });
    }

    /// Whether most of a line lies inside of a loop; points on the loop do not count.
    bool inside(const std::vector<Pt>& line, size_t loop) const {
        const std::vector<Pt>& r = loops_[loop];
        const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};
        int in = 0;
        int all = 0;
        const double step = length(line) / 17;
        double next = 0.5 * step;
        double before = 0;

        for (size_t i = 1; i < line.size(); i++) {
            const double own = dist(line[i - 1], line[i]);

            for (; next < before + own; next += step) {
                const Pt p = line[i - 1] + ((next - before) / own) * (line[i] - line[i - 1]);

                if (away(p, r) <= tol_)
                    continue;

                all++;
                in += inside_ring(ring, p.x, p.y);
            }

            before += own;
        }

        return 2 * in > all;
    }

    /// Whether a loop crosses the one around it and reaches out of it: no hole that could be cut.
    bool reaches_out(int loop, int around) const {
        if (!crossed_.count(std::minmax(loop, around)))
            return false;

        const auto corner = [&](int of, int in, bool inner) {
            const std::vector<Pt>& r = loops_[in];
            const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};

            return std::any_of(loops_[of].begin(), loops_[of].end(), [&](Pt p) {
                return inside_ring(ring, p.x, p.y) == inner && away(p, r) > tol_;
            });
        };

        return corner(loop, around, false) || corner(around, loop, true);
    }

    /// A loop that three or more smaller ones lie on, clear of each other: the circle a ring of
    /// drill holes is drawn on.
    bool guides(int loop, const std::vector<double>& area) const {
        std::vector<int> on;

        for (const std::pair<int, int>& c : crossed_) {
            int other;

            if (c.first == loop)
                other = c.second;
            else if (c.second == loop)
                other = c.first;
            else
                other = -1;

            if (other >= 0 && area[other] < area[loop] &&
                std::none_of(
                    on.begin(),
                    on.end(),
                    [&](int o) {
                        return crossed_.count(std::minmax(o, other));
                    }
                ))
                on.push_back(other);
        }

        return on.size() >= 3;
    }

    /// Open lines of a part, cut where they leave its outline: outside they would engrave the
    /// neighbour on the sheet.
    void engrave(const std::vector<int>& pieces, int loop, int outline) {
        const std::vector<Pt>& r = loops_[loop];
        const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};
        const auto outside = [&](Pt p) {
            return !inside_ring(ring, p.x, p.y) && away(p, r) > tol_;
        };
        const auto middle_outside = [&](int part) {
            return outside(middle_of(at(part)));
        };
        DrawingChain chain{CHAIN_ENGRAVING, outline, {}};

        for (int p : pieces) {
            const int own = std::max(p, ~p);
            const std::vector<Pt> line = at(own);
            const std::vector<Pt> cuts = meetings(line, r);

            if (cuts.empty() || out_.pieces[own].kind == PIECE_CURVE) { // a free curve stays whole
                for (Pt q : cuts)
                    if (std::any_of(line.begin(), line.end(), outside))
                        mark(MARK_CROSSING, q);

                chain.pieces.push_back(p);
                continue;
            }

            const DrawingPiece whole = out_.pieces[own];
            std::vector<int> parts = divide(own, cuts);

            if (std::none_of(parts.begin(), parts.end(), middle_outside)) {
                out_.pieces[own] = whole; // it only touches the outline
                out_.pieces.resize(out_.pieces.size() - (parts.size() - 1));
                chain.pieces.push_back(p);
                continue;
            }

            if (p < 0)
                std::reverse(parts.begin(), parts.end());

            for (int part : parts) {
                const bool out = middle_outside(part);

                if (out != (chain.role == CHAIN_OPEN)) {
                    if (!chain.pieces.empty()) {
                        mark(MARK_CROSSING, p < 0 ? at(part).back() : at(part).front());
                        out_.chains.push_back(chain);
                    }

                    if (out)
                        chain = {CHAIN_OPEN, -1, {}};
                    else
                        chain = {CHAIN_ENGRAVING, outline, {}};
                }

                chain.pieces.push_back(p < 0 ? ~part : part);
            }
        }

        if (!chain.pieces.empty())
            out_.chains.push_back(chain);
    }

    static Pt middle_of(const std::vector<Pt>& line) {
        if (line.size() == 2)
            return 0.5 * (line[0] + line[1]);

        return line[line.size() / 2];
    }

    /// Where a line meets a loop.
    static std::vector<Pt> meetings(const std::vector<Pt>& line, const std::vector<Pt>& loop) {
        std::vector<Pt> found;

        for (size_t i = 1; i < line.size(); i++) {
            const Box box = box_of({line[i - 1], line[i]});

            for (size_t k = 1; k < loop.size(); k++) {
                if (!meet(box, box_of({loop[k - 1], loop[k]})))
                    continue;

                const Pt u = line[i] - line[i - 1];
                const Pt v = loop[k] - loop[k - 1];
                const double a = cross(u, loop[k - 1] - line[i - 1]);
                const double b = cross(u, loop[k] - line[i - 1]);
                const double c = cross(v, line[i - 1] - loop[k - 1]);
                const double d = cross(v, line[i] - loop[k - 1]);

                if (a * b <= 0 && c * d <= 0 && c != d)
                    found.push_back(line[i - 1] + (c / (c - d)) * u);
            }
        }

        return found;
    }

    /// One rectangle holds every other closed chain and has parts in its holes: maybe the border of
    /// the paper. Only a question.
    void ask_paper(const std::vector<int>& order, const std::vector<int>& depth) {
        int outer = -1;
        int within = 0;

        for (int l : order) {
            if (depth[l] >= 2)
                within++;

            if (crossing_[l] || depth[l] > 0)
                continue;

            if (outer >= 0)
                return;

            outer = l;
        }

        if (outer < 0 || within == 0)
            return;

        const std::vector<Pt>& r = loops_[outer];
        const Box box = box_of(r);
        const double area = std::fabs(ring_area({static_cast<int>(r.size()) - 1, &r[0].x}));
        const double all = (box.x1 - box.x0) * (box.y1 - box.y0);

        if (area > 0.999 * all)
            mark(MARK_PAPER, r[0]);
    }

    /// Sorts the closed lines into outlines and holes by what lies in what.
    void sort() {
        static_assert(sizeof(Pt) == 2 * sizeof(double), "points are read as x, y");
        const size_t n = loops_.size();
        Nested nested{std::vector<int>(n),
            std::vector<int>(n, 0),
            std::vector<int>(n, -1), {}, {}};

        for (const std::vector<Pt>& r : loops_) {
            nested.area.push_back(std::fabs(ring_area({static_cast<int>(r.size()) - 1, &r[0].x})));
            nested.boxes.push_back(box_of(r, tol_));
        }

        std::iota(nested.order.begin(), nested.order.end(), 0);
        std::stable_sort(nested.order.begin(), nested.order.end(), [&](int a, int b) {
            return nested.area[a] > nested.area[b];
        });
        parent_.assign(n, -1);

        for (size_t k = 0; k < n; k++)
            sort_loop(k, nested);

        ask_paper(nested.order, nested.depth);
        sort_open(nested);
    }

    /// The closed lines, the largest first, with their depth in each other.
    struct Nested {
        std::vector<int> order; // the largest first
        std::vector<int> depth;
        std::vector<int> place; // their chain in the result
        std::vector<double> area;
        std::vector<Box> boxes;
    };

    /// The smallest of the first `before` loops around a line, -1 = none.
    int loop_around(const std::vector<Pt>& line, size_t before, const Nested& nested) const {
        const Box own = box_of(line);

        for (size_t k = before; k-- > 0;) {
            const int l = nested.order[k];

            if (!crossing_[l] && meet(nested.boxes[l], own) && inside(line, l))
                return l;
        }

        return -1;
    }

    /// Outline, hole or engraving.
    void sort_loop(size_t k, Nested& nested) {
        const int l = nested.order[k];
        int in = -1;

        if (!crossing_[l])
            in = loop_around(loops_[l], k, nested);

        if (in >= 0 && nested.depth[in] % 2 == 0 && reaches_out(l, in)) {
            crossing_[l] = 1;
            in = -1;
        }

        DrawingChain chain{crossing_[l] ? CHAIN_CROSSING : CHAIN_OUTLINE, -1, chains_[l]};

        if (in >= 0 && nested.depth[in] % 2 == 0 && guides(l, nested.area)) {
            crossing_[l] = 1;
            chain.role = CHAIN_ENGRAVING;
            chain.outline = nested.place[in];
            out_.chains.push_back(chain);
            return;
        }

        if (in >= 0)
            nested.depth[l] = nested.depth[in] + 1;

        parent_[l] = in;
        nested.place[l] = static_cast<int>(out_.chains.size());

        if (nested.depth[l] % 2) {
            chain.role = CHAIN_HOLE;
            chain.outline = nested.place[in];
        } else if (!crossing_[l]) {
            chain.outline = nested.place[l];
        }

        out_.chains.push_back(chain);
    }

    /// Notes, engravings and lines outside of all parts.
    void sort_open(const Nested& nested) {
        std::vector<std::vector<Pt>> lines;
        std::vector<int> in; // the outline or hole around every open chain

        for (const std::vector<int>& pieces : open_) {
            lines.push_back(line_of(pieces));
            in.push_back(loop_around(lines.back(), loops_.size(), nested));
        }

        std::vector<char> note(open_.size(), 0);

        if (!keep_)
            note = NoteFinder(
                lines,
                {loops_,
                    loop_boxes_,
                    crossing_,
                    parent_,
                    nested.depth},
                tol_,
                gap_
            )
                       .find();

        std::vector<int> outside;

        for (size_t c = 0; c < open_.size(); c++) {
            if (note[c])
                out_.chains.push_back({CHAIN_NOTE, -1, open_[c]});
            else if (in[c] >= 0 && nested.depth[in[c]] % 2 == 0)
                engrave(open_[c], in[c], nested.place[in[c]]);
            else
                outside.push_back(static_cast<int>(c));
        }

        const std::vector<char> dashed = dashes(lines, outside);

        for (size_t k = 0; k < outside.size(); k++) {
            const int c = outside[k];

            if (!dashed[k]) {
                mark(MARK_OPEN, lines[c].front());
                mark(MARK_OPEN, lines[c].back());
            }

            out_.chains.push_back({CHAIN_OPEN, -1, open_[c]});
        }
    }

    Pt centre(int loop) const {
        const Box& b = loop_boxes_[loop];
        return {0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
    }

    /// For each end the nearest one of another line. The ends of line c are 2 c and 2 c + 1.
    static std::vector<int> nearest_ends(const std::vector<Pt>& ends) {
        const int n = static_cast<int>(ends.size());
        PointTree tree(ends);

        for (int e = 0; e < n; e++)
            tree.switch_on(e, true);

        std::vector<int> next(n);

        for (int e = 0; e < n; e++) {
            tree.switch_on(e, false);
            tree.switch_on(e ^ 1, false);
            next[e] = tree.nearest(ends[e]);
            tree.switch_on(e, true);
            tree.switch_on(e ^ 1, true);
        }

        return next;
    }

    /// Lines one after the other, each next one nearest to the end of the one before.
    struct DashRow {
        std::vector<int> lines;
        std::vector<double> gaps;
        double drawn = 0;
        double open = 0;
        bool round = false; // leads back to its beginning
    };

    /// Follows the dashes from chain c to one row.
    static DashRow row_from(
        int c,
        const std::vector<Pt>& ends,
        const std::vector<int>& next,
        const std::vector<double>& lengths,
        std::vector<char>& seen
    ) {
        DashRow row;
        int e = 2 * c;

        while (next[next[e]] == e) {
            row.lines.push_back(e / 2);
            seen[e / 2] = 1;
            row.drawn += lengths[e / 2];
            row.gaps.push_back(dist(ends[e], ends[next[e]]));
            row.open += row.gaps.back();
            e = next[e] ^ 1;

            if (e / 2 == c) {
                row.round = e == 2 * c;
                break;
            }

            if (seen[e / 2])
                break;
        }

        return row;
    }

    /// Dashed outlines: rows of short lines that lead back to their beginning, with a gap at every
    /// end. Only the gap to set is found.
    std::vector<char> dashes(
        const std::vector<std::vector<Pt>>& lines, const std::vector<int>& chains
    ) {
        constexpr int LEAST = 6; // gaps; a square that is open at its corners is not dashed
        const int n = static_cast<int>(chains.size());
        std::vector<char> found(n, 0);

        if (n < LEAST)
            return found;

        std::vector<Pt> ends;
        std::vector<double> lengths;

        for (int c : chains) {
            ends.push_back(lines[c].front());
            ends.push_back(lines[c].back());
            lengths.push_back(length(lines[c]));
        }

        const std::vector<int> next = nearest_ends(ends);
        std::vector<char> seen(n, 0);

        for (int c = 0; c < n; c++) {
            if (seen[c])
                continue;

            DashRow row = row_from(
                c,
                ends,
                next,
                lengths,
                seen
            );
            std::vector<double>& gaps = row.gaps;

            if (!row.round || static_cast<int>(gaps.size()) < LEAST || row.open > row.drawn)
                continue;

            const double most = *std::max_element(gaps.begin(), gaps.end());
            std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());

            if (most > 3 * gaps[gaps.size() / 2])
                continue;

            for (int k : row.lines)
                found[k] = 1;

            mark(MARK_DASHED, 0.5 * (ends[2 * c] + ends[next[2 * c]]));
            out_.dashes = std::max(out_.dashes, round_up(most));
        }

        return found;
    }

    static double round_up(double v) {
        const double ten = std::pow(10, std::floor(std::log10(v)));

        for (double step : {1.0,
                 1.2,
                 1.5,
                 2.0,
                 2.5,
                 3.0,
                 4.0,
                 5.0,
                 6.0,
                 8.0})
            if (step * ten >= 1.001 * v)
                return step * ten;

        return 10 * ten;
    }

    double tol_;
    double gap_;
    bool keep_;
    Drawing out_;
    std::vector<std::vector<Pt>> loops_; // closed chains as lines, like chains_
    std::vector<Box> loop_boxes_;
    std::vector<std::vector<int>> chains_;
    std::vector<std::vector<int>> open_;
    std::vector<char> crossing_;
    std::vector<int> parent_;               // the loop around every loop
    std::set<std::pair<int, int>> crossed_; // two loops that cross
    std::vector<int> node_;
};

/// The border of the paper around a drawing. A plate can be a rectangle too, so two signs out of
/// four are asked for, one of them ticks or a title block: a second line inside along all sides,
/// ticks on the sides, a ruled block in a corner, the shape of a paper size.
class Frame {
public:
    Frame(const Box& box, const std::vector<DrawingPiece>& input, double tolerance)
        : box_(box),
          input_(input),
          tol_(tolerance),
          least_(std::min(box.x1 - box.x0, box.y1 - box.y0)) {
        const Box wide = box_of({{box.x0, box.y0}, {box.x1, box.y1}}, tol_);

        for (size_t i = 0; i < input.size(); i++)
            if (std::all_of(input[i].points.begin(), input[i].points.end(), [&](Pt p) {
                    return wide.holds(p);
                }))
                own_.push_back(static_cast<int>(i));

        const bool twice = second_line();
        const bool ticked = ticks();
        const bool titled = title();
        found_ = (ticked || titled) && twice + ticked + titled + paper_size() >= 2;
    }

    bool found() const {
        return found_;
    }

    /// The pieces of the frame: between its two lines, ticks, and all in the title block.
    std::vector<int> pieces() const {
        std::vector<int> out;

        for (int i : own_) {
            const std::vector<Pt>& p = input_[i].points;
            bool in = std::all_of(p.begin(), p.end(), [&](Pt q) {
                return title_.holds(q);
            });

            for (int s = 0; s < 4 && !in; s++)
                in = tick(i, s) || std::all_of(p.begin(), p.end(), [&](Pt q) {
                    return deep(q, s) <= inner_[s] + tol_;
                });

            if (in)
                out.push_back(i);
        }

        return out;
    }

private:
    /// Sides: 0 left, 1 right, 2 bottom, 3 top. How far from the side, and how far along it.
    double deep(Pt p, int s) const {
        if (s == 0)
            return p.x - box_.x0;

        if (s == 1)
            return box_.x1 - p.x;

        if (s == 2)
            return p.y - box_.y0;

        return box_.y1 - p.y;
    }

    double along(Pt p, int s) const {
        if (s < 2)
            return p.y - box_.y0;

        return p.x - box_.x0;
    }

    double side(int s) const {
        if (s < 2)
            return box_.y1 - box_.y0;

        return box_.x1 - box_.x0;
    }

    bool line(int i) const {
        return input_[i].points.size() == 2;
    }

    bool parallel(int i, int s) const {
        return line(i) &&
               std::fabs(deep(input_[i].points[0], s) - deep(input_[i].points[1], s)) <= tol_;
    }

    struct Row {
        double depth;
        std::vector<std::pair<double, double>> parts;
    };

    /// Lines along a side, by their distance from it.
    std::vector<Row> rows(int s, double from, double to) const {
        std::vector<std::pair<double, int>> found;

        for (int i : own_)
            if (parallel(i, s)) {
                const double d = deep(input_[i].points[0], s);

                if (d > from && d <= to)
                    found.push_back({d, i});
            }

        std::sort(found.begin(), found.end());
        std::vector<Row> out;

        for (const auto& [d, i] : found) {
            if (out.empty() || d - out.back().depth > tol_)
                out.push_back({d, {}});

            out.back().parts.push_back(
                std::minmax(along(input_[i].points[0], s), along(input_[i].points[1], s))
            );
        }

        for (Row& r : out)
            std::sort(r.parts.begin(), r.parts.end());

        return out;
    }

    /// True when a second frame runs along the border.
    bool second_line() {
        int full = 0;
        int enough = 0;
        double inner[4];

        for (int s = 0; s < 4; s++) {
            double best = 0;

            for (const Row& r : rows(s, 2 * tol_, 0.12 * least_)) {
                double sum = 0;
                double reach = 0;

                for (const auto& [a, b] : r.parts) {
                    sum += std::max(0.0, b - std::max(a, reach));
                    reach = std::max(reach, b);
                }

                if (sum > best) {
                    best = sum;
                    inner[s] = r.depth;
                }
            }

            full += best >= 0.8 * side(s);
            enough += best >= 0.5 * side(s); // the title block can take the place of the rest
        }

        if (full < 3 || enough < 4)
            return false;

        std::copy(inner, inner + 4, inner_);

        return true;
    }

    /// True when piece i is a short mark across side s of the frame.
    bool tick(int i, int s) const {
        if (!line(i))
            return false;

        const Pt a = input_[i].points[0];
        const Pt b = input_[i].points[1];
        const double long_ = dist(a, b);
        const double near = std::min(deep(a, s), deep(b, s));

        return std::fabs(along(a, s) - along(b, s)) <= tol_ && long_ > 2 * tol_ &&
               long_ <= 0.06 * least_ && near <= inner_[s] + tol_;
    }

    /// True when several sides of the frame carry marks.
    bool ticks() const {
        int sides = 0;
        int all = 0;

        for (int s = 0; s < 4; s++) {
            const auto n = std::count_if(own_.begin(), own_.end(), [&](int i) {
                return tick(i, s);
            });
            sides += n > 0;
            all += static_cast<int>(n);
        }

        return sides >= 3 && all >= 4;
    }

    /// True when lines in a corner of the frame form a title block.
    bool title() {
        double best = 0;

        for (const int x : {0, 1})
            for (const int y : {2, 3}) {
                const std::vector<Row> level = rows(y, inner_[y] + tol_, 0.4 * side(x));
                const std::vector<Row> upright = rows(x, inner_[x] + tol_, side(y));

                for (const Row& l : level) {
                    const double wide = reach(l, x);

                    for (const Row& u : upright) {
                        const bool whole =
                            u.depth >= side(y) - inner_[1 - x] - tol_; // as wide as the frame

                        if (u.depth > wide + tol_ || (!whole && reach(u, y) < l.depth - tol_))
                            continue;

                        const double area = u.depth * l.depth;

                        if (area <= best || area > 0.3 * box_.area())
                            continue;

                        const Box b = corner_box(
                            x,
                            y,
                            u.depth,
                            l.depth
                        );

                        if (is_ruled(
                                b,
                                x,
                                y,
                                u.depth,
                                l.depth
                            )) {
                            best = area;
                            title_ = b;
                        }
                    }
                }
            }

        return best > 0;
    }

    /// How far a row runs from side `from` of the frame without a gap.
    double reach(const Row& row, int from) const {
        std::vector<std::pair<double, double>> parts = row.parts;

        if (from % 2) {
            for (std::pair<double, double>& q : parts)
                q = {side(r_side(from)) - q.second, side(r_side(from)) - q.first};

            std::sort(parts.begin(), parts.end());
        }

        double to = inner_[from] + tol_;

        for (const auto& [a, b] : parts) {
            if (a > to + tol_)
                break;

            to = std::max(to, b);
        }

        return to;
    }

    /// The box of this width and height in the corner between the sides x and y.
    Box corner_box(
        int x,
        int y,
        double width,
        double height
    ) const {
        Pt corner{box_.x0, box_.y0};
        Pt inside{box_.x0 + width, box_.y0 + height};

        if (x) {
            corner.x = box_.x1;
            inside.x = box_.x1 - width;
        }

        if (y == 3) {
            corner.y = box_.y1;
            inside.y = box_.y1 - height;
        }

        Box b;
        b.add(corner);
        b.add(inside);

        return box_of({{b.x0, b.y0}, {b.x1, b.y1}}, tol_);
    }

    /// Do lines divide the box into fields, as in a title block?
    bool is_ruled(
        const Box& b,
        int x,
        int y,
        double width,
        double height
    ) const {
        constexpr int LEAST = 3;
        const auto divides = [&](int i) {
            if (!parallel(i, x) && !parallel(i, y))
                return false;

            const Pt p = input_[i].points[0];
            const Pt q = input_[i].points[1];
            const Pt m = 0.5 * (p + q);

            return b.holds(p) && b.holds(q) && deep(m, x) > inner_[x] + 2 * tol_ &&
                   deep(m, x) < width - 2 * tol_ && deep(m, y) > inner_[y] + 2 * tol_ &&
                   deep(m, y) < height - 2 * tol_;
        };

        return std::count_if(own_.begin(), own_.end(), divides) >= LEAST;
    }

    /// A side that is as long as the way across from side s.
    static int r_side(int s) {
        if (s < 2)
            return 2;

        return 0;
    }

    bool paper_size() const {
        const double shape = std::max(side(0), side(2)) / least_;

        for (double s : {std::sqrt(2.0), 11 / 8.5, 17.0 / 11})
            if (std::fabs(shape / s - 1) < 0.015)
                return true;

        return false;
    }

    Box box_;
    Box title_;
    const std::vector<DrawingPiece>& input_;
    double tol_;
    double least_;
    double inner_[4] = {0,
        0,
        0,
        0};
    std::vector<int> own_;
    bool found_ = false;
};

/// Rectangles that hold other closed chains, in a drawing that was sorted already.
std::vector<Box> borders(const Drawing& d) {
    std::vector<char> holds(d.chains.size(), 0);

    for (const DrawingChain& c : d.chains)
        if (c.role == CHAIN_HOLE && c.outline >= 0)
            holds[c.outline] = 1;

    Box all;

    for (const DrawingPiece& p : d.pieces)
        for (Pt q : p.points)
            all.add(q);

    std::vector<Box> out;

    for (size_t k = 0; k < d.chains.size(); k++) {
        if (!holds[k])
            continue;

        std::vector<Pt> ring;

        for (int p : d.chains[k].pieces) {
            const std::vector<Pt>& own = d.pieces[p < 0 ? ~p : p].points;

            if (p < 0)
                ring.insert(ring.end(), own.rbegin(), own.rend());
            else
                ring.insert(ring.end(), own.begin(), own.end());
        }

        ring.push_back(ring.front());
        const Box b = box_of(ring);

        if (b.area() > 0.02 * all.area() &&
            std::fabs(ring_area({static_cast<int>(ring.size()) - 1, &ring[0].x})) >
                0.999 * b.area())
            out.push_back(b);
    }

    return out;
}

} // namespace

Drawing repair_drawing(
    const std::vector<DrawingPiece>& input,
    double tolerance,
    double gap,
    bool keep_notes
) {
    Drawing all = Repair(tolerance, gap, keep_notes).run(input);

    if (keep_notes)
        return all;

    std::vector<char> out(input.size(), 0);
    std::vector<Pt> corners;

    for (const Box& b : borders(all)) {
        const Frame frame(b, input, tolerance);

        if (!frame.found())
            continue;

        corners.push_back({b.x0, b.y1});

        for (int i : frame.pieces())
            out[i] = 1;
    }

    if (corners.empty())
        return all;

    std::set<int> partly; // closed curves stay whole

    for (size_t i = 0; i < input.size(); i++)
        if (!out[i])
            partly.insert(input[i].closed_curve);

    std::vector<DrawingPiece> rest;

    for (size_t i = 0; i < input.size(); i++) {
        if (out[i] && input[i].closed_curve >= 0 && partly.count(input[i].closed_curve))
            out[i] = 0;

        if (!out[i])
            rest.push_back(input[i]);
    }

    Drawing d = Repair(tolerance, gap, keep_notes).run(rest);

    if (std::none_of(d.chains.begin(), d.chains.end(), [](const DrawingChain& c) {
            return c.role == CHAIN_OUTLINE;
        }))
        return all;

    for (size_t i = 0; i < input.size(); i++) {
        if (!out[i] || input[i].points.size() < 2)
            continue;

        d.chains.push_back({CHAIN_FRAME, -1, {static_cast<int>(d.pieces.size())}});
        d.pieces.push_back(input[i]);
    }

    for (Pt p : corners)
        d.marks.push_back({MARK_FRAME, p});

    return d;
}

} // namespace on_core
