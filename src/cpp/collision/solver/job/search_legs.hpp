// np_nest_multi: several searches at a fixed number of sheets one after the other, each from the
// state of the one before, with a file from which a stopped run goes on.
#pragma once
#include "insert_parts.hpp"
#include <cstdio>
#include <iostream>
#include <limits>
#include <string>

namespace nest_physics {

/// A layout in the frame of the caller.
struct GivenLayout {
    std::vector<int> sheet; // -1 = not placed
    std::vector<double> tx;
    std::vector<double> ty;
    std::vector<double> angle;
    int sheets_used = 0;
    int overlaps = 0; // np_last_quality
    int outside = 0;
    int cancelled = 0;
    int demoted = 0;
    bool known = false; // holds something

    explicit GivenLayout(usize parts)
        : sheet(parts, -1), tx(parts, 0.0), ty(parts, 0.0), angle(parts, 0.0) {
    }
};

/// Settings of a search in several steps.
struct LegSettings {
    int flags; // bit 0: go on from the layout with the largest valid subset, not from the least-loss one;
               // bit 3: a step of another solve, limited by work: it prints nothing
    int legs;         // searches in all, those of the file included
    const char* file; // may be null
};

/// Repeats the search, each time from the layout reached so far.
class LegSearch {
    const NestInput& in;
    const LegSettings& settings;
    const usize count;
    const double sheet_width;
    const double sheet_height;
    const std::vector<double> area; // of every part: ranks layouts in which parts are missing
    NpParams params;                // of the search that runs
    GivenLayout state;              // where the next search goes on, and the result
    GivenLayout best;
    int legs_done = 0;
    bool solved = false;  // every part is placed
    bool stopped = false; // np_cancel ended the last search

    struct Placed {
        double area = 0.0;
        int parts = 0;
    };

    /// Shoelace formula on the rings as given.
    static std::vector<double> outline_areas(const NestInput& in) {
        std::vector<double> areas((usize)in.part_count, 0.0);
        const double* ring = in.part_xy;

        for (int i = 0; i < in.part_count; ++i) {
            const int size = in.part_sizes[i];
            double twice = 0.0;

            for (int a = 0; a < size; ++a) {
                const int b = (a + 1) % size;
                twice += ring[2 * a] * ring[2 * b + 1] - ring[2 * b] * ring[2 * a + 1];
            }

            areas[(usize)i] = std::fabs(twice) * 0.5;
            ring += 2 * std::max(size, 0);
        }

        return areas;
    }

    bool quiet() const {
        return (settings.flags & 8) != 0;
    }

    /// Number and area of the placed parts.
    Placed placed(const GivenLayout& layout) const {
        Placed sum;

        for (usize i = 0; i < count; ++i)
            if (layout.sheet[i] >= 0) {
                sum.area += area[i];
                ++sum.parts;
            }

        return sum;
    }

    /// A part that comes back where it went in, but for the rounding of the solver to single
    /// precision, gets exactly the pose it had: a layout packed to the clearance has no room for
    /// rounding.
    void undo_rounding(GivenLayout& layout, const GivenLayout& before) const {
        const auto step = [](double v) {
            const f32 f = (f32)std::fabs(v);
            return (double)(std::nextafter(f, std::numeric_limits<f32>::infinity()) - f);
        };

        for (usize i = 0; i < count; ++i) {
            if (layout.sheet[i] < 0 || layout.sheet[i] != before.sheet[i])
                continue;

            const double largest = std::max(
                {std::fabs(before.tx[i]),
                    std::fabs(before.ty[i]),
                    sheet_width,
                    sheet_height}
            );
            const double far = 4.0 * step(largest);
            const double turn = 4.0 * step(std::max(std::fabs(before.angle[i]), 1.0));

            if (std::fabs(layout.tx[i] - before.tx[i]) > far ||
                std::fabs(layout.ty[i] - before.ty[i]) > far ||
                std::fabs(layout.angle[i] - before.angle[i]) > turn)
                continue;

            layout.tx[i] = before.tx[i];
            layout.ty[i] = before.ty[i];
            layout.angle[i] = before.angle[i];
        }
    }

