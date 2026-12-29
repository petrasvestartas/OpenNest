#include "cut_lines.h"
#include "cut_order.h"
#include "../geometry/point_tree.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

// How it works, sheet by sheet:
//   1. Points closer than the tolerance become one node, at the place of the first of them.
//   2. Every edge is split at the nodes that lie on it within the tolerance. Edges on each other
//      then consist of the same pieces, whatever their direction and length, so equal pieces are
//      found by sorting.
//   3. The pieces form a graph. At every node the pieces are paired, the straightest first. That
//      gives one trail per two odd nodes, and closed loops, which are then joined to the trail they
//      meet: the least number of starts.
//   4. The lines are ordered: what lies inside a part before its border, and on request with short
//      moves in between, see cut_order.h. Points on a straight run are dropped.
// Nodes are always tested against the edges as they were given, so no line moves further than the
// tolerance.
namespace on_core {
namespace {

/// Union-find over the numbers 0 to n - 1.
struct Joined {
    std::vector<int> up;

    explicit Joined(size_t n) : up(n) {
        std::iota(up.begin(), up.end(), 0);
    }

    int root(int i) {
        while (up[i] != i)
            i = up[i] = up[up[i]];

        return i;
    }

    void join(int a, int b) {
        a = root(a);
        b = root(b);
        up[std::max(a, b)] = std::min(a, b);
    }
};

/// A line of the input, as numbers of its points.
struct Poly {
    /// Input points without repeats; a ring does not repeat its first point at the end.
    std::vector<int> at;
    CutKind kind;
    int id; // place in the input

    int edges() const {
        return static_cast<int>(at.size()) - (kind == CutKind::Open ? 1 : 0);
    }
};

/// A piece between nodes a < b, and the first polyline that has it.
struct Edge {
    int a;
    int b;
    int poly;
};

/// A line made of pieces that is cut in one go.
struct Trail {
    std::vector<int> nodes; // positions in the input
    bool closed;
    int part; // connected group
    int source;
    std::vector<int> all; // of an open line made of pieces: every node on it
};

/// Finds the lines to cut on one sheet, shared edges once, and their order.
class SheetCut {
public:
    SheetCut(
        const std::vector<Pt>& points,
        const std::vector<Poly>& polys,
        double tolerance,
        double share
    )
        : pts(points), polys(polys), tol(tolerance), share(share), touched(polys.size(), 0) {
    }

    /// The lines of the sheet in cutting order.
    std::vector<CutLine> run(CutOrder order, CutReport& report) {
        make_nodes();
        make_edges(report);
        pair_edges();
        std::vector<Trail> trails = walk();

        for (size_t p = 0; p < polys.size(); p++) { // what shares nothing stays as it is
            if (polys[p].kind == CutKind::SheetEdge || touched[p])
                continue;

            Trail t{polys[p].at,
                polys[p].kind != CutKind::Open,
                static_cast<int>(node_at.size() + p),
                polys[p].id, {}};

            if (t.closed)
                t.nodes.push_back(t.nodes[0]);

            trails.push_back(std::move(t));
        }

        return arrange(trails, order, report);
    }

private:
    const std::vector<Pt>& pts;
    const std::vector<Poly>& polys;
    const double tol;
    const double share;        // of the time for a good order
    std::vector<char> touched; // shares a point or a line with something, itself included
    std::vector<int> node_at;  // input point of a node
    std::vector<std::vector<int>> node_of; // node per polyline and vertex
    std::vector<double> moved;             // furthest any line had to move to reach the node
    std::vector<int> owner; // first part with a vertex at the node, -1 for a sheet corner
    std::vector<Edge> edges;
    std::vector<int> first; // half edges at a node: 2 * edge + (0 at a, 1 at b)
    std::vector<int> ends;
    std::vector<int> mate; // the half edge a trail goes on with, -1 = the trail ends here

    Pt node(int n) const {
        return pts[node_at[n]];
    }

