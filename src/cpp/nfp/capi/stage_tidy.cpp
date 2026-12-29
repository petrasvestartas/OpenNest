// NfpOptions::tidy: when the search is done, loose parts are put where they touch most
// (on_core::tidy_layout).

#include "solve.h"
#include "../../core/improve/tidy_layout.h"
#include <chrono>
#include <set>

namespace nfp_capi {
using namespace nest;

namespace {

/// The finish on the layout in the output arrays. seconds > 0: it ends after that time. Returns the
/// copies placed.
int tidyOutputs(
    const Job& job,
    const NfpParams* params,
    const Layout& out,
    double seconds = 0
) {
    constexpr double kRad = kRadPerDegree;
    const double* part_at = job.part_xy;
    const double* part_hole_at = job.part_hole_xy;
    const double* sheet_at = job.sheet_xy;
    const double* sheet_hole_at = job.sheet_hole_xy;
    const int* part_hole_size = job.part_hole_vertex_counts;
    const int* sheet_hole_size = job.sheet_hole_vertex_counts;
    const auto ring = [](const double*& at, int n) {
        std::vector<double> r(at, at + 2 * n);
        at += 2 * n;

        return r;
    };
    std::vector<on_core::TidyGroup> groups(job.part_count);
    std::vector<on_core::TidyCopy> copies;
    // A part without its own limit stands at the gene's angle or at one the engine chose, so of the
    // general steps only half and quarter turns are sure to be meant.
    int general;

    if (params->rotations <= 0)
        general = 1;
    else if (params->rotations % 4 == 0)
        general = 4;
    else if (params->rotations % 2 == 0)
        general = 2;
    else
        general = 1;

    for (int i = 0; i < job.part_count; i++) {
        groups[i].rings.push_back(ring(part_at, job.part_vertex_counts[i]));

        for (int h = 0; job.part_hole_counts && h < job.part_hole_counts[i]; h++)
            groups[i].rings.push_back(ring(part_hole_at, *part_hole_size++));

        if (job.part_rotations && job.part_rotations[i] > 0)
            groups[i].rotations = job.part_rotations[i];
        else
            groups[i].rotations = general;

        for (int c = 0; c < job.part_quantities[i]; c++) {
            const size_t k = copies.size();
            copies.push_back(
                {i,
                    out.sheet_id[k],
                    false,
                    out.angle[k] * kRad,
                    out.tx[k],
                    out.ty[k]}
            );
        }
    }

    int sheet_count;

    if (params->maxSheets > 0)
        sheet_count = std::min(params->maxSheets, job.sheet_count);
    else
        sheet_count = job.sheet_count;

    std::vector<on_core::TidySheet> sheets(sheet_count);

    for (int s = 0; s < sheet_count; s++) {
        sheets[s].rings.push_back(ring(sheet_at, job.sheet_vertex_counts[s]));

        for (int h = 0; job.sheet_hole_counts && h < job.sheet_hole_counts[s]; h++)
            sheets[s].rings.push_back(ring(sheet_hole_at, *sheet_hole_size++));

        // positions count from the lowest corner of the sheet's box
        double x0 = sheets[s].rings[0][0];
        double y0 = sheets[s].rings[0][1];

        for (size_t k = 0; k < sheets[s].rings[0].size(); k += 2) {
            x0 = std::min(x0, sheets[s].rings[0][k]);
            y0 = std::min(y0, sheets[s].rings[0][k + 1]);
        }

        for (std::vector<double>& r : sheets[s].rings)
            for (size_t k = 0; k < r.size(); k += 2) {
                r[k] -= x0;
                r[k + 1] -= y0;
            }
    }

    on_core::TidySettings settings;
    settings.gap = std::max(0.0, params->spacing);
    settings.edge_gap = std::max(0.0, params->sheetSpacing);
    // nfp_cancel ends the finish too
    settings.stopped = [] {
        return g_cancel.load();
    };
    settings.seconds = seconds;
    settings.fill = on_core::TidyFill::any; // the finish only runs without an order of the parts
    const std::vector<on_core::TidyCopy> before = copies;
    on_core::tidy_layout(
        groups,
        sheets,
        copies,
        settings
    );
    std::set<int> used;
    int placed = 0;

    for (size_t k = 0; k < copies.size(); k++) {
        out.sheet_id[k] = copies[k].sheet;

        if (copies[k].sheet >= 0) {
            used.insert(copies[k].sheet);
            placed++;
        }

        if (copies[k].angle == before[k].angle && copies[k].tx == before[k].tx &&
            copies[k].ty == before[k].ty)
            continue;

        double degrees = std::fmod(copies[k].angle / kRad, 360.0);
        // whole steps of the part come out as whole numbers again
        const double step = 360.0 / groups[copies[k].group].rotations;
        const double turned = (degrees - out.angle[k]) / step;

        if (std::fabs(turned - std::round(turned)) < 1e-6)
            degrees = out.angle[k] + std::round(turned) * step;

        degrees = std::fmod(degrees, 360.0);

        if (degrees < 0)
            degrees += 360.0;

        out.angle[k] = degrees;
        out.tx[k] = copies[k].tx;
        out.ty[k] = copies[k].ty;
    }

    if (out.n_sheets)
        *out.n_sheets = static_cast<int>(used.size());

    return placed;
}

} // namespace

/// The search without the finish, then the finish on its layout.
int tidySolve(
    const Job& job,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    NfpOptions plain = fullOptions(options);
    plain.tidy = 0;
    const double started = nfp_capi::seconds();
    const int rc = solve(
        job,
        params,
        &plain,
        out
    );
    // under a time limit the finish ends half a second after it at the latest
    double seconds = 0;
    const bool timed =
        params->timeBudgetSecs > 0 && g_hardEnd < 0; // the finish counts its own work

    if (timed)
        seconds = std::min(1.0, params->timeBudgetSecs + 0.5 - (nfp_capi::seconds() - started));

    if (rc > 0 && !g_cancel.load() && params->mode != 0 && plain.inputOrder == 0 &&
        job.part_quantities && out.tx && out.ty && out.angle && out.sheet_id &&
        (!timed || seconds > 0.05))
        return tidyOutputs(
            job,
            params,
            out,
            seconds
        );

    return rc;
}

} // namespace nfp_capi
