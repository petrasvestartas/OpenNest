// The outlines for the solver: grown or shrunk by the distances, then simplified until the solver,
// which calculates in float32, accepts them.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../../core/geometry/clearance.h"
#include "../../core/geometry/shrink_outline.h"
#include "../../core/job/sheet_layout.h"
#include "clipper2/clipper.h"
#include "job_model.hpp"

namespace opennest_job {

/// Moves a ring.
inline void shift_ring(Ring& r, double dx, double dy) {
    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        r[k] += dx;
        r[k + 1] += dy;
    }
}

/// The float32 bbox minimum the solver subtracts from a ring's float32 coordinates (build_part /
/// the sheet reader use min_f over the float values, not a double minimum cast afterwards).
inline std::pair<float, float> f32_frame(const Ring& r) {
    float fx = std::numeric_limits<float>::max();
    float fy = fx;

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        float x = float(r[k]);
        float y = float(r[k + 1]);

        if (x < fx)
            fx = x;

        if (y < fy)
            fy = y;
    }

    return {fx, fy};
}

/// The solver's edge test, float32 arithmetic included (geometry/primitives.hpp edge_intersection).
inline bool f32_edges_touch(
    float x1,
    float y1,
    float x2,
    float y2,
    float x3,
    float y3,
    float x4,
    float y4
) {
    auto mn = [](float a, float b) {
        if (a < b)
            return a;

        return b;
    };
    auto mx = [](float a, float b) {
        if (a > b)
            return a;

        return b;
    };

    if (mx(mn(x1, x2), mn(x3, x4)) > mn(mx(x1, x2), mx(x3, x4)))
        return false;

    if (mx(mn(y1, y2), mn(y3, y4)) > mn(mx(y1, y2), mx(y3, y4)))
        return false;

    float t_nom = (x2 - x4) * (y4 - y3) - (y2 - y4) * (x4 - x3);
    float t_den = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);
    float u_nom = (x2 - x4) * (y2 - y1) - (y2 - y4) * (x2 - x1);
    float u_den = (x2 - x1) * (y4 - y3) - (y2 - y1) * (x4 - x3);

    if (t_den == 0.0f || u_den == 0.0f)
        return false; // parallel: the solver accepts these

    float t = t_nom / t_den;
    float u = u_nom / u_den;

    return t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f;
}

/// True when the solver would reject the ring: cast to float32 as it reads, subtract the float
/// frame origin (fx, fy), drop consecutive duplicates (clean_ring), then test every pair of
/// non-adjacent edges with the solver's edge test. A swept pair loop keeps this near-linear for
/// long outlines.
inline bool solver_rejects(const Ring& r, float fx, float fy) {
    std::vector<float> x;
    std::vector<float> y;
    x.reserve(r.size() / 2);
    y.reserve(r.size() / 2);

    for (size_t k = 0; k + 1 < r.size(); k += 2) {
        float px = float(r[k]) - fx;
        float py = float(r[k + 1]) - fy;

        if (!x.empty() && x.back() == px && y.back() == py)
            continue;

        x.push_back(px);
        y.push_back(py);
    }

    if (x.size() >= 2 && x.front() == x.back() && y.front() == y.back()) {
        x.pop_back();
        y.pop_back();
    }

    const size_t n = x.size();

    if (n < 3)
        return true;

    std::vector<size_t> order(n);

    for (size_t k = 0; k < n; ++k)
        order[k] = k;

    auto lo = [&](size_t e) {
        return std::min(x[e], x[(e + 1) % n]);
    };
    auto hi = [&](size_t e) {
        return std::max(x[e], x[(e + 1) % n]);
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return lo(a) < lo(b);
    });

    for (size_t ia = 0; ia < n; ++ia) {
        const size_t i = order[ia];
        const size_t i2 = (i + 1) % n;

        for (size_t ib = ia + 1; ib < n && lo(order[ib]) <= hi(i); ++ib) {
            const size_t j = order[ib];
            const size_t j2 = (j + 1) % n;

            if (j == i2 || i == j2)
                continue; // neighbours share a vertex (the solver skips them too)

            if (f32_edges_touch(
                    x[i],
                    y[i],
                    x[i2],
                    y[i2],
                    x[j],
                    y[j],
                    x[j2],
                    y[j2]
                ))
                return true;
        }
    }

    return false;
}

