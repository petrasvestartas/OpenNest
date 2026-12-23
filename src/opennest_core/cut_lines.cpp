#include "cut_lines.h"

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
//   2. Every edge is split at the nodes that lie on it within the tolerance. Edges on each other then consist of the
//      same pieces, whatever their direction and length, so equal pieces are found by sorting.
//   3. The pieces form a graph. At every node the pieces are paired, the straightest first. That gives one trail per
//      two odd nodes, and closed loops, which are then joined to the trail they meet: the least number of starts.
//   4. Points on a straight run are dropped, and the lines are ordered: what lies inside a part before its border.
// Nodes are always tested against the edges as they were given, so no line moves further than the tolerance.
namespace on_core {
namespace {

struct Pt { double x = 0, y = 0; };
Pt operator-(Pt a, Pt b) { return {a.x - b.x, a.y - b.y}; }
double dot(Pt a, Pt b) { return a.x * b.x + a.y * b.y; }
double cross(Pt a, Pt b) { return a.x * b.y - a.y * b.x; }
double dist(Pt a, Pt b) { return std::hypot(a.x - b.x, a.y - b.y); }

struct Box {
    double x0 = std::numeric_limits<double>::infinity(), y0 = x0, x1 = -x0, y1 = -x0;
    void add(Pt p) { x0 = std::min(x0, p.x); y0 = std::min(y0, p.y); x1 = std::max(x1, p.x); y1 = std::max(y1, p.y); }
    bool holds(const Box& b) const { return b.x0 >= x0 && b.y0 >= y0 && b.x1 <= x1 && b.y1 <= y1; }
    bool holds(Pt p) const { return p.x >= x0 && p.y >= y0 && p.x <= x1 && p.y <= y1; }
    double diagonal() const { return x1 >= x0 ? std::hypot(x1 - x0, y1 - y0) : 0; }
    double area() const { return (x1 - x0) * (y1 - y0); }
};

struct Joined {   // union-find
    std::vector<int> up;
    explicit Joined(size_t n) : up(n) { std::iota(up.begin(), up.end(), 0); }
    int root(int i) { while (up[i] != i) i = up[i] = up[up[i]]; return i; }
    void join(int a, int b) { a = root(a); b = root(b); up[std::max(a, b)] = std::min(a, b); }
};

// k-d tree. Unlike a grid it stays fast when tiny and huge parts are mixed.
class PointTree {
public:
    explicit PointTree(std::vector<Pt> points) : pts(std::move(points)), order(pts.size()), leaf(pts.size()), on(pts.size(), 0) {
        std::iota(order.begin(), order.end(), 0);
        if (!pts.empty()) build(0, static_cast<int>(pts.size()), -1);
    }

    // Calls found(i) for all points in the box around a-b widened by r on both sides of the segment, and maybe more.
    template <class F>
    void near_segment(Pt a, Pt b, double r, F&& found) const {
        if (nodes.empty()) return;
        std::vector<int> open{0};
        while (!open.empty()) {
            const Node& n = nodes[open.back()];
            open.pop_back();
            if (!meets(n.box, a, b, r)) continue;
            if (n.left < 0) { for (int i = n.lo; i < n.hi; i++) found(order[i]); }
            else { open.push_back(n.right); open.push_back(n.left); }
        }
    }

    void switch_on(int i, bool state) {
        if (static_cast<bool>(on[i]) == state) return;
        on[i] = state;
        for (int n = leaf[i]; n >= 0; n = nodes[n].up) nodes[n].count += state ? 1 : -1;
    }

