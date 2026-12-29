#include <algorithm>
#include <cmath>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "attempts.h"
#include "sheet_layout.h"
#include "job_tools.h"

namespace on_core {

int batch_ranges(
    int branch_count,
    const int* groups_per_branch,
    int* out_batch,
    int* out_local
) {
    int batch = 0;
    int group = 0;

    for (int b = 0; b < branch_count; b++) {
        for (int k = 0; k < groups_per_branch[b]; k++, group++) {
            out_batch[group] = batch;
            out_local[group] = k;
        }

        if (groups_per_branch[b] > 0)
            batch++;
    }

    if (batch >= 2)
        return batch;

    return 0;
}

void NestJob::add_sheet(SheetEntry sheet) {
    restore_given();

    if (sheet.set < 0)
        reject("Negative sheet set.");

    sheet_sets = std::max(sheet_sets, sheet.set + 1);
    sheets.push_back(std::move(sheet));
}

void NestJob::add_group(GroupEntry group) {
    restore_given();

    if (group.batch < 0 || (!groups.empty() && group.batch < groups.back().batch))
        reject("Batches must be added in order.");

    if (group.rings[0].empty())
        reject("A part without outline.");

    batches = std::max(batches, group.batch + 1);
    groups.push_back(std::move(group));
}

std::vector<int> SearchInput::sheets_of_batch(int batch) const {
    const int set = std::min(batch, sheet_sets - 1);
    std::vector<int> found;

    for (int i = 0; i < static_cast<int>(sheets.size()); i++)
        if (sheets[i].set == set)
            found.push_back(i);

    return found;
}

Point3 SearchInput::batch_move(int batch) const {
    const int extra = batch - (sheet_sets - 1);

    if (sheet_sets == 0 || extra <= 0)
        return {0, 0, 0};

    Box all;
    Box own;
    bool any = false;

    for (int s = 0; s < static_cast<int>(sheets.size()); s++) {
        const std::vector<Point3> outline = outline_as_drawn(s);
        all.add(outline);

        if (sheets[s].set == sheet_sets - 1) {
            own.add(outline);
            any = true;
        }
    }

    if (!any)
        return {0, 0, 0};

    const double width = own.hi.x - own.lo.x;
    const double gap = 0.03 * std::hypot(width, own.hi.y - own.lo.y) + 2 * sheet_edge;

    if (rows)
        return {0, all.lo.y - gap - own.hi.y - (extra - 1) * (own.hi.y - own.lo.y + gap), 0};

    return {all.hi.x + gap - own.lo.x + (extra - 1) * (width + gap), 0, 0};
}

// ---- NFP engine ---------------------------------------------------------------------------------

LayoutValue SearchInput::value(int batch, const std::vector<Instance>& parts) const {
    std::vector<const SheetEntry*> own;

    for (int s : sheets_of_batch(batch))
        own.push_back(&sheets[s]);

    return layout_value(
        parts,
        groups,
        own,
        batch_move(batch)
    );
}

void NestJob::stop() {
    stop_requested = true;
    std::lock_guard<std::mutex> lock(live_mutex);

    for (const std::unique_ptr<NestJob>& job : beside)
        job->stop_requested = true;

    if (running || !beside.empty())
        nfp_cancel(); // never cancels a solve of another job

    if (cancel_engine)
        cancel_engine();
}

bool NestJob::progress(
    int& batch,
    int& attempt,
    long long& generation,
    double& fitness
) {
    std::lock_guard<std::mutex> lock(live_mutex);
    batch = live_batch;
    attempt = live_attempt;

    // nfp_nest_ex clears the cancel flag when it starts, which can swallow a stop that came just
    // before.
    if (stop_requested && (running || !beside.empty()))
        nfp_cancel();

    if (solving && counts_rounds && (!running || live_after)) {
        generation = rounds_before + (poll_rounds ? poll_rounds() : 0);
        return true;
    }

    generation = rounds_before;

    if (!running)
        return false;

    generation = nfp_progress();
    fitness = nfp_fitness();

    return true;
}

int NestJob::live(int max_out, int* out_groups, on_placement* at) {
    std::lock_guard<std::mutex> lock(live_mutex);

    if (!running && !solving)
        return 0;

    int count = 0;

    for (const Instance& i : layout_now()) {
        if (i.sheet < 0)
            continue;

        if (count < max_out) {
            out_groups[count] = i.group;
            at[count] = as_drawn(i, i.sheet);
        }

        count++;
    }

    if (count > max_out)
        return -count;

    return count;
}

// ---- collision engine ---------------------------------------------------------------------------

void NestJob::flatten(int batch, on_flat& out) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    if (static_cast<int>(flats.size()) < std::max(1, batches))
        flats.resize(std::max(1, batches));

    FlatBatch f;

