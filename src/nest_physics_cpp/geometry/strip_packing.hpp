// Faithful C++ port of nest-rs probs/spp/entities/* (Strip, StripInstance, StripProblem,
// StripSolution, Placement). Strip Packing Problem: fixed-height strip, variable width.
#pragma once
#include "scene.hpp"
#include <chrono>
#include <map>
#include <mutex>

namespace nest_physics {

inline double now_seconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// Keep-outs (sheet holes) made ready for the search: simplified and covered with circles. Sheet copies, the passes and
// attempts on one sheet, and the columns of Fit 2 bring the same outlines again and again; each is prepared once.
// The shapes are shared and never changed. The driver empties the store after a solve.
class PreparedKeepouts {
    std::mutex mtx;
    std::map<std::vector<f32>, std::shared_ptr<Polygon>> known;

public:
    void clear() {
        std::lock_guard<std::mutex> lk(mtx);
        known.clear();
    }

    std::shared_ptr<Polygon> get(const SourceShape& s, const SurrogateConfig& circles) {
        auto prepare = [&] {
            auto shape = std::make_shared<Polygon>(s.convert_to_internal());
            shape->generate_surrogate(circles);
            return shape;
        };
        if (s.shape.surrogate) return prepare(); // a placed part as keep-out: may bring circles of its own
        // Everything the result depends on; apart from the outline, all of it is the same during a solve.
        const Polygon& p = s.shape;
        std::vector<f32> key = {p.area,
                                p.diameter,
                                p.poi.center.x,
                                p.poi.center.y,
                                p.poi.radius,
                                s.modify_config.simplify_tolerance.value_or(-1.0f),
                                g_simpl_maxdev,
                                (f32)g_simpl_sym,
                                (f32)g_simpl_bbox,
                                (f32)g_geom_fixes,
                                (f32)circles.n_ff_poles,
                                (f32)circles.n_ff_piers};
        const auto cutoff = s.modify_config.narrow_concavity_cutoff.value_or(std::make_pair(-1.0f, -1.0f));
        key.insert(key.end(), {cutoff.first, cutoff.second});
        for (const auto& [n, coverage] : circles.n_pole_limits) key.insert(key.end(), {(f32)n, coverage});
        for (const Point& v : p.vertices) key.insert(key.end(), {v.x, v.y});
        {
            std::lock_guard<std::mutex> lk(mtx);
            if (auto it = known.find(key); it != known.end()) return it->second;
        }
        auto shape = prepare();
        std::lock_guard<std::mutex> lk(mtx);
        if (known.size() >= 32768) known.clear();
        return known.emplace(std::move(key), std::move(shape)).first->second;
    }
};
inline PreparedKeepouts g_keepouts;

struct Strip {
    f32 fixed_height = 0.0f;
    CollisionConfig collision_config;
    ShapeModifyConfig shape_modify_config;
    f32 width = 0.0f;
    // Forbidden interior regions (sheet holes), in container coords [0,width]x[0,fixed_height].
    // Empty by default => the container is a plain rectangle (original behaviour, bit-identical).
    std::vector<Polygon> holes;
    // Lazily built hole QualityZone (converted shapes + surrogates) for `holes`, shared by every container
    // this Strip (and its copies) produces. Building it is deterministic, so a cached zone is identical to
    // a fresh one; it only saves re-converting every hole and regenerating its surrogate on each width
    // change. Reset by set_holes (the only writer of `holes`). Not thread-safe for concurrent
    // to_container() calls on ONE Strip object (none exist: width changes run on the solve thread).
    mutable std::shared_ptr<const QualityZone> holes_qz;

    Strip() = default;
    Strip(f32 h, CollisionConfig engine, ShapeModifyConfig smc, f32 w)
        : fixed_height(h), collision_config(engine), shape_modify_config(smc), width(w) {}

    void set_width(f32 w) {
        assert(w > 0.0f);
        width = w;
    }
    void set_holes(std::vector<Polygon> h) {
        holes = std::move(h);
        holes_qz.reset();
    }

    Container to_container() const {
        usize id;
        uint32_t bits;
        std::memcpy(&bits, &width, sizeof(bits));
        id = static_cast<usize>(bits);
        SourceShape os;
        os.shape = Polygon::from_rect(Rect::try_new(0.0f, 0.0f, width, fixed_height));
        os.pre_transform = RigidTransform::empty();
        os.modify_mode = ShapeModifyMode::Deflate;
        os.modify_config = shape_modify_config;
        if (holes.empty()) return Container::make(id, std::move(os), {}, collision_config);
        // Sheet holes => a quality-0 QualityZone (its obstacles are ObstacleKind::Hole, interior
        // scope, so placements inside are rejected). Inflate so `offset` spacing is kept from holes
        // too. Generate surrogates because the overlap proxy (pairwise_overlap_loss) reads
        // surrogate_ref() when the optimizer pushes parts out of holes during relaxation.
        if (!holes_qz) {
            QualityZone qz;
            for (const auto& h : holes) {
                SourceShape hs;
                hs.shape = h;
                hs.pre_transform = RigidTransform::empty();
                hs.modify_mode = ShapeModifyMode::Inflate;
                hs.modify_config = shape_modify_config;
                qz.collision_shapes.push_back(g_keepouts.get(hs, collision_config.part_surrogate_config));
                qz.source_shapes.push_back(std::make_shared<SourceShape>(std::move(hs)));
            }
            holes_qz = std::make_shared<const QualityZone>(std::move(qz));
        }
        std::vector<QualityZone> qzs;
        qzs.push_back(*holes_qz); // copy shares the immutable shape pointers
        return Container::make(id, std::move(os), std::move(qzs), collision_config);
    }

