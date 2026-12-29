#include "sheet_layout.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "clipper2/clipper.h"
#include "../geometry/ring_math.h"

namespace on_core {

namespace {

struct P2 {
    double x;
    double y;
};

double dist(P2 a, P2 b) {
    const double dx = a.x - b.x;
    const double dy = a.y - b.y;

    return std::sqrt(dx * dx + dy * dy);
}

/// Area of a polygon, never negative.
double cross_sum(const std::vector<P2>& p) {
    double a = 0.0;

    for (size_t i = 0; i < p.size(); i++) {
        const P2 u = p[i];
        const P2 w = p[(i + 1) % p.size()];
        a += u.x * w.y - w.x * u.y;
    }

    return std::fabs(a) * 0.5;
}

/// One slab piece: left edge from (l0, y0) to (l1, y1), right edge from (r0, y0) to (r1, y1).
void add_trapezoid(
    std::vector<std::vector<double>>& out,
    double l0,
    double l1,
    double r0,
    double r1,
    double y0,
    double y1,
    double area_tol
) {
    std::vector<P2> p;

    for (const P2 q : {P2{l0, y0},
             P2{r0, y0},
             P2{r1, y1},
             P2{l1, y1}})
        if (p.empty() || dist(p.back(), q) > 1e-9)
            p.push_back(q);

    if (p.size() > 1 && dist(p[0], p.back()) < 1e-9)
        p.pop_back();

    if (p.size() < 3 || cross_sum(p) < area_tol)
        return;

    std::vector<double> xy;

    for (const P2 q : p) {
        xy.push_back(q.x);
        xy.push_back(q.y);
    }

    out.push_back(std::move(xy));
}

/// Where an edge crosses a slab.
struct Crossing {
    double mid;
    double low;
    double high;
};

/// What an outline leaves of its box, in horizontal slabs.
class FramePieces {
    std::vector<P2> v;
    double x0 = 0;
    double y0 = 0;
    double x1 = 0;
    double y1 = 0;
    double eps = 0;
    double area_tol = 0;
    std::vector<std::vector<double>> out;

public:
    FramePieces(int count, const double* xy) {
        for (int i = 0; i < count; i++) {
            const P2 p{xy[2 * i], xy[2 * i + 1]};

            if (v.empty() || !(dist(v.back(), p) < 1e-9))
                v.push_back(p);
        }

        if (v.size() > 1 && dist(v[0], v.back()) < 1e-9)
            v.pop_back();

        if (v.empty())
            return;

        x0 = x1 = v[0].x;
        y0 = y1 = v[0].y;

        for (const P2 p : v) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }

        eps = std::max(1e-7, (y1 - y0) * 1e-9);
        area_tol = std::max(1e-4, (x1 - x0) * (y1 - y0) * 1e-9);
    }

    bool empty() const {
        return v.size() < 3 || x1 - x0 <= 1e-9 || y1 - y0 <= 1e-9;
    }

    bool fills_box() const {
        return cross_sum(v) >= (x1 - x0) * (y1 - y0) * (1.0 - 1e-6);
    }

    double same_height() const {
        return std::max(x1 - x0, y1 - y0) * 1e-6;
    }

    /// Heights closer than a millionth of the box are one. A round outline that was offset is not
    /// quite the same left and right, and each difference would give a strip too thin for the
    /// solvers. The lowest and highest height stay. Returns whether a point moved.
    bool level_heights() {
        std::vector<P2*> by_height;

        for (P2& p : v)
            by_height.push_back(&p);

        std::sort(by_height.begin(), by_height.end(), [](const P2* a, const P2* b) {
            return a->y < b->y;
        });
        const size_t n = v.size();
        double moved = 0;

        for (size_t i = 0, j; i < n; i = j) {
            for (j = i + 1; j < n && by_height[j]->y - by_height[i]->y <= same_height(); j++) {
            }

            double level = by_height[i]->y;

            if (j == n)
                level = y1;

            for (size_t k = i; k < j; k++) {
                moved = std::max(moved, std::fabs(by_height[k]->y - level));
                by_height[k]->y = level;
            }
        }

        return moved > eps;
    }

