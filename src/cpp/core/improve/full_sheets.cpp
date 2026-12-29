#include "full_sheets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>

#include "clipper2/clipper.h"
#include "../geometry/ring_math.h"

namespace on_core {
namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double SAME_ANGLE = 1e-6;
// Parts placed before the search begins again, more with over 30 parts. Of 100 to 6000 the best on
// 150 jobs.
constexpr int TRY_STEPS = 300;
constexpr int LONG_TRY_EVERY = 8; // some jobs need a longer try
constexpr double LONG_TRY = 8;    // times as long
constexpr double CHANCE =
    2; // beside the value of a place; with 1 many tries begin with the same wrong parts
constexpr double STEP_WORK = 3000; // of the free room after a part, in edge pairs of about 3 ns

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
    return std::hypot(a.x, a.y);
}

double turn_between(Vec a, Vec b) {
    return std::atan2(cross(a, b), dot(a, b));
}

using Ring = std::vector<Vec>;
using Rings = std::vector<Ring>;

/// Axis-parallel box, empty at the start.
struct Box {
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    void add(Vec p) {
        x0 = std::min(x0, p.x), y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x), y1 = std::max(y1, p.y);
    }

    /// Do both share more than `depth` of their width and height? Below 0: do they come that close?
    bool meets(const Box& o, double depth) const {
        return x0 < o.x1 - depth && o.x0 < x1 - depth && y0 < o.y1 - depth && o.y0 < y1 - depth;
    }
};

double signed_area(const Ring& r) {
    double sum = 0;

    for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
        sum += cross(r[j], r[i]);

    return 0.5 * sum;
}

/// True when a point lies in the material of the rings.
bool inside(const Rings& rings, Vec p) {
    bool in = false;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            if ((r[i].y > p.y) != (r[j].y > p.y) &&
                p.x < (r[j].x - r[i].x) * (p.y - r[i].y) / (r[j].y - r[i].y) + r[i].x)
                in = !in;

    return in;
}

/// Distance from a point to the nearest ring.
double distance(const Rings& rings, Vec p) {
    double least = 1e300;

    for (const Ring& r : rings)
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            least = std::min(
                least, dist_to_segment(
                           p.x,
                           p.y,
                           r[j].x,
                           r[j].y,
                           r[i].x,
                           r[i].y
                       )
            );

    return least;
}

/// Without points that lie on one another or in the middle of an edge.
void drop_idle_points(Ring& r, double near) {
    for (size_t i = 0, still = 0; r.size() > 3 && still < r.size();) {
        const size_t n = r.size();
        i %= n;
        const Vec in = r[i] - r[(i + n - 1) % n];
        const Vec out = r[(i + 1) % n] - r[i];
        const bool idle =
            length(out) < near || std::fabs(cross(in, out)) < 1e-9 * length(in) * length(out);

        if (idle)
            r.erase(r.begin() + static_cast<long>(i));

        if (idle)
            still = 0;
        else
            still = still + 1;

        i += !idle;
    }
}

/// Rounded corners made sharp: a short edge between two corners that turn to the side `way` goes,
/// and the edges beside it are extended until they meet.
void sharpen(Ring& r, int way, double shortest) {
    for (size_t i = 0, still = 0; r.size() > 3 && still < r.size();) {
        const size_t n = r.size();
        i %= n;
        const size_t next = (i + 1) % n;
        const Vec in = r[i] - r[(i + n - 1) % n];
        const Vec edge = r[next] - r[i];
        const Vec out = r[(next + 1) % n] - r[next];
        const double first = way * turn_between(in, edge);
        const double second = way * turn_between(edge, out);
        const bool goes =
            length(edge) < shortest && first > 0 && second > 0 && first + second < PI - 0.05;

        if (goes) {
            r[i] = r[i] + in * (cross(edge, out) / cross(in, out));
            r.erase(r.begin() + static_cast<long>(next));
        }

        if (goes)
            still = 0;
        else
            still = still + 1;

        i += !goes;
    }
}

