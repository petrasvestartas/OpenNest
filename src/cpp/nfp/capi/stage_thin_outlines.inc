// NfpOptions::thinOutlines: the search works on outlines with fewer points that are never smaller
// than the part (on_core::reduce_ring); the positions hold for the outlines as given. Notches a
// part of the job can enter stay open.

#include "solve.h"
#include "../../core/clearance.h"
#include "clipper2/clipper.h"

namespace nfp_capi {
using namespace nest;

namespace {

/// True when the reduced ring `few` has closed a notch of `ring` that is at least `enter` wide. A
/// slot no wider than the allowance lies wholly within the allowance, so a reduced outline may
/// bridge it or cut across it. Corners of the drawn ring that end up under the reduced one (a hole:
/// outside it) are buried. A run of buried corners that turns by 60 degrees or more towards the
/// free side is a notch; along a curve such a run turns the other way or hardly at all. The width
/// of the notch is about twice the area the run encloses by the length around it.
bool closesNotch(
    const double* ring,
    int n,
    const std::vector<double>& few,
    bool hole,
    double enter
) {
    using namespace Clipper2Lib;
    double reach = 0;

    for (int k = 0; k < 2 * n; k++)
        reach = std::max(reach, std::fabs(ring[k]));

    if (!(reach > 0))
        return false;

    const double scale = 1e9 / reach;
    const double tol = 8.0;
    Path64 a;
    Path64 b;

    for (int k = 0; k < n; k++)
        a.emplace_back(std::llround(ring[2 * k] * scale), std::llround(ring[2 * k + 1] * scale));

    for (size_t k = 0; k + 1 < few.size(); k += 2)
        b.emplace_back(std::llround(few[k] * scale), std::llround(few[k + 1] * scale));

    if (Area(a) < 0)
        std::reverse(a.begin(), a.end());

    if (Area(b) < 0)
        std::reverse(b.begin(), b.end());

    const int m = static_cast<int>(a.size());

    if (m < 4 || b.size() < 3)
        return false;

    std::vector<char> buried(m, 0);
    int first_kept = -1;

    for (int i = 0; i < m; i++) {
        const PointInPolygonResult where = PointInPolygon(a[i], b);

        if (where != (hole ? PointInPolygonResult::IsOutside : PointInPolygonResult::IsInside)) {
            if (first_kept < 0)
                first_kept = i;

            continue;
        }

        double near = std::numeric_limits<double>::infinity();

        for (size_t e = 0; e < b.size() && near > tol; e++) {
            const Point64& u = b[e];
            const Point64& v = b[(e + 1) % b.size()];
            const double dx = double(v.x - u.x);
            const double dy = double(v.y - u.y);
            const double l2 = dx * dx + dy * dy;
            double t;

            if (l2 > 0)
                t = std::clamp(((a[i].x - u.x) * dx + (a[i].y - u.y) * dy) / l2, 0.0, 1.0);
            else
                t = 0.0;

            near = std::min(near, std::hypot(a[i].x - (u.x + t * dx), a[i].y - (u.y + t * dy)));
        }

        buried[i] = near > tol;

        if (!buried[i] && first_kept < 0)
            first_kept = i;
    }

    if (first_kept < 0)
        return false; // the rings touch nowhere: nothing to tell a notch by

    for (int step = 1; step <= m; step++) {
        const int i = (first_kept + step) % m;

        if (!buried[i] || buried[(i + m - 1) % m])
            continue; // i starts a run

        double turned = 0;
        double area = 0;
        double around = 0;
        const Point64& origin = a[(i + m - 1) % m];
        int j = i;

        for (; buried[j]; j = (j + 1) % m) {
            const Point64& p = a[(j + m - 1) % m];
            const Point64& q = a[j];
            const Point64& r = a[(j + 1) % m];
            const double ux = double(q.x - p.x);
            const double uy = double(q.y - p.y);
            const double vx = double(r.x - q.x);
            const double vy = double(r.y - q.y);
            turned += std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
            area += double(q.x - origin.x) * double(r.y - origin.y) -
                    double(q.y - origin.y) * double(r.x - origin.x);
            around += std::hypot(ux, uy);
        }

        const Point64& last = a[(j + m - 1) % m];
        const Point64& end = a[j];
        around += std::hypot(double(end.x - last.x), double(end.y - last.y)) +
                  std::hypot(double(end.x - origin.x), double(end.y - origin.y));
        // a part's outline runs anticlockwise: its notches turn right
        double towards_free;

        if (hole)
            towards_free = turned;
        else
            towards_free = -turned;

        if (towards_free >= 3.14159265358979323846 / 3.0 && around > 0 &&
            std::fabs(area) / around >= enter * scale)
            return true;
    }

    return false;
}

// The allowance of a part, as a share of the diagonal of its box. Measured on ten jobs of curved
// parts with four seeds: 0.02 % makes the search 3.1 times as fast, 0.05 % 5.0, 0.1 % 6.1, 0.2 %
// 8.0 times; the used length changes by -0.3 to +0.3 % in the mean with none of them, which is
// within the scatter between seeds.
constexpr double kThinAllowanceShare = 0.001;

/// A reduced outline reaches up to the allowance beyond an arc, so a part whose outermost point
/// lies on an arc was wider than drawn and no longer fitted a sheet it fills exactly. Cuts the
/// reduced outline `few` back to the reach of the drawn `ring` in the directions that matter: along
/// both axes at every angle the part may take (`steps`).
void cutToReach(
    std::vector<double>& few,
    const double* ring,
    int n,
    int steps
) {
    if (steps <= 0 || steps > 16)
        steps = 4;

    // every step, every axis
    int turns;

    if (steps % 4 == 0)
        turns = steps;
    else
        turns = (steps % 2 == 0 ? 2 * steps : 4 * steps);

    std::vector<double> next;

    for (int t = 0; t < turns; t++) {
        double dx;
        double dy;

        if (turns % 4 == 0 && t % (turns / 4) == 0) { // the axes themselves: exact
            const int q = t / (turns / 4);

            if (q == 0)
                dx = 1.0;
            else if (q == 2)
                dx = -1.0;
            else
                dx = 0.0;

            if (q == 1)
                dy = 1.0;
            else if (q == 3)
                dy = -1.0;
            else
                dy = 0.0;
        } else {
            dx = std::cos(2 * 3.14159265358979323846 * t / turns);
            dy = std::sin(2 * 3.14159265358979323846 * t / turns);
        }

        double reach = -1e300;
        double most = -1e300;

        for (int k = 0; k < n; k++)
            reach = std::max(reach, dx * ring[2 * k] + dy * ring[2 * k + 1]);

        const size_t m = few.size() / 2;

        for (size_t k = 0; k < m; k++)
            most = std::max(most, dx * few[2 * k] + dy * few[2 * k + 1]);

        if (!(most > reach))
            continue;

        next.clear();

        for (size_t k = 0; k < m; k++) {
            const double px = few[2 * k];
            const double py = few[2 * k + 1];
            const double qx = few[2 * ((k + 1) % m)];
            const double qy = few[2 * ((k + 1) % m) + 1];
            const double a = dx * px + dy * py - reach;
            const double b = dx * qx + dy * qy - reach;

            if (a <= 0) {
                next.push_back(px);
                next.push_back(py);
            }

            if ((a < 0 && b > 0) || (a > 0 && b < 0)) {
                const double s = a / (a - b);
                double x = px + s * (qx - px);
                double y = py + s * (qy - py);

                // on the line itself
                if (dy == 0.0)
                    x = dx * reach;
                else if (dx == 0.0)
                    y = dy * reach;

                next.push_back(x);
                next.push_back(y);
            }
        }

        if (next.size() >= 6)
            few.swap(next);
    }
}

} // namespace

// Returns kStageSkipped when no outline has points to lose: the caller then goes on with the job as
// it is.
int thinOutlinesSolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    std::vector<int> vc;
    std::vector<int> hvc;
    std::vector<double> xy;
    std::vector<double> hxy;
    const double* at = job.part_xy;
    const double* hole_at = job.part_hole_xy;
    const int* hole_size = job.part_hole_vertex_counts;
    bool any = false;
    // Half the least width of the narrowest part: a notch narrower than that takes no part of this
    // job.
    double enter = std::numeric_limits<double>::infinity();
    {
        const double* ring = job.part_xy;

        for (int i = 0; i < job.part_count; ring += 2 * job.part_vertex_counts[i], i++)
            enter = std::min(enter, 0.5 * leastWidth(ring, job.part_vertex_counts[i]));
    }
    // In the searches of exactFit the reduced outline may not reach beyond the outline as drawn, or
    // a part that fills its sheet has no place. Not in the usual search: the cut leaves short flats
    // on round parts, and those draw the parts into rows (18 ellipses: 4 % more length used).
    const bool reach = NFP_HAS_OPTION(options, exactFit) && options->exactFit == 2;
    const auto thin = [&](const double* ring,
                          int n,
                          double allowance,
                          bool hole,
                          std::vector<int>& sizes,
                          std::vector<double>& into,
                          int steps = 0) {
        std::vector<double> few;

        // notches stay: a ring whose reduced form has closed one that a part of the job could enter
        // is reduced with half the allowance, again and again
        for (int halved = 0; n > 8 && allowance > 0.0 && halved < 8; halved++, allowance *= 0.5) {
            few = on_core::reduce_ring(on_core::RingView{n, ring}, allowance, hole);

            if (few.size() < 6 || few.size() >= static_cast<size_t>(2 * n) ||
                !closesNotch(
                    ring,
                    n,
                    few,
                    hole,
                    enter
                ))
                break;

            few.clear();
        }

        if (!hole && reach && few.size() >= 6)
            cutToReach(
                few,
                ring,
                n,
                steps
            );

        if (few.size() < 6 || few.size() >= static_cast<size_t>(2 * n))
            few.assign(ring, ring + 2 * n);
        else
            any = true;

        sizes.push_back(static_cast<int>(few.size() / 2));
        into.insert(into.end(), few.begin(), few.end());
    };

