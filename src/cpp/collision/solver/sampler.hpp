// Faithful C++ port of solver/src/sample/* :
//   UniformBBoxSampler, BestSamples pool, coordinate-descent refinement, search_placement.
#pragma once
#include "constants.hpp"
#include "evaluator.hpp"
#include "rng.hpp"
#include "../geometry/scene.hpp"

namespace nest_physics {
using namespace nest_physics;

/// How many places are tried for a part.
struct SampleConfig {
    usize n_container_samples;
    usize n_focussed_samples;
    usize n_coord_descents;
};

inline constexpr SampleConfig INITIAL_SAMPLE_CONFIG{1000, 0, 3};

// NP_EXACT_FIT (default ON; NP_LEGACY=1 or NP_EXACT_FIT=0 switches it off): a part exactly as tall
// as the
// strip has ONE feasible y, not none (sparrow #159: equal range ends are one candidate). The range
// is computed in f32 from a centred bbox, so it can also come out a rounding error below zero: that
// is the same single candidate.
inline bool g_exact_fit = true;
inline constexpr f32 EXACT_FIT_TOL =
    1e-6f; // x container span; well inside the exit check's bounds_tol

/// A range of numbers.
struct FRange {
    f32 start;
    f32 end;

    bool is_empty() const {
        if (g_exact_fit)
            return !(start <= end);

        return start >= end;
    }
};

/// Positions of [lo, hi] inside [c_min, c_max].
inline FRange container_range(
    f32 c_min,
    f32 c_max,
    f32 lo,
    f32 hi
) {
    FRange r{c_min - lo, c_max - hi};

    if (g_exact_fit && r.start > r.end && r.start - r.end <= EXACT_FIT_TOL * (c_max - c_min))
        r.start = r.end = 0.5f * (r.start + r.end);

    return r;
}

inline FRange intersect_range(FRange a, FRange b) {
    return {max_f(a.start, b.start), min_f(a.end, b.end)};
}

// ---- uniform_sampler.rs ----
// Global orientation samples for continuous-rotation parts. Default 16 matches the Rust port;
// the nester raises it (e.g. 32) for elongated ribbon parts where orientation dominates density.
inline usize ROT_N_SAMPLES = 16;

// NP_SMART_ROT=1 (off): parts with any angle also get angles that lay their least rectangle or
// their longest edge along an axis; the sampler takes one of them with probability g_smart_rot_p.
inline bool g_smart_rot = false;
inline f32 g_smart_rot_p = 0.5f;
// NP_SMART_ROT_TILT (degrees, default 3): rotation tolerance around the smart angle for smart_only
// parts.
inline f32 g_smart_tilt = 3.0f * PI_F / 180.0f;

/// Nearest smart angle to r, expressed in r's own winding (so |result - r| <= pi).
inline f32 nearest_smart_angle(const std::vector<std::pair<f32, Rect>>& set, f32 r) {
    f32 best = 0.0f;
    f32 bd = std::numeric_limits<f32>::max();

    for (const std::pair<float, Rect>& e : set) {
        f32 d = normalize_rotation(r - e.first);

        if (d > PI_F)
            d -= 2.0f * PI_F;

        if (std::fabs(d) < bd) {
            bd = std::fabs(d);
            best = d;
        }
    }

    return r - best;
}

/// An angle and the places at which the part fits with it.
struct RotEntry {
    f32 r;
    FRange x_range;
    FRange y_range;
};

/// The orientation list UniformBBoxSampler::make enumerates for `part` (identical order and
/// values).
inline std::vector<f32> sampler_rotations(const Part& part) {
    std::vector<f32> rotations;

    switch (part.allowed_rotation.kind) {
        case RotationKind::None:
            rotations = {0.0f};
            break;
        case RotationKind::Discrete:
            rotations = part.allowed_rotation.discrete;
            break;
        case RotationKind::Continuous: {
            f32 step = (2.0f * PI_F) / static_cast<f32>(ROT_N_SAMPLES);

            for (usize i = 0; i < ROT_N_SAMPLES; ++i)
                rotations.push_back(static_cast<f32>(i) * step);

            break;
        }
    }

    return rotations;
}

/// The box of the collision shape at every orientation of the sampler, computed once per part by
/// build_part (driver.hpp): with 3600 orientations, turning the shape in every search took most of
/// the time. The boxes are computed as make() does it, so they are the same to the last bit.
inline std::vector<std::pair<f32, Rect>> rotated_bboxes(const Part& part) {
    std::vector<std::pair<f32, Rect>> out;
    std::vector<f32> rotations = sampler_rotations(part);
    out.reserve(rotations.size());
    Polygon shape_buffer = *part.collision_shape;

    for (f32 r : rotations) {
        shape_buffer.transform_from(*part.collision_shape, AffineTransform::from_rotation(r));
        out.emplace_back(r, shape_buffer.bbox);
    }

    return out;
}

/// Width and height of the box around the points turned by `angle`.
inline std::pair<f32, f32> turned_extent(const std::vector<Point>& points, f32 angle) {
    const f32 c = std::cos(angle);
    const f32 s = std::sin(angle);
    f32 x0 = F32_MAX;
    f32 x1 = -F32_MAX;
    f32 y0 = F32_MAX;
    f32 y1 = -F32_MAX;

    for (const Point& p : points) {
        const f32 x = c * p.x - s * p.y;
        const f32 y = s * p.x + c * p.y;
        x0 = min_f(x0, x);
        x1 = max_f(x1, x);
        y0 = min_f(y0, y);
        y1 = max_f(y1, y);
    }

    return {x1 - x0, y1 - y0};
}

/// The turn that lays the hull edge with the least box along x.
inline f32 least_box_turn(const std::vector<Point>& hull) {
    f32 best_area = std::numeric_limits<f32>::max();
    f32 turn = 0.0f;

    for (usize i = 0; i < hull.size(); ++i) {
        const Point& a = hull[i];
        const Point& b = hull[(i + 1) % hull.size()];
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;

        if (dx == 0.0f && dy == 0.0f)
            continue;

        const f32 angle = std::atan2(dy, dx);
        const auto [w, h] = turned_extent(hull, -angle);

        if (w * h < best_area) {
            best_area = w * h;
            turn = -angle;
        }
    }

    return turn;
}

/// The turn that lays the longest edge flat.
inline f32 longest_edge_turn(const std::vector<Point>& ring) {
    f32 best_len = -1.0f;
    f32 turn = 0.0f;

    for (usize i = 0; i < ring.size(); ++i) {
        const Point& a = ring[i];
        const Point& b = ring[(i + 1) % ring.size()];
        const f32 dx = b.x - a.x;
        const f32 dy = b.y - a.y;
        const f32 len = dx * dx + dy * dy;

        if (len > best_len) {
            best_len = len;
            turn = -std::atan2(dy, dx);
        }
    }

    return turn;
}

/// Those angles, at most 8, in [0, 2pi): the hull edge with the least box and the longest edge of
/// the outline laid along x, each with its quarter turns.
inline std::vector<f32> smart_rotation_angles(const Polygon& shape) {
    const std::vector<Point>& ring = shape.vertices;
    std::vector<f32> out;

    if (ring.size() < 3)
        return out;

    const f32 TWO_PI = 2.0f * PI_F;

    for (f32 base : {least_box_turn(convex_hull_from_points(ring)), longest_edge_turn(ring)})
        for (int j = 0; j < 4; ++j) {
            f32 r = std::fmod(base + (f32)j * 0.5f * PI_F, TWO_PI);

            if (r < 0.0f)
                r += TWO_PI;

            const bool known = std::any_of(out.begin(), out.end(), [&](f32 q) {
                const f32 d = std::fabs(q - r);

                return d < 1e-4f || TWO_PI - d < 1e-4f;
            });

            if (!known)
                out.push_back(r);
        }

    return out;
}

/// (r, bbox of the collision shape rotated by r) for the smart set, computed exactly like
/// rotated_bboxes.
inline std::vector<std::pair<f32, Rect>> smart_rot_bboxes(const Part& part) {
    std::vector<std::pair<f32, Rect>> out;
    Polygon shape_buffer = *part.collision_shape;

    for (f32 r : smart_rotation_angles(*part.collision_shape)) {
        shape_buffer.transform_from(*part.collision_shape, AffineTransform::from_rotation(r));
        out.emplace_back(r, shape_buffer.bbox);
    }

    return out;
}

/// Can the sampler place this part in a strip of this height at all (at any orientation the part
/// may take)? A part it cannot place makes the initial placement fail for EVERY part of the strip,
/// so callers set such parts aside first. `slack` (negative allowed) demands that much more room
/// than an exact fit.
inline bool fits_strip_height(const Part& part, f32 height, f32 slack = 0.0f) {
    height -= slack;
    auto fits = [&](const Rect& rb) {
        return !container_range(
            0.0f,
            height,
            rb.y_min,
            rb.y_max
        )
                    .is_empty();
    };

    if (part.smart_rots && part.allowed_rotation.kind == RotationKind::Continuous)
        for (const std::pair<float, Rect>& e : *part.smart_rots)
            if (fits(e.second))
                return true;

    if (part.rot_bboxes) {
        for (const std::pair<float, Rect>& e : *part.rot_bboxes)
            if (fits(e.second))
                return true;

        return false;
    }

    for (const std::pair<float, Rect>& e : rotated_bboxes(part))
        if (fits(e.second))
            return true;

    return false;
}

/// Random places at which the part lies on the sheet.
struct UniformBBoxSampler {
    std::vector<RotEntry> rot_entries;
    std::vector<RotEntry> smart_entries; // empty unless the part carries a smart set (NP_SMART_ROT)

