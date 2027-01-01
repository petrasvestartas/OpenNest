// The job as the flat arrays of np_nest, one part per copy and one sheet per sheet copy, and the way
// back from its frames to the coordinates of the input.
#pragma once
#include <cmath>
#include <string>
#include <vector>

#include "job_model.hpp"

namespace opennest_job {

struct Flat {
    /// given: number among all copies of the job.
    struct Copy {
        size_t spec;
        int copy;
        int given = 0;
    };

    std::vector<Copy> part_copies;
    std::vector<Copy> sheet_copies;
    std::vector<int> not_used; // sheet copies the solver does not get, by that number

    int sheet_number(int sheet) const {
        if (sheet >= 0 && size_t(sheet) < sheet_copies.size())
            return sheet_copies[size_t(sheet)].given;

        return -1;
    }

    std::vector<int> pvc;
    std::vector<int> prot;
    std::vector<int> phc;
    std::vector<int> phvc;
    std::vector<int> svc;
    std::vector<int> shc;
    std::vector<int> hvc;
    std::vector<double> pxy;
    std::vector<double> phxy;
    std::vector<double> sxy;
    std::vector<double> hxy;
    std::vector<double> sheet_min_x; // bbox min of each solved sheet ring (solver frame origin)
    std::vector<double> sheet_min_y;
};

inline void push_ring(const Ring& r, std::vector<int>& counts, std::vector<double>& xy) {
    counts.push_back(int(r.size() / 2));
    xy.insert(xy.end(), r.begin(), r.end());
}

/// The job as the arrays np_nest reads.
inline Flat flatten(const Job& job) {
    Flat f;

    for (size_t s = 0; s < job.parts.size(); ++s) {
        const PartSpec& p = job.parts[s];

        for (int c = 0; c < p.qty; ++c) {
            f.part_copies.push_back({s, c});
            push_ring(p.outer, f.pvc, f.pxy);
            f.prot.push_back(p.rotations);
            f.phc.push_back(int(p.holes.size()));

            for (const Ring& h : p.holes)
                push_ring(h, f.phvc, f.phxy);
        }
    }

    int given = 0;

    for (size_t s = 0; s < job.sheets.size(); ++s) {
        const SheetSpec& sh = job.sheets[s];

        for (int c = 0; c < sh.count; ++c, ++given) {
            if (!sh.not_used.empty()) {
                f.not_used.push_back(given);
                continue;
            }

            f.sheet_copies.push_back({s, c, given});
            double mx = sh.outer[0];
            double my = sh.outer[1];

            for (size_t k = 0; k + 1 < sh.outer.size(); k += 2) {
                mx = std::min(mx, sh.outer[k]);
                my = std::min(my, sh.outer[k + 1]);
            }

            f.sheet_min_x.push_back(mx);
            f.sheet_min_y.push_back(my);
            push_ring(sh.outer, f.svc, f.sxy);
            f.shc.push_back(int(sh.holes.size()));

            for (const Ring& h : sh.holes)
                push_ring(h, f.hvc, f.hxy);
        }
    }

    // Never hand the ABI an empty vector's data() (may be NULL); the counts arrays say how much is
    // read.
    for (std::vector<int>* v : {&f.phvc, &f.hvc})
        if (v->empty())
            v->push_back(0);

    for (std::vector<double>* v : {&f.phxy, &f.hxy})
        if (v->empty())
            v->push_back(0.0);

    return f;
}

/// Fold the local frames back: the solver placed the part ring relative to its bbox minimum m on a
/// sheet ring relative to its bbox minimum, so placed = R*(p - m) + t_solver + sheet_min +
/// sheet_shift.
inline void fold_back(
    const Job& job,
    const Flat& f,
    int k,
    double& tx,
    double& ty,
    double ang,
    int sheet
) {
    if (sheet < 0 || size_t(sheet) >= f.sheet_copies.size())
        return;

    const PartSpec& p = job.parts[f.part_copies[size_t(k)].spec];
    const SheetSpec& sh = job.sheets[f.sheet_copies[size_t(sheet)].spec];
    const double c = std::cos(ang);
    const double s = std::sin(ang);
    tx = tx - (c * p.shift_x - s * p.shift_y) + f.sheet_min_x[size_t(sheet)] + sh.shift_x;
    ty = ty - (s * p.shift_x + c * p.shift_y) + f.sheet_min_y[size_t(sheet)] + sh.shift_y;
}

/// The layout as JSON, for the progress events.
inline std::string layout_json(
    const Job& job,
    const Flat& f,
    const std::vector<double>& tx,
    const std::vector<double>& ty,
    const std::vector<double>& ang,
    const std::vector<int>& sid
) {
    std::string o = "[";

    for (size_t k = 0; k < tx.size(); ++k) {
        double x = tx[k];
        double y = ty[k];
        fold_back(
            job,
            f,
            int(k),
            x,
            y,
            ang[k],
            sid[k]
        );

        if (k)
            o += ",";

        o += "[" + std::to_string(f.sheet_number(sid[k])) + "," + js::number(x) + "," +
             js::number(y) + "," + js::number(ang[k]) + "]";
    }

    return o + "]";
}

/// The arrays of np_nest: per copy its place, its angle and its sheet.
struct Poses {
    std::vector<double>& tx;
    std::vector<double>& ty;
    std::vector<double>& ang;
    std::vector<int>& sid;
};

} // namespace opennest_job
