// A flat plate out of a solid: front and back, thickness and outline.
#pragma once

#include "plate_shape.h"

namespace on_core::plate_reading {

/// Reads a solid that is a flat plate, or says why it is none.
class PlateReader {
public:
    PlateReader(const PlateSolid& solid_, double tol_)
        : solid(solid_), tol(tol_), role(solid_.size(), Role::upright) {
    }

    /// Finds the two large faces and checks all others against them.
    Shape read() {
        const std::vector<Side> sides = flat_sides(solid, tol, areas);

        if (sides.empty())
            return s;

        const Side* main = biggest(sides);
        s.origin = main->origin;
        set_frame(s, main->normal);
        measure();
        s.state = PLATE_NOT_FLAT;
        s.thickness = -bottom;

        if (top > tol || s.thickness <= tol)
            return s;

        if (const int state = sort_faces(); state != PLATE) {
            s.state = state;
            return s;
        }

        if (const int state = make_outline(); state != PLATE) {
            s.state = state;
            return s;
        }

        if (s.rings[0].empty() || !sort_rings(s.rings[0]))
            return s;

        Pt along;

        if (least_width(s.rings[0][0], along) < s.thickness - tol) {
            s.state = PLATE_BAR;
            return s;
        }

        find_sources();
        move_origin(s, centroid(s.rings[0]), {&s.rings[0], &s.rings[1], &s.rings[2]});

        if (slanted)
            s.state = PLATE_SLANTED;
        else
            s.state = PLATE;

        return s;
    }

private:
    /// What a face is to the plate.
    enum class Role {
        front,
        back,
        upright,
        slanted
    };

    double height(const Point3a& p) const {
        return dot(sub(p, s.origin), s.z);
    }

    Pt flat(const Point3a& p) const {
        double z;
        return flatten(s, p, z);
    }

    /// How far the solid reaches up, down and to the sides.
    void measure() {
        const auto add = [&](const Point3a& p) {
            top = std::max(top, height(p));
            bottom = std::min(bottom, height(p));
        };

        for (const PlateFace& face : solid) {
            for (const std::vector<std::array<double, 3>>& loop : face.loops)
                for (const Point3a& p : loop) {
                    add(p);
                    const Pt q = flat(p);
                    reach = std::max({reach, std::fabs(q[0]), std::fabs(q[1])});
                }

            if (!face.planar)
                for (const Point3a& p : face.points)
                    add(p);
        }
    }

    /// Does the face lie parallel to the front, and between it and the back or on one of them?
    bool is_level(const PlateFace& face, double& low, double& high) const {
        low = BIG;
        high = -BIG;

        for (const std::vector<std::array<double, 3>>& loop : face.loops)
            for (const Point3a& p : loop) {
                low = std::min(low, height(p));
                high = std::max(high, height(p));
            }

        Point3a n = face.normals[0];
        unitize(n);

        return high - low <= tol && std::fabs(dot(n, s.z)) > 0.5;
    }

    /// Finds what every face is to the plate. PLATE, or the state of what is none.
    int sort_faces() {
        bool pocket = false;
        bool back = false;

        for (size_t f = 0; f < solid.size(); f++) {
            const PlateFace& face = solid[f];

            if (face.planar && areas[f] <= 0)
                continue;

            double low;
            double high;

            if (face.planar && is_level(face, low, high)) {
                const bool up = dot(face.normals[0], s.z) > 0;

                if (up && low >= -tol) {
                    role[f] = Role::front;
                } else if (!up && high <= bottom + tol) {
                    role[f] = Role::back;
                    back = true;
                } else {
                    pocket = true;
                }

                continue;
            }

            double lean = 0;

            for (Point3a n : face.normals)
                if (unitize(n))
                    lean = std::max(lean, std::fabs(dot(n, s.z)));

            if (lean * s.thickness <= tol)
                continue;

            role[f] = Role::slanted;
            slanted = true;
            (face.planar ? s.slanted_planar : s.slanted_curved)++;
        }

        if (!back)
            return PLATE_NOT_FLAT;

        if (pocket)
            return PLATE_POCKET;

        return PLATE;
    }

