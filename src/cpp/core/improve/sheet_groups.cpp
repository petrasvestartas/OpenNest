#include "sheet_groups.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "ClipperFast.h"
#include "full_sheets.h"
#include "../geometry/ring_math.h"

namespace on_core {
namespace {

constexpr double kPi = 3.14159265358979323846;
// Work beside the edge pairs, in their unit of about 3 ns. Without it a search in which nearly
// every try fails would hardly end.
constexpr double ROUND_WORK = 50; // a round, per part and sheet: the lists
constexpr double TRY_WORK = 40;   // a place beside a part that is looked at for the first time
constexpr double FOUND_WORK = 10; // a list of such places found again
constexpr double POINT_WORK = 50; // a point of an outline in the last check of a sheet

// Without less waiting for this share of the work the search ends. On about 100 jobs up to 0.63
// passed before a sheet was saved.
constexpr double IDLE_WORK =
    2.0 / 3; // the same with many parts, so hopeless jobs do not get the larger limit
// At the fewest sheets by area only the rest of the last sheet can get larger: a tenth of the
// limits for that.
constexpr double REST_SEARCH = 0.07; // for fewer parts that wait
constexpr double REST_STRIP = 0.03;  // for their narrow strip

struct Vec {
    double x = 0;
    double y = 0;
};

Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y};
}

Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y};
}

Vec operator*(Vec a, double k) {
    return {a.x * k, a.y * k};
}

double dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y;
}

double cross(Vec a, Vec b) {
    return a.x * b.y - a.y * b.x;
}

double length(Vec a) {
    return std::sqrt(dot(a, a));
}

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    void add(Vec p) {
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
};

/// An edge with free space on its left: of a sheet as drawn anticlockwise, of a part turned round.
/// `first` and `last` are the corners it had before the outline was rounded there; without rounding
/// they are a and b.
struct Edge {
    Vec a;
    Vec b;
    Vec dir;
    double len = 0;
    Vec first;
    Vec last;
    bool lean = false;
}; // lean: tried as a contact

/// An edge with its direction and length.
Edge edge(Vec a, Vec b) {
    Edge e{a,
        b,
        b - a,
        length(b - a),
        a,
        b};

    if (e.len > 0)
        e.dir = e.dir * (1 / e.len);

    return e;
}

/// A part as drawn, material on the left of every ring.
struct Part {
    std::vector<std::vector<Vec>> rings;

    /// Edges a neighbour can be laid against, of the outline with small bends straightened.
    std::vector<Edge> guide;
    bool bent = false; // the guides are not the outline itself
    double area = 0;
    double perimeter = 0;
    double reach = 0; // largest distance of two corners
    int rotations = 0;
    int points = 0;
    Vec inner;                  // a point in the material
    std::vector<double> angles; // to begin a sheet with
};

/// A part turned by `angle`, about its own origin.
struct Turned {
    int group = 0;
    double angle = 0;
    Box box;
    std::vector<std::vector<Vec>> rings;
    Vec inner;
    std::vector<Edge> guide; // turned round: free space on the left
    std::vector<Vec> probes; // ends and middles of the guides
};

/// A copy at a place, with the length it shares with its neighbours.
struct Pose {
    std::shared_ptr<const Turned> part;
    Vec at;
    double contact = 0;
    std::uint64_t name = 0;
};

/// A sheet that is partly filled.
struct State {
    std::vector<Pose> placed;
    std::vector<int> left;  // copies that wait, per group
    std::vector<Pose> open; // where they could lie, each beside an edge
    double area = 0;
    double contact = 0;
    double cost = 0;
    std::uint64_t key = 0;
};

/// A possible next step of the search.
struct Choice {
    int parent = 0;
    size_t pose = 0;
    double value = 0;
    std::uint64_t key = 0;
};

/// 0, 32, 16, 48, ...: any first numbers of this order lie spread over 0 to 63.
int bits(int k) {
    int r = 0;

    for (int i = 0; i < 6; i++)
        if (k >> i & 1)
            r |= 32 >> i;

    return r;
}

double signed_area(const std::vector<Vec>& r) {
    double s = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        s += cross(r[j], r[i]);

    return 0.5 * s;
}

/// The points of a ring in the wanted direction.
std::vector<Vec> to_ring(const std::vector<double>& xy, bool left) {
    std::vector<Vec> r;

    for (size_t k = 0; k + 1 < xy.size(); k += 2)
        r.push_back({xy[k], xy[k + 1]});

    if ((signed_area(r) > 0) != left)
        std::reverse(r.begin(), r.end());

    return r;
}

