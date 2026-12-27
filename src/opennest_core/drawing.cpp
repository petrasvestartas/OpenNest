#include "drawing.h"

#include <array>
#include <functional>
#include <map>
#include <set>

#include "ring_math.h"

namespace on_core {
namespace {

constexpr double TURN = 6.283185307179586;

Pt operator+(Pt a, Pt b) {
    return {a.x + b.x, a.y + b.y};
}
Pt operator*(double f, Pt a) {
    return {f * a.x, f * a.y};
}

double away(Pt p, const std::vector<Pt>& line) {
    double best = std::numeric_limits<double>::infinity();
    for (size_t i = 1; i < line.size(); i++)
        best = std::min(best, dist_to_segment(p.x, p.y, line[i - 1].x, line[i - 1].y, line[i].x, line[i].y));
    return best;
}
double length(const std::vector<Pt>& line) {
    double sum = 0;
    for (size_t i = 1; i < line.size(); i++) sum += dist(line[i - 1], line[i]);
    return sum;
}
Box box_of(const std::vector<Pt>& line, double grow = 0) {
    Box b;
    for (Pt p : line) {
        b.add(p + Pt{grow, grow});
        b.add(p - Pt{grow, grow});
    }
    return b;
}
bool meet(const Box& a, const Box& b) {
    return a.x0 <= b.x1 && b.x0 <= a.x1 && a.y0 <= b.y1 && b.y0 <= a.y1;
}

// Calls pair(i, j) once for every two boxes that meet. Looks from left to right in level strips about as high as a box.
void pairs(const std::vector<Box>& boxes, const std::function<void(int, int)>& pair) {
    if (boxes.empty()) return;
    double low = boxes[0].y0, high = boxes[0].y1, sum = 0;
    for (const Box& b : boxes) {
        low = std::min(low, b.y0);
        high = std::max(high, b.y1);
        sum += b.y1 - b.y0;
    }
    const double n = static_cast<double>(boxes.size()), height = std::max((high - low) / (n / 8 + 1), sum / n);
    const auto strip = [&](double y) { return height > 0 ? static_cast<size_t>((y - low) / height) : 0; };
    std::vector<std::vector<int>> strips(strip(high) + 1);
    for (size_t i = 0; i < boxes.size(); i++)
        for (size_t s = strip(boxes[i].y0); s <= strip(boxes[i].y1); s++) strips[s].push_back(static_cast<int>(i));
    for (size_t s = 0; s < strips.size(); s++) {
        std::vector<int>& order = strips[s];
        std::sort(order.begin(), order.end(),
                  [&](int a, int b) { return boxes[a].x0 != boxes[b].x0 ? boxes[a].x0 < boxes[b].x0 : a < b; });
        for (size_t i = 0; i < order.size(); i++)
            for (size_t k = i + 1; k < order.size() && boxes[order[k]].x0 <= boxes[order[i]].x1; k++) {
                const Box &a = boxes[order[i]], &b = boxes[order[k]];
                // two boxes can share several strips
                if (meet(a, b) && strip(std::max(a.y0, b.y0)) == s) pair(order[i], order[k]);
            }
    }
}

struct Circle {
    Pt middle;
    double radius = 0, from = 0, sweep = 0;
};
Circle circle_of(const std::vector<Pt>& p) {
    const bool full = dist(p.front(), p.back()) < 1e-9 * length(p);
    const Pt a = p.front(), b = p[p.size() / (full ? 3 : 2)], c = full ? p[2 * p.size() / 3] : p.back(), u = b - a,
             v = c - a;
    const double d = 2 * cross(u, v);
    Circle k;
    if (d == 0) return k;
    const double uu = dot(u, u), vv = dot(v, v);
    k.middle = a + Pt{(v.y * uu - u.y * vv) / d, (u.x * vv - v.x * uu) / d};
    k.radius = dist(a, k.middle);
    const auto angle = [&](Pt q) { return std::atan2(q.y - k.middle.y, q.x - k.middle.x); };
    k.from = angle(a);
    k.sweep = full ? TURN : std::fmod(angle(c) - k.from + 2 * TURN, TURN);
    // always counter-clockwise
    if (d < 0) {
        k.from = angle(c);
        k.sweep = full ? TURN : TURN - k.sweep;
    }
    return k;
}
std::vector<Pt> points_of(const Circle& k, double tolerance) {
    const int n = std::max(
        4, 2 * static_cast<int>(std::ceil(k.sweep / (4 * std::acos(1 - std::min(0.5, 0.25 * tolerance / k.radius))))));
    std::vector<Pt> out;
    for (int i = 0; i <= n; i++)
        out.push_back(k.middle + k.radius * Pt{std::cos(k.from + k.sweep * i / n), std::sin(k.from + k.sweep * i / n)});
    if (k.sweep >= TURN) out.back() = out.front();
    return out;
}

struct Union {
    std::vector<int> up;
    explicit Union(size_t n) : up(n) { std::iota(up.begin(), up.end(), 0); }
    int root(int i) {
        while (up[i] != i) i = up[i] = up[up[i]];
        return i;
    }
    void join(int a, int b) { up[std::max(root(a), root(b))] = std::min(root(a), root(b)); }
};

class Repair {
public:
    Repair(double tolerance, double gap, bool keep_notes)
        : tol_(tolerance), gap_(std::max(gap, tolerance)), keep_(keep_notes) {}

