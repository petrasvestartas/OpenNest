#pragma once
#include "point_tree.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <numeric>
#include <utility>
#include <vector>

// The order of cutting lines on one sheet with short empty moves in between.
//
// The nearest next line first, then changes that shorten the way, until none is left:
//   - a run of lines is cut the other way round, or at another time;
//   - a closed line starts at another of its corners;
//   - two lines that meet trade their second halves. In a connected drawing with 2k odd nodes the least number of lines
//     is k, whichever nodes they join. A run of lines becomes a loop when its last end is connected with its first
//     start, and every loop can be cut on the way past a node it has in common with another line.
// The number of lines and the length to cut never change, and what lies inside a part stays before
// its border.
namespace on_core {

struct OrderLine {
    std::vector<int>
        nodes; // positions in the points; an open line needs every node where it meets another one
    bool closed = false;
    int group = 0; // connected lines have the same group
    int source = -1;
};

class CutPath {
public:
    // parent: per group the one that must wait for it, or -1. share: of the time, for one of
    // several sheets.
    CutPath(
        const std::vector<Pt>& points,
        std::vector<OrderLine> lines,
        const std::vector<int>& parent,
        Pt start,
        double share
    )
        : pts(points), line(std::move(lines)), parent(parent), start(start), nested(false) {
        for (const int g : parent)
            nested = nested || g >= 0;

        Box all;

        for (const OrderLine& l : line)
            for (const int n : l.nodes)
                all.add(pts[n]);

        if (line.empty())
            least = 0;
        else
            least = 1e-9 * all.diagonal();

        for (const OrderLine& l : line)
            size += l.nodes.size();

        budget = static_cast<long long>(share * kImprove) + 300 * static_cast<long long>(size);
        shake_budget = static_cast<long long>(std::min(1.0, 2 * share) * kShake);
    }

    // The lines in cutting order, in cutting direction.
    std::vector<OrderLine> run() {
        nearest_next();
        seen.assign(pts.size(), {-1, -1});
        settle();
        shake();
        std::vector<OrderLine> out;

        for (const int l : seq)
            out.push_back(std::move(line[l]));

        return out;
    }

private:
    static constexpr int kShakes = 200;
    static constexpr long long kShake = 2000000; // steps
    static constexpr long long kImprove = 300000000;

    // places in seq; `to`: the run goes before this place
    struct Change {
        double gain;
        int kind;
        int lo;
        int hi;
        int to;
    };

    enum {
        Reverse,
        Move,
        MoveReversed,
        Loop
    };

    const std::vector<Pt>& pts;
    std::vector<OrderLine> line;
    const std::vector<int>& parent;
    const Pt start;
    bool nested;
    double least = 0; // a change must gain more than this
    size_t size = 0;
    long long budget; // steps, so that the result does not depend on the clock
    long long shake_budget;
    std::vector<int> seq; // line at a place, place of a line
    std::vector<int> place;
    std::vector<std::array<int, 2>> end_of;  // per line: its front and back in `at_end`
    std::vector<std::pair<int, int>> at_end; // per end: line and side
    std::vector<std::pair<int, int>> seen;   // per node: a line of the loop and the position on it

    int count() const {
        return static_cast<int>(seq.size());
    }

    Pt front(int k) const {
        return pts[line[seq[k]].nodes.front()];
    }

    Pt back(int k) const {
        if (k < 0)
            return start;

        return pts[line[seq[k]].nodes.back()];
    }

    // the move to line k
    double jump(int k) const {
        if (k < count())
            return dist(back(k - 1), front(k));

        return 0.0;
    }

    void settle() {
        for (int round = 0; round < 20 && budget > 0; round++) {
            const bool turned = turn_closed();
            const bool shorter = improve();

            if (!turned && !shorter)
                return;
        }
    }

    double travel() const {
        double sum = 0;

        for (int k = 0; k < count(); k++)
            sum += jump(k);

        return sum;
    }