    // Nearest point that is switched on, the lowest index among equals; -1 when all are off.
    int nearest(Pt p) const {
        int best = -1;
        double best_d = std::numeric_limits<double>::infinity();
        std::vector<std::pair<double, int>> open;
        if (!nodes.empty()) open.push_back({0.0, 0});
        while (!open.empty()) {
            const auto [d, k] = open.back();
            open.pop_back();
            const Node& n = nodes[k];
            if (!n.count || d > best_d) continue;
            if (n.left < 0) {
                for (int i = n.lo; i < n.hi; i++) {
                    const int q = order[i];
                    const double e = on[q] ? dist(p, pts[q]) : best_d;
                    if (on[q] && (e < best_d || (e == best_d && q < best))) { best = q; best_d = e; }
                }
                continue;
            }
            std::pair<double, int> l{away(nodes[n.left].box, p), n.left}, r{away(nodes[n.right].box, p), n.right};
            if (l.first < r.first) std::swap(l, r);
            open.push_back(l);
            open.push_back(r);
        }
        return best;
    }

private:
    struct Node { Box box; int lo, hi, up, left = -1, right = -1, count = 0; };
    std::vector<Pt> pts;
    std::vector<int> order, leaf;
    std::vector<char> on;
    std::vector<Node> nodes;

    int build(int lo, int hi, int up) {
        const int k = static_cast<int>(nodes.size());
        nodes.push_back({Box(), lo, hi, up});
        Box box;
        for (int i = lo; i < hi; i++) box.add(pts[order[i]]);
        nodes[k].box = box;
        if (hi - lo <= 8) {
            for (int i = lo; i < hi; i++) leaf[order[i]] = k;
            return k;
        }
        const bool wide = box.x1 - box.x0 > box.y1 - box.y0;
        const int mid = (lo + hi) / 2;
        std::nth_element(order.begin() + lo, order.begin() + mid, order.begin() + hi, [&](int a, int b) {
            const double u = wide ? pts[a].x : pts[a].y, v = wide ? pts[b].x : pts[b].y;
            return u != v ? u < v : a < b;
        });
        const int left = build(lo, mid, k), right = build(mid, hi, k);
        nodes[k].left = left;
        nodes[k].right = right;
        return k;
    }
    static double away(const Box& b, Pt p) {
        return std::hypot(std::max({b.x0 - p.x, 0.0, p.x - b.x1}), std::max({b.y0 - p.y, 0.0, p.y - b.y1}));
    }
    static bool meets(const Box& b, Pt p, Pt q, double r) {
        if (std::max(p.x, q.x) < b.x0 - r || std::min(p.x, q.x) > b.x1 + r || std::max(p.y, q.y) < b.y0 - r ||
            std::min(p.y, q.y) > b.y1 + r) return false;
        const Pt d = q - p, c{(b.x0 + b.x1) / 2 - p.x, (b.y0 + b.y1) / 2 - p.y};   // side of the line
        return std::fabs(cross(d, c)) <= std::fabs(d.y) * ((b.x1 - b.x0) / 2 + r) + std::fabs(d.x) * ((b.y1 - b.y0) / 2 + r);
    }
};

struct Poly {
    std::vector<int> at;   // input points without repeats; a ring does not repeat its first point at the end
    CutKind kind;
    int id;                // place in the input
    int edges() const { return static_cast<int>(at.size()) - (kind == CutKind::Open ? 1 : 0); }
};

struct Edge { int a, b, poly; };   // unique piece between nodes a < b, and the first polyline that has it

struct Trail { std::vector<int> nodes; bool closed; int part; int source; };   // part: connected group

class SheetCut {
public:
    SheetCut(const std::vector<Pt>& points, const std::vector<Poly>& polys, double tolerance)
        : pts(points), polys(polys), tol(tolerance), touched(polys.size(), 0) {}

    std::vector<CutLine> run(CutOrder order, CutReport& report) {
        make_nodes();
        make_edges(report);
        pair_edges();
        std::vector<Trail> trails = walk();
        for (size_t p = 0; p < polys.size(); p++) {     // what shares nothing stays as it is
            if (polys[p].kind == CutKind::SheetEdge || touched[p]) continue;
            Trail t{polys[p].at, polys[p].kind != CutKind::Open, static_cast<int>(node_at.size() + p), polys[p].id};
            if (t.closed) t.nodes.push_back(t.nodes[0]);
            trails.push_back(std::move(t));
        }
        return arrange(trails, order, report);
    }

private:
    const std::vector<Pt>& pts;
    const std::vector<Poly>& polys;
    const double tol;
    std::vector<char> touched;               // shares a point or a line with something, itself included
    std::vector<int> node_at;                // input point of a node
    std::vector<std::vector<int>> node_of;   // node per polyline and vertex
    std::vector<double> moved;               // furthest any line had to move to reach the node
    std::vector<int> owner;                  // first part with a vertex at the node, -1 for a sheet corner
    std::vector<Edge> edges;
    std::vector<int> first, ends;            // half edges at a node: 2 * edge + (0 at a, 1 at b)
    std::vector<int> mate;                   // the half edge a trail goes on with, -1 = the trail ends here