/// True when the point lies in the material of the rings.
bool inside(const std::vector<std::vector<Vec>>& rings, Vec p) {
    bool in = false;

    for (const std::vector<Vec>& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            if ((r[i].y > p.y) != (r[j].y > p.y) &&
                p.x < (r[j].x - r[i].x) * (p.y - r[i].y) / (r[j].y - r[i].y) + r[i].x)
                in = !in;

    return in;
}

/// A point well inside the material.
Vec point_inside(const std::vector<std::vector<Vec>>& rings) {
    // the middle of the widest stretch of material on a few heights
    Box b;

    for (Vec p : rings[0])
        b.add(p);

    Vec best = rings[0][0];
    double widest = -1;

    for (double t : {0.5,
             0.37,
             0.63,
             0.21,
             0.79,
             0.08,
             0.92}) {
        const double y = b.y0 + t * (b.y1 - b.y0);
        std::vector<double> xs;

        for (const std::vector<Vec>& r : rings)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                if ((r[i].y > y) != (r[j].y > y))
                    xs.push_back((r[j].x - r[i].x) * (y - r[i].y) / (r[j].y - r[i].y) + r[i].x);

        std::sort(xs.begin(), xs.end());

        for (size_t k = 0; k + 1 < xs.size(); k += 2)
            if (xs[k + 1] - xs[k] > widest) {
                widest = xs[k + 1] - xs[k];
                best = {0.5 * (xs[k] + xs[k + 1]), y};
            }
    }

    return best;
}

/// Fills one sheet so that the parts lie edge to edge.
class Filler {
public:
    Filler(
        const std::vector<TidyGroup>& groups, const TidySheet& sheet,
        const GroupSearchSettings& settings
    )
        : settings_(settings) {
        for (size_t k = 0; k < sheet.rings.size(); k++)
            if (sheet.rings[k].size() >= 6)
                sheet_.push_back(to_ring(sheet.rings[k], k == 0));

        Box b;

        for (Vec p : sheet_[0])
            b.add(p);

        sheet_box_ = b;
        size_ = std::max(b.x1 - b.x0, b.y1 - b.y0);
        eps_ = 1e-7 * size_;
        near_ = 2e-3 * size_;
        rect_ = sheet_.size() == 1 && sheet_[0].size() == 4 &&
                std::fabs(signed_area(sheet_[0]) - (b.x1 - b.x0) * (b.y1 - b.y0)) <
                    1e-9 * size_ * size_;
        sheet_area_ = 0;

        for (const std::vector<Vec>& r : sheet_) {
            sheet_area_ += signed_area(r);

            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                sheet_edges_.push_back(edge(r[j], r[i]));

                if (cross(r[i] - r[j], r[(i + 1) % r.size()] - r[i]) < 0)
                    inner_corners_.push_back(r[i]);
            }
        }

        for (const TidyGroup& g : groups)
            parts_.push_back(make_part(g));
    }

    /// How a sheet is filled: width of the search, first part, prices of the parts.
    struct Rule {
        int beam = 24;
        int first = -1;
        std::vector<double> cost;
    }; // cost: per length of outline, for every group

    std::vector<double> even_cost() const {
        return std::vector<double>(parts_.size(), 0.2);
    }

    /// By edges alone, and once more begun with the longest part when that one fits the sheet only
    /// at some angles.
    State fill(const std::vector<int>& pool, int beam) {
        State best = fill({}, pool, {beam, -1, even_cost()});
        int longest = -1;

        for (int g : pool)
            if (longest < 0 || parts_[g].reach > parts_[longest].reach)
                longest = g;

        if (best.placed.size() < pool.size() && longest >= 0 && !parts_[longest].angles.empty()) {
            State other = fill({}, pool, {beam, longest, even_cost()});

            if (other.area > best.area)
                best = std::move(other);
        }

        return best;
    }

    /// `kept` stays where it is. rule.first: the group a sheet is begun with, -1: any.
    State fill(const std::vector<Pose>& kept, const std::vector<int>& pool, const Rule& rule) {
        cost_ = rule.cost;

        if (held_ > 12000000) { // about 200 MB
            turned_.clear();
            places_.clear();
            held_ = 0;
        }

        std::vector<State> states;
        states.push_back(first_state(kept, pool, rule.first));
        State best = states[0];

        while (!states.empty() && !out()) {
            size_t most = static_cast<size_t>(rule.beam);

            if (states[0].placed.empty())
                most = static_cast<size_t>(std::max(2 * rule.beam, 24));

            std::vector<State> next;
            std::unordered_set<std::uint64_t> seen;

            for (const Choice& c : choices(states)) {
                if (next.size() >= most || out())
                    break;

                if (!seen.insert(c.key).second)
                    continue;

                next.push_back(with(states[c.parent], states[c.parent].open[c.pose]));

                if (next.back().area > best.area + 1e-9)
                    best = next.back();
            }

            states = std::move(next);

            if (best.placed.size() == kept.size() + pool.size())
                break;
        }

        return best;
    }

    /// A sheet with the kept parts; `first` is placed if it is given.
    State first_state(const std::vector<Pose>& kept, const std::vector<int>& pool, int first) {
        State start;
        start.left.assign(parts_.size(), 0);

        for (int g : pool)
            start.left[g]++;

        for (const Pose& p : kept)
            add(start, p);

        if (first >= 0 && kept.empty()) {
            begin_with(start, first);
            return start;
        }

        lean(start, nullptr);

        for (const Pose& p : kept)
            lean(start, &p);

        return start;
    }

    /// The 60 best next steps of every state, the best of all first.
    std::vector<Choice> choices(const std::vector<State>& states) {
        std::vector<Choice> found;

        for (size_t s = 0; s < states.size(); s++) {
            std::vector<Choice> own;

            for (size_t k = 0; k < states[s].open.size(); k++) {
                const Pose& p = states[s].open[k];
                own.push_back(
                    {static_cast<int>(s),
                        k,
                        value(states[s], p),
                        states[s].key + mix(p.name)}
                );
            }

            const auto end = own.begin() + static_cast<long>(std::min<size_t>(own.size(), 60));
            std::partial_sort(
                own.begin(),
                end,
                own.end(),
                before
            );
            found.insert(found.end(), own.begin(), end);
        }

        std::sort(found.begin(), found.end(), before);

        return found;
    }

    static bool before(const Choice& a, const Choice& b) {
        if (a.value != b.value)
            return a.value > b.value;

        return a.key < b.key;
    }

    double sheet_area() const {
        return sheet_area_;
    }

    const Box& sheet_box() const {
        return sheet_box_;
    }

    bool rectangle() const {
        return rect_;
    }

    const std::vector<Part>& parts() const {
        return parts_;
    }

    /// A copy of a given layout.
    Pose pose_of(const TidyCopy& c) {
        return {turned(c.group, c.angle, true), {c.tx, c.ty},
            0,
            name(c.group, c.angle, {c.tx, c.ty})};
    }

    double work = 0; // edge pairs, about what a fill costs
    /// What else takes time; it ends the search, but no choice within it depends on it.
    double extra = 0;

    double all_work() const {
        return work + extra;
    }

    double clock() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    }

    bool clock_out() const {
        return settings_.seconds > 0 && clock() > share_ * settings_.seconds;
    }

    bool out() const {
        return (settings_.stopped && settings_.stopped()) || all_work() > share_ * most_work() ||
               clock_out();
    }

    double most_work() const {
        if (settings_.work > 0)
            return settings_.work;

        return GROUP_WORK;
    }

    void share(double part) {
        share_ = part;
    } // of the limits, from now on

    void share_more(double part) { // beyond what is used
        double used = all_work() / most_work();

        if (settings_.seconds > 0)
            used = std::max(used, clock() / settings_.seconds);

        share_ = std::min(1.0, used + part);
    }

    double work_left() const {
        return share_ * most_work() - all_work();
    }

    /// A twelfth of the work, or a tenth of what is done in the time when that is less, about 1e8 a
    /// second.
    double most_for_one() const {
        if (settings_.seconds > 0)
            return std::min(most_work() / 12, 1e7 * settings_.seconds);

        return most_work() / 12;
    }

    double seconds_left() const {
        if (settings_.seconds <= 0)
            return 0; // no limit

        return std::max(0.05, share_ * settings_.seconds - clock());
    }