    // Makes a detour and improves again; keeps what got shorter. Finds what no single change does.
    // The detour: two neighbouring runs of lines change places, or a run is cut as a loop on the
    // way.
    void shake() {
        if (count() < 2)
            return;

        budget = std::min(budget, shake_budget);
        unsigned long long state = 1;
        const auto random = [&](int n) {
            state = state * 6364136223846793005ull + 1442695040888963407ull;
            return static_cast<int>((state >> 33) % static_cast<unsigned long long>(n));
        };
        double best = travel();

        for (int k = 0; k < kShakes && budget > 0; k++) {
            int cut[3] = {random(count()), random(count()), random(count() + 1)};
            std::sort(cut, cut + 3);

            if (cut[0] == cut[1] || cut[1] == cut[2])
                continue;

            const std::vector<OrderLine> old_line = line;
            const std::vector<int> old_seq = seq;
            budget -= static_cast<long long>(size);
            bool done;

            if (k % 2)
                done = splice(cut[0], cut[1] - 1);
            else {
                std::rotate(seq.begin() + cut[0], seq.begin() + cut[1], seq.begin() + cut[2]);
                done = allowed(seq);
            }

            if (done)
                settle();

            double now;

            if (done)
                now = travel();
            else
                now = best;

            if (now < best - least)
                best = now;
            else {
                line = old_line;
                seq = old_seq;
            }
        }
    }

    void nearest_next() {
        std::vector<Pt> at;
        std::vector<std::pair<int, int>> from; // line and position on it
        std::vector<int> first;

        for (size_t l = 0; l < line.size(); l++) {
            const std::vector<int>& n = line[l].nodes;
            first.push_back(static_cast<int>(at.size()));
            const int last = static_cast<int>(n.size()) - 1;

            for (int i = 0; i <= last; i += line[l].closed ? 1 : last) {
                if (line[l].closed && i == last)
                    break;

                at.push_back(pts[n[i]]);
                from.push_back({static_cast<int>(l), i});
            }
        }

        first.push_back(static_cast<int>(at.size()));
        PointTree tree(at);
        const int groups = static_cast<int>(parent.size());
        std::vector<int> waiting(groups, 0);
        std::vector<int> left(groups, 0);
        std::vector<std::vector<int>> of_group(groups);

        for (const int g : parent)
            if (g >= 0)
                waiting[g]++;

        for (size_t l = 0; l < line.size(); l++)
            of_group[line[l].group].push_back(static_cast<int>(l));

        const auto set = [&](int l, bool state) {
            for (int i = first[l]; i < first[l + 1]; i++)
                tree.switch_on(i, state);
        };

        for (int g = 0; g < groups; g++) {
            left[g] = static_cast<int>(of_group[g].size());

            if (!waiting[g])
                for (const int l : of_group[g])
                    set(l, true);
        }

        Pt pen = start;

        for (int e; (e = tree.nearest(pen)) >= 0;) {
            const auto [l, i] = from[e];
            set(l, false);

            if (line[l].closed)
                start_at(line[l], i);
            else if (i > 0)
                std::reverse(line[l].nodes.begin(), line[l].nodes.end());

            seq.push_back(l);
            pen = pts[line[l].nodes.back()];
            const int g = line[l].group;

            if (--left[g] == 0 && parent[g] >= 0 && --waiting[parent[g]] == 0)
                for (const int k : of_group[parent[g]])
                    set(k, true);
        }
    }

    static void start_at(OrderLine& l, int i) {
        if (i == 0)
            return;

        l.nodes.pop_back();
        std::rotate(l.nodes.begin(), l.nodes.begin() + i, l.nodes.end());
        l.nodes.push_back(l.nodes[0]);
    }

    // The best start of every closed line between the line before and the one after it.
    bool turn_closed() {
        bool any = false;

        for (int k = 0; k < count(); k++) {
            OrderLine& l = line[seq[k]];

            if (!l.closed)
                continue;

            const Pt a = back(k - 1);
            Pt b;

            if (k + 1 < count())
                b = front(k + 1);
            else
                b = Pt();

            const auto way = [&](int n) {
                return dist(a, pts[n]) + (k + 1 < count() ? dist(pts[n], b) : 0.0);
            };
            int best = 0;
            double best_way = way(l.nodes[0]) - least;

            for (size_t i = 1; i + 1 < l.nodes.size(); i++) {
                const double w = way(l.nodes[i]);

                if (w < best_way) {
                    best = static_cast<int>(i);
                    best_way = w;
                }
            }

            any = any || best > 0;
            start_at(l, best);
        }

        return any;
    }