    Pt node(int n) const { return pts[node_at[n]]; }

    void make_nodes() {
        std::vector<Pt> all;
        std::vector<int> source;
        for (const Poly& p : polys) for (const int i : p.at) { all.push_back(pts[i]); source.push_back(i); }
        const PointTree tree(all);
        size_t parts = 0;       // the sheets come last and never pull a point of a part
        for (const Poly& p : polys) if (p.kind != CutKind::SheetEdge) parts += p.at.size();
        std::vector<int> to(all.size(), -1);
        std::vector<double> d(all.size(), 0.0);
        for (size_t v = 0; v < all.size(); v++) {
            if (to[v] >= 0) continue;
            const int n = static_cast<int>(node_at.size());
            node_at.push_back(source[v]);
            to[v] = n;
            d[v] = -1;
            tree.near_segment(all[v], all[v], tol, [&](int w) {
                const double e = dist(all[v], all[w]);
                if (e > tol || (to[w] >= 0 && (e >= d[w] || (v >= parts && static_cast<size_t>(w) < parts)))) return;
                to[w] = n;
                d[w] = e;
            });
        }
        moved.assign(node_at.size(), 0.0);
        owner.assign(node_at.size(), -1);
        size_t v = 0;
        for (size_t p = 0; p < polys.size(); p++) {
            node_of.emplace_back(to.begin() + v, to.begin() + v + polys[p].at.size());
            for (size_t k = 0; k < polys[p].at.size(); k++, v++) {
                moved[to[v]] = std::max(moved[to[v]], d[v]);
                if (polys[p].kind != CutKind::SheetEdge) touch(static_cast<int>(p), to[v]);
            }
        }
    }

    void touch(int poly, int n) {
        if (owner[n] < 0) owner[n] = poly;
        else if (owner[n] != poly) touched[poly] = touched[owner[n]] = 1;
    }

    void make_edges(CutReport& report) {
        std::vector<Pt> at(node_at.size());
        for (size_t n = 0; n < at.size(); n++) at[n] = node(static_cast<int>(n));
        const PointTree tree(at);
        std::vector<Edge> pieces;
        std::vector<std::pair<double, int>> on;
        for (size_t p = 0; p < polys.size(); p++) {
            const Poly& poly = polys[p];
            const int n = static_cast<int>(poly.at.size());
            for (int k = 0; k < poly.edges(); k++) {
                int i = k, j = (k + 1) % n;
                if (std::make_pair(pts[poly.at[j]].x, pts[poly.at[j]].y) < std::make_pair(pts[poly.at[i]].x, pts[poly.at[i]].y))
                    std::swap(i, j);   // the same pieces in both directions
                const Pt a = pts[poly.at[i]], b = pts[poly.at[j]], ab = b - a;
                const int from = node_of[p][i], to = node_of[p][j];
                if (from == to) continue;
                const double len = std::sqrt(dot(ab, ab));
                const double t0 = dot(at[from] - a, ab) / len, t1 = dot(at[to] - a, ab) / len;
                on.clear();
                tree.near_segment(a, b, tol, [&](int c) {
                    const double t = dot(at[c] - a, ab) / len;
                    if (c != from && c != to && t > t0 && t < t1 && std::fabs(cross(ab, at[c] - a)) <= tol * len) on.push_back({t, c});
                });
                std::sort(on.begin(), on.end());
                on.push_back({t1, to});
                int last = from;
                for (const auto& [t, c] : on) {
                    pieces.push_back({std::min(last, c), std::max(last, c), static_cast<int>(p)});
                    last = c;
                    if (c == to) continue;
                    moved[c] = std::max(moved[c], std::fabs(cross(ab, at[c] - a)) / len);
                    if (poly.kind != CutKind::SheetEdge && owner[c] >= 0) touch(static_cast<int>(p), c);
                }
            }
        }
        std::sort(pieces.begin(), pieces.end(), [](const Edge& u, const Edge& v) {
            return u.a != v.a ? u.a < v.a : u.b != v.b ? u.b < v.b : u.poly < v.poly;
        });
        const auto run_end = [&](size_t i) {
            size_t j = i;
            while (j < pieces.size() && pieces[j].a == pieces[i].a && pieces[j].b == pieces[i].b) j++;
            return j;
        };
        // sheets come last among equals
        const auto on_sheet = [&](size_t end) { return polys[pieces[end - 1].poly].kind == CutKind::SheetEdge; };
        for (size_t i = 0, j; i < pieces.size(); i = j) {
            j = run_end(i);
            for (size_t k = i; k < j; k++)
                if (polys[pieces[k].poly].kind != CutKind::SheetEdge &&
                    (on_sheet(j) || (k > i && pieces[k].poly == pieces[k - 1].poly))) touched[pieces[k].poly] = 1;
        }
        for (size_t i = 0, j; i < pieces.size(); i = j) {
            j = run_end(i);
            const CutKind kind = polys[pieces[i].poly].kind;
            if (kind == CutKind::SheetEdge || !touched[pieces[i].poly]) continue;
            if (on_sheet(j)) report.sheet_edge += dist(at[pieces[i].a], at[pieces[i].b]);
            else {
                edges.push_back(pieces[i]);
                if (j > i + 1) for (const int n : {pieces[i].a, pieces[i].b}) report.shared.push_back(node_at[n]);
            }
        }
    }

