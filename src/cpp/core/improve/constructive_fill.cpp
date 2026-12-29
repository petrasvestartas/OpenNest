#include "constructive_fill.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <thread>

#include "../../constructive/include/nest_constructive.h"
#include "EngineTurn.h"
#include "../job/sheet_layout.h"

namespace on_core {

constexpr int ANOTHER_SOLVE = -3; // nc_solve: a program that calls the engine itself has it
constexpr double FULL_TURN = 2 * 3.14159265358979323846;

namespace {

/// Axis-parallel box around a ring.
struct Box {
    double x0 = 1e300;
    double y0 = 1e300;
    double x1 = -1e300;
    double y1 = -1e300;

    explicit Box(const std::vector<double>& ring) {
        for (size_t k = 0; k + 1 < ring.size(); k += 2) {
            x0 = std::min(x0, ring[k]);
            x1 = std::max(x1, ring[k]);
            y0 = std::min(y0, ring[k + 1]);
            y1 = std::max(y1, ring[k + 1]);
        }
    }

    std::vector<double> from_corner(std::vector<double> ring) const {
        for (size_t k = 0; k + 1 < ring.size(); k += 2) {
            ring[k] -= x0;
            ring[k + 1] -= y0;
        }

        return ring;
    }
};

double area_of(const std::vector<double>& ring) {
    double area = 0;

    for (size_t k = 0, n = ring.size(); k < n; k += 2)
        area += 0.5 * (ring[k] * ring[(k + 3) % n] - ring[(k + 2) % n] * ring[k + 1]);

    return std::fabs(area);
}

/// Tells that the engine runs, and when it has ended.
class Running {
    const std::function<void(bool)>& tell;

public:
    explicit Running(const std::function<void(bool)>& told) : tell(told) {
        tell(true);
    }

    ~Running() {
        tell(false);
    }
};

/// The arrays of nc_solve. An owner of -1 is a keep-out.
struct EngineInput {
    std::vector<double> xy;
    std::vector<int> starts;
    std::vector<int> sizes;
    std::vector<int> owners;
    std::vector<int> holes;
    std::vector<int> group; // of every part
    std::vector<int> quantities;
    std::vector<int> mirrors;
    std::vector<double> angles;
    std::vector<int> first;
    std::vector<int> count;

    void add_ring(const std::vector<double>& r, int owner, bool hole) {
        if (r.size() < 6)
            return;

        starts.push_back(static_cast<int>(xy.size() / 2));
        sizes.push_back(static_cast<int>(r.size() / 2));
        owners.push_back(owner);
        holes.push_back(hole);
        xy.insert(xy.end(), r.begin(), r.end());
    }

    /// Adds a part with its allowed turns to the engine input.
    void add_part(
        int number,
        const TidyGroup& part,
        int copies,
        const std::vector<double>& turns
    ) {
        for (size_t h = 0; h < part.rings.size(); h++)
            add_ring(part.rings[h], static_cast<int>(group.size()), h > 0);

        group.push_back(number);
        quantities.push_back(copies);
        mirrors.push_back(0);
        first.push_back(static_cast<int>(angles.size()));
        count.push_back(static_cast<int>(turns.size()));
        angles.insert(angles.end(), turns.begin(), turns.end());
    }
};

/// Fills one sheet with a pool of parts.
class ConstructiveFill {
    using Solve = decltype(&::nc_solve);

    const std::vector<TidyGroup> groups;
    const Solve solve;
    const std::function<bool()> stopped;
    const std::function<void(bool)> runs;
    const Box box;
    const double width;
    const double height;
    const double size;
    double scale = 0;
    std::vector<std::vector<double>> closed; // keep-outs, from the corner of the box
    std::vector<std::vector<double>> turns;  // per group

public:
    ConstructiveFill(
        const std::vector<TidyGroup>& parts,
        const TidySheet& sheet,
        Solve engine,
        const std::function<bool()>& stop,
        const std::function<void(bool)>& tell
    )
        : groups(parts),
          solve(engine),
          stopped(stop),
          runs(tell),
          box(sheet.rings[0]),
          width(box.x1 - box.x0),
          height(box.y1 - box.y0),
          size(std::max(width, height)) {
        close_all_but(sheet);
        double reach = size;

        for (const TidyGroup& group : groups) {
            for (double v : group.rings[0])
                reach = std::max(reach, std::fabs(v));

            turns.emplace_back();

            for (int k = 0; k < std::min(group.rotations, 360); k++)
                turns.back().push_back(FULL_TURN * k / group.rotations);
        }

        scale = std::clamp(1e8 / reach, 100.0, 1e7);
    }