private:
    /// Prepares a part for the search.
    Part make_part(const TidyGroup& g) {
        Part p;

        for (size_t k = 0; k < g.rings.size(); k++)
            if (g.rings[k].size() >= 6)
                p.rings.push_back(to_ring(g.rings[k], k == 0));

        p.rotations = g.rotations;

        for (const std::vector<Vec>& r : p.rings) {
            p.area += signed_area(r);
            p.points += static_cast<int>(r.size());

            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
                p.perimeter += length(r[i] - r[j]);

            const std::vector<Edge> own = guides(r, p.bent);
            p.guide.insert(p.guide.end(), own.begin(), own.end());
        }

        for (Vec v : p.rings[0])
            for (Vec w : p.rings[0])
                p.reach = std::max(p.reach, length(v - w));

        p.inner = point_inside(p.rings);
        p.angles = free_angles(p);

        return p;
    }

    /// The edges of a ring that others lie against. Straight edges as they are, short ones between
    /// them are round corners; a curve is straightened first. Sets bent when points were left out.
    std::vector<Edge> guides(const std::vector<Vec>& r, bool& bent) const {
        double straight = 0;
        double around = 0;

        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            const double l = length(r[i] - r[j]);
            around += l;

            if (l >= 0.05 * size_)
                straight += l;
        }

        const bool curve = straight < 0.7 * around;
        std::vector<int> keep(r.size());
        std::iota(keep.begin(), keep.end(), 0);

        if (curve)
            keep = few_points(r);

        if (keep.size() < r.size())
            bent = true;

        std::vector<Edge> own;

        if (keep.size() >= 3)
            for (size_t i = 0, j = keep.size() - 1; i < keep.size(); j = i++)
                own.push_back(edge(r[keep[j]], r[keep[i]]));

        drop_round_corners(own);
        // of a curve edges from all around, of anything else the longest ones
        std::vector<int> order(own.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            if (curve)
                return bits(a) < bits(b);

            return own[a].len > own[b].len;
        });

        for (size_t k = 0; k < order.size() && k < 8; k++)
            own[order[k]].lean = true;

        return own;
    }

    /// The points of a ring that are kept for the search.
    std::vector<int> few_points(const std::vector<Vec>& ring) const {
        std::vector<double> xy;

        for (Vec v : ring) {
            xy.push_back(v.x);
            xy.push_back(v.y);
        }

        const std::vector<unsigned char> free(ring.size(), 0);

        return rdp_ring({static_cast<int>(ring.size()), xy.data()}, 5e-4 * size_, free.data());
    }

    /// Leaves out the short edges when three others stay, and gives those the corner they meet in.
    void drop_round_corners(std::vector<Edge>& own) const {
        const auto small = [&](const Edge& e) {
            return e.len < 0.02 * size_;
        };
        const long count = std::count_if(own.begin(), own.end(), small);

        if (count + 3 > static_cast<long>(own.size()))
            return;

        const bool round = own.size() > 4 && count > 0;
        own.erase(std::remove_if(own.begin(), own.end(), small), own.end());

        if (!round)
            return;

        for (size_t i = 0, j = own.size() - 1; i < own.size(); j = i++) {
            Edge& e = own[j];
            Edge& f = own[i]; // the corner between e and f
            const double turn = cross(e.dir, f.dir);

            if (std::fabs(turn) < 0.05)
                continue;

            const Vec corner = e.b + e.dir * (cross(f.a - e.b, f.dir) / turn);

            if (length(corner - e.b) < 0.03 * size_ && length(corner - f.a) < 0.03 * size_)
                e.last = f.first = corner;
        }
    }

    /// The part at an angle, computed once.
    std::shared_ptr<const Turned> turned(int group, double angle, bool placed = false) {
        const std::uint64_t key = mix(static_cast<std::uint64_t>(group) + 1) ^ grid(angle * size_);
        std::shared_ptr<const Turned>& known = turned_[key];

        // An almost equal angle will do for a part that gets its place here, not for one that has
        // it already. The angle of such a one is not kept either: an engine rounds it, and beside
        // it no part would fit without play.
        if (known && known->group == group && (!placed || known->angle == angle))
            return known;

        const Part& p = parts_[group];
        held_ += static_cast<size_t>(p.points) + 10 * p.guide.size();
        std::shared_ptr<Turned> q = std::make_shared<Turned>();
        q->group = group;
        q->angle = angle;
        const double c = std::cos(angle);
        const double s = std::sin(angle);
        const auto turn = [&](Vec v) {
            return Vec{c * v.x - s * v.y, s * v.x + c * v.y};
        };

        for (const std::vector<Vec>& r : p.rings) {
            q->rings.emplace_back();
            q->rings.back().reserve(r.size());

            for (Vec v : r)
                q->rings.back().push_back(turn(v));
        }

        for (Vec v : q->rings[0])
            q->box.add(v);

        q->inner = turn(p.inner);

        for (const Edge& e : p.guide) {
            Edge f = edge(turn(e.b), turn(e.a));
            f.lean = e.lean;
            f.first = turn(e.last);
            f.last = turn(e.first);
            q->guide.push_back(f);

            for (Vec v : {f.a, f.b, (f.a + f.b) * 0.5})
                q->probes.push_back(v);
        }

        if (placed)
            return q;

        return known = q;
    }

    /// The edges of `rings`, moved by `by`, that reach into the box.
    void reaching(
        const std::vector<std::vector<Vec>>& rings,
        Vec by,
        const Box& box,
        std::vector<std::pair<Vec, Vec>>& out
    ) {
        out.clear();
        // eps to all sides: an edge on the side of the box may not be lost by rounding
        const double x0 = box.x0 - by.x - eps_;
        const double x1 = box.x1 - by.x + eps_;
        const double y0 = box.y0 - by.y - eps_;
        const double y1 = box.y1 - by.y + eps_;

        for (const std::vector<Vec>& r : rings) {
            work += static_cast<double>(r.size());
            Vec u = r.back();

            for (const Vec v : r) {
                if (!((u.x < x0 && v.x < x0) || (u.x > x1 && v.x > x1) || (u.y < y0 && v.y < y0) ||
                        (u.y > y1 && v.y > y1)))
                    out.push_back({u + by, v + by});

                u = v;
            }
        }
    }

    /// Do the two boundaries cross deeper than eps, where both can be? `a` is moved by `by`.
    bool crossing(
        const std::vector<std::vector<Vec>>& a,
        Vec by,
        const std::vector<std::vector<Vec>>& b,
        const Box& both
    ) {
        reaching(
            a,
            by,
            both,
            near_a_
        );

        if (near_a_.empty())
            return false;

        reaching(
            b, {},
            both,
            near_b_
        );
        work += static_cast<double>(near_a_.size() * near_b_.size());

        for (const auto& [p, q] : near_a_) {
            const Vec d = q - p;
            const double tol = eps_ * std::sqrt(dot(d, d));

            for (const auto& [u, v] : near_b_) {
                const double cu = cross(d, u - p);
                const double cv = cross(d, v - p);

                if (!((cu > tol && cv < -tol) || (cu < -tol && cv > tol)))
                    continue;

                const Vec e = v - u;
                const double tol2 = eps_ * std::sqrt(dot(e, e));
                const double cp = cross(e, p - u);
                const double cq = cross(e, q - u);

                if ((cp > tol2 && cq < -tol2) || (cp < -tol2 && cq > tol2))
                    return true;
            }
        }

        return false;
    }

    /// Is one of the points, moved by `by`, inside `b` deeper than eps?
    bool deep_inside(
        const std::vector<Vec>& points,
        Vec by,
        const std::vector<std::vector<Vec>>& b,
        const Box& bb
    ) {
        for (const Vec v : points) {
            const Vec p = v + by;

            if (p.x <= bb.x0 + eps_ || p.x >= bb.x1 - eps_ || p.y <= bb.y0 + eps_ ||
                p.y >= bb.y1 - eps_)
                continue;

            for (const std::vector<Vec>& s : b)
                work += static_cast<double>(s.size());

            if (!inside(b, p))
                continue;

            double nearest = 1e300;

            for (const std::vector<Vec>& s : b)
                for (size_t k = 0, l = s.size() - 1; k < s.size(); l = k++)
                    nearest = std::min(
                        nearest, dist_to_segment(
                                     p.x,
                                     p.y,
                                     s[l].x,
                                     s[l].y,
                                     s[k].x,
                                     s[k].y
                                 )
                    );

            if (nearest > eps_)
                return true;
        }

        return false;
    }

    /// True when the part overlaps a placed one.
    bool overlap(const Turned& m, Vec at, const Pose& o) {
        const Turned& p = *o.part;
        const Vec by = at - o.at;
        const Box& a = m.box;
        const Box& b = p.box;

        if (a.x1 + by.x <= b.x0 + eps_ || b.x1 <= a.x0 + by.x + eps_ ||
            a.y1 + by.y <= b.y0 + eps_ || b.y1 <= a.y0 + by.y + eps_)
            return false;

        const Box both{std::max(a.x0 + by.x, b.x0),
            std::max(a.y0 + by.y, b.y0),
            std::min(a.x1 + by.x, b.x1),
            std::min(a.y1 + by.y, b.y1)};

        return crossing(
                   m.rings,
                   by,
                   p.rings,
                   both
               ) ||
               inside(p.rings, m.inner + by) ||
               deep_inside(
                   m.probes,
                   by,
                   p.rings,
                   p.box
               ) ||
               deep_inside(
                   p.probes,
                   by * -1,
                   m.rings,
                   m.box
               );
    }

public:
    /// A sheet of another engine keeps to the sheet and the other parts as exactly as one of
    /// fill(): sound() compares areas only, and a long edge a little too far out is a small area.
    /// Not counted as work.
    bool exact(const std::vector<Pose>& placed) {
        const double before = work;
        bool good = true;

        for (size_t k = 0; k < placed.size() && good; k++) {
            good = on_sheet(*placed[k].part, placed[k].at);

            for (size_t l = 0; l < k && good; l++)
                good = !overlap(*placed[k].part, placed[k].at, placed[l]);
        }

        work = before;

        return good && sound(placed);
    }

    /// The last word on a sheet, with code of its own: no two parts share more area than eps along
    /// their outline.
    bool sound(const std::vector<Pose>& placed) {
        using namespace Clipper2Lib;
        const double scale = 16 / eps_;
        std::vector<Paths64> shapes;
        const auto whole = [&](const std::vector<std::vector<Vec>>& rings, Vec at) {
            Paths64 paths;

            for (const std::vector<Vec>& r : rings) {
                paths.emplace_back();

                for (Vec v : r)
                    paths.back().emplace_back(
                        std::llround((v.x + at.x) * scale), std::llround((v.y + at.y) * scale)
                    );
            }

            return paths;
        };
        const auto shared = [&](const Paths64& a, const Paths64& b, bool rest) {
            return std::fabs(Area(
                       rest ? Difference(a, b, FillRule::NonZero)
                            : Intersect(a, b, FillRule::NonZero)
                   )) /
                   (scale * scale);
        };
        const Paths64 stock = whole(sheet_, {});

        for (const Pose& p : placed) {
            const double most = eps_ * parts_[p.part->group].perimeter;
            shapes.push_back(whole(p.part->rings, p.at));
            extra += POINT_WORK * parts_[p.part->group].points;

            if (shared(shapes.back(), stock, true) > most)
                return false;

            for (size_t k = 0; k + 1 < shapes.size(); k++)
                if (GetBounds(shapes[k]).Intersects(GetBounds(shapes.back())) &&
                    shared(shapes[k], shapes.back(), false) > most)
                    return false;
        }

        return true;
    }

