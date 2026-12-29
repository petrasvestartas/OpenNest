// The last pass of a solve: parts on open ground move into free holes of other parts (the largest
// such part first, the smallest hole that holds it), and the parts left out are tried again on the
// ground this frees.
#pragma once
#include "solve_job.hpp"
#include <numeric>
#include <utility>

namespace constructive::detail {

/// Moves placed parts into holes and fills the room that gets free.
class HolePass {
public:
    int moves = 0; // parts moved into holes
    int added = 0; // parts that were left out and found a place

    HolePass(const Job& job, const Stop& stop) : job_(job), stop_(stop) {
    }

    /// With an order of parts a part stays on its sheet and nothing is added.
    void run(State& state) {
        const int sheets = sheets_of(state.placed);
        move_into_holes(state.placed, sheets);

        if (moves == 0 || job_.config.part_order)
            return;

        for (const auto& [part, copy] : left_out(state.placed))
            added +=
                add(state,
                    part,
                    copy,
                    sheets);

        close_empty_sheets(state.placed);
    }

private:
    /// Moves parts into holes of others, the largest first.
    void move_into_holes(std::vector<Placement>& placed, int sheets) {
        std::vector<std::size_t> order(placed.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            return job_.variant(placed[a].variant).area > job_.variant(placed[b].variant).area;
        });

        for (std::size_t i : order) {
            if (stop_())
                break;

            std::vector<Placement> others = placed;
            others.erase(others.begin() + static_cast<std::ptrdiff_t>(i));

            if (job_.geometry.in_hole(
                    placed[i].variant, {placed[i].x, placed[i].y},
                    others,
                    placed[i].sheet
                ))
                continue;

            moves += move_into_hole(placed[i], others, sheets);
        }
    }

    /// The holes on its own sheet first, then those of the others in order.
    bool move_into_hole(Placement& part, const std::vector<Placement>& others, int sheets) const {
        const int own = part.sheet;

        for (int k = 0; k < (job_.config.part_order ? 1 : sheets); ++k)
            if (place(
                    part,
                    others,
                    k == 0     ? own
                    : k <= own ? k - 1
                               : k,
                    16
                ))
                return true;

        return false;
    }

    /// Places a part that was left out on the first sheet with room.
    bool add(
        State& state,
        int part,
        int copy,
        int sheets
    ) const {
        Placement added{part,
            copy,
            0,
            0,
            0,
            0};

        for (int sheet = 0; sheet < sheets && !stop_(); ++sheet) {
            if (!place(
                    added,
                    state.placed,
                    sheet,
                    job_.config.pack_axis == 1 ? 4 : 0
                ))
                continue;

            state.placed.push_back(added);
            ++state.used[part];

            return true;
        }

        return false;
    }

    /// Puts `part` on `sheet` in the first of its orientations that has a position.
    bool place(
        Placement& part,
        const std::vector<Placement>& others,
        int sheet,
        int direction
    ) const {
        for (int v : job_.geometry.variants_for(part.part)) {
            if (job_.variant(v).extra)
                continue;

            const std::vector<Point> at = job_.geometry.positions(
                v,
                others,
                sheet,
                direction,
                1,
                stop_
            );

            if (at.empty())
                continue;

            part = {part.part,
                part.copy,
                sheet,
                v,
                at.front().x,
                at.front().y};

            return true;
        }

        return false;
    }

    /// Part and copy, the largest first.
    std::vector<std::pair<int, int>> left_out(const std::vector<Placement>& placed) const {
        std::vector<std::vector<bool>> has_place;

        for (int q : job_.quantities)
            has_place.emplace_back(q, false);

        for (const Placement& p : placed)
            has_place[p.part][p.copy] = true;

        std::vector<std::pair<int, int>> waiting;

        for (std::size_t part = 0; part < has_place.size(); ++part)
            for (std::size_t copy = 0; copy < has_place[part].size(); ++copy)
                if (!has_place[part][copy])
                    waiting.emplace_back(static_cast<int>(part), static_cast<int>(copy));

        std::stable_sort(waiting.begin(), waiting.end(), [&](const auto& a, const auto& b) {
            return job_.part_area(a.first) > job_.part_area(b.first);
        });

        return waiting;
    }

    /// The sheets after one that lost all its parts move up.
    static void close_empty_sheets(std::vector<Placement>& placed) {
        std::vector<int> number(static_cast<std::size_t>(sheets_of(placed)), -1);

        for (const Placement& p : placed)
            number[p.sheet] = 0;

        int next = 0;

        for (int& n : number)
            if (n == 0)
                n = next++;

        for (Placement& p : placed)
            p.sheet = number[p.sheet];
    }

    const Job& job_;
    const Stop& stop_;
};

}
