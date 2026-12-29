#include "part_labels.h"

#include <algorithm>
#include <numeric>
#include <functional>
#include <cmath>
#include <limits>
#include <queue>

#include "../geometry/ring_math.h"

namespace on_core {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMargin = 0.25;    // free space around the text, in text heights
constexpr double kPrecision = 0.01; // of the largest text height in one direction

/// A segment of an outline, a hole or a marking.
struct Segment {
    double ax;
    double ay;
    double bx;
    double by;
    bool ring;
};

/// Axis-parallel box, empty at the start.
struct Bounds {
    double x0 = std::numeric_limits<double>::infinity();
    double y0 = x0;
    double x1 = -x0;
    double y1 = -x0;

    void add(double x, double y) {
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }

    double width() const {
        return x1 - x0;
    }

    double height() const {
        return y1 - y0;
    }
};

/// room: largest text height here, negative outside the material.
struct Spot {
    double x = 0;
    double y = 0;
    double room = 0;
};

/// The segments of a part around a middle point.
std::vector<Segment> segments(
    const LabelPart& part,
    bool markings,
    double ox,
    double oy
) {
    std::vector<Segment> out;
    const auto add = [&](const std::vector<double>& p, bool ring) {
        const size_t n = p.size() / 2;

        for (size_t i = ring ? 0 : 1; i < n; i++) {
            size_t j;

            if (i == 0)
                j = n - 1;
            else
                j = i - 1;

            const Segment s{p[2 * j] - ox,
                p[2 * j + 1] - oy,
                p[2 * i] - ox,
                p[2 * i + 1] - oy,
                ring};

            if (s.ax != s.bx || s.ay != s.by)
                out.push_back(s);
        }
    };

    for (const std::vector<double>& r : part.rings)
        add(r, true);

    if (markings)
        for (const std::vector<double>& m : part.markings)
            add(m, false);

    return out;
}

/// Smallest max(|x|, |y|) on a segment, seen from the point (px, py).
double box_distance(const Segment& s, double px, double py) {
    const double ax = s.ax - px;
    const double ay = s.ay - py;
    const double dx = s.bx - s.ax;
    const double dy = s.by - s.ay;
    double best = std::min(
        std::max(std::abs(ax), std::abs(ay)), std::max(std::abs(ax + dx), std::abs(ay + dy))
    );
    const auto at = [&](double top, double bottom) { // where |x| = |y|
        if (bottom == 0)
            return;

        const double t = top / bottom;

        if (t > 0 && t < 1)
            best = std::min(best, std::max(std::abs(ax + t * dx), std::abs(ay + t * dy)));
    };
    at(ay - ax, dx - dy);
    at(-ax - ay, dx + dy);

    return best;
}

/// Looks at squares, the most promising first, for the point with the most room.
class Search {
public:
    explicit Search(std::function<double(double, double)> room) : room_(std::move(room)) {
        best.room = -std::numeric_limits<double>::infinity();
    }

    /// A place nearer to the middle, looked at first, stays unless another one is clearly better.
    void look(double x, double y, double half) {
        const double room = room_(x, y);

        if (room > best.room + (best.room > 0 ? kPrecision * best.room : 0))
            best = {x, y, room};

        if (half > 0)
            cells_.push(
                {x,
                    y,
                    half,
                    room,
                    number_++}
            );
    }

    /// Stops where no square can hold more than `enough`.
    void refine(double enough) {
        while (!cells_.empty()) {
            const Cell cell = cells_.top();
            cells_.pop();
            const double limit = cell.room + cell.half;

            if (limit <= enough || limit <= best.room * (1 + kPrecision) || limit <= 0 ||
                number_ > 20000)
                break;

            const double q = cell.half / 2;
            look(cell.x - q, cell.y - q, q);
            look(cell.x + q, cell.y - q, q);
            look(cell.x - q, cell.y + q, q);
            look(cell.x + q, cell.y + q, q);
        }
    }

    Spot best;

private:
    /// A square of the search for a place, with the room it can offer at most.
    struct Cell {
        double x;
        double y;
        double half;
        double room;
        int number;

