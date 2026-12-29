// NestJob with the NFP engine: its input, its settings, its result.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <vector>

#include "attempts.h"
#include "../geometry/clearance.h"
#include "capi/solve.h"
#include "EngineTurn.h"
#include "job_tools.h"

namespace on_core {

int NestJob::solve_nfp(const on_nfp_settings& settings, bool any_sheet_order, double seconds) {
    assembled = false;
    int copies = 0;

    for (const GroupEntry& g : groups)
        copies += g.copies;

    const EngineTurn turn(EngineTurn::nfp, [this] {
        return !stop_requested;
    });

    if (!turn) { // stopped while another solve had the engine
        instances.clear();
        used.clear();
        best_fitness = 0.0;

        for (int b = 0; b < std::max(1, batches); b++)
            for (int g = 0; g < static_cast<int>(groups.size()); g++)
                if (groups[g].batch == b)
                    instances.insert(
                        instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
                    );

        return solved = 0;
    }

    int count;

    if (settings.attempts > 0)
        count = settings.attempts;
    else
        count = automatic_attempts(copies);

    try_attempts(
        plan_attempts(settings.seed, count, any_sheet_order && settings.input_order == 0), seconds,
        [&](NestJob& job, double left) {
            job.nfp_all_batches(settings, left);
        }
    );

    return solved;
}

void NestJob::nfp_all_batches(const on_nfp_settings& settings, double seconds) {
    instances.clear();
    used.clear();
    solved = 0;
    best_fitness = 0.0;
    const int count = std::max(1, batches);
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

    for (int b = 0; b < count; b++) {
        const bool skip = count > 1 && stop_requested;

        if (!skip) {
            const std::chrono::duration<double> spent = std::chrono::steady_clock::now() - start;
            double share;

            if (seconds > 0)
                share = std::max(0.01, (seconds - spent.count()) / (count - b));
            else
                share = 0.0;

            solve_nfp_batch(
                b,
                settings,
                static_cast<int>(used.size()),
                share
            );
            solved++;
            continue;
        }

        for (int g = 0; g < static_cast<int>(groups.size()); g++)
            if (groups[g].batch == b)
                instances.insert(
                    instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
                );
    }
}

std::vector<int> NestJob::sheet_order(int batch) const {
    const std::vector<int> own = sheets_of_batch(batch);
    std::vector<int> order(own.size());

    for (size_t s = 0; s < order.size(); s++)
        order[s] = static_cast<int>(s);

    SheetOrder wanted;

    if (attempt.sheets != SheetOrder::as_best)
        wanted = attempt.sheets;
    else if (batch < static_cast<int>(kept.size()))
        wanted = kept[batch].order;
    else
        wanted = SheetOrder::given;

    if (wanted == SheetOrder::largest_first)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return net_area(sheets[own[a]]) > net_area(sheets[own[b]]);
        });

    return order;
}

void NestJob::solve_nfp_batch(
    int batch,
    const on_nfp_settings& settings,
    int sheet_offset,
    double seconds
) {
    // equal sheets have no other order, so that attempt has nothing to try
    const std::vector<int> order = sheet_order(batch);
    const bool again =
        attempt.sheets == SheetOrder::largest_first && std::is_sorted(order.begin(), order.end());
    std::vector<Instance> best;

    if (!again)
        best = nfp_batch(
            batch,
            settings,
            true,
            seconds
        );
    else
        for (int g = 0; g < static_cast<int>(groups.size()); g++)
            if (groups[g].batch == batch)
                best.insert(best.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY});

    // Sheets without parts are left out, and the parts refer to the sheets that remain.
    std::map<int, int> position;

    for (const Instance& i : best)
        if (i.sheet >= 0)
            position[i.sheet] = 0;

    for (auto& [sheet_index, at] : position) {
        at = sheet_offset++;
        used.push_back({std::min(batch, sheet_sets - 1), sheet_index, batch});
    }

    for (Instance& i : best)
        if (i.sheet >= 0)
            i.sheet = position[i.sheet];

    instances.insert(instances.end(), best.begin(), best.end());
}