/// A ring on the grid of Clipper2.
inline Clipper2Lib::Path64 to_path64(const Ring& r, double scale) {
    Clipper2Lib::Path64 p;
    p.reserve(r.size() / 2);

    for (size_t k = 0; k + 1 < r.size(); k += 2)
        p.emplace_back(
            int64_t(std::llround(r[k] * scale)), int64_t(std::llround(r[k + 1] * scale))
        );

    return p;
}

/// A ring back from the grid.
inline Ring to_ring(const Clipper2Lib::Path64& q, double scale) {
    Ring c;
    c.reserve(q.size() * 2);

    for (const Clipper2Lib::Point64& pt : q) {
        c.push_back(double(pt.x) / scale);
        c.push_back(double(pt.y) / scale);
    }

    return c;
}

/// Integer grid for Clipper: 1e12 steps across the largest coordinate, so the grid follows the size
/// of the job (a 6 m sheet in metres gets a 1e-11 m grid, in millimetres a 1e-8 mm grid) and stays
/// far inside int64. A fixed grid of 1e-4 units is 0.1 mm in a job drawn in metres and rounds a
/// clearance of 0.1 mm away.
inline double grid_scale(double ext) {
    double scale = 1e12;

    while (scale > 1.0 && ext * scale > 1e12)
        scale /= 10.0;

    return scale;
}

inline double ring_extent(const Ring& r) {
    double ext = 0.0;

    for (double v : r)
        ext = std::max(ext, std::fabs(v));

    return ext;
}

/// Offset a closed ring by `delta` with round joins and simplify the pieces with RDP(eps). The
/// extra `tol + eps` goes to the safe side: outward for an obstacle, inward for a free region.
/// Returns every resulting piece, largest area first (an offset can split a region, or make it
/// vanish).
inline std::vector<Ring> offset_ring(
    const Ring& r,
    double delta,
    bool obstacle,
    double tol,
    double eps
) {
    const double scale = grid_scale(ring_extent(r) + std::fabs(delta) + tol + eps + 1.0);
    Clipper2Lib::ClipperOffset co(2.0, std::max(tol * scale, 1.0)); // arc tolerance in grid units
    // A sheet that grows (margin < spacing / 2) keeps sharp corners. The parts have grown with
    // round ones, so with round corners a part in the corner of the sheet would no longer fit.
    const bool grows = !obstacle && delta > 0.0;
    const double by = (delta + (obstacle ? 1.0 : -1.0) * (tol + eps)) * scale;
    co.AddPaths(
        by < 0 ? on_core::shrinkable(to_path64(r, scale))
               : Clipper2Lib::Paths64{to_path64(r, scale)},
        grows ? Clipper2Lib::JoinType::Miter : Clipper2Lib::JoinType::Round,
        Clipper2Lib::EndType::Polygon
    );
    Clipper2Lib::Paths64 sol;
    co.Execute(by, sol);
    std::vector<Ring> out;

    for (const Clipper2Lib::Path64& q0 : sol) {
        if (q0.size() < 3)
            continue;

        Clipper2Lib::Path64 q =
            Clipper2Lib::TrimCollinear(Clipper2Lib::RamerDouglasPeucker(q0, eps * scale), false);

        if (q.size() < 3)
            continue;

        Ring c = to_ring(q, scale);

        if (ring_has_area(c))
            out.push_back(std::move(c));
    }

    std::sort(out.begin(), out.end(), [](const Ring& a, const Ring& b) {
        return std::fabs(ring_area(a)) > std::fabs(ring_area(b));
    });

    return out;
}