    /// Prepares the angles; none when the part fits with no angle.
    static std::optional<UniformBBoxSampler> make(
        Rect sample_bbox, const Part& part, Rect container_bbox
    ) {
        UniformBBoxSampler s;
        const auto consider = [&](std::vector<RotEntry>& dst, f32 r, const Rect& rb) {
            const RotEntry entry = positions(
                sample_bbox,
                container_bbox,
                r,
                rb
            );

            if (!entry.x_range.is_empty() && !entry.y_range.is_empty())
                dst.push_back(entry);
        };

        if (part.smart_rots && part.allowed_rotation.kind == RotationKind::Continuous)
            for (const auto& [r, rb] : *part.smart_rots)
                consider(s.smart_entries, r, rb);

        // big part: smart set only (no uniform grid)
        if (part.smart_only && !s.smart_entries.empty())
            return s;

        // The kept boxes serve while there are as many as the list below would have (for Continuous
        // parts: ROT_N_SAMPLES is unchanged since build_part). Then the sequence is identical.
        if (part.rot_bboxes && part.rot_bboxes->size() == orientations(part.allowed_rotation)) {
            for (const auto& [r, rb] : *part.rot_bboxes)
                consider(s.rot_entries, r, rb);
        } else {
            Polygon turned = *part.collision_shape;

            for (f32 r : sampler_rotations(part)) {
                turned.transform_from(*part.collision_shape, AffineTransform::from_rotation(r));
                consider(s.rot_entries, r, turned.bbox);
            }
        }

        if (s.rot_entries.empty() && s.smart_entries.empty())
            return std::nullopt;

        return s;
    }

