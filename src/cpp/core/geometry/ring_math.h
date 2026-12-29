#pragma once
#include <cstdint>
#include <functional>
#include <vector>

// Ring helpers behind the nesting outlines. Rings are interleaved x,y without a closing duplicate.
namespace on_core {

/// A ring as numbers x, y, not copied.
struct RingView {
    int n = 0;
    const double* xy = nullptr;

    double x(int i) const {
        return xy[2 * i];
    }

    double y(int i) const {
        return xy[2 * i + 1];
    }
};

/// Signed area, positive when counter-clockwise.
double ring_area(RingView r);

/// The convex hull seen from above, as numbers of the points.
std::vector<int> convex_hull(int n, const double* xyz);

/// Distance from a point to a segment.
double dist_to_segment(
    double px,
    double py,
    double ax,
    double ay,
    double bx,
    double by
);

/// Distance from a point to a ring; edge_len: length of the nearest edge.
double dist_to_ring(
    RingView r,
    double px,
    double py,
    double& edge_len
);

/// True when the point lies inside the ring.
bool inside_ring(RingView r, double px, double py);

/// Step of the grid on which a ring is offset, 0 for an unusable ring.
double offset_grid_step(RingView r, double distance);

/// Deviation allowed for round corners of an offset.
double round_sagitta_target(double distance, double units_per_mm);

/// The ring grown or shrunk by a distance, with round corners.
std::vector<double> offset_ring(
    RingView r,
    double distance,
    bool shrink,
    double round_sagitta
);

/// A ring of a sheet for parts that are already grown by half the spacing: distance = margin -
/// spacing / 2. From 0 on it is offset_ring; below 0 an outline grows and a hole shrinks, but
/// nowhere so far that a part can pass the margin.
std::vector<double> sheet_ring(RingView r, double distance, bool hole);

/// sheet_ring for a solve. The grid of offset_ring takes up to 1e-5 from a sheet of 1000, more than
/// parts that fill it exactly give way (clearance_ring), so here the grid is finer and the result
/// never smaller than asked.
std::vector<double> margin_ring(RingView r, double distance, bool hole);

/// Fewer points by Ramer-Douglas-Peucker; locked points stay.
std::vector<int> rdp_ring(RingView r, double eps, const unsigned char* locked);

/// The deviation allowed for a segment, from its size and that of the ring.
double sagitta_budget(
    double seg_diag,
    double ring_diag,
    double seg_fraction,
    double ring_fraction,
    double tol
);

/// Number of chords for a turn.
int divisions_for_turn(double turn_angle, double step_angle, int cap);

/// Curve callbacks throw CurveAborted when the caller's evaluation failed.
struct CurveAborted {
};

using CurvePoint = std::function<void(double t, double& x, double& y)>;
using CurveDivide = std::function<std::vector<double>(int n)>;

/// The largest distance between the curve and its chords.
double worst_sagitta(
    const CurvePoint& at,
    const std::vector<double>& ts,
    double t_end,
    int probes
);

/// Number of chords for which the deviation stays within the tolerance.
int divisions_for_sagitta(
    const CurvePoint& at,
    const CurveDivide& divide,
    int n0,
    int cap,
    double dev_tol,
    double t_end,
    int probes
);

/// How far the curve lies outside its polygon at most, or inside for a hole.
double max_escape(
    RingView r,
    const CurvePoint& at,
    const std::vector<double>& seeds,
    bool outside,
    int probes_per_chord,
    int budget,
    int& probes
);

} // namespace on_core