/// Every edge moved outward by the same distance.
Ring grown(const Ring& r, double by) {
    Ring out;

    for (size_t i = 0, n = r.size(); i < n; i++) {
        const Vec in = r[i] - r[(i + n - 1) % n];
        const Vec next = r[(i + 1) % n] - r[i];
        const Vec a = in * (1 / length(in));
        const Vec b = next * (1 / length(next));
        out.push_back(r[i] + (a - b) * (by / cross(a, b)));
    }

    return out;
}

/// A part with its corner angles and edge lengths.
struct Shape {
    Ring ring;                 // material on the left
    std::vector<double> angle; // inside at a corner; length from it to the next one
    std::vector<double> edge;
    double area = 0;
    int rotations = 0;
};

/// A placed copy.
struct Pose {
    int group = 0;
    double angle = 0;
    Vec at;
    Rings outline;
    Box box;
};

struct Choice {
    std::shared_ptr<const Pose> pose;
    double value = 0;
};

/// A corner of the free room, which lies on the left of both edges, and the ways to lay a part into
/// it.
struct Corner {
    Vec point; // directions of the edges
    Vec in;
    Vec out;
    double in_length = 0;
    double out_length = 0;
    double angle = 0;
    bool in_ends = false; // another such corner is at the other end: nothing can pass it
    bool out_ends = false;
    std::vector<Choice> choices;
};

/// Fills sheets without waste where the parts fit together edge to edge.
class FullSheets {
public:
    FullSheets(const TidySheet& sheet, const FullSheetsSettings& settings)
        : settings_(settings), random_(static_cast<std::uint64_t>(settings.seed)) {
        Box box;

        for (size_t k = 0; k < sheet.rings[0].size(); k += 2)
            box.add({sheet.rings[0][k], sheet.rings[0][k + 1]});

        size_ = std::max(box.x1 - box.x0, box.y1 - box.y0);
        depth_ = 1e-7 * size_;
        seam_ = 1e-6 * size_;
    }

    /// Reads the outlines. False: these copies do not have the area of so many sheets.
    bool read(
        const std::vector<TidyGroup>& groups,
        const TidySheet& sheet,
        const std::vector<TidyCopy>& copies,
        int sheets
    ) {
        // Which short edges are a rounded corner and which are drawn? With the right answer the
        // areas agree.
        for (double rounded : {0.02,
                 0.005,
                 0.002,
                 0.0}) {
            sheet_.clear();

            for (size_t k = 0; k < sheet.rings.size(); k++)
                sheet_.push_back(sharp_ring(
                    sheet.rings[k],
                    k == 0,
                    -1,
                    rounded * size_
                ));

            shapes_.clear();

            for (const TidyGroup& g : groups)
                shapes_.push_back(shape(
                    sharp_ring(
                        g.rings[0],
                        true,
                        1,
                        rounded * size_
                    ),
                    g.rotations
                ));

            double rest = 0;
            double around = 0;

            for (const Ring& r : sheet_)
                rest += sheets * signed_area(r);

            for (const TidyCopy& c : copies) {
                rest -= shapes_[c.group].area;

                for (double e : shapes_[c.group].edge)
                    around += e;
            }

            if (std::fabs(rest) > seam_ * around)
                continue;

            // clearance_ring stays a millionth of the spacing below it. Those gaps add up, and the
            // outline of the free room gets steps.
            for (Shape& s : shapes_)
                s = shape(grown(s.ring, rest / around), s.rotations);

            return true;
        }

        return false;
    }