    /// Where a part turned by r, with the box rb, may stand: in the container and in the sample
    /// box.
    static RotEntry positions(
        const Rect& sample,
        const Rect& container,
        f32 r,
        const Rect& rb
    ) {
        const FRange x = container_range(
            container.x_min,
            container.x_max,
            rb.x_min,
            rb.x_max
        );
        const FRange y = container_range(
            container.y_min,
            container.y_max,
            rb.y_min,
            rb.y_max
        );

        return {r, intersect_range(x, FRange{sample.x_min, sample.x_max}),
            intersect_range(y, FRange{sample.y_min, sample.y_max})};
    }

    /// Number of angles to prepare.
    static usize orientations(const RotationRange& allowed) {
        switch (allowed.kind) {
            case RotationKind::None:
                return 1;
            case RotationKind::Discrete:
                return allowed.discrete.size();
            case RotationKind::Continuous:
                return ROT_N_SAMPLES;
        }

        return 0;
    }

    RigidTransform sample(Rng& rng) const {
        // Without a smart set no extra random number is drawn.
        const bool smart =
            !smart_entries.empty() && (rot_entries.empty() || rng.gen_f32() < g_smart_rot_p);
        const RotEntry& e = smart ? rng.choose(smart_entries) : rng.choose(rot_entries);
        f32 x = rng.random_range_f32(e.x_range.start, e.x_range.end);
        f32 y = rng.random_range_f32(e.y_range.start, e.y_range.end);

        return RigidTransform(e.r, x, y);
    }
};

/// The place with the nearest allowed angle.
inline RigidTransform convert_sample_to_closest_feasible(RigidTransform dt, const Part& part) {
    f32 fr = 0.0f;

    switch (part.allowed_rotation.kind) {
        case RotationKind::None:
            fr = 0.0f;
            break;
        case RotationKind::Continuous:
            fr = (part.smart_only && part.smart_rots && !part.smart_rots->empty())
                     ? nearest_smart_angle(*part.smart_rots, dt.rotation)
                     : dt.rotation;
            break;
        case RotationKind::Discrete: {
            fr = part.allowed_rotation.discrete[0];
            f32 best = std::numeric_limits<f32>::infinity();

            for (f32 r : part.allowed_rotation.discrete) {
                f32 d = std::fabs(normalize_rotation(dt.rotation - r));

                if (d < best) {
                    best = d;
                    fr = r;
                }
            }

            break;
        }
    }

    return RigidTransform(fr, dt.tx, dt.ty);
}

// ---- best_samples.rs ----
inline bool dtransfs_are_similar(
    RigidTransform d1,
    RigidTransform d2,
    f32 xth,
    f32 yth
) {
    f32 xdiff = std::fabs(d1.tx - d2.tx);
    f32 ydiff = std::fabs(d1.ty - d2.ty);

    if (xdiff < xth && ydiff < yth) {
        f32 r1 = std::fmod(d1.rotation, 2.0f * PI_F);
        f32 r2 = std::fmod(d2.rotation, 2.0f * PI_F);

        return std::fabs(r1 - r2) < to_radians(1.0f);
    }

    return false;
}

/// The best places so far, all different from each other.
struct BestSamples {
    usize size;
    std::vector<std::pair<RigidTransform, SampleEval>> samples;
    f32 unique_thresh;