    Drawing run(const std::vector<DrawingPiece>& input) {
        std::map<int, std::vector<int>> whole;
        std::vector<int> loose;
        for (const DrawingPiece& p : input) {
            if (p.points.size() < 2 || length(p.points) <= tol_) continue;
            const int i = static_cast<int>(out_.pieces.size());
            out_.pieces.push_back(p);
            if (p.closed_curve >= 0)
                whole[p.closed_curve].push_back(i);
            else if (dist(p.points.front(), p.points.back()) <= tol_)
                whole[-1 - i].push_back(i);
            else
                loose.push_back(i);
        }
        for (const auto& w : whole) add_loop(w.second);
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
    const std::vector<Pt>& at(int piece) const { return out_.pieces[piece < 0 ? ~piece : piece].points; }
    void mark(int kind, Pt p) { out_.marks.push_back({kind, p}); }

    std::vector<Pt> line_of(const std::vector<int>& pieces) const {
        std::vector<Pt> line;
        for (int p : pieces) {
            std::vector<Pt> own = at(p);
            if (p < 0) std::reverse(own.begin(), own.end());
            line.insert(line.end(), own.begin() + (line.empty() || dist(line.back(), own.front()) > 0 ? 0 : 1),
                        own.end());
        }
        return line;
    }

    // A closed chain, unless the same one is there already.
    void add_loop(const std::vector<int>& pieces) {
        std::vector<Pt> line = line_of(pieces);
        const Box own = box_of(line), wide = box_of(line, tol_);
        for (size_t l = 0; l < loops_.size(); l++)
            if (wide.holds(loop_boxes_[l]) && box_of(loops_[l], tol_).holds(own) && same(line, loops_[l])) {
                mark(MARK_DOUBLE, line[0]);
                return;
            }
        loops_.push_back(std::move(line));
        loop_boxes_.push_back(own);
        chains_.push_back(pieces);
    }
    bool on(const std::vector<Pt>& a, const std::vector<Pt>& b) const {
        for (size_t i = 0; i < a.size(); i++)
            if (away(a[i], b) > tol_ || (i > 0 && away(0.5 * (a[i] + a[i - 1]), b) > tol_)) return false;
        return true;
    }
    bool same(const std::vector<Pt>& a, const std::vector<Pt>& b) const { return on(a, b) && on(b, a); }

    // Loose lines that lie on a closed curve.
    void drop_doubles(std::vector<int>& loose) {
        std::vector<Box> boxes;
        for (const auto& l : loops_) boxes.push_back(box_of(l, tol_));
        loose.erase(std::remove_if(loose.begin(), loose.end(),
                                   [&](int p) {
                                       const Box own = box_of(at(p));
                                       for (size_t l = 0; l < loops_.size(); l++)
                                           if (boxes[l].holds(own) && on(at(p), loops_[l])) {
                                               mark(MARK_DOUBLE, at(p)[at(p).size() / 2]);
                                               return true;
                                           }
                                       return false;
                                   }),
                    loose.end());
    }

    // The loose pieces run by run, each run in order: pieces that follow each other where exactly two ends meet. Long runs first.
    std::vector<int> runs(const std::vector<int>& loose) const {
        std::vector<Pt> ends;
        for (int p : loose) {
            ends.push_back(at(p).front());
            ends.push_back(at(p).back());
        }
        std::vector<Box> boxes;
        for (Pt e : ends) boxes.push_back(box_of({e}, 0.5 * tol_));
        std::vector<int> other(ends.size(), -1), met(ends.size(), 0);
        pairs(boxes, [&](int a, int b) {
            if (dist(ends[a], ends[b]) <= tol_) {
                met[a]++;
                met[b]++;
                other[a] = b;
                other[b] = a;
            }
        });
        const auto next = [&](int e) { return met[e] == 1 && met[other[e]] == 1 ? other[e] : -1; };
        std::vector<std::vector<int>> found;
        std::vector<char> used(loose.size(), 0);
        for (size_t i = 0; i < loose.size(); i++) {
            if (used[i]) continue;
            int e = static_cast<int>(2 * i);
            // to the beginning of the run
            for (int back = next(e); back >= 0 && back / 2 != static_cast<int>(i); back = next(e)) e = back ^ 1;
            std::vector<int> run;
            for (; e >= 0 && !used[e / 2]; e = next(e ^ 1)) {
                used[e / 2] = 1;
                run.push_back(loose[e / 2]);
            }
            found.push_back(run);
        }
        std::stable_sort(found.begin(), found.end(),
                         [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() > b.size(); });
        std::vector<int> out;
        for (const auto& run : found) out.insert(out.end(), run.begin(), run.end());
        return out;
    }

    // Lines that lie on several others together: the same curve drawn twice as polylines with different corners. Whole runs go, or the
    // rest would be bits of both curves.
    void drop_covered(std::vector<int>& loose) {
        loose = runs(loose);
        std::vector<Box> boxes;
        for (int p : loose) boxes.push_back(box_of(at(p), tol_));
        struct Cover {
            int by;
            double from, to;
        };
        std::vector<std::vector<Cover>> covers(loose.size());
        const auto cover = [&](int i, int k) { // the part of line i that line k lies on
            const Pt a = at(loose[i])[0], b = at(loose[i])[1], p = at(loose[k])[0], q = at(loose[k])[1],
                     d = (1 / dist(a, b)) * (b - a);
            const double u = dot(p - a, d), v = dot(q - a, d), from = std::max(0.0, std::min(u, v)),
                         to = std::min(dist(a, b), std::max(u, v));
            if (to <= from) return;
            for (double t : {from, to})
                if (std::fabs(cross(d, p + ((t - u) / (v - u)) * (q - p) - a)) > tol_) return;
            covers[i].push_back({k, from, to});
        };
        pairs(boxes, [&](int i, int k) {
            if (out_.pieces[loose[i]].kind == PIECE_LINE && out_.pieces[loose[k]].kind == PIECE_LINE) {
                cover(i, k);
                cover(k, i);
            }
        });
        std::vector<char> gone(loose.size(), 0);
        Pt last{std::numeric_limits<double>::infinity(), 0}, along;
        for (size_t i = 0; i < loose.size(); i++) {
            auto& c = covers[i];
            c.erase(std::remove_if(c.begin(), c.end(), [&](const Cover& x) { return gone[x.by]; }), c.end());
            if (c.empty()) continue;
            std::sort(c.begin(), c.end(),
                      [](const Cover& x, const Cover& y) { return x.from != y.from ? x.from < y.from : x.by < y.by; });
            const Pt a = at(loose[i])[0], b = at(loose[i])[1];
            double reach = 0, open = 0;
            for (const Cover& x : c) {
                if (x.from - reach > tol_) break;
                open += std::max(0.0, x.from - reach);
                reach = std::max(reach, x.to);
            }
            if (dist(a, b) - reach > tol_ || 2 * (open + dist(a, b) - reach) > dist(a, b)) continue;
            gone[i] = 1;
            // One mark for a run of short lines, a new one after a corner.
            const bool ahead = dist(last, a) <= tol_, reverse = !ahead && dist(last, b) <= tol_;
            const Pt d = (reverse ? -1 : 1) / dist(a, b) * (b - a);
            if (!(ahead || reverse) || dot(d, along) < 0.98) mark(MARK_DOUBLE, 0.5 * (a + b));
            last = reverse ? a : b;
            along = d;
        }
        size_t n = 0;
        for (size_t i = 0; i < loose.size(); i++)
            if (!gone[i]) loose[n++] = loose[i];
        loose.resize(n);
    }

    // Lines and arcs that lie on each other become one; of equal curves one stays.
    void merge(std::vector<int>& loose) {
        for (bool again = true; again;) {
            again = false;
            std::vector<Box> boxes;
            for (int p : loose) boxes.push_back(box_of(at(p), tol_));
            std::vector<char> gone(loose.size(), 0);
            pairs(boxes, [&](int i, int k) {
                if (gone[i] || gone[k]) return;
                if (length(at(loose[i])) < length(at(loose[k]))) std::swap(i, k);
                DrawingPiece &a = out_.pieces[loose[i]], &b = out_.pieces[loose[k]];
                const Pt middle = 0.5 * (b.points.front() + b.points.back());
                if (on(b.points, a.points)) {
                    gone[k] = 1;
                    mark(MARK_DOUBLE, b.kind == PIECE_LINE ? middle : b.points[b.points.size() / 2]);
                    return;
                }
                if (a.kind != b.kind || a.kind == PIECE_CURVE) return;
                std::vector<Pt> longer;
                if (a.kind == PIECE_LINE) {
                    const Pt o = a.points[0], d = (1 / dist(a.points[0], a.points[1])) * (a.points[1] - o);
                    double lo = 0, hi = dot(a.points[1] - o, d);
                    const double u = dot(b.points[0] - o, d), v = dot(b.points[1] - o, d),
                                 both = std::min(hi, std::max(u, v)) - std::max(lo, std::min(u, v));
                    if (both <= tol_ || std::fabs(cross(b.points[0] - o, d)) > tol_ ||
                        std::fabs(cross(b.points[1] - o, d)) > tol_)
                        return;
                    lo = std::min({lo, u, v});
                    hi = std::max({hi, u, v});
                    longer = {o + lo * d, o + hi * d};
                } else {
                    Circle c = circle_of(a.points);
                    const Circle e = circle_of(b.points);
                    if (!(c.radius > 0) || dist(c.middle, e.middle) > 4 * tol_ ||
                        std::fabs(c.radius - e.radius) > 4 * tol_)
                        return;
                    const double slack = tol_ / c.radius, after = std::fmod(e.from - c.from + 2 * TURN, TURN);
                    if (after < c.sweep - slack)
                        c.sweep = std::max(c.sweep, after + e.sweep);
                    else if (after + e.sweep > TURN + slack) {
                        c.sweep = std::max(e.sweep, TURN - after + c.sweep);
                        c.from = e.from;
                    } else
                        return;
                    c.sweep = std::min(c.sweep, TURN);
                    if (c.sweep > TURN - slack) c.sweep = TURN;
                    longer = points_of(c, tol_);
                }
                a.points = longer;
                a.changed = true;
                gone[k] = 1;
                again = true;
                mark(MARK_MERGED, middle);
            });
            size_t n = 0;
            for (size_t i = 0; i < loose.size(); i++)
                if (!gone[i]) loose[n++] = loose[i];
            loose.resize(n);
        }
        loose.erase(std::remove_if(loose.begin(), loose.end(),
                                   [&](int p) {
                                       if (dist(at(p).front(), at(p).back()) > 0 || at(p).size() < 3) return false;
                                       add_loop({p});
                                       return true;
                                   }),
                    loose.end());
    }

    // An end that touches a line or an arc between its ends divides it there.
    void split(std::vector<int>& loose) {
        std::vector<Box> boxes;
        for (int p : loose) boxes.push_back(box_of(at(p), tol_));
        std::vector<std::vector<Pt>> cuts(loose.size());
        std::vector<std::array<char, 2>> held(loose.size(), {0, 0}); // ends that have another end on them
        pairs(boxes, [&](int i, int k) {
            for (int s = 0; s < 2; s++)
                for (int t = 0; t < 2; t++)
                    if (dist(s ? at(loose[i]).back() : at(loose[i]).front(),
                             t ? at(loose[k]).back() : at(loose[k]).front()) <= tol_)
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
                if (a.kind == PIECE_CURVE) continue;
                for (Pt e : {at(loose[k]).front(), at(loose[k]).back()})
                    if (dist(e, a.points.front()) > tol_ && dist(e, a.points.back()) > tol_ &&
                        away(e, a.points) <= tol_ && !too_long(i, e))
                        cuts[i].push_back(e);
            }
        });
        for (size_t i = 0, n = loose.size(); i < n; i++) {
            if (cuts[i].empty()) continue;
            const std::vector<int> parts = divide(loose[i], cuts[i]);
            loose.insert(loose.end(), parts.begin() + 1, parts.end());
        }
    }