struct NestJob::NfpInput {
    std::vector<int> part_sizes;
    std::vector<int> quantities;
    std::vector<int> rotations;
    std::vector<int> hole_counts;
    std::vector<int> hole_sizes;
    std::vector<int> sheet_sizes;
    std::vector<int> sheet_hole_counts;
    std::vector<int> sheet_hole_sizes;
    std::vector<double> part_xy;
    std::vector<double> hole_xy;
    std::vector<double> sheet_xy;
    std::vector<double> sheet_hole_xy;

    void enlarge(double factor) {
        for (std::vector<double>* xy : {&part_xy,
                 &hole_xy,
                 &sheet_xy,
                 &sheet_hole_xy})
            for (double& v : *xy)
                v *= factor;
    }
};

/// An entry per kind of part, group after group.
void NestJob::add_nfp_parts(
    int batch,
    const on_nfp_settings& settings,
    NfpRun& run,
    NfpInput& in
) const {
    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (groups[g].batch == batch && groups[g].copies > 0 && groups[g].rings[0].size() > 2)
            run.order.push_back(g);

    if (settings.input_order)
        std::stable_sort(run.order.begin(), run.order.end(), [&](int a, int b) {
            return groups[a].rank < groups[b].rank;
        });

    // One step means not turned, not even to the directions of a part's own edges (smartRotations).
    int rotations = settings.rotations;

    if (rotations != 1 && allowed_angles.empty())
        rotations = 0;

    for (int g : run.order) {
        const GroupEntry& group = groups[g];
        const Point3& first = group.rings[0][0];
        in.part_sizes.push_back(append_open(group.rings[0], first, in.part_xy));
        in.quantities.push_back(group.copies);

        if (group.rotations > 0)
            in.rotations.push_back(group.rotations);
        else
            in.rotations.push_back(rotations);

        in.hole_counts.push_back(static_cast<int>(group.rings.size()) - 1);

        for (size_t h = 1; h < group.rings.size(); h++)
            in.hole_sizes.push_back(append_open(group.rings[h], first, in.hole_xy));

        run.instance_count += group.copies;
    }
}

/// The sheets as numbered in the batch. only: leave out the others.
void NestJob::add_nfp_sheets(
    int batch,
    const std::set<int>* only,
    NfpRun& run,
    NfpInput& in
) const {
    const std::vector<int> own = sheets_of_batch(batch);
    run.sheets = sheet_order(batch);

    if (only)
        run.sheets.erase(
            std::remove_if(
                run.sheets.begin(), run.sheets.end(),
                [&](int s) {
                    return !only->count(s);
                }
            ),
            run.sheets.end()
        );

    const Point3 move = batch_move(batch);

    for (int s : run.sheets) {
        const std::vector<std::vector<Point3>>& rings = sheets[own[s]].rings;
        Box box;

        for (size_t i = 0; i + 1 < rings[0].size(); i++)
            box.add(rings[0][i]);

        Point3 corner{0, 0, 0};

        if (rings[0].size() > 1)
            corner = box.lo;

        run.corner.push_back({corner.x + move.x, corner.y + move.y, corner.z});
        in.sheet_sizes.push_back(append_open(rings[0], corner, in.sheet_xy));
        in.sheet_hole_counts.push_back(static_cast<int>(rings.size()) - 1);

        for (size_t h = 1; h < rings.size(); h++)
            in.sheet_hole_sizes.push_back(append_open(rings[h], corner, in.sheet_hole_xy));
    }
}