    /// Joins points that are closer than the tolerance to one node.
    void make_nodes() {
        std::vector<Pt> all;
        std::vector<int> source;

        for (const Poly& p : polys)
            for (const int i : p.at) {
                all.push_back(pts[i]);
                source.push_back(i);
            }

        const PointTree tree(all);
        size_t parts = 0; // the sheets come last and never pull a point of a part

        for (const Poly& p : polys)
            if (p.kind != CutKind::SheetEdge)
                parts += p.at.size();

        std::vector<int> to(all.size(), -1);
        std::vector<double> d(all.size(), 0.0);

        for (size_t v = 0; v < all.size(); v++) {
            if (to[v] >= 0)
                continue;

            const int n = static_cast<int>(node_at.size());
            node_at.push_back(source[v]);
            to[v] = n;
            d[v] = -1;
            tree.near_segment(
                all[v],
                all[v],
                tol, [&](int w) {
                    const double e = dist(all[v], all[w]);
                    if (e > tol ||
                        (to[w] >= 0 &&
                            (e >= d[w] || (v >= parts && static_cast<size_t>(w) < parts))))
                        return;
                    to[w] = n;
                    d[w] = e;
                }
            );
        }

        moved.assign(node_at.size(), 0.0);
        owner.assign(node_at.size(), -1);
        size_t v = 0;

        for (size_t p = 0; p < polys.size(); p++) {
            node_of.emplace_back(to.begin() + v, to.begin() + v + polys[p].at.size());

            for (size_t k = 0; k < polys[p].at.size(); k++, v++) {
                moved[to[v]] = std::max(moved[to[v]], d[v]);

                if (polys[p].kind != CutKind::SheetEdge)
                    touch(static_cast<int>(p), to[v]);
            }
        }
    }

    void touch(int poly, int n) {
        if (owner[n] < 0)
            owner[n] = poly;
        else if (owner[n] != poly)
            touched[poly] = touched[owner[n]] = 1;
    }

    /// Cuts all edges at the nodes on them and keeps equal pieces once.
    void make_edges(CutReport& report) {
        const std::vector<Edge> pieces = sorted_pieces();

        for (size_t i = 0, j; i < pieces.size(); i = j) {
            j = end_of_equals(pieces, i);

            for (size_t k = i; k < j; k++)
                if (polys[pieces[k].poly].kind != CutKind::SheetEdge &&
                    (on_sheet_edge(pieces[j - 1]) ||
                        (k > i && pieces[k].poly == pieces[k - 1].poly)))
                    touched[pieces[k].poly] = 1;
        }

        for (size_t i = 0, j; i < pieces.size(); i = j) {
            j = end_of_equals(pieces, i);
            const Edge& e = pieces[i];

            if (on_sheet_edge(e) || !touched[e.poly])
                continue;

            if (on_sheet_edge(pieces[j - 1])) {
                report.sheet_edge += dist(node(e.a), node(e.b));
                continue;
            }

            edges.push_back(e);

            if (j > i + 1)
                for (const int n : {e.a, e.b})
                    report.shared.push_back(node_at[n]);
        }
    }

    /// Sheets come last among equal pieces.
    bool on_sheet_edge(const Edge& e) const {
        return polys[e.poly].kind == CutKind::SheetEdge;
    }

    static size_t end_of_equals(const std::vector<Edge>& pieces, size_t i) {
        size_t j = i;

        while (j < pieces.size() && pieces[j].a == pieces[i].a && pieces[j].b == pieces[i].b)
            j++;

        return j;
    }

    /// All edges split at the nodes on them, equal pieces side by side.
    std::vector<Edge> sorted_pieces() {
        std::vector<Pt> at(node_at.size());

        for (size_t n = 0; n < at.size(); n++)
            at[n] = node(static_cast<int>(n));

        const PointTree tree(at);
        std::vector<Edge> pieces;

        for (size_t p = 0; p < polys.size(); p++)
            for (int k = 0; k < polys[p].edges(); k++)
                split_edge(
                    static_cast<int>(p),
                    k,
                    tree,
                    pieces
                );

        std::sort(pieces.begin(), pieces.end(), [](const Edge& u, const Edge& v) {
            if (u.a != v.a)
                return u.a < v.a;

            if (u.b != v.b)
                return u.b < v.b;

            return u.poly < v.poly;
        });

        return pieces;
    }

