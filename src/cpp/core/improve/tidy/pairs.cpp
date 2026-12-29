// Two equal parts moved as one block.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// The second part at angle + turn, put against the first one where the two share most.
PairShape Tidy::pair_at(
    int group,
    bool mirrored,
    double angle,
    double turn
) {
    const int a = shape_of(group, mirrored, angle);
    const int b = shape_of(group, mirrored, angle + turn);
    PairShape out;

    if (shapes_[a].rings.empty() || shapes_[b].rings.empty() || !best_touch(a, b, out) ||
        out.mutual < 0.15 * shapes_[a].perimeter)
        return out;

    seat_on_part(
        shapes_[b],
        out.dx,
        out.dy,
        shapes_[a]
    );
    const Point64 at(std::llround(out.dx), std::llround(out.dy));
    Paths64 outer = pair_outline(shapes_[a], shapes_[b], at);

    if (outer.size() != 1)
        return out;

    Shape pair = make_shape(oriented(std::move(outer)), tol_);
    const Shape& A = shapes_[a];
    const Shape& B = shapes_[b];
    pair.keep = around(
        A.keep,
        B.keep,
        at.x,
        at.y
    );

    if (!A.edge.empty() && !B.edge.empty()) {
        Paths64 edge = A.edge;

        for (const Path64& r : B.edge)
            edge.push_back(TranslatePath(r, at.x, at.y));

        pair.edge = Union(edge, FillRule::NonZero);
    }

    shapes_.push_back(std::move(pair));
    out.shape = int(shapes_.size()) - 1;
    out.ok = true;

    return out;
}

/// The touching position in which shape b shares most with a; false when the work is used up.
bool Tidy::best_touch(int a, int b, PairShape& out) {
    for (const Path64& path : nfp(a, b))
        for (const Point64& p : path) {
            if (over())
                return false;

            const double m = mutual_contact(shapes_[a], shapes_[b], p);

            if (m > out.mutual + 2 * tol_) {
                out.mutual = m;
                out.dx = double(p.x);
                out.dy = double(p.y);
            }
        }

    return true;
}

/// Length that B, moved by p, shares with A.
double Tidy::mutual_contact(const Shape& A, const Shape& B, const Point64& p) {
    double m = 0;

    for (const Edge& e : B.edges)
        for (const Edge& q : A.edges)
            m += seg_contact(
                e.x0 + p.x,
                e.y0 + p.y,
                e.x1 + p.x,
                e.y1 + p.y,
                q,
                tol_
            );

    work_ += double(A.edges.size()) * double(B.edges.size());

    return m;
}

/// Moves B exactly onto the edges of A.
void Tidy::seat_on_part(
    const Shape& B,
    double& x,
    double& y,
    const Shape& A
) {
    seat_on(
        B,
        x,
        y,
        [&](double,
            double,
            double,
            double,
            auto&& found) {
            for (const Edge& q : A.edges)
                found(q);
        }
    );
}

/// Closed over the few units left between the two, then one outline.
Paths64 Tidy::pair_outline(const Shape& A, const Shape& B, const Point64& at) {
    Paths64 both = A.rings;

    for (const Path64& r : B.rings)
        both.push_back(TranslatePath(r, at.x, at.y));

    Paths64 joined = InflatePaths(
        InflatePaths(
            Union(both, FillRule::NonZero),
            4.0,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        ),
        -4.0,
        JoinType::Miter,
        EndType::Polygon,
        4.0
    );
    Paths64 outer;

    for (Path64& p : joined)
        if (Area(p) > 0)
            outer.push_back(std::move(p));

    return outer;
}

/// The best way to lay a part and its turned copy together, computed once.
const PairShape& Tidy::pair_shape(
    int group,
    bool mirrored,
    double angle,
    double turn
) {
    const auto key = std::make_tuple(
        group,
        mirrored ? 1 : 0,
        angle_key(angle),
        angle_key(turn)
    );
    auto it = pair_shapes_.find(key);

    if (it == pair_shapes_.end())
        it = pair_shapes_
                 .emplace(
                     key, pair_at(
                              group,
                              mirrored,
                              angle,
                              turn
                          )
                 )
                 .first;

    return it->second;
}

/// The turn between two copies of a group that lets them share most; < 0 when they do not form
/// a block.
double Tidy::pair_turn(int group, bool mirrored, double& mutual) {
    const auto key = std::make_pair(group, mirrored ? 1 : 0);
    auto it = pair_turns_.find(key);

    if (it == pair_turns_.end()) {
        std::pair<double, double> best{-1.0, 0.0};
        double area = 0;

        for (double turn : turns(group)) {
            const PairShape& p = pair_shape(
                group,
                mirrored,
                0.0,
                turn
            );

            if (!p.ok)
                continue;

            const Rect64& b = shapes_[p.shape].box;
            const double box = double(b.Width()) * double(b.Height());

            if (best.first < 0 || p.mutual > best.second + 2 * tol_ ||
                (p.mutual > best.second - 2 * tol_ && box < area)) {
                best = {turn, p.mutual};
                area = box;
            }
        }

        it = pair_turns_.emplace(key, best).first;
    }

    mutual = it->second.second;

    return it->second.first;
}

double Tidy::with_item(const Item& it, int other) {
    for (const std::pair<int, double>& w : it.with)
        if (w.first == other)
            return w.second;

    return 0;
}