    /// One solve from `state`. `emit`: no search, the state in which the last one stopped goes
    /// through the output.
    int solve(GivenLayout& layout, int flags, bool emit) {
        const int* from;

        if (state.known && !emit)
            from = state.sheet.data();
        else
            from = nullptr;

        const MultiSeed start{from,
            state.tx.data(),
            state.ty.data(),
            state.angle.data(),
            flags,
            emit};
        NestInput job = in;
        job.params = &params;
        job.multi = &start;
        const int result = nest(
            job, {layout.tx.data(),
                     layout.ty.data(),
                     layout.angle.data(),
                     layout.sheet.data(),
                     &layout.sheets_used}
        );
        layout.overlaps = g_q_overlap_pairs.load();
        layout.outside = g_q_out_of_bounds.load();
        layout.cancelled = g_q_cancelled.load();
        layout.demoted = g_q_demoted.load();

        return result;
    }

    /// The valid part of the start is the layout to beat.
    void rate_start() {
        GivenLayout layout(count);

        if (solve(layout, 4, false) == NEST_OK) {
            undo_rounding(layout, state);
            const int parts = placed(layout).parts;

            if (layout.overlaps == 0 && layout.outside == 0 && parts > 0) {
                best = layout;
                best.known = true;
                solved = parts == in.part_count;
            }

            if (!quiet())
                std::cerr << "[ms] incumbent: valid part holds " << parts << "/" << in.part_count
                          << " parts\n";
        }

        g_ms_resume = Sheets();
    }

    /// Keeps a valid layout with more parts or area.
    void keep_if_better(const GivenLayout& layout, bool valid) {
        const Placed now = placed(layout);
        const Placed before = placed(best);

        if (!valid)
            return;

        solved = solved || now.parts == in.part_count;

        if (!best.known || solved || now.area > before.area ||
            (now.area == before.area && now.parts > before.parts)) {
            best = layout;
            best.known = true;
        }
    }

    /// Runs one search and keeps the state it ends in, to go on from there.
    void take_state_of_search() {
        GivenLayout layout(count);

        if (solve(layout, settings.flags, true) != NEST_BAD_INPUT && placed(layout).parts > 0) {
            if (state.known)
                undo_rounding(layout, state);

            state = layout;
            state.known = true;
        }

        g_ms_resume = Sheets();
    }

    /// False: the input is not one for this search.
    bool run_leg() {
        params.seed = (int)((unsigned)in.params->seed + 7919u * (unsigned)legs_done);
        GivenLayout layout(count);
        const int result = solve(layout, settings.flags, false);

        if (result == NEST_BAD_INPUT)
            return false;

        if (state.known)
            undo_rounding(layout, state);

        keep_if_better(layout, result == NEST_OK && layout.overlaps == 0 && layout.outside == 0);
        take_state_of_search();
        ++legs_done;
        write_file();

        if (!quiet())
            std::cerr << "[ms] leg " << legs_done << "/" << settings.legs << ": valid layout "
                      << placed(layout).parts << "/" << in.part_count << " parts, best "
                      << placed(best).parts << "/" << in.part_count << (solved ? ", SOLVED" : "")
                      << "\n";

        stopped = layout.cancelled == 1;

        if (stopped)
            best.cancelled = 1;

        return true;
    }

    // ---- the file ----

    bool has_file() const {
        return settings.file && *settings.file;
    }

    /// Reads a layout from a file.
    bool read_layout(std::FILE* f, GivenLayout& layout) const {
        for (usize i = 0; i < count; ++i)
            if (std::fscanf(
                    f,
                    "%d %lf %lf %lf",
                    &layout.sheet[i],
                    &layout.tx[i],
                    &layout.ty[i],
                    &layout.angle[i]
                ) != 4 ||
                layout.sheet[i] >= in.sheet_count)
                return false;

        layout.known = true;

        return true;
    }

