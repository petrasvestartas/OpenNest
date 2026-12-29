// Which parts the search places: all but those too large for every sheet and those that ride in the
// hole of another.
#pragma once
#include <iostream>
#include "../passes/hole_pairs.hpp"
#include "prepare_parts.hpp"

namespace nest_physics {

/// The parts the search gets.
struct SearchList {
    std::vector<std::pair<Part, usize>> parts;
    std::vector<int> index;       // of each of them in PreparedParts
    std::vector<HolePair> riders; // they come back on the sheet of their host (seat_riders)
};

/// The pose of a part as the caller gives it, for the centred outline of the solver.
inline RigidTransform centred_pose(
    double angle,
    double tx,
    double ty,
    Point centre
) {
    const double x = tx + std::cos(angle) * centre.x - std::sin(angle) * centre.y;
    const double y = ty + std::sin(angle) * centre.x + std::cos(angle) * centre.y;

    return RigidTransform((f32)angle, (f32)x, (f32)y);
}

/// Too high for the highest sheet at any angle. Such a part would spoil the whole search: no strip
/// can take it.
inline std::vector<char> too_large(const PreparedParts& prepared, const SheetSet& sheets) {
    f32 highest = sheets.height;

    for (const auto& [width, height] : sheets.dims)
        highest = max_f(highest, height);

    std::vector<char> out;

    for (const auto& [part, demand] : prepared.parts)
        out.push_back(too_tall(part, highest));

    return out;
}

/// A search that starts from a layout keeps the parts in the holes in which they lie there.
inline std::vector<HolePair> riders_of_start(
    const MultiSeed& start, const PreparedParts& prepared, std::vector<char>& rides
) {
    const usize count = prepared.parts.size();
    std::vector<RigidTransform> pose(count);
    std::vector<int> sheet(count, -1);

    for (usize i = 0; i < count; ++i) {
        const int from = prepared.input_index[i];

        if (start.sheet[from] < 0)
            continue;

        pose[i] = centred_pose(
            start.angle[from],
            start.tx[from],
            start.ty[from],
            prepared.centre[i]
        );
        sheet[i] = start.sheet[from];
    }

    std::vector<HolePair> riders = seeded_hole_pairs(
        prepared.parts,
        prepared.holes,
        pose,
        sheet,
        rides
    );

    if (std::getenv("NP_MS_VERBOSE")) {
        usize holes = 0;

        for (const std::vector<Polygon>& h : prepared.holes)
            holes += h.size();

        std::cerr << "[ms] riders taken from the incumbent: " << riders.size() << " (parts "
                  << (int)count << ", seeded "
                  << (int)std::count_if(
                         sheet.begin(), sheet.end(),
                         [](int s) {
                             return s >= 0;
                         }
                     )
                  << ", cut-outs " << holes << ")\n";
    }

    return riders;
}

/// Leaves out parts that are too large or that ride in a hole.
inline SearchList list_for_search(
    const NestInput& in, const PreparedParts& prepared, const SheetSet& sheets
) {
    SearchList list;
    const std::vector<char> left_out = too_large(prepared, sheets);
    std::vector<char> rides(prepared.parts.size(), 0);

    if (g_options.holes_first)
        list.riders = in.multi && in.multi->sheet
                          ? riders_of_start(*in.multi, prepared, rides)
                          : precompute_hole_pairs(prepared.parts, prepared.holes, rides);

    for (usize i = 0; i < prepared.parts.size(); ++i)
        if (!left_out[i] && !rides[i]) {
            list.index.push_back((int)i);
            list.parts.push_back(prepared.parts[i]);
        }

    return list;
}

} // namespace nest_physics