        bool operator<(const Cell& other) const {
            const double u = room + half;
            const double v = other.room + other.half;

            if (u != v)
                return u < v;

            return number > other.number;
        }
    };

    std::function<double(double, double)> room_;
    std::priority_queue<Cell> cells_;
    int number_ = 0;
};

/// The largest text in one direction. The plane is turned to that direction and stretched so that
/// the text box is a square; then this is the search for the point furthest from all edges,
/// measured with squares instead of circles.
class Direction {
public:
    Direction(const std::vector<Segment>& part, TextBox text, double angle)
        : c_(std::cos(angle)),
          s_(std::sin(angle)),
          hw_(text.width / 2 + kMargin),
          hh_(text.height / 2 + kMargin) {
        for (const Segment& g : part) {
            Segment t = g;
            turn(
                g.ax,
                g.ay,
                t.ax,
                t.ay
            );
            turn(
                g.bx,
                g.by,
                t.bx,
                t.by
            );

            if (t.ring) {
                box_.add(t.ax, t.ay);
                box_.add(t.bx, t.by);
            }

            segments_.push_back(t);
        }
    }

    /// enough: a direction in which less than this fits is of no interest, so the search may stop
    /// early.
    Spot find(double enough) const {
        Search search([this](double x, double y) {
            return room_at(x, y);
        });
        const double w = box_.width();
        const double h = box_.height();

        if (!(w > 0) || !(h > 0))
            return search.best;

        double x = 0;
        double y = 0;

        if (centroid(x, y))
            search.look(x, y, 0);

        search.look(box_.x0 + w / 2, box_.y0 + h / 2, 0);
        const double size = std::max(std::min(w, h), std::max(w, h) / 64);

        for (double cx = box_.x0; cx < box_.x1; cx += size)
            for (double cy = box_.y0; cy < box_.y1; cy += size)
                search.look(cx + size / 2, cy + size / 2, size / 2);

        search.refine(enough);
        const double u = search.best.x * hw_;
        const double v = search.best.y * hh_;

        return {u * c_ - v * s_, u * s_ + v * c_, search.best.room};
    }

private:
    void turn(
        double x,
        double y,
        double& u,
        double& v
    ) const {
        u = (x * c_ + y * s_) / hw_;
        v = (y * c_ - x * s_) / hh_;
    }

    /// Room for the text at a place: distance to the nearest line, negative outside.
    double room_at(double x, double y) const {
        bool inside = false;
        double best = std::numeric_limits<double>::infinity();

        for (const Segment& s : segments_) {
            if (s.ring && (s.ay > y) != (s.by > y) &&
                x < (s.bx - s.ax) * (y - s.ay) / (s.by - s.ay) + s.ax)
                inside = !inside;

            if (std::min(s.ax, s.bx) - x < best && x - std::max(s.ax, s.bx) < best &&
                std::min(s.ay, s.by) - y < best &&
                y - std::max(
                        s.ay,
                        s.by
                    ) <
                    best)
                best = std::min(best, box_distance(s, x, y));
        }

        if (inside)
            return best;

        return -best;
    }

    /// Centroid of the material, without the holes.
    bool centroid(double& x, double& y) const {
        double area = 0;
        x = y = 0;
        std::vector<std::pair<double, std::pair<double, double>>> rings;
        double a = 0;
        double mx = 0;
        double my = 0;
        const auto close = [&] {
            if (a != 0)
                rings.push_back({a, {mx / (3 * a), my / (3 * a)}});

            a = mx = my = 0;
        };

        for (size_t i = 0; i < segments_.size(); i++) {
            const Segment& s = segments_[i];

            if (!s.ring)
                break;

            if (i > 0 && (s.ax != segments_[i - 1].bx || s.ay != segments_[i - 1].by))
                close();

            const double f = s.ax * s.by - s.bx * s.ay;
            a += f;
            mx += f * (s.ax + s.bx);
            my += f * (s.ay + s.by);
        }

        close();

        if (rings.empty())
            return false;

        const auto outer = std::max_element(
            rings.begin(), rings.end(),
            [](const std::pair<double, std::pair<double, double>>& p,
                const std::pair<double, std::pair<double, double>>& q) {
                return std::abs(p.first) < std::abs(q.first);
            }
        );

        for (auto it = rings.begin(); it != rings.end(); ++it) {
            double w;

            if (it == outer)
                w = std::abs(it->first);
            else
                w = -std::abs(it->first);

            area += w;
            x += w * it->second.first;
            y += w * it->second.second;
        }

        if (!(area > 0))
            return false;

        x /= area;
        y /= area;

        return true;
    }