/// Tries to lay two parts together as a block.
bool Tidy::try_pair(
    int ia,
    int ib,
    double turn,
    bool fresh,
    TidyReport& report
) {
    const Item was_a = items_[ia];
    const Item was_b = items_[ib];
    PairPlace best = best_pair_place(ia, ib, turn);

    if (!best.spot.ok)
        return false;

    double least = was_a.contact + was_b.contact - with_item(was_a, ib) + 2 * tol_;

    if (fresh) // a new block may cost half of what the two share: equal parts belong together
        least -= 0.5 * best.pair->mutual;

    if (best.spot.contact <= least)
        return false;

    const Shape& shape = shapes_[best.pair->shape];
    seat(
        shape,
        best.spot.px,
        best.spot.py,
        ia,
        ib
    );

    if (!clear(
            shape,
            best.spot.px,
            best.spot.py,
            ia,
            ib
        ))
        return false;

    lay_pair(
        ia,
        ib,
        best,
        turn
    );

    for (int k : {ia, ib}) { // each of the two exactly onto its neighbours
        rebuild();
        seat(
            shapes_[items_[k].shape],
            items_[k].px,
            items_[k].py,
            k,
            k
        );
    }

    rebuild();

    if (!holes_kept() || !rest_kept()) {
        items_[ia] = was_a;
        put_back(ib, was_b);
        return false;
    }

    report.paired += 2;

    return true;
}

/// Lays items ia and ib as a block at its place.
void Tidy::lay_pair(
    int ia,
    int ib,
    const PairPlace& at,
    double turn
) {
    const TidyCopy& c = copies_[items_[ia].copy];
    Item& a = items_[ia];
    Item& b = items_[ib];
    a.shape = shape_of(c.group, c.mirrored, at.angle);
    a.angle = at.angle;
    a.px = at.spot.px;
    a.py = at.spot.py;
    b.shape = shape_of(c.group, c.mirrored, at.angle + turn);
    b.angle = at.angle + turn;
    b.px = at.spot.px + at.pair->dx;
    b.py = at.spot.py + at.pair->dy;
}

/// Where the block of items ia and ib shares most, the length between the two included.
Tidy::PairPlace Tidy::best_pair_place(int ia, int ib, double turn) {
    const TidyCopy& c = copies_[items_[ia].copy];
    const int n = groups_[c.group].rotations;
    PairPlace best;
    std::vector<int> seen;

    for (double angle : angles(items_[ia])) {
        if (over())
            break;

        if (n > 0) { // the second part must stand on its own steps
            const double steps = (angle + turn - items_[ib].angle) / (2 * kPi / n);

            if (std::fabs(steps - std::round(steps)) > 1e-6)
                continue;
        }

        const PairShape& p = pair_shape(
            c.group,
            c.mirrored,
            angle,
            turn
        );

        if (!p.ok || seen_before(seen, p.shape))
            continue;

        Spot spot = best_spot(
            p.shape,
            ia,
            ib,
            held_[ia] || held_[ib]
        );

        if (!spot.ok)
            continue;

        spot.contact += p.mutual;

        if (!best.spot.ok || spot.contact > best.spot.contact + 2 * tol_)
            best = {spot, &p, angle};
    }

    return best;
}

/// The copy of the same part that k forms a block with, or -1.
int Tidy::partner(int k) {
    const TidyCopy& p = copies_[items_[k].copy];
    double mutual = 0;

    if (pair_turn(p.group, p.mirrored, mutual) < 0)
        return -1;

    int best = -1;
    double most = 0.9 * mutual;

    for (const std::pair<int, double>& w : items_[k].with) {
        if (w.first < 0 || w.second < most)
            continue;

        const TidyCopy& q = copies_[items_[w.first].copy];

        if (p.group == q.group && p.mirrored == q.mirrored) {
            best = w.first;
            most = w.second;
        }
    }

    return best;
}

/// Moves equal parts together in pairs.
bool Tidy::pairs(TidyReport& report) {
    bool any = false;
    std::map<std::pair<int, int>, std::vector<int>> classes;

    for (size_t k = 0; k < items_.size(); k++) {
        const TidyCopy& c = copies_[items_[k].copy];
        classes[{c.group, c.mirrored ? 1 : 0}].push_back(int(k));
    }

    for (const auto& [kind, equal] : classes) {
        if (equal.size() < 2 || over() || !shapes_[items_[equal[0]].shape].movable)
            continue;

        double mutual = 0;
        const double turn = pair_turn(kind.first, kind.second != 0, mutual);

        if (turn < 0)
            continue;

        if (new_pairs(equal, turn, report))
            any = true;

        // blocks that exist move as blocks
        for (int k : equal) {
            const int other = partner(k);

            if (other > k && partner(other) == k && !over() &&
                try_pair(
                    k,
                    other,
                    turn,
                    false,
                    report
                ))
                any = true;
        }
    }

    return any;
}

/// Blocks of parts that have no partner yet, those that share least first.
bool Tidy::new_pairs(const std::vector<int>& equal, double turn, TidyReport& report) {
    std::vector<int> open;

    for (int k : equal)
        if (partner(k) < 0)
            open.push_back(k);

    std::stable_sort(open.begin(), open.end(), [&](int x, int y) {
        return items_[x].contact < items_[y].contact;
    });
    std::vector<char> done(open.size(), 0);
    bool any = false;

    for (size_t i = 0; i < open.size(); i++) {
        int tries = 0;

        for (size_t j = i + 1; j < open.size() && !done[i] && tries < 3 && !over(); j++) {
            if (done[j])
                continue;

            tries++;

            if (try_pair(
                    open[i],
                    open[j],
                    turn,
                    true,
                    report
                )) {
                done[i] = done[j] = 1;
                any = true;
            }
        }
    }

    return any;
}

} // namespace on_core::tidying