    // Cuts a line or an arc at these places. The parts in order, the first keeps the number of the piece.
    std::vector<int> divide(int piece, const std::vector<Pt>& cuts) {
        const DrawingPiece whole = out_.pieces[piece];
        const Circle c = whole.kind == PIECE_ARC ? circle_of(whole.points) : Circle{};
        const Pt o = whole.points[0],
                 d = (1 / std::max(1e-300, dist(o, whole.points.back()))) * (whole.points.back() - o);
        const double end = whole.kind == PIECE_ARC ? c.sweep : dist(o, whole.points.back()),
                     least = whole.kind == PIECE_ARC ? tol_ / c.radius : tol_;
        std::vector<double> places{0, end};
        for (Pt p : cuts)
            places.push_back(whole.kind == PIECE_ARC
                                 ? std::fmod(std::atan2(p.y - c.middle.y, p.x - c.middle.x) - c.from + 2 * TURN, TURN)
                                 : dot(p - o, d));
        std::sort(places.begin(), places.end());
        std::vector<int> parts;
        for (size_t k = 1, from = 0; k < places.size(); k++) {
            if (places[k] - places[from] <= least) continue;
            DrawingPiece part{whole.kind, whole.source, true, -1, {o + places[from] * d, o + places[k] * d}};
            if (whole.kind == PIECE_ARC)
                part.points = points_of({c.middle, c.radius, c.from + places[from], places[k] - places[from]}, tol_);
            if (parts.empty()) {
                out_.pieces[piece] = part;
                parts.push_back(piece);
            } else {
                parts.push_back(static_cast<int>(out_.pieces.size()));
                out_.pieces.push_back(part);
            }
            from = k;
        }
        return parts.empty() ? std::vector<int>{piece} : parts;
    }

    // Moves the end of a line to a point on the same straight line.
    bool reaches(DrawingPiece& line, Pt& end, Pt to) const {
        if (line.kind != PIECE_LINE) return false;
        const Pt d = line.points[1] - line.points[0];
        if (std::fabs(cross(to - line.points[0], d)) > tol_ * std::sqrt(dot(d, d)) || dot(d, d) < 4 * gap_ * gap_)
            return false;
        end = to;
        line.changed = true;
        return true;
    }

    // node_[2 i] and node_[2 i + 1]: where loose piece i begins and ends.
    void join_ends(std::vector<int>& loose) {
        std::vector<Pt> ends;
        for (int p : loose) {
            ends.push_back(at(p).front());
            ends.push_back(at(p).back());
        }
        Union same(ends.size());
        struct Near {
            double d;
            int a, b;
        };
        std::vector<Near> near;
        std::vector<Box> boxes;
        for (Pt e : ends) boxes.push_back(box_of({e}, 0.5 * gap_));
        pairs(boxes, [&](int a, int b) {
            const double d = dist(ends[a], ends[b]);
            if (d <= tol_)
                same.join(a, b);
            else if (d <= gap_)
                near.push_back({d, std::min(a, b), std::max(a, b)});
        });
        std::vector<int> count(ends.size(), 0);
        for (size_t e = 0; e < ends.size(); e++) count[same.root(static_cast<int>(e))]++;
        std::sort(near.begin(), near.end(), [](const Near& x, const Near& y) {
            return x.d != y.d ? x.d < y.d : x.a != y.a ? x.a < y.a : x.b < y.b;
        });
        for (const Near& n : near) {
            if (count[same.root(n.a)] != 1 || count[same.root(n.b)] != 1) continue;
            const int i = loose[n.a / 2], k = loose[n.b / 2];
            if (i == k && length(at(i)) < 4 * gap_) continue;
            DrawingPiece &a = out_.pieces[i], &b = out_.pieces[k];
            Pt &p = n.a % 2 ? a.points.back() : a.points.front(), &q = n.b % 2 ? b.points.back() : b.points.front();
            mark(MARK_CLOSED, 0.5 * (p + q));
            count[same.root(n.a)] = count[same.root(n.b)] = 2;
            // A line that points to the other end is made longer or shorter, two lines meet in their corner, anything else gets a
            // short line in between.
            if (i != k && (reaches(a, p, q) || reaches(b, q, p))) {
                same.join(n.a, n.b);
                continue;
            }
            if (i != k && a.kind == PIECE_LINE && b.kind == PIECE_LINE) {
                const Pt u = a.points[1] - a.points[0], v = b.points[1] - b.points[0];
                const double c = cross(u, v);
                if (std::fabs(c) > 0.05 * std::sqrt(dot(u, u) * dot(v, v))) {
                    const Pt corner = p + (cross(q - p, v) / c) * u;
                    if (dist(corner, p) <= 2 * gap_ && dist(corner, q) <= 2 * gap_) {
                        p = q = corner;
                        a.changed = b.changed = true;
                        same.join(n.a, n.b);
                        continue;
                    }
                }
            }
            const DrawingPiece bridge{PIECE_LINE, -1, true, -1, {p, q}};
            loose.push_back(static_cast<int>(out_.pieces.size()));
            same.up.push_back(same.root(n.a));
            same.up.push_back(same.root(n.b));
            out_.pieces.push_back(bridge);
        }
        for (size_t e = 0; e < 2 * loose.size(); e++) node_.push_back(same.root(static_cast<int>(e)));
    }

