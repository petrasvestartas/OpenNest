// Cuts stripes into strips: apart where stripes meet, and across where they get too long or bend
// too much. The cuts are chosen all at once for a stripe, so that there are few strips, none of
// them short, and that they do not lie beside the cuts of the stripe next to it.
#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <utility>
#include <vector>

#include "stripe_mesh.h"

namespace on_core::mesh_unrolling {

/// How long strips may be and how far they may bend.
struct StripLimits {
    double width;  // of a stripe
    double length; // longest strip
    double bend;   // its middle line stays between two lines this far apart
};

/// Splits the stripes of a mesh of triangles.
class StripeSplitter {
    struct Port {
        int other;
        int fold;
        int side; // of this triangle
    };

    StripeMesh& stripes_;
    const StripLimits limits_;
    std::vector<std::vector<Port>> ports_; // per triangle
    std::vector<char> folds_;              // per fold: still there
    std::vector<Point3a> cuts_;            // middles of the cuts across stripes
    double cost_ = 0;

public:
    StripeSplitter(StripeMesh& stripes, const StripLimits& limits)
        : stripes_(stripes),
          limits_(limits),
          ports_(stripes.mesh.faces.size()),
          folds_(stripes.folds.size(), 1) {
        std::map<std::pair<int, int>, std::vector<std::pair<int, int>>> sides;
        const std::vector<std::vector<int>>& faces = stripes.mesh.faces;

        for (int f = 0; f < static_cast<int>(faces.size()); f++)
            for (int k = 0; k < 3; k++)
                sides[std::minmax(faces[f][k], faces[f][(k + 1) % 3])].push_back({f, k});

        for (int l = 0; l < static_cast<int>(stripes.folds.size()); l++) {
            const auto& both = sides[stripes.folds[l]];

            if (both.size() != 2) {
                folds_[l] = 0;
                continue;
            }

            ports_[both[0].first].push_back({both[1].first, l, both[0].second});
            ports_[both[1].first].push_back({both[0].first, l, both[1].second});
        }
    }

    /// Cuts, and returns what the strips cost: one for each, and a little more for each fault.
    double run() {
        for (int f = 0; f < static_cast<int>(ports_.size()); f++)
            cut_forks(f);

        std::vector<char> done(ports_.size(), 0);

        for (int f = 0; f < static_cast<int>(ports_.size()); f++)
            if (!done[f])
                cut_across(f, done);

        std::vector<std::pair<int, int>> left;

        for (size_t l = 0; l < folds_.size(); l++)
            if (folds_[l])
                left.push_back(stripes_.folds[l]);

        stripes_.folds = std::move(left);

        return cost_;
    }

private:
    const Point3a& corner(int face, int k) const {
        return stripes_.mesh.points[stripes_.mesh.faces[face][k % 3]];
    }

    Point3a middle(int face) const {
        Point3a sum{0, 0, 0};

        for (int k = 0; k < 3; k++)
            sum = plus(sum, corner(face, k), 1.0 / 3);

        return sum;
    }

    Point3a gate(int face, const Port& port) const {
        return plus(
            plus({0, 0, 0}, corner(face, port.side), 0.5), corner(face, port.side + 1), 0.5
        );
    }

    double area(int face) const {
        return 0.5 *
               length(outer(
                   minus(corner(face, 1), corner(face, 0)), minus(corner(face, 2), corner(face, 0))
               ));
    }

    /// The area behind a port, counted no further than `enough`.
    double area_behind(int face, const Port& port, double enough) const {
        std::vector<std::pair<int, int>> open{{port.other, face}};
        double sum = 0;

        while (!open.empty() && sum < enough) {
            const auto [here, from] = open.back();
            open.pop_back();
            sum += area(here);

            for (const Port& p : ports_[here])
                if (folds_[p.fold] && p.other != from)
                    open.push_back({p.other, here});
        }

        return sum;
    }

    double ear() const {
        return 0.75 * limits_.width * limits_.width;
    }