    /// Searches again and again until every sheet is filled or the work is used up.
    bool run(std::vector<TidyCopy>& copies, int sheets) {
        std::vector<int> waiting(shapes_.size(), 0);

        for (const TidyCopy& c : copies)
            waiting[c.group]++;

        copies_ = copies.size();

        for (int tries = 1;; tries++) {
            waiting_ = waiting;
            placed_.clear();
            sheet_number_ = -1;
            const double steps = std::max<double>(TRY_STEPS, 10.0 * static_cast<double>(copies_));
            steps_left_ = static_cast<int>(steps * (tries % LONG_TRY_EVERY ? 1 : LONG_TRY));

            if (fill({}, {}, sheets))
                break;

            if (steps_left_ > 0 || out())
                return false; // every way was tried, or the search has to end
        }

        copies = placed_;

        return true;
    }

    double work() const {
        return work_;
    }

private:
    /// A ring with straight stretches joined and the wanted direction.
    Ring sharp_ring(
        const std::vector<double>& xy,
        bool outer,
        int way,
        double rounded
    ) const {
        Ring r;

        for (size_t k = 0; k + 1 < xy.size(); k += 2)
            r.push_back({xy[k], xy[k + 1]});

        if ((signed_area(r) > 0) != outer)
            std::reverse(r.begin(), r.end());

        drop_idle_points(r, seam_);
        sharpen(r, way, rounded);

        return r;
    }

    /// The angles and lengths of a ring.
    static Shape shape(Ring ring, int rotations) {
        Shape s;
        s.ring = std::move(ring);
        s.area = signed_area(s.ring);
        s.rotations = rotations;
        const size_t n = s.ring.size();

        for (size_t i = 0; i < n; i++) {
            const Vec in = s.ring[i] - s.ring[(i + n - 1) % n];
            const Vec out = s.ring[(i + 1) % n] - s.ring[i];
            s.angle.push_back(PI - turn_between(in, out));
            s.edge.push_back(length(out));
        }

        return s;
    }

    bool out() {
        if (work_ > settings_.work || (settings_.stopped && settings_.stopped()))
            return true;

        const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - started_;

        return settings_.seconds > 0 && spent.count() > settings_.seconds;
    }

    /// Lays parts into the free room, and into further sheets, until none waits. `before`: the
    /// corners one part earlier.
    bool fill(Rings room, const std::vector<Corner>& before, int sheets) {
        if (placed_.size() == copies_)
            return true;

        if (--steps_left_ <= 0 || out())
            return false;

        if (room.empty()) {
            if (sheets-- == 0)
                return false;

            sheet_number_++;
            room = sheet_;
        }

        const int number = sheet_number_;

        if (!room_for_smallest(room))
            return false;

        std::vector<Corner> corners = corners_of(room);
        const Corner* next = nullptr;
        double fewest = 1e300;

        for (Corner& c : corners) {
            find_choices(room, before, c);

            if (c.choices.empty())
                return false;

            const double ways = open_ways(c);

            if (ways < fewest)
                fewest = ways, next = &c;
        }

        if (!next)
            return false;

        std::vector<Choice> choices = next->choices;

        for (Choice& c : choices)
            c.value += CHANCE * static_cast<double>(random_() >> 11) * 0x1p-53;

        std::stable_sort(choices.begin(), choices.end(), [](const Choice& a, const Choice& b) {
            return a.value > b.value;
        });

        for (const Choice& c : choices) {
            const Pose& p = *c.pose;
            waiting_[p.group]--;
            placed_.push_back(
                {p.group,
                    number,
                    false,
                    p.angle,
                    p.at.x,
                    p.at.y}
            );
            last_ = c.pose;

            if (fill(without(room, p), corners, sheets))
                return true;

            waiting_[p.group]++;
            placed_.pop_back();
            sheet_number_ = number;

            if (steps_left_ <= 0)
                return false;
        }

        return false;
    }

    /// True when a free region can still take the smallest waiting part.
    bool room_for_smallest(const Rings& room) const {
        double smallest = 1e300;

        for (size_t g = 0; g < shapes_.size(); g++)
            if (waiting_[g] > 0)
                smallest = std::min(smallest, shapes_[g].area);

        return std::none_of(room.begin(), room.end(), [&](const Ring& r) {
            const double area = signed_area(r);
            return area > 0 && area < smallest * (1 - 1e-6);
        });
    }

