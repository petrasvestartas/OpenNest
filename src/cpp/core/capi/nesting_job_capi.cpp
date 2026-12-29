// The C functions of a nesting job, step by step.
#include <stdexcept>
#include <vector>

#include "../on_core_capi.h"
#include "tools.h"

using namespace on_core;

namespace {

void not_drawn(on_nest* job) {
    if (job->drawn())
        throw std::invalid_argument("The job has sheets or parts as drawn.");
}

} // namespace

ON_API on_nest* on_nest_create(void) try { return new on_nest; } catch (...) {
    return nullptr;
}

ON_API void on_nest_destroy(on_nest* job) {
    delete job;
}

ON_API const char* on_nest_error(on_nest* job) {
    if (job)
        return job->error.c_str();

    return "";
}

ON_API int on_batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
) {
    if (branch_count < 0 || (branch_count > 0 && (!groups_per_branch || !out_batch || !out_local)))
        return ON_ERR_INPUT;

    return batch_ranges(
        branch_count,
        groups_per_branch,
        out_batch,
        out_local
    );
}

ON_API int on_nest_add_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
) {
    return guarded(job, [&] {
        not_drawn(job);
        job->add_sheet({read_rings(ring_count, ring_sizes, xyz), set});
        return 0;
    });
}

ON_API int on_nest_add_spare_sheet(
    on_nest* job,
    int set,
    int ring_count,
    const int* ring_sizes,
    const double* xyz
) {
    return guarded(job, [&] {
        not_drawn(job);
        job->add_sheet({read_rings(ring_count, ring_sizes, xyz), set, true});
        return 0;
    });
}

ON_API int on_nest_add_group(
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
        not_drawn(job);
        job->add_group(
            {read_rings(ring_count, ring_sizes, xyz),
                batch,
                copies,
                rotations,
                rank}
        );
        return 0;
    });
}

ON_API int on_nest_solve_nfp(on_nest* job, const on_nfp_settings* settings) {
    return guarded(job, [&] {
        const on_nfp_settings s = complete(settings);
        return job->solve_nfp(s, s.sheet_order != 0);
    });
}

ON_API void on_nest_stop(on_nest* job) {
    if (job)
        job->stop();
}

ON_API int on_nest_progress(
    on_nest* job,
    int* batch,
    int* attempt,
    long long* generation,
    double* fitness
) {
    if (!job)
        return 0;

    int b = 0;
    int a = 0;
    long long g = 0;
    double f = 0.0;
    const bool running = job->progress(
        b,
        a,
        g,
        f
    );

    if (batch)
        *batch = b;

    if (attempt)
        *attempt = a;

    if (generation)
        *generation = g;

    if (fitness)
        *fitness = f;

    if (running)
        return 1;

    return 0;
}

ON_API int on_nest_live(
    on_nest* job,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    // Runs beside the solver, so a failure must not touch the job's error text.
    if (!job)
        return ON_ERR_INPUT;

    try {
        return job->live(max_out, out_group, out_at);
    } catch (...) {
        return ON_ERR_SOLVE;
    }
}

ON_API int on_nest_result(
    on_nest* job,
    int max_out,
    int* out_group,
    int* out_sheet,
    on_placement* out_at
) {
    return guarded(job, [&] {
        return emit_instances(
            job->exact_result(),
            max_out,
            out_group,
            out_sheet,
            out_at
        );
    });
}

ON_API int on_nest_result_batches(on_nest* job, int max_out, int* out_batch) {
    return guarded(job, [&] {
        std::vector<int> batches;
        for (const SheetRef& s : job->used_sheets())
            batches.push_back(s.batch);
        return emit(
            batches,
            1,
            max_out,
            out_batch
        );
    });
}

ON_API double on_nest_batch_shift(on_nest* job, int batch) {
    if (job)
        return job->batch_shift(batch);

    return 0.0;
}

ON_API int on_nest_batch_rows(on_nest* job, int rows) {
    if (!job)
        return ON_ERR_INPUT;

    job->rows = rows != 0;

    return 0;
}

