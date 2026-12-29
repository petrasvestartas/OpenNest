// Attempts per round, inscribed circles, and a part made of the points given.
#pragma once
#include <iostream>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "../optimizer.hpp"

namespace nest_physics {

// Independent attempts per relaxation round, of which the best is kept. With an iteration budget a
// constant, so that a seed gives the same layout with any number of cores (it was 75 % of them);
// the threads that share the attempts are counted separately (worker_threads). A time budget never
// repeats exactly: there one attempt per thread, so that a small computer still gets through its
// rounds.
//   STRIP_ATTEMPTS       strip runs of the normal mode: 12 gave no denser layouts with the same
//                        rounds, for twice the work
//   ROUND_ATTEMPTS       all others
//   ONE_SHEET_ATTEMPTS   where they decide about a sheet: all parts could be on one, and the first
//                        pass has not put them there (run_strip); the global bin pack (Fit 2)
#ifdef OPENNEST_WEB
inline constexpr unsigned STRIP_ATTEMPTS = 1, ROUND_ATTEMPTS = 1,
                          ONE_SHEET_ATTEMPTS = 1; // figures of the documentation
#else
inline constexpr unsigned STRIP_ATTEMPTS = 4, ROUND_ATTEMPTS = 12, ONE_SHEET_ATTEMPTS = 24;
#endif

/// Number of threads for the attempts of a round.
inline unsigned resolve_n_workers(unsigned attempts = ROUND_ATTEMPTS) {
    if (g_n_workers_tl > 0)
        return g_n_workers_tl; // fit_mode 3 portfolio thread (0 elsewhere)

    if (g_options.workers > 0)
        return g_options.workers;

    if (g_options.count_rounds)
        return attempts;

    return worker_threads();
}

/// How finely circles cover the parts.
inline SurrogateConfig surrogate_config() {
    // Denser poles than the Rust default {{64,0},{16,0.8},{8,0.9}}: thin ribbons need more
    // inscribed circles to cover concave crescents -> sharper separation gradient. (Only affects
    // the heuristic gradient; collision correctness uses exact polygon edges.)
    // Leaner poles than before: the overlap proxy is O(poles^2), so fewer poles = much faster
    // per-eval (benchmarked ~2.5x vs 96) for negligible packing-quality loss on this instance.
    // cap=48 reproduces the tuned default {48,16,8} exactly; a smaller cap shrinks the O(poles^2)
    // overlap kernel (benchmarkable via g_options.most_circles).
    unsigned cap;

    if (g_options.most_circles)
        cap = g_options.most_circles;
    else
        cap = 48u;

    unsigned mid;

    if (cap / 3 > 0)
        mid = cap / 3;
    else
        mid = 1u;

    unsigned lo;

    if (cap / 6 > 0)
        lo = cap / 6;
    else
        lo = 1u;

    SurrogateConfig c;
    c.n_pole_limits = {{{(usize)cap, 0.0f}, {(usize)mid, 0.85f}, {(usize)lo, 0.92f}}};
    c.n_ff_poles = 1;
    c.n_ff_piers = 0;

    return c;
}

inline ShapeModifyConfig part_modify() {
    ShapeModifyConfig m;
    m.simplify_tolerance = 0.001f;
    m.narrow_concavity_cutoff = std::make_pair(0.01f, 0.01f);

    return m;
}

/// Moves the lower left corner of the bounding box to the origin; returns where it was.
inline Point move_to_origin(std::vector<Point>& pts) {
    Point corner(F32_MAX, F32_MAX);

    for (const Point& p : pts) {
        corner.x = min_f(corner.x, p.x);
        corner.y = min_f(corner.y, p.y);
    }

    for (Point& p : pts) {
        p.x -= corner.x;
        p.y -= corner.y;
    }

    return corner;
}

/// The points without equal neighbours.
inline std::vector<Point> without_repeats(std::vector<Point> pts) {
    if (pts.size() >= 2 && pts.front() == pts.back())
        pts.pop_back();

    std::vector<Point> clean;

    for (const Point& p : pts)
        if (clean.empty() || !(clean.back() == p))
            clean.push_back(p);

    if (clean.size() >= 2 && clean.front() == clean.back())
        clean.pop_back();

    return clean;
}

/// The angles a part may take: any, or `count` of them in equal steps.
inline RotationRange rotation_range(int count) {
    if (count <= 0)
        return RotationRange::continuous();

    std::vector<f32> angles;
    const f32 step = (2.0f * PI_F) / static_cast<f32>(count);

    for (int k = 0; k < count; ++k)
        angles.push_back(static_cast<f32>(k) * step);

    return RotationRange::discrete_of(std::move(angles));
}

/// A part from its outline, none when it has no area. rotation_count: number of allowed angles, 0 =
/// any. input_centroid, may be null: centre of the outline as given, which lies at the origin of
/// the part.
inline std::optional<Part> build_part(
    usize id,
    std::vector<Point> pts,
    Point* input_centroid = nullptr,
    const ShapeModifyConfig* mc = nullptr,
    int rotation_count = 0
) {
    const Point corner = move_to_origin(pts);
    std::vector<Point> clean = without_repeats(pts);

    if (clean.size() < 3)
        return std::nullopt;

    clean = remove_short_edges(std::move(clean));

    if (clean.size() < 3)
        return std::nullopt;

    try {
        NP_COUNT(parts_built);
        Polygon raw = Polygon::create(clean);
        Point c = raw.centroid();

        // centroid of the original input = min-corner offset + centroid of the shifted shape.
        if (input_centroid)
            *input_centroid = Point(corner.x + c.x, corner.y + c.y);

        SourceShape os;
        os.shape = raw;
        os.pre_transform =
            RigidTransform(0.0f, -c.x, -c.y); // center at origin (matches nest import)
        os.modify_mode = ShapeModifyMode::Inflate;

        // exe passes nullptr -> identical default
        if (mc)
            os.modify_config = *mc;
        else
            os.modify_config = part_modify();

        Part part = Part::make(
            id,
            std::move(os),
            rotation_range(rotation_count),
            std::nullopt,
            surrogate_config()
        );
        // Rotated-bbox cache for the uniform sampler (g_options.angles is set by every caller before
        // parts are built; a later change just makes the sampler fall back to recomputing).
        part.rot_bboxes =
            std::make_shared<const std::vector<std::pair<f32, Rect>>>(rotated_bboxes(part));

        // Smart orientation candidates: continuous-rotation parts only.
        if (part.allowed_rotation.kind == RotationKind::Continuous)
            part.smart_rots =
                std::make_shared<const std::vector<std::pair<f32, Rect>>>(smart_rot_bboxes(part));

        return part;
    } catch (const std::exception& e) {
        std::cerr << "  skip part " << id << ": " << e.what() << "\n";
        return std::nullopt;
    }
}

} // namespace nest_physics