    // Every change that helps puts a new move in the place of a longer one, so the ends closer than
    // an old move are all there is to look at.
    bool improve() {
        std::vector<Pt> at;
        end_of.assign(line.size(), {-1, -1});
        at_end.clear();

        for (size_t l = 0; l < line.size(); l++)
            for (int side = 0; side < (line[l].closed ? 1 : 2); side++) {
                end_of[l][side] = static_cast<int>(at.size());
                at.push_back(pts[side ? line[l].nodes.back() : line[l].nodes.front()]);
                at_end.push_back({static_cast<int>(l), side});
            }

        const PointTree tree(at);
        place.assign(line.size(), 0);
        renumber(0, count() - 1);
        bool any = false;
        std::vector<Change> found;
        // both ends of a closed line are the same point
        const auto near = [&](Pt p,
                              double r,
                              auto&& front_at,
                              auto&& back_at) {
            tree.near_segment(
                p,
                p,
                r, [&](int e) {
                    budget--;
                    if (!(dist(p, at[e]) < r))
                        return;
                    const auto [l, side] = at_end[e];
                    if (side == 0)
                        front_at(place[l]);
                    if (side == 1 || line[l].closed)
                        back_at(place[l]);
                }
            );
        };

        for (int k = 0, quiet = 0; count() > 0 && quiet < count() && budget > 0;
            k = (k + 1) % count()) {
            found.clear();
            propose(k, near, found);
            std::sort(found.begin(), found.end(), [](const Change& a, const Change& b) {
                if (a.gain != b.gain)
                    return a.gain > b.gain;
                return std::array<int, 4>{a.kind,
                           a.lo,
                           a.hi,
                           a.to} < std::array<int, 4>{b.kind,
                                       b.lo,
                                       b.hi,
                                       b.to};
            });
            bool done = false;

            for (size_t c = 0; c < found.size() && c < 12 && !done && budget > 0; c++)
                done = apply(found[c]);

            any = any || done;

            if (done)
                quiet = 0;
            else
                quiet = quiet + 1;
        }

        return any;
    }

    template <class Near>
    void propose(int k, Near&& near, std::vector<Change>& found) const {
        const int last = count() - 1;
        const auto add = [&](double gain,
                             int kind,
                             int lo,
                             int hi,
                             int to) {
            if (gain > least)
                found.push_back(
                    {gain,
                        kind,
                        lo,
                        hi,
                        to}
                );
        };
        const auto reverse = [&](int lo, int hi) {
            if (lo <= hi)
                add(jump(lo) + jump(hi + 1) - dist(back(lo - 1), back(hi)) -
                        (hi < last ? dist(front(lo), front(hi + 1)) : 0.0),
                    Reverse,
                    lo,
                    hi,
                    0);
        };
        const auto loop = [&](int lo, int hi) {
            if (lo > hi || (lo == 0 && hi == last))
                return;

            add(jump(lo) + jump(hi + 1) - dist(back(hi), front(lo)) -
                    (hi < last ? dist(back(lo - 1), front(hi + 1)) : 0.0),
                Loop,
                lo,
                hi,
                0);
        };
        const double d = jump(k);
        near(
            back(k - 1),
            d,
            [&](int j) {
                if (j > k)
                    loop(k, j - 1);
                else
                    loop(j, k - 1);
            },
            [&](int j) {
                if (j >= k)
                    reverse(k, j);
                else
                    reverse(j + 1, k - 1);
            }
        );
        near(
            front(k),
            d,
            [&](int j) {
                if (j > k)
                    reverse(k, j - 1);
                else
                    reverse(j, k - 1);
            },
            [&](int j) {
                if (j >= k)
                    loop(k, j);
                else
                    loop(j + 1, k - 1);
            }
        );

        for (int hi = k; hi <= last && hi < k + 3; hi++) {
            const double gain =
                jump(k) + jump(hi + 1) - (hi < last ? dist(back(k - 1), front(hi + 1)) : 0.0);

            if (gain <= least)
                continue;

            const auto put = [&](int to, bool turned) { // between to - 1 and to
                if (to >= k && to <= hi + 1)
                    return;

                Pt in;

                if (turned)
                    in = back(hi);
                else
                    in = front(k);

                Pt out;

                if (turned)
                    out = front(k);
                else
                    out = back(hi);

                add(gain + jump(to) - dist(back(to - 1), in) -
                        (to <= last ? dist(out, front(to)) : 0.0),
                    turned ? MoveReversed : Move,
                    k,
                    hi,
                    to);
            };
            near(
                front(k),
                gain,
                [&](int j) {
                    put(j, true);
                },
                [&](int j) {
                    put(j + 1, false);
                }
            );
            near(
                back(hi),
                gain,
                [&](int j) {
                    put(j, false);
                },
                [&](int j) {
                    put(j + 1, true);
                }
            );
        }
    }

