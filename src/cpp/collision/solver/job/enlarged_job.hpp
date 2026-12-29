// Jobs drawn in small units are solved enlarged.
//
// The solver works in single precision with slacks of fixed length (PACKER_SLACK 0.001, the floor
// of bounds_tol 0.002): right for millimetres, but on a sheet of 1.8 x 1.25 (metres) or 70 x 49
// (inches) they let parts lie up to 8e-4 of the sheet off its edge. Such a job is enlarged by
// on_core::enlargement, the rule of the other engines, and the positions are divided again: a job
// in metres is solved as the same job in millimetres. Jobs whose sheets are 100 units or longer are
// untouched.
#pragma once
#include "solve_job.hpp"
#include "../../../core/geometry/unit_scale.h"

namespace nest_physics {

/// The longest side of all sheets.
inline double longest_side(const NestInput& in) {
    double side = 0.0;
    const double* at = in.sheet_xy;

    for (int s = 0; s < in.sheet_count; ++s) {
        double x0 = 1e300;
        double y0 = 1e300;
        double x1 = -1e300;
        double y1 = -1e300;

        for (int k = 0; k < in.sheet_sizes[s]; ++k, at += 2) {
            x0 = std::min(x0, at[0]);
            x1 = std::max(x1, at[0]);
            y0 = std::min(y0, at[1]);
            y1 = std::max(y1, at[1]);
        }

        if (in.sheet_sizes[s] > 0)
            side = std::max(side, std::max(x1 - x0, y1 - y0));
    }

    return side;
}

/// A copy of a job in which every length is `times` as long.
class EnlargedJob {
    const double times;
    std::vector<double> parts;
    std::vector<double> sheets;
    std::vector<double> sheet_holes;
    std::vector<double> part_holes;
    std::vector<double> start_x;
    std::vector<double> start_y;
    NpParams params;
    WarmSeed warm{};
    MultiSeed multi{};

    /// The values enlarged by the factor of the job.
    std::vector<double> larger(const double* values, long long count) const {
        std::vector<double> out;

        if (!values)
            return out;

        out.assign(values, values + count);

        for (double& v : out)
            v *= times;

        return out;
    }

    static long long total(const int* counts, long long n) {
        long long sum = 0;

        if (counts)
            for (long long i = 0; i < n; ++i)
                sum += std::max(0, counts[i]);

        return sum;
    }

    std::vector<double> larger_rings(const double* xy, const int* sizes, long long rings) const {
        return larger(xy, 2 * total(sizes, rings));
    }

    /// Enlarges the layout to start from.
    template <class Seed>
    void enlarge_start(
        const Seed* given,
        Seed& start,
        const Seed*& used,
        int part_count
    ) {
        if (!given)
            return;

        start = *given;
        used = &start;

        if (!given->tx || !given->ty)
            return;

        start_x = larger(given->tx, part_count);
        start_y = larger(given->ty, part_count);
        start.tx = start_x.data();
        start.ty = start_y.data();
    }

public:
    NestInput input;

    EnlargedJob(const NestInput& in, double times_) : times(times_), params(*in.params), input(in) {
        parts = larger_rings(in.part_xy, in.part_sizes, in.part_count);
        sheets = larger_rings(in.sheet_xy, in.sheet_sizes, in.sheet_count);
        sheet_holes = larger_rings(
            in.sheet_hole_xy, in.sheet_hole_sizes, total(in.sheet_hole_counts, in.sheet_count)
        );
        part_holes = larger_rings(
            in.part_hole_xy, in.part_hole_sizes, total(in.part_hole_counts, in.part_count)
        );
        input.part_xy = parts.data();
        input.sheet_xy = sheets.data();

        if (in.sheet_hole_xy)
            input.sheet_hole_xy = sheet_holes.data();

        if (in.part_hole_xy)
            input.part_hole_xy = part_holes.data();

        if (params.simplify_tolerance > 0.0)
            params.simplify_tolerance *= times;

        input.params = &params;
        enlarge_start(
            in.warm,
            warm,
            input.warm,
            in.part_count
        );
        enlarge_start(
            in.multi,
            multi,
            input.multi,
            in.part_count
        );
    }

    EnlargedJob(const EnlargedJob&) = delete;
    EnlargedJob& operator=(const EnlargedJob&) = delete;
};

/// What all exported nesting functions call: 0 done, 1 failed, 2 not a job for this function.
inline int nest(const NestInput& in, const NestOutput& out) {
    try {
        const bool usable =
            in.params && in.part_count > 0 && in.sheet_count > 0 && in.sheet_sizes && in.sheet_xy;
        double times;

        if (usable)
            times = on_core::enlargement(longest_side(in));
        else
            times = 1.0;

        g_unit_times.store(times, std::memory_order_relaxed);

        if (times == 1.0)
            return solve_job(in, out);

        const EnlargedJob enlarged(in, times);
        const int result = solve_job(enlarged.input, out);

        for (int i = 0; i < in.part_count; ++i) {
            if (out.tx)
                out.tx[i] /= times;

            if (out.ty)
                out.ty[i] /= times;
        }

        return result;
    } catch (...) {
        return NEST_FAILED;
    }
}

} // namespace nest_physics
