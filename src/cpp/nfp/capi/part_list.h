// Lists of parts and layouts that a stage makes itself and hands to solve().
#pragma once

#include "solve.h"

#include <cmath>
#include <vector>

namespace nfp_capi {

/// Twice the area to the left of the ring, halved: below 0 for a clockwise one.
inline double ringArea(const std::vector<double>& ring) {
    double twice = 0;
    const size_t n = ring.size() / 2;

    for (size_t k = 0, j = n - 1; k < n; j = k++)
        twice += ring[2 * j] * ring[2 * k + 1] - ring[2 * k] * ring[2 * j + 1];

    return 0.5 * twice;
}

inline int pointCount(const std::vector<double>& ring) {
    return static_cast<int>(ring.size() / 2);
}

/// One part of a job, taken out of the arrays.
struct PartShape {
    std::vector<double> outer;
    std::vector<std::vector<double>> holes;
    int rotations = 0; // its own number of angles, 0 = that of the job
    int quantity = 0;
};

/// The parts of a job as shapes.
inline std::vector<PartShape> partsOf(const Job& job) {
    std::vector<PartShape> parts(static_cast<size_t>(job.part_count));
    const double* at = job.part_xy;
    const double* hole_at = job.part_hole_xy;
    const int* hole_size = job.part_hole_vertex_counts;

    for (int i = 0; i < job.part_count; i++) {
        parts[i].outer.assign(at, at + 2 * job.part_vertex_counts[i]);
        at += 2 * job.part_vertex_counts[i];

        if (job.part_rotations)
            parts[i].rotations = std::max(0, job.part_rotations[i]);
        else
            parts[i].rotations = 0;

        if (job.part_quantities && job.part_quantities[i] > 0)
            parts[i].quantity = job.part_quantities[i];
        else
            parts[i].quantity = 1;

        for (int h = 0; job.part_hole_counts && h < job.part_hole_counts[i]; h++) {
            const int n = *hole_size++;
            parts[i].holes.emplace_back(hole_at, hole_at + 2 * n);
            hole_at += 2 * n;
        }
    }

    return parts;
}

/// The number of the first copy of every part among all copies.
inline std::vector<int> firstCopies(const std::vector<PartShape>& parts) {
    std::vector<int> first(parts.size(), 0);

    for (size_t i = 1; i < parts.size(); i++)
        first[i] = first[i - 1] + parts[i - 1].quantity;

    return first;
}

/// The arrays of the parts of a job.
struct PartList {
    std::vector<int> sizes;
    std::vector<int> quantities;
    std::vector<int> rotations;
    std::vector<int> hole_counts;
    std::vector<int> hole_sizes;
    std::vector<double> xy;
    std::vector<double> hole_xy;

    void add(const std::vector<double>& outer, int quantity, int turns) {
        sizes.push_back(pointCount(outer));
        xy.insert(xy.end(), outer.begin(), outer.end());
        quantities.push_back(quantity);
        rotations.push_back(turns);
        hole_counts.push_back(0);
    }

    /// To the part added last.
    void addHole(const std::vector<double>& ring) {
        hole_counts.back()++;
        hole_sizes.push_back(pointCount(ring));
        hole_xy.insert(hole_xy.end(), ring.begin(), ring.end());
    }

    int copies() const {
        int n = 0;

        for (int q : quantities)
            n += q;

        return n;
    }

    /// These parts on the sheets of `job`. A view: the list has to outlive it.
    Job on(const Job& job) const {
        const bool holes = !hole_sizes.empty();
        return job.withParts(
            static_cast<int>(sizes.size()),
            sizes.data(),
            xy.data(),
            quantities.data(),
            rotations.data(),
            holes ? hole_counts.data() : nullptr,
            holes ? hole_sizes.data() : nullptr,
            holes ? hole_xy.data() : nullptr
        );
    }
};

/// The layout of a search within a stage, one entry per copy.
struct Trial {
    std::vector<double> x;
    std::vector<double> y;
    std::vector<double> angle;
    std::vector<int> sheet;
    std::vector<int> part;
    int sheets = 0;
    double fitness = 0;

    explicit Trial(int copies)
        : x(copies), y(copies), angle(copies), sheet(copies, -1), part(copies, -1) {
    }

    Layout layout() {
        return {x.data(),
            y.data(),
            angle.data(),
            sheet.data(),
            part.data(),
            &sheets,
            &fitness};
    }

    Worth worthIn(const Job& job) const {
        return worth(
            job,
            x.data(),
            y.data(),
            angle.data(),
            sheet.data()
        );
    }
};

/// Hands the layout of the parts of `job` to the caller.
inline void writeLayout(const Job& job, const Trial& from, const Layout& out) {
    int k = 0;

    for (int i = 0; i < job.part_count; i++)
        for (int c = 0; c < job.part_quantities[i]; c++, k++) {
            out.tx[k] = from.x[k];
            out.ty[k] = from.y[k];
            out.angle[k] = from.angle[k];
            out.sheet_id[k] = from.sheet[k];

            if (out.part_index)
                out.part_index[k] = i;
        }

    if (out.n_sheets)
        *out.n_sheets = from.sheets;
}

/// Where a copy of a part of the caller lies in a block (degrees).
struct Seat {
    int part;
    double angle;
    double x;
    double y;
};

/// Parts of which each stands for a block: copies of the caller's parts in a fixed position to each
/// other.
struct BlockList : PartList {
    /// Of every part, per copy. One entry: the same for all copies.
    std::vector<std::vector<std::vector<Seat>>> seats;
    int blocks = 0; // parts that stand for more than one copy

    void add(
        const std::vector<double>& outer,
        int quantity,
        int turns,
        std::vector<std::vector<Seat>> seated
    ) {
        PartList::add(outer, quantity, turns);
        blocks += seated.front().size() > 1;
        seats.push_back(std::move(seated));
    }

    /// The layout of these parts as one of the caller's: one entry per copy, part after part.
    Trial unfold(const Trial& found, const std::vector<PartShape>& parts) const {
        const std::vector<int> first = firstCopies(parts);
        std::vector<int> filled(parts.size(), 0);
        Trial all(first.back() + parts.back().quantity);
        all.sheets = found.sheets;
        all.fitness = found.fitness;
        int k = 0;

        for (size_t j = 0; j < seats.size(); j++)
            for (int c = 0; c < quantities[j]; c++, k++) {
                const double co = std::cos(found.angle[k] * kRadPerDegree);
                const double si = std::sin(found.angle[k] * kRadPerDegree);

                for (const Seat& seat : seats[j][seats[j].size() == 1 ? 0 : c]) {
                    const int to = first[seat.part] + filled[seat.part]++;
                    double angle = std::fmod(found.angle[k] + seat.angle, 360.0);

                    if (angle < 0)
                        angle += 360.0;

                    all.angle[to] = angle;
                    all.x[to] = found.x[k] + co * seat.x - si * seat.y;
                    all.y[to] = found.y[k] + si * seat.x + co * seat.y;
                    all.sheet[to] = found.sheet[k];
                }
            }

        return all;
    }
};

/// The time of a stage, in the seconds of seconds().
struct StageTime {
    const double limit; // 0 = none
    const double started = seconds();

    explicit StageTime(const NfpParams* params) : limit(params->timeBudgetSecs) {
    }

    bool timed() const {
        return limit > 0;
    }

    double spent() const {
        return seconds() - started;
    }

    double rest() const {
        return limit - spent();
    }

    /// Has more than this share of the limit gone?
    bool past(double share) const {
        return timed() && spent() > share * limit;
    }
};

} // namespace nfp_capi