    double c_;
    double s_;
    double hw_;
    double hh_;
    std::vector<Segment> segments_;
    Bounds box_;
};

/// Text reads from the left or, on upright parts, from the right side: angles above -90 up to 90
/// degrees.
double readable(double angle) {
    angle = std::remainder(angle, kPi);

    if (angle <= -kPi / 2 + 1e-9)
        return angle + kPi;

    return angle;
}

/// The eight directions with the most edge length; sides: those with more than a tenth of all.
std::vector<double> edge_directions(const std::vector<Segment>& part, std::vector<double>& sides) {
    constexpr int kBins = 180;
    std::vector<double> length(kBins);
    std::vector<double> angle(kBins);
    double total = 0;

    for (const Segment& s : part) {
        if (!s.ring)
            continue;

        const double l = std::hypot(s.bx - s.ax, s.by - s.ay);
        const double a = readable(std::atan2(s.by - s.ay, s.bx - s.ax));
        const int bin =
            std::min(kBins - 1, std::max(0, static_cast<int>((a + kPi / 2) / kPi * kBins)));

        if (l > length[bin] * 0.5)
            angle[bin] = a;

        length[bin] += l;
        total += l;
    }

    std::vector<int> order(kBins);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int i, int j) {
        return length[i] > length[j];
    });
    std::vector<double> out;

    for (int k = 0; k < 8 && length[order[k]] > 0; k++) {
        out.push_back(angle[order[k]]);

        if (length[order[k]] > 0.1 * total)
            sides.push_back(out.back());
    }

    return out;
}

/// Directions to try: along the longest edges and every 15 degrees, the least tilted first. 0 is
/// not in the list.
std::vector<double> directions(const std::vector<Segment>& part) {
    std::vector<double> sides;
    std::vector<double> out = edge_directions(part, sides);

    // Next to a long side only the side itself: a text two degrees off looks wrong.
    for (int k = -5; k <= 6; k++) {
        const double a = k * kPi / 12;

        if (std::none_of(sides.begin(), sides.end(), [&](double b) {
                return std::abs(std::remainder(a - b, kPi)) < kPi / 18;
            }))
            out.push_back(a);
    }

    // Of two equally tilted ones the rising one comes first.
    std::sort(out.begin(), out.end(), [](double p, double q) {
        if (std::abs(p) != std::abs(q))
            return std::abs(p) < std::abs(q);

        return p > q;
    });
    std::vector<double> different;

    for (double a : out)
        if (std::abs(a) > 1e-6 && std::none_of(different.begin(), different.end(), [&](double b) {
                return std::abs(a - b) < 1e-3;
            }))
            different.push_back(a);

    return different;
}