    int node_of_half(int h) const { return h & 1 ? edges[h >> 1].b : edges[h >> 1].a; }

    // 0 when the line goes straight on from one half edge to the other, 2 when it turns back.
    double bend(int g, int h) const {
        const Pt u = node(node_of_half(g ^ 1)) - node(node_of_half(g)), v = node(node_of_half(h ^ 1)) - node(node_of_half(h));
        return 1 + dot(u, v) / std::sqrt(dot(u, u) * dot(v, v));
    }

    void link(int g, int h) { if (g >= 0) mate[g] = h; if (h >= 0) mate[h] = g; }

    void pair_edges() {
        const int half = 2 * static_cast<int>(edges.size());
        first.assign(node_at.size() + 1, 0);
        for (int h = 0; h < half; h++) first[node_of_half(h) + 1]++;
        std::partial_sum(first.begin(), first.end(), first.begin());
        ends.resize(half);
        std::vector<int> next(first.begin(), first.end() - 1);
        for (int h = 0; h < half; h++) ends[next[node_of_half(h)]++] = h;
        mate.assign(half, -1);

        constexpr int kMany = 24;   // above it the pairs are taken by angle, which is not always the straightest
        std::vector<std::pair<double, std::pair<int, int>>> pairs;
        for (size_t n = 0; n + 1 < first.size(); n++) {
            const int lo = first[n], count = first[n + 1] - lo;
            if (count > kMany) {
                std::vector<std::pair<double, int>> turn;
                for (int i = 0; i < count; i++) {
                    const Pt d = node(node_of_half(ends[lo + i] ^ 1)) - node(static_cast<int>(n));
                    turn.push_back({std::atan2(d.y, d.x), ends[lo + i]});
                }
                std::sort(turn.begin(), turn.end());
                for (int i = 0; i < count / 2; i++) link(turn[i].second, turn[i + count / 2].second);
                continue;
            }
            pairs.clear();
            for (int i = 0; i < count; i++)
                for (int j = i + 1; j < count; j++) pairs.push_back({bend(ends[lo + i], ends[lo + j]), {ends[lo + i], ends[lo + j]}});
            std::sort(pairs.begin(), pairs.end());
            for (const auto& p : pairs)
                if (mate[p.second.first] < 0 && mate[p.second.second] < 0) link(p.second.first, p.second.second);
        }

        // which trail an edge is on, and whether that is a loop
        Joined trail(edges.size());
        for (int h = 0; h < half; h++) if (mate[h] >= 0) trail.join(h >> 1, mate[h] >> 1);
        std::vector<char> loop(edges.size(), 1);
        for (int h = 0; h < half; h++) if (mate[h] < 0) loop[trail.root(h >> 1)] = 0;

        // Joins loops to the trails they meet by swapping partners at a common node. One visit per node is enough:
        // afterwards no loop there meets another trail, and later swaps only join more.
        for (size_t n = 0; n + 1 < first.size(); n++) {
            std::vector<int> through;   // one half edge per passage; the one that ends here has no mate
            for (int i = first[n]; i < first[n + 1]; i++)
                if (mate[ends[i]] < ends[i]) through.push_back(ends[i]);
            const auto can = [&](int g, int h) {
                const int a = trail.root(g >> 1), b = trail.root(h >> 1);
                return a != b && (loop[a] || loop[b]);
            };
            const auto swap = [&](int g, int h) {
                const int a = trail.root(g >> 1), b = trail.root(h >> 1), g2 = mate[g], h2 = mate[h];
                const auto cost = [&](int u, int v) { return u >= 0 && v >= 0 ? bend(u, v) : 0.0; };
                const bool straight = cost(g, h) + cost(g2, h2) <= cost(g, h2) + cost(g2, h);
                mate[g] = mate[h] = -1;
                if (g2 >= 0) mate[g2] = -1;
                if (h2 >= 0) mate[h2] = -1;
                if (straight) { link(g, h); link(g2, h2); } else { link(g, h2); link(g2, h); }
                const bool both = loop[a] && loop[b];
                trail.join(a, b);
                loop[trail.root(a)] = both;
            };
            // After a swap the half edges in `through` still stand for different passages only as long as no two of
            // them were linked; relist them.
            for (bool again = true; again && through.size() > 1;) {
                again = false;
                if (through.size() > kMany) {
                    for (size_t i = 1; i < through.size(); i++) if (can(through[0], through[i])) swap(through[0], through[i]);
                    break;
                }
                int g = -1, h = -1;
                double best = std::numeric_limits<double>::infinity();
                for (size_t i = 0; i < through.size(); i++)
                    for (size_t j = i + 1; j < through.size(); j++) {
                        if (!can(through[i], through[j])) continue;
                        const int g2 = mate[through[i]], h2 = mate[through[j]];
                        const auto cost = [&](int u, int v) { return u >= 0 && v >= 0 ? bend(u, v) : 0.0; };
                        const double c = std::min(cost(through[i], through[j]) + cost(g2, h2), cost(through[i], h2) + cost(g2, through[j]))
                                       - cost(through[i], g2) - cost(through[j], h2);
                        if (c < best) { best = c; g = through[i]; h = through[j]; }
                    }
                if (g < 0) break;
                swap(g, h);
                again = true;
                through.clear();
                for (int i = first[n]; i < first[n + 1]; i++)
                    if (mate[ends[i]] < ends[i]) through.push_back(ends[i]);
            }
        }
    }

