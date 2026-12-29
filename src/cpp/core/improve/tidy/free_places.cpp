// Parts of the emptiest sheet and those left out go to free places.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

/// How far a box reaches from the side the cut is counted from, in a sheet `on`.
double Tidy::reach(
    int side,
    const Rect64& b,
    double px,
    double py,
    const Rect64& on
) {
    if (side == 0)
        return b.right + px - on.left;

    if (side == 1)
        return on.right - b.left - px;

    if (side == 2)
        return b.bottom + py - on.top;

    return on.bottom - b.top - py;
}

/// The box around a sheet.
Rect64 Tidy::sheet_box(int s) const {
    Path64 p;

    for (size_t i = 0; !sheets_in_[s].rings.empty() && i + 1 < sheets_in_[s].rings[0].size();
        i += 2)
        p.emplace_back(
            std::llround(sheets_in_[s].rings[0][i] * scale_),
            std::llround(sheets_in_[s].rings[0][i + 1] * scale_)
        );

    if (p.empty())
        return Rect64(
            0,
            0,
            0,
            0
        );

    return GetBounds(p);
}

/// How full a sheet is, and from which side its rest is largest.
Tidy::Load Tidy::load(int s) {
    Load out;
    const Rect64 on = sheet_box(s);
    double far[4] = {0,
        0,
        0,
        0};

    for (const TidyCopy& c : copies_) {
        if (c.sheet != s || c.group < 0 || c.group >= int(groups_.size()))
            continue;

        const Shape& b = shapes_[shape_of(c.group, c.mirrored, c.angle)];

        if (b.rings.empty())
            continue;

        out.count++;

        for (int side = 0; side < 4; side++)
            far[side] = std::max(
                far[side], reach(
                               side,
                               b.keep,
                               c.tx * scale_,
                               c.ty * scale_,
                               on
                           )
            );
    }

    for (int side = 0; side < 4 && out.count > 0; side++) {
        const double w = double(on.Width());
        const double h = double(on.Height());
        double rest;

        if (side < 2)
            rest = (w - far[side]) * h;
        else
            rest = (h - far[side]) * w;

        if (side == 0 || rest > out.rest) {
            out.rest = rest;
            out.side = side;
        }
    }

    return out;
}

/// Radius of about the largest circle in a shape, never more than that.
double Tidy::inner_radius(int shape) {
    const Rect64& box = shapes_[shape].box;
    double lo = 0;
    double hi = 0.5 * double(std::min(box.Width(), box.Height()));

    for (int k = 0; k < 8; k++) {
        const double r = 0.5 * (lo + hi);
        work_ += 40.0 * double(shapes_[shape].rings[0].size());
        const Paths64 inner = InflatePaths(
            shapes_[shape].rings,
            -r,
            JoinType::Miter,
            EndType::Polygon,
            2.0
        );

        if (inner.empty())
            hi = r;
        else
            lo = r;
    }

    return lo;
}

void Tidy::search_whole_sheet() {
    bx0_ = sx0_;
    bx1_ = sx1_;
    by0_ = sy0_;
    by1_ = sy1_;
}

/// What no part of the open sheet covers.
Paths64 Tidy::uncovered() {
    Paths64 all;

    for (const Item& it : items_)
        for (const Path64& r : shapes_[it.shape].rings) {
            all.push_back(TranslatePath(r, std::llround(it.px), std::llround(it.py)));
            work_ += 20.0 * double(r.size());
        }

    return Difference(sheet_, all, FillRule::NonZero);
}

/// A part whose inner circle does not fit there needs no closer look.
bool Tidy::inner_circle_fits(const Paths64& open, const std::pair<int, bool>& kind, int shape) {
    if (!radius_.count(kind))
        radius_[kind] = inner_radius(shape);

    const double radius = radius_[kind];

    for (const Path64& r : open)
        work_ += 200.0 * double(r.size());

    return !InflatePaths(
        open,
        4 - 0.97 * radius,
        JoinType::Round,
        EndType::Polygon,
        2.0,
        0.02 * radius
    )
                .empty();
}

/// The free place on the open sheet where a new part shares most.
Tidy::Search Tidy::find_place(Item& it) {
    const TidyCopy& c = copies_[it.copy];
    Spot best;
    std::vector<int> seen;

    for (double a : angles(it)) {
        const int shape = shape_of(c.group, c.mirrored, a);

        if (seen_before(seen, shape))
            continue;

        Spot spot = best_spot(shape, -1, -1);

        if (over())
            return Search::out_of_work;

        if (!spot.ok || (best.ok && spot.contact <= best.contact + 2 * tol_) ||
            !seat_if_clear(
                shape,
                spot.px,
                spot.py,
                -1
            ))
            continue;

        best = spot;
        it.shape = shape;
        it.angle = a;
        it.px = spot.px;
        it.py = spot.py;
    }

    if (best.ok)
        return Search::found;

    return Search::nothing;
}

/// Whether a shape that looks the same is in the list; else it is added.
bool Tidy::seen_before(std::vector<int>& seen, int shape) const {
    for (int old : seen)
        if (same_look(old, shape))
            return true;

    seen.push_back(shape);

    return false;
}

