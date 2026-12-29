// The C functions of a whole solve, of drawn parts, and the rules of a solve.
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "../on_core_capi.h"
#include "../job/engines.h"
#include "../job/solve_rules.h"
#include "tools.h"

using namespace on_core;

ON_API int on_nest_options_default(int solver, on_nest_options* options) {
    if (!options || options->struct_size < static_cast<int>(sizeof(int)))
        return ON_ERR_INPUT;

    on_nest_options o = default_options(solver);
    o.struct_size = options->struct_size;
    std::memcpy(options, &o, std::min(sizeof(o), static_cast<size_t>(options->struct_size)));

    return 0;
}

ON_API int on_nest_solve(on_nest* job, const on_nest_options* options) {
    return guarded(job, [&] {
        if (!options ||
            options->struct_size < static_cast<int>(offsetof(on_nest_options, rotations)))
            throw std::invalid_argument("on_nest_options.struct_size is not set.");
        on_nest_options o = default_options(options->solver);
        std::memcpy(&o, options, std::min(sizeof(o), static_cast<size_t>(options->struct_size)));
        job->solve(o);
        int left_out = 0;
        for (const Instance& i : job->result())
            if (i.sheet < 0)
                left_out++;
        return left_out;
    });
}

ON_API int on_nest_stage(on_nest* job, int* tidied) {
    if (!job)
        return 0;

    const int stage = job->stage;

    if (tidied)
        *tidied = stage ? 0 : job->tidied;

    return stage;
}

ON_API int on_nest_verdict(on_nest* job, int* overlaps, int* demoted) {
    if (!job)
        return ON_ERR_INPUT;

    if (overlaps)
        *overlaps = job->verdict.overlaps;

    if (demoted)
        *demoted = job->verdict.demoted;

    return 0;
}

ON_API int on_nest_add_sheet_drawn(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies
) {
    return guarded(job, [&] {
        return job->add_drawn_sheet({read_rings(ring_count, ring_sizes, xyz), set}, copies);
    });
}

ON_API int on_nest_add_part_drawn(
    on_nest* job,
    int batch,
    int ring_count,
    const int* ring_sizes,
    const double* xyz,
    int copies,
    int rotations,
    int rank
) {
    return guarded(job, [&] {
        return job->add_drawn_part(
            {read_rings(ring_count, ring_sizes, xyz),
                batch,
                copies,
                rotations,
                rank}
        );
    });
}

ON_API int on_nest_part_grain(
    on_nest* job,
    int part,
    double degrees,
    int one_way
) {
    return guarded(job, [&] {
        job->set_part_grain(part, degrees, one_way != 0);
        return 0;
    });
}

ON_API int on_nest_sheet_grain(on_nest* job, int sheet, double degrees) {
    return guarded(job, [&] {
        job->set_sheet_grain(sheet, degrees);
        return 0;
    });
}

ON_API int on_nest_result_drawn(
    on_nest* job,
    int max_out,
    int* out_part,
    int* out_copy,
    int* out_sheet,
    on_placement* out_at
) {
    return guarded(job, [&] {
        const std::vector<Instance> parts = job->drawn_result().parts;
        const int n = emit_instances(
            parts,
            max_out,
            out_part,
            out_sheet,
            out_at
        );
        for (int i = 0; i < n && out_copy; i++)
            out_copy[i] = i > 0 && out_part[i] == out_part[i - 1] ? out_copy[i - 1] + 1 : 0;
        return n;
    });
}