    for (int g = 0; g < static_cast<int>(groups.size()); g++) {
        const GroupEntry& group = groups[g];

        if (group.batch != batch)
            continue;

        const std::vector<std::vector<Point3>> local = local_rings(group);

        for (int c = 0; c < std::max(1, group.copies); c++) {
            f.groups.push_back(g);
            f.part_sizes.push_back(append_all(local[0], f.part_xy));
            f.part_rotations.push_back(std::max(0, group.rotations));
            f.part_hole_counts.push_back(static_cast<int>(local.size()) - 1);

            for (size_t h = 1; h < local.size(); h++)
                f.part_hole_sizes.push_back(append_all(local[h], f.part_hole_xy));
        }
    }

    const std::vector<int> own = sheets_of_batch(batch);

    for (int s : own) {
        const std::vector<std::vector<Point3>>& rings = sheets[s].rings;
        std::vector<double> outline;
        f.sheet_sizes.push_back(append_all(rings[0], outline));
        f.sheet_xy.insert(f.sheet_xy.end(), outline.begin(), outline.end());

        for (size_t h = 1; h < rings.size(); h++)
            f.sheet_hole_sizes.push_back(append_all(rings[h], f.sheet_hole_xy));

        // The engine packs into the bounding box, so what the outline leaves of it becomes keep-out
        // holes.
        const std::vector<std::vector<double>> frame =
            frame_keepouts(static_cast<int>(rings[0].size()), outline.data());

        for (const std::vector<double>& piece : frame) {
            f.sheet_hole_sizes.push_back(static_cast<int>(piece.size() / 2));
            f.sheet_hole_xy.insert(f.sheet_hole_xy.end(), piece.begin(), piece.end());
        }

        f.sheet_hole_counts.push_back(static_cast<int>(rings.size() - 1 + frame.size()));
    }

    FlatBatch& k = flats[batch];
    k = std::move(f);
    out = {static_cast<int>(k.groups.size()),
        static_cast<int>(own.size()),
        ptr(k.part_sizes),
        ptr(k.part_xy),
        ptr(k.part_rotations),
        ptr(k.sheet_sizes),
        ptr(k.sheet_xy),
        ptr(k.sheet_hole_counts),
        ptr(k.sheet_hole_sizes),
        ptr(k.sheet_hole_xy),
        ptr(k.part_hole_counts),
        ptr(k.part_hole_sizes),
        ptr(k.part_hole_xy)};
}

std::vector<Instance> NestJob::place(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) const {
    if (batch < 0 || batch >= static_cast<int>(flats.size()))
        reject("Flatten the batch first.");

    const std::vector<int> own = sheets_of_batch(batch);
    std::vector<Point3> corner;
    const Point3 move = batch_move(batch);

    for (int s : own) {
        const Point3 lo = box_of(sheets[s].rings[0]).lo;
        corner.push_back({lo.x + move.x, lo.y + move.y, lo.z});
    }

    std::vector<Instance> all = flats[batch].before;

    for (size_t f = 0; f < flats[batch].groups.size(); f++) {
        const int g = flats[batch].groups[f];
        int s;

        if (sheet[f] < 0)
            s = -1;
        else
            s = sheet[f] + flats[batch].first_sheet;

        if (s < 0 || s >= static_cast<int>(own.size())) {
            all.push_back({g, -1, IDENTITY});
            continue;
        }

        all.push_back(
            {g, s,
                turn_about_first(
                    groups[g].rings[0][0],
                    angle[f],
                    mirrored && mirrored[f],
                    tx[f] + corner[s].x,
                    ty[f] + corner[s].y,
                    corner[s].z
                )}
        );
    }

    // the result goes group after group, also when the groups were handed over by rank
    std::stable_sort(all.begin(), all.end(), [](const Instance& a, const Instance& b) {
        return a.group < b.group;
    });

    return all;
}

void NestJob::set_result(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    int sheets_used,
    const int* mirrored
) {
    EngineResult r{place(
                       batch,
                       tx,
                       ty,
                       angle,
                       sheet,
                       mirrored
                   ),
        sheets_used, true};

    if (engine_results.size() < flats.size())
        engine_results.resize(flats.size());

    engine_results[batch] = std::move(r);
}

std::vector<char> NestJob::shown_sheets(int batch, const std::vector<int>& own, bool copied) const {
    const EngineResult& r = engine_results[batch];
    const bool one = batches <= 1;
    std::vector<char> shown(own.size(), !copied);

    if (!one)
        for (size_t s = 0; s < own.size(); s++)
            if (sheets[own[s]].spare)
                shown[s] = 0;

    int last = std::max(1, r.sheets_used) - 1;

    for (const Instance& i : r.parts) {
        if (i.sheet < 0)
            continue;

        last = std::max(last, i.sheet);
        shown[i.sheet] = 1;
    }

    if (one)
        for (size_t s = last + 1; s < own.size(); s++)
            shown[s] = 0;

    return shown;
}

void NestJob::add_result(int batch, const std::vector<int>& position) {
    const EngineResult& r = engine_results[batch];

    if (r.given) {
        solved++;

        for (Instance i : r.parts) {
            if (i.sheet >= 0)
                i.sheet = position[i.sheet];

            instances.push_back(i);
        }

        return;
    }

    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (groups[g].batch == batch)
            instances.insert(
                instances.end(), std::max(1, groups[g].copies), Instance{g, -1, IDENTITY}
            );
}