    /// Cut at every vertex, so each edge crosses a slab as one straight piece.
    std::vector<std::vector<double>> cut() {
        std::set<double> levels;

        for (const P2 p : v)
            levels.insert(p.y);

        for (auto it = levels.begin(), next = std::next(it); next != levels.end(); it = next++)
            if (*next - *it > eps)
                cut_slab(*it, *next);

        return std::move(out);
    }

private:
    /// The edges that cross the slab lo..hi, from left to right.
    std::vector<Crossing> crossings(double lo, double hi) const {
        const double mid = 0.5 * (lo + hi);
        std::vector<Crossing> c;

        for (size_t i = 0; i < v.size(); i++) {
            const P2 a = v[i];
            const P2 b = v[(i + 1) % v.size()];
            const double low = std::min(a.y, b.y);
            const double high = std::max(a.y, b.y);

            if (mid < low || mid > high || high - low <= eps)
                continue;

            const auto x_at = [a, b](double y) {
                return a.x + (b.x - a.x) * ((y - a.y) / (b.y - a.y));
            };
            c.push_back({x_at(mid), x_at(lo), x_at(hi)});
        }

        std::stable_sort(c.begin(), c.end(), [](const Crossing& p, const Crossing& q) {
            return p.mid < q.mid;
        });

        return c;
    }

    /// Inside the outline between crossings 0-1, 2-3, ...; everything else belongs to the frame.
    void cut_slab(double lo, double hi) {
        const std::vector<Crossing> c = crossings(lo, hi);

        if (c.size() < 2)
            return;

        const Crossing left{x0, x0, x0};
        const Crossing right{x1, x1, x1};
        add_piece(
            left,
            c[0],
            lo,
            hi
        );

        for (size_t i = 1; i + 1 < c.size(); i += 2)
            add_piece(
                c[i],
                c[i + 1],
                lo,
                hi
            );

        add_piece(
            c.back(),
            right,
            lo,
            hi
        );
    }

    /// Adds the piece between two edges.
    void add_piece(
        const Crossing& from,
        const Crossing& to,
        double lo,
        double hi
    ) {
        add_trapezoid(
            out,
            from.low,
            from.high,
            to.low,
            to.high,
            lo,
            hi,
            area_tol
        );
    }
};

} // namespace

std::vector<std::vector<double>> frame_keepouts(int count, const double* xy) {
    FramePieces frame(count, xy);

    if (frame.empty())
        return {};

    const bool moved = frame.level_heights();

    if (frame.fills_box())
        return {};

    if (!moved)
        return frame.cut();

    // A point that moved may have moved outwards. Then the outline is first made smaller by as much
    // as a point can move, so that no part comes nearer to the outline as given than the pieces of
    // that outline would let it.
    const std::vector<double> inner = offset_ring(
        {count, xy},
        frame.same_height(),
        true,
        0.0
    );

    if (inner.size() < 6)
        return frame.cut();

    FramePieces smaller(static_cast<int>(inner.size() / 2), inner.data());

    if (smaller.empty())
        return {};

    smaller.level_heights();

    if (smaller.fills_box())
        return {};

    return smaller.cut();
}

void sheet_grid(
    const std::vector<double>& widths,
    const std::vector<double>& heights,
    double gap_x,
    const std::vector<int>& row_counts,
    int count,
    double* dx,
    double* dy,
    bool clear
) {
    std::vector<char> starts_row(count, 0);

    for (int i = 0, next = 0, row = 0; i < count; i++) {
        if (i != next)
            continue;

        starts_row[i] = 1;
        next += row_counts[row++ % row_counts.size()];
    }

    double x = 0;
    double y = 0;
    double tallest = 0;
    int row_begin = 0;

    for (int i = 0; i < count; i++) {
        if (starts_row[i])
            x = 0;

        x += widths[i % widths.size()];
        dx[i] = x - gap_x;
        // The tallest cell so far is carried from row to row, not reset.
        tallest = std::max(tallest, heights[i % heights.size()]);

        if (i + 1 == count || starts_row[i + 1]) {
            for (int j = row_begin; j <= i; j++)
                dy[j] = y;

            double next_row = 0;

            for (int j = i + 1; clear && j < count && (j == i + 1 || !starts_row[j]); j++)
                next_row = std::max(next_row, heights[j % heights.size()]);

            y += std::max(tallest, next_row);
            row_begin = i + 1;
        }
    }
}

int sheet_copies(double part_area, double sheet_area) {
    const double wanted = std::ceil(part_area * 1.8 / std::max(1.0, sheet_area)) + 2.0;
    return static_cast<int>(std::min(40.0, std::max(3.0, wanted)));
}

