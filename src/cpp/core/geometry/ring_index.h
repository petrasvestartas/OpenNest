#pragma once
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "ring_math.h"

namespace on_core {

/// Answers the same as dist_to_ring and inside_ring, to the last bit, for many points on one ring.
/// Runs of consecutive segments share a bounding box, and runs that cannot matter are skipped. The
/// segment that was nearest last time is looked at first: the probes of a curve follow each other,
/// so it is nearly always close to the best one.
class RingIndex {
public:
    explicit RingIndex(RingView r) : ring_(r) {
        const int size = std::max(8, static_cast<int>(std::sqrt(0.5 * r.n)));
        double largest = 0.0;

        for (int i = 0; i < 2 * r.n; i++)
            largest = std::max(largest, std::fabs(r.xy[i]));

        // dist_to_segment rounds the nearest point, which may then lie this far outside the box.
        slack_ = 8 * std::numeric_limits<double>::epsilon() * largest;

        for (int first = 0; first < r.n; first += size) {
            Run run{first,
                std::min(r.n, first + size),
                kMax,
                kMax,
                -kMax,
                -kMax};

            for (int i = first - 1; i < run.end;
                i++) { // segment i goes from vertex i - 1 to vertex i
                int k;

                if (i < 0)
                    k = r.n - 1;
                else
                    k = i;

                run.x0 = std::min(run.x0, r.x(k));
                run.x1 = std::max(run.x1, r.x(k));
                run.y0 = std::min(run.y0, r.y(k));
                run.y1 = std::max(run.y1, r.y(k));
            }

            runs_.push_back(run);
        }
    }

    /// Distance to the ring; edge_len: length of the nearest edge.
    double distance(double px, double py, double& edge_len) {
        int at = nearest_;
        double best = segment_distance(at, px, py);

        for (const Run& run : runs_) {
            const double dx = std::max({0.0, run.x0 - slack_ - px, px - run.x1 - slack_});
            const double dy = std::max({0.0, run.y0 - slack_ - py, py - run.y1 - slack_});

            if ((dx * dx + dy * dy) * (1 - 1e-14) > best * best)
                continue;

            for (int i = run.first; i < run.end; i++) {
                const double d = segment_distance(i, px, py);

                // the first of equals, as in dist_to_ring
                if (d < best || (d == best && i < at)) {
                    best = d;
                    at = i;
                }
            }
        }

        nearest_ = at;

        // the curve gave no usable point
        if (!(best < kMax)) {
            edge_len = 0.0;
            return 0.0;
        }

        const int from = before(at);
        const double ex = ring_.x(at) - ring_.x(from);
        const double ey = ring_.y(at) - ring_.y(from);
        edge_len = std::sqrt(ex * ex + ey * ey);

        return best;
    }

    /// True when the point lies inside the ring.
    bool inside(double px, double py) const {
        bool in = false;

        for (const Run& run : runs_) {
            if (run.y0 > py || run.y1 <= py)
                continue; // no segment of the run crosses the height of the point

            for (int i = run.first; i < run.end; i++) {
                const int j = before(i);

                if ((ring_.y(i) > py) != (ring_.y(j) > py) &&
                    px < (ring_.x(j) - ring_.x(i)) * (py - ring_.y(i)) / (ring_.y(j) - ring_.y(i)) +
                             ring_.x(i))
                    in = !in;
            }
        }

        return in;
    }

private:
    static constexpr double kMax = std::numeric_limits<double>::max();

    /// Neighbouring segments with the box around them.
    struct Run {
        int first;
        int end;
        double x0;
        double y0;
        double x1;
        double y1;
    };

    int before(int i) const {
        if (i == 0)
            return ring_.n - 1;

        return i - 1;
    }

    /// Distance from a point to the segment that ends at point i.
    double segment_distance(int i, double px, double py) const {
        const int j = before(i);
        return dist_to_segment(
            px,
            py,
            ring_.x(j),
            ring_.y(j),
            ring_.x(i),
            ring_.y(i)
        );
    }

    RingView ring_;
    std::vector<Run> runs_;
    double slack_ = 0.0;
    int nearest_ = 0;
};

} // namespace on_core