/// The best place for the text on one part.
Label find_label(const std::vector<Segment>& part, TextBox text, double height) {
    const auto label = [&](const Spot& s, double angle) {
        Label l;
        l.x = s.x;
        l.y = s.y;
        l.dx = std::cos(angle);
        l.dy = std::sin(angle);
        l.height = std::min(height, std::max(0.0, s.room));

        return l;
    };
    const Spot level = Direction(part, text, 0).find(0);

    if (level.room >= height)
        return label(level, 0);

    // As drawn does not work: the first direction with room for the whole height, or else the one
    // with the most room. A tilted text has to be clearly larger, a little is not worth it.
    Spot best = level;
    double at = 0;
    double wanted = level.room * 1.1;

    for (double angle : directions(part)) {
        const Spot s = Direction(part, text, angle).find(std::max(0.0, wanted));

        if (s.room >= height)
            return label(s, angle);

        if (s.room > wanted) {
            best = s;
            at = angle;
            wanted = s.room * 1.02;
        }
    }

    // Turn it a little for the last bit of room, for instance along the middle of a sharp triangle.
    if (at != 0 || best.room <= 0)
        for (double step = kPi / 24; step > kPi / 400 && best.room > 0; step /= 2)
            for (double angle : {readable(at - step), readable(at + step)}) {
                const Spot s = Direction(part, text, angle).find(best.room * 1.02);

                if (s.room > best.room * 1.02) {
                    best = s;
                    at = angle;
                    break;
                }
            }

    return label(best, at);
}

struct Corners {
    double x[4];
    double y[4];
};

/// The corners of the text box with a margin around it.
Corners corners(const Label& l, TextBox text, double margin) {
    const double hw = (text.width / 2 + margin) * l.height;
    const double hh = (text.height / 2 + margin) * l.height;
    Corners c;
    const double sx[4] = {-1,
        1,
        1,
        -1};
    const double sy[4] = {-1,
        -1,
        1,
        1};

    for (int i = 0; i < 4; i++) {
        c.x[i] = l.x + sx[i] * hw * l.dx - sy[i] * hh * l.dy;
        c.y[i] = l.y + sx[i] * hw * l.dy + sy[i] * hh * l.dx;
    }

    return c;
}

} // namespace

double label_height(const std::vector<LabelPart>& parts) {
    std::vector<double> areas;

    for (const LabelPart& p : parts) {
        double largest = 0;

        for (const std::vector<double>& r : p.rings)
            if (r.size() >= 6)
                largest = std::max(largest, ring_area({static_cast<int>(r.size() / 2), r.data()}));

        if (largest > 0)
            areas.push_back(largest);
    }

    if (areas.empty())
        return 0;

    std::nth_element(areas.begin(), areas.begin() + areas.size() / 2, areas.end());

    return 0.12 * std::sqrt(areas[areas.size() / 2]);
}

Label place_label(
    const LabelPart& part,
    TextBox text,
    double height,
    double min_height
) {
    Bounds box;

    for (const std::vector<double>& r : part.rings)
        for (size_t i = 0; i + 1 < r.size(); i += 2)
            box.add(r[i], r[i + 1]);

    Label label;

    if (!(box.width() > 0) || !(box.height() > 0) || !(height > 0) || !(text.width > 0))
        return label;

    // Coordinates from the corner of the part, so that a part far from the origin gets the same
    // label.
    label = find_label(
        segments(
            part,
            true,
            box.x0,
            box.y0
        ),
        text, height
    );

    if (!part.markings.empty() && label.height < height) {
        // Markings are only avoided while that leaves a useful size.
        const Label over = find_label(
            segments(
                part,
                false,
                box.x0,
                box.y0
            ),
            text, height
        );

        if (label.height < min_height || label.height < over.height / 3)
            label = over;
    }

    label.x += box.x0;
    label.y += box.y0;

    if (label.height > 0 && label.height >= min_height)
        label.state = LabelState::Inside;
    else
        label.state = LabelState::NoRoom;

    return label;
}

Label move_label(
    const Label& label,
    double m00,
    double m01,
    double m10,
    double m11,
    double tx,
    double ty
) {
    Label out = label;
    out.x = m00 * label.x + m01 * label.y + tx;
    out.y = m10 * label.x + m11 * label.y + ty;
    const double dx = m00 * label.dx + m01 * label.dy;
    const double dy = m10 * label.dx + m11 * label.dy;
    const double l = std::hypot(dx, dy);

    if (l > 0) {
        out.dx = dx / l;
        out.dy = dy / l;
        out.height = label.height * l;
    }

    return out; // the box is symmetric, so a mirrored part keeps it in the same place
}