/// Puts copies that lie elsewhere, in the order of `from`, into free places of sheet s.
void Tidy::take(int s, const std::vector<int>& from, TidyReport& report) {
    if (from.empty() || !open_sheet(s, 0))
        return;

    search_whole_sheet();
    double room = 0;

    for (const Path64& r : sheet_)
        room += Area(r);

    for (const Item& it : items_)
        room -= net_area(it.shape);

    std::vector<std::pair<int, bool>> refused;
    Paths64 open = uncovered();

    for (int k : from) {
        if (over())
            return;

        TidyCopy& c = copies_[k];
        const std::pair<int, bool> kind(c.group, c.mirrored);
        Item it;
        it.copy = k;
        it.shape = shape_of(c.group, c.mirrored, c.angle);
        it.angle = c.angle;

        if (shapes_[it.shape].rings.empty() || net_area(it.shape) > room ||
            std::find(refused.begin(), refused.end(), kind) != refused.end())
            continue;

        Search result = Search::nothing;

        if (inner_circle_fits(open, kind, it.shape))
            result = find_place(it);

        if (result == Search::out_of_work)
            return;

        if (result == Search::nothing) {
            refused.push_back(kind);
            continue;
        }

        items_.push_back(it);
        out_.push_back(0);
        rebuild();
        open = uncovered();
        room -= net_area(it.shape);

        if (c.sheet < 0)
            limit_ += 0.25 * kWork; // as long as parts left out find a place it goes on

        c.sheet = s;
        write(it);
        report.moved++;
    }
}

/// Puts the parts at the front of sheet s, one after the other, to the places furthest back, as
/// long as the rest grows.
void Tidy::close_up(int s, int side, TidyReport& report) {
    if (!open_sheet(s))
        return;

    const std::vector<Item> start = items_;
    std::vector<Item> kept = items_;
    const Rect64 on = sheet_box(s);
    const double step = 0.002 * double(side < 2 ? on.Width() : on.Height());
    double kept_front = 1e300;

    for (size_t round = 0; round < 4 * items_.size() && !over(); round++) {
        const auto [k, front] = front_item(side, on);

        if (front < kept_front - step) {
            kept_front = front;
            kept = items_;
        }

        search_behind(
            side,
            on,
            front,
            step
        );
        const Behind best = furthest_back(k, side, on);

        if (best.front >= front - 0.5 * step || over())
            break;

        items_[k] = best.item;
        rebuild();
    }

    write_moved(kept, start, report);
}

/// The part that reaches furthest from the side, and how far.
std::pair<int, double> Tidy::front_item(int side, const Rect64& on) const {
    int k = 0;
    double front = 0;

    for (size_t i = 0; i < items_.size(); i++) {
        const double d = reach(
            side,
            shapes_[items_[i].shape].keep,
            items_[i].px,
            items_[i].py,
            on
        );

        if (d > front) {
            front = d;
            k = int(i);
        }
    }

    return {k, front};
}

/// Limits the search to the places behind the front.
void Tidy::search_behind(
    int side,
    const Rect64& on,
    double front,
    double step
) {
    search_whole_sheet();

    if (side == 0)
        bx1_ = on.left + front - step;
    else if (side == 1)
        bx0_ = on.right - front + step;
    else if (side == 2)
        by1_ = on.top + front - step;
    else
        by0_ = on.bottom - front + step;
}

/// The place furthest back for an item, over all its angles.
Tidy::Behind Tidy::furthest_back(int k, int side, const Rect64& on) {
    const TidyCopy& c = copies_[items_[k].copy];
    Behind best;
    std::vector<int> seen;

    for (double a : angles(items_[k])) {
        const int shape = shape_of(c.group, c.mirrored, a);

        if (seen_before(seen, shape))
            continue;

        Behind here = furthest_back_as(
            shape,
            k,
            side,
            on
        );

        if (over())
            break;

        if (here.front > best.front + tol_ ||
            (here.front > best.front - tol_ && here.contact <= best.contact))
            continue;

        if (!seat_if_clear(
                shape,
                here.item.px,
                here.item.py,
                k
            ))
            continue;

        here.item.shape = shape;
        here.item.angle = a;
        best = here;
    }

    return best;
}

/// The place furthest back for an item at one angle.
Tidy::Behind Tidy::furthest_back_as(
    int shape,
    int k,
    int side,
    const Rect64& on
) {
    Range range;
    Behind here;
    here.item = items_[k];

    for (const Point64& p : corners(
             shape,
             k,
             k,
             range
         )) {
        const double px = std::clamp(double(p.x), range.x0, range.x1);
        const double py = std::clamp(double(p.y), range.y0, range.y1);
        const double d = reach(
            side,
            shapes_[shape].keep,
            px,
            py,
            on
        );

        if (d > here.front + tol_)
            continue;

        const double share = contact_at(
            shapes_[shape],
            px,
            py,
            k,
            k
        );

        if (d < here.front - tol_ || share > here.contact) {
            here.front = d;
            here.contact = share;
            here.item.px = px;
            here.item.py = py;
        }
    }

    return here;
}