    // Closed chains out of the loose pieces: around every group the outer boundary. What is left inside or hangs on it stays open.
    void trace(const std::vector<int>& loose) {
        const int n = static_cast<int>(loose.size());
        std::map<int, std::vector<int>> ends; // by node: 2 i = piece i leaves here with its start, 2 i + 1 with its end
        for (int e = 0; e < 2 * n; e++) ends[node_[e]].push_back(e);
        std::vector<char> hanging(n, 0);
        std::vector<int> stack;
        const auto single = [&](int node) {
            return std::count_if(ends[node].begin(), ends[node].end(), [&](int e) { return !hanging[e / 2]; }) == 1;
        };
        for (const auto& e : ends)
            if (single(e.first)) stack.push_back(e.first);
        while (!stack.empty()) {
            const int node = stack.back();
            stack.pop_back();
            if (!single(node)) continue;
            for (int e : ends[node])
                if (!hanging[e / 2]) {
                    hanging[e / 2] = 1;
                    stack.push_back(node_[e ^ 1]);
                    break;
                }
        }
        const auto line = [&](int e) {
            std::vector<Pt> p = at(loose[e / 2]);
            if (e % 2) std::reverse(p.begin(), p.end());
            return p;
        };
        const auto direction = [&](int e) {
            const auto p = line(e);
            return std::atan2(p[1].y - p[0].y, p[1].x - p[0].x);
        };
        std::vector<int> next(2 * n, -1), face(2 * n, -1);
        Union group(2 * n);
        for (auto& [node, list] : ends) {
            std::vector<std::pair<double, int>> around;
            for (int e : list)
                if (!hanging[e / 2]) around.push_back({direction(e), e});
            std::sort(around.begin(), around.end());
            // Arriving against e the walk goes on with the next one clockwise: the area lies on its left.
            for (size_t i = 0; i < around.size(); i++)
                next[around[i].second ^ 1] = around[(i + around.size() - 1) % around.size()].second;
            for (size_t i = 1; i < around.size(); i++) group.join(around[0].second, around[i].second);
            if (around.size() > 2) branch_.push_back(line(around[0].second)[0]);
        }
        for (int p = 0; p < n; p++) group.join(2 * p, 2 * p + 1);
        std::map<int, std::pair<double, int>> outer; // by group: least area and first piece of the boundary around it
        for (int e = 0; e < 2 * n; e++) {
            if (hanging[e / 2] || face[e] >= 0) continue;
            double area = 0;
            const Pt o = line(e)[0];
            for (int k = e; face[k] < 0; k = next[k]) {
                face[k] = e;
                const auto p = line(k);
                for (size_t i = 1; i < p.size(); i++) area += 0.5 * cross(p[i - 1] - o, p[i] - o);
            }
            const auto found = outer.try_emplace(group.root(e), area, e).first;
            if (area < found->second.first) found->second = {area, e};
        }
        std::vector<char> used(n, 0);
        for (const auto& g : outer) {
            const int first = g.second.second;
            std::vector<int> walk;
            for (int k = first, begin = 1; begin || k != first; k = next[k], begin = 0) {
                if (face[k ^ 1] == first) continue; // a line between two parts, passed twice
                walk.push_back(k);
                // Back at a place it has been at: a loop of its own.
                for (size_t i = 0; i < walk.size(); i++)
                    if (node_[walk[i]] == node_[k ^ 1]) {
                        std::vector<int> pieces;
                        for (size_t j = i; j < walk.size(); j++) {
                            const int p = loose[walk[j] / 2];
                            pieces.push_back(walk[j] % 2 ? ~p : p);
                            used[walk[j] / 2] = 1;
                        }
                        walk.resize(i);
                        add_loop(pieces);
                        break;
                    }
            }
        }
        // The rest, joined where exactly two pieces meet.
        std::map<int, std::vector<int>> rest;
        for (int e = 0; e < 2 * n; e++)
            if (!used[e / 2]) rest[node_[e]].push_back(e);
        const auto follow = [&](int e) {
            std::vector<int> pieces;
            while (!used[e / 2]) {
                used[e / 2] = 1;
                pieces.push_back(e % 2 ? ~loose[e / 2] : loose[e / 2]);
                const auto& here = rest[node_[e ^ 1]];
                if (here.size() != 2 || ends[node_[e ^ 1]].size() != 2) break;
                e = here[0] == (e ^ 1) ? here[1] : here[0];
            }
            open_.push_back(pieces);
        };
        for (const auto& r : rest)
            if (r.second.size() != 2 || ends[r.first].size() != 2)
                for (int e : r.second)
                    if (!used[e / 2]) follow(e);
        for (int p = 0; p < n; p++)
            if (!used[p]) follow(2 * p);
        for (Pt p : branch_) mark(MARK_BRANCH, p);
    }

    void find_crossings() {
        struct Step {
            int loop, i;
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
            const Pt a = loops_[steps[s].loop][steps[s].i - 1], b = loops_[steps[s].loop][steps[s].i],
                     c = loops_[steps[t].loop][steps[t].i - 1], d = loops_[steps[t].loop][steps[t].i];
            const double u = dist(a, b), v = dist(c, d);
            if (!(u > 0) || !(v > 0)) return;
            const double c1 = cross(b - a, c - a) / u, d1 = cross(b - a, d - a) / u, a1 = cross(d - c, a - c) / v,
                         b1 = cross(d - c, b - c) / v;
            if (c1 * d1 >= 0 || a1 * b1 >= 0 ||
                std::min({std::fabs(c1), std::fabs(d1), std::fabs(a1), std::fabs(b1)}) <= 0.01 * tol_)
                return;
            if (steps[s].loop == steps[t].loop)
                crossing_[steps[s].loop] = 1;
            else
                crossed_.insert(std::minmax(steps[s].loop, steps[t].loop));
            mark(MARK_CROSSING, a + (a1 / (a1 - b1)) * (b - a));
        });
    }

