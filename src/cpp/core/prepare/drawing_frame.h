// The border of the paper around a drawing, with its ticks and its title block.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

#include "drawing_lines.h"

namespace on_core::drawing_lines {

/// The border of the paper around a drawing. A plate can be a rectangle too, so two signs out of
/// four are asked for, one of them ticks or a title block: a second line inside along all sides,
/// ticks on the sides, a ruled block in a corner, the shape of a paper size.
class Frame {
public:
    Frame(const Box& box, const std::vector<DrawingPiece>& input, double tolerance)
        : box_(box),
          input_(input),
          tol_(tolerance),
          least_(std::min(box.x1 - box.x0, box.y1 - box.y0)) {
        const Box wide = box_of({{box.x0, box.y0}, {box.x1, box.y1}}, tol_);

        for (size_t i = 0; i < input.size(); i++)
            if (std::all_of(input[i].points.begin(), input[i].points.end(), [&](Pt p) {
                    return wide.holds(p);
                }))
                own_.push_back(static_cast<int>(i));

        const bool twice = second_line();
        const bool ticked = ticks();
        const bool titled = title();
        found_ = (ticked || titled) && twice + ticked + titled + paper_size() >= 2;
    }

    bool found() const {
        return found_;
    }

    /// The pieces of the frame: between its two lines, ticks, and all in the title block.
    std::vector<int> pieces() const {
        std::vector<int> out;

        for (int i : own_) {
            const std::vector<Pt>& p = input_[i].points;
            bool in = std::all_of(p.begin(), p.end(), [&](Pt q) {
                return title_.holds(q);
            });

            for (int s = 0; s < 4 && !in; s++)
                in = tick(i, s) || std::all_of(p.begin(), p.end(), [&](Pt q) {
                    return deep(q, s) <= inner_[s] + tol_;
                });

            if (in)
                out.push_back(i);
        }

        return out;
    }

private:
    /// Sides: 0 left, 1 right, 2 bottom, 3 top. How far from the side, and how far along it.
    double deep(Pt p, int s) const {
        if (s == 0)
            return p.x - box_.x0;

        if (s == 1)
            return box_.x1 - p.x;

        if (s == 2)
            return p.y - box_.y0;

        return box_.y1 - p.y;
    }

    double along(Pt p, int s) const {
        if (s < 2)
            return p.y - box_.y0;

        return p.x - box_.x0;
    }

    double side(int s) const {
        if (s < 2)
            return box_.y1 - box_.y0;

        return box_.x1 - box_.x0;
    }

    bool line(int i) const {
        return input_[i].points.size() == 2;
    }

    bool parallel(int i, int s) const {
        return line(i) &&
               std::fabs(deep(input_[i].points[0], s) - deep(input_[i].points[1], s)) <= tol_;
    }

    struct Row {
        double depth;
        std::vector<std::pair<double, double>> parts;
    };

    /// Lines along a side, by their distance from it.
    std::vector<Row> rows(int s, double from, double to) const {
        std::vector<std::pair<double, int>> found;

        for (int i : own_)
            if (parallel(i, s)) {
                const double d = deep(input_[i].points[0], s);

                if (d > from && d <= to)
                    found.push_back({d, i});
            }

        std::sort(found.begin(), found.end());
        std::vector<Row> out;

        for (const auto& [d, i] : found) {
            if (out.empty() || d - out.back().depth > tol_)
                out.push_back({d, {}});

            out.back().parts.push_back(
                std::minmax(along(input_[i].points[0], s), along(input_[i].points[1], s))
            );
        }

        for (Row& r : out)
            std::sort(r.parts.begin(), r.parts.end());

        return out;
    }