    for (int i = 0; i < job.part_count; i++) {
        const int n = job.part_vertex_counts[i];
        double x0 = 1e300;
        double y0 = 1e300;
        double x1 = -1e300;
        double y1 = -1e300;

        for (int k = 0; k < n; k++) {
            x0 = std::min(x0, at[2 * k]);
            x1 = std::max(x1, at[2 * k]);
            y0 = std::min(y0, at[2 * k + 1]);
            y1 = std::max(y1, at[2 * k + 1]);
        }

        double allowance = kThinAllowanceShare * std::hypot(x1 - x0, y1 - y0);

        if (params->curveTolerance > 0.0)
            allowance = std::min(allowance, params->curveTolerance);

        thin(
            at,
            n,
            allowance,
            false,
            vc,
            xy,
            job.part_rotations && job.part_rotations[i] > 0 ? job.part_rotations[i]
                                                            : params->rotations
        );
        at += 2 * n;

        for (int h = 0; job.part_hole_counts && h < job.part_hole_counts[i]; h++) {
            const int m = *hole_size++;
            thin(
                hole_at,
                m,
                allowance,
                true,
                hvc,
                hxy
            );
            hole_at += 2 * m;
        }
    }

    if (!any)
        return kStageSkipped;

    NfpOptions inner = fullOptions(options);
    inner.thinOutlines = 0;

    return solve(
        job.withParts(
            job.part_count,
            vc.data(),
            xy.data(),
            job.part_quantities,
            job.part_rotations,
            job.part_hole_counts,
            job.part_hole_counts ? hvc.data() : nullptr,
            job.part_hole_counts ? hxy.data() : nullptr
        ),
        params,
        &inner,
        out
    );
}

} // namespace nfp_capi
