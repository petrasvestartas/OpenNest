// The layout while the solver works, for a preview.
#pragma once
#include <mutex>
#include <vector>

#include "../optimizer.hpp"

namespace nest_physics {

/// While a solve runs on a background thread, the host (Grasshopper) polls the current best layout
/// via np_poll_layout to draw a "tightening" preview. greedy_fill publishes the running strip
/// layout here (the optimizer's listener fires on every improvement); np_poll_layout reads it under
/// the lock, bands the long strip into sheet-width columns, and folds in part-centering.
/// mutex-guarded because the solve thread writes while the UI thread reads.
struct LiveLayout {
    std::mutex mtx;
    bool active = false; // a solve is in progress
    f32 sheet_w = 0.0f;  // sheet width (for banding the strip into columns)
    /// Column pitch for banding (> 0: bin_driver's sheet+gap pitch; 0 => sheet_w).
    f32 col_pitch = 0.0f;
    int max_bins = 6;            // cap on sheets
    int sheet_base = 0;          // greedy_fill's current sheet index
    std::vector<usize> sub2glob; // subset part_id -> global color_id (= the `remaining` vector)

    /// A part of the strip and where it begins.
    struct Item {
        usize color_id;
        RigidTransform dt;
        f32 xmin;
    };

    std::vector<Item> items; // current strip placement (subset/strip coords)

    /// A placed part, as it is published while the solve runs.
    struct Done {
        usize color_id;
        RigidTransform dt;
        int sheet;
    };

    std::vector<Done> done;     // parts of the sheets greedy_fill has finished (sheet coords)
    unsigned long long gen = 0; // bumps on each update
};

inline LiveLayout g_live;

/// Optimizer listener that snapshots the running strip layout into g_live on every report.
struct ProgressListener : SolutionListener {
    /// Reads the snapshot itself. It used to rebuild a whole Layout from it first (a new collision
    /// engine with every part entered into the quadtree) only to read the same three values per
    /// part, in the same order.
    void report(ReportType, const StripSolution& sol, const StripInstance&) override {
        std::lock_guard<std::mutex> lk(g_live.mtx);
        g_live.items.clear();
        sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& pi) {
            usize gid;

            if (pi.part_id < g_live.sub2glob.size())
                gid = g_live.sub2glob[pi.part_id];
            else
                gid = pi.part_id;

            g_live.items.push_back({gid, pi.d_transf, pi.shape->bbox.x_min});
        });
        g_live.gen++;
    }
};

} // namespace nest_physics