    /// The loops of a face in the plane of the plate.
    Rings loops_of(const PlateFace& face) const {
        Rings out;

        for (const std::vector<std::array<double, 3>>& loop : face.loops) {
            if (loop.size() < 3)
                continue;

            out.emplace_back();

            for (const Point3a& p : loop)
                out.back().push_back(flat(p));
        }

        return out;
    }

    /// PLATE, or the state of what is none.
    int make_outline() {
        const Grid grid(reach, tol);
        Paths64 front;
        Paths64 back;
        Paths64 all;
        std::vector<Paths64> leaning;
        loops.resize(solid.size());

        for (size_t f = 0; f < solid.size(); f++) {
            if (role[f] == Role::upright)
                continue;

            loops[f] = loops_of(solid[f]);
            // The regions of slanted faces have no common direction: even-odd makes each of them
            // right on its own.
            const Paths64 region =
                Clipper2Lib::Union(grid.paths(loops[f]), Clipper2Lib::FillRule::EvenOdd);
            all.insert(all.end(), region.begin(), region.end());

            if (role[f] == Role::front)
                front.insert(front.end(), region.begin(), region.end());

            if (role[f] == Role::back)
                back.insert(back.end(), region.begin(), region.end());

            if (role[f] == Role::slanted && solid[f].planar)
                leaning.push_back(region);
        }

        front = grid.join(front);
        back = grid.join(back);
        const Paths64 outline = grid.join(all);
        s.rings[0] = grid.rings(outline);

        if (!slanted)
            return PLATE;

        const Paths64 both = Clipper2Lib::Intersect(front, back, Clipper2Lib::FillRule::NonZero);

        for (const Paths64& region : leaning) {
            const Paths64 in_both =
                Clipper2Lib::Intersect(region, both, Clipper2Lib::FillRule::NonZero);

            if (!std::all_of(in_both.begin(), in_both.end(), [&](const Path64& p) {
                    return grid.narrow(p, 4);
                }))
                return PLATE_CUT_IN_EDGE;
        }

        if (const int state = check_rounded(grid.rings(both)); state != PLATE)
            return state;

        if (has_pocket(outline, both, grid))
            return PLATE_POCKET;

        s.rings[1] = grid.rings(front);
        s.rings[2] = grid.rings(back);

        return PLATE;
    }

    /// Rounded edges stay inside the outline and outside of what front and back have in common.
    int check_rounded(const Rings& both) const {
        for (size_t f = 0; f < solid.size(); f++) {
            if (role[f] != Role::slanted || solid[f].planar)
                continue;

            for (const Point3a& p : solid[f].points) {
                bool inside;
                const Pt q = flat(p);

                if (edge_distance(s.rings[0], q, inside) > 2 * tol && !inside)
                    return PLATE_NOT_FLAT;

                if (edge_distance(both, q, inside) > 2 * tol && inside)
                    return PLATE_CUT_IN_EDGE;
            }
        }

        return PLATE;
    }

    /// Where front or back is missing there is a slanted edge, along the outline or a hole, or else
    /// a pocket.
    bool has_pocket(const Paths64& outline, const Paths64& both, const Grid& grid) const {
        Clipper2Lib::PolyTree64 thinner;
        Clipper2Lib::Clipper64 clip;
        clip.AddSubject(outline);
        clip.AddClip(both);
        clip.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::NonZero, thinner);
        std::vector<const Clipper2Lib::PolyPath64*> pieces;

        for (size_t i = 0; i < thinner.Count(); i++)
            pieces.push_back(thinner[i]);