NfpOptions NestJob::nfp_options(const on_nfp_settings& settings, bool wide, int work) const {
    NfpOptions options{}; // fields appended later keep their default (0)

    if (wide && engine_own.nfp_options)
        options = *engine_own.nfp_options;

    const bool own_options = wide && engine_own.nfp_options;
    const bool rows = !own_options || options.blocks;
    options.structSize = static_cast<int>(sizeof(NfpOptions));

    // The regular rows of equal parts hardly depend on the start: once per order of the sheets is
    // enough.
    if (!(settings.tidy & 2) || !rows)
        options.blocks = 0;
    else if (attempt.sheets != SheetOrder::as_best)
        options.blocks = 1;
    else
        options.blocks = 2;

    // Denser at the same processor time with the gravity placement; box and squeeze lose on some
    // jobs (branch research, src/cpp/nfp/RESEARCH_NOTES.md, "extendedSearch in the interfaces").
    // The engine leaves it out with a strict order.
    const bool gravity = std::clamp(settings.placement, 0, 3) == 1;
    options.extendedSearch = options.extendedSearch || (wide && gravity);

    options.startOrder = attempt.parts;

    if (own_options) {
        options.workLimit = 0;
        return options;
    }

    options.inputOrder = settings.input_order != 0;

    if (settings.input_order == 2)
        options.inputOrder = 2;

    options.skipHoles = settings.use_holes == 0;
    options.tidy = (settings.tidy & 1) != 0;
    options.exactFit = 1; // parts that fill the sheet exactly are placed
    options.workLimit = work;
    options.thinOutlines = 1; // circles and free curves with fewer points, never smaller

    return options;
}

NfpParams NestJob::nfp_params_of(
    const on_nfp_settings& settings, bool wide, const NfpRun& run
) const {
    if (!wide || !engine_own.nfp)
        return nfp_params(settings, attempt.seed, run.enlarged);

    NfpParams params = *engine_own.nfp;
    params.seed = attempt.seed;
    params.spacing = 0;
    params.sheetSpacing = 0;
    params.maxSheets = 0;

    // With exact outlines the tolerance only drops points closer than 1 % of it to a line. That is
    // a fixed length, too much for parts drawn in metres.
    if (params.exactNfp)
        for (int g : run.order) {
            const Box box = box_of(groups[g].rings[0]);
            params.curveTolerance = std::min(
                params.curveTolerance, 1e-3 * std::hypot(box.hi.x - box.lo.x, box.hi.y - box.lo.y)
            );
        }

    params.curveTolerance *= run.enlarged;

    return params;
}

/// From now on the preview looks at this run.
void NestJob::show_live(int batch, bool wide, const NfpRun& run) {
    std::lock_guard<std::mutex> lock(live_mutex);

    if (!copy) {
        nfp_cancel_reset();
        nfp_capi::clearPolled(); // or the preview shows the solve before until the engine starts
    }

    live_run = run;
    live_batch = batch;
    live_after = !wide;
    running = true;
}

// One batch through the NFP engine.
std::vector<Instance> NestJob::nfp_batch(
    int batch,
    const on_nfp_settings& settings,
    bool wide,
    double seconds,
    int work,
    const std::set<int>* only
) {
    NfpRun run;
    NfpInput in;
    add_nfp_parts(
        batch,
        settings,
        run,
        in
    );
    add_nfp_sheets(
        batch,
        only,
        run,
        in
    );

    if (run.order.empty() || run.sheets.empty())
        return read_nfp(run, {}, {}, {}, {}, {});

    run.enlarged = nfp_enlargement(in.sheet_xy);

    if (run.enlarged != 1.0)
        in.enlarge(run.enlarged);

    const NfpOptions options = nfp_options(settings, wide, work);
    NfpParams params = nfp_params_of(settings, wide, run);
    params.timeBudgetSecs = std::max(0.0, seconds); // 0: the generations alone end the search
    const int n = run.instance_count;
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> angle(n);
    std::vector<int> sheet(n, -1);
    std::vector<int> part(n, -1);
    int sheets_used = 0;
    int code;
    double fit = 0.0;
    show_live(batch, wide, run);

    struct Finish {
        NestJob& job;

        ~Finish() {
            std::lock_guard<std::mutex> lock(job.live_mutex);
            job.running = false;
        }
    };

    {
        Finish finish{*this};
        code = nfp_nest_ex(
            static_cast<int>(run.order.size()),
            ptr(in.part_sizes),
            ptr(in.part_xy),
            ptr(in.quantities),
            ptr(in.rotations),
            ptr(in.hole_counts),
            ptr(in.hole_sizes),
            ptr(in.hole_xy),
            static_cast<int>(run.sheets.size()),
            ptr(in.sheet_sizes),
            ptr(in.sheet_xy),
            ptr(in.sheet_hole_counts),
            ptr(in.sheet_hole_sizes),
            ptr(in.sheet_hole_xy),
            &params,
            &options,
            tx.data(),
            ty.data(),
            angle.data(),
            sheet.data(),
            part.data(),
            &sheets_used,
            &fit
        );
    }

    if (code < 0)
        throw std::runtime_error("The NFP engine rejected the input.");

    best_fitness = fit;

    return read_nfp(
        run,
        tx,
        ty,
        angle,
        sheet,
        part
    );
}