private:
    /// True when the part lies on the sheet and clear of its holes.
    bool on_sheet(const Turned& m, Vec at) {
        if (m.box.x0 + at.x < sheet_box_.x0 - eps_ || m.box.y0 + at.y < sheet_box_.y0 - eps_ ||
            m.box.x1 + at.x > sheet_box_.x1 + eps_ || m.box.y1 + at.y > sheet_box_.y1 + eps_)
            return false;

        if (rect_)
            return true;

        if (!inside(sheet_, m.inner + at) || crossing(
                                                 m.rings,
                                                 at,
                                                 sheet_,
                                                 sheet_box_
                                             ))
            return false;

        for (const std::vector<Vec>& r : m.rings)
            for (Vec v : r) {
                const Vec p = v + at;

                if (inside(sheet_, p))
                    continue;

                double nearest = 1e300;

                for (const Edge& e : sheet_edges_)
                    nearest = std::min(
                        nearest, dist_to_segment(
                                     p.x,
                                     p.y,
                                     e.a.x,
                                     e.a.y,
                                     e.b.x,
                                     e.b.y
                                 )
                    );

                if (nearest > eps_)
                    return false;
            }

        return true;
    }

    bool free_at(const Turned& m, Vec at, const State& state) {
        if (!on_sheet(m, at))
            return false;

        for (const Pose& o : state.placed)
            if (overlap(m, at, o))
                return false;

        return true;
    }

    /// Length along which the part runs beside these edges, moved by `by`; a small distance counts
    /// less.
    double contact(
        const Turned& m,
        Vec at,
        const std::vector<Edge>& edges,
        Vec by
    ) {
        double sum = 0;

        for (const Edge& e : m.guide)
            for (const Edge& f : edges) { // both with free space on the left: they face each other
                if (dot(e.dir, f.dir) > -0.9986)
                    continue; // three degrees

                const Vec a = e.a + at - by - f.a;
                const Vec b = e.b + at - by - f.a;
                const double da = cross(f.dir, a);
                const double db = cross(f.dir, b);
                const double d = 0.5 * std::fabs(da + db);

                if (d > near_ || std::fabs(da - db) > 2 * near_)
                    continue;

                const double ta = dot(a, f.dir);
                const double tb = dot(b, f.dir);
                const double l =
                    std::min(std::max(ta, tb), f.len) - std::max(std::min(ta, tb), 0.0);

                if (l > 0)
                    sum += l * (1 - d / near_);
            }

        work += static_cast<double>(m.guide.size() * edges.size());

        return sum;
    }

    bool close(const Turned& m, Vec at, const Pose& o) const {
        const Box& a = m.box;
        const Box& b = o.part->box;

        return a.x1 + at.x > b.x0 + o.at.x - near_ && b.x1 + o.at.x > a.x0 + at.x - near_ &&
               a.y1 + at.y > b.y0 + o.at.y - near_ && b.y1 + o.at.y > a.y0 + at.y - near_;
    }

    /// Length a part shares with the sheet and the placed parts.
    double contact(const Turned& m, Vec at, const State& state) {
        double sum = contact(
            m,
            at,
            sheet_edges_, {}
        );

        for (const Pose& o : state.placed)
            if (close(m, at, o))
                sum += contact(
                    m,
                    at,
                    o.part->guide,
                    o.at
                );

        return sum;
    }

    /// How far the part can slide along `dir` before it runs into something.
    double slide(
        const Turned& m,
        Vec by,
        Vec dir,
        const State& state
    ) {
        double best = 1e300;
        const auto hit = [&](Vec p, Vec d, const Edge& f) { // f: free space on the left
            const double into = cross(f.dir, d);

            if (into > -1e-6)
                return;

            const double t = cross(f.dir, p - f.a) / -into;

            if (t < -eps_ || t >= best)
                return;

            const double u = dot(p + d * t - f.a, f.dir);

            if (u > eps_ && u < f.len - eps_)
                best = std::max(0.0, t);
        };
        const auto against = [&](const std::vector<Vec>& points,
                                 Vec shift,
                                 Vec d,
                                 const std::vector<Edge>& edges) {
            for (const Edge& f : edges)
                if (cross(f.dir, d) < -1e-6)
                    for (Vec v : points)
                        hit(v + shift, d, f);

            work += static_cast<double>(points.size() * edges.size());
        };
        against(
            m.probes,
            by,
            dir,
            sheet_edges_
        );

        for (const Pose& o : state.placed) {
            against(
                m.probes,
                by - o.at,
                dir,
                o.part->guide
            );
            against(
                o.part->probes,
                o.at - by,
                dir * -1,
                m.guide
            );
        }

        return best;
    }

    /// Angles for a part that leans on nothing yet: the ends and the middle of every range of
    /// angles in which it fits the sheet.
    std::vector<double> free_angles(const Part& part) const {
        std::vector<double> angles;

        if (part.rotations > 0) {
            for (int k = 0; k < std::min(part.rotations, 8); k++)
                angles.push_back(2 * kPi * k / part.rotations);

            return angles;
        }

        const auto fits = [&](double a) {
            const double c = std::cos(a);
            const double s = std::sin(a);
            Box b;

            for (Vec v : part.rings[0])
                b.add({c * v.x - s * v.y, s * v.x + c * v.y});

            return b.x1 - b.x0 <= sheet_box_.x1 - sheet_box_.x0 &&
                   b.y1 - b.y0 <= sheet_box_.y1 - sheet_box_.y0;
        };
        const auto border = [&](double in, double off) {
            for (int k = 0; k < 30; k++) {
                const double m = 0.5 * (in + off);
                (fits(m) ? in : off) = m;
            }

            return in;
        };
        const int n = 360;
        const double step = 2 * kPi / n;
        int first = 0;

        while (first < n && fits(first * step))
            first++;

        if (first == n)
            return angles; // fits at any angle: its edges say enough

        for (int k = first; k < first + n; k++) {
            if (!fits(k * step))
                continue;

            const double lo = border(k * step, (k - 1) * step);

            while (fits((k + 1) * step))
                k++;

            const double hi = border(k * step, (k + 1) * step);

            for (double t : {0.0,
                     0.25,
                     0.5,
                     0.75,
                     1.0})
                angles.push_back(lo + t * (hi - lo));
        }

        return angles;
    }

    std::uint64_t name(int group, double angle, Vec at) const {
        return mix(
            mix(mix(static_cast<std::uint64_t>(group) + 1) ^ grid(angle * size_)) ^
            mix(grid(at.x) * 31 + 7) ^ grid(at.y)
        );
    }

    void offer(State& state, const std::shared_ptr<const Turned>& m, Vec at) {
        state.open.push_back(
            {m,
                at,
                contact(*m, at, state),
                name(m->group, m->angle, at)}
        );
    }

    /// Where a part at `base` that moves along `dir`, to either side, touches the outline of the
    /// sheet.
    void meet_sheet(
        const Turned& m,
        Vec base,
        Vec dir,
        std::vector<Vec>& spots
    ) const {
        const auto meet = [&](Vec p,
                              Vec way,
                              const Edge& f,
                              double sign) {
            const double into = cross(f.dir, way);

            if (std::fabs(into) < 1e-6)
                return;

            const double t = cross(f.dir, f.a - p) / into;
            const double u = dot(p + way * t - f.a, f.dir);

            if (u > -eps_ && u < f.len + eps_)
                spots.push_back(base + dir * (sign * t));
        };

        for (const Edge& f : sheet_edges_)
            for (const Edge& e : m.guide)
                meet(
                    e.a + base,
                    dir,
                    f,
                    1
                );

        for (Vec corner : inner_corners_)
            for (const Edge& e : m.guide)
                meet(
                    corner - base,
                    dir,
                    e,
                    -1
                );
    }

    /// The places in which a part lies with one of its edges on an edge of `by` (null: of the
    /// sheet), free of that one alone. They come up in many layouts, so they are kept. half: a
    /// rectangle looks the same after half a turn.
    struct Place {
        Pose pose;
        Vec dir;
        bool aligned;
    };

    /// Places at which a part lies edge to edge with a placed one, or with the sheet.
    std::shared_ptr<const std::vector<Place>> places(const Pose* by, int group, bool half) {
        std::shared_ptr<const std::vector<Place>>& known = places_[mix(
            (by ? by->name
                : half ? 1
                       : 2) +
            static_cast<std::uint64_t>(group) * 0x9e3779b1u
        )];

        if (known)
            return known;

        std::shared_ptr<std::vector<Place>> made = std::make_shared<std::vector<Place>>();
        const Part& part = parts_[group];
        const bool bent = by && parts_[by->part->group].bent;
        std::unordered_set<std::uint64_t> tried;
        const auto free = [&](const Turned& m, Vec at) {
            return on_sheet(m, at) && !(by && overlap(m, at, *by));
        };

        for (const Edge& f : by ? beside(*by) : sheet_edges_) {
            if (f.len < 0.02 * size_ || (by && !f.lean))
                continue;

            for (const Edge& e : part.guide) {
                if (!e.lean)
                    continue;

                double angle = std::atan2(f.dir.y, f.dir.x) - std::atan2(e.dir.y, e.dir.x);

                if (part.rotations > 0) {
                    const double step = 2 * kPi / part.rotations;
                    const double k = std::round(angle / step);

                    if (std::fabs(angle - k * step) > 1e-6)
                        continue;

                    angle = k * step;
                }

                angle = std::remainder(angle, 2 * kPi);

                if (half && part.rotations % 2 == 0 && (angle <= -1e-9 || angle > kPi - 1e-9))
                    continue;

                const std::shared_ptr<const Turned> m = turned(group, angle);
                const Box& box = m->box;

                if (box.x1 - box.x0 > sheet_box_.x1 - sheet_box_.x0 + 2 * eps_ ||
                    box.y1 - box.y0 > sheet_box_.y1 - sheet_box_.y0 + 2 * eps_)
                    continue;

                const double c = std::cos(angle);
                const double s = std::sin(angle);
                const auto turn = [&](Vec v) {
                    return Vec{c * v.x - s * v.y, s * v.x + c * v.y};
                };
                const bool curves = bent && part.bent; // they only meet middle on middle
                std::vector<Vec> spots;

                if (!curves)
                    spots = {f.first - turn(e.first), f.last - turn(e.last)};

                if (bent || part.bent)
                    spots.push_back((f.a + f.b - turn(e.a) - turn(e.b)) * 0.5);

                const size_t aligned = spots.size();
                // along the line of the edge until the part's box meets the side of the sheet, or
                // the part an edge or inner corner of it
                const Vec base = spots[0];

                if (!curves && !rect_) {
                    meet_sheet(
                        *m,
                        base,
                        f.dir,
                        spots
                    );
                    extra += static_cast<double>(
                        (sheet_edges_.size() + inner_corners_.size()) * m->guide.size()
                    );
                } else if (!curves)
                    for (const auto& [lo, hi, d] :
                        {std::tuple<double, double, double>{sheet_box_.x0 - box.x0 - base.x,
                             sheet_box_.x1 - box.x1 - base.x, f.dir.x},
                            std::tuple<double, double, double>{sheet_box_.y0 - box.y0 - base.y,
                                sheet_box_.y1 - box.y1 - base.y, f.dir.y}})
                        if (std::fabs(d) > 0.1) {
                            spots.push_back(base + f.dir * (lo / d));
                            spots.push_back(base + f.dir * (hi / d));
                        }

                for (size_t n = 0; n < spots.size(); n++) {
                    Vec at = spots[n];
                    extra += TRY_WORK;

                    if (!tried.insert(name(group, angle, at)).second)
                        continue;

                    bool ok = free(*m, at);

                    if (!ok && (bent || part.bent))
                        for (double k : {0.25,
                                 0.5,
                                 1.0,
                                 2.0}) {
                            at = spots[n] + Vec{-f.dir.y, f.dir.x} * (k * 5e-4 * size_);

                            if ((ok = free(*m, at)))
                                break;
                        }

                    if (!ok)
                        continue;

                    const double touch = contact(
                                             *m,
                                             at,
                                             sheet_edges_, {}
                                         ) +
                                         (by ? contact(
                                                   *m,
                                                   at,
                                                   by->part->guide,
                                                   by->at
                                               )
                                             : 0.0);
                    made->push_back(
                        {{m,
                             at,
                             touch,
                             name(group, angle, at)},
                            f.dir, n < aligned && !curves}
                    );
                }
            }
        }

        held_ += 8 * made->size() + 8;

        return known = made;
    }

    /// Adds what is free of all other parts, and where it runs into them when it slides along the
    /// edge.
    void lean(State& state, const Pose* by) {
        const bool half = state.placed.empty() && rect_;
        std::uint64_t own;

        if (by)
            own = by->name;
        else
            own = 0;

        for (size_t g = 0; g < parts_.size() && !out(); g++) {
            if (state.left[g] <= 0 || parts_[g].area > sheet_area_ - state.area + eps_ * size_)
                continue;

            const std::shared_ptr<const std::vector<Place>> list =
                places(by, static_cast<int>(g), half);
            work += static_cast<double>(list->size());
            extra += FOUND_WORK;

            for (const Place& l : *list) {
                Pose p = l.pose;
                bool ok = true;

                for (const Pose& o : state.placed)
                    if (o.name != own && overlap(*p.part, p.at, o)) {
                        ok = false;
                        break;
                    }

                if (!ok)
                    continue;

                for (const Pose& o : state.placed)
                    if (o.name != own && close(*p.part, p.at, o))
                        p.contact += contact(
                            *p.part,
                            p.at,
                            o.part->guide,
                            o.at
                        );

                state.open.push_back(p);

                if (l.aligned && !state.placed.empty())
                    for (double way : {1.0, -1.0}) {
                        const double t = slide(
                            *p.part,
                            p.at,
                            l.dir * way,
                            state
                        );
                        const Vec at = p.at + l.dir * (way * t);

                        if (t > 1e-4 * size_ && t < 4 * size_ &&
                            free_at(
                                *p.part,
                                at,
                                state
                            ))
                            offer(state, p.part, at);
                    }
            }
        }
    }

    /// The places in which a long part begins a sheet that it leans on with corners only.
    void begin_with(State& state, int group) {
        for (double angle : parts_[group].angles) {
            if (rect_ && parts_[group].rotations % 2 == 0 &&
                (std::remainder(angle, 2 * kPi) <= -1e-9 ||
                    std::remainder(angle, 2 * kPi) > kPi - 1e-9))
                continue;

            const std::shared_ptr<const Turned> m = turned(group, angle);

            for (double u : {0.0, 0.5, 1.0})
                for (double v : {0.0, 0.5, 1.0}) {
                    const Vec at{sheet_box_.x0 - m->box.x0 +
                                     u * (sheet_box_.x1 - sheet_box_.x0 - m->box.x1 + m->box.x0),
                        sheet_box_.y0 - m->box.y0 +
                            v * (sheet_box_.y1 - sheet_box_.y0 - m->box.y1 + m->box.y0)};

                    if (on_sheet(*m, at))
                        offer(state, m, at);
                }
        }
    }

    /// The edges of a placed part.
    std::vector<Edge> beside(const Pose& p) const {
        std::vector<Edge> edges = p.part->guide;

        for (Edge& f : edges) {
            f.a = f.a + p.at;
            f.b = f.b + p.at;
            f.first = f.first + p.at;
            f.last = f.last + p.at;
        }

        return edges;
    }

    void add(State& state, const Pose& p) const {
        const Part& part = parts_[p.part->group];
        state.placed.push_back(p);
        state.area += part.area;
        state.cost += part.perimeter * cost_[p.part->group];
        state.contact += p.contact;
        state.key += mix(p.name);
    }

    /// The layout with one more part: the open places it leaves free, and new ones beside it.
    State with(const State& state, const Pose& pose) {
        State next;
        next.placed = state.placed;
        next.left = state.left;
        next.left[pose.part->group]--;
        next.area = state.area;
        next.cost = state.cost;
        next.contact = state.contact;
        next.key = state.key;
        add(next, pose);
        const std::vector<Edge> edges = beside(pose);
        const double room = sheet_area_ - next.area + eps_ * size_;

        if (state.placed.empty())
            lean(next, nullptr); // the first list had half the angles
        else
            for (const Pose& o : state.open) {
                if (next.left[o.part->group] <= 0 || parts_[o.part->group].area > room ||
                    overlap(*o.part, o.at, pose))
                    continue;

                next.open.push_back(o);

                if (close(*o.part, o.at, pose))
                    next.open.back().contact += contact(
                        *o.part,
                        o.at,
                        edges, {}
                    );
            }

        lean(next, &pose);

        return next;
    }

    double value(const State& state, const Pose& p) const {
        return state.contact + p.contact - state.cost -
               parts_[p.part->group].perimeter * cost_[p.part->group];
    }

    static std::uint64_t mix(std::uint64_t x) {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;

        return x ^ (x >> 31);
    }

    std::uint64_t grid(double v) const {
        return static_cast<std::uint64_t>(std::llround(v / (1e-5 * size_)));
    }

    GroupSearchSettings settings_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    std::vector<double> cost_;
    double share_ = 1;
    size_t held_ = 0; // points in the two below, about
    std::unordered_map<std::uint64_t, std::shared_ptr<const std::vector<Place>>> places_;
    std::vector<std::pair<Vec, Vec>> near_a_;
    std::vector<std::pair<Vec, Vec>> near_b_;
    std::vector<std::vector<Vec>> sheet_;
    std::vector<Edge> sheet_edges_;
    std::vector<Vec> inner_corners_; // of the sheet, where a part can touch it with an edge
    Box sheet_box_;
    bool rect_ = false;
    double size_ = 1;
    double eps_ = 0;
    double near_ = 0;
    double sheet_area_ = 0;
    std::vector<Part> parts_;
    std::unordered_map<std::uint64_t, std::shared_ptr<const Turned>> turned_;
};

