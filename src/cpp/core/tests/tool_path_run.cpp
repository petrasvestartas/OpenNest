// The way of a tool around plates, as text, for tool_path_test.py.
//
// In:  per plate "thickness diameter through tolerance rings", then per ring "points" and per point "x y below, x y above".
// Out: per plate "plate seconds moves rings gaps" or "error text", then the moves with their poses, the rings of the area, the gaps, the holds and the room.
#include <chrono>
#include <cstdio>
#include <iostream>

#include "tool_room.h"

int main() {
    on_core::ToolPathInput in;
    size_t rings = 0;
    while (std::cin >> in.thickness >> in.diameter >> in.through >> in.tolerance >> rings) {
        in.below.assign(rings, {});
        in.above.assign(rings, {});
        for (size_t k = 0; k < rings; k++) {
            size_t n = 0;
            std::cin >> n;
            in.below[k].resize(n);
            in.above[k].resize(n);
            for (size_t i = 0; i < n; i++)
                std::cin >> in.below[k][i][0] >> in.below[k][i][1] >> in.above[k][i][0] >> in.above[k][i][1];
        }
        const auto start = std::chrono::steady_clock::now();
        const on_core::ToolPath out = on_core::tool_path(in);
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (!out.error.empty()) {
            std::printf("error %s\n", out.error.c_str());
            continue;
        }
        const auto then = std::chrono::steady_clock::now();
        const on_core::ToolRoom room = on_core::tool_room(in, out);
        const double more = std::chrono::duration<double>(std::chrono::steady_clock::now() - then).count();
        std::printf("plate %.6f %zu %zu %zu %zu\n", seconds, out.moves.size(), out.area.size(), out.gaps.size(),
                    out.holds.size());
        for (const auto& m : out.moves) {
            std::printf("%d %d %d %.17g %.17g %d %zu\n", m.kind, m.ring, m.edge, m.from, m.to, m.joined,
                        m.poses.size());
            for (const auto& p : m.poses)
                std::printf("%.17g %.17g %.17g %.17g %.17g %.17g\n", p.end[0], p.end[1], p.end[2], p.axis[0], p.axis[1],
                            p.axis[2]);
        }
        for (const auto& r : out.area) {
            std::printf("%zu\n", r.size());
            for (const auto& p : r) std::printf("%.17g %.17g\n", p[0], p[1]);
        }
        for (const auto& g : out.gaps)
            std::printf("%d %d %d %d %.17g %.17g %.17g\n", g.kind, g.ring, g.edge, g.edges, g.at[0], g.at[1], g.size);
        for (const auto& h : out.holds)
            std::printf("%d %d %d %d %d %.17g %.17g %.17g %.17g %.17g %.17g\n", h.ring, h.edge, h.reason, h.by_ring,
                        h.by_edge, h.from, h.to, h.at[0], h.at[1], h.size, h.fits);
        std::printf("room %.6f %zu %.17g\n", more, room.rings.size(), room.most);
        for (size_t k = 0; k < room.rings.size(); k++) {
            std::printf("%d %zu\n", room.ring[k], room.rings[k].size());
            for (const auto& p : room.rings[k]) std::printf("%.17g %.17g\n", p[0], p[1]);
        }
    }
}