    /// Splits edge k of polyline p at every node that lies on it.
    void split_edge(
        int p,
        int k,
        const PointTree& tree,
        std::vector<Edge>& pieces
    ) {
        const Poly& poly = polys[p];
        int i = k;
        int j = (k + 1) % static_cast<int>(poly.at.size());

        if (std::make_pair(pts[poly.at[j]].x, pts[poly.at[j]].y) <
            std::make_pair(pts[poly.at[i]].x, pts[poly.at[i]].y))
            std::swap(i, j); // the same pieces in both directions

        const int from = node_of[p][i];
        const int to = node_of[p][j];

        if (from == to)
            return;

        const Pt a = pts[poly.at[i]];
        const Pt b = pts[poly.at[j]];
        const Pt ab = b - a;
        const double len = std::sqrt(dot(ab, ab));
        const double t0 = dot(node(from) - a, ab) / len;
        const double t1 = dot(node(to) - a, ab) / len;
        std::vector<std::pair<double, int>> on;
        tree.near_segment(
            a,
            b,
            tol, [&](int c) {
                const double t = dot(node(c) - a, ab) / len;

                if (c != from && c != to && t > t0 && t < t1 &&
                    std::fabs(cross(ab, node(c) - a)) <= tol * len)
                    on.push_back({t, c});
            }
        );
        std::sort(on.begin(), on.end());
        int last = from;

        for (const auto& [t, c] : on) {
            pieces.push_back({std::min(last, c), std::max(last, c), p});
            last = c;
            moved[c] = std::max(moved[c], std::fabs(cross(ab, node(c) - a)) / len);

            if (poly.kind != CutKind::SheetEdge && owner[c] >= 0)
                touch(p, c);
        }

        pieces.push_back({std::min(last, to), std::max(last, to), p});
    }

    int node_of_half(int h) const {
        if (h & 1)
            return edges[h >> 1].b;

        return edges[h >> 1].a;
    }

    /// 0 when the line goes straight on from one half edge to the other, 2 when it turns back.
    double bend(int g, int h) const {
        const Pt u = node(node_of_half(g ^ 1)) - node(node_of_half(g));
        const Pt v = node(node_of_half(h ^ 1)) - node(node_of_half(h));

        return 1 + dot(u, v) / std::sqrt(dot(u, u) * dot(v, v));
    }

    void link(int g, int h) {
        if (g >= 0)
            mate[g] = h;

        if (h >= 0)
            mate[h] = g;
    }

    static constexpr int kMany =
        24; // half edges at a node; above it the pairs are taken by angle or in order

    /// The half edges of every node: those of node n are ends[first[n]] to ends[first[n + 1] - 1].
    void sort_half_edges() {
        const int half = 2 * static_cast<int>(edges.size());
        first.assign(node_at.size() + 1, 0);

        for (int h = 0; h < half; h++)
            first[node_of_half(h) + 1]++;

        std::partial_sum(first.begin(), first.end(), first.begin());
        ends.resize(half);
        std::vector<int> next(first.begin(), first.end() - 1);

        for (int h = 0; h < half; h++)
            ends[next[node_of_half(h)]++] = h;

        mate.assign(half, -1);
    }

    /// Links the half edges of node n, the straightest pair first.
    void link_straightest(int n) {
        const int lo = first[n];
        const int count = first[n + 1] - lo;
        std::vector<std::pair<double, std::pair<int, int>>> pairs;

        for (int i = 0; i < count; i++)
            for (int j = i + 1; j < count; j++)
                pairs.push_back({bend(ends[lo + i], ends[lo + j]), {ends[lo + i], ends[lo + j]}});

        std::sort(pairs.begin(), pairs.end());

        for (const std::pair<double, std::pair<int, int>>& p : pairs)
            if (mate[p.second.first] < 0 && mate[p.second.second] < 0)
                link(p.second.first, p.second.second);
    }

    /// The same for very many half edges: opposite ones by angle, which is not always the
    /// straightest.
    void link_opposite(int n) {
        const int lo = first[n];
        const int count = first[n + 1] - lo;
        std::vector<std::pair<double, int>> turn;

        for (int i = 0; i < count; i++) {
            const Pt d = node(node_of_half(ends[lo + i] ^ 1)) - node(n);
            turn.push_back({std::atan2(d.y, d.x), ends[lo + i]});
        }

        std::sort(turn.begin(), turn.end());

        for (int i = 0; i < count / 2; i++)
            link(turn[i].second, turn[i + count / 2].second);
    }

    double bend_of_pair(int g, int h) const {
        if (g >= 0 && h >= 0)
            return bend(g, h);

        return 0.0;
    }

    /// The trails the edges form, and whether each is a loop.
    struct Trails {
        Joined of;              // by edge
        std::vector<char> loop; // by root