    // Whether most of a line lies inside of a loop; points on the loop do not count.
    bool inside(const std::vector<Pt>& line, size_t loop) const {
        const std::vector<Pt>& r = loops_[loop];
        const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};
        int in = 0, all = 0;
        const double step = length(line) / 17;
        double next = 0.5 * step, before = 0;
        for (size_t i = 1; i < line.size(); i++) {
            const double own = dist(line[i - 1], line[i]);
            for (; next < before + own; next += step) {
                const Pt p = line[i - 1] + ((next - before) / own) * (line[i] - line[i - 1]);
                if (away(p, r) <= tol_) continue;
                all++;
                in += inside_ring(ring, p.x, p.y);
            }
            before += own;
        }
        return 2 * in > all;
    }

    // Whether a loop crosses the one around it and reaches out of it: no hole that could be cut.
    bool reaches_out(int loop, int around) const {
        if (!crossed_.count(std::minmax(loop, around))) return false;
        const auto corner = [&](int of, int in, bool inner) {
            const std::vector<Pt>& r = loops_[in];
            const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};
            return std::any_of(loops_[of].begin(), loops_[of].end(),
                               [&](Pt p) { return inside_ring(ring, p.x, p.y) == inner && away(p, r) > tol_; });
        };
        return corner(loop, around, false) || corner(around, loop, true);
    }

    // A loop that three or more smaller ones lie on, clear of each other: the circle a ring of drill holes is drawn on.
    bool guides(int loop, const std::vector<double>& area) const {
        std::vector<int> on;
        for (const auto& c : crossed_) {
            const int other = c.first == loop ? c.second : c.second == loop ? c.first : -1;
            if (other >= 0 && area[other] < area[loop] &&
                std::none_of(on.begin(), on.end(), [&](int o) { return crossed_.count(std::minmax(o, other)); }))
                on.push_back(other);
        }
        return on.size() >= 3;
    }

    // Open lines of a part, cut where they leave its outline: outside they would engrave the neighbour on the sheet.
    void engrave(const std::vector<int>& pieces, int loop, int outline) {
        const std::vector<Pt>& r = loops_[loop];
        const RingView ring{static_cast<int>(r.size()) - 1, &r[0].x};
        const auto outside = [&](Pt p) { return !inside_ring(ring, p.x, p.y) && away(p, r) > tol_; };
        DrawingChain chain{CHAIN_ENGRAVING, outline, {}};
        const auto close = [&] {
            if (!chain.pieces.empty()) out_.chains.push_back(chain);
            chain.pieces.clear();
        };
        for (int p : pieces) {
            const int own = p < 0 ? ~p : p;
            const std::vector<Pt> line = at(own);
            std::vector<Pt> cuts;
            for (size_t i = 1; i < line.size(); i++) {
                const Box box = box_of({line[i - 1], line[i]});
                for (size_t k = 1; k < r.size(); k++) {
                    if (!meet(box, box_of({r[k - 1], r[k]}))) continue;
                    const Pt u = line[i] - line[i - 1], v = r[k] - r[k - 1];
                    const double a = cross(u, r[k - 1] - line[i - 1]), b = cross(u, r[k] - line[i - 1]),
                                 c = cross(v, line[i - 1] - r[k - 1]), d = cross(v, line[i] - r[k - 1]);
                    if (a * b <= 0 && c * d <= 0 && c != d) cuts.push_back(line[i - 1] + (c / (c - d)) * u);
                }
            }
            if (cuts.empty() || out_.pieces[own].kind == PIECE_CURVE) { // a free curve stays whole
                for (Pt q : cuts)
                    if (std::any_of(line.begin(), line.end(), outside)) mark(MARK_CROSSING, q);
                chain.pieces.push_back(p);
                continue;
            }
            const auto middle = [&](int part) {
                const auto& l = at(part);
                return l.size() == 2 ? 0.5 * (l[0] + l[1]) : l[l.size() / 2];
            };
            const DrawingPiece whole = out_.pieces[own];
            std::vector<int> parts = divide(own, cuts);
            if (std::none_of(parts.begin(), parts.end(), [&](int part) { return outside(middle(part)); })) {
                out_.pieces[own] = whole; // it only touches the outline
                out_.pieces.resize(out_.pieces.size() - (parts.size() - 1));
                chain.pieces.push_back(p);
                continue;
            }
            if (p < 0) std::reverse(parts.begin(), parts.end());
            for (int part : parts) {
                const int role = outside(middle(part)) ? CHAIN_OPEN : CHAIN_ENGRAVING;
                if (role != chain.role) {
                    if (!chain.pieces.empty()) mark(MARK_CROSSING, p < 0 ? at(part).back() : at(part).front());
                    close();
                    chain.role = role;
                    chain.outline = role == CHAIN_OPEN ? -1 : outline;
                }
                chain.pieces.push_back(p < 0 ? ~part : part);
            }
        }
        close();
    }

    // One rectangle holds every other closed chain and has parts in its holes: maybe the border of the paper. Only a question.
    void ask_paper(const std::vector<int>& order, const std::vector<int>& depth) {
        int outer = -1, within = 0;
        for (int l : order) {
            if (depth[l] >= 2) within++;
            if (crossing_[l] || depth[l] > 0) continue;
            if (outer >= 0) return;
            outer = l;
        }
        if (outer < 0 || within == 0) return;
        const std::vector<Pt>& r = loops_[outer];
        const Box box = box_of(r);
        const double area = std::fabs(ring_area({static_cast<int>(r.size()) - 1, &r[0].x})),
                     all = (box.x1 - box.x0) * (box.y1 - box.y0);
        if (area > 0.999 * all) mark(MARK_PAPER, r[0]);
    }

    void sort() {
        static_assert(sizeof(Pt) == 2 * sizeof(double), "points are read as x, y");
        std::vector<int> order(loops_.size()), place(loops_.size(), -1), depth(loops_.size(), 0);
        std::vector<double> area;
        std::vector<Box> boxes;
        for (const auto& r : loops_) {
            area.push_back(std::fabs(ring_area({static_cast<int>(r.size()) - 1, &r[0].x})));
            boxes.push_back(box_of(r, tol_));
        }
        std::iota(order.begin(), order.end(), 0);
        parent_.assign(loops_.size(), -1);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return area[a] > area[b]; });
        const auto around = [&](const std::vector<Pt>& line, size_t before) {
            const Box own = box_of(line);
            for (size_t k = before; k-- > 0;)
                if (!crossing_[order[k]] && meet(boxes[order[k]], own) && inside(line, order[k])) return order[k];
            return -1;
        };
        for (size_t k = 0; k < order.size(); k++) {
            const int l = order[k];
            int in = crossing_[l] ? -1 : around(loops_[l], k);
            if (in >= 0 && depth[in] % 2 == 0 && reaches_out(l, in)) {
                crossing_[l] = 1;
                in = -1;
            }
            DrawingChain chain{crossing_[l] ? CHAIN_CROSSING : CHAIN_OUTLINE, -1, chains_[l]};
            if (in >= 0 && depth[in] % 2 == 0 && guides(l, area)) {
                crossing_[l] = 1;
                chain.role = CHAIN_ENGRAVING;
                chain.outline = place[in];
                out_.chains.push_back(chain);
                continue;
            }
            if (in >= 0) depth[l] = depth[in] + 1;
            parent_[l] = in;
            place[l] = static_cast<int>(out_.chains.size());
            if (depth[l] % 2) {
                chain.role = CHAIN_HOLE;
                chain.outline = place[in];
            } else if (!crossing_[l])
                chain.outline = place[l];
            out_.chains.push_back(chain);
        }
        ask_paper(order, depth);
        std::vector<std::vector<Pt>> lines;
        std::vector<int> in; // the outline or hole around every open chain
        for (const auto& pieces : open_) {
            lines.push_back(line_of(pieces));
            in.push_back(around(lines.back(), order.size()));
        }
        const std::vector<char> note = keep_ ? std::vector<char>(open_.size(), 0) : notes(lines, depth);
        std::vector<int> outside;
        for (size_t c = 0; c < open_.size(); c++) {
            if (note[c])
                out_.chains.push_back({CHAIN_NOTE, -1, open_[c]});
            else if (in[c] >= 0 && depth[in[c]] % 2 == 0)
                engrave(open_[c], in[c], place[in[c]]);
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

    // Open lines that explain the drawing: which chains are pointers to a hole or a text, or centre marks of holes.
    std::vector<char> notes(const std::vector<std::vector<Pt>>& lines, const std::vector<int>& depth) const {
        // of the radius; of the part
        constexpr double NEAR_HOLE = 1.15, AT_CENTRE = 0.1, MARK_REACH = 2.2, OVER_EDGE = 0.02;
        const int n = static_cast<int>(lines.size()), loops = static_cast<int>(loops_.size());
        const auto end = [&](int e) { return e % 2 ? lines[e / 2].back() : lines[e / 2].front(); };
        const auto straight = [&](int c) {
            return dist(lines[c].front(), lines[c].back()) > 0.9999 * length(lines[c]);
        };

        std::vector<Pt> middle(loops);
        std::vector<double> radius(loops, 0), slack(loops, 0); // radius 0 = no round hole
        for (int l = 0; l < loops; l++) {
            slack[l] = OVER_EDGE * loop_boxes_[depth[l] % 2 && parent_[l] >= 0 ? parent_[l] : l].diagonal();
            if (crossing_[l] || depth[l] % 2 == 0) continue;
            middle[l] = centre(l);
            double low = std::numeric_limits<double>::infinity(), high = 0;
            for (Pt p : loops_[l]) {
                low = std::min(low, dist(p, middle[l]));
                high = std::max(high, dist(p, middle[l]));
            }
            if (loops_[l].size() > 6 && high - low <= 0.03 * high + 2 * tol_) radius[l] = 0.5 * (low + high);
        }

        // What every end meets: other ends, a round hole, material or not.
        std::vector<Box> boxes;
        for (int e = 0; e < 2 * n; e++) boxes.push_back(box_of({end(e)}, 0.5 * gap_));
        for (int l = 0; l < loops; l++)
            boxes.push_back(box_of({{loop_boxes_[l].x0, loop_boxes_[l].y0}, {loop_boxes_[l].x1, loop_boxes_[l].y1}},
                                   std::max(slack[l], (NEAR_HOLE - 1) * radius[l])));
        Union group(n);
        std::vector<int> meets(2 * n, 0), foot(2 * n, -1), within(2 * n, 0);
        std::vector<char> by_edge(2 * n, 0), at_edge(2 * n, 0);
        pairs(boxes, [&](int a, int b) {
            if (a > b) std::swap(a, b);
            if (a >= 2 * n) return;
            if (b < 2 * n) {
                if (dist(end(a), end(b)) > gap_) return;
                meets[a]++;
                meets[b]++;
                group.join(a / 2, b / 2);
                return;
            }
            const int l = b - 2 * n;
            if (crossing_[l]) return;
            const std::vector<Pt>& r = loops_[l];
            const Pt p = end(a);
            within[a] += inside_ring({static_cast<int>(r.size()) - 1, &r[0].x}, p.x, p.y);
            const double d = away(p, r);
            if (d <= slack[l]) by_edge[a] = 1;
            if (d <= gap_) at_edge[a] = 1;
            if (radius[l] > 0 && dist(p, middle[l]) <= NEAR_HOLE * radius[l] &&
                (foot[a] < 0 || radius[l] < radius[foot[a]]))
                foot[a] = l;
        });

        struct Group {
            std::vector<int> chains;
            int feet = 0, off = 0, on = 0;
            bool centre = false, held = false, lead = false;
        };
        std::map<int, Group> groups;
        std::vector<char> centred(loops, 0);
        for (int c = 0; c < n; c++) {
            Group& g = groups[group.root(c)];
            g.chains.push_back(c);
            for (int e : {2 * c, 2 * c + 1}) {
                const bool material = within[e] % 2 != 0, off = !material && !by_edge[e];
                if (foot[e] >= 0) {
                    g.feet++;
                    if (dist(end(e), middle[foot[e]]) <= AT_CENTRE * radius[foot[e]]) {
                        g.centre = true;
                        centred[foot[e]] = 1;
                    }
                } else {
                    g.off += off;
                    if (!meets[e]) {
                        g.on += material && !by_edge[e];
                        g.held |= at_edge[e] != 0;
                    }
                }
            }
        }
        // A cross of two lines through the middle of a hole of any shape.
        boxes.clear();
        std::vector<int> holes;
        for (int c = 0; c < n; c++)
            boxes.push_back(straight(c) ? box_of({lines[c].front(), lines[c].back()}) : Box{0, 0, 0, 0});
        for (int l = 0; l < loops; l++)
            if (!crossing_[l] && depth[l] % 2) {
                holes.push_back(l);
                boxes.push_back(box_of({centre(l)}));
            }
        std::vector<std::vector<int>> through(holes.size());
        pairs(boxes, [&](int a, int b) {
            if (a > b) std::swap(a, b);
            if (a >= n || b < n || !straight(a)) return;
            const Box& h = loop_boxes_[holes[b - n]];
            const Pt p = lines[a].front(), q = lines[a].back(), m = centre(holes[b - n]);
            const double low = 0.5 * std::min(h.x1 - h.x0, h.y1 - h.y0),
                         high = 0.5 * std::max(h.x1 - h.x0, h.y1 - h.y0);
            if (std::max(dist(p, m), dist(q, m)) <= 3 * high &&
                std::fabs(cross(q - p, m - p)) <= AT_CENTRE * low * dist(p, q))
                through[b - n].push_back(a);
        });
        for (size_t k = 0; k < holes.size(); k++)
            for (int a : through[k])
                for (int b : through[k]) {
                    const Pt u = lines[a].back() - lines[a].front(), v = lines[b].back() - lines[b].front();
                    if (std::fabs(dot(u, v)) > 0.05 * std::fabs(cross(u, v))) continue;
                    groups[group.root(a)].centre = groups[group.root(b)].centre = true;
                    centred[holes[k]] = 1;
                }
        bool leads = false;
        for (auto& [root, g] : groups) {
            // From a hole to a place away from the part, or from inside of the part to outside. A line that leaves the part at both ends
            // is none: bending lines are drawn like that.
            g.lead = g.off > 0 && (g.feet > 0 || (g.chains.size() <= 4 && g.on > 0));
            leads |= g.lead && g.feet > 0;
        }
        // Where a drawing has such pointers, lines that go on from hole to hole belong to them; one line between two holes or from a hole
        // to the edge of the part does not.
        if (leads) {
            Union joined(n);
            std::vector<int> first(loops, -1);
            for (const auto& [root, g] : groups)
                if (!g.held)
                    for (int c : g.chains)
                        for (int e : {2 * c, 2 * c + 1})
                            if (foot[e] >= 0) {
                                if (first[foot[e]] < 0)
                                    first[foot[e]] = root;
                                else
                                    joined.join(first[foot[e]], root);
                            }
            struct Net {
                int feet = 0;
                bool bent = false, lead = false;
            };
            std::map<int, Net> nets;
            for (const auto& [root, g] : groups) {
                Net& net = nets[joined.root(root)];
                net.bent |= net.feet > 0 || g.chains.size() > 1 || !straight(g.chains[0]);
                net.feet += g.feet;
                net.lead |= g.lead;
            }
            for (auto& [root, g] : groups) {
                const Net& net = nets[joined.root(root)];
                g.lead |= !g.held && g.feet > 0 && (net.lead || (net.bent && net.feet > 1));
            }
        }
        std::vector<char> out(n, 0);
        for (const auto& [root, g] : groups)
            if (g.lead || g.centre)
                for (int c : g.chains) out[c] = 1;
        // The short lines a centre mark goes on with after a gap.
        for (int l = 0; l < loops; l++) {
            if (!centred[l] || !(radius[l] > 0)) continue;
            const Pt m = middle[l];
            for (int c = 0; c < n; c++) {
                const Pt a = lines[c].front(), b = lines[c].back();
                if (!out[c] && std::max(dist(a, m), dist(b, m)) <= MARK_REACH * radius[l] &&
                    std::fabs(cross(b - a, m - a)) <= AT_CENTRE * radius[l] * dist(a, b) && straight(c))
                    out[c] = 1;
            }
        }
        return out;
    }

    // Dashed outlines: rows of short lines that lead back to their beginning, with a gap at every end. Only the gap to set is found.
    std::vector<char> dashes(const std::vector<std::vector<Pt>>& lines, const std::vector<int>& chains) {
        constexpr int LEAST = 6; // gaps; a square that is open at its corners is not dashed
        const int n = static_cast<int>(chains.size());
        std::vector<char> found(n, 0);
        if (n < LEAST) return found;
        std::vector<Pt> ends;
        for (int c : chains) {
            ends.push_back(lines[c].front());
            ends.push_back(lines[c].back());
        }
        PointTree tree(ends);
        for (int e = 0; e < 2 * n; e++) tree.switch_on(e, true);
        std::vector<int> next(2 * n);
        for (int e = 0; e < 2 * n; e++) {
            tree.switch_on(e, false);
            tree.switch_on(e ^ 1, false);
            next[e] = tree.nearest(ends[e]);
            tree.switch_on(e, true);
            tree.switch_on(e ^ 1, true);
        }
        std::vector<char> seen(n, 0);
        for (int c = 0; c < n; c++) {
            if (seen[c]) continue;
            std::vector<int> row;
            std::vector<double> gaps;
            double drawn = 0, open = 0;
            int e = 2 * c;
            bool round = false;
            while (next[next[e]] == e) {
                row.push_back(e / 2);
                seen[e / 2] = 1;
                drawn += length(lines[chains[e / 2]]);
                gaps.push_back(dist(ends[e], ends[next[e]]));
                open += gaps.back();
                e = next[e] ^ 1;
                if (e / 2 == c) {
                    round = e == 2 * c;
                    break;
                }
                if (seen[e / 2]) break;
            }
            if (!round || static_cast<int>(gaps.size()) < LEAST || open > drawn) continue;
            const double most = *std::max_element(gaps.begin(), gaps.end());
            std::nth_element(gaps.begin(), gaps.begin() + gaps.size() / 2, gaps.end());
            if (most > 3 * gaps[gaps.size() / 2]) continue;
            for (int k : row) found[k] = 1;
            mark(MARK_DASHED, 0.5 * (ends[2 * c] + ends[next[2 * c]]));
            out_.dashes = std::max(out_.dashes, round_up(most));
        }
        return found;
    }
    static double round_up(double v) {
        const double ten = std::pow(10, std::floor(std::log10(v)));
        for (double step : {1.0, 1.2, 1.5, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0})
            if (step * ten >= 1.001 * v) return step * ten;
        return 10 * ten;
    }

    double tol_, gap_;
    bool keep_;
    Drawing out_;
    std::vector<std::vector<Pt>> loops_; // closed chains as lines, like chains_
    std::vector<Box> loop_boxes_;
    std::vector<std::vector<int>> chains_, open_;
    std::vector<char> crossing_;
    std::vector<int> parent_;               // the loop around every loop
    std::set<std::pair<int, int>> crossed_; // two loops that cross
    std::vector<int> node_;
    std::vector<Pt> branch_;
};