    std::vector<TidyCopy> operator()(
        const std::vector<int>& pool,
        int seed,
        double seconds,
        double& work
    ) const {
        EngineInput in = input_of(pool);
        std::vector<NcPlacement> out(pool.size());
        NcStats stats{};
        stats.struct_size = sizeof(NcStats);

        if (!run_engine(
                in,
                seed,
                seconds,
                out,
                stats
            ))
            return {};

        // takes about as long as this much work of the search
        const double points =
            static_cast<double>(in.xy.size()) / 2 / static_cast<double>(in.group.size());
        work += static_cast<double>(stats.nfp_misses) * (3e4 + 8e3 * points);
        std::vector<TidyCopy> made;

        for (const NcPlacement& q : out)
            if (q.sheet >= 0)
                made.push_back(
                    {in.group[q.part],
                        0,
                        false,
                        q.angle,
                        q.tx + box.x0,
                        q.ty + box.y0}
                );

        return made;
    }

private:
    /// The engine knows rectangles: holes, and what the outline leaves of its box, are keep-outs.
    void close_all_but(const TidySheet& sheet) {
        for (size_t h = 1; h < sheet.rings.size(); h++)
            closed.push_back(box.from_corner(sheet.rings[h]));

        if (width * height - area_of(sheet.rings[0]) <= 1e-9 * size * size)
            return;

        const double unit = size / 1000; // frame_keepouts drops pieces that are tiny in mm
        std::vector<double> outline = box.from_corner(sheet.rings[0]);

        for (double& v : outline)
            v /= unit;

        for (std::vector<double>& piece :
            frame_keepouts(static_cast<int>(outline.size() / 2), outline.data())) {
            for (double& v : piece)
                v *= unit;

            closed.push_back(std::move(piece));
        }
    }

    /// The engine input for the copies in the pool, on the free part of the sheet.
    EngineInput input_of(const std::vector<int>& pool) const {
        std::map<int, int> copies;

        for (int g : pool)
            copies[g]++;

        EngineInput in;

        for (const std::vector<double>& r : closed)
            in.add_ring(r, -1, false);

        for (const auto& [g, n] : copies)
            in.add_part(
                g,
                groups[g],
                n,
                turns[g]
            );

        in.angles.push_back(0); // never an empty array

        return in;
    }

    /// Waits for its turn; false when stopped, out of time or refused.
    bool run_engine(
        EngineInput& in,
        int seed,
        double seconds,
        std::vector<NcPlacement>& out,
        NcStats& stats
    ) const {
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
        const auto until = std::chrono::steady_clock::now() +
                           std::chrono::duration<double>(seconds > 0 ? seconds : 1e6);
        const auto on = [&] {
            return !(stopped && stopped()) && std::chrono::steady_clock::now() <= until;
        };
        const EngineTurn turn(EngineTurn::constructive, on);

        if (!turn)
            return false;

        const Running running(runs);

        for (;;) {
            const int code = solve(
                in.xy.data(),
                static_cast<int>(in.xy.size() / 2),
                in.starts.data(),
                in.sizes.data(),
                in.owners.data(),
                in.holes.data(),
                static_cast<int>(in.starts.size()),
                in.quantities.data(),
                in.mirrors.data(),
                static_cast<int>(in.group.size()),
                in.angles.data(),
                in.first.data(),
                in.count.data(),
                static_cast<int>(in.angles.size()),
                width,
                height,
                &p,
                out.data(),
                static_cast<int>(out.size()),
                &stats
            );

            if (code != ANOTHER_SOLVE)
                return code >= 0;

            if (!on())
                return false;

            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
};

} // namespace

SheetFill constructive_fill(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    const void* nc_solve,
    const std::function<bool()>& stopped,
    const std::function<void(bool)>& runs
) {
    if (!nc_solve || sheet.rings.empty())
        return {};

    return ConstructiveFill(
        groups,
        sheet,
        reinterpret_cast<decltype(&::nc_solve)>(const_cast<void*>(nc_solve)),
        stopped,
        runs
    );
}

} // namespace on_core