    /// Optional: how far each sheet was narrowed at a time (solver/multi_sheet.hpp).
    void read_steps(std::FILE* f) const {
        int sheets = 0;

        if (std::fscanf(f, " steps %d", &sheets) != 1 || sheets != in.sheet_count)
            return;

        std::vector<f32> steps((usize)sheets);

        for (f32& v : steps)
            if (std::fscanf(f, "%f", &v) != 1)
                return;

        g_ms_step_carry = steps;
    }

    /// Goes on from the file when it belongs to a job with as many parts and sheets.
    void read_file() {
        std::FILE* f;

        if (has_file())
            f = std::fopen(settings.file, "r");
        else
            f = nullptr;

        if (!f)
            return;

        int version = 0;
        int parts = 0;
        int sheets = 0;
        int done = 0;
        int was_solved = 0;
        int used = 0;
        GivenLayout file_state(count);
        GivenLayout file_best(count);

        if (std::fscanf(
                f,
                "opennest-multisheet-checkpoint %d parts %d sheets %d legs %d solved %d best_sheets %d",
                &version,
                &parts,
                &sheets,
                &done,
                &was_solved,
                &used
            ) == 6 &&
            version == 1 && parts == in.part_count && sheets == in.sheet_count &&
            read_layout(f, file_state) && read_layout(f, file_best)) {
            read_steps(f);
            state = file_state;
            best = file_best;
            best.sheets_used = used;
            legs_done = done;
            solved = was_solved != 0;
            std::cerr << "[ms] resumed from " << settings.file << ": " << done
                      << " legs done, best layout holds " << placed(best).parts << "/"
                      << in.part_count << " parts\n";
        }

        std::fclose(f);
    }

    /// Written beside the old file and then put in its place: there is never half a file.
    void write_file() const {
        if (!has_file())
            return;

        const std::string beside = std::string(settings.file) + ".tmp";
        std::FILE* f = std::fopen(beside.c_str(), "w");

        if (!f)
            return;

        std::fprintf(
            f,
            "opennest-multisheet-checkpoint 1 parts %d sheets %d legs %d solved %d best_sheets %d\n",
            in.part_count,
            in.sheet_count,
            legs_done,
            solved ? 1 : 0,
            best.sheets_used
        );

        for (const GivenLayout* l : {&state, &best})
            for (usize i = 0; i < count; ++i)
                std::fprintf(
                    f,
                    "%d %.17g %.17g %.17g\n",
                    l->sheet[i],
                    l->tx[i],
                    l->ty[i],
                    l->angle[i]
                );

        if (g_ms_step_carry.size() == (usize)in.sheet_count) {
            std::fprintf(f, "steps %d", in.sheet_count);

            for (f32 v : g_ms_step_carry)
                std::fprintf(f, " %.9g", (double)v);

            std::fprintf(f, "\n");
        }

        if (std::fclose(f) == 0)
            std::rename(beside.c_str(), settings.file);
    }

    /// Writes a layout to the output.
    static void write(const GivenLayout& layout, const NestOutput& out) {
        for (usize i = 0; i < layout.sheet.size(); ++i) {
            if (out.sheet)
                out.sheet[i] = layout.sheet[i];

            if (out.tx)
                out.tx[i] = layout.tx[i];

            if (out.ty)
                out.ty[i] = layout.ty[i];

            if (out.angle)
                out.angle[i] = layout.angle[i];
        }

        if (out.sheets_used)
            *out.sheets_used = layout.sheets_used;
    }

public:
    LegSearch(
        const NestInput& in_,
        const LegSettings& settings_,
        double width,
        double height
    )
        : in(in_),
          settings(settings_),
          count((usize)in_.part_count),
          sheet_width(width),
          sheet_height(height),
          area(outline_areas(in_)),
          params(*in_.params),
          state(count),
          best(count) {
        params.fit_mode = 0;
        params.n_starts = 1;
        params.max_sheets = in.sheet_count;
        const MultiSeed& start = *in.multi;

        if (!start.sheet)
            return;

        state.known = true;
        state.sheet.assign(start.sheet, start.sheet + count);
        state.tx.assign(start.tx, start.tx + count);
        state.ty.assign(start.ty, start.ty + count);
        state.angle.assign(start.angle, start.angle + count);
    }