    BestSamples(usize size_, f32 ut) : size(size_), unique_thresh(ut) {
    }

    SampleEval upper_bound() const {
        if (samples.size() >= size && size > 0)
            return samples[size - 1].second;

        return SampleEval::invalid();
    }

    /// Takes a place if it is good enough; true when it was taken.
    bool report(RigidTransform dt, SampleEval eval) {
        bool accept;

        if (!(eval < upper_bound())) {
            accept = false;
        } else {
            bool any_similar = false;

            for (auto& [d, _] : samples)
                if (dtransfs_are_similar(
                        d,
                        dt,
                        unique_thresh,
                        unique_thresh
                    )) {
                    any_similar = true;
                    break;
                }

            if (!any_similar) {
                if (samples.size() == size)
                    samples.pop_back();

                accept = true;
            } else {
                bool better_than_all = true;

                for (auto& [d, e] : samples)
                    if (dtransfs_are_similar(
                            d,
                            dt,
                            unique_thresh,
                            unique_thresh
                        ) &&
                        !(eval < e)) {
                        better_than_all = false;
                        break;
                    }

                if (better_than_all) {
                    samples.erase(
                        std::remove_if(
                            samples.begin(), samples.end(),
                            [&](const std::pair<RigidTransform, SampleEval>& s) {
                                return dtransfs_are_similar(
                                    s.first,
                                    dt,
                                    unique_thresh,
                                    unique_thresh
                                );
                            }
                        ),
                        samples.end()
                    );
                    accept = true;
                } else
                    accept = false;
            }
        }

        if (accept) {
            samples.emplace_back(dt, eval);
            std::stable_sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
                return a.second < b.second;
            });

            return true;
        }

        return false;
    }

    std::optional<std::pair<RigidTransform, SampleEval>> best() const {
        if (samples.empty())
            return std::nullopt;

        return samples.front();
    }
};

// ---- coord_descent.rs ----
struct CDConfig {
    f32 t_step_init;
    f32 t_step_limit;
    f32 r_step_init;
    f32 r_step_limit;
    bool wiggle;

    /// NP_SMART_ROT_BIG: clamp the rotation to +-clamp_tilt around the smart angle nearest the
    /// start.
    const std::vector<std::pair<f32, Rect>>* clamp_set = nullptr;
    f32 clamp_tilt = 0.0f;
};

/// Direction in which a place is improved.
enum class CDAxis {
    Horizontal,
    Vertical,
    ForwardDiag,
    BackwardDiag,
    Wiggle
};

/// A random direction.
inline CDAxis cdaxis_random(Rng& rng, bool rotate) {
    int v = rng.random_range_int(0, rotate ? 6 : 4);

    switch (v) {
        case 0:
            return CDAxis::Horizontal;
        case 1:
            return CDAxis::Vertical;
        case 2:
            return CDAxis::ForwardDiag;
        case 3:
            return CDAxis::BackwardDiag;
        default:
            return CDAxis::Wiggle; // 4,5
    }
}