ON_API int on_nest_sheets_drawn(
    on_nest* job,
    int* out_counts,
    int* out_ring_counts,
    int* out_ring_sizes,
    double* out_xyz,
    int* out_problem
) {
    return guarded(job, [&] {
        if (!out_counts)
            throw std::invalid_argument("on_nest_sheets_drawn needs out_counts.");
        const std::vector<SheetEntry> sheets = job->drawn_result().sheets;
        int rings = 0;
        int points = 0;
        for (size_t s = 0; s < sheets.size(); s++) {
            if (out_ring_counts)
                out_ring_counts[s] = static_cast<int>(sheets[s].rings.size());
            if (out_problem)
                out_problem[s] = s < job->problems.size() ? job->problems[s] : 0;
            for (const std::vector<Point3>& ring : sheets[s].rings) {
                if (out_ring_sizes)
                    out_ring_sizes[rings] = static_cast<int>(ring.size());
                rings++;
                points += static_cast<int>(ring.size());
                if (out_xyz)
                    for (const Point3& p : ring) {
                        *out_xyz++ = p.x;
                        *out_xyz++ = p.y;
                        *out_xyz++ = p.z;
                    }
            }
        }
        out_counts[0] = static_cast<int>(sheets.size());
        out_counts[1] = rings;
        out_counts[2] = points;
        return 0;
    });
}

ON_API int on_nest_sheets_grain(on_nest* job, int max_out, double* out_degrees) {
    return guarded(job, [&] {
        const std::vector<SheetEntry> sheets = job->drawn_result().sheets;
        const int count = static_cast<int>(sheets.size());
        if (count > max_out || (count > 0 && !out_degrees))
            return -count;
        for (const SheetEntry& sheet : sheets)
            *out_degrees++ = sheet.grain;
        return count;
    });
}

ON_API int on_nest_message(on_nest* job, int i, on_message* out) {
    return guarded(job, [&] {
        const int count = static_cast<int>(job->messages.size());
        if (out && i >= 0 && i < count) {
            if (out->struct_size < static_cast<int>(sizeof(on_message)))
                throw std::invalid_argument("on_message.struct_size is not set.");
            const NestJob::Message& m = job->messages[i];
            *out = {out->struct_size,
                m.code,
                m.number,
                m.count,
                m.text.c_str()};
        }
        return count;
    });
}

ON_API int on_set_engines(const on_engines* engines) {
    if (!engines || engines->struct_size < static_cast<int>(offsetof(on_engines, np_poll_layout)))
        return ON_ERR_INPUT;

    on_engines given{};
    std::memcpy(
        &given, engines, std::min(sizeof(given), static_cast<size_t>(engines->struct_size))
    );
    set_engines(given);

    return 0;
}

ON_API double on_sheet_distance(double spacing, double margin) {
    return sheet_distance(spacing, margin);
}

ON_API int on_tidy_fill(int input_order, int free_sheets) {
    return tidy_fill(input_order, free_sheets != 0);
}

ON_API int on_exact_fit_settings(
    int rotations,
    int seed,
    int use_holes,
    int input_order,
    on_nfp_settings* out
) {
    if (!out)
        return ON_ERR_INPUT;

    on_nfp_settings s = exact_fit_settings(
        rotations,
        seed,
        use_holes != 0,
        input_order
    );
    s.struct_size =
        static_cast<int>(FIRST_NFP_SETTINGS); // no more is written: the caller may be older
    std::memcpy(static_cast<void*>(out), &s, FIRST_NFP_SETTINGS);

    return 0;
}

ON_API double on_exact_fit_seconds(double solver_seconds) {
    return exact_fit_seconds(solver_seconds);
}
ON_API int on_constructive_params(
    const on_constructive_settings* settings,
    double seconds,
    int seed,
    int threads,
    int layout_search,
    int restarts,
    NcParams* out
) try {
    if (!out)
        return ON_ERR_INPUT;

    *out = constructive_params(
        complete(settings),
        seconds,
        seed,
        threads,
        layout_search != 0,
        restarts
    );

    return 0;
} catch (...) {
    return ON_ERR_INPUT;
}

ON_API int on_constructive_run_params(
    const on_constructive_batch* run, double left, NcParams* params
) {
    if (!run || !params)
        return ON_ERR_INPUT;

    constructive_run_params(*run, left, *params);

    return 0;
}
