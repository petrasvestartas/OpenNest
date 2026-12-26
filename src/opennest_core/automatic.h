#pragma once
#include <algorithm>
#include <vector>

#include "on_core_capi.h"

// Which solvers ON_SOLVER_AUTOMATIC takes, and how it divides the time (NestJob::solve_automatic).
namespace on_core {

// What the choice depends on, for one batch.
struct AutomaticJob {
    bool one_sheet = true;       // the quick layout, or the area of the parts, says that one sheet is enough
    bool order = false;          // an order of the parts to keep
    bool mirror = false;         // parts may be turned over
};

// The solvers for a batch, the better one first. Measured with 32 jobs, 3 seeds, 20 s of one processor: Collision 76.2 and
// Constructive 72.6 points where one sheet is enough, 63.9 and 69.3 where more are needed.
//   order of the parts      Constructive. Collision cannot keep one
//   list of angles, strip   Constructive for all of it, without the quick search: no other solver knows them
//   parts turned over       Constructive, the only one that does it
//   rotation limits         both keep them exactly
//   holes of parts          both fill them, or leave them empty
//   sheets that differ in size or shape, sheets with holes      both
//   batches                 every batch has its own choice
inline std::vector<int> automatic_solvers(const AutomaticJob& job) {
    if (job.order || job.mirror) return {ON_SOLVER_CONSTRUCTIVE};
    if (job.one_sheet) return {ON_SOLVER_COLLISION, ON_SOLVER_CONSTRUCTIVE};
    return {ON_SOLVER_CONSTRUCTIVE};      // twice the time gives it more than Collision beside it does
}

constexpr double QUICK_SHARE = 0.1;       // of the time, for the first search
constexpr int QUICK_WORK = 2000;          // the same without a time limit, see NfpOptions.workLimit: a tenth of what Constructive takes

// Seconds of one processor from which the second solver gets half the time. With 40 s, two halves are as good as Collision
// alone in the mean (76.7 and 76.5 points) and 7.8 points better on a job that only Constructive packs well; with 20 s they lose 0.7.
constexpr double SECOND_SOLVER = 40;

} // namespace on_core