    /// 0: every part is placed without an overlap. `out_state`: where a further search can go on.
    int run(const NestOutput& out, const NestOutput& out_state) {
        g_ms_step_carry.clear();
        read_file();

        if (state.known && !best.known)
            rate_start();

        while (legs_done < settings.legs && !solved && !stopped)
            if (!run_leg())
                return NEST_BAD_INPUT;

        write(best, out);
        write(state, out_state);
        const int unplaced = in.part_count - placed(best).parts;
        g_q_overlap_pairs.store(best.overlaps);
        g_q_out_of_bounds.store(best.outside);
        g_q_unplaced.store(unplaced);
        g_q_cancelled.store(best.cancelled);
        g_q_demoted.store(best.demoted);

        if (best.known && unplaced == 0 && best.overlaps == 0 && best.outside == 0)
            return NEST_OK;

        return NEST_FAILED;
    }
};

/// The size of the sheets. False when they differ: here they are the equal columns of one strip.
inline bool common_sheet_size(const NestInput& in, double& width, double& height) {
    const double* at = in.sheet_xy;

    for (int s = 0; s < in.sheet_count; ++s) {
        double x0 = 1e300;
        double x1 = -1e300;
        double y0 = 1e300;
        double y1 = -1e300;

        for (int k = 0; k < in.sheet_sizes[s]; ++k, at += 2) {
            x0 = std::min(x0, at[0]);
            x1 = std::max(x1, at[0]);
            y0 = std::min(y0, at[1]);
            y1 = std::max(y1, at[1]);
        }

        if (s == 0) {
            width = x1 - x0;
            height = y1 - y0;
        } else if (std::fabs((x1 - x0) - width) > 1e-6 * width ||
                   std::fabs((y1 - y0) - height) > 1e-6 * height) {
            return false;
        }
    }

    return true;
}

/// True when the input allows a search in steps.
inline bool can_search_legs(const NestInput& in, const NestOutput& out) {
    const MultiSeed& start = *in.multi;

    if (in.part_count <= 0 || in.sheet_count <= 0 || !in.params)
        return false;

    if (!in.part_sizes || !in.part_xy || !in.sheet_sizes || !in.sheet_xy)
        return false;

    if (!out.tx || !out.ty || !out.angle || !out.sheet)
        return false;

    if (!has_budget(*in.params))
        return false;

    if (!start.sheet)
        return true;

    if (!start.tx || !start.ty || !start.angle)
        return false;

    for (int i = 0; i < in.part_count; ++i) {
        if (start.sheet[i] >= in.sheet_count)
            return false;

        if (start.sheet[i] < 0)
            continue;

        if (!std::isfinite(start.tx[i]) || !std::isfinite(start.ty[i]) ||
            !std::isfinite(start.angle[i]))
            return false;
    }

    return true;
}

/// Checks the input and runs the search in steps.
inline int search_in_legs(
    const NestInput& in,
    const LegSettings& settings,
    const NestOutput& out,
    const NestOutput& out_state
) {
    double width = 0.0;
    double height = 0.0;

    if (!can_search_legs(in, out) || !common_sheet_size(in, width, height))
        return NEST_BAD_INPUT;

    return LegSearch(
        in,
        settings,
        width,
        height
    )
        .run(out, out_state);
}

} // namespace nest_physics