void NestJob::assemble() {
    instances.clear();
    used.clear();
    solved = 0;
    const int count = std::max(1, batches);
    engine_results.resize(count);
    int offset = 0;
    Box all_sheets;
    bool any_sheet = false;

    for (int b = 0; b < count; b++) {
        const std::vector<int> own = sheets_of_batch(b);
        const bool copied = b >= sheet_sets || (rows && count > 1);
        const std::vector<char> shown = shown_sheets(b, own, copied);
        std::vector<int> position(own.size(), -1);
        const Point3 move = batch_move(b);

        for (size_t s = 0; s < own.size(); s++) {
            const Box box = box_of(outline_as_drawn(own[s]));

            if (shown[s] || !(copied || sheets[own[s]].spare)) {
                all_sheets.add({box.lo.x + move.x, box.lo.y + move.y, box.lo.z});
                all_sheets.add({box.hi.x + move.x, box.hi.y + move.y, box.hi.z});
                any_sheet = true;
            }

            if (!shown[s])
                continue;

            position[s] = offset++;
            used.push_back({std::min(b, sheet_sets - 1), static_cast<int>(s), b});
        }

        add_result(b, position);
    }

    assembled = true;
    shown_box.clear();

    if (any_sheet)
        shown_box = {all_sheets.lo.x,
            all_sheets.lo.y,
            all_sheets.lo.z,
            all_sheets.hi.x,
            all_sheets.hi.y,
            all_sheets.hi.z};

    park_left_out();
}

/// A sheet that a search has opened after assemble(): the copies without a sheet lie beside it too.
void NestJob::show_sheet(int batch, int index) {
    const Box box = box_of(sheets[sheets_of_batch(batch)[index]].rings[0]);
    const Point3 move = batch_move(batch);
    const double low[] = {box.lo.x + move.x, box.lo.y + move.y, box.lo.z};
    const double high[] = {box.hi.x + move.x, box.hi.y + move.y, box.hi.z};

    if (shown_box.empty())
        shown_box = {low[0],
            low[1],
            low[2],
            high[0],
            high[1],
            high[2]};

    for (int k = 0; k < 3; k++) {
        shown_box[k] = std::min(shown_box[k], low[k]);
        shown_box[k + 3] = std::max(shown_box[k + 3], high[k]);
    }
}

/// The copies without a sheet lie in a row to the right of all sheets.
void NestJob::park_left_out() {
    std::vector<double> boxes;
    std::vector<Instance*> left_out;

    for (Instance& i : instances) {
        if (i.sheet >= 0)
            continue;

        const std::vector<Point3>& outer = groups[i.group].rings[0];
        Box box;

        for (const Point3& p : outer)
            box.add(minus(p, outer[0]));

        boxes.insert(
            boxes.end(), {box.lo.x,
                             box.lo.y,
                             box.hi.x,
                             box.hi.y}
        );
        left_out.push_back(&i);
    }

    std::vector<double> moves(2 * left_out.size());
    overflow_row(
        shown_box.empty() ? nullptr : shown_box.data(),
        static_cast<int>(left_out.size()),
        boxes.data(),
        moves.data()
    );

    for (size_t k = 0; k < left_out.size(); k++)
        left_out[k]->at = turn_about_first(
            groups[left_out[k]->group].rings[0][0],
            0.0,
            false,
            moves[2 * k],
            moves[2 * k + 1],
            0.0
        );
}

/// The engines count angles in single precision. A part with a limit gets the multiple of its step
/// that is meant. Then the turns for a grain are put back.
std::vector<Instance> NestJob::exact_result() const {
    std::vector<Instance> all = instances;

    for (Instance& i : all)
        i = shown(exact(i));

    return all;
}

Instance NestJob::exact(Instance i) const {
    const int n = groups[i.group].rotations;

    if (i.sheet < 0 || (n < 1 && allowed_angles.empty()))
        return i;

    const on_placement& m = i.at;
    const Point3& first = groups[i.group].rings[0][0];
    const bool mirrored = m.m00 * m.m11 - m.m01 * m.m10 < 0.0;
    double angle;

    if (mirrored)
        angle = std::atan2(-m.m10, -m.m00);
    else
        angle = std::atan2(m.m10, m.m00);

    double meant = std::round(angle * n / (2.0 * PI)) * 2.0 * PI / std::max(1, n);

    if (n < 1)
        for (size_t k = 0; k < allowed_angles.size(); k++) {
            const double near = angle - std::remainder(angle - allowed_angles[k], 2.0 * PI);

            if (k == 0 || std::fabs(near - angle) < std::fabs(meant - angle))
                meant = near;
        }

    const double off = std::fabs(meant - angle);

    if (off > 1e-13 && off < 1e-5)
        i.at = turn_about_first(
            first,
            meant,
            mirrored,
            m.m00 * first.x + m.m01 * first.y + m.tx,
            m.m10 * first.x + m.m11 * first.y + m.ty,
            first.z + m.tz
        );

    return i;
}

// ---- constructive engine ------------------------------------------------------------------------

} // namespace on_core