/// The outline of a part or of a cut-out that keeps `delta` around it, or of a part's hole that
/// keeps -delta inside (delta < 0), from the shared core: no corner is closer than that and none
/// more than `eps` further. `round_off` covers the solver's float32 numbers.
inline Ring clearance_outline(
    const Ring& r,
    double delta,
    double eps,
    double round_off
) {
    return on_core::clearance_ring(
        {int(r.size() / 2), r.data()},
        std::fabs(delta) + round_off,
        delta < 0.0,
        eps
    );
}

/// Eps schedule shared by every ring: starts at the sagitta / float floor, doubles on each retry,
/// and never exceeds half the offset distance (or 64 floors when there is no offset).
struct EpsPlan {
    double tol;
    double eps;
    double eps_max;

    EpsPlan(const Ring& r, double delta) {
        tol = std::max(0.002 * std::fabs(delta), 1e-6);
        eps = std::max(tol, (ring_extent(r) + 1.0) * 1e-6);
        eps_max = std::max(0.5 * std::fabs(delta), 64.0 * eps);
    }

    bool grow() {
        if (eps * 2.0 > eps_max)
            return false;

        eps *= 2.0;

        return true;
    }
};

inline bool g_verbose_geometry = std::getenv("OPENNEST_JOB_GEOMETRY_LOG") != nullptr;

/// Offset `r` and make every piece solver-safe. `frame` is the ring whose float32 bbox minimum the
/// solver subtracts (nullptr: each piece's own). Returns "" and the pieces, or the problem.
inline std::string make_safe(
    const Ring& r,
    double delta,
    bool obstacle,
    const Ring* frame,
    const std::string& what,
    std::vector<Ring>& out
) {
    EpsPlan plan(r, delta);
    const double round_off = (ring_extent(r) + 1.0) * 1e-6;

    for (int attempt = 0;; ++attempt) {
        out = offset_ring(
            r,
            delta,
            obstacle,
            plan.tol,
            plan.eps
        );

        // One piece, as nearly always: the shared outline, which has far fewer points. (A hole that
        // shrinks can fall apart.)
        if (out.size() == 1 && delta != 0.0 && obstacle == (delta > 0.0)) {
            Ring few = clearance_outline(
                r,
                delta,
                std::max(plan.eps, on_core::CLEARANCE_SHARE * std::fabs(delta)),
                round_off
            );

            if (ring_has_area(few))
                out[0] = std::move(few);
        }

        bool ok = true;

        for (const Ring& c : out) {
            auto [fx, fy] = f32_frame(frame ? *frame : c);

            if (solver_rejects(c, fx, fy)) {
                ok = false;
                break;
            }
        }

        if (ok) {
            if (attempt && g_verbose_geometry)
                std::cerr << "[opennest_job] " << what.c_str() << ": solver-safe after " << attempt
                          << " retr" << (attempt == 1 ? "y" : "ies") << " (eps "
                          << std::defaultfloat << std::setprecision(4) << plan.eps << ")\n";

            return "";
        }

        if (!plan.grow())
            return what + ": edges keep touching at float32 precision even after simplifying by " +
                   js::number(plan.eps) +
                   "; clean the outline (remove zigzags / duplicate vertices) or increase the clearance";
    }
}

