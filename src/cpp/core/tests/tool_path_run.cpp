// The way of a tool around plates, as text, for tool_path_test.py.
//
// In:  per plate "thickness diameter through tolerance rings", then per ring "points" and per point "x y below, x y above".
// Out: per plate "plate seconds moves rings gaps" or "error text", then the moves with their poses,
// the rings of the area, the gaps, the holds and the room.
#include <chrono>
#include <iomanip>
#include <iostream>

#include "../cutting/tool_room.h"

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
                std::cin >> in.below[k][i][0] >> in.below[k][i][1] >> in.above[k][i][0] >>
                    in.above[k][i][1];
        }

        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        const on_core::ToolPath out = on_core::tool_path(in);
        const double seconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

        if (!out.error.empty()) {
            std::cout << "error " << out.error.c_str() << "\n";
            continue;
        }

        const std::chrono::steady_clock::time_point then = std::chrono::steady_clock::now();
        const on_core::ToolRoom room = on_core::tool_room(in, out);
        const double more =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - then).count();
        std::cout << "plate " << std::fixed << std::setprecision(6) << seconds << " "
                  << out.moves.size() << " " << out.area.size() << " " << out.gaps.size() << " "
                  << out.holds.size() << "\n";

        for (const on_core::ToolMove& m : out.moves) {
            std::cout << m.kind << " " << m.ring << " " << m.edge << " " << std::defaultfloat
                      << std::setprecision(17) << m.from << " " << std::defaultfloat
                      << std::setprecision(17) << m.to << " " << m.joined << " " << m.poses.size()
                      << "\n";

            for (const on_core::ToolPose& p : m.poses)
                std::cout << std::defaultfloat << std::setprecision(17) << p.end[0] << " "
                          << std::defaultfloat << std::setprecision(17) << p.end[1] << " "
                          << std::defaultfloat << std::setprecision(17) << p.end[2] << " "
                          << std::defaultfloat << std::setprecision(17) << p.axis[0] << " "
                          << std::defaultfloat << std::setprecision(17) << p.axis[1] << " "
                          << std::defaultfloat << std::setprecision(17) << p.axis[2] << "\n";
        }

        for (const std::vector<std::array<double, 2>>& r : out.area) {
            std::cout << r.size() << "\n";

            for (const std::array<double, 2>& p : r)
                std::cout << std::defaultfloat << std::setprecision(17) << p[0] << " "
                          << std::defaultfloat << std::setprecision(17) << p[1] << "\n";
        }

        for (const on_core::ToolGap& g : out.gaps)
            std::cout << g.kind << " " << g.ring << " " << g.edge << " " << g.edges << " "
                      << std::defaultfloat << std::setprecision(17) << g.at[0] << " "
                      << std::defaultfloat << std::setprecision(17) << g.at[1] << " "
                      << std::defaultfloat << std::setprecision(17) << g.size << "\n";

        for (const on_core::ToolHold& h : out.holds)
            std::cout << h.ring << " " << h.edge << " " << h.reason << " " << h.by_ring << " "
                      << h.by_edge << " " << std::defaultfloat << std::setprecision(17) << h.from
                      << " " << std::defaultfloat << std::setprecision(17) << h.to << " "
                      << std::defaultfloat << std::setprecision(17) << h.at[0] << " "
                      << std::defaultfloat << std::setprecision(17) << h.at[1] << " "
                      << std::defaultfloat << std::setprecision(17) << h.size << " "
                      << std::defaultfloat << std::setprecision(17) << h.fits << "\n";

        std::cout << "room " << std::fixed << std::setprecision(6) << more << " "
                  << room.rings.size() << " " << std::defaultfloat << std::setprecision(17)
                  << room.most << "\n";

        for (size_t k = 0; k < room.rings.size(); k++) {
            std::cout << room.ring[k] << " " << room.rings[k].size() << "\n";

            for (const std::array<double, 2>& p : room.rings[k])
                std::cout << std::defaultfloat << std::setprecision(17) << p[0] << " "
                          << std::defaultfloat << std::setprecision(17) << p[1] << "\n";
        }
    }
}