int sheet_supply(
    int sheet_count,
    const double* sheet_boxes,
    const double* sheet_fill,
    int part_count,
    const double* part_boxes,
    const int* copies,
    bool strict,
    int at_least,
    int& expected
) {
    double rounds = 0.0;
    double all_copies = 0.0;

    for (int p = 0; p < part_count; p++) {
        const double w = part_boxes[2 * p];
        const double h = part_boxes[2 * p + 1];
        const double count = std::max(1, copies[p]);
        double on_round = 0.0; // so many of these parts go on one round of sheets

        for (int s = 0; s < sheet_count; s++) {
            const double sw = sheet_boxes[2 * s] * (1 + 1e-9);
            const double sh = sheet_boxes[2 * s + 1] * (1 + 1e-9);
            const auto grid = [&](double a, double b) {
                return std::floor(sw / std::max(a, 1e-9 * sw)) *
                       std::floor(sh / std::max(b, 1e-9 * sh));
            };
            on_round += std::max(grid(w, h), grid(h, w)) * sheet_fill[s];
        }

        // Below one: too large, or on the sheets only at an angle.
        rounds += count / std::max(1.0, on_round);
        all_copies += count;
    }

    if (strict)
        rounds *= 2;

    const double most = 1e6;
    const double enough = std::min(most, all_copies * sheet_count);
    const double estimate = std::min(enough, std::ceil(rounds) * sheet_count);
    expected = static_cast<int>(std::max<double>(sheet_count, estimate));

    if (2 * estimate <= at_least)
        return std::max(sheet_count, at_least);

    return static_cast<int>(std::max<double>(std::max(sheet_count, at_least), enough));
}

namespace {

/// A ring moved by dx, dy, and the source it belongs to (-1: stays).
struct Placed {
    const std::vector<double>* ring;
    double dx;
    double dy;
    double x0;
    double y0;
    double x1;
    double y1;
    int source;
};

/// The moved ring with its box.
Placed place_ring(
    const std::vector<double>& ring,
    double dx,
    double dy,
    int source
) {
    Placed p{&ring,
        dx,
        dy,
        INFINITY,
        INFINITY,
        -INFINITY,
        -INFINITY,
        source};

    for (size_t i = 0; i + 1 < ring.size(); i += 2) {
        p.x0 = std::min(p.x0, ring[i] + dx);
        p.x1 = std::max(p.x1, ring[i] + dx);
        p.y0 = std::min(p.y0, ring[i + 1] + dy);
        p.y1 = std::max(p.y1, ring[i + 1] + dy);
    }

    return p;
}

/// Sheets that only touch do not overlap; far from the origin coordinates are coarser.
double slack(const Placed& a, const Placed& b) {
    double size = 0;

    for (double v : {a.x0,
             a.y0,
             a.x1,
             a.y1,
             b.x0,
             b.y0,
             b.x1,
             b.y1})
        size = std::max(size, std::fabs(v));

    return 1e-9 * size;
}

bool boxes_overlap(const Placed& a, const Placed& b) {
    const double e = slack(a, b);
    return a.x0 < b.x1 - e && b.x0 < a.x1 - e && a.y0 < b.y1 - e && b.y0 < a.y1 - e;
}

/// True when two moved rings overlap.
bool overlap(const Placed& a, const Placed& b) {
    if (!boxes_overlap(a, b))
        return false;

    const double scale = 1e8 / std::max(
                                   {a.x1 - a.x0,
                                       a.y1 - a.y0,
                                       b.x1 - b.x0,
                                       b.y1 - b.y0}
                               );
    const auto path = [&](const Placed& p) {
        Clipper2Lib::Path64 out;

        for (size_t i = 0; i + 1 < p.ring->size(); i += 2)
            out.emplace_back(
                std::llround(((*p.ring)[i] + p.dx - a.x0) * scale),
                std::llround(((*p.ring)[i + 1] + p.dy - a.y0) * scale)
            );

        return Clipper2Lib::Paths64{out};
    };
    const Clipper2Lib::Paths64 pa = path(a);
    const Clipper2Lib::Paths64 pb = path(b);
    const double common = std::fabs(
        Clipper2Lib::Area(Clipper2Lib::Intersect(pa, pb, Clipper2Lib::FillRule::NonZero))
    );

    return common >
           1e-6 * std::min(std::fabs(Clipper2Lib::Area(pa)), std::fabs(Clipper2Lib::Area(pb)));
}

/// One call of sheet_places.
class SheetPlacing {
    /// Sheets of one kind, with the places of their copies.
    struct Source {
        const SheetSource& wanted;
        int first_ring = 0;
        int first_move = 0;
        bool beside = false;      // copies go to the right of everything
        std::vector<double> dx{}; // the places in the rows, from the first sheet
        std::vector<double> dy{};
        std::vector<int> row{};
        std::vector<double> row_end{}; // right end of each row beside everything
    };