    /// The corners of the free room, the narrowest first.
    static std::vector<Corner> corners_of(const Rings& room) {
        std::vector<Corner> corners;

        for (const Ring& r : room) {
            const size_t n = r.size();
            const auto turn_at = [&](size_t i) {
                return turn_between(r[i % n] - r[(i + n - 1) % n], r[(i + 1) % n] - r[i % n]);
            };

            for (size_t i = 0; i < n; i++) {
                constexpr double STRAIGHT = 1e-4;
                const double turn = turn_at(i);

                if (turn < STRAIGHT)
                    continue;

                Corner c;
                c.point = r[i];
                const Vec in = r[i] - r[(i + n - 1) % n];
                const Vec out = r[(i + 1) % n] - r[i];
                c.in_length = length(in), c.out_length = length(out);
                c.in = in * (1 / c.in_length), c.out = out * (1 / c.out_length);
                c.angle = PI - turn;
                c.in_ends = turn_at(i + n - 1) > STRAIGHT, c.out_ends = turn_at(i + 1) > STRAIGHT;
                corners.push_back(std::move(c));
            }
        }

        return corners;
    }

    /// The number of choices, where one that is much better than the others counts nearly alone.
    static double open_ways(const Corner& c) {
        double best = -1e300;
        double sum = 0;

        for (const Choice& k : c.choices)
            best = std::max(best, k.value);

        for (const Choice& k : c.choices)
            sum += std::exp(k.value - best);

        return sum;
    }

    /// A corner that was there before the last part has the same choices, without those that the
    /// part hits.
    void find_choices(const Rings& room, const std::vector<Corner>& before, Corner& c) {
        const auto known = std::find_if(before.begin(), before.end(), [&](const Corner& b) {
            return length(b.point - c.point) < depth_ &&
                   std::fabs(b.angle - c.angle) < SAME_ANGLE && dot(b.out, c.out) > 1 - 1e-7;
        });

        if (known == before.end())
            return new_choices(room, c);

        for (const Choice& k : known->choices) {
            if (waiting_[k.pose->group] == 0)
                continue;

            const bool beside = k.pose->box.meets(last_->box, -seam_);
            const bool over = k.pose->box.meets(last_->box, depth_);

            if (over && !fits(room, *k.pose))
                continue;

            c.choices.push_back(beside ? Choice{k.pose, value(room, *k.pose)} : k);
        }
    }

    /// Collects the parts and turns that fit into a corner.
    void new_choices(const Rings& room, Corner& c) {
        double shortest = 1e300; // edge that waits: what is left of an edge has to have room for it

        for (size_t g = 0; g < shapes_.size(); g++)
            if (waiting_[g] > 0)
                for (double e : shapes_[g].edge)
                    shortest = std::min(shortest, e);

        const auto fills = [&](double edge, double all) {
            return std::fabs(all - edge) < seam_ || all - edge > shortest - seam_;
        };

        for (size_t g = 0; g < shapes_.size(); g++) {
            if (waiting_[g] == 0)
                continue;

            const Shape& s = shapes_[g];

            for (size_t i = 0, n = s.ring.size(); i < n; i++) {
                work_ += 2;

                if (s.angle[i] > c.angle + SAME_ANGLE ||
                    (c.out_ends && !fills(s.edge[i], c.out_length)))
                    continue;

                const bool whole = s.angle[i] > c.angle - SAME_ANGLE;

                if (whole && c.in_ends && !fills(s.edge[(i + n - 1) % n], c.in_length))
                    continue;

                double angle;

                if (!allowed_angle(
                        s,
                        s.ring[(i + 1) % n] - s.ring[i],
                        c.out,
                        angle
                    ))
                    continue;

                const std::shared_ptr<const Pose> pose = std::make_shared<const Pose>(pose_at(
                    static_cast<int>(g),
                    angle,
                    i,
                    c.point
                ));
                const auto same = [&](const Choice& k) {
                    return k.pose->group == pose->group && same_outline(*k.pose, *pose);
                };

                if (std::any_of(c.choices.begin(), c.choices.end(), same) || !fits(room, *pose))
                    continue;

                c.choices.push_back({pose, value(room, *pose)});
            }
        }
    }

