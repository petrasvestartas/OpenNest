// The best layout so far while a solve runs, for np_poll_layout on another thread.
#pragma once
#include "finish.hpp"

namespace nest_physics {

// How many times larger than the job as given the solver works (enlarged_job.hpp).
inline std::atomic<double> g_unit_times{1.0};

// What turns a part of the solver into one of the input: its number and its centre there. Belongs
// to the lock of g_live. The browser version reads both (tools/web/collision_web.cpp).
inline std::vector<int> g_poll_orig_index;
inline std::vector<Point> g_poll_craw;

/// Opens the preview for as long as it exists.
class LivePreview {
public:
    explicit LivePreview(const PreparedParts& prepared) {
        std::lock_guard<std::mutex> lock(g_live.mtx);
        g_poll_orig_index = prepared.input_index;
        g_poll_craw = prepared.centre;
        g_live.items.clear();
        g_live.done.clear();
        g_live.gen = 0;
        g_live.col_pitch = 0.0f; // the width of a sheet; bin_pack_columns sets its own
        g_live.active = true;
    }

    ~LivePreview() {
        std::lock_guard<std::mutex> lock(g_live.mtx);
        g_live.active = false;
    }

    LivePreview(const LivePreview&) = delete;
    LivePreview& operator=(const LivePreview&) = delete;
};

/// Writes one part of the preview. False when `out` has no entry for it.
inline bool write_live(
    usize part,
    const RigidTransform& placed,
    int sheet,
    int part_count,
    const NestOutput& out
) {
    if (part >= g_poll_orig_index.size() || part >= g_poll_craw.size())
        return false;

    const int i = g_poll_orig_index[part];

    if (i < 0 || i >= part_count)
        return false;

    const double times = g_unit_times.load(std::memory_order_relaxed);
    const RigidTransform pose = pose_as_given(placed, g_poll_craw[part]);

    if (out.angle)
        out.angle[i] = (double)pose.rotation;

    if (out.tx)
        out.tx[i] = (double)pose.tx / times;

    if (out.ty)
        out.ty[i] = (double)pose.ty / times;

    if (out.sheet)
        out.sheet[i] = sheet;

    return true;
}

/// The finished sheets as they stand, and the strip that is being searched, cut into sheets.
/// Returns the placed parts.
inline int poll_layout(int part_count, const NestOutput& out) {
    clear_poses(part_count, out);
    std::lock_guard<std::mutex> lock(g_live.mtx);

    if (!g_live.active)
        return 0;

    int sheets = 0;
    int written = 0;
    const auto write = [&](usize part, const RigidTransform& placed, int sheet) {
        if (!write_live(
                part,
                placed,
                sheet,
                part_count,
                out
            ))
            return;

        sheets = std::max(sheets, sheet + 1);
        ++written;
    };

    for (const LiveLayout::Done& part : g_live.done)
        write(part.color_id, part.dt, part.sheet);

    // Fit 2 has a gap between the sheets of its strip, so they start every col_pitch.
    f32 pitch;

    if (g_live.col_pitch > 0.0f)
        pitch = g_live.col_pitch;
    else if (g_live.sheet_w > 0.0f)
        pitch = g_live.sheet_w;
    else
        pitch = 1.0f;

    for (const LiveLayout::Item& part : g_live.items) {
        const int column = std::max(0, (int)(part.xmin / pitch));
        const int sheet = std::min(g_live.sheet_base + column, g_live.max_bins - 1);
        RigidTransform on_sheet = part.dt;
        on_sheet.tx += -(f32)(sheet - g_live.sheet_base) * pitch;
        write(part.color_id, on_sheet, sheet);
    }

    if (out.sheets_used)
        *out.sheets_used = sheets;

    return written;
}

} // namespace nest_physics
