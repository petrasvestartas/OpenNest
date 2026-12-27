#include "pack_together.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "../collision/nest_physics_capi.h"
#include "EngineTurn.h"
#include "clipper2/clipper.h"
#include "ring_math.h"
#include "sheet_layout.h"
#include "unit_scale.h"

namespace on_core {

namespace {

using namespace Clipper2Lib;

constexpr double TURN = 2 * 3.14159265358979323846;
constexpr int BY_WORK = 8; // np_nest_multi, flags: ends by work
// Work of one try, about five seconds and twenty. Where the sheets stay loosely filled the longer
// search saves sheets that the short one does not; elsewhere it found nothing more.
constexpr double SHORT_WORK = 1e8, LONG_WORK = 6e8;
constexpr double LOOSE_FILL = 0.7; // share of the sheets that the parts cover
// Whether a short search finds the layout depends on its seed. Up to this fill others are tried
// too, together with no more work than one long search; on fuller sheets nothing was ever found,
// and one try is enough to see that.
constexpr double DENSE_FILL = 0.8;
constexpr int MOST_TRIES = 5;
constexpr double TOUCH =
    1e-6; // of the sheet size: parts are nested so much larger, and may lie so deep in each other

struct Box {
    double x0 = INFINITY;
    double y0 = INFINITY;
    double x1 = -INFINITY;
    double y1 = -INFINITY;

    void add(double x, double y) {
        x0 = std::min(x0, x);
        y0 = std::min(y0, y);
        x1 = std::max(x1, x);
        y1 = std::max(y1, y);
    }
};

Box box_of(const std::vector<double>& ring, double angle = 0) {
    Box b;
    const double c = std::cos(angle);
    const double s = std::sin(angle);

    for (size_t k = 0; k + 1 < ring.size(); k += 2)
        b.add(c * ring[k] - s * ring[k + 1], s * ring[k] + c * ring[k + 1]);

    return b;
}

double size_of(const Box& b) {
    return std::max(b.x1 - b.x0, b.y1 - b.y0);
}

double area_of(const std::vector<std::vector<double>>& rings) {
    double sum = 0;

    for (size_t r = 0; r < rings.size(); r++)
        sum += (r ? -1 : 1) *
               std::fabs(ring_area({static_cast<int>(rings[r].size() / 2), rings[r].data()}));

    return sum;
}

bool fits_empty(const TidyGroup& part, const Box& sheet) {
    int steps;

    if (part.rotations > 0)
        steps = std::min(part.rotations, 360);
    else
        steps = 360;

    for (int k = 0; k < steps; k++) {
        const Box b = box_of(part.rings[0], TURN * k / steps);

        if (b.x1 - b.x0 <= sheet.x1 - sheet.x0 && b.y1 - b.y0 <= sheet.y1 - sheet.y0)
            return true;
    }

    return false;
}

struct Effort {
    double work;
    int tries; // each with another seed
};

Effort effort_at(double fill) {
    if (fill <= LOOSE_FILL)
        return {LONG_WORK, 1};

    return {SHORT_WORK, fill <= DENSE_FILL ? MOST_TRIES : 1};
}

// Asks the engine to end, again and again because it forgets a stop when it starts, once the user
// or the clock says so. Only while this thread has the turn.
class Watch {
public:
    Watch(const TogetherSettings& s, std::chrono::steady_clock::time_point end) {
#ifndef OPENNEST_WEB
        thread_ = std::thread([this, s, end] {
            std::unique_lock<std::mutex> lock(mutex_);
            while (!ended_.wait_for(lock, std::chrono::milliseconds(20), [this] {
                return done_;
            }))
                if ((s.stopped && s.stopped()) ||
                    (s.seconds > 0 && std::chrono::steady_clock::now() > end))
                    s.engine.np_cancel();
        });
#endif
    }

    ~Watch() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        ended_.notify_one();