    /// The angle that turns `edge` into the direction `along`.
    static bool allowed_angle(
        const Shape& s,
        Vec edge,
        Vec along,
        double& angle
    ) {
        angle = turn_between(edge, along);

        if (s.rotations <= 0)
            return true;

        const double step = 2 * PI / s.rotations;
        const double k = std::round(angle / step);

        if (std::fabs(angle - k * step) > SAME_ANGLE)
            return false;

        angle = k * step;

        return true;
    }

    /// The shape with its corner `i` on `point`.
    Pose pose_at(
        int group,
        double angle,
        size_t i,
        Vec point
    ) const {
        const double c = std::cos(angle);
        const double s = std::sin(angle);
        const auto turned = [&](Vec v) {
            return Vec{c * v.x - s * v.y, s * v.x + c * v.y};
        };
        const Ring& ring = shapes_[group].ring;
        Pose p{group,
            std::remainder(angle, 2 * PI),
            point - turned(ring[i]), {{}}, {}};

        for (Vec v : ring) {
            p.outline[0].push_back(turned(v) + p.at);
            p.box.add(p.outline[0].back());
        }

        return p;
    }

    /// Of a rectangle two corners give the same place.
    bool same_outline(const Pose& a, const Pose& b) const {
        const Ring& ring = b.outline[0];
        return std::all_of(a.outline[0].begin(), a.outline[0].end(), [&](Vec v) {
            return std::any_of(ring.begin(), ring.end(), [&](Vec w) {
                return length(v - w) < depth_;
            });
        });
    }

    bool deep_inside(const Rings& rings, Vec p) const {
        return inside(rings, p) && distance(rings, p) > depth_;
    }

    bool deep_outside(const Rings& rings, Vec p) const {
        return !inside(rings, p) && distance(rings, p) > depth_;
    }

    /// Does the part lie in the free room? Deeper than depth_ it may not leave it anywhere.
    bool fits(const Rings& room, const Pose& p) {
        const Ring& ring = p.outline[0];

        for (const Ring& r : room)
            work_ += static_cast<double>(2 * ring.size() * r.size());

        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
            if (deep_outside(room, ring[i]) || deep_outside(room, (ring[i] + ring[j]) * 0.5))
                return false;

        for (const Ring& r : room)
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                Box edge;
                edge.add(r[i]), edge.add(r[j]);

                if (!near(edge, p.box))
                    continue;

                if (deep_inside(p.outline, r[i]) || deep_inside(p.outline, (r[i] + r[j]) * 0.5))
                    return false;

                for (size_t k = 0, l = ring.size() - 1; k < ring.size(); l = k++)
                    if (crossing(
                            r[j],
                            r[i],
                            ring[l],
                            ring[k]
                        ))
                        return false;
            }

