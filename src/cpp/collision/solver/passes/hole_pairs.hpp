// Holes first: small parts that ride in the hole of a larger one through the nest. The search sees
// neither the hole nor the rider; the rider gets its place when its host has one (seat_riders).
#pragma once
#include "grid_search.hpp"

namespace nest_physics {

/// A small part that travels in the hole of a larger one.
struct HolePair {
    int small;
    int host;
    RigidTransform rel; // of the small part in the centred frame of its host
    f32 hole_w;         // width of the hole, for NP_TEST_POKE
};

/// The parts without a host that are smaller than the hole, the largest first.
inline std::vector<int> candidates_for_hole(
    const std::vector<std::pair<Part, usize>>& parts,
    int host,
    const Polygon& hole,
    const std::vector<char>& rides
) {
    const auto area = [&](int i) {
        return parts[(usize)i].first.collision_shape->area;
    };
    std::vector<int> found;

    for (int i = 0; i < (int)parts.size(); ++i)
        if (i != host && !rides[(usize)i] && area(i) < hole.area)
            found.push_back(i);

    std::stable_sort(found.begin(), found.end(), [&](int a, int b) {
        return area(a) > area(b);
    });

    return found;
}

/// Fills the holes of all parts before the nest. `rides[i]`: part i has a host and is not for the
/// search.
inline std::vector<HolePair> precompute_hole_pairs(
    const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes, std::vector<char>& rides
) {
    std::vector<HolePair> pairs;

    for (int host = 0; host < (int)parts.size(); ++host)
        for (const Polygon& hole : part_holes[(usize)host]) {
            std::vector<Polygon> taken;

            for (const int small : candidates_for_hole(
                     parts,
                     host,
                     hole,
                     rides
                 )) {
                const Part& part = parts[(usize)small].first;
                HoleRoom room{hole, taken};
                std::optional<FreePlace> place = find_place(
                    *part.collision_shape,
                    post_pass_angles(part, HOLE_ANGLES),
                    hole.bbox,
                    HOLE_SLACK,
                    HOLE_STEPS,
                    room
                );

                if (!place)
                    continue;

                pairs.push_back(
                    {small,
                        host,
                        place->pose,
                        hole.bbox.width()}
                );
                taken.push_back(std::move(place->outline));
                rides[(usize)small] = 1;
            }
        }

    return pairs;
}

/// The hole of another part on the same sheet in which part `small` lies wholly, or none.
inline std::optional<HolePair> host_in_layout(
    const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes,
    const std::vector<RigidTransform>& pose,
    const std::vector<int>& sheet,
    int small
) {
    if (sheet[(usize)small] < 0)
        return std::nullopt;

    const Polygon& shape = *parts[(usize)small].first.collision_shape;

    for (int host = 0; host < (int)parts.size(); ++host) {
        if (host == small || sheet[(usize)host] != sheet[(usize)small] ||
            part_holes[(usize)host].empty())
            continue;

        const AffineTransform to_host =
            pose[(usize)small].compose().transform(pose[(usize)host].compose().inverse());
        const Polygon in_host = shape.transform_clone(to_host);

        for (const Polygon& hole : part_holes[(usize)host])
            if (shape.area < hole.area && poly_subset(in_host, hole))
                return HolePair{small,
                    host,
                    to_host.decompose(),
                    hole.bbox.width()};
    }

    return std::nullopt;
}

/// Takes the pairs from a layout (np_nest_multi) in place of searching them. The search sees parts
/// as solid: without this every part in a hole would start in collision with its host. A part whose
/// host rides itself is searched. `sheet[i]` < 0: part i has no place yet.
inline std::vector<HolePair> seeded_hole_pairs(
    const std::vector<std::pair<Part, usize>>& parts,
    const std::vector<std::vector<Polygon>>& part_holes,
    const std::vector<RigidTransform>& pose,
    const std::vector<int>& sheet,
    std::vector<char>& rides
) {
    std::vector<std::optional<HolePair>> found;

    for (int i = 0; i < (int)parts.size(); ++i)
        found.push_back(host_in_layout(
            parts,
            part_holes,
            pose,
            sheet,
            i
        ));

    std::vector<HolePair> pairs;

    for (const std::optional<HolePair>& pair : found) {
        if (!pair || found[(usize)pair->host])
            continue;

        pairs.push_back(*pair);
        rides[(usize)pair->small] = 1;
    }

    return pairs;
}

} // namespace nest_physics
