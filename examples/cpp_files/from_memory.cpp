// Parts and sheets as points in the source: the shortest start. Where points come from does not
// matter to the solvers.
#include "report.hpp"

using namespace opennest;

int main() {
    // outline, then the holes; counted in any direction, the first point is not repeated
    const Polygon frame{
        {{0, 0}, {300, 0}, {300, 220}, {0, 220}}, {{{50, 50}, {250, 50}, {250, 170}, {50, 170}}}};
    const Polygon angle{{{0, 0}, {200, 0}, {200, 60}, {60, 60}, {60, 180}, {0, 180}}, {}};
    const Polygon wedge{{{0, 0}, {160, 0}, {40, 90}}, {}};

    // one sheet with a corner cut out, and one with a hole that has to stay empty
    const Polygon offcut{{{0, 0}, {900, 0}, {900, 350}, {500, 350}, {500, 600}, {0, 600}}, {}};
    const Polygon holed{{{0, 0}, {900, 0}, {900, 600}, {0, 600}},
        {{{400, 250}, {500, 250}, {500, 350}, {400, 350}}}};

    Job job;
    job.parts = {{frame, 4}, {angle, 8}, {wedge, 14}}; // shape, copies
    job.sheets = {offcut, holed};

    nesting nest;
    nest.spacing = 8;
    nest.seconds = 5;

    for (const Part& part : job.parts)
        nest.add_part(part.shape.outer, part.shape.holes, part.copies);

    for (const Polygon& sheet : job.sheets)
        nest.add_sheet(sheet.outer, sheet.holes, 1);

    const nesting_result result =
        nest.solve(solver::constructive); // or solver::nfp, solver::collision

    // from_memory.svg and .json
    if (report(
            job,
            nest,
            result, {},
            "from_memory"
        ))
        return 0;

    return 2;
}