        return true;
    }

    bool near(const Box& edge, const Box& box) const {
        return edge.x1 > box.x0 + depth_ && edge.x0 < box.x1 - depth_ &&
               edge.y1 > box.y0 + depth_ && edge.y0 < box.y1 - depth_;
    }

    /// Has each of the two edges its ends on both sides of the other one, further than depth_ from
    /// it?
    bool crossing(
        Vec a,
        Vec b,
        Vec c,
        Vec d
    ) const {
        const auto parted = [&](Vec from,
                                Vec to,
                                Vec p,
                                Vec q) {
            const Vec along = to - from;
            const double least = depth_ * length(along);
            const double u = cross(along, p - from);
            const double v = cross(along, q - from);

            return (u > least && v < -least) || (u < -least && v > least);
        };
        return parted(
                   a,
                   b,
                   c,
                   d
               ) &&
               parted(
                   c,
                   d,
                   a,
                   b
               );
    }

    /// What speaks for a place: corners that meet, which chance seldom brings about, the share of
    /// the outline that touches, and a large part, because later there is no room for it. The
    /// weights are the best of a few on 150 jobs.
    double value(const Rings& room, const Pose& p) const {
        const Ring& ring = p.outline[0];
        double touching = 0;
        double around = 0;
        int meeting = 0;

        for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            const double edge = length(ring[i] - ring[j]);
            const Vec along = (ring[i] - ring[j]) * (1 / edge);
            around += edge;

            for (const Ring& r : room)
                for (size_t k = 0, l = r.size() - 1; k < r.size(); l = k++) {
                    meeting += length(r[k] - ring[i]) < seam_;
                    const Vec other = r[k] - r[l];

                    if (std::fabs(cross(r[l] - ring[j], along)) > seam_ ||
                        dot(other, along) < (1 - SAME_ANGLE) * length(other))
                        continue;

                    touching += std::max(
                        0.0, std::min(edge, dot(r[k] - ring[j], along)) -
                                 std::max(0.0, dot(r[l] - ring[j], along))
                    );
                }
        }

        return meeting + 2 * touching / around + 3 * std::sqrt(shapes_[p.group].area) / size_;
    }

    /// The free room beside the part. Gaps narrower than a seam close.
    Rings without(const Rings& room, const Pose& p) {
        using namespace Clipper2Lib;
        const double scale = 1e10 / size_;
        const double close = 0.5 * seam_ * scale;
        const auto paths = [&](const Rings& rings) {
            Paths64 out;

            for (const Ring& r : rings) {
                out.emplace_back();

                for (Vec v : r)
                    out.back().emplace_back(std::llround(v.x * scale), std::llround(v.y * scale));
            }

            return out;
        };
        work_ += STEP_WORK;
        Paths64 left = Difference(paths(room), paths(p.outline), FillRule::NonZero);

        for (double by : {-close, close})
            left = InflatePaths(
                left,
                by,
                JoinType::Miter,
                EndType::Polygon,
                1000
            );

        Rings out;

        for (const Path64& path : SimplifyPaths(left, 0.02 * close, true)) {
            Ring r;

            for (const Point64& q : path)
                r.push_back({static_cast<double>(q.x) / scale, static_cast<double>(q.y) / scale});

            if (r.size() >= 3 && std::fabs(signed_area(r)) > seam_ * size_)
                out.push_back(std::move(r));
        }

        return out;
    }

    const FullSheetsSettings& settings_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    std::mt19937_64 random_;
    double size_ = 1;
    double depth_ = 0; // two outlines may lie so far over one another: rounding
    double seam_ = 0;  // a gap this narrow counts as closed
    Rings sheet_;
    std::vector<Shape> shapes_;
    size_t copies_ = 0;
    std::vector<int> waiting_; // copies, per group
    std::vector<TidyCopy> placed_;
    std::shared_ptr<const Pose> last_;
    int sheet_number_ = -1; // of the sheet that is filled; of this try
    int steps_left_ = 0;
    double work_ = 0;
};

} // namespace

bool full_sheets(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    int sheets,
    std::vector<TidyCopy>& copies,
    const FullSheetsSettings& settings,
    double& work
) {
    // a hole in a part would be a further sheet
    if (std::any_of(groups.begin(), groups.end(), [](const TidyGroup& g) {
            return g.rings.size() != 1;
        }))
        return false;

    FullSheets search(sheet, settings);
    const bool found = search.read(
                           groups,
                           sheet,
                           copies,
                           sheets
                       ) &&
                       search.run(copies, sheets);
    work += search.work();

    return found;
}

} // namespace on_core