    std::vector<Trail> walk() {
        Joined group(node_at.size());
        for (const Edge& e : edges) group.join(e.a, e.b);
        std::vector<Trail> trails;
        std::vector<char> done(edges.size(), 0);
        const auto follow = [&](int h, bool closed) {
            Trail t{{node_of_half(h)}, closed, group.root(node_of_half(h)), -1};
            while (h >= 0 && !done[h >> 1]) {
                done[h >> 1] = 1;
                t.nodes.push_back(node_of_half(h ^ 1));
                h = mate[h ^ 1];
            }
            drop_straight(t);
            for (int& n : t.nodes) n = node_at[n];
            trails.push_back(std::move(t));
        };
        const int half = 2 * static_cast<int>(edges.size());
        for (int h = 0; h < half; h++) if (mate[h] < 0 && !done[h >> 1]) follow(h, false);
        for (int h = 0; h < half; h += 2) if (!done[h >> 1]) follow(h, true);
        return trails;
    }

    // How far the line may pass from node v when it goes straight from u's side to w's: the noise that merging made,
    // but never more than what is left of the tolerance.
    double slack(int u, int v, int w) const {
        const Pt a = node(v) - node(u), b = node(w) - node(v);
        if (dot(a, b) <= 0) return -1;
        const double noise = 1e-6 * std::sqrt(std::min(dot(a, a), dot(b, b))) + 2 * std::max({moved[u], moved[v], moved[w]});
        return std::min(tol - moved[v], noise);
    }

