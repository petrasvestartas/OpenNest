#include "fit.hpp"

#include "check.hpp"
#include "on_core_capi.h"

#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>

namespace {

// The solvers get a sheet of 1000 x 1000 units, and the islands enlarged to match.
constexpr double sheet_side = 1000;

// Outlines from a dense mesh have far more points than the layout needs. Points closer than this to
// a straight line are left out for the solver, and the distances grow by as much, so that the
// margin still holds.
constexpr double simplify_pixels = 0.05;

struct DestroyJob {
    void operator()(on_nest* job) const {
        on_nest_destroy(job);
    }
};

using Job = std::unique_ptr<on_nest, DestroyJob>;

int checked(const Job& job, int code) {
    if (code <= ON_ERR_INPUT)
        throw std::runtime_error(std::string("OpenNest: ") + on_nest_error(job.get()));

    return code;
}

// Several rings as the C functions take them: how many points each has, and all points as x, y, z.
struct FlatRings {
    std::vector<int> sizes;
    std::vector<double> xyz;

    void add(const Ring& ring) {
        sizes.push_back((int)ring.size());

        for (const Point& p : ring)
            xyz.insert(xyz.end(), {p.x, p.y, 0.0});
    }

    int count() const {
        return (int)sizes.size();
    }
};

Ring simplified(const Ring& ring, double tolerance) {
    std::vector<double> xy;

    for (const Point& p : ring)
        xy.insert(xy.end(), {p.x, p.y});

    std::vector<int> keep(ring.size());
    const int kept = on_rdp_ring(
        (int)ring.size(),
        xy.data(),
        tolerance,
        nullptr, (int)keep.size(),
        keep.data()
    );

    if (kept < 3)
        return ring;

    Ring result;

    for (int i = 0; i < kept; ++i)
        result.push_back(ring[keep[i]]);

    return result;
}

int solver_number(Solver solver) {
    switch (solver) {
        case Solver::collision:
            return ON_SOLVER_COLLISION;
        case Solver::constructive:
            return ON_SOLVER_CONSTRUCTIVE;
        default:
            return ON_SOLVER_NFP;
    }
}

on_nest_options solver_options(const PackOptions& options, int seed, double seconds) {
    const double unit_per_pixel = sheet_side / options.texture;
    const double simplify = simplify_pixels * unit_per_pixel;

    on_nest_options o{};
    o.struct_size = sizeof o;
    on_nest_options_default(solver_number(options.solver), &o);
    o.rotations = options.rotations;
    o.seed = seed;
    o.threads = options.threads;
    o.spacing = options.margin * unit_per_pixel +
                2 * simplify; // both islands may reach over their simplified outline
    o.margin = options.margin * unit_per_pixel + simplify;
    o.fewer_sheets = 0; // there is only one sheet

    if (options.solver == Solver::collision) {
        o.fit = 1;       // one sheet
        o.use_holes = 2; // small islands go into the holes of others first
    }

    o.attempts = 1;                     // OpenNest2: pack() starts again with other seeds itself
    o.time_limit = o.seconds = seconds; // OpenNest2, Constructive

    return o;
}

void add_sheet(const Job& job) {
    FlatRings sheet;
    sheet.add(rectangle(sheet_side, sheet_side).outer);
    checked(
        job, on_nest_add_sheet_drawn(
                 job.get(),
                 0,
                 sheet.count(),
                 sheet.sizes.data(),
                 sheet.xyz.data(),
                 1
             )
    );
}

void add_island(
    const Job& job,
    const Island& island,
    double scale,
    double tolerance,
    int number
) {
    const Polygon shape = Move{scale}(island.shape);
    FlatRings part;
    part.add(simplified(shape.outer, tolerance));

    for (const Ring& hole : shape.holes)
        part.add(simplified(hole, tolerance));

    checked(
        job, on_nest_add_part_drawn(
                 job.get(),
                 0,
                 part.count(),
                 part.sizes.data(),
                 part.xyz.data(),
                 1,
                 0,
                 number
             )
    );
}

Move move_of(const on_placement& at, double scale) {
    return {at.m00 * scale / sheet_side,
        at.m10 * scale / sheet_side,
        at.tx / sheet_side,
        at.ty / sheet_side};
}

// Whether the best layout so far holds all islands. A layout of Collision may still overlap on the
// way, so the distances are checked.
bool all_fit(
    const Job& job,
    const std::vector<Island>& islands,
    const PackOptions& options,
    double scale
) {
    const size_t count = islands.size();
    std::vector<int> part(count);
    std::vector<on_placement> placed(count);
    const int found = on_nest_live(
        job.get(), (int)count,
        part.data(),
        placed.data()
    );

    if (found != (int)count)
        return false;

    if (options.solver != Solver::collision)
        return true;

    std::vector<Piece> pieces;

    for (size_t i = 0; i < count; ++i)
        pieces.push_back({part[i], {move_of(placed[i], scale)(islands[part[i]].shape)}});

    const double margin = options.margin / options.texture;
    Check check;
    check_layout(
        pieces,
        rectangle(1, 1),
        Rules{"Island",
            "",
            margin,
            margin,
            0},
        check
    );

    return check.passed();
}

// Ends a run when its time is over, or as soon as everything fits: a denser layout at this scale is
// of no use.
int solve_until(
    const Job& job,
    const std::vector<Island>& islands,
    const PackOptions& options,
    double scale,
    int seed,
    double seconds
) {
    const on_nest_options solver = solver_options(options, seed, seconds);
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    auto run = std::async(std::launch::async, [&] {
        return on_nest_solve(job.get(), &solver);
    });

    while (run.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout)
        if (all_fit(
                job,
                islands,
                options,
                scale
            ) ||
            std::chrono::steady_clock::now() - start > std::chrono::duration<double>(seconds))
            on_nest_stop(job.get());

    return checked(job, run.get());
}

std::vector<Move> read_moves(const Job& job, size_t count, double scale) {
    std::vector<int> part(count);
    std::vector<int> copy(count);
    std::vector<int> sheet(count);
    std::vector<on_placement> placed(count);
    checked(
        job, on_nest_result_drawn(
                 job.get(), (int)count,
                 part.data(),
                 copy.data(),
                 sheet.data(),
                 placed.data()
             )
    );

    std::vector<Move> moves(count);

    for (size_t i = 0; i < count; ++i)
        moves[part[i]] = move_of(placed[i], scale);

    return moves;
}

// Only Constructive takes the number of threads as an option, the two others read it from the
// environment.
void limit_threads(int threads) {
    const std::string number = std::to_string(threads);

    for (const char* name : {"NFP_THREADS", "NP_THREADS"}) {
#if defined(_WIN32)
        _putenv_s(name, number.c_str());
#else
        setenv(name, number.c_str(), 1);
#endif
    }
}

} // namespace

std::optional<std::vector<Move>> fit(
    const std::vector<Island>& islands,
    const PackOptions& options,
    double scale,
    int seed,
    double seconds
) {
    limit_threads(options.threads);
    const double enlarged = scale * sheet_side;
    const Job job(on_nest_create());
    add_sheet(job);

    for (size_t i = 0; i < islands.size(); ++i)
        add_island(
            job,
            islands[i],
            enlarged,
            simplify_pixels * sheet_side / options.texture, (int)i
        );

    const int left_out = solve_until(
        job,
        islands,
        options,
        enlarged,
        seed,
        seconds
    );
    int overlaps = 0;
    checked(job, on_nest_verdict(job.get(), &overlaps, nullptr));

    if (left_out > 0 || overlaps > 0)
        return std::nullopt;

    return read_moves(job, islands.size(), enlarged);
}