        while (!pieces.empty()) {
            const Clipper2Lib::PolyPath64* piece = pieces.back();
            pieces.pop_back();
            Paths64 rings{piece->Polygon()};

            for (size_t i = 0; i < piece->Count(); i++) {
                const Clipper2Lib::PolyPath64* hole = (*piece)[i];
                rings.push_back(hole->Polygon());

                for (size_t k = 0; k < hole->Count(); k++)
                    pieces.push_back((*hole)[k]);
            }

            grid.drop_spikes_of(rings);

            if (!is_edge(rings, grid))
                return true;
        }

        return false;
    }

    /// A piece that is only noise, or of whose border at least a fifth lies on the outline.
    bool is_edge(const Paths64& rings, const Grid& grid) const {
        double area = 0;
        double around = 0;
        double touching = 0;

        for (const Path64& p : rings) {
            area += Clipper2Lib::Area(p);
            around += Clipper2Lib::Length(p, true) / grid.scale;
        }

        if (std::fabs(area) / (grid.scale * grid.scale) <= tol * around)
            return true;

        for (const Ring& r : grid.rings(rings))
            for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
                bool inside;
                const Pt middle{0.5 * (r[i][0] + r[j][0]), 0.5 * (r[i][1] + r[j][1])};

                if (edge_distance(s.rings[0], middle, inside) <= tol)
                    touching += std::hypot(r[i][0] - r[j][0], r[i][1] - r[j][1]);
            }

        return touching >= 0.2 * around;
    }

    /// A ring with its box, and the loop of the solid it is equal to.
    struct Known {
        double area;
        Pt lo;
        Pt hi;
        int face = -1;
        int loop = -1;

        explicit Known(const Ring& r)
            : area(std::fabs(signed_area(r))), lo{BIG, BIG}, hi{-BIG, -BIG} {
            for (const Pt& p : r)
                for (int i = 0; i < 2; i++) {
                    lo[i] = std::min(lo[i], p[i]);
                    hi[i] = std::max(hi[i], p[i]);
                }
        }
    };

    /// The loops of front and back, sorted by their left end.
    std::vector<Known> known_loops() const {
        std::vector<Known> known;

        for (size_t f = 0; f < solid.size(); f++) {
            if (role[f] != Role::front && role[f] != Role::back)
                continue;

            size_t l = 0;

            for (size_t i = 0; i < solid[f].loops.size(); i++) {
                if (solid[f].loops[i].size() < 3)
                    continue;

                known.emplace_back(loops[f][l++]);
                known.back().face = static_cast<int>(f);
                known.back().loop = static_cast<int>(i);
            }
        }

        std::sort(known.begin(), known.end(), [](const Known& a, const Known& b) {
            return a.lo < b.lo || (a.lo == b.lo && a.face < b.face);
        });

        return known;
    }

    /// A ring that is a loop of a face is taken from there, for its curves.
    void find_sources() {
        const std::vector<Known> known = known_loops();

        for (const Ring& ring : s.rings[0]) {
            s.source.push_back({-1, -1});
            const Known r(ring);
            const double slack = 0.5 * tol * length(ring);
            auto k = std::lower_bound(
                known.begin(),
                known.end(),
                r.lo[0] - tol, [](const Known& a, double x) {
                    return a.lo[0] < x;
                }
            );

            for (; k != known.end() && k->lo[0] <= r.lo[0] + tol; ++k)
                if (std::fabs(k->lo[1] - r.lo[1]) <= tol && std::fabs(k->hi[0] - r.hi[0]) <= tol &&
                    std::fabs(k->hi[1] - r.hi[1]) <= tol && std::fabs(k->area - r.area) <= slack) {
                    s.source.back() = {k->face, k->loop};
                    break;
                }
        }
    }

    const PlateSolid& solid;
    const double tol;
    Shape s;
    std::vector<double> areas; // of the flat faces
    std::vector<Role> role;    // of every face
    std::vector<Rings> loops;  // of every face, in the plane of the plate
    bool slanted = false;      // some edges are
    double top = -BIG;
    double bottom = BIG;
    double reach = 0;
};

inline Shape read_plate(const PlateSolid& solid, double tol) {
    return PlateReader(solid, tol).read();
}

} // namespace on_core::plate_reading