    bool operator==(const Strip& o) const {
        if (!(fixed_height == o.fixed_height && width == o.width &&
              collision_config.quadtree_depth == o.collision_config.quadtree_depth &&
              collision_config.cd_threshold == o.collision_config.cd_threshold &&
              collision_config.part_surrogate_config == o.collision_config.part_surrogate_config &&
              shape_modify_config == o.shape_modify_config))
            return false;
        if (holes.size() != o.holes.size()) return false;
        for (usize i = 0; i < holes.size(); ++i) {
            if (holes[i].vertices.size() != o.holes[i].vertices.size()) return false;
            for (usize j = 0; j < holes[i].vertices.size(); ++j)
                if (!(holes[i].vertices[j] == o.holes[i].vertices[j])) return false;
        }
        return true;
    }
};

struct StripInstance : Instance {
    std::vector<std::pair<Part, usize>> parts; // (part, demand)
    Strip base_strip;

    StripInstance() = default;
    StripInstance(std::vector<std::pair<Part, usize>> items_, Strip base_strip_)
        : parts(std::move(items_)), base_strip(base_strip_) {}

    f32 part_area() const {
        f32 s = 0.0f;
        for (auto& [part, qty] : parts) s += part.source_shape->area() * static_cast<f32>(qty);
        return s;
    }
    usize part_qty(usize id) const { return parts[id].second; }
    usize total_part_qty() const {
        usize s = 0;
        for (auto& [_, qty] : parts) s += qty;
        return s;
    }
    const Part& part(usize id) const override { return parts[id].first; }
    usize n_parts() const override { return parts.size(); }
};

struct Placement {
    usize part_id = 0;
    RigidTransform d_transf;
};

struct StripSolution {
    Strip strip;
    LayoutSnapshot layout_snapshot;
    double time_stamp = 0.0;

    f32 density(const StripInstance& instance) const { return layout_snapshot.density(instance); }
    f32 strip_width() const { return strip.width; }
};

struct StripProblem {
    StripInstance instance;
    Strip strip;
    Layout layout;
    std::vector<usize> part_demand_qtys;

    explicit StripProblem(StripInstance inst) : instance(std::move(inst)) {
        for (auto& [_, qty] : instance.parts) part_demand_qtys.push_back(qty);
        strip = instance.base_strip;
        layout = Layout(strip.to_container());
    }

    void change_strip_width(f32 new_width) {
        strip.set_width(new_width);
        layout.swap_container_incremental(strip.to_container());
    }

    void fit_strip() {
        f32 item_x_max = -std::numeric_limits<f32>::infinity();
        layout.placed_parts.for_each(
            [&](PartKey, const PlacedPart& pi) { item_x_max = max_f(item_x_max, pi.shape->bbox.x_max); });
        item_x_max *= 1.00001f;
        f32 fitted = item_x_max + (strip.shape_modify_config.offset.value_or(0.0f));
        change_strip_width(fitted);
    }

    PartKey place_item(const Placement& placement) {
        part_demand_qtys[placement.part_id] -= 1;
        const Part& part = instance.part(placement.part_id);
        return layout.place_item(part, placement.d_transf);
    }

    Placement remove_item(PartKey pkey) {
        PlacedPart pi = layout.remove_item(pkey);
        part_demand_qtys[pi.part_id] += 1;
        return Placement{pi.part_id, pi.d_transf};
    }

    StripSolution save() const {
        StripSolution sol;
        sol.layout_snapshot = layout.save();
        sol.strip = strip;
        sol.time_stamp = now_seconds();
        return sol;
    }

    void restore(const StripSolution& solution) {
        if (strip == solution.strip) {
            layout.restore(solution.layout_snapshot);
        } else {
            layout = Layout::from_snapshot(solution.layout_snapshot);
            strip = solution.strip;
        }
        for (usize id = 0; id < part_demand_qtys.size(); ++id) part_demand_qtys[id] = instance.part_qty(id);
        layout.placed_parts.for_each([&](PartKey, const PlacedPart& pi) { part_demand_qtys[pi.part_id] -= 1; });
    }

    f32 density() const { return layout.density(instance); }
    f32 strip_width() const { return strip.width; }
    usize n_placed_items() const { return layout.placed_parts.size(); }
};

} // namespace nest_physics