        /// Whether half edges g and h are on two trails of which one is a loop.
        bool can_join(int g, int h) {
            const int a = of.root(g >> 1);
            const int b = of.root(h >> 1);

            return a != b && (loop[a] || loop[b]);
        }

        void join(int g, int h) {
            const int a = of.root(g >> 1);
            const int b = of.root(h >> 1);
            const bool both = loop[a] && loop[b];
            of.join(a, b);
            loop[of.root(a)] = both;
        }
    };

    /// Groups of pieces that are linked to one line, and which of them stay open.
    Trails linked_trails() const {
        Trails trails{Joined(edges.size()), std::vector<char>(edges.size(), 1)};
        const int half = static_cast<int>(mate.size());

        for (int h = 0; h < half; h++)
            if (mate[h] >= 0)
                trails.of.join(h >> 1, mate[h] >> 1);

        for (int h = 0; h < half; h++)
            if (mate[h] < 0)
                trails.loop[trails.of.root(h >> 1)] = 0;

        return trails;
    }

    /// One half edge per passage through node n; the one that ends here has no mate.
    std::vector<int> passages(int n) const {
        std::vector<int> through;

        for (int i = first[n]; i < first[n + 1]; i++)
            if (mate[ends[i]] < ends[i])
                through.push_back(ends[i]);

        return through;
    }

    /// The passages of g and h swap partners, which makes one trail of the two.
    void swap_partners(int g, int h, Trails& trails) {
        const int g2 = mate[g];
        const int h2 = mate[h];
        const bool straight =
            bend_of_pair(g, h) + bend_of_pair(g2, h2) <= bend_of_pair(g, h2) + bend_of_pair(g2, h);
        mate[g] = mate[h] = -1;

        if (g2 >= 0)
            mate[g2] = -1;

        if (h2 >= 0)
            mate[h2] = -1;

        if (straight) {
            link(g, h);
            link(g2, h2);
        } else {
            link(g, h2);
            link(g2, h);
        }

        trails.join(g, h);
    }

    /// The two passages whose swap bends the lines least, -1 when none can join.
    std::pair<int, int> best_swap(const std::vector<int>& through, Trails& trails) const {
        std::pair<int, int> found{-1, -1};
        double best = std::numeric_limits<double>::infinity();

        for (size_t i = 0; i < through.size(); i++)
            for (size_t j = i + 1; j < through.size(); j++) {
                const int g = through[i];
                const int h = through[j];

                if (!trails.can_join(g, h))
                    continue;

                const int g2 = mate[g];
                const int h2 = mate[h];
                const double c = std::min(
                                     bend_of_pair(g, h) + bend_of_pair(g2, h2),
                                     bend_of_pair(g, h2) + bend_of_pair(g2, h)
                                 ) -
                                 bend_of_pair(g, g2) - bend_of_pair(h, h2);

                if (c < best) {
                    best = c;
                    found = {g, h};
                }
            }

        return found;
    }

    /// Joins loops to the trails they meet at node n.
    void join_loops(int n, Trails& trails) {
        std::vector<int> through = passages(n);

        if (static_cast<int>(through.size()) > kMany) {
            for (size_t i = 1; i < through.size(); i++)
                if (trails.can_join(through[0], through[i]))
                    swap_partners(through[0], through[i], trails);

            return;
        }

        while (through.size() > 1) {
            const auto [g, h] = best_swap(through, trails);

            if (g < 0)
                return;

            swap_partners(g, h, trails);
            // They stand for different passages only as long as no two of them were linked.
            through = passages(n);
        }
    }

    /// Links the pieces at every node so that lines go straight on where they can.
    void pair_edges() {
        sort_half_edges();
        const int nodes = static_cast<int>(node_at.size());

        for (int n = 0; n < nodes; n++)
            if (first[n + 1] - first[n] > kMany)
                link_opposite(n);
            else
                link_straightest(n);

        // One visit per node is enough: afterwards no loop there meets another trail, and later
        // swaps only join more.
        Trails trails = linked_trails();

        for (int n = 0; n < nodes; n++)
            join_loops(n, trails);
    }