namespace {

/// The places around a part that no other part and no label takes.
class Around {
public:
    Around(
        const std::vector<LabelPart>& placed,
        TextBox text,
        double height,
        const std::vector<Label>& taken,
        const std::vector<TextBox>& taken_boxes
    )
        : placed_(placed),
          boxes_(placed.size()),
          lines_(placed.size()),
          hw_((text.width / 2 + kMargin) * height),
          hh_((text.height / 2 + kMargin) * height) {
        for (size_t i = 0; i < placed.size(); i++)
            for (const std::vector<double>& r : placed[i].rings)
                for (size_t k = 0; k + 1 < r.size(); k += 2)
                    boxes_[i].add(r[k], r[k + 1]);

        for (size_t i = 0; i < taken.size(); i++) {
            const Corners c = corners(taken[i], taken_boxes[i], 0);
            Bounds b;

            for (int k = 0; k < 4; k++)
                b.add(c.x[k], c.y[k]);

            taken_.push_back(b);
        }
    }

    /// Right side first, then further out. False when there is no place.
    bool find(size_t own, double& x, double& y) {
        const Bounds& at = boxes_[own];

        if (!(at.width() >= 0))
            return false;

        for (int away = 0; away < 4; away++) {
            const double rx = at.width() / 2 + hw_ * (1 + 0.5 * away);
            const double ry = at.height() / 2 + hh_ * (1 + 0.5 * away);

            for (int k = 0; k < 16; k++) {
                const double a = (k % 2 ? -1 : 1) * ((k + 1) / 2) * kPi / 8;
                const double c = std::cos(a);
                const double s = std::sin(a);
                // on the rectangle, not on the ellipse in it
                const double scale = 1 / std::max(std::abs(c), std::abs(s));
                x = (at.x0 + at.x1) / 2 + rx * c * scale;
                y = (at.y0 + at.y1) / 2 + ry * s * scale;

                if (free(x, y))
                    return true;
            }
        }

        return false;
    }

private:
    bool free(double x, double y) {
        for (size_t i = 0; i < placed_.size(); i++)
            if (meets(boxes_[i], x, y) && covers(i, x, y))
                return false;

        return std::none_of(taken_.begin(), taken_.end(), [&](const Bounds& b) {
            return meets(b, x, y);
        });
    }

    bool meets(const Bounds& b, double x, double y) const {
        return b.x0 < x + hw_ && b.x1 > x - hw_ && b.y0 < y + hh_ && b.y1 > y - hh_;
    }

    /// Whether a part lies on the text at x, y.
    bool covers(size_t part, double x, double y) {
        if (lines_[part].empty())
            lines_[part] = segments(
                placed_[part],
                false,
                0,
                0
            );

        bool inside = false;

        for (const Segment& s : lines_[part]) {
            const Segment t{(s.ax - x) / hw_, (s.ay - y) / hh_, (s.bx - x) / hw_, (s.by - y) / hh_,
                true};

            if (box_distance(t, 0, 0) < 1)
                return true;

            if ((t.ay > 0) != (t.by > 0) && 0 < (t.bx - t.ax) * -t.ay / (t.by - t.ay) + t.ax)
                inside = !inside;
        }

        return inside;
    }

    const std::vector<LabelPart>& placed_;
    std::vector<Bounds> boxes_;
    std::vector<std::vector<Segment>> lines_; // read when needed
    std::vector<Bounds> taken_;
    double hw_;
    double hh_;
};

} // namespace

Label label_beside(
    const std::vector<LabelPart>& placed,
    size_t own,
    TextBox text,
    double height,
    const std::vector<Label>& taken,
    const std::vector<TextBox>& taken_boxes
) {
    Label label;
    label.height = height;

    if (!(height > 0))
        return label;

    Around around(
        placed,
        text,
        height,
        taken,
        taken_boxes
    );
    double x = 0;
    double y = 0;

    if (!around.find(own, x, y))
        return label;

    label.x = x;
    label.y = y;
    label.state = LabelState::Beside;

    return label;
}

} // namespace on_core
