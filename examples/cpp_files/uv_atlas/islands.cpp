#include "islands.hpp"

#include "clipper2/clipper.h"

#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace clip = Clipper2Lib;

namespace {

// Clipper2 calculates with whole numbers: 2^30 steps along the longest side of what it gets.
constexpr double steps = 1 << 30;

// ---- which faces belong together ----------------------------------------------------------------

// Groups of numbers that grow together (disjoint sets).
class Groups {
public:
    explicit Groups(size_t count) : parent_(count) {
        std::iota(parent_.begin(), parent_.end(), 0);
    }

    int find(int i) {
        while (parent_[i] != i)
            i = parent_[i] = parent_[parent_[i]];

        return i;
    }

    void join(int i, int k) {
        parent_[find(i)] = find(k);
    }

private:
    std::vector<int> parent_;
};

// Two corners are the same when position and texture coordinate are equal. The values are compared,
// not their numbers in the file: many programs write the same point several times.
class Corners {
public:
    explicit Corners(const Model& model) : model_(model) {
    }

    int number_of(const Face& face, size_t corner) {
        const std::array<double, 3>& position = model_.positions[face.positions[corner]];
        const Point uv = face.uv[corner];
        const std::array<double, 5> key{position[0],
            position[1],
            position[2],
            uv.x,
            uv.y};

        return numbers_.try_emplace(key, (int)numbers_.size()).first->second;
    }

private:
    const Model& model_;
    std::map<std::array<double, 5>, int> numbers_;
};

// Faces with a common edge are in one group. Any number of faces may share an edge.
std::vector<std::vector<int>> connected_faces(const Model& model) {
    Corners corners(model);
    Groups groups(model.faces.size());
    std::map<std::pair<int, int>, int> face_at_edge;

    for (size_t f = 0; f < model.faces.size(); ++f) {
        const Face& face = model.faces[f];

        for (size_t i = 0; i < face.uv.size(); ++i) {
            const int start = corners.number_of(face, i);
            const int end = corners.number_of(face, (i + 1) % face.uv.size());
            const auto [entry, is_new] = face_at_edge.try_emplace(std::minmax(start, end), (int)f);

            if (!is_new)
                groups.join((int)f, entry->second);
        }
    }

    std::map<int, std::vector<int>> members;

    for (size_t f = 0; f < model.faces.size(); ++f)
        if (!model.faces[f].uv.empty())
            members[groups.find((int)f)].push_back((int)f);

    std::vector<std::vector<int>> result;

    for (auto& [group, faces] : members)
        result.push_back(std::move(faces));

    std::sort(result.begin(), result.end()); // in the order of the file

    return result;
}

// ---- the outline of a group ---------------------------------------------------------------------

Box box_of(const Model& model, const std::vector<int>& faces) {
    Box box;

    for (const int f : faces)
        box.add(model.faces[f].uv);

    return box;
}

clip::Path64 to_path(const Ring& ring, Point origin, double steps_per_unit) {
    clip::Path64 path;

    for (const Point& p : ring)
        path.emplace_back(
            std::llround((p.x - origin.x) * steps_per_unit),
            std::llround((p.y - origin.y) * steps_per_unit)
        );

    return path;
}

Ring to_ring(const clip::Path64& path, double steps_per_unit) {
    Ring ring;

    for (const clip::Point64& p : path)
        ring.push_back({(double)p.x / steps_per_unit, (double)p.y / steps_per_unit});

    return ring;
}

int count_outlines(const clip::Paths64& paths) {
    return (int)std::count_if(paths.begin(), paths.end(), [](const clip::Path64& p) {
        return clip::Area(p) > 0;
    });
}

// The union of all faces. It also holds for faces that are turned over, lie on each other or cross
// themselves, where a walk along the open edges would go wrong.
clip::Paths64 union_of(const clip::Paths64& faces) {
    clip::Paths64 counter_clockwise;

    for (clip::Path64 face : faces) {
        if (face.size() > 3) { // may cross itself, then no single direction is right
            const clip::Paths64 parts = clip::Union({face}, clip::FillRule::NonZero);
            counter_clockwise.insert(counter_clockwise.end(), parts.begin(), parts.end());
            continue;
        }

        if (clip::Area(face) < 0)
            std::reverse(face.begin(), face.end());

        counter_clockwise.push_back(face);
    }

    return clip::Union(counter_clockwise, clip::FillRule::NonZero);
}

// The faces and a hair-thin line along all their edges. So an island stays in one piece where its
// faces meet only in a point, and a face without area gets one.
clip::Paths64 union_with_edges(const clip::Paths64& faces, double line_width) {
    clip::Paths64 all = clip::InflatePaths(
        faces,
        line_width / 2,
        clip::JoinType::Square,
        clip::EndType::Joined
    );
    const clip::Paths64 area = union_of(faces);
    all.insert(all.end(), area.begin(), area.end());

    return clip::Union(all, clip::FillRule::NonZero);
}

Island make_island(const Model& model, const std::vector<int>& faces, double line_width) {
    const Box box = box_of(model, faces);
    const double steps_per_unit = steps / std::max({box.width(), box.height(), line_width});

    Island island;
    island.faces = faces;
    island.centre = box.centre();
    island.outside = box.low.x < 0 || box.low.y < 0 || box.high.x > 1 || box.high.y > 1;

    clip::Paths64 paths;
    double sum = 0;
    double sum_of_sizes = 0;

    for (const int f : faces) {
        const double area = signed_area(model.faces[f].uv);
        sum += area;
        sum_of_sizes += std::abs(area);
        paths.push_back(to_path(model.faces[f].uv, island.centre, steps_per_unit));
    }

    island.mirrored = sum < 0;

    clip::Paths64 rings = union_of(paths);
    island.area = clip::Area(rings) / (steps_per_unit * steps_per_unit);
    island.folded = sum_of_sizes > island.area * 1.0001 + line_width * line_width;
    island.thin = count_outlines(rings) != 1;

    if (island.thin)
        rings = union_with_edges(paths, line_width * steps_per_unit);

    if (count_outlines(rings) != 1)
        throw std::runtime_error("An island has no clear outline.");

    // Rounding can leave holes of a few steps between faces. Nothing fits into them.
    const double smallest_hole = line_width * line_width;

    for (const clip::Path64& path : rings) {
        const Ring ring = to_ring(path, steps_per_unit);
        const double area = signed_area(ring);

        if (area > 0)
            island.shape.outer = ring;
        else if (-area > smallest_hole)
            island.shape.holes.push_back(ring);
    }

    return island;
}

double total_area(const Model& model) {
    double area = 0;

    for (const Face& face : model.faces)
        if (!face.uv.empty())
            area += std::abs(signed_area(face.uv));

    return area;
}

} // namespace

std::vector<Island> find_islands(const Model& model) {
    const double area = total_area(model);

    if (area <= 0)
        throw std::runtime_error(
            "The model has no texture coordinates, or none of its faces has an area in the texture."
        );

    const double line_width =
        std::sqrt(area) / 5000; // less than a pixel in a texture of 4096 pixels

    std::vector<Island> islands;

    for (const std::vector<int>& faces : connected_faces(model))
        islands.push_back(make_island(model, faces, line_width));

    return islands;
}

double covered_share(const std::vector<Polygon>& shapes) {
    clip::Paths64 rings;

    for (const Polygon& shape : shapes) {
        rings.push_back(to_path(shape.outer, {}, steps));

        for (const Ring& hole : shape.holes)
            rings.push_back(to_path(hole, {}, steps));
    }

    const clip::Path64 square = to_path(rectangle(1, 1).outer, {}, steps);

    return clip::Area(clip::Intersect(rings, {square}, clip::FillRule::Positive)) / (steps * steps);
}