    using Copy = std::pair<int, int>; // source, number

    const std::vector<std::vector<double>>& rings;
    std::vector<Source> sources;
    std::vector<double> moves;

    /// By right end, so that a sheet is only compared with those near it.
    std::multimap<double, Placed> placed;
    double widest = 0;
    double right = -INFINITY; // of all given sheets

public:
    SheetPlacing(
        const std::vector<std::vector<double>>& outlines, int kept,
        const std::vector<SheetSource>& wanted
    )
        : rings(outlines) {
        int ring = kept;
        int move = 0;

        for (const SheetSource& w : wanted) {
            sources.push_back({w, ring, move});
            ring += w.offcuts + w.sheets;
            move += w.offcuts + std::max(w.sheets, w.count);
        }

        moves.assign(2 * static_cast<size_t>(move), 0.0);

        for (int k = 0; k < kept; k++)
            put(as_given(rings[k]));

        for (const std::vector<double>& r : rings)
            right = std::max(right, as_given(r).x1);
    }

    /// Returns the move of every sheet, x and y.
    std::vector<double> run() {
        for (const auto& [s, k] : keep_given_sheets())
            move_crowded(sources[s], k);

        for (Source& source : sources)
            if (source.wanted.sheets > 0 && source.wanted.count > source.wanted.sheets)
                make_rows(source);

        for (const auto& [s, k] : order_of_copies())
            place_copy(s, k);

        return std::move(moves);
    }

private:
    static Placed as_given(const std::vector<double>& ring) {
        return place_ring(
            ring,
            0,
            0,
            -1
        );
    }

    void put(const Placed& p) {
        placed.emplace(p.x1, p);
        widest = std::max(widest, p.x1 - p.x0);
    }

    void keep_move(int index, const Placed& p) {
        moves[2 * index] = p.dx;
        moves[2 * index + 1] = p.dy;
    }

    bool lies_on_another_source(const Placed& p) const {
        for (auto o = placed.lower_bound(p.x0); o != placed.end() && o->first <= p.x1 + widest; ++o)
            if (o->second.source != p.source && overlap(p, o->second))
                return true;

        return false;
    }

    /// To the right from x on, one gap behind whatever is in the way.
    Placed put_beside(
        const std::vector<double>& outline,
        double x,
        double y,
        double gap,
        int source
    ) {
        const Placed given = as_given(outline);

        for (;;) {
            const Placed p = place_ring(
                outline,
                x - given.x0,
                y - given.y0,
                source
            );
            double next = x;

            for (auto o = placed.lower_bound(p.x0); o != placed.end() && o->first <= p.x1 + widest;
                ++o)
                if (boxes_overlap(p, o->second))
                    next = std::max(next, o->second.x1 + gap);

            if (!(next > x)) {
                put(p);
                return p;
            }

            x = next;
        }
    }

    /// What is there stays, unless it lies on a sheet of another source. Returns those that do.
    std::vector<Copy> keep_given_sheets() {
        std::vector<Copy> crowded;

        for (int s = 0; s < static_cast<int>(sources.size()); s++)
            for (int k = 0; k < sources[s].wanted.offcuts + sources[s].wanted.sheets; k++) {
                const Placed p = place_ring(
                    rings[sources[s].first_ring + k],
                    0,
                    0,
                    s
                );

                if (lies_on_another_source(p))
                    crowded.push_back({s, k});
                else
                    put(p);
            }

        return crowded;
    }

    /// Moves a sheet that overlaps an earlier one to the right of all.
    void move_crowded(const Source& source, int k) {
        const std::vector<double>& outline = rings[source.first_ring + k];
        const double gap = source.wanted.gap_x;
        const Placed p = put_beside(
            outline,
            right + gap,
            as_given(outline).y0,
            gap,
            -1
        );
        keep_move(source.first_move + k, p);
    }