    /// True when a second frame runs along the border.
    bool second_line() {
        int full = 0;
        int enough = 0;
        double inner[4];

        for (int s = 0; s < 4; s++) {
            double best = 0;

            for (const Row& r : rows(s, 2 * tol_, 0.12 * least_)) {
                double sum = 0;
                double reach = 0;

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

        if (full < 3 || enough < 4)
            return false;

        std::copy(inner, inner + 4, inner_);

        return true;
    }

    /// True when piece i is a short mark across side s of the frame.
    bool tick(int i, int s) const {
        if (!line(i))
            return false;

        const Pt a = input_[i].points[0];
        const Pt b = input_[i].points[1];
        const double long_ = dist(a, b);
        const double near = std::min(deep(a, s), deep(b, s));

        return std::fabs(along(a, s) - along(b, s)) <= tol_ && long_ > 2 * tol_ &&
               long_ <= 0.06 * least_ && near <= inner_[s] + tol_;
    }

    /// True when several sides of the frame carry marks.
    bool ticks() const {
        int sides = 0;
        int all = 0;

        for (int s = 0; s < 4; s++) {
            const auto n = std::count_if(own_.begin(), own_.end(), [&](int i) {
                return tick(i, s);
            });
            sides += n > 0;
            all += static_cast<int>(n);
        }

        return sides >= 3 && all >= 4;
    }

    /// True when lines in a corner of the frame form a title block.
    bool title() {
        double best = 0;

        for (const int x : {0, 1})
            for (const int y : {2, 3}) {
                const std::vector<Row> level = rows(y, inner_[y] + tol_, 0.4 * side(x));
                const std::vector<Row> upright = rows(x, inner_[x] + tol_, side(y));

                for (const Row& l : level) {
                    const double wide = reach(l, x);

                    for (const Row& u : upright) {
                        const bool whole =
                            u.depth >= side(y) - inner_[1 - x] - tol_; // as wide as the frame

                        if (u.depth > wide + tol_ || (!whole && reach(u, y) < l.depth - tol_))
                            continue;

                        const double area = u.depth * l.depth;

                        if (area <= best || area > 0.3 * box_.area())
                            continue;

                        const Box b = corner_box(
                            x,
                            y,
                            u.depth,
                            l.depth
                        );

                        if (is_ruled(
                                b,
                                x,
                                y,
                                u.depth,
                                l.depth
                            )) {
                            best = area;
                            title_ = b;
                        }
                    }
                }
            }

        return best > 0;
    }

    /// How far a row runs from side `from` of the frame without a gap.
    double reach(const Row& row, int from) const {
        std::vector<std::pair<double, double>> parts = row.parts;

        if (from % 2) {
            for (std::pair<double, double>& q : parts)
                q = {side(r_side(from)) - q.second, side(r_side(from)) - q.first};

            std::sort(parts.begin(), parts.end());
        }

        double to = inner_[from] + tol_;

        for (const auto& [a, b] : parts) {
            if (a > to + tol_)
                break;

            to = std::max(to, b);
        }

        return to;
    }

    /// The box of this width and height in the corner between the sides x and y.
    Box corner_box(
        int x,
        int y,
        double width,
        double height
    ) const {
        Pt corner{box_.x0, box_.y0};
        Pt inside{box_.x0 + width, box_.y0 + height};

        if (x) {
            corner.x = box_.x1;
            inside.x = box_.x1 - width;
        }

        if (y == 3) {
            corner.y = box_.y1;
            inside.y = box_.y1 - height;
        }

        Box b;
        b.add(corner);
        b.add(inside);

        return box_of({{b.x0, b.y0}, {b.x1, b.y1}}, tol_);
    }

    /// Do lines divide the box into fields, as in a title block?
    bool is_ruled(
        const Box& b,
        int x,
        int y,
        double width,
        double height
    ) const {
        constexpr int LEAST = 3;
        const auto divides = [&](int i) {
            if (!parallel(i, x) && !parallel(i, y))
                return false;

            const Pt p = input_[i].points[0];
            const Pt q = input_[i].points[1];
            const Pt m = 0.5 * (p + q);

            return b.holds(p) && b.holds(q) && deep(m, x) > inner_[x] + 2 * tol_ &&
                   deep(m, x) < width - 2 * tol_ && deep(m, y) > inner_[y] + 2 * tol_ &&
                   deep(m, y) < height - 2 * tol_;
        };

        return std::count_if(own_.begin(), own_.end(), divides) >= LEAST;
    }

    /// A side that is as long as the way across from side s.
    static int r_side(int s) {
        if (s < 2)
            return 2;

        return 0;
    }

    bool paper_size() const {
        const double shape = std::max(side(0), side(2)) / least_;

        for (double s : {std::sqrt(2.0), 11 / 8.5, 17.0 / 11})
            if (std::fabs(shape / s - 1) < 0.015)
                return true;

        return false;
    }

    Box box_;
    Box title_;
    const std::vector<DrawingPiece>& input_;
    double tol_;
    double least_;
    double inner_[4] = {0,
        0,
        0,
        0};
    std::vector<int> own_;
    bool found_ = false;
};

/// Rectangles that hold other closed chains, in a drawing that was sorted already.
inline std::vector<Box> borders(const Drawing& d) {
    std::vector<char> holds(d.chains.size(), 0);

    for (const DrawingChain& c : d.chains)
        if (c.role == CHAIN_HOLE && c.outline >= 0)
            holds[c.outline] = 1;

    Box all;

    for (const DrawingPiece& p : d.pieces)
        for (Pt q : p.points)
            all.add(q);

    std::vector<Box> out;

    for (size_t k = 0; k < d.chains.size(); k++) {
        if (!holds[k])
            continue;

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
            std::fabs(ring_area({static_cast<int>(ring.size()) - 1, &ring[0].x})) >
                0.999 * b.area())
            out.push_back(b);
    }

    return out;
}

} // namespace on_core::drawing_lines