// The border of the paper around a drawing. A plate can be a rectangle too, so two signs out of four are asked for, one of them ticks
// or a title block: a second line inside along all sides, ticks on the sides, a ruled block in a corner, the shape of a paper size.
class Frame {
public:
    Frame(const Box& box, const std::vector<DrawingPiece>& input, double tolerance)
        : box_(box), input_(input), tol_(tolerance), least_(std::min(box.x1 - box.x0, box.y1 - box.y0)) {
        const Box wide = box_of({{box.x0, box.y0}, {box.x1, box.y1}}, tol_);
        for (size_t i = 0; i < input.size(); i++)
            if (std::all_of(input[i].points.begin(), input[i].points.end(), [&](Pt p) { return wide.holds(p); }))
                own_.push_back(static_cast<int>(i));
        const bool twice = second_line(), ticked = ticks(), titled = title();
        found_ = (ticked || titled) && twice + ticked + titled + paper_size() >= 2;
    }
    bool found() const { return found_; }

    // The pieces of the frame: between its two lines, ticks, and all in the title block.
    std::vector<int> pieces() const {
        std::vector<int> out;
        for (int i : own_) {
            const std::vector<Pt>& p = input_[i].points;
            bool in = std::all_of(p.begin(), p.end(), [&](Pt q) { return title_.holds(q); });
            for (int s = 0; s < 4 && !in; s++)
                in =
                    tick(i, s) || std::all_of(p.begin(), p.end(), [&](Pt q) { return deep(q, s) <= inner_[s] + tol_; });
            if (in) out.push_back(i);
        }
        return out;
    }

private:
    // Sides: 0 left, 1 right, 2 bottom, 3 top. How far from the side, and how far along it.
    double deep(Pt p, int s) const {
        return s == 0 ? p.x - box_.x0 : s == 1 ? box_.x1 - p.x : s == 2 ? p.y - box_.y0 : box_.y1 - p.y;
    }
    double along(Pt p, int s) const { return s < 2 ? p.y - box_.y0 : p.x - box_.x0; }
    double side(int s) const { return s < 2 ? box_.y1 - box_.y0 : box_.x1 - box_.x0; }
    bool line(int i) const { return input_[i].points.size() == 2; }
    bool parallel(int i, int s) const {
        return line(i) && std::fabs(deep(input_[i].points[0], s) - deep(input_[i].points[1], s)) <= tol_;
    }