/// The division of the parts into sheets.
class GroupSearch {
public:
    GroupSearch(Filler& filler, int seed, const SheetFill& other)
        : filler_(filler),
          other_(other),
          random_(static_cast<std::uint64_t>(seed) * 0x9e3779b97f4a7c15ULL + 1) {
    }

    struct Sheet {
        std::vector<Pose> placed;
        double area = 0;
    };

    struct Layout {
        std::vector<Sheet> sheets;
        std::vector<int> pool;
    }; // pool: copies that wait

    Sheet sheet(std::vector<Pose> placed) const {
        Sheet s;
        s.placed = std::move(placed);

        for (const Pose& p : s.placed)
            s.area += filler_.parts()[p.part->group].area;

        return s;
    }

    /// A layout with fewer copies left out than `best` or, when it has none, on fewer sheets; or
    /// `best` itself.
    Layout run(Layout best, int least, int& rounds) {
        least_ = least;

        if (last(best) && no_rest(best))
            return best;

        Tries t;
        t.best = best;
        t.now = std::move(best);

        if (t.now.pool.empty())
            drop(t.now);

        // on many different parts filling in turn takes long, on few it goes on with more care
        if (last(t.best))
            filler_.share_more(REST_SEARCH / 3);
        else
            filler_.share(0.27);

        t.now = filled_in_turn(std::move(t.now));

        if (last(t.best))
            filler_.share_more(2 * REST_SEARCH / 3);
        else
            filler_.share(0.9); // the end is for the last sheet

        keep_top(t);
        const double copies = static_cast<double>(all_copies(t.now).size());

        for (;; rounds++) {
            if (t.now.pool.empty() && !with_fewer_sheets(t))
                return t.best;

            if (filler_.out() || filler_.all_work() - t.found >
                                     IDLE_WORK * std::min(filler_.most_work(), GROUP_WORK))
                break;

            rounds_ = rounds + 1;
            filler_.extra += ROUND_WORK * (static_cast<double>(t.now.sheets.size()) + copies);
            Layout next = change(t.now);

            if (filler_.out())
                break;

            go_on_with(std::move(next), t);
        }

        no_empty_sheet(t.top);

        if (t.top.pool.size() < t.best.pool.size())
            return t.top;

        if (t.best.pool.empty())
            nearly = std::move(t.top);

        return t.best;
    }

