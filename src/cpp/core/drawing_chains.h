// Chains out of lines that meet at their ends: around every group of them the outer boundary. What
// is left inside or hangs on it stays open.
#pragma once
#include <map>

#include "drawing_lines.h"

namespace on_core::drawing_lines {

/// Every line can be passed in two ways: 2 i leaves with its front, 2 i + 1 with its back. A chain
/// is a row of such numbers.
class ChainTracer {
public:
    std::vector<std::vector<int>> closed;
    std::vector<std::vector<int>> open;
    std::vector<Pt> branches; // where more than two lines meet

    /// `node`: per end of a line (2 i its front, 2 i + 1 its back) the place at which it lies.
    ChainTracer(const std::vector<std::vector<Pt>>& lines_, const std::vector<int>& node_)
        : lines(lines_),
          node(node_),
          count(2 * static_cast<int>(lines_.size())),
          hanging(lines_.size(), 0),
          used(lines_.size(), 0),
          next(2 * lines_.size(), -1),
          border(2 * lines_.size(), -1),
          group(2 * lines_.size()) {
        for (int e = 0; e < count; e++)
            ends[node[e]].push_back(e);
    }

    void trace() {
        find_hanging();
        find_next();

        for (const int first : outer_borders())
            walk_border(first);

        join_rest();
    }

private:
    /// Lines that end nowhere, again and again: they are part of no closed chain.
    void find_hanging() {
        const auto single = [&](int place) {
            const std::vector<int>& here = ends[place];
            return std::count_if(here.begin(), here.end(), [&](int e) {
                return !hanging[e / 2];
            }) == 1;
        };
        std::vector<int> places;

        for (const std::pair<const int, std::vector<int>>& e : ends)
            if (single(e.first))
                places.push_back(e.first);

        while (!places.empty()) {
            const int place = places.back();
            places.pop_back();

            if (!single(place))
                continue;

            const std::vector<int>& here = ends[place];
            const int e = *std::find_if(here.begin(), here.end(), [&](int k) {
                return !hanging[k / 2];
            });
            hanging[e / 2] = 1;
            places.push_back(node[e ^ 1]);
        }
    }

    std::vector<Pt> line(int e) const {
        std::vector<Pt> p = lines[e / 2];

        if (e % 2)
            std::reverse(p.begin(), p.end());

        return p;
    }

    double direction(int e) const {
        const std::vector<Pt> p = line(e);
        return std::atan2(p[1].y - p[0].y, p[1].x - p[0].x);
    }

    /// How a walk goes on at every place: arriving against e with the next one clockwise, so the
    /// area lies on its left.
    void find_next() {
        for (const auto& [place, here] : ends) {
            std::vector<std::pair<double, int>> around;

            for (int e : here)
                if (!hanging[e / 2])
                    around.push_back({direction(e), e});

            std::sort(around.begin(), around.end());

            for (size_t i = 0; i < around.size(); i++)
                next[around[i].second ^ 1] = around[(i + around.size() - 1) % around.size()].second;

            for (size_t i = 1; i < around.size(); i++)
                group.join(around[0].second, around[i].second);

            if (around.size() > 2)
                branches.push_back(line(around[0].second)[0]);
        }

        for (int e = 0; e < count; e += 2)
            group.join(e, e + 1);
    }

    /// Walks around every area. Of every group the walk with the least area, below 0, is the one
    /// around it: its first line.
    std::vector<int> outer_borders() {
        std::map<int, std::pair<double, int>> outer;

        for (int e = 0; e < count; e++) {
            if (hanging[e / 2] || border[e] >= 0)
                continue;

            double area = 0;
            const Pt o = line(e)[0];

            for (int k = e; border[k] < 0; k = next[k]) {
                border[k] = e;
                const std::vector<Pt> p = line(k);

                for (size_t i = 1; i < p.size(); i++)
                    area += 0.5 * cross(p[i - 1] - o, p[i] - o);
            }

            const auto found = outer.try_emplace(group.root(e), area, e).first;

            if (area < found->second.first)
                found->second = {area, e};
        }

        std::vector<int> first;

        for (const std::pair<const int, std::pair<double, int>>& g : outer)
            first.push_back(g.second.second);

        return first;
    }

    /// Follows a border from one end back to itself and closes the loops on the way.
    void walk_border(int first) {
        std::vector<int> walk;
        int k = first;

        do {
            if (border[k ^ 1] != first) { // else a line between two parts, passed twice
                walk.push_back(k);
                close_loop(walk, node[k ^ 1]);
            }

            k = next[k];
        } while (k != first);
    }

    /// Back at a place it has been at: a loop of its own.
    void close_loop(std::vector<int>& walk, int place) {
        const auto start = std::find_if(walk.begin(), walk.end(), [&](int e) {
            return node[e] == place;
        });

        if (start == walk.end())
            return;

        closed.emplace_back(start, walk.end());

        for (int e : closed.back())
            used[e / 2] = 1;

        walk.erase(start, walk.end());
    }

    /// The other lines, joined where exactly two of them meet.
    void join_rest() {
        std::map<int, std::vector<int>> rest;

        for (int e = 0; e < count; e++)
            if (!used[e / 2])
                rest[node[e]].push_back(e);

        const auto joins = [&](int place) {
            return rest[place].size() == 2 && ends[place].size() == 2;
        };
        const auto follow = [&](int e) {
            open.emplace_back();

            while (!used[e / 2]) {
                used[e / 2] = 1;
                open.back().push_back(e);
                const int place = node[e ^ 1];

                if (!joins(place))
                    break;

                const std::vector<int>& here = rest[place];

                if (here[0] == (e ^ 1))
                    e = here[1];
                else
                    e = here[0];
            }
        };

        for (const auto& [place, here] : rest)
            if (!joins(place))
                for (int e : here)
                    if (!used[e / 2])
                        follow(e);

        for (int e = 0; e < count; e += 2)
            if (!used[e / 2])
                follow(e);
    }

    const std::vector<std::vector<Pt>>& lines;
    const std::vector<int>& node;
    const int count;                      // of ends
    std::map<int, std::vector<int>> ends; // at every place
    std::vector<char> hanging;            // per line
    std::vector<char> used;
    std::vector<int> next; // per way: the way after it, and the first one of the walk it belongs to
    std::vector<int> border;
    Union group;
};

} // namespace on_core::drawing_lines
