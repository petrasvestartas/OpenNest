// Passes after the nest: parts go into the gaps of earlier sheets, and parts without a sheet are
// tried once more.
#pragma once
#include "grid_search.hpp"
#include <map>

namespace nest_physics {

inline constexpr f32 GAP_SLACK = 1e-3f;

/// One number per part. Two parts have the same one exactly when the search tries the same places
/// for both: the same outline, bit for bit, and the same angles.
inline std::vector<int> gap_search_kinds(
    const std::vector<std::pair<Part, usize>>& parts, int angles
) {
    std::map<std::vector<f32>, int> known;
    std::vector<int> kinds;

    for (const auto& [part, demand] : parts) {
        std::vector<f32> key = post_pass_angles(part, angles);
        key.push_back((f32)key.size()); // keeps angles and coordinates apart

        for (const Point& p : part.collision_shape->vertices) {
            key.push_back(p.x);
            key.push_back(p.y);
        }

        kinds.push_back(known.emplace(std::move(key), (int)known.size()).first->second);
    }

    return kinds;
}

/// The nest fills the sheets one by one, large parts first. A small part that was left for a later
/// sheet may fit into a gap of an earlier one: here it goes forward, the smallest first, since a
/// small one is the most likely to fit.
inline void fill_sheet_gaps(
    Sheets& layout, const std::vector<std::pair<Part, usize>>& parts, const SheetSet& sheets
) {
    if (!g_fill_gaps || layout.placements.size() < 2 || layout.n_sheets < 2)
        return;

    const std::vector<int> order =
        placements_in_order(layout, parts, [](const Polygon& a, const Polygon& b) {
            return a.area < b.area;
        });
    // When a copy of a part found no place on a sheet, the next one finds none either: the same
    // places are tried, and the sheet has only become fuller. With 5 copies of each part this saves
    // most searches.
    const std::vector<int> kinds = gap_search_kinds(parts, gap_angles());

    for (int target = 0; target < layout.n_sheets; ++target) {
        if (post_expired())
            break;

        SheetRoom room(sheets.size_of(target), sheets.keepouts_of(target), GAP_SLACK);

        bool in_use = false;

        for (const SheetPlacement& p : layout.placements)
            if (p.sheet == target) {
                room.taken.add(placed_outline(parts, p));
                in_use = true;
            }

        // A smaller sheet the search did without stays empty.
        if (!in_use)
            continue;

        std::vector<char> no_place(parts.size(), 0); // for this kind

        for (const int i : order) {
            if (post_expired())
                break;

            SheetPlacement& moved = layout.placements[(usize)i];
            const usize kind = (usize)kinds[moved.color_id];

            if (moved.sheet <= target || no_place[kind])
                continue;

            const Part& part = parts[moved.color_id].first;
            std::optional<FreePlace> place = find_place(
                *part.collision_shape,
                post_pass_angles(part, gap_angles()),
                room.box,
                room.slack,
                gap_steps(),
                room
            );

            if (!place) {
                no_place[kind] = 1;
                continue;
            }

            move_to(moved, target, *place);
            room.taken.add(std::move(place->outline));
        }
    }

    recount_sheets(layout, sheets);
}

/// The parts that have no sheet, the largest first.
inline std::vector<usize> unplaced_parts(
    const Sheets& layout, const std::vector<std::pair<Part, usize>>& parts
) {
    std::vector<char> has_sheet(parts.size(), 0);

    for (const SheetPlacement& p : layout.placements)
        if (p.sheet >= 0)
            has_sheet[p.color_id] = 1;

    std::vector<usize> left;

    for (usize i = 0; i < parts.size(); ++i)
        if (!has_sheet[i])
            left.push_back(i);

    std::stable_sort(left.begin(), left.end(), [&](usize a, usize b) {
        return parts[a].first.collision_shape->area > parts[b].first.collision_shape->area;
    });

    return left;
}

/// Parts that ended without a sheet are tried once more on every sheet in use, then on the unused
/// ones, `max_sheets` in all. Without this a part that the nest left out, or that was taken off its
/// sheet, stayed out even beside an empty sheet.
inline void place_leftovers(
    Sheets& layout,
    const std::vector<std::pair<Part, usize>>& parts,
    const SheetSet& sheets,
    int max_sheets
) {
    if (!g_post_fixes || !g_fill_gaps)
        return;

    const std::vector<usize> left = unplaced_parts(layout, parts);

    if (left.empty())
        return;

    std::vector<SheetRoom> rooms;

    for (int s = 0; s < std::max(layout.n_sheets, max_sheets); ++s)
        rooms.emplace_back(sheets.size_of(s), sheets.keepouts_of(s), 0.0f);

    for (const SheetPlacement& p : layout.placements)
        if (p.sheet >= 0 && p.sheet < (int)rooms.size())
            rooms[(usize)p.sheet].taken.add(placed_outline(parts, p));

    for (const usize i : left) {
        if (post_expired())
            break;

        const Part& part = parts[i].first;
        const std::vector<f32> angles = post_pass_angles(part, gap_angles());

        for (int s = 0; s < (int)rooms.size(); ++s) {
            if (g_cancel.load(std::memory_order_relaxed))
                return;

            SheetRoom& room = rooms[(usize)s];
            std::optional<FreePlace> place = find_place(
                *part.collision_shape,
                angles,
                room.box,
                room.slack,
                gap_steps(),
                room
            );

            if (!place)
                continue;

            SheetPlacement added;
            added.color_id = i;
            move_to(added, s, *place);
            layout.placements.push_back(std::move(added));
            room.taken.add(std::move(place->outline));
            layout.n_sheets = std::max(layout.n_sheets, s + 1);
            break;
        }
    }
}

} // namespace nest_physics