    /// Where three long arms meet, the two that go on straight stay together.
    void cut_forks(int face) {
        std::vector<Port> arms;

        for (const Port& p : ports_[face])
            if (folds_[p.fold] && area_behind(face, p, ear()) >= ear())
                arms.push_back(p);

        if (arms.size() < 3)
            return;

        size_t off = 0;
        double straightest = 2;

        for (size_t k = 0; k < 3; k++) {
            const Port& a = arms[(k + 1) % 3];
            const Port& b = arms[(k + 2) % 3];
            const double c =
                inner(heading(face, a), heading(face, b)); // -1 = quite straight through

            if (c < straightest) {
                straightest = c;
                off = k;
            }
        }

        folds_[arms[off].fold] = 0;
    }

    /// The way an arm goes on, over some triangles.
    Point3a heading(int face, const Port& port) const {
        const int STEPS = 4;
        int from = face;
        int here = port.other;

        for (int k = 0; k < STEPS; k++) {
            int next = -1;
            double most = 0;

            for (const Port& p : ports_[here])
                if (folds_[p.fold] && p.other != from) {
                    const double behind = area_behind(here, p, ear());

                    if (behind > most) {
                        most = behind;
                        next = p.other;
                    }
                }

            if (next < 0)
                break;

            from = here;
            here = next;
        }

        return unit(minus(middle(here), gate(face, port)));
    }

    /// The longest way through a stripe, as triangles and folds; small ears hang on it.
    void way_through(
        int face,
        std::vector<int>& way,
        std::vector<int>& folds,
        std::vector<char>& done
    ) const {
        std::map<int, std::pair<int, int>> before; // triangle, fold
        int end = face;

        for (int pass = 0; pass < 2; pass++) {
            std::map<int, double> far{{end, 0.0}};
            std::vector<int> open{end};
            before.clear();
            before[end] = {-1, -1};

            for (size_t n = 0; n < open.size(); n++) {
                const int here = open[n];
                done[here] = 1;

                for (const Port& p : ports_[here]) {
                    if (!folds_[p.fold] || before.count(p.other))
                        continue;

                    before[p.other] = {here, p.fold};
                    far[p.other] = far[here] + length(minus(middle(p.other), middle(here)));
                    open.push_back(p.other);
                }
            }

            for (const auto& [f, d] : far)
                if (d > far[end])
                    end = f;
        }

        for (int f = end; f >= 0; f = before[f].first) {
            way.push_back(f);

            if (before[f].second >= 0)
                folds.push_back(before[f].second);
        }
    }

    /// The middles of the folds along a way, laid flat, with the ends of the way.
    std::vector<Point2a> flat_way(
        const std::vector<int>& way, const std::vector<int>& folds
    ) const {
        std::vector<Point2a> out;
        std::array<Point2a, 3> flat;

        for (size_t n = 0; n < way.size(); n++) {
            const int f = way[n];
            int side = 0; // the one to the triangle before

            if (n > 0)
                side = port(f, folds[n - 1]).side;

            const double base = length(minus(corner(f, side + 1), corner(f, side)));
            const Point3a along = unit(minus(corner(f, side + 1), corner(f, side)));
            const Point3a to_tip = minus(corner(f, side + 2), corner(f, side));
            const double u = inner(to_tip, along);
            const double v = std::sqrt(std::max(inner(to_tip, to_tip) - u * u, 0.0));
            Point2a a{0, 0};
            Point2a b{base, 0};

            if (n > 0) {
                const int last = port(way[n - 1], folds[n - 1]).side;
                a = flat[(last + 1) % 3];
                b = flat[last];
            }

            const double x = (b[0] - a[0]) / std::max(base, 1e-300);
            const double y = (b[1] - a[1]) / std::max(base, 1e-300);
            flat[side] = a;
            flat[(side + 1) % 3] = b;
            flat[(side + 2) % 3] = {a[0] + u * x - v * y, a[1] + u * y + v * x};

            if (n == 0)
                out.push_back(centre(flat));

            if (n < folds.size()) {
                const int next = port(f, folds[n]).side;
                const Point2a& p = flat[next];
                const Point2a& q = flat[(next + 1) % 3];
                out.push_back({0.5 * (p[0] + q[0]), 0.5 * (p[1] + q[1])});
            } else
                out.push_back(centre(flat));
        }

        return out;
    }

