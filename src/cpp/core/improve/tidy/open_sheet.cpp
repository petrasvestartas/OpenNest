// A sheet is opened: its parts, its outline, what lies in holes.
#include "tidy.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace on_core::tidying {

// ---- one sheet ------------------------------------------------------------------------------
bool Tidy::open_sheet(int s, size_t least) {
    sheet_bands_.clear();
    read_items(s);

    if (items_.size() < least)
        return false;

    out_.assign(items_.size(), 0);

    if (!read_outline(s))
        return false;

    make_raster();
    search_around_parts();
    rebuild();
    mark_held();

    return true;
}

/// Reads the copies on a sheet.
void Tidy::read_items(int s) {
    items_.clear();

    for (size_t k = 0; k < copies_.size(); k++) {
        const TidyCopy& c = copies_[k];

        if (c.sheet != s || c.group < 0 || c.group >= int(groups_.size()) ||
            groups_[c.group].rings.empty())
            continue;

        Item it;
        it.copy = int(k);
        it.angle = c.angle;
        it.px = c.tx * scale_;
        it.py = c.ty * scale_;
        it.shape = shape_of(c.group, c.mirrored, c.angle);

        if (!shapes_[it.shape].rings.empty())
            items_.push_back(it);
    }
}

/// False when nothing of the sheet is left inside the distance to its edge.
bool Tidy::read_outline(int s) {
    Paths64 rings;

    for (const std::vector<double>& r : sheets_in_[s].rings) {
        Path64 p;

        for (size_t i = 0; i + 1 < r.size(); i += 2)
            p.emplace_back(std::llround(r[i] * scale_), std::llround(r[i + 1] * scale_));

        rings.push_back(std::move(p));
    }

    sheet_ = oriented(std::move(rings));

    if (sheet_.empty())
        return false;

    sheet_drawn_ = sheet_;
    const double inset = (set_.edge_gap - 0.5 * set_.gap) * scale_;

    if (std::fabs(inset) >= 1.0)
        sheet_ = InflatePaths(
            sheet_,
            -inset,
            JoinType::Miter,
            EndType::Polygon,
            4.0
        );

    if (sheet_.empty())
        return false;

    sheet_edges_.clear();
    add_edges(sheet_, sheet_edges_);
    const Rect64 box = GetBounds(sheet_);
    sx0_ = double(box.left);
    sx1_ = double(box.right);
    sy0_ = double(box.top);
    sy1_ = double(box.bottom);

    return true;
}

/// For the largest free rectangle: 96 cells along the longer side.
void Tidy::make_raster() {
    cell_ = std::max(sx1_ - sx0_, sy1_ - sy0_) / 96.0;
    rx0_ = sx0_;
    ry0_ = sy0_;
    cols_ = 0;
    rows_ = 0;

    if (cell_ > 0) {
        cols_ = std::max(1, int(std::floor((sx1_ - sx0_) / cell_ + 0.5)));
        rows_ = std::max(1, int(std::floor((sy1_ - sy0_) / cell_ + 0.5)));
    }

    sheet_cells_.assign(size_t(cols_) * rows_, 0);
    raster(
        sheet_,
        0,
        0,
        sheet_cells_,
        1
    );
}

/// Limits the search to the box around the parts.
void Tidy::search_around_parts() {
    bx0_ = by0_ = 1e300;
    bx1_ = by1_ = -1e300;

    for (const Item& it : items_) {
        const Rect64& b = shapes_[it.shape].keep;
        bx0_ = std::min(bx0_, b.left + it.px);
        bx1_ = std::max(bx1_, b.right + it.px);
        by0_ = std::min(by0_, b.top + it.py);
        by1_ = std::max(by1_, b.bottom + it.py);
    }

    bx0_ = std::max(bx0_, sx0_);
    bx1_ = std::min(bx1_, sx1_);
    by0_ = std::max(by0_, sy0_);
    by1_ = std::min(by1_, sy1_);
}

/// Whether the shape, at a place where it is clear of all parts, lies in a hole of one of them.
bool Tidy::in_hole(
    const Shape& b,
    double px,
    double py,
    int skip1,
    int skip2
) const {
    for (size_t k = 0; k < items_.size(); k++) {
        if (int(k) == skip1 || int(k) == skip2 || out_[k])
            continue;

        const Item& q = items_[k];
        const Paths64& rings = shapes_[q.shape].rings;

        for (size_t r = 1; r < rings.size(); r++) {
            const Rect64& h = shapes_[q.shape].boxes[r];
            const double x = px - q.px;
            const double y = py - q.py;

            if (b.box.left + x < h.left - kReach || b.box.right + x > h.right + kReach ||
                b.box.top + y < h.top - kReach || b.box.bottom + y > h.bottom + kReach)
                continue;

            if (PointInPolygon(
                    Point64(std::llround(b.inner.x + x), std::llround(b.inner.y + y)), rings[r]
                ) != PointInPolygonResult::IsOutside)
                return true;
        }
    }

    return false;
}

bool Tidy::in_hole(int k) const {
    return in_hole(
        shapes_[items_[k].shape],
        items_[k].px,
        items_[k].py,
        k,
        k
    );
}

/// Marks the parts that lie in a hole of another one.
void Tidy::mark_held() {
    held_.assign(items_.size(), 0);

    if (std::none_of(items_.begin(), items_.end(), [&](const Item& it) {
            return shapes_[it.shape].rings.size() > 1;
        }))
        return;

    for (size_t k = 0; k < items_.size(); k++)
        held_[k] = in_hole(int(k));
}

/// After a move: false, and the move is to be taken back, if a part that lay in a hole no
/// longer does. It may have been the part around it that moved.
bool Tidy::holes_kept() {
    for (size_t k = 0; k < items_.size(); k++)
        if (held_[k] && !in_hole(int(k)))
            return false;

    mark_held();

    return true;
}

/// The copies on sheet s that lie in holes of others.
std::vector<int> Tidy::held_on(int s) {
    std::vector<int> out;

    if (std::none_of(
            copies_.begin(), copies_.end(),
            [&](const TidyCopy& c) {
                return c.sheet == s && c.group >= 0 && c.group < int(groups_.size()) &&
                       groups_[c.group].rings.size() > 1;
            }
        ) ||
        !open_sheet(s))
        return out;

    for (size_t k = 0; k < items_.size(); k++)
        if (held_[k])
            out.push_back(items_[k].copy);

    return out;
}

/// Sorts the edges of all parts into the grid again.
void Tidy::rebuild() {
    grid_.edges = sheet_edges_;
    grid_.owner.assign(sheet_edges_.size(), -1);

    for (size_t k = 0; k < items_.size(); k++) {
        if (out_[k])
            continue;

        for (const Edge& e : shapes_[items_[k].shape].edges) {
            grid_.edges.push_back(
                {e.x0 + items_[k].px,
                    e.y0 + items_[k].py,
                    e.x1 + items_[k].px,
                    e.y1 + items_[k].py}
            );
            grid_.owner.push_back(int(k));
        }
    }

    grid_.build();

    for (size_t k = 0; k < items_.size(); k++)
        items_[k].contact = contact_at(
            shapes_[items_[k].shape],
            items_[k].px,
            items_[k].py,
            int(k),
            int(k),
            &items_[k].with
        );
}

} // namespace on_core::tidying