    struct Row {
        double depth;
        std::vector<std::pair<double, double>> parts;
    };
    // Lines along a side, by their distance from it.
    std::vector<Row> rows(int s, double from, double to) const {
        std::vector<std::pair<double, int>> found;
        for (int i : own_)
            if (parallel(i, s)) {
                const double d = deep(input_[i].points[0], s);
                if (d > from && d <= to) found.push_back({d, i});
            }
        std::sort(found.begin(), found.end());
        std::vector<Row> out;
        for (const auto& [d, i] : found) {
            if (out.empty() || d - out.back().depth > tol_) out.push_back({d, {}});
            out.back().parts.push_back(std::minmax(along(input_[i].points[0], s), along(input_[i].points[1], s)));
        }
        for (Row& r : out) std::sort(r.parts.begin(), r.parts.end());
        return out;
    }

    bool second_line() {
        int full = 0, enough = 0;
        double inner[4];
        for (int s = 0; s < 4; s++) {
            double best = 0;
            for (const Row& r : rows(s, 2 * tol_, 0.12 * least_)) {
                double sum = 0, reach = 0;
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
        if (full < 3 || enough < 4) return false;
        std::copy(inner, inner + 4, inner_);
        return true;
    }

    bool tick(int i, int s) const {
        if (!line(i)) return false;
        const Pt a = input_[i].points[0], b = input_[i].points[1];
        const double long_ = dist(a, b), near = std::min(deep(a, s), deep(b, s));
        return std::fabs(along(a, s) - along(b, s)) <= tol_ && long_ > 2 * tol_ && long_ <= 0.06 * least_ &&
               near <= inner_[s] + tol_;
    }
    bool ticks() const {
        int sides = 0, all = 0;
        for (int s = 0; s < 4; s++) {
            const auto n = std::count_if(own_.begin(), own_.end(), [&](int i) { return tick(i, s); });
            sides += n > 0;
            all += static_cast<int>(n);
        }
        return sides >= 3 && all >= 4;
    }

    bool title() {
        constexpr int RULED = 3;
        double best = 0;
        for (int x = 0; x < 2; x++)
            for (int y = 2; y < 4; y++) {
                // How far a row runs from the other side of the corner without a gap.
                const auto reach = [&](const Row& r, int from) {
                    std::vector<std::pair<double, double>> parts = r.parts;
                    if (from % 2) {
                        for (auto& q : parts) q = {side(r_side(from)) - q.second, side(r_side(from)) - q.first};
                        std::sort(parts.begin(), parts.end());
                    }
                    double to = inner_[from] + tol_;
                    for (const auto& [a, b] : parts) {
                        if (a > to + tol_) break;
                        to = std::max(to, b);
                    }
                    return to;
                };
                const auto level = rows(y, inner_[y] + tol_, 0.4 * side(x)),
                           upright = rows(x, inner_[x] + tol_, side(y));
                for (const Row& l : level) {
                    const double wide = reach(l, x);
                    for (const Row& u : upright) {
                        const bool whole = u.depth >= side(y) - inner_[1 - x] - tol_; // as wide as the frame
                        if (u.depth > wide + tol_ || (!whole && reach(u, y) < l.depth - tol_)) continue;
                        const double area = u.depth * l.depth;
                        if (area <= best || area > 0.3 * box_.area()) continue;
                        Box b;
                        b.add({x ? box_.x1 : box_.x0, y == 3 ? box_.y1 : box_.y0});
                        b.add({x ? box_.x1 - u.depth : box_.x0 + u.depth,
                               y == 3 ? box_.y1 - l.depth : box_.y0 + l.depth});
                        b = box_of({{b.x0, b.y0}, {b.x1, b.y1}}, tol_);
                        const auto ruled = std::count_if(own_.begin(), own_.end(), [&](int i) {
                            if (!parallel(i, x) && !parallel(i, y)) return false;
                            const Pt p = input_[i].points[0], q = input_[i].points[1], m = 0.5 * (p + q);
                            return b.holds(p) && b.holds(q) && deep(m, x) > inner_[x] + 2 * tol_ &&
                                   deep(m, x) < u.depth - 2 * tol_ && deep(m, y) > inner_[y] + 2 * tol_ &&
                                   deep(m, y) < l.depth - 2 * tol_;
                        });
                        if (ruled >= RULED) {
                            best = area;
                            title_ = b;
                        }
                    }
                }
            }
        return best > 0;
    }
    // a side that is as long as the way across from side s
    static int r_side(int s) { return s < 2 ? 2 : 0; }

    bool paper_size() const {
        const double shape = std::max(side(0), side(2)) / least_;
        for (double s : {std::sqrt(2.0), 11 / 8.5, 17.0 / 11})
            if (std::fabs(shape / s - 1) < 0.015) return true;
        return false;
    }

    Box box_, title_;
    const std::vector<DrawingPiece>& input_;
    double tol_, least_, inner_[4] = {0, 0, 0, 0};
    std::vector<int> own_;
    bool found_ = false;
};

// Rectangles that hold other closed chains, in a drawing that was sorted already.
std::vector<Box> borders(const Drawing& d) {
    std::vector<char> holds(d.chains.size(), 0);
    for (const DrawingChain& c : d.chains)
        if (c.role == CHAIN_HOLE && c.outline >= 0) holds[c.outline] = 1;
    Box all;
    for (const DrawingPiece& p : d.pieces)
        for (Pt q : p.points) all.add(q);
    std::vector<Box> out;
    for (size_t k = 0; k < d.chains.size(); k++) {
        if (!holds[k]) continue;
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
            std::fabs(ring_area({static_cast<int>(ring.size()) - 1, &ring[0].x})) > 0.999 * b.area())
            out.push_back(b);
    }
    return out;
}

} // namespace

