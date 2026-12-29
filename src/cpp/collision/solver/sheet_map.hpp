#pragma once
#include "driver.hpp"

namespace nest_physics {

/// A map of one sheet for the gap searches, which try a fine grid of places. For each cell: how
/// near it is to the inner circles of the parts and keep-outs. A place where an inner circle
/// reaches deeper than cell and rounding is an overlap; every other place gets the exact test.
class SheetMap {
    static constexpr int CELLS = 96;      // along the longer side
    static constexpr usize CIRCLES = 12;  // of each outline, the widest first
    const std::vector<Polygon>* keepouts; // of the sheet, or null
    std::vector<Polygon> parts;
    f32 cell = 1.0f;
    f32 slack = 0.0f;
    int nx = 1;
    int ny = 1;
    std::vector<f32> reach; // empty until the first question
    usize mapped = 0;       // outlines in the map; the outline that clashed last is asked first
    usize last = 0;

    usize fixed() const {
        if (keepouts)
            return keepouts->size();

        return 0;
    }

    usize size() const {
        return fixed() + parts.size();
    }

    const Polygon& at(usize i) const {
        if (i < fixed())
            return (*keepouts)[i];

        return parts[i - fixed()];
    }

    /// Adds a circle to the map.
    void enter(const Circle& c) {
        for (int j = 0; j < ny; ++j) {
            const f32 dy = ((f32)j + 0.5f) * cell - c.center.y;
            f32* row = reach.data() + (usize)j * (usize)nx;

            for (int i = 0; i < nx; ++i) {
                const f32 dx = ((f32)i + 0.5f) * cell - c.center.x;
                row[i] = min_f(row[i], std::sqrt(dx * dx + dy * dy) - c.radius);
            }
        }
    }

public:
    SheetMap(f32 w, f32 h, const std::vector<Polygon>* keepouts_) : keepouts(keepouts_) {
        const f32 side = max_f(w, h);

        if (!(side > 0.0f))
            return;

        cell = side / (f32)CELLS;
        nx = std::max(1, (int)std::ceil(w / cell));
        ny = std::max(1, (int)std::ceil(h / cell));
        slack = 0.7072f * cell +
                1e-4f * side; // from the middle of a cell to its corner, and the rounding
    }

    void add(Polygon p) {
        parts.push_back(std::move(p));
    }

    /// The widest inner circles of a part, for `clashes`.
    static std::vector<Circle> circles_of(const Polygon& p) {
        std::vector<Circle> c;

        if (p.surrogate)
            c = p.surrogate->poles;
        else
            c = std::vector<Circle>{p.poi};

        std::stable_sort(c.begin(), c.end(), [](const Circle& a, const Circle& b) {
            return a.radius > b.radius;
        });

        if (c.size() > CIRCLES)
            c.resize(CIRCLES);

        return c;
    }

    /// Is a part with these circles, moved by (tx, ty), certain to overlap?
    bool surely_clashes(const std::vector<Circle>& circles, f32 tx, f32 ty) {
        if (reach.empty())
            reach.assign((usize)nx * (usize)ny, F32_MAX);

        for (; mapped < size(); ++mapped)
            for (const Circle& c : circles_of(at(mapped)))
                enter(c);

        for (const Circle& c : circles) {
            const f32 x = (c.center.x + tx) / cell;
            const f32 y = (c.center.y + ty) / cell;

            if (!(x >= 0.0f && y >= 0.0f && x < (f32)nx && y < (f32)ny))
                continue;

            if (reach[(usize)y * (usize)nx + (usize)x] + slack < c.radius)
                return true;
        }

        return false;
    }

    /// True when the part overlaps a placed one; the last one found is asked first.
    bool clashes(const Polygon& cand) {
        auto hits = [&](const Polygon& o) {
            return bbox_overlap(cand.bbox, o.bbox) && brute_overlap(cand, o);
        };

        if (last < size() && hits(at(last)))
            return true;

        for (usize i = 0; i < size(); ++i)
            if (i != last && hits(at(i))) {
                last = i;
                return true;
            }

        return false;
    }
};

} // namespace nest_physics