    /// Follows the links and returns the lines they form.
    std::vector<Trail> walk() {
        Joined group(node_at.size());

        for (const Edge& e : edges)
            group.join(e.a, e.b);

        std::vector<Trail> trails;
        std::vector<char> done(edges.size(), 0);
        const auto follow = [&](int h, bool closed) {
            Trail t{{node_of_half(h)},
                closed,
                group.root(node_of_half(h)),
                -1, {}};

            while (h >= 0 && !done[h >> 1]) {
                done[h >> 1] = 1;
                t.nodes.push_back(node_of_half(h ^ 1));
                h = mate[h ^ 1];
            }

            if (!closed)
                t.all = t.nodes;

            drop_straight(t.nodes, closed);

            for (int& n : t.nodes)
                n = node_at[n];

            trails.push_back(std::move(t));
        };
        const int half = 2 * static_cast<int>(edges.size());

        for (int h = 0; h < half; h++)
            if (mate[h] < 0 && !done[h >> 1])
                follow(h, false);

        for (int h = 0; h < half; h += 2)
            if (!done[h >> 1])
                follow(h, true);

        return trails;
    }

    /// How far the line may pass from node v when it goes straight from u's side to w's: the noise
    /// that merging made, but never more than what is left of the tolerance.
    double slack(int u, int v, int w) const {
        const Pt a = node(v) - node(u);
        const Pt b = node(w) - node(v);

        if (dot(a, b) <= 0)
            return -1;

        const double noise = 1e-6 * std::sqrt(std::min(dot(a, a), dot(b, b))) +
                             2 * std::max({moved[u], moved[v], moved[w]});

        return std::min(tol - moved[v], noise);
    }

    /// Drops points in the middle of straight stretches.
    void drop_straight(std::vector<int>& p, bool closed) const {
        const auto straight = [&](int u, int v, int w) {
            const Pt c = node(w) - node(u);
            return std::fabs(cross(c, node(v) - node(u))) <= slack(u, v, w) * std::sqrt(dot(c, c));
        };

        if (closed) { // start at a corner
            p.pop_back();
            const size_t n = p.size();

            for (size_t i = 0; i < n; i++)
                if (!straight(p[(i + n - 1) % n], p[i], p[(i + 1) % n])) {
                    std::rotate(p.begin(), p.begin() + static_cast<std::ptrdiff_t>(i), p.end());
                    break;
                }

            p.push_back(p[0]);
        }

        // lo..hi: directions from the last kept node that pass all dropped nodes closely enough
        std::vector<int> kept{p[0]};
        double lo = 0;
        double hi = 0;
        Pt axis;
        bool open = false;

        for (size_t i = 1; i + 1 < p.size(); i++) {
            const Pt o = node(kept.back());
            const Pt v = node(p[i]) - o;
            const Pt w = node(p[i + 1]) - o;

            if (!open) {
                axis = v;
                lo = -1;
                hi = 1;
            }

            const double r = std::sqrt(dot(v, v));
            const double e = slack(p[i - 1], p[i], p[i + 1]);
            open = false;

            if (e >= 0 && r > e && dot(v, w - v) > 0) {
                const double at = std::atan2(cross(axis, v), dot(axis, v));
                const double room = std::asin(e / r);
                lo = std::max(lo, at - room);
                hi = std::min(hi, at + room);
                const double to = std::atan2(cross(axis, w), dot(axis, w));
                open = to >= lo && to <= hi;
            }

            if (!open)
                kept.push_back(p[i]);
        }

        kept.push_back(p.back());
        p = std::move(kept);
    }

    /// Connected lines with their box, to find which lie inside others.
    struct Groups {
        std::vector<Box> box;
        std::vector<Pt> inside; // a point of the group
        std::vector<int> rank;  // its first polyline
        std::vector<int> parent;
    };

    /// The lines in the order they are cut, and the way of the tool.
    struct Path {
        const std::vector<Pt>& pts;
        Pt pen;
        double travel;
        std::vector<CutLine> lines;

        void cut(std::vector<int> points, int source) {
            travel += dist(pen, pts[points.front()]);
            pen = pts[points.back()];
            CutLine line;
            line.points = std::move(points);
            line.source = source;
            lines.push_back(std::move(line));
        }
    };

    /// Everything inside a closed part comes before the group that this part's border belongs to.
    std::vector<CutLine> arrange(
        std::vector<Trail>& trails, CutOrder order, CutReport& report
    ) const {
        const Groups groups = groups_of(trails);
        Box all;

        for (const Box& b : groups.box) {
            all.add({b.x0, b.y0});
            all.add({b.x1, b.y1});
        }

        Path path{pts, {all.x0, all.y0},
            report.travel, {}};

        if (order == CutOrder::Input)
            cut_part_by_part(trails, groups, path);
        else
            cut_shortest(trails, groups.parent, path);

        report.travel = path.travel;

        return std::move(path.lines);
    }