    void drop_straight(Trail& t) const {
        std::vector<int>& p = t.nodes;
        const auto straight = [&](int u, int v, int w) {
            const Pt c = node(w) - node(u);
            return std::fabs(cross(c, node(v) - node(u))) <= slack(u, v, w) * std::sqrt(dot(c, c));
        };
        if (t.closed) {         // start at a corner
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
        double lo = 0, hi = 0;
        Pt axis;
        bool open = false;
        for (size_t i = 1; i + 1 < p.size(); i++) {
            const Pt o = node(kept.back()), v = node(p[i]) - o, w = node(p[i + 1]) - o;
            if (!open) { axis = v; lo = -1; hi = 1; }
            const double r = std::sqrt(dot(v, v)), e = slack(p[i - 1], p[i], p[i + 1]);
            open = false;
            if (e >= 0 && r > e && dot(v, w - v) > 0) {
                const double at = std::atan2(cross(axis, v), dot(axis, v)), room = std::asin(e / r);
                lo = std::max(lo, at - room);
                hi = std::min(hi, at + room);
                const double to = std::atan2(cross(axis, w), dot(axis, w));
                open = to >= lo && to <= hi;
            }
            if (!open) kept.push_back(p[i]);
        }
        kept.push_back(p.back());
        p = std::move(kept);
    }

    // Everything inside a closed part comes before the group that this part's border belongs to.
    std::vector<CutLine> arrange(std::vector<Trail>& trails, CutOrder order, CutReport& report) const {
        std::map<int, int> number;       // group key -> dense index
        for (Trail& t : trails) t.part = number.emplace(t.part, static_cast<int>(number.size())).first->second;
        const int groups = static_cast<int>(number.size());
        std::vector<Box> box(groups);
        std::vector<Pt> inside(groups);
        std::vector<int> rank(groups, std::numeric_limits<int>::max());
        for (const Trail& t : trails) {
            for (const int i : t.nodes) box[t.part].add(pts[i]);
            inside[t.part] = pts[t.nodes[0]];
        }
        std::vector<int> group_of(polys.size(), -1);
        Joined joined(node_at.size());
        for (const Edge& e : edges) joined.join(e.a, e.b);
        for (size_t p = 0; p < polys.size(); p++) {
            if (polys[p].kind == CutKind::SheetEdge) continue;
            if (!touched[p]) group_of[p] = number.at(static_cast<int>(node_at.size() + p));
            else for (const int n : node_of[p]) {
                const auto g = number.find(joined.root(n));
                if (g != number.end()) { group_of[p] = g->second; break; }
            }
            if (group_of[p] >= 0) rank[group_of[p]] = std::min(rank[group_of[p]], static_cast<int>(p));
        }

        const std::vector<int> parent = parents(group_of, box, inside);
        std::vector<int> waiting(groups, 0);
        for (const int g : parent) if (g >= 0) waiting[g]++;
        std::vector<std::vector<int>> of_group(groups);
        for (size_t t = 0; t < trails.size(); t++) of_group[trails[t].part].push_back(static_cast<int>(t));

        std::vector<CutLine> lines;
        Box all;
        for (const Box& b : box) { all.add({b.x0, b.y0}); all.add({b.x1, b.y1}); }
        Pt pen{all.x0, all.y0};
        const auto cut = [&](int t, bool backwards) {
            Trail& trail = trails[t];
            if (backwards) std::reverse(trail.nodes.begin(), trail.nodes.end());
            report.travel += dist(pen, pts[trail.nodes.front()]);
            pen = pts[trail.nodes.back()];
            CutLine line;
            line.points = std::move(trail.nodes);
            line.source = trail.source;
            lines.push_back(std::move(line));
        };

        if (order == CutOrder::Input) {      // part by part, each one after what is inside it
            std::vector<int> by_rank(groups), stack;
            std::iota(by_rank.begin(), by_rank.end(), 0);
            std::sort(by_rank.begin(), by_rank.end(), [&](int a, int b) { return rank[a] > rank[b]; });
            std::vector<std::vector<int>> children(groups);
            for (const int g : by_rank) (parent[g] >= 0 ? children[parent[g]] : stack).push_back(g);
            while (!stack.empty()) {
                const int g = stack.back();
                if (!children[g].empty()) {
                    stack.insert(stack.end(), children[g].begin(), children[g].end());
                    children[g].clear();
                    continue;
                }
                stack.pop_back();
                for (const int t : of_group[g]) cut(t, false);
            }
            return lines;
        }
        std::vector<Pt> ends_at;         // both ends of every line; a closed line starts where it starts
        for (const Trail& t : trails) { ends_at.push_back(pts[t.nodes.front()]); ends_at.push_back(pts[t.nodes.back()]); }
        PointTree tree(ends_at);
        std::vector<int> left(groups);
        const auto release = [&](int g) {
            for (const int t : of_group[g]) { tree.switch_on(2 * t, true); if (!trails[t].closed) tree.switch_on(2 * t + 1, true); }
        };
        for (int g = 0; g < groups; g++) {
            left[g] = static_cast<int>(of_group[g].size());
            if (!waiting[g]) release(g);
        }
        for (int e; (e = tree.nearest(pen)) >= 0;) {
            const int g = trails[e / 2].part;
            tree.switch_on(e, false);
            tree.switch_on(e ^ 1, false);
            cut(e / 2, e & 1);
            if (--left[g] == 0 && parent[g] >= 0 && --waiting[parent[g]] == 0) release(parent[g]);
        }
        return lines;
    }

    // The group whose border lies closest around each group, or -1. A sweep over x finds the borders in question.
    std::vector<int> parents(const std::vector<int>& group_of, const std::vector<Box>& box, const std::vector<Pt>& inside) const {
        std::vector<int> parent(box.size(), -1);
        struct Ring { Box box; int poly; };
        std::vector<Ring> rings;
        for (size_t p = 0; p < polys.size(); p++) {
            if (polys[p].kind != CutKind::Ring || group_of[p] < 0) continue;
            Ring r{Box(), static_cast<int>(p)};
            for (const int i : polys[p].at) r.box.add(pts[i]);
            rings.push_back(r);
        }
        std::sort(rings.begin(), rings.end(), [](const Ring& a, const Ring& b) { return a.box.x0 != b.box.x0 ? a.box.x0 < b.box.x0 : a.poly < b.poly; });
        std::vector<int> by_x(box.size());
        std::iota(by_x.begin(), by_x.end(), 0);
        std::sort(by_x.begin(), by_x.end(), [&](int a, int b) { return box[a].x0 != box[b].x0 ? box[a].x0 < box[b].x0 : a < b; });
        std::vector<Ring> active;
        size_t next = 0;
        for (const int g : by_x) {
            while (next < rings.size() && rings[next].box.x0 <= box[g].x0) active.push_back(rings[next++]);
            active.erase(std::remove_if(active.begin(), active.end(), [&](const Ring& r) { return r.box.x1 < box[g].x0; }), active.end());
            double smallest = std::numeric_limits<double>::infinity();
            for (const Ring& r : active) {
                const double area = r.box.area();
                if (group_of[r.poly] == g || area >= smallest || !r.box.holds(box[g])) continue;
                // the box of the other group must be larger, so that two groups never wait for each other
                if (box[group_of[r.poly]].area() <= box[g].area() || !contains(polys[r.poly], inside[g])) continue;
                smallest = area;
                parent[g] = group_of[r.poly];
            }
        }
        return parent;
    }

    bool contains(const Poly& ring, Pt p) const {
        bool in = false;
        for (size_t i = 0, j = ring.at.size() - 1; i < ring.at.size(); j = i++) {
            const Pt a = pts[ring.at[i]], b = pts[ring.at[j]];
            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) in = !in;
        }
        return in;
    }
};

// A ten-thousandth of the middle part size, at least 0.00003 units: far below any detail one cuts, and above the gaps
// OpenNest2 leaves between touching parts (up to 0.013 mm on 300 mm parts, and in files in metres up to 0.03 mm
// whatever their size). Never more than 1/500 of the size.
double cut_tolerance(const std::vector<Pt>& pts, const std::vector<Poly>& polys) {
    std::vector<double> sizes;
    double far = 0;
    for (const Poly& p : polys) {
        Box b;
        for (const int i : p.at) { b.add(pts[i]); far = std::max({far, std::fabs(pts[i].x), std::fabs(pts[i].y)}); }
        if (p.kind != CutKind::SheetEdge) sizes.push_back(b.diagonal());
    }
    if (sizes.empty()) return 0;
    std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
    const double size = sizes[sizes.size() / 2];
    return std::max(std::min(std::max(1e-4 * size, 3e-5), 2e-3 * size), 1e-13 * far);
}

} // namespace

std::vector<CutLine> cut_lines(int count, const int* sizes, const double* xy, const int* kinds, const int* sheets,
                               double tolerance, CutOrder order, CutReport& report) {
    report = CutReport();
    std::vector<Pt> pts;
    std::vector<Poly> polys;
    for (int p = 0, i = 0; p < count; p++) {
        const int kind = kinds ? kinds[p] : 0;
        if (sizes[p] < 0 || kind < 0 || kind > 2) throw std::invalid_argument("polyline");
        Poly poly{{}, static_cast<CutKind>(kind), p};
        for (int k = 0; k < sizes[p]; k++, i++) {
            pts.push_back({xy[2 * i], xy[2 * i + 1]});
            if (!std::isfinite(pts[i].x) || !std::isfinite(pts[i].y)) throw std::invalid_argument("coordinate");
            if (poly.at.empty() || dist(pts[poly.at.back()], pts[i]) > 0) poly.at.push_back(i);
        }
        if (poly.kind != CutKind::Open)
            while (poly.at.size() > 1 && !(dist(pts[poly.at.back()], pts[poly.at[0]]) > 0)) poly.at.pop_back();
        if (poly.at.size() < 2) continue;                                            // a point is no line
        polys.push_back(std::move(poly));
    }
    report.tolerance = tolerance > 0 ? tolerance : cut_tolerance(pts, polys);

    // sheet of every polyline
    std::vector<Box> box(polys.size());
    for (size_t p = 0; p < polys.size(); p++) for (const int i : polys[p].at) box[p].add(pts[i]);
    std::vector<int> outer;                                                          // sheet outlines that lie in no other
    for (size_t p = 0; p < polys.size() && !sheets; p++) {
        bool inner = false;
        for (size_t q = 0; q < polys.size() && !inner && polys[p].kind == CutKind::SheetEdge; q++)
            inner = q != p && polys[q].kind == CutKind::SheetEdge && box[q].holds(box[p]) && (box[q].area() > box[p].area() || q < p);
        if (polys[p].kind == CutKind::SheetEdge && !inner) outer.push_back(static_cast<int>(p));
    }
    std::map<int, std::vector<Poly>> by_sheet;
    for (size_t p = 0; p < polys.size(); p++) {
        int s = sheets ? sheets[polys[p].id] : -1;
        const Pt middle{(box[p].x0 + box[p].x1) / 2, (box[p].y0 + box[p].y1) / 2};
        for (size_t k = 0; k < outer.size() && s < 0; k++) if (box[outer[k]].holds(middle)) s = static_cast<int>(k);
        const size_t n = polys[p].at.size();
        if (polys[p].kind != CutKind::SheetEdge) {
            report.starts_before++;
            for (int k = 0; k < polys[p].edges(); k++) report.length_before += dist(pts[polys[p].at[k]], pts[polys[p].at[(k + 1) % n]]);
        }
        by_sheet[s].push_back(polys[p]);
    }

    std::vector<CutLine> lines;
    for (auto& [sheet, group] : by_sheet) {
        std::stable_partition(group.begin(), group.end(), [](const Poly& p) { return p.kind != CutKind::SheetEdge; });
        SheetCut job(pts, group, report.tolerance);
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