    Layout nearly; // one sheet fewer than the result, with little left waiting
    int asked = 0;
    int taken = 0;

    void mean(double part) {
        mean_ = part;
    }

private:
    /// Drops the empty sheets.
    static void no_empty_sheet(Layout& l) {
        l.sheets.erase(
            std::remove_if(
                l.sheets.begin(), l.sheets.end(),
                [](const Sheet& s) {
                    return s.placed.empty();
                }
            ),
            l.sheets.end()
        );
    }

    double chance() {
        return static_cast<double>(random_() >> 11) * 0x1p-53;
    }

    size_t below(size_t n) {
        return std::min(n - 1, static_cast<size_t>(chance() * static_cast<double>(n)));
    }

    double waiting(const Layout& l) const {
        double a = 0;

        for (int g : l.pool)
            a += filler_.parts()[g].area;

        return a;
    }

    /// The emptiest sheet goes, its parts wait.
    void drop(Layout& l) {
        const auto worst =
            std::min_element(l.sheets.begin(), l.sheets.end(), [](const Sheet& a, const Sheet& b) {
                return a.area < b.area;
            });

        for (const Pose& p : worst->placed)
            l.pool.push_back(p.part->group);

        l.sheets.erase(worst);
    }

    Filler::Rule plain(int beam) const {
        return {beam, -1, filler_.even_cost()};
    }

    /// Fills a sheet from the pool and takes the placed parts out of it.
    Sheet refill(const std::vector<Pose>& kept, std::vector<int>& pool, const Filler::Rule& rule) {
        const double before = filler_.work;
        State made = filler_.fill(kept, pool, rule);
        own_work_ += filler_.work - before;
        own_count_++;

        if (!filler_.sound(made.placed)) {
            made = {};
            made.placed = kept;
        }

        if (other_ && rounds_ > 0 && kept.empty() && made.placed.size() < pool.size() &&
            !filler_.out() && worth_asking()) {
            Sheet second = ask_other(pool);

            if (second.area > made.area + 1e-9 && filler_.exact(second.placed)) {
                made.placed = std::move(second.placed);
                taken++;
            }
        }

        for (size_t k = kept.size(); k < made.placed.size(); k++)
            pool.erase(std::find(pool.begin(), pool.end(), made.placed[k].part->group));

        return sheet(made.placed);
    }

    /// The other filler takes longer: it is asked the less, the less often it was the better one
    /// and the more work it was.
    bool worth_asking() {
        const double hope = (taken + 1.0) / (asked + 2.0);
        double cheap = 1;

        if (asked > 0)
            cheap = std::min(1.0, 8 * own_work_ / own_count_ / std::max(1.0, other_work_ / asked));

        return chance() < hope * hope * cheap;
    }

    /// One sheet by the other filler, from a few parts of the pool.
    Sheet ask_other(const std::vector<int>& pool) {
        std::vector<int> some = pool;

        for (size_t k = some.size(); k > 1; k--)
            std::swap(some[k - 1], some[below(k)]);

        size_t n = 0;

        for (double a = 0; n < some.size() && a < 1.5 * filler_.sheet_area(); n++)
            a += filler_.parts()[some[n]].area;

        some.resize(n);
        const double work = other_work_of(some);
        const double start = filler_.work;
        std::vector<Pose> placed;

        if (work <= filler_.most_for_one())
            for (const TidyCopy& c : other_(
                     some,
                     static_cast<int>(random_() >> 34),
                     filler_.seconds_left(),
                     filler_.work
                 ))
                placed.push_back(filler_.pose_of(c));

        other_work_ += std::max(work, filler_.work - start);
        asked++;

        return sheet(std::move(placed));
    }

    /// Work the other filler is expected to need: about 5 no-fit polygons for every pair of kinds.
    double other_work_of(const std::vector<int>& parts) const {
        const std::unordered_set<int> kinds(parts.begin(), parts.end());
        double points = 0;

        for (int g : kinds)
            points += filler_.parts()[g].points;

        const double k = static_cast<double>(kinds.size());

        return 5 * k * k * (3e4 + 8e3 * points / k);
    }

    /// The layouts of the search.
    struct Tries {
        Layout best; // of all, with the fewest sheets
        Layout now;
        Layout top;       // the best with this number of sheets
        int idle = 0;     // rounds since then
        double found = 0; // the work done at that time
    };

    void keep_top(Tries& t) const {
        t.top = t.now;
        t.idle = 0;
        t.found = filler_.all_work();
    }