    static Point2a centre(const std::array<Point2a, 3>& t) {
        return {(t[0][0] + t[1][0] + t[2][0]) / 3, (t[0][1] + t[1][1] + t[2][1]) / 3};
    }

    const Port& port(int face, int fold) const {
        return *std::find_if(ports_[face].begin(), ports_[face].end(), [&](const Port& p) {
            return p.fold == fold;
        });
    }

    /// How far points from `a` to `b` leave the line between both ends, both sides together.
    static double bend(const std::vector<Point2a>& line, size_t a, size_t b) {
        const double size =
            std::max(std::hypot(line[b][0] - line[a][0], line[b][1] - line[a][1]), 1e-300);
        double low = 0;
        double high = 0;

        for (size_t k = a + 1; k < b; k++) {
            const double across = turn(line[a], line[b], line[k]) / size;
            low = std::min(low, across);
            high = std::max(high, across);
        }

        return high - low;
    }

    /// What a cut costs because of those nearby.
    double beside_others(const Point3a& place, size_t others) const {
        const double NEAR = 1.6; // widths
        const double COST = 0.35;
        double most = 0;

        for (size_t k = 0; k < others; k++) {
            const double away = length(minus(cuts_[k], place)) / (NEAR * limits_.width);
            most = std::max(most, COST * (1 - away));
        }

        return most;
    }

    void cut_across(int face, std::vector<char>& done) {
        const double SHORT = 2.5; // widths: shorter strips cost more
        const double EVEN = 0.3;
        std::vector<int> way;
        std::vector<int> folds;
        way_through(
            face,
            way,
            folds,
            done
        );
        const std::vector<Point2a> line = flat_way(way, folds);
        const size_t n = folds.size();
        const size_t others = cuts_.size();
        std::vector<double> at{0};

        for (size_t k = 1; k < line.size(); k++)
            at.push_back(
                at.back() + std::hypot(line[k][0] - line[k - 1][0], line[k][1] - line[k - 1][1])
            );

        // place k + 1 of the line is fold k; the least cost up to each place
        std::vector<double> least(n + 2, std::numeric_limits<double>::infinity());
        std::vector<size_t> from(n + 2, 0);
        least[0] = 0;

        for (size_t b = 1; b < n + 2; b++) {
            const double here =
                b == n + 1
                    ? 0
                    : beside_others(gate(way[b - 1], port(way[b - 1], folds[b - 1])), others);

            for (size_t a = b; a-- > 0;) {
                const double size = at[b] - at[a];

                if (a + 1 < b && size > limits_.length)
                    break;

                const double bent = a + 1 < b ? bend(line, a, b) : 0;

                if (bent > limits_.bend)
                    continue;

                const double spare = std::max(0.0, 1 - size / limits_.length);
                const double lack = std::max(0.0, 1 - size / (SHORT * limits_.width));
                const double cost = least[a] + 1 + here + EVEN * spare * spare + lack +
                                    0.5 * bent / std::max(limits_.bend, 1e-300);

                if (cost < least[b]) {
                    least[b] = cost;
                    from[b] = a;
                }
            }
        }

        cost_ += least[n + 1];

        for (size_t b = from[n + 1]; b > 0; b = from[b]) {
            folds_[folds[b - 1]] = 0;
            cuts_.push_back(gate(way[b - 1], port(way[b - 1], folds[b - 1])));
        }

        cuts_.push_back(middle(way.front()));
        cuts_.push_back(middle(way.back()));
    }
};

} // namespace on_core::mesh_unrolling