/// Improves a place by steps that get smaller.
struct CoordinateDescent {
    RigidTransform pos;
    SampleEval eval;
    CDAxis axis;
    f32 t_step_x;
    f32 t_step_y;
    f32 r_step;
    f32 t_step_limit;
    f32 r_step_limit;
    bool wiggle;

    /// The two places to judge next, none when the steps are small enough.
    std::optional<std::array<RigidTransform, 2>> ask() const {
        f32 sx = t_step_x;
        f32 sy = t_step_y;
        f32 sr = r_step;

        if (sx < t_step_limit && sy < t_step_limit && (sr < r_step_limit || !wiggle))
            return std::nullopt;

        f32 tx = pos.tx;
        f32 ty = pos.ty;
        f32 r = pos.rotation;
        std::array<std::array<f32, 3>, 2> tr{};

        switch (axis) {
            case CDAxis::Horizontal:
                tr = {{{tx + sx, ty, r}, {tx - sx, ty, r}}};
                break;
            case CDAxis::Vertical:
                tr = {{{tx, ty + sy, r}, {tx, ty - sy, r}}};
                break;
            case CDAxis::ForwardDiag:
                tr = {{{tx + sx, ty + sy, r}, {tx - sx, ty - sy, r}}};
                break;
            case CDAxis::BackwardDiag:
                tr = {{{tx - sx, ty + sy, r}, {tx + sx, ty - sy, r}}};
                break;
            case CDAxis::Wiggle:
                tr = {{{tx, ty, r + sr}, {tx, ty, r - sr}}};
                break;
        }

        return std::array<RigidTransform, 2>{RigidTransform(tr[0][2], tr[0][0], tr[0][1]),
            RigidTransform(tr[1][2], tr[1][0], tr[1][1])};
    }

    /// Takes the better place and adapts the step.
    void tell(RigidTransform new_pos, SampleEval new_eval, Rng& rng) {
        int c = sample_cmp(new_eval, eval);
        bool better = c < 0;
        bool worse = c > 0;

        if (!worse) {
            pos = new_pos;
            eval = new_eval;
        }

        f32 m;

        if (better)
            m = CD_STEP_SUCCESS;
        else
            m = CD_STEP_FAIL;

        switch (axis) {
            case CDAxis::Horizontal:
                t_step_x *= m;
                break;
            case CDAxis::Vertical:
                t_step_y *= m;
                break;
            case CDAxis::ForwardDiag:
            case CDAxis::BackwardDiag:
                t_step_x *= std::sqrt(m);
                t_step_y *= std::sqrt(m);
                break;
            case CDAxis::Wiggle:
                r_step *= m;
                break;
        }

        if (!better)
            axis = cdaxis_random(rng, wiggle);
    }
};

/// Improves a place until its steps are small enough.
inline std::pair<RigidTransform, SampleEval> refine_coord_desc(
    std::pair<RigidTransform, SampleEval> start,
    SampleEvaluator& evaluator,
    CDConfig cfg,
    Rng& rng
) {
    CoordinateDescent cd;
    cd.pos = start.first;
    cd.eval = start.second;
    cd.axis = cdaxis_random(rng, cfg.wiggle);
    cd.t_step_x = cfg.t_step_init;
    cd.t_step_y = cfg.t_step_init;
    cd.t_step_limit = cfg.t_step_limit;
    cd.r_step = cfg.r_step_init;
    cd.r_step_limit = cfg.r_step_limit;
    cd.wiggle = cfg.wiggle;
    const bool clamp = cfg.clamp_set && !cfg.clamp_set->empty();
    f32 r0;

    if (clamp)
        r0 = nearest_smart_angle(*cfg.clamp_set, start.first.rotation);
    else
        r0 = 0.0f;

    while (std::optional<std::array<RigidTransform, 2>> c = cd.ask()) {
        if (clamp)
            for (nest_physics::RigidTransform& t : *c)
                t.rotation =
                    std::min(std::max(t.rotation, r0 - cfg.clamp_tilt), r0 + cfg.clamp_tilt);

        SampleEval e0 = evaluator.evaluate_sample((*c)[0], cd.eval);
        SampleEval e1 = evaluator.evaluate_sample((*c)[1], cd.eval);

        if (sample_cmp(e0, e1) <= 0)
            cd.tell((*c)[0], e0, rng);
        else
            cd.tell((*c)[1], e1, rng);
    }

    return {cd.pos, cd.eval};
}

