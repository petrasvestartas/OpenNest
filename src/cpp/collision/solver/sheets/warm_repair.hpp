// A layout that is given gets the parts that are missing.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "strip_run.hpp"
#include "sheet_result.hpp"

namespace nest_physics {

/// One call of warm_repair_one: a strip with all parts on it, those without a place to the right of
/// the sheet, that is then packed onto the sheet.
class WarmRepair {
    const std::vector<std::pair<Part, usize>>& parts;
    const CollisionConfig& engine;
    const f32 sheet_w;
    const f32 sheet_h;
    const std::vector<Polygon>* const holes;
    const uint64_t seed;
    StripInstance instance;
    StripProblem problem;
    std::vector<Placement> placed;

public:
    WarmRepair(
        const std::vector<std::pair<Part, usize>>& all_parts,
        const CollisionConfig& config,
        std::pair<f32, f32> sheet_size,
        const std::vector<Polygon>* sheet_holes,
        uint64_t random_seed
    )
        : parts(all_parts),
          engine(config),
          sheet_w(sheet_size.first),
          sheet_h(sheet_size.second),
          holes(sheet_holes),
          seed(random_seed),
          instance(all_parts, sheet_strip()),
          problem(instance) {
    }

    /// Empty when not every part got a place.
    Sheets run(const std::vector<Placement>& incumbent, double budget) {
        if (!place_incumbent(incumbent) || !append_missing() || !clear_overlaps(budget) ||
            g_cancel.load())
            return {};

        const StripResult strip = run_strip(
            parts,
            engine,
            sheet_h,
            sheet_w,
            budget,
            seed,
            3,
            holes,
            nullptr,
            0.0f,
            &placed,
            problem.strip_width()
        );

        if (!strip.fits) {
            std::cerr << "[np-warm] no fit: width " << strip.width << " target " << sheet_w << "\n";
            return {};
        }

        Sheets out;
        strip.sol.layout_snapshot.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            out.placements.push_back(
                {p.shape->vertices,
                    p.part_id,
                    0,
                    p.d_transf}
            );
        });

        if (out.placements.size() != parts.size())
            return {};

        out.n_sheets = 1;
        out.counts.push_back(parts.size());
        out.widths.push_back(strip.width);

        return out;
    }

private:
    /// The sheet as a strip that does not get shorter.
    Strip sheet_strip() const {
        Strip strip(
            sheet_h,
            engine,
            part_modify(),
            sheet_w
        );

        if (holes && !holes->empty())
            strip.set_holes(*holes);

        return strip;
    }

    /// False for an unknown part, one that comes twice or lies off the sheet.
    bool place_incumbent(const std::vector<Placement>& incumbent) {
        std::vector<bool> seen(parts.size(), false);

        for (const Placement& p : incumbent) {
            if (p.part_id >= parts.size() || seen[p.part_id])
                return false;

            seen[p.part_id] = true;
            const Polygon outline = outline_at(p.part_id, p.d_transf);

            if (outline.bbox.x_min < -PACKER_SLACK || outline.bbox.y_min < -PACKER_SLACK ||
                outline.bbox.x_max > sheet_w + PACKER_SLACK ||
                outline.bbox.y_max > sheet_h + PACKER_SLACK) {
                std::cerr << "[np-warm] seed " << p.part_id << " out of bounds\n";
                return false;
            }

            place(p);
        }

        return true;
    }

    /// The missing parts in a row to the right of the sheet, each at its narrowest angle.
    bool append_missing() {
        const f32 gap = std::max(0.001f, std::max(sheet_w, sheet_h) * 0.0001f);
        f32 right = sheet_w + gap;
        std::vector<bool> missing(parts.size(), true);

        for (const Placement& p : placed)
            missing[p.part_id] = false;

        for (usize id = 0; id < parts.size(); ++id) {
            if (!missing[id])
                continue;

            if (g_cancel.load())
                return false;

            const std::optional<f32> angle = narrowest_angle(id);

            if (!angle) {
                std::cerr << "[np-warm] cannot append part " << id << " at height " << sheet_h
                          << "\n";
                return false;
            }

            const Rect box = outline_at(id, RigidTransform(*angle, 0, 0)).bbox;
            const f32 left = right;
            right += box.x_max - box.x_min + gap;
            problem.change_strip_width(right);
            place(
                {id, RigidTransform(
                         *angle, left - box.x_min,
                         0.5f * (sheet_h - (box.y_max - box.y_min)) - box.y_min
                     )}
            );
        }

        return true;
    }

    /// Nothing when the part is too high for the sheet at every allowed angle.
    std::optional<f32> narrowest_angle(usize id) const {
        const RotationRange& allowed = parts[id].first.allowed_rotation;
        std::vector<f32> angles = allowed.discrete;

        if (allowed.kind == RotationKind::Continuous)
            for (int degree = 0; degree < 180; ++degree)
                angles.push_back((f32)degree * PI_F / 180.0f);

        if (angles.empty())
            angles.push_back(0.0f);

        std::optional<f32> best;
        f32 least = std::numeric_limits<f32>::infinity();

        for (f32 angle : angles) {
            const Rect box = outline_at(id, RigidTransform(angle, 0, 0)).bbox;
            const f32 width = box.x_max - box.x_min;

            if (box.y_max - box.y_min > sheet_h || width >= least)
                continue;

            least = width;
            best = angle;
        }

        return best;
    }

    /// Poses given in double precision can touch once they are rounded, and the search must start
    /// without overlap. Takes a tenth of the budget when there is something to clear.
    bool clear_overlaps(double& budget) {
        const f32 loss = OverlapTracker(problem.layout).get_total_loss();

        if (loss == 0.0f)
            return true;

        std::cerr << "[np-warm] sanitize complete seed loss " << loss << "\n";
        RelaxConfig config = default_solver_config().expl_cfg.separator_config;
        config.n_workers = resolve_n_workers();
        BasicTerminator by_time;
        IterationTerminator by_rounds;
        Terminator* terminator = &by_time;

        if (g_options.count_rounds)
            terminator = &by_rounds;

        const double share = budget * 0.1;
        budget -= share;
        terminator->new_timeout(share);
        DummySolListener silent;
        Relaxer relaxer(
            instance,
            problem,
            Rng(seed),
            config
        );
        const std::pair<StripSolution, OverlapSnapshot> cleared =
            relaxer.relax(*terminator, silent);

        if (cleared.second.get_total_loss() != 0.0f) {
            std::cerr << "[np-warm] could not sanitize loss " << cleared.second.get_total_loss()
                      << "\n";
            return false;
        }

        problem.restore(cleared.first);
        placed.clear();
        problem.layout.placed_parts.for_each([&](PartKey, const PlacedPart& p) {
            placed.push_back({p.part_id, p.d_transf});
        });

        return placed.size() == parts.size();
    }

    Polygon outline_at(usize id, const RigidTransform& pose) const {
        return parts[id].first.collision_shape->transform_clone(pose.compose());
    }

    void place(const Placement& p) {
        problem.place_item(p);
        placed.push_back(p);
    }
};

/// Puts the missing parts between those that lie on the sheet; these may move. Empty when not every
/// part got a place.
inline Sheets warm_repair_one(
    const std::vector<std::pair<Part, usize>>& parts,
    const CollisionConfig& engine,
    f32 w,
    f32 h,
    double budget,
    uint64_t seed,
    const std::vector<Placement>& incumbent,
    const std::vector<Polygon>* holes
) {
    return WarmRepair(
        parts,
        engine, {w, h},
        holes,
        seed
    )
        .run(incumbent, budget);
}

} // namespace nest_physics