/// Keep-outs of a sheet = bounding rectangle minus the usable pieces. An island of usable sheet
/// enclosed by a cut-out cannot be expressed (a hole inside a keep-out), so it is an error.
inline std::string sheet_keepouts(
    const std::vector<Ring>& usable,
    const Ring& rect,
    const std::string& what,
    std::vector<Ring>& keepouts
) {
    double ext = ring_extent(rect) + 1.0;
    const double scale = grid_scale(ext);
    Clipper2Lib::Clipper64 clip;
    clip.AddSubject({to_path64(rect, scale)});
    Clipper2Lib::Paths64 clips;

    for (const Ring& u : usable)
        clips.push_back(to_path64(u, scale));

    clip.AddClip(clips);
    Clipper2Lib::PolyTree64 tree;
    clip.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, tree);
    keepouts.clear();

    for (const std::unique_ptr<Clipper2Lib::PolyPath64>& child : tree) {
        if (child->Count() > 0)
            return what +
                   ": a piece of usable sheet lies inside a cut-out; split the sheet into separate sheets";

        Clipper2Lib::Path64 q = Clipper2Lib::TrimCollinear(child->Polygon(), false);

        if (q.size() < 3)
            continue;

        Ring c = to_ring(q, scale);

        if (ring_has_area(c))
            keepouts.push_back(std::move(c));
    }

    return "";
}

/// Moves the outline and the holes to the origin.
template <class Shape>
void shift_to_origin(Shape& shape) {
    const BBox b = bbox_of(shape.outer);
    shape.shift_x = b.x0;
    shape.shift_y = b.y0;
    shift_ring(shape.outer, -b.x0, -b.y0);

    for (Ring& h : shape.holes)
        shift_ring(h, -b.x0, -b.y0);
}

/// Grows the part by half the spacing. Returns "" or a problem.
inline std::string prepare_part(PartSpec& p, double half, const std::string& what) {
    if (!ring_has_area(p.outer))
        return what + ".outer has no area";

    shift_to_origin(p);
    std::vector<Ring> pieces;
    const std::string problem = make_safe(
        p.outer,
        half,
        true,
        nullptr,
        what + ".outer",
        pieces
    );

    if (!problem.empty())
        return problem;

    if (pieces.empty())
        return what + ".outer vanished";

    // an outward offset has one outer; a pocket it seals is dropped (solid: safe)
    p.outer = std::move(pieces[0]);
    std::vector<Ring> holes;

    for (size_t h = 0; h < p.holes.size(); ++h) {
        // A hole that cannot be made solver-safe is left out: the solver then treats that area as
        // solid, which only loses a place to nest small parts, never clearance.
        std::vector<Ring> hp;
        const std::string e = make_safe(
            p.holes[h],
            -half,
            false,
            &p.outer,
            what + ".holes[" + std::to_string(h) + "]",
            hp
        );

        if (!e.empty()) {
            std::cerr << "[opennest_job] " << e << " (hole ignored)\n";
            continue;
        }

        // a shrinking hole may split: every piece is a cavity
        for (Ring& piece : hp)
            holes.push_back(std::move(piece));
    }

    p.holes = std::move(holes);

    return "";
}

/// The box around all rings.
inline BBox bbox_of(const std::vector<Ring>& rings) {
    BBox all = bbox_of(rings[0]);

    for (const Ring& ring : rings) {
        const BBox b = bbox_of(ring);
        all.x0 = std::min(all.x0, b.x0);
        all.y0 = std::min(all.y0, b.y0);
        all.x1 = std::max(all.x1, b.x1);
        all.y1 = std::max(all.y1, b.y1);
    }

    return all;
}

inline const char* const SMALL = ": no usable area is left after the margin";