// ---- search.rs : Algorithm 6 ----
inline void apply_smart_clamp(CDConfig& c, const Part& part) {
    if (part.smart_only && part.smart_rots && !part.smart_rots->empty()) {
        c.clamp_set = part.smart_rots.get();
        c.clamp_tilt = g_smart_tilt;
    }
}

/// Coarse steps, for many places.
inline CDConfig prerefine_cd_config(const Part& part) {
    f32 md = min_f(part.collision_shape->bbox.width(), part.collision_shape->bbox.height());
    bool wiggle = part.allowed_rotation.kind == RotationKind::Continuous;
    CDConfig c{md * PRE_REFINE_CD_TL_RATIOS.first,
        md * PRE_REFINE_CD_TL_RATIOS.second,
        PRE_REFINE_CD_R_STEPS.first,
        PRE_REFINE_CD_R_STEPS.second,
        wiggle};
    apply_smart_clamp(c, part);

    return c;
}

/// Fine steps, for the best places.
inline CDConfig final_refine_cd_config(const Part& part) {
    f32 md = min_f(part.collision_shape->bbox.width(), part.collision_shape->bbox.height());
    bool wiggle = part.allowed_rotation.kind == RotationKind::Continuous;
    CDConfig c{md * SND_REFINE_CD_TL_RATIOS.first,
        md * SND_REFINE_CD_TL_RATIOS.second,
        SND_REFINE_CD_R_STEPS.first,
        SND_REFINE_CD_R_STEPS.second,
        wiggle};
    apply_smart_clamp(c, part);

    return c;
}

/// Tries random places, improves the best ones and returns the best of all.
inline std::pair<std::optional<std::pair<RigidTransform, SampleEval>>, usize> search_placement(
    const Layout& l,
    const Part& part,
    std::optional<PartKey> ref_pk,
    SampleEvaluator& evaluator,
    SampleConfig sample_config,
    Rng& rng
) {
    f32 part_min_dim =
        min_f(part.collision_shape->bbox.width(), part.collision_shape->bbox.height());
    BestSamples best_samples(
        sample_config.n_coord_descents, part_min_dim * UNIQUE_SAMPLE_THRESHOLD
    );

    std::optional<UniformBBoxSampler> focussed_sampler;

    if (ref_pk) {
        RigidTransform dt = l.placed_parts[*ref_pk].d_transf;
        SampleEval eval = evaluator.evaluate_sample(dt, best_samples.upper_bound());
        best_samples.report(dt, eval);
        Rect pi_bbox = l.placed_parts[*ref_pk].shape->bbox;
        focussed_sampler =
            UniformBBoxSampler::make(pi_bbox, part, l.container.collision_outer->bbox);
    }

    std::optional<UniformBBoxSampler> container_sampler = UniformBBoxSampler::make(
        l.container.collision_outer->bbox, part, l.container.collision_outer->bbox
    );

    if (focussed_sampler) {
        for (usize i = 0; i < sample_config.n_focussed_samples; ++i) {
            RigidTransform dt = focussed_sampler->sample(rng);
            SampleEval eval = evaluator.evaluate_sample(dt, best_samples.upper_bound());
            best_samples.report(dt, eval);
        }
    }

    if (container_sampler) {
        for (usize i = 0; i < sample_config.n_container_samples; ++i) {
            RigidTransform dt = container_sampler->sample(rng);
            SampleEval eval = evaluator.evaluate_sample(dt, best_samples.upper_bound());
            best_samples.report(dt, eval);
        }
    }

    std::vector<std::pair<RigidTransform, SampleEval>> starts = best_samples.samples;

    for (std::pair<RigidTransform, SampleEval>& start : starts) {
        std::pair<RigidTransform, SampleEval> descended = refine_coord_desc(
            start,
            evaluator,
            prerefine_cd_config(part),
            rng
        );
        best_samples.report(descended.first, descended.second);
    }

    std::optional<std::pair<RigidTransform, SampleEval>> final_sample;

    if (std::optional<std::pair<RigidTransform, SampleEval>> b = best_samples.best())
        final_sample = refine_coord_desc(
            *b,
            evaluator,
            final_refine_cd_config(part),
            rng
        );

    return {final_sample, evaluator.n_evals()};
}

} // namespace nest_physics