    bool last(const Layout& l) const {
        return l.pool.empty() && static_cast<int>(l.sheets.size()) <= least_;
    }

    bool no_rest(const Layout& l) const {
        return l.sheets.size() < 2 || !filler_.rectangle();
    }

    /// The copies on all sheets and the waiting ones.
    static std::vector<int> all_copies(const Layout& l) {
        std::vector<int> all;

        for (const Sheet& s : l.sheets)
            for (const Pose& p : s.placed)
                all.push_back(p.part->group);

        all.insert(all.end(), l.pool.begin(), l.pool.end());

        return all;
    }

    /// The same number of sheets filled one after the other, when that leaves less waiting.
    Layout filled_in_turn(Layout now) {
        const std::vector<int> all = all_copies(now);

        for (int beam = 12; beam <= 96 && !now.pool.empty() && !filler_.out(); beam *= 2) {
            Layout own;
            own.pool = all;

            for (size_t k = 0; k < now.sheets.size() && !own.pool.empty() && !filler_.out(); k++)
                own.sheets.push_back(refill({}, own.pool, plain(beam)));

            own.sheets.resize(now.sheets.size());

            if (waiting(own) < waiting(now))
                now = std::move(own);
        }

        return now;
    }

    /// Every copy has a place: that is the best so far. Goes on with a sheet fewer; false when
    /// there is nothing more to gain.
    bool with_fewer_sheets(Tries& t) {
        while (t.now.pool.empty()) {
            no_empty_sheet(t.now);
            t.best = t.now;

            if (last(t.best)) {
                if (no_rest(t.best))
                    return false;

                filler_.share_more(REST_SEARCH);
            }

            drop(t.now);
            keep_top(t);
        }

        return true;
    }

    /// Takes the next layout when it is better, now and then also a worse one.
    void go_on_with(Layout next, Tries& t) {
        const double gain = waiting(t.now) - waiting(next);

        if (gain >= 0 || chance() < std::exp(gain / (0.3 * mean_)))
            t.now = std::move(next);

        if (waiting(t.now) < waiting(t.top) - 1e-9) {
            keep_top(t);
        } else if (++t.idle >= 40) {
            t.now = t.top;
            t.idle = 0;
        }
    }

    /// One to three sheets are filled again.
    Layout change(const Layout& from) {
        Layout l = from;
        Filler::Rule rule = plain(below(4) == 0 ? 32 : 10);
        double large = 0; // large parts first, to a changing degree

        if (chance() < 0.5)
            large = 0.25 * chance();

        double longest = 0;

        for (const Part& p : filler_.parts())
            longest = std::max(longest, p.reach);

        for (size_t g = 0; g < rule.cost.size(); g++)
            rule.cost[g] = 0.1 + 0.2 * chance() - large * filler_.parts()[g].reach / longest;

        const std::vector<size_t> chosen = some_sheets(l);

        for (size_t s : chosen)
            take_off(l, s, chosen.size() == 1);

        for (size_t s : chosen) {
            if (l.pool.empty() || filler_.out())
                break;

            rule.first = -1;

            if (l.sheets[s].placed.empty()) {
                const int longest_part = longest_of(l.pool);

                if (!filler_.parts()[longest_part].angles.empty() && !(chance() < 0.4))
                    rule.first = longest_part;
            }

            l.sheets[s] = refill(l.sheets[s].placed, l.pool, rule);
        }

        return l;
    }

    /// The sheets that are emptied and filled again.
    std::vector<size_t> some_sheets(const Layout& l) {
        const size_t n = l.sheets.size();
        const double kind = chance();
        size_t count = 3;

        if (kind < 0.25)
            count = 1;
        else if (kind < 0.75)
            count = 2;

        count = std::min(count, n);
        std::vector<size_t> chosen;

        while (chosen.size() < count) { // of two sheets drawn the emptier one, mostly
            size_t a = below(n);
            const size_t b = below(n);

            if (l.sheets[b].area < l.sheets[a].area && chance() < 0.7)
                a = b;

            if (std::find(chosen.begin(), chosen.end(), a) == chosen.end())
                chosen.push_back(a);
        }

        return chosen;
    }

    /// Puts the parts of a sheet into the pool. some: a few of them stay.
    void take_off(Layout& l, size_t s, bool some) {
        const std::vector<Pose> placed = std::move(l.sheets[s].placed);
        std::vector<Pose> kept;
        double stay = 0;
        some = some && placed.size() > 1;

        if (some)
            stay = chance();

        for (const Pose& p : placed)
            if (some && chance() < stay)
                kept.push_back(p);
            else
                l.pool.push_back(p.part->group);

        l.sheets[s] = sheet(std::move(kept));
    }

    int longest_of(const std::vector<int>& pool) const {
        int first = -1;

        for (int g : pool)
            if (first < 0 || filler_.parts()[g].reach > filler_.parts()[first].reach)
                first = g;

        return first;
    }

    Filler& filler_;
    const SheetFill& other_;
    std::mt19937_64 random_;
    double mean_ = 1;
    int least_ = 0; // no layout needs fewer sheets
    double own_work_ = 0;
    double other_work_ = 0;
    int rounds_ = 0;
    int own_count_ = 0;
};

} // namespace

namespace {

/// The share of the sheet that a full cut from side to side has to take off for these parts, the
/// rest stays whole.
double used_share(const std::vector<Pose>& placed, const Box& sheet) {
    Box b;

    for (const Pose& p : placed) {
        b.add(Vec{p.part->box.x0, p.part->box.y0} + p.at);
        b.add(Vec{p.part->box.x1, p.part->box.y1} + p.at);
    }

    return std::min(
        std::min(b.x1 - sheet.x0, sheet.x1 - b.x0) / (sheet.x1 - sheet.x0),
        std::min(b.y1 - sheet.y0, sheet.y1 - b.y0) / (sheet.y1 - sheet.y0)
    );
}

/// The parts that wait on as narrow a strip of one sheet as this finds, narrower than `most`; empty
/// when there is none. It uses what `whole` has left of its work and time.
std::vector<Pose> narrow_strip(
    const std::vector<TidyGroup>& groups,
    const std::vector<int>& pool,
    double area,
    double most,
    const Filler& whole,
    const GroupSearchSettings& settings,
    double& work
) {
    std::vector<Pose> best;
    const Box& b = whole.sheet_box();
    double left = whole.work_left();

    for (bool along_x : {true, false}) {
        double low = area / whole.sheet_area();

        for (int k = 0; k < 7 && most - low > 0.005 && left > 0; k++) {
            double t;

            if (k == 0 && best.empty())
                t = most - 0.005;
            else
                t = 0.5 * (low + most);

            double x1;

            if (along_x)
                x1 = b.x0 + t * (b.x1 - b.x0);
            else
                x1 = b.x1;

            double y1;

            if (along_x)
                y1 = b.y1;
            else
                y1 = b.y0 + t * (b.y1 - b.y0);

            GroupSearchSettings own = settings;
            own.work = std::min(left, 0.15 * whole.most_work());

            if (settings.seconds > 0 &&
                (own.seconds = std::min(whole.seconds_left(), 0.03 * settings.seconds)) <= 0.05)
                return best;

            Filler strip(
                groups,
                TidySheet{{{b.x0,
                    b.y0,
                    x1,
                    b.y0,
                    x1,
                    y1,
                    b.x0,
                    y1}}},
                own
            );
            State made = strip.fill(pool, 24);
            work += strip.all_work();
            left -= strip.all_work();

            if (made.placed.size() == pool.size()) {
                best = std::move(made.placed);
                most = t;
            } else if (k == 0)
                break;
            else
                low = t;
        }
    }

    return best;
}

} // namespace