    /// Numbers the groups from 0 and puts the number into the trails.
    Groups groups_of(std::vector<Trail>& trails) const {
        std::map<int, int> number; // group key -> dense index

        for (Trail& t : trails)
            t.part = number.emplace(t.part, static_cast<int>(number.size())).first->second;

        Groups groups;
        groups.box.resize(number.size());
        groups.inside.resize(number.size());
        groups.rank.assign(number.size(), std::numeric_limits<int>::max());

        for (const Trail& t : trails) {
            for (const int i : t.nodes)
                groups.box[t.part].add(pts[i]);

            groups.inside[t.part] = pts[t.nodes[0]];
        }

        const std::vector<int> group_of = group_of_polys(number);

        for (size_t p = 0; p < polys.size(); p++)
            if (group_of[p] >= 0) {
                int& rank = groups.rank[group_of[p]];
                rank = std::min(rank, static_cast<int>(p));
            }

        groups.parent = parents(group_of, groups.box, groups.inside);

        return groups;
    }

    /// -1 for a sheet, and for a part whose lines all lie on the sheet edge.
    std::vector<int> group_of_polys(const std::map<int, int>& number) const {
        std::vector<int> group_of(polys.size(), -1);
        Joined joined(node_at.size());

        for (const Edge& e : edges)
            joined.join(e.a, e.b);

        for (size_t p = 0; p < polys.size(); p++) {
            if (polys[p].kind == CutKind::SheetEdge)
                continue;

            if (!touched[p]) {
                group_of[p] = number.at(static_cast<int>(node_at.size() + p));
                continue;
            }

            for (const int n : node_of[p]) {
                const auto g = number.find(joined.root(n));

                if (g != number.end()) {
                    group_of[p] = g->second;
                    break;
                }
            }
        }

        return group_of;
    }

    /// In the order of the input, each part after what is inside it.
    static void cut_part_by_part(std::vector<Trail>& trails, const Groups& groups, Path& path) {
        const size_t count = groups.box.size();
        std::vector<std::vector<int>> of_group(count);

        for (size_t t = 0; t < trails.size(); t++)
            of_group[trails[t].part].push_back(static_cast<int>(t));

        std::vector<int> by_rank(count);
        std::iota(by_rank.begin(), by_rank.end(), 0);
        std::sort(by_rank.begin(), by_rank.end(), [&](int a, int b) {
            return groups.rank[a] > groups.rank[b];
        });
        std::vector<int> stack;
        std::vector<std::vector<int>> children(count);

        for (const int g : by_rank)
            if (groups.parent[g] >= 0)
                children[groups.parent[g]].push_back(g);
            else
                stack.push_back(g);

        while (!stack.empty()) {
            const int g = stack.back();

            if (!children[g].empty()) {
                stack.insert(stack.end(), children[g].begin(), children[g].end());
                children[g].clear();
                continue;
            }

            stack.pop_back();

            for (const int t : of_group[g])
                path.cut(std::move(trails[t].nodes), trails[t].source);
        }
    }

    /// Orders the lines so that the empty moves are short and inner lines come first.
    void cut_shortest(
        std::vector<Trail>& trails, const std::vector<int>& parent, Path& path
    ) const {
        // Pieces are known by their nodes, the other lines get numbers of their own after them.
        std::vector<Pt> at(node_at.size());
        std::vector<int> input(node_at);

        for (size_t n = 0; n < at.size(); n++)
            at[n] = node(static_cast<int>(n));

        std::vector<OrderLine> open;

        for (Trail& t : trails) {
            OrderLine line{std::move(t.all),
                t.closed,
                t.part,
                t.source};

            if (line.nodes.empty()) {
                for (const int i : t.nodes) {
                    line.nodes.push_back(static_cast<int>(at.size()));
                    at.push_back(pts[i]);
                    input.push_back(i);
                }

                if (line.closed)
                    line.nodes.back() = line.nodes.front();
            }

            open.push_back(std::move(line));
        }

        for (OrderLine& line : CutPath(
                 at,
                 std::move(open),
                 parent,
                 path.pen,
                 share
             )
                 .run()) {
            if (!line.closed && line.source < 0)
                drop_straight(line.nodes, false);

            for (int& n : line.nodes)
                n = input[n];

            path.cut(std::move(line.nodes), line.source);
        }
    }

