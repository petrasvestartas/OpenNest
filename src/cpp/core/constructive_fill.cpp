#include "constructive_fill.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <thread>

#include "../constructive/include/nest_constructive.h"
#include "EngineTurn.h"
#include "sheet_layout.h"

namespace on_core {

constexpr int ANOTHER_SOLVE = -3; // nc_solve: a program that calls the engine itself has it

SheetFill constructive_fill(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    const void* nc_solve,
    const std::function<bool()>& stopped,
    const std::function<void(bool)>& runs
) {
    using Solve = decltype(&::nc_solve);

    if (!nc_solve || sheet.rings.empty())
        return {};

    const Solve solve = reinterpret_cast<Solve>(const_cast<void*>(nc_solve));
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;
    const std::vector<double>& outer = sheet.rings[0];

    for (size_t k = 0; k + 1 < outer.size(); k += 2) {
        x0 = std::min(x0, outer[k]);
        x1 = std::max(x1, outer[k]);
        y0 = std::min(y0, outer[k + 1]);
        y1 = std::max(y1, outer[k + 1]);
    }

    const double width = x1 - x0;
    const double height = y1 - y0;
    const double size = std::max(width, height);
    // The engine knows rectangles: holes, and what the outline leaves of its box, are keep-outs.
    std::vector<std::vector<double>> closed;

    for (size_t h = 1; h < sheet.rings.size(); h++) {
        closed.push_back(sheet.rings[h]);

        for (size_t k = 0; k < closed.back().size(); k++)
            closed.back()[k] -= k % 2 ? y0 : x0;
    }

    double area = 0;

    for (size_t k = 0, n = outer.size(); k < n; k += 2)
        area += 0.5 * (outer[k] * outer[(k + 3) % n] - outer[(k + 2) % n] * outer[k + 1]);

    if (width * height - std::fabs(area) > 1e-9 * size * size) {
        const double unit = size / 1000; // frame_keepouts drops pieces that are tiny in mm
        std::vector<double> outline;

        for (size_t k = 0; k < outer.size(); k++)
            outline.push_back((outer[k] - (k % 2 ? y0 : x0)) / unit);

        for (std::vector<double>& piece :
            frame_keepouts(static_cast<int>(outline.size() / 2), outline.data())) {
            for (double& v : piece)
                v *= unit;

            closed.push_back(std::move(piece));
        }
    }

    std::vector<std::vector<double>> turns(groups.size());
    double reach = size;

    for (size_t g = 0; g < groups.size(); g++) {
        const int n = groups[g].rotations;

        for (double v : groups[g].rings[0])
            reach = std::max(reach, std::fabs(v));

        if (n > 0)
            for (int k = 0; k < std::min(n, 360); k++)
                turns[g].push_back(2 * 3.14159265358979323846 * k / n);
    }

    const double scale = std::clamp(1e8 / reach, 100.0, 1e7);

    return [=](const std::vector<int>& pool,
               int seed,
               double seconds,
               double& work) {
        std::map<int, int> copies;

        for (int g : pool)
            copies[g]++;

        std::vector<double> xy;
        std::vector<double> angles;
        std::vector<int> starts;
        std::vector<int> sizes;
        std::vector<int> owners;
        std::vector<int> holes;
        std::vector<int> quantities;
        std::vector<int> mirrors;
        std::vector<int> first;
        std::vector<int> count;
        std::vector<int> group;
        const auto ring = [&](const std::vector<double>& r, int owner, bool hole) {
            starts.push_back(static_cast<int>(xy.size() / 2));
            sizes.push_back(static_cast<int>(r.size() / 2));
            owners.push_back(owner);
            holes.push_back(hole);
            xy.insert(xy.end(), r.begin(), r.end());
        };

        for (const std::vector<double>& r : closed)
            if (r.size() >= 6)
                ring(r, -1, false);

        for (const auto& [g, n] : copies) {
            for (size_t h = 0; h < groups[g].rings.size(); h++)
                if (groups[g].rings[h].size() >= 6)
                    ring(groups[g].rings[h], static_cast<int>(group.size()), h > 0);

            group.push_back(g);
            quantities.push_back(n);
            mirrors.push_back(0);
            first.push_back(static_cast<int>(angles.size()));
            count.push_back(static_cast<int>(turns[g].size()));
            angles.insert(angles.end(), turns[g].begin(), turns[g].end());
        }

        // one-sided simplified outlines, and the even steps also from where the part's rectangle
        // lies straight
        const NcParams p{sizeof(NcParams),
            1,
            8,
            4,
            32,
            1,
            1,
            seed,
            8,
            32768 | 16384,
            seconds,
            size / 30,
            scale};
        std::vector<NcPlacement> out(pool.size());
        angles.push_back(0); // never an empty array
        std::vector<TidyCopy> made;
        NcStats stats{};
        stats.struct_size = sizeof(NcStats);
        const auto until = std::chrono::steady_clock::now() +
                           std::chrono::duration<double>(seconds > 0 ? seconds : 1e6);
        const auto on = [&] {
            return !(stopped && stopped()) && std::chrono::steady_clock::now() <= until;
        };
        const EngineTurn turn(EngineTurn::constructive, on);

        if (!turn)
            return made;

        struct Runs {
            explicit Runs(const std::function<void(bool)>& tell) : tell(tell) {
                tell(true);
            }
            ~Runs() {
                tell(false);
            }
            const std::function<void(bool)>& tell;
        } const now(runs);
        int code;

        while ((code = solve(
                    xy.data(),
                    static_cast<int>(xy.size() / 2),
                    starts.data(),
                    sizes.data(),
                    owners.data(),
                    holes.data(),
                    static_cast<int>(starts.size()),
                    quantities.data(),
                    mirrors.data(),
                    static_cast<int>(group.size()),
                    angles.data(),
                    first.data(),
                    count.data(),
                    static_cast<int>(angles.size()),
                    width,
                    height,
                    &p,
                    out.data(),
                    static_cast<int>(out.size()),
                    &stats
                )) == ANOTHER_SOLVE) {
            if (!on())
                return made;

            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        if (code < 0)
            return made;

        // takes about as long as this much work of the search
        const double points =
            static_cast<double>(xy.size()) / 2 / static_cast<double>(group.size());
        work += static_cast<double>(stats.nfp_misses) * (3e4 + 8e3 * points);

        for (const NcPlacement& q : out)
            if (q.sheet >= 0)
                made.push_back(
                    {group[q.part],
                        0,
                        false,
                        q.angle,
                        q.tx + x0,
                        q.ty + y0}
                );

        return made;
    };
}

} // namespace on_core