    /// Lays the copies of a sheet in rows.
    void make_rows(Source& source) const {
        const SheetSource& wanted = source.wanted;
        std::vector<double> widths;
        std::vector<double> heights;

        for (int k = 0; k < wanted.sheets; k++) {
            const Placed p = as_given(rings[source.first_ring + wanted.offcuts + k]);
            widths.push_back(p.x1 - p.x0 + wanted.gap_x);
            heights.push_back(p.y1 - p.y0 + wanted.gap_y);
        }

        source.beside = wanted.as_drawn;
        int cells = wanted.count;

        if (wanted.as_drawn)
            cells -= wanted.sheets;

        std::vector<int> rows = wanted.rows;

        if (rows.empty())
            rows = {cells};

        source.dx.resize(cells);
        source.dy.resize(cells);
        sheet_grid(
            widths,
            heights,
            wanted.gap_x,
            rows,
            cells,
            source.dx.data(),
            source.dy.data(),
            true
        );
        source.row.push_back(0);

        for (int i = 1; i < cells; i++)
            source.row.push_back(source.row.back() + (source.dy[i] != source.dy[i - 1]));

        source.row_end.assign(source.row.back() + 1, right);
    }

    /// First the copies that will likely be used, together for every source, then the others in
    /// turn.
    std::vector<Copy> order_of_copies() const {
        std::vector<Copy> order;
        std::vector<int> next; // the sheets that are there already count
        int most = 0;

        for (int s = 0; s < static_cast<int>(sources.size()); s++) {
            const SheetSource& wanted = sources[s].wanted;
            next.push_back(wanted.sheets);

            if (wanted.sheets < 1)
                continue;

            most = std::max(most, wanted.count - wanted.sheets);

            while (next[s] < std::min(wanted.likely, wanted.count))
                order.push_back({s, next[s]++});
        }

        for (int k = 0; k < most; k++)
            for (int s = 0; s < static_cast<int>(sources.size()); s++) {
                const SheetSource& wanted = sources[s].wanted;
                const int i = wanted.sheets + k;

                if (wanted.sheets > 0 && i >= next[s] && i < wanted.count)
                    order.push_back({s, i});
            }

        return order;
    }

    /// Sheet number i of a source: to its place in the rows, or beside everything.
    void place_copy(int s, int i) {
        Source& source = sources[s];
        const SheetSource& wanted = source.wanted;
        const int first_sheet = source.first_ring + wanted.offcuts;
        const std::vector<double>& outline = rings[first_sheet + i % wanted.sheets];
        const Placed first = as_given(rings[first_sheet]);
        const Placed given = as_given(outline);
        const int index = source.first_move + wanted.offcuts + i;
        int cell = i;

        if (wanted.as_drawn)
            cell -= wanted.sheets;

        const double y = first.y0 - source.dy[cell];

        if (!source.beside) {
            const Placed p = place_ring(
                outline,
                first.x0 + source.dx[cell] - given.x1,
                y - given.y0,
                s
            );
            source.beside = lies_on_another_source(p);

            if (!source.beside) {
                put(p);
                keep_move(index, p);
                return;
            }
        }

        double& end = source.row_end[source.row[cell]];
        const Placed p = put_beside(
            outline,
            end + wanted.gap_x,
            y,
            wanted.gap_x,
            s
        );
        keep_move(index, p);
        end = p.x1;
    }
};

} // namespace

std::vector<double> sheet_places(
    const std::vector<std::vector<double>>& rings, int kept, const std::vector<SheetSource>& sources
) {
    return SheetPlacing(rings, kept, sources).run();
}

namespace {

/// The sheets of which there are as many as needed.
struct OpenSheets {
    std::vector<int> number;
    std::vector<std::vector<double>> outlines;
    std::vector<double> boxes; // width and height inside the margin
    std::vector<double> fill;  // share of the box that is material
    std::vector<SheetSource> sources;

    /// Adds a sheet that may be used as often as needed.
    void add(
        int s,
        const std::vector<std::vector<double>>& rings,
        double margin,
        double gap
    ) {
        const Placed box = place_ring(
            rings[0],
            0,
            0,
            0
        );
        const double w = box.x1 - box.x0;
        const double h = box.y1 - box.y0;
        double area = 0;

        for (size_t r = 0; r < rings.size(); r++)
            area += (r ? -1 : 1) *
                    std::fabs(ring_area({static_cast<int>(rings[r].size() / 2), rings[r].data()}));

        if (gap < 0)
            gap = 0.1 * w;

        number.push_back(s);
        outlines.push_back(rings[0]);
        boxes.insert(boxes.end(), {std::max(0.0, w - 2 * margin), std::max(0.0, h - 2 * margin)});
        fill.push_back(std::max(0.0, area) / std::max(1e-300, w * h));
        sources.push_back(
            {0,
                1,
                1,
                0,
                true,
                gap,
                gap, {}}
        );
    }
};

} // namespace