    struct Ring {
        Box box;
        int poly;
    };

    /// The closed parts from left to right.
    std::vector<Ring> sorted_rings(const std::vector<int>& group_of) const {
        std::vector<Ring> rings;

        for (size_t p = 0; p < polys.size(); p++) {
            if (polys[p].kind != CutKind::Ring || group_of[p] < 0)
                continue;

            Ring r{Box(), static_cast<int>(p)};

            for (const int i : polys[p].at)
                r.box.add(pts[i]);

            rings.push_back(r);
        }

        std::sort(rings.begin(), rings.end(), [](const Ring& a, const Ring& b) {
            if (a.box.x0 != b.box.x0)
                return a.box.x0 < b.box.x0;

            return a.poly < b.poly;
        });

        return rings;
    }

    /// The group whose border lies closest around each group, or -1. A sweep over x finds the
    /// borders in question.
    std::vector<int> parents(
        const std::vector<int>& group_of, const std::vector<Box>& box, const std::vector<Pt>& inside
    ) const {
        const std::vector<Ring> rings = sorted_rings(group_of);
        std::vector<int> parent(box.size(), -1);
        std::vector<int> by_x(box.size());
        std::iota(by_x.begin(), by_x.end(), 0);
        std::sort(by_x.begin(), by_x.end(), [&](int a, int b) {
            if (box[a].x0 != box[b].x0)
                return box[a].x0 < box[b].x0;

            return a < b;
        });
        std::vector<Ring> active;
        size_t next = 0;

        for (const int g : by_x) {
            while (next < rings.size() && rings[next].box.x0 <= box[g].x0)
                active.push_back(rings[next++]);

            active.erase(
                std::remove_if(
                    active.begin(), active.end(),
                    [&](const Ring& r) {
                        return r.box.x1 < box[g].x0;
                    }
                ),
                active.end()
            );
            double smallest = std::numeric_limits<double>::infinity();

            for (const Ring& r : active) {
                const double area = r.box.area();

                if (group_of[r.poly] == g || area >= smallest || !r.box.holds(box[g]))
                    continue;

                // the box of the other group must be larger, so that two groups never wait for each
                // other
                if (box[group_of[r.poly]].area() <= box[g].area() ||
                    !contains(polys[r.poly], inside[g]))
                    continue;

                smallest = area;
                parent[g] = group_of[r.poly];
            }
        }

        return parent;
    }

    /// True when the point lies inside the ring.
    bool contains(const Poly& ring, Pt p) const {
        bool in = false;

        for (size_t i = 0, j = ring.at.size() - 1; i < ring.at.size(); j = i++) {
            const Pt a = pts[ring.at[i]];
            const Pt b = pts[ring.at[j]];

            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
                in = !in;
        }

        return in;
    }
};

/// A ten-thousandth of the middle part size, at least 0.00003 units: far below any detail one cuts,
/// and above the gaps OpenNest2 leaves between touching parts (up to 0.013 mm on 300 mm parts, and
/// in files in metres up to 0.03 mm whatever their size). Never more than 1/500 of the size.
double cut_tolerance(const std::vector<Pt>& pts, const std::vector<Poly>& polys) {
    std::vector<double> sizes;
    double far = 0;

    for (const Poly& p : polys) {
        Box b;

        for (const int i : p.at) {
            b.add(pts[i]);
            far = std::max({far, std::fabs(pts[i].x), std::fabs(pts[i].y)});
        }

        if (p.kind != CutKind::SheetEdge && p.kind != CutKind::SheetArea)
            sizes.push_back(b.diagonal());
    }

    if (sizes.empty())
        return 0;

    std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());