/// The outline shrunk by the margin, as its rectangle and the keep-outs in it. The solver never
/// tests the outline itself, only the keep-outs, so these decide how much it is simplified. Returns
/// "" or a problem; `not_used` is set when nothing is left.
inline std::string usable_area(
    SheetSpec& s,
    const Ring& outline,
    double sheet_d,
    const std::string& what,
    Ring& rect,
    std::vector<Ring>& keepouts
) {
    EpsPlan plan(s.outer, -sheet_d);

    for (;;) {
        const std::vector<Ring> usable = offset_ring(
            outline,
            sheet_d < 0.0 ? 0.0 : -sheet_d,
            false,
            plan.tol,
            plan.eps
        );

        if (usable.empty()) {
            s.not_used = what + SMALL;
            return "";
        }

        const BBox u = bbox_of(usable);
        rect = {u.x0,
            u.y0,
            u.x1,
            u.y0,
            u.x1,
            u.y1,
            u.x0,
            u.y1};
        const std::string problem = sheet_keepouts(
            usable,
            rect,
            what,
            keepouts
        );

        if (!problem.empty())
            return problem;

        const auto [fx, fy] = f32_frame(rect);
        const float x = fx;
        const float y = fy;

        if (std::none_of(keepouts.begin(), keepouts.end(), [&](const Ring& ring) {
                return solver_rejects(ring, x, y);
            }))
            return "";

        if (!plan.grow())
            return what +
                   ".outer: the outline's keep-outs keep touching at float32 precision; simplify the outline";
    }
}

/// Shrinks the sheet and grows its holes by sheet_d; below 0 the other way. Returns "" or a
/// problem.
inline std::string prepare_sheet(SheetSpec& s, double sheet_d, const std::string& what) {
    if (!ring_has_area(s.outer))
        return what + ".outer has no area";

    shift_to_origin(s);
    std::vector<Ring> given{s.outer};
    given.insert(given.end(), s.holes.begin(), s.holes.end());

    if (const int problem = on_core::sheet_problem(given, sheet_d)) {
        s.not_used = what + (problem == 1 ? SMALL : ": a hole cannot be grown by the margin");
        return "";
    }

    // With margin < spacing / 2 the outline has to grow and the holes to shrink, but no part may
    // pass their corners: the core does it.
    const auto widened = [&](const Ring& ring, bool hole) {
        if (sheet_d < 0.0)
            return on_core::sheet_ring({int(ring.size() / 2), ring.data()}, sheet_d, hole);

        return ring;
    };
    Ring rect;
    std::vector<Ring> holes;
    std::string problem = usable_area(
        s,
        widened(s.outer, false),
        sheet_d,
        what,
        rect,
        holes
    );

    if (!problem.empty() || !s.not_used.empty())
        return problem;

    for (size_t h = 0; h < s.holes.size(); ++h) {
        std::vector<Ring> hp;
        problem = make_safe(
            widened(s.holes[h], true),
            std::max(0.0, sheet_d),
            true,
            &rect,
            what + ".holes[" + std::to_string(h) + "]",
            hp
        );

        if (!problem.empty())
            return problem;

        // a grown keep-out has one outer; a pocket it seals stays forbidden (safe)
        if (sheet_d >= 0.0 && hp.size() > 1)
            hp.resize(1);

        for (Ring& piece : hp)
            holes.push_back(std::move(piece));
    }

    s.outer = std::move(rect);
    s.holes = std::move(holes);

    return "";
}

/// Makes the outlines the solver gets; returns "" or what is wrong with the job. Every outline
/// moves to its own corner, because the solver calculates in float32. Parts grow and sheets shrink
/// by the distances, which the solver does not know. Then every outline is simplified until the
/// solver accepts it.
inline std::string prepare_geometry(Job& job) {
    const double half = 0.5 * job.spacing;

    for (size_t k = 0; k < job.parts.size(); ++k) {
        const std::string problem =
            prepare_part(job.parts[k], half, "parts[" + std::to_string(k) + "]");

        if (!problem.empty())
            return problem;
    }

    for (size_t k = 0; k < job.sheets.size(); ++k) {
        const std::string problem =
            prepare_sheet(job.sheets[k], job.margin - half, "sheets[" + std::to_string(k) + "]");

        if (!problem.empty())
            return problem;
    }

    // A sheet that is too small for the margin is left out; without any other the job cannot be
    // solved.
    std::string first;

    for (const SheetSpec& s : job.sheets) {
        if (s.count > 0 && s.not_used.empty())
            return "";

        if (s.count > 0 && first.empty())
            first = s.not_used;
    }

    return first;
}

} // namespace opennest_job