        if (thread_.joinable())
            thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable ended_;
    bool done_ = false;
    std::thread thread_;
};

// What Collision gets: every copy an outline of its own, and one sheet, seen from the corner of its
// box. Its tolerances are meant for millimetres, so a job in metres or inches is seen larger.
struct Input {
    Box box;
    double scale = 1;
    std::vector<int> part_sizes;
    std::vector<int> turns;
    std::vector<int> hole_counts;
    std::vector<int> hole_sizes;
    std::vector<double> part_xy;
    std::vector<double> hole_xy;
    std::vector<double> outline;
    std::vector<double> keep_xy;
    std::vector<int>
        // what is no part of the sheet within its box: its holes, and what the outline leaves
        keep_sizes;
};

// A hair larger, or touching parts end a hair inside each other.
void add_part(Input& in, const TidyGroup& part, double hair) {
    const auto add = [&in, hair](
                         std::vector<double> ring,
                         bool hole,
                         std::vector<int>& sizes,
                         std::vector<double>& xy
                     ) {
        for (double& v : ring)
            v *= in.scale;

        const std::vector<double> larger = offset_ring(
            {static_cast<int>(ring.size() / 2), ring.data()},
            hair * in.scale,
            hole,
            0.0
        );
        const std::vector<double>& used = larger.size() >= 6 ? larger : ring;
        sizes.push_back(static_cast<int>(used.size() / 2));
        xy.insert(xy.end(), used.begin(), used.end());
    };
    add(part.rings[0],
        false,
        in.part_sizes,
        in.part_xy);

    for (size_t h = 1; h < part.rings.size(); h++)
        add(part.rings[h],
            true,
            in.hole_sizes,
            in.hole_xy);

    in.hole_counts.push_back(static_cast<int>(part.rings.size()) - 1);
    in.turns.push_back(part.rotations);
}

void set_sheet(Input& in, const TidySheet& sheet) {
    const auto local = [&in](std::vector<double> ring) {
        for (size_t k = 0; k < ring.size(); k++)
            ring[k] = (ring[k] - (k % 2 ? in.box.y0 : in.box.x0)) * in.scale;

        return ring;
    };
    const auto keep_out = [&in](const std::vector<double>& ring) {
        in.keep_sizes.push_back(static_cast<int>(ring.size() / 2));
        in.keep_xy.insert(in.keep_xy.end(), ring.begin(), ring.end());
    };
    in.outline = local(sheet.rings[0]);

    for (size_t h = 1; h < sheet.rings.size(); h++)
        keep_out(local(sheet.rings[h]));

    const int points = static_cast<int>(in.outline.size() / 2);

    for (const std::vector<double>& piece : frame_keepouts(points, in.outline.data()))
        keep_out(piece);
}

template <class T>
std::vector<T> repeated(const std::vector<T>& one, int times) {
    std::vector<T> all;

    for (int k = 0; k < times; k++)
        all.insert(all.end(), one.begin(), one.end());

    return all;
}

// The copies from `sheets[k]` start where they are on sheet k, all others anywhere. Empty when not
// all found a place.
std::vector<TidyCopy> try_on(
    const std::vector<int>& sheets,
    const Input& in,
    const std::vector<TidyGroup>& groups,
    const std::vector<TidyCopy>& copies,
    double work,
    int seed,
    const Engines& engine
) {
    const int n = static_cast<int>(copies.size());
    const int count = static_cast<int>(sheets.size());
    std::vector<int> from(n, -1);
    std::vector<int> to(n, -1);
    std::vector<double> x(n);
    std::vector<double> y(n);
    std::vector<double> a(n);
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> angle(n);

    for (int k = 0; k < n; k++) {
        const TidyCopy& c = copies[k];
        const auto at = std::find(sheets.begin(), sheets.end(), c.sheet);

        if (at == sheets.end())
            continue;

        from[k] = static_cast<int>(at - sheets.begin());
        x[k] = (c.tx - in.box.x0) * in.scale;
        y[k] = (c.ty - in.box.y0) * in.scale;
        a[k] = c.angle;
    }

    const std::vector<int> outline_sizes(count, static_cast<int>(in.outline.size() / 2));
    const std::vector<int> keep_counts(count, static_cast<int>(in.keep_sizes.size()));
    const std::vector<int> keep_sizes = repeated(in.keep_sizes, count);
    const std::vector<double> outlines = repeated(in.outline, count);
    const std::vector<double> keep_xy = repeated(in.keep_xy, count);

    NpParams p{};
    p.num_rotations = 3600;
    p.iter_mode = 1;
    p.iter_budget = static_cast<long long>(work);
    p.n_starts = 1;
    p.pole_max = 16;
    p.final_compact = 1;

    if (in.hole_sizes.empty())
        p.part_holes_mode = 0;
    else
        p.part_holes_mode = 1;

    p.seed = seed;
    p.max_sheets = count;
    const int code = engine.np_nest_multi(
        n,
        in.part_sizes.data(),
        in.part_xy.data(),
        in.turns.data(),
        from.data(),
        x.data(),
        y.data(),
        a.data(),
        count,
        outline_sizes.data(),
        outlines.data(),
        keep_counts.data(),
        keep_sizes.data(),
        keep_xy.data(),
        in.hole_counts.data(),
        in.hole_sizes.data(),
        in.hole_xy.data(),
        &p,
        BY_WORK,
        1,
        nullptr,
        tx.data(),
        ty.data(),
        angle.data(),
        to.data(),
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        nullptr
    );

    if (code != 0 || std::any_of(to.begin(), to.end(), [count](int s) {
            return s < 0 || s >= count;
        }))
        return {};

    std::vector<TidyCopy> made = copies;

    for (int k = 0; k < n; k++) {
        const int steps = groups[made[k].group].rotations;
        made[k].sheet = sheets[to[k]];

        if (steps > 0)
            made[k].angle = std::round(angle[k] * steps / TURN) * TURN / steps;
        else
            made[k].angle = angle[k];

        made[k].tx = tx[k] / in.scale + in.box.x0;
        made[k].ty = ty[k] / in.scale + in.box.y0;
    }

    return made;
}

// The sheets in use, without the one that holds the least when no copy is left out.
std::vector<int> goal(const std::vector<TidyGroup>& groups, const std::vector<TidyCopy>& copies) {
    std::map<int, double> load;
    bool left_out = false;

    for (const TidyCopy& c : copies) {
        if (c.sheet < 0)
            left_out = true;
        else
            load[c.sheet] += area_of(groups[c.group].rings);
    }

    if (!left_out)
        load.erase(
            std::min_element(
                load.begin(), load.end(),
                [](const std::pair<const int, double>& a, const std::pair<const int, double>& b) {
                    return a.second < b.second;
                }
            )
        );

    std::vector<int> sheets;

    for (const auto& [number, area] : load)
        sheets.push_back(number);

    return sheets;
}

// Exact, for copies that all have a sheet and are not mirrored: no two on a sheet, and none and the
// outside of its sheet, lie deeper in each other than `tolerance`.
bool layout_is_valid(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    const std::vector<TidyCopy>& copies,
    double tolerance
) {
    const double scale = 1e9 / std::max(1e-300, size_of(box_of(sheet.rings[0])));
    const auto path = [&](const std::vector<double>& ring, const TidyCopy& at) {
        const double c = std::cos(at.angle);
        const double s = std::sin(at.angle);
        Path64 out;

        for (size_t k = 0; k + 1 < ring.size(); k += 2) {
            out.emplace_back(
                std::llround((c * ring[k] - s * ring[k + 1] + at.tx) * scale),
                std::llround((s * ring[k] + c * ring[k + 1] + at.ty) * scale)
            );
        }

        return out;
    };
    // a long thin piece of depth d has the area d x length and an outline of twice its length
    const auto deep = [&](const Paths64& pieces) {
        return std::any_of(pieces.begin(), pieces.end(), [&](const Path64& p) {
            return 2 * std::fabs(Area(p)) > tolerance * scale * Length(p, true);
        });
    };
    Paths64 stock;

    for (const std::vector<double>& r : sheet.rings)
        stock.push_back(path(r, {}));

    std::map<int, std::vector<std::pair<Paths64, Rect64>>> on;

    for (const TidyCopy& c : copies) {
        Paths64 part;

        for (const std::vector<double>& r : groups[c.group].rings)
            part.push_back(path(r, c));

        const Rect64 box = GetBounds(part);

        if (deep(Difference(part, stock, FillRule::EvenOdd)))
            return false;

        for (const auto& [other, near] : on[c.sheet])
            if (box.Intersects(near) && deep(Intersect(part, other, FillRule::EvenOdd)))
                return false;

        on[c.sheet].push_back({std::move(part), box});
    }

    return true;
}

} // namespace

TogetherReport pack_together(
    const std::vector<TidyGroup>& groups,
    const TidySheet& sheet,
    std::vector<TidyCopy>& copies,
    const TogetherSettings& settings
) {
    using Clock = std::chrono::steady_clock;
    TogetherReport report;

    if (!settings.engine.np_nest_multi || !settings.engine.np_cancel || sheet.rings.empty() ||
        copies.empty())
        return report;

    if (std::any_of(copies.begin(), copies.end(), [](const TidyCopy& c) {
            return c.mirrored;
        }))
        return report;

    Input in;
    in.box = box_of(sheet.rings[0]);
    const double size = size_of(in.box);
    const double stock = area_of(sheet.rings);
    const double hair = TOUCH * size;

    if (!(size > 0) || !(stock > 0))
        return report;

    in.scale = enlargement(size);
    double parts = 0;

    for (const TidyCopy& c : copies) {
        const TidyGroup& part = groups[c.group];

        if (c.sheet < 0 && !fits_empty(part, in.box))
            return report;

        parts += area_of(part.rings);
        add_part(in, part, hair);
    }

    set_sheet(in, sheet);

    const std::chrono::steady_clock::time_point end =
        Clock::now() + std::chrono::duration_cast<Clock::duration>(
                           std::chrono::duration<double>(settings.seconds)
                       );
    const auto stopped = [&] {
        return settings.stopped && settings.stopped();
    };
    const auto late = [&] {
        return settings.seconds > 0 && Clock::now() > end;
    };
    int failed = 0; // tries for the present number of sheets

    for (int tries = 0; !stopped(); tries++) {
        const std::vector<int> sheets = goal(groups, copies);
        const double fill =
            parts / (static_cast<double>(sheets.size()) * stock); // infinite without a sheet

        if (fill > 1)
            break;

        const Effort effort = effort_at(fill);
        std::vector<TidyCopy> made;
        const std::chrono::steady_clock::time_point asked = Clock::now();
        {
            const EngineTurn turn(EngineTurn::collision, [&] {
                return !stopped() && !late();
            });
            report.engine_busy =
                report.engine_busy || Clock::now() - asked > std::chrono::milliseconds(100);

            if (turn && !late()) {
                const Watch watch(settings, end);
                made = try_on(
                    sheets,
                    in,
                    groups,
                    copies,
                    effort.work,
                    settings.seed + tries,
                    settings.engine
                );
            }
        }

        if (made.empty() || !layout_is_valid(
                                groups,
                                sheet,
                                made,
                                hair
                            )) {
            report.clock_ended = late() && !stopped();

            if (report.clock_ended || ++failed == effort.tries)
                break;

            continue;
        }

        copies = std::move(made);
        failed = 0;
    }

    report.engine_busy = report.engine_busy && report.clock_ended;

    return report;
}

} // namespace on_core