/// Engine output to one entry per copy, group after group. The engine names a part per entry; the
/// k-th entry of a part is its k-th copy.
std::vector<Instance> NestJob::read_nfp(
    const NfpRun& run,
    const std::vector<double>& tx,
    const std::vector<double>& ty,
    const std::vector<double>& angle,
    const std::vector<int>& sheet,
    const std::vector<int>& part
) const {
    std::vector<std::vector<Instance>> by_part(run.order.size());

    for (size_t k = 0; k < tx.size(); k++) {
        const int p = part[k];
        const int s = sheet[k];

        if (p < 0 || p >= static_cast<int>(run.order.size()))
            continue;

        const int g = run.order[p];

        if (static_cast<int>(by_part[p].size()) >= groups[g].copies)
            continue;

        if (s < 0 || s >= static_cast<int>(run.sheets.size())) {
            by_part[p].push_back({g, -1, IDENTITY});
            continue;
        }

        const Point3& corner = run.corner[s];
        by_part[p].push_back(
            {g, run.sheets[s],
                turn_about_first(
                    groups[g].rings[0][0],
                    angle[k] * PI / 180.0,
                    false,
                    tx[k] / run.enlarged + corner.x,
                    ty[k] / run.enlarged + corner.y,
                    0.0
                )}
        );
    }

    std::vector<size_t> parts(run.order.size());

    for (size_t p = 0; p < parts.size(); p++)
        parts[p] = p;

    std::sort(parts.begin(), parts.end(), [&](size_t a, size_t b) {
        return run.order[a] < run.order[b];
    });
    std::vector<Instance> all;

    for (size_t p : parts) {
        const int g = run.order[p];
        by_part[p].resize(groups[g].copies, Instance{g, -1, IDENTITY});
        all.insert(all.end(), by_part[p].begin(), by_part[p].end());
    }

    return all;
}

std::vector<Instance> NestJob::nfp_layout() const {
    const int n = live_run.instance_count;
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> angle(n);
    std::vector<int> sheet(n, -1);
    std::vector<int> part(n, -1);
    int sheets_used = 0;
    std::vector<Instance> shown;

    if (nfp_poll_layout(
            n,
            tx.data(),
            ty.data(),
            angle.data(),
            sheet.data(),
            part.data(),
            &sheets_used
        ) > 0)
        shown = read_nfp(
            live_run,
            tx,
            ty,
            angle,
            sheet,
            part
        );

    // of a further attempt only what is better, and the other batches as they are so far
    if (live_batch < static_cast<int>(kept.size()) &&
        (shown.empty() || !better(value(live_batch, shown), kept[live_batch].value)))
        shown = kept[live_batch].parts;

    for (int b = 0; b < static_cast<int>(kept.size()); b++)
        if (b != live_batch)
            shown.insert(shown.end(), kept[b].parts.begin(), kept[b].parts.end());

    return shown;
}

} // namespace on_core