Drawing repair_drawing(const std::vector<DrawingPiece>& input, double tolerance, double gap, bool keep_notes) {
    Drawing all = Repair(tolerance, gap, keep_notes).run(input);
    if (keep_notes) return all;
    std::vector<char> out(input.size(), 0);
    std::vector<Pt> corners;
    for (const Box& b : borders(all)) {
        const Frame frame(b, input, tolerance);
        if (!frame.found()) continue;
        corners.push_back({b.x0, b.y1});
        for (int i : frame.pieces()) out[i] = 1;
    }
    if (corners.empty()) return all;
    std::set<int> partly; // closed curves stay whole
    for (size_t i = 0; i < input.size(); i++)
        if (!out[i]) partly.insert(input[i].closed_curve);
    std::vector<DrawingPiece> rest;
    for (size_t i = 0; i < input.size(); i++) {
        if (out[i] && input[i].closed_curve >= 0 && partly.count(input[i].closed_curve)) out[i] = 0;
        if (!out[i]) rest.push_back(input[i]);
    }
    Drawing d = Repair(tolerance, gap, keep_notes).run(rest);
    if (std::none_of(d.chains.begin(), d.chains.end(), [](const DrawingChain& c) { return c.role == CHAIN_OUTLINE; }))
        return all;
    for (size_t i = 0; i < input.size(); i++) {
        if (!out[i] || input[i].points.size() < 2) continue;
        d.chains.push_back({CHAIN_FRAME, -1, {static_cast<int>(d.pieces.size())}});
        d.pieces.push_back(input[i]);
    }
    for (Pt p : corners) d.marks.push_back({MARK_FRAME, p});
    return d;
}

} // namespace on_core