    return tolerance_for(sizes[sizes.size() / 2], far);
}

/// Fills pts with all input points; lines of one point are left out.
std::vector<Poly> read_polys(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    std::vector<Pt>& pts
) {
    std::vector<Poly> polys;

    for (int p = 0, i = 0; p < count; p++) {
        int kind = 0;

        if (kinds)
            kind = kinds[p];

        if (sizes[p] < 0 || kind < 0 || kind > 3)
            throw std::invalid_argument("polyline");

        Poly poly{{}, static_cast<CutKind>(kind), p};

        for (int k = 0; k < sizes[p]; k++, i++) {
            pts.push_back({xy[2 * i], xy[2 * i + 1]});

            if (!std::isfinite(pts[i].x) || !std::isfinite(pts[i].y))
                throw std::invalid_argument("coordinate");

            if (poly.at.empty() || dist(pts[poly.at.back()], pts[i]) > 0)
                poly.at.push_back(i);
        }

        if (poly.kind != CutKind::Open)
            while (poly.at.size() > 1 && !(dist(pts[poly.at.back()], pts[poly.at[0]]) > 0))
                poly.at.pop_back();

        if (poly.at.size() >= 2)
            polys.push_back(std::move(poly));
    }

    return polys;
}

bool is_sheet(const Poly& p) {
    return p.kind == CutKind::SheetEdge || p.kind == CutKind::SheetArea;
}

/// The boxes of the sheet outlines that lie in no other.
std::vector<Box> outer_sheets(const std::vector<Poly>& polys, const std::vector<Box>& box) {
    std::vector<Box> outer;

    for (size_t p = 0; p < polys.size(); p++) {
        if (!is_sheet(polys[p]))
            continue;

        bool inner = false;

        for (size_t q = 0; q < polys.size() && !inner; q++)
            inner = q != p && is_sheet(polys[q]) && box[q].holds(box[p]) &&
                    (box[q].area() > box[p].area() || q < p);

        if (!inner)
            outer.push_back(box[p]);
    }

    return outer;
}

/// sheets: of every input polyline, or null: the sheet outline around it, -1 without one. The parts
/// come first, then the edges of the sheet.
std::map<int, std::vector<Poly>> sorted_by_sheet(
    const std::vector<Poly>& polys, const std::vector<Pt>& pts, const int* sheets
) {
    std::vector<Box> box(polys.size());

    for (size_t p = 0; p < polys.size(); p++)
        for (const int i : polys[p].at)
            box[p].add(pts[i]);

    std::vector<Box> outer;

    if (!sheets)
        outer = outer_sheets(polys, box);

    std::map<int, std::vector<Poly>> by_sheet;

    for (size_t p = 0; p < polys.size(); p++) {
        if (polys[p].kind == CutKind::SheetArea)
            continue;

        int s = -1;

        if (sheets)
            s = sheets[polys[p].id];

        const Pt middle{(box[p].x0 + box[p].x1) / 2, (box[p].y0 + box[p].y1) / 2};

        for (size_t k = 0; k < outer.size() && s < 0; k++)
            if (outer[k].holds(middle))
                s = static_cast<int>(k);

        by_sheet[s].push_back(polys[p]);
    }

    for (auto& [sheet, group] : by_sheet)
        std::stable_partition(group.begin(), group.end(), [](const Poly& p) {
            return p.kind != CutKind::SheetEdge;
        });

    return by_sheet;
}

} // namespace

std::vector<CutLine> cut_lines(
    int count,
    const int* sizes,
    const double* xy,
    const int* kinds,
    const int* sheets,
    double tolerance,
    CutOrder order,
    CutReport& report
) {
    report = CutReport();
    std::vector<Pt> pts;
    const std::vector<Poly> polys = read_polys(
        count,
        sizes,
        xy,
        kinds,
        pts
    );
    report.tolerance = tolerance;

    if (!(tolerance > 0))
        report.tolerance = cut_tolerance(pts, polys);

    for (const Poly& p : polys) {
        if (is_sheet(p))
            continue;

        report.starts_before++;

        for (int k = 0; k < p.edges(); k++)
            report.length_before += dist(pts[p.at[k]], pts[p.at[(k + 1) % p.at.size()]]);
    }

    const std::map<int, std::vector<Poly>> by_sheet = sorted_by_sheet(polys, pts, sheets);
    std::vector<CutLine> lines;

    for (const auto& [sheet, group] : by_sheet) {
        SheetCut job(
            pts,
            group,
            report.tolerance,
            1.0 / static_cast<double>(by_sheet.size())
        );

        for (CutLine& line : job.run(order, report)) {
            line.sheet = sheet;

            for (size_t k = 0; k + 1 < line.points.size(); k++)
                report.length_after += dist(pts[line.points[k]], pts[line.points[k + 1]]);

            lines.push_back(std::move(line));
        }
    }

    return lines;
}

} // namespace on_core