    void renumber(int lo, int hi) {
        for (int k = lo; k <= hi; k++)
            place[seq[k]] = k;

        budget -= hi - lo + 1;
    }

    // Every group still comes after the groups inside it.
    bool allowed(const std::vector<int>& order) {
        if (!nested)
            return true;

        budget -= static_cast<long long>(order.size() + parent.size());
        std::vector<int> first(parent.size(), std::numeric_limits<int>::max());
        std::vector<int> last(parent.size(), -1);

        for (size_t k = 0; k < order.size(); k++) {
            const int g = line[order[k]].group;
            first[g] = std::min(first[g], static_cast<int>(k));
            last[g] = static_cast<int>(k);
        }

        for (size_t g = 0; g < parent.size(); g++)
            if (parent[g] >= 0 && last[g] > first[parent[g]])
                return false;

        return true;
    }

    void turn(int l) {
        if (line[l].closed)
            return; // ends where it starts

        std::reverse(line[l].nodes.begin(), line[l].nodes.end());
        budget -= static_cast<long long>(line[l].nodes.size());
        std::swap(end_of[l][0], end_of[l][1]);
        at_end[end_of[l][0]].second = 0;
        at_end[end_of[l][1]].second = 1;
    }

    bool apply(const Change& c) {
        if (c.kind == Loop)
            return splice(c.lo, c.hi);

        std::vector<int> old;
        int lo = c.lo;
        int hi = c.hi;
        const int run = hi - lo + 1;

        if (nested)
            old = seq;

        const auto b = seq.begin();

        if (c.kind == Reverse)
            std::reverse(b + lo, b + hi + 1);
        else {
            if (c.kind == MoveReversed)
                std::reverse(b + lo, b + hi + 1);

            if (c.to > hi) {
                std::rotate(b + lo, b + hi + 1, b + c.to);
                hi = c.to - 1;
            } else {
                std::rotate(b + c.to, b + lo, b + hi + 1);
                lo = c.to;
            }
        }

        if (nested && !allowed(seq)) {
            seq = std::move(old);
            return false;
        }

        if (c.kind == Reverse)
            for (int k = lo; k <= hi; k++)
                turn(seq[k]);

        if (c.kind == MoveReversed)
            for (int k = 0; k < run; k++)
                turn(seq[c.to > c.hi ? hi - k : lo + k]);

        renumber(lo, hi);

        return true;
    }

    double bend(int a, int b, int c) const { // 0 straight on, 2 back
        const Pt u = pts[b] - pts[a];
        const Pt v = pts[c] - pts[b];

        return 1 - dot(u, v) / std::sqrt(dot(u, u) * dot(v, v));
    }