ON_API int on_nest_batch_move(on_nest* job, int batch, double* out_xy) {
    if (!job || !out_xy)
        return ON_ERR_INPUT;

    const Point3 move = job->move_of_batch(batch);
    out_xy[0] = move.x;
    out_xy[1] = move.y;

    return 0;
}

ON_API int on_nest_result_sheets(on_nest* job, int max_out, int* out_set_index) {
    return guarded(job, [&] {
        std::vector<int> flat;
        for (const SheetRef& s : job->used_sheets()) {
            flat.push_back(s.set);
            flat.push_back(s.index);
        }
        return emit(
            flat,
            2,
            max_out,
            out_set_index
        );
    });
}

ON_API double on_nest_fitness(on_nest* job) {
    if (job)
        return job->fitness();

    return 0.0;
}

ON_API int on_nest_flatten(on_nest* job, int batch, on_flat* out) {
    return guarded(job, [&] {
        job->flatten(batch, *out);
        return out->part_count;
    });
}

ON_API int on_nest_place(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    return on_nest_place_mirrored(
        job,
        batch,
        tx,
        ty,
        angle,
        sheet,
        nullptr,
        max_out,
        out_group,
        out_at
    );
}

ON_API int on_nest_place_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int max_out,
    int* out_group,
    on_placement* out_at
) {
    // Used for the live preview too, so it leaves the job's error text alone as well.
    if (!job)
        return ON_ERR_INPUT;

    try {
        std::vector<Instance> placed;

        for (const Instance& i : job->place(
                 batch,
                 tx,
                 ty,
                 angle,
                 sheet,
                 mirrored
             ))
            if (i.sheet >= 0)
                placed.push_back(i);

        return emit_instances(
            placed,
            max_out,
            out_group,
            nullptr,
            out_at
        );
    } catch (...) {
        return ON_ERR_SOLVE;
    }
}

ON_API int on_nest_set_result(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int sheets_used
) {
    return guarded(job, [&] {
        job->set_result(
            batch,
            tx,
            ty,
            angle,
            sheet,
            sheets_used
        );
        return 0;
    });
}

ON_API int on_nest_exact_fit(
    on_nest* job,
    int batch,
    const on_nfp_settings* settings,
    double seconds
) {
    return guarded(job, [&] {
        if (job->exact_fit(batch, complete(settings), seconds))
            return 1;

        return 0;
    });
}

ON_API int on_nest_assemble(on_nest* job) {
    return guarded(job, [&] {
        job->assemble();
        int left_out = 0;
        for (const Instance& i : job->result())
            if (i.sheet < 0)
                left_out++;
        return left_out;
    });
}

ON_API int on_nest_constructive(
    on_nest* job,
    int angle_count,
    const double* degrees,
    int mirror,
    int max_sheets,
    on_constructive_input* out
) {
    return guarded(job, [&] {
        job->constructive(
            angle_count,
            degrees,
            mirror != 0,
            max_sheets,
            *out
        );
        return 0;
    });
}

ON_API int on_nest_place_constructive(
    on_nest* job,
    int group,
    int sheet,
    double tx,
    double ty,
    double angle,
    int mirrored,
    on_placement* out
) {
    return guarded(job, [&] {
        *out = job->place_constructive(
            group,
            sheet,
            tx,
            ty,
            angle,
            mirrored != 0
        );
        return 0;
    });
}

ON_API int on_nest_constructive_batch(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
) {
    return guarded(job, [&] {
        job->constructive_batch(batch, complete(settings), *out);
        return out->copy_count;
    });
}

ON_API int on_nest_constructive_run(
    on_nest* job,
    int batch,
    const on_constructive_settings* settings,
    on_constructive_batch* out
) {
    return guarded(job, [&] {
        return job->constructive_run(batch, complete(settings), *out);
    });
}

ON_API int on_nest_set_run(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    return guarded(job, [&] {
        return job->set_run(
            batch,
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );
    });
}

ON_API int on_nest_set_mirrored(
    on_nest* job,
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored,
    int sheets_used
) {
    return guarded(job, [&] {
        job->set_result(
            batch,
            tx,
            ty,
            angle,
            sheet,
            sheets_used,
            mirrored
        );
        return 0;
    });
}