namespace {

/// All copies on `sheets` sheets without a gap, or nothing.
GroupSearch::Layout without_gap(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    int sheets,
    std::vector<TidyCopy> copies,
    Filler& filler,
    const GroupSearch& search,
    const GroupSearchSettings& settings,
    double& work
) {
    FullSheetsSettings own;
    own.seed = settings.seed;
    own.seconds = 0.5 * settings.seconds;
    own.stopped = settings.stopped;

    if (!full_sheets(
            groups,
            sheet,
            sheets,
            copies,
            own,
            work
        ))
        return {};

    std::vector<std::vector<Pose>> on(sheets);

    for (const TidyCopy& c : copies)
        on[c.sheet].push_back(filler.pose_of(c));

    GroupSearch::Layout made;

    for (std::vector<Pose>& s : on) {
        if (!filler.exact(s))
            return {};

        made.sheets.push_back(search.sheet(std::move(s)));
    }

    return made;
}

/// One call of sheet_groups.
class GroupedCopies {
    const std::vector<TidyGroup>& groups;
    const TidySheet& sheet;
    std::vector<TidyCopy>& copies;
    const GroupSearchSettings settings;
    Filler filler;
    GroupSearch search;
    GroupSearchReport report;

    /// Per group, on an empty sheet; -1 = not asked. What does not fit is no part of the search.
    std::vector<int> fits;
    int count = 0;
    double area = 0;

public:
    GroupedCopies(
        const std::vector<TidyGroup>& shapes,
        const TidySheet& one_sheet,
        std::vector<TidyCopy>& parts,
        const GroupSearchSettings& given_settings
    )
        : groups(shapes),
          sheet(one_sheet),
          copies(parts),
          settings(with_work(given_settings, parts.size())),
          filler(groups, sheet, settings),
          search(filler, settings.seed, settings.other),
          fits(groups.size(), -1) {
    }

    /// Searches for fewer sheets and writes the better layout.
    GroupSearchReport run() {
        GroupSearch::Layout given = given_layout();
        report.before = report.after = static_cast<int>(given.sheets.size());
        report.left_before = report.left_after = static_cast<int>(given.pool.size());
        const int least = fewest_by_area();
        add_empty_sheets(given);

        if (given.sheets.empty())
            return report;

        if (settings.only_fewer && given.pool.empty() &&
            static_cast<int>(given.sheets.size()) <= least)
            return report;

        GroupSearch::Layout made = search_from(std::move(given), least);

        if (made.pool.empty() && !search.nearly.pool.empty() && filler.rectangle() && !stopped())
            enlarge_rest(made);

        if (!report.larger_rest && static_cast<int>(made.pool.size()) == report.left_before &&
            static_cast<int>(made.sheets.size()) >= report.before)
            return report;

        write(made);

        return report;
    }

private:
    static GroupSearchSettings with_work(GroupSearchSettings s, size_t parts) {
        if (s.work <= 0)
            s.work = GROUP_WORK * std::clamp(static_cast<double>(parts) / WORK_PARTS, 1.0, 2.0);

        return s;
    }

    bool stopped() const {
        return settings.stopped && settings.stopped();
    }

    bool takes_part(const TidyCopy& c) const {
        return c.sheet >= 0 || fits[c.group];
    }

    /// The layout as given.
    GroupSearch::Layout given_layout() {
        std::map<int, std::vector<Pose>> on;
        GroupSearch::Layout given;

        for (const TidyCopy& c : copies) {
            if (c.sheet >= 0)
                on[c.sheet].push_back(filler.pose_of(c));
            else {
                if (fits[c.group] < 0)
                    fits[c.group] = !filler.fill({c.group}, 4).placed.empty();

                if (!fits[c.group])
                    continue;

                given.pool.push_back(c.group);
            }

            area += filler.parts()[c.group].area;
            count++;
        }

        for (auto& [number, placed] : on)
            given.sheets.push_back(search.sheet(std::move(placed)));

        return given;
    }

    /// The fewest sheets by area: all parts together, those larger than half a sheet, and as many
    /// as fit when they are the smallest ones.
    int fewest_by_area() const {
        std::vector<double> areas;

        for (const TidyCopy& c : copies)
            if (takes_part(c))
                areas.push_back(filler.parts()[c.group].area);

        std::sort(areas.begin(), areas.end());
        const double full = filler.sheet_area() * (1 + 1e-6);
        const auto large = std::count_if(areas.begin(), areas.end(), [&](double a) {
            return 2 * a > full;
        });
        int least = std::max(1, static_cast<int>(std::ceil(area / filler.sheet_area() - 1e-6)));
        least = std::max(least, static_cast<int>(large));
        int together = 0;

        for (double sum = 0; together < count && (sum += areas[together]) <= full; together++) {
        }

        if (together > 0)
            least = std::max(least, (count + together - 1) / together);

        return least;
    }

    /// An engine can leave a part out although sheets are empty: one that fits at a single angle,
    /// for example.
    void add_empty_sheets(GroupSearch::Layout& given) const {
        double waiting = 0;

        for (int g : given.pool)
            waiting += filler.parts()[g].area;

        while (waiting > 0 && static_cast<int>(given.sheets.size()) < settings.sheets) {
            given.sheets.emplace_back();
            waiting -= filler.sheet_area();
        }
    }

    /// The search from the given layout, down to the least number of sheets.
    GroupSearch::Layout search_from(GroupSearch::Layout given, int least) {
        search.mean(area / count);
        const int sheets = static_cast<int>(given.sheets.size());
        GroupSearch::Layout made;

        if (count == static_cast<int>(copies.size()) && sheets >= least &&
            (!given.pool.empty() || sheets > least))
            made = without_gap(
                groups,
                sheet,
                least,
                copies,
                filler,
                search,
                settings,
                report.work
            );

        if (made.sheets.empty())
            made = search.run(std::move(given), least, report.rounds);

        report.work += filler.all_work();
        const bool fewest = made.pool.empty() && static_cast<int>(made.sheets.size()) <= least;
        report.clock_ended = !fewest && filler.clock_out() && filler.work_left() > 0 && !stopped();

        if (fewest)
            filler.share_more(REST_STRIP);
        else
            filler.share(1);

        return made;
    }

    /// No further sheet can be saved: the last one may still give a larger rest.
    void enlarge_rest(GroupSearch::Layout& made) {
        double now = 1;
        double waits = 0;

        for (const GroupSearch::Sheet& s : made.sheets)
            now = std::min(now, used_share(s.placed, filler.sheet_box()));

        for (int g : search.nearly.pool)
            waits += filler.parts()[g].area;

        std::vector<Pose> strip = narrow_strip(
            groups,
            search.nearly.pool,
            waits,
            now,
            filler,
            settings,
            report.work
        );

        if (strip.empty() || !filler.exact(strip))
            return;

        made = search.nearly;
        made.pool.clear();
        made.sheets.push_back(search.sheet(std::move(strip)));
        report.larger_rest = true;
    }

    /// Per group; the placed copies last.
    std::vector<std::vector<TidyCopy>> copies_of(const GroupSearch::Layout& made) const {
        std::vector<std::vector<TidyCopy>> by_group(groups.size());

        for (int g : made.pool)
            by_group[g].push_back(
                {g,
                    -1,
                    false,
                    0,
                    0,
                    0}
            );

        for (size_t s = made.sheets.size(); s-- > 0;)
            for (const Pose& p : made.sheets[s].placed)
                by_group[p.part->group].push_back(
                    {p.part->group,
                        static_cast<int>(s),
                        false,
                        p.part->angle,
                        p.at.x,
                        p.at.y}
                );

        return by_group;
    }

    /// Nothing changes unless every copy is there, once.
    void write(const GroupSearch::Layout& made) {
        std::vector<std::vector<TidyCopy>> by_group = copies_of(made);
        std::vector<size_t> wanted(groups.size(), 0);

        for (const TidyCopy& c : copies)
            if (takes_part(c))
                wanted[c.group]++;

        for (size_t g = 0; g < groups.size(); g++)
            if (wanted[g] != by_group[g].size())
                return;

        report.after = static_cast<int>(made.sheets.size());
        report.left_after = static_cast<int>(made.pool.size());

        // the placed copies first, so that a copy without a place is the last of its group
        for (TidyCopy& c : copies)
            if (takes_part(c)) {
                const int g = c.group;
                c = by_group[g].back();
                by_group[g].pop_back();
            }
    }
};

} // namespace

GroupSearchReport sheet_groups(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const GroupSearchSettings& given_settings
) {
    for (const TidyCopy& c : copies)
        if (c.sheet >= 0 && c.mirrored)
            return {};

    return GroupedCopies(
        groups,
        sheet,
        copies,
        given_settings
    )
        .run();
}

} // namespace on_core