double Tidy::net_area(int shape) const {
    return shapes_[shape].net;
}

/// Fills the free places of every batch.
void Tidy::fill(TidyReport& report, double total) {
    std::vector<int> batches;

    for (const TidySheet& s : sheets_in_)
        if (std::find(batches.begin(), batches.end(), s.batch) == batches.end())
            batches.push_back(s.batch);

    const double share = kFill * total / std::max<size_t>(1, batches.size());

    for (size_t b = 0; b < batches.size() && !halted(); b++)
        fill_batch(batches[b], share, report);
}

void Tidy::allow(double work) {
    begin_ = work_;
    limit_ = work_ + work;
}

/// Moves parts of the sheet with the largest rest to free places of the others.
void Tidy::fill_batch(int batch, double share, TidyReport& report) {
    std::vector<int> mine; // sheets of the batch
    std::vector<Load> loads(sheets_in_.size());

    for (int s = 0; s < int(sheets_in_.size()); s++)
        if (sheets_in_[s].batch == batch) {
            loads[s] = load(s);
            mine.push_back(s);
        }

    if (set_.fill != TidyFill::own)
        place_left_out(
            batch,
            mine,
            loads,
            share,
            report
        );

    allow(share);
    int giver;

    do {
        giver = sheet_with_rest(mine, loads);

        if (giver < 0 || set_.fill == TidyFill::own)
            break;

        give_parts(
            giver,
            batch,
            mine,
            loads,
            report
        );
        loads[giver] = load(giver);
    } while (loads[giver].count == 0 && !over());

    allow(share);

    if (giver >= 0 && loads[giver].count > 0 && !over())
        close_up(giver, loads[giver].side, report);

    if (set_.fill != TidyFill::own)
        use_emptied(mine);
}

/// The copies on a sheet, the largest first; those left out (-1) the smallest first, so that
/// most find a place.
std::vector<int> Tidy::lying_on(int sheet, int batch) {
    std::vector<int> out;

    for (size_t k = 0; k < copies_.size(); k++) {
        const TidyCopy& c = copies_[k];

        if (c.sheet == sheet && c.batch == batch && c.group >= 0 && c.group < int(groups_.size()) &&
            !groups_[c.group].rings.empty())
            out.push_back(int(k));
    }

    const auto size = [&](int k) {
        return net_area(shape_of(copies_[k].group, copies_[k].mirrored, copies_[k].angle));
    };
    std::stable_sort(out.begin(), out.end(), [&](int a, int b) {
        if (sheet < 0)
            return size(a) < size(b);

        return size(a) > size(b);
    });

    return out;
}

/// Into the sheets in their order, then what is still left into the emptiest ones first.
void Tidy::place_left_out(
    int batch,
    std::vector<int> order,
    const std::vector<Load>& loads,
    double share,
    TidyReport& report
) {
    for (int round = 0; round < 2; round++) {
        allow(2 * share);

        for (int s : order)
            if (!over())
                take(s, lying_on(-1, batch), report);

        std::stable_sort(order.begin(), order.end(), [&](int x, int y) {
            return loads[x].count < loads[y].count;
        });
    }
}

/// The last sheet with the largest rest, -1 when all are empty.
int Tidy::sheet_with_rest(const std::vector<int>& mine, std::vector<Load>& loads) {
    int best = -1;

    for (int s : mine) {
        loads[s] = load(s);

        if (loads[s].count > 0 && (best < 0 || loads[s].rest >= loads[best].rest))
            best = s;
    }

    return best;
}

/// Parts of the giver go to the other sheets. What lies in a hole there stays, unless the part
/// around it goes: only that can save material.
void Tidy::give_parts(
    int giver,
    int batch,
    const std::vector<int>& mine,
    const std::vector<Load>& loads,
    TidyReport& report
) {
    size_t held = copies_.size() + 1;

    while (!over()) {
        const std::vector<int> stay = held_on(giver);

        if (stay.size() >= held)
            return;

        held = stay.size();

        for (int s : mine) {
            if (over())
                break;

            if (loads[s].count == 0 || s == giver || (s > giver && set_.fill != TidyFill::any))
                continue;

            std::vector<int> open;

            for (int k : lying_on(giver, batch))
                if (std::find(stay.begin(), stay.end(), k) == stay.end())
                    open.push_back(k);

            take(s, open, report);
        }

        if (stay.empty())
            return;
    }
}

/// What lies on the next sheet of the same outline moves to an emptied one, so the last ones
/// are free.
void Tidy::use_emptied(const std::vector<int>& mine) {
    for (size_t i = 0; i < mine.size(); i++) {
        const int s = mine[i];

        if (load(s).count > 0)
            continue;

        const auto next = std::find_if(mine.begin() + i + 1, mine.end(), [&](int t) {
            return sheets_in_[t].rings == sheets_in_[s].rings && load(t).count > 0;
        });

        if (next == mine.end())
            continue;

        for (TidyCopy& c : copies_)
            if (c.sheet == *next)
                c.sheet = s;
    }
}

} // namespace on_core::tidying