std::vector<SheetCopy> sheets_as_needed(
    const std::vector<std::vector<std::vector<double>>>& sheets,
    const std::vector<char>& open,
    const std::vector<double>& gaps,
    double margin,
    int part_count,
    const double* part_boxes,
    const int* copies,
    bool strict
) {
    OpenSheets more;
    std::vector<std::vector<double>> rings; // outlines of the sheets that stay, then the open ones
    std::vector<SheetCopy> out;

    for (size_t s = 0; s < sheets.size(); s++) {
        out.push_back({static_cast<int>(s), 0, 0});

        if (open[s])
            more.add(
                static_cast<int>(s),
                sheets[s],
                margin,
                gaps[s]
            );
        else
            rings.push_back(sheets[s][0]);
    }

    if (more.number.empty())
        return out;

    double all_copies = 0;

    for (int p = 0; p < part_count; p++)
        all_copies += std::max(1, copies[p]);

    const int kinds = static_cast<int>(more.number.size());
    int expected;
    const int supply = sheet_supply(
        kinds,
        more.boxes.data(),
        more.fill.data(),
        part_count,
        part_boxes,
        copies,
        strict,
        100,
        expected
    );
    const int rounds = static_cast<int>(
        std::max(1.0, std::min(all_copies, std::ceil(static_cast<double>(supply) / kinds)))
    );

    for (SheetSource& source : more.sources)
        source.count = rounds;

    const int kept = static_cast<int>(rings.size());
    rings.insert(rings.end(), more.outlines.begin(), more.outlines.end());
    const std::vector<double> moves = sheet_places(rings, kept, more.sources);

    for (int k = 0; k < rounds; k++)
        for (int s = 0; s < kinds; s++) {
            const size_t at = 2 * static_cast<size_t>(s * rounds + k);
            const SheetCopy copy{more.number[s], moves[at], moves[at + 1]};

            if (k == 0)
                out[more.number[s]] = copy;
            else
                out.push_back(copy);
        }

    return out;
}

int sheet_problem(const std::vector<std::vector<double>>& rings, double margin) {
    for (size_t r = 0; margin > 0 && r < rings.size(); r++)
        if (offset_ring(
                {static_cast<int>(rings[r].size() / 2), rings[r].data()},
                margin,
                r == 0,
                0.0
            )
                .size() < 6)
            return r == 0 ? 1 : 2;

    return 0;
}

void overflow_row(
    const double* sheets_box,
    int count,
    const double* part_boxes,
    double* moves
) {
    double gap = 1.0;
    double x = 0.0;
    double y = 0.0;

    if (sheets_box) {
        const double* b = sheets_box;
        gap = 0.03 * std::sqrt(
                         (b[3] - b[0]) * (b[3] - b[0]) + (b[4] - b[1]) * (b[4] - b[1]) +
                         (b[5] - b[2]) * (b[5] - b[2])
                     );
        x = b[3] + gap;
        y = b[1];
    }

    for (int i = 0; i < count; i++, part_boxes += 4, moves += 2) {
        moves[0] = x - part_boxes[0];
        moves[1] = y - part_boxes[1];
        x += (part_boxes[2] - part_boxes[0]) + gap;
    }
}

bool slit_cuts(
    double p0,
    double p1,
    double q0,
    double q1,
    SlitCut& cut_p,
    SlitCut& cut_q
) {
    cut_p = cut_q = SlitCut::None;

    if (!(p0 <= q1 && q0 <= p1))
        return false;

    // Q lies within P
    if (p0 < q0 && p1 > q1) {
        cut_p = SlitCut::Through;
        return true;
    }

    if (q0 < p0 && q1 > p1) {
        cut_q = SlitCut::Through;
        return true;
    }

    const bool p_after = q0 <= p0 && p1 >= q1;

    if (p_after)
        cut_p = SlitCut::Forward;
    else
        cut_p = SlitCut::Backward;

    if (p_after)
        cut_q = SlitCut::Backward;
    else
        cut_q = SlitCut::Forward;

    return true;
}

} // namespace on_core