    // Takes the lines lo..hi out as a loop and cuts them on the way past a node that they share
    // with another line, where the line bends least.
    bool splice(int lo, int hi) {
        for (int k = lo; k <= hi; k++) {
            const OrderLine& l = line[seq[k]];

            if (l.closed)
                continue;

            for (size_t i = 0; i < l.nodes.size(); i++)
                seen[l.nodes[i]] = {k, static_cast<int>(i)};
        }

        budget -= static_cast<long long>(size);

        struct Spot {
            double cost;
            int k;
            int i;
            int q;
            int j;
            bool turned;
        };

        std::vector<Spot> spots; // the best one on every line

        for (int k = 0; k < count(); k++) {
            const OrderLine& t = line[seq[k]];

            if ((k >= lo && k <= hi) || t.closed)
                continue;

            Spot best{std::numeric_limits<double>::infinity(),
                k,
                0,
                0,
                0,
                false};
            const int m = static_cast<int>(t.nodes.size());

            for (int i = 0; i < m; i++) {
                const auto [q, j] = seen[t.nodes[i]];

                if (q < 0)
                    continue;

                const std::vector<int>& l = line[seq[q]].nodes;
                const int n = t.nodes[i];
                int before;

                if (i > 0)
                    before = t.nodes[i - 1];
                else
                    before = -1;

                int after;

                if (i + 1 < m)
                    after = t.nodes[i + 1];
                else
                    after = -1;

                int in;

                if (j > 0)
                    in = l[j - 1];
                else
                    in = -1;

                int out;

                if (j + 1 < static_cast<int>(l.size()))
                    out = l[j + 1];
                else
                    out = -1;

                const auto cost = [&](int a, int c) {
                    if (a >= 0 && c >= 0)
                        return bend(a, n, c);

                    return 0.0;
                };
                // both new lines have a length
                const auto whole = [&](int a, int c) {
                    return a >= 0 || c >= 0;
                };

                if (whole(before, out) && whole(in, after)) {
                    const double e = cost(before, out) + cost(in, after);

                    if (e < best.cost)
                        best = {e,
                            k,
                            i,
                            q,
                            j,
                            false};
                }

                if (whole(before, in) && whole(out, after)) {
                    const double e = cost(before, in) + cost(out, after);

                    if (e < best.cost)
                        best = {e,
                            k,
                            i,
                            q,
                            j,
                            true};
                }
            }

            if (best.cost < 9)
                spots.push_back(best);
        }

        for (int k = lo; k <= hi; k++)
            for (const int n : line[seq[k]].nodes)
                seen[n] = {-1, -1};

        std::sort(spots.begin(), spots.end(), [](const Spot& a, const Spot& b) {
            if (a.cost != b.cost)
                return a.cost < b.cost;

            return a.k < b.k;
        });

        for (size_t s = 0; s < spots.size() && budget > 0; s++)
            if (splice(
                    lo,
                    hi,
                    spots[s].k,
                    spots[s].i,
                    spots[s].q,
                    spots[s].j,
                    spots[s].turned
                ))
                return true;

        return false;
    }

    // Line k up to its node i, the loop from node j of line q on, and line k from there to its end.
    bool splice(
        int lo,
        int hi,
        int k,
        int i,
        int q,
        int j,
        bool turned
    ) {
        std::vector<int> around;
        std::vector<int> order; // the loop without line q

        for (int c = q + 1; c <= hi; c++)
            around.push_back(seq[c]);

        for (int c = lo; c < q; c++)
            around.push_back(seq[c]);

        if (turned)
            std::reverse(around.begin(), around.end());

        const int t = seq[k];
        const int l = seq[q];

        for (int c = 0; c < count(); c++) {
            if (c >= lo && c <= hi)
                continue;

            order.push_back(seq[c]);

            if (c != k)
                continue;

            order.insert(order.end(), around.begin(), around.end());
            order.push_back(l);
        }

        if (!allowed(order))
            return false;

        if (turned) {
            for (const int c : around)
                turn(c);

            turn(l);
            j = static_cast<int>(line[l].nodes.size()) - 1 - j;
        }

        std::vector<int>& a = line[t].nodes;
        std::vector<int>& b = line[l].nodes;
        std::vector<int> one(a.begin(), a.begin() + i);
        std::vector<int> two(b.begin(), b.begin() + j);
        one.insert(one.end(), b.begin() + j, b.end());
        two.insert(two.end(), a.begin() + i, a.end());
        a = std::move(one);
        b = std::move(two);
        std::swap(end_of[t][1], end_of[l][1]);
        at_end[end_of[t][1]].first = t;
        at_end[end_of[l][1]].first = l;
        seq = std::move(order);
        renumber(0, count() - 1);

        return true;
    }
};

} // namespace on_core
