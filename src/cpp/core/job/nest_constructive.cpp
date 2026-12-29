// NestJob with the constructive engine: equal sheets in runs, the arrays, the result.
#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>
#include <vector>

#include "attempts.h"
#include "../geometry/clearance.h"
#include "capi/solve.h"
#include "sheet_layout.h"
#include "job_tools.h"

namespace on_core {

/// The engine knows one sheet size: null when all these sheets are the same axis-aligned rectangle
/// with the same holes.
const char* NestJob::unequal_sheets(const std::vector<int>& which) const {
    const std::vector<std::vector<Point3>>& reference = sheets[which[0]].rings;
    const Box box = box_of(reference[0]);
    const double width = box.hi.x - box.lo.x;
    const double height = box.hi.y - box.lo.y;

    if (!(width > 0 && height > 0))
        return "Positive rectangular stock required.";

    for (int s : which) {
        const std::vector<std::vector<Point3>>& rings = sheets[s].rings;
        const Box b = box_of(rings[0]);

        if (std::fabs(b.hi.x - b.lo.x - width) > SAME ||
            std::fabs(b.hi.y - b.lo.y - height) > SAME || rings.size() != reference.size())
            return "Constructive requires identical rectangular sheets and keep-outs.";

        // Every edge must run along a side of the sheet; that rules out all other axis-aligned
        // outlines.
        for (size_t k = 1; k < rings[0].size(); k++) {
            const Point3 p = minus(rings[0][k - 1], b.lo);
            const Point3 q = minus(rings[0][k], b.lo);
            const bool vertical = std::fabs(p.x - q.x) < SAME &&
                                  (std::fabs(p.x) < SAME || std::fabs(p.x - width) < SAME);
            const bool horizontal = std::fabs(p.y - q.y) < SAME &&
                                    (std::fabs(p.y) < SAME || std::fabs(p.y - height) < SAME);

            if (!(vertical || horizontal) || std::fabs(p.z) > SAME || std::fabs(q.z) > SAME)
                return "Only axis-aligned rectangular stock is supported.";
        }

        for (size_t h = 1; h < rings.size(); h++) {
            if (rings[h].size() != reference[h].size())
                return "Stock keep-outs must match.";

            for (size_t k = 0; k < rings[h].size(); k++)
                if (distance(minus(rings[h][k], b.lo), minus(reference[h][k], box.lo)) > SAME)
                    return "Stock keep-outs must match in local coordinates.";
        }
    }

    return nullptr;
}

void ConstructiveArrays::add_ring(const std::vector<Point3>& ring, int owner, bool hole) {
    ring_starts.push_back(static_cast<int>(xy.size() / 2));
    ring_sizes.push_back(append_all(ring, xy));
    ring_groups.push_back(owner);
    ring_holes.push_back(hole);
}

void ConstructiveArrays::end_angles() {
    int start = 0;

    if (!angle_starts.empty())
        start = angle_starts.back() + angle_counts.back();

    angle_starts.push_back(start);
    angle_counts.push_back(static_cast<int>(angles.size()) - start);
}

on_constructive_input ConstructiveArrays::input(int sheets, double width, double height) const {
    return {static_cast<int>(xy.size() / 2),
        static_cast<int>(ring_sizes.size()),
        static_cast<int>(quantities.size()),
        static_cast<int>(angles.size()),
        sheets,
        0,
        width,
        height,
        ptr(xy),
        ptr(ring_starts),
        ptr(ring_sizes),
        ptr(ring_groups),
        ptr(ring_holes),
        ptr(quantities),
        ptr(mirrors),
        ptr(angles),
        ptr(angle_starts),
        ptr(angle_counts)};
}

/// A closed flat ring relative to `from`, without its last point.
static std::vector<Point3> prepared_ring(const std::vector<Point3>& ring, const Point3& from) {
    const bool closed = ring.size() >= 4 && ring.front().x == ring.back().x &&
                        ring.front().y == ring.back().y && ring.front().z == ring.back().z;

    if (!closed)
        reject("Closed polygon rings required.");

    std::vector<Point3> out;

    for (size_t k = 0; k + 1 < ring.size(); k++) {
        out.push_back(minus(ring[k], from));
        const Point3& p = out.back();

        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !(std::fabs(p.z) <= SAME))
            reject("Prepared rings must be parallel to WorldXY.");
    }

    return out;
}

/// In radians; every eighth of a turn when none are given.
static std::vector<double> requested_angles(int count, const double* degrees) {
    std::vector<double> requested{0,
        45,
        90,
        135,
        180,
        225,
        270,
        315};

    if (degrees && count > 0)
        requested.assign(degrees, degrees + count);

    for (double& d : requested) {
        if (!std::isfinite(d))
            reject("Angles must be finite degrees.");

        d = d * PI / 180;
    }

    return requested;
}

static bool is_step(double angle, int rotations) {
    const double steps = angle * rotations / (2 * PI);

    return rotations <= 0 || std::fabs(steps - std::nearbyint(steps)) <= 1e-7;
}

void NestJob::constructive(
    int angle_count,
    const double* degrees,
    bool mirror,
    int max_sheets,
    on_constructive_input& out
) {
    if (sheets.empty() || groups.empty())
        reject("No parts or sheets.");

    const int limit = std::min(max_sheets, static_cast<int>(sheets.size()));
    const std::vector<std::vector<Point3>>& reference = sheets[0].rings;
    const Box box = box_of(reference[0]);
    std::vector<int> first_sheets(std::max(1, limit));
    std::iota(first_sheets.begin(), first_sheets.end(), 0);

    if (const char* problem = unequal_sheets(first_sheets))
        reject(problem);

    ConstructiveArrays a;

    for (size_t h = 1; h < reference.size(); h++)
        a.add_ring(prepared_ring(reference[h], box.lo), -1, false);

    const std::vector<double> requested = requested_angles(angle_count, degrees);

    for (int g = 0; g < static_cast<int>(groups.size()); g++) {
        const GroupEntry& group = groups[g];

        for (size_t h = 0; h < group.rings.size(); h++)
            a.add_ring(prepared_ring(group.rings[h], group.rings[0][0]), g, h > 0);

        a.quantities.push_back(std::max(1, group.copies));
        a.mirrors.push_back(mirror);

        for (double angle : requested)
            if (is_step(angle, group.rotations))
                a.angles.push_back(angle);

        a.end_angles();

        if (a.angle_counts.back() == 0)
            reject("Allowed angles conflict with a part's rotation restriction.");
    }

    built = std::move(a);
    out = built.input(limit, box.hi.x - box.lo.x, box.hi.y - box.lo.y);
}

namespace {

/// Width and height, with the test against a sheet.
struct Size {
    double width;
    double height;

    bool fits(const Size& sheet) const {
        const double grace = 1e-7 * std::max(sheet.width, sheet.height);
        return width <= sheet.width + grace && height <= sheet.height + grace;
    }
};

/// Convex hull of a ring.
std::vector<Point3> hull_of(const std::vector<Point3>& ring) {
    std::vector<double> xyz;

    for (const Point3& p : ring) {
        xyz.push_back(p.x);
        xyz.push_back(p.y);
        xyz.push_back(0.0);
    }

    std::vector<Point3> out;

    for (int i : convex_hull(static_cast<int>(ring.size()), xyz.data()))
        out.push_back(ring[i]);

    return out;
}

/// Turned by the angle with the cosine c and the sine s.
Size turned_size(const std::vector<Point3>& hull, double c, double s) {
    Box b;

    for (const Point3& p : hull)
        b.add(Point3{c * p.x - s * p.y, s * p.x + c * p.y, 0.0});

    return {b.hi.x - b.lo.x, b.hi.y - b.lo.y};
}

/// The rectangle of least area around a hull.
Size smallest_rectangle(const std::vector<Point3>& hull) {
    Size smallest{INFINITY, INFINITY};

    for (size_t i = 0; i < hull.size(); i++) {
        const Point3& p = hull[i];
        const Point3& q = hull[(i + 1) % hull.size()];
        const double length = std::hypot(q.x - p.x, q.y - p.y);

        if (length <= 0)
            continue;

        const Size size = turned_size(hull, (q.x - p.x) / length, -(q.y - p.y) / length);

        if (size.width * size.height < smallest.width * smallest.height)
            smallest = size;
    }

    return smallest;
}

/// Angles for a part that is free to turn but fits the sheet at none of the engine's angles: at
/// none of the `steps` even ones, and not with its smallest rectangle upright, which the engine
/// tries too. Empty when it fits, or never does.
std::vector<double> tilted_angles(
    const std::vector<Point3>& ring,
    int steps,
    double width,
    double height
) {
    const std::vector<Point3> hull = hull_of(ring);
    const Size room{width, height};

    if (hull.size() < 3)
        return {};

    for (int k = 0; k < steps; k++)
        if (turned_size(hull, std::cos(2 * PI * k / steps), std::sin(2 * PI * k / steps))
                .fits(room))
            return {};

    if (steps % 4 == 0) {
        const Size size = smallest_rectangle(hull);

        if (size.fits(room) || Size{size.height, size.width}.fits(room))
            return {};
    }

    nest::NFP part;
    nest::NFP sheet;

    for (const Point3& p : ring)
        part.Points.push_back(nest::Point(p.x, p.y));

    for (const Point3& p : {Point3{0, 0, 0},
             Point3{width, 0, 0},
             Point3{width, height, 0},
             Point3{0, height, 0}})
        sheet.Points.push_back(nest::Point(p.x, p.y));

    std::vector<double> angles;

    for (float degrees : nest::NfpWorker::computeFitAngles(part, sheet, 8))
        angles.push_back(degrees * PI / 180);

    return angles;
}

} // namespace

void NestJob::constructive_batch(
    int batch, const on_constructive_settings& settings, on_constructive_batch& out
) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    const std::vector<int> own = sheets_of_batch(batch);

    if (own.empty() || groups.empty())
        reject("No parts or sheets.");

    if (unequal_sheets(own))
        reject(
            "OpenNestConstructive needs sheets that are all the same upright rectangle with the same holes. "
            "Use OpenNest2 or OpenNestCollision for other sheets."
        );

    std::vector<int> copies;

    for (const GroupEntry& g : groups)
        copies.push_back(g.batch == batch ? std::max(1, g.copies) : 0);

    build_constructive(
        batch,
        own,
        copies,
        settings,
        out
    );
}

/// Two sheets of the same shape. Upright rectangles may start at any corner, other outlines must
/// have the same points.
bool NestJob::same_sheet(int a, int b) const {
    if (!unequal_sheets({a, b}))
        return true;

    const std::vector<std::vector<Point3>>& p = sheets[a].rings;
    const std::vector<std::vector<Point3>>& q = sheets[b].rings;

    if (p.size() != q.size())
        return false;

    const Point3 from = box_of(p[0]).lo;
    const Point3 to = box_of(q[0]).lo;

    for (size_t r = 0; r < p.size(); r++) {
        if (p[r].size() != q[r].size())
            return false;

        for (size_t k = 0; k < p[r].size(); k++)
            if (distance(minus(p[r][k], from), minus(q[r][k], to)) > SAME)
                return false;
    }

    return true;
}

std::vector<int> NestJob::next_sheets(
    const std::vector<int>& own,
    size_t first,
    double area,
    int& expected
) const {
    std::vector<int> on;
    double room = 0;
    expected = 0;

    for (size_t s = first; s < own.size() && (on.empty() || expected == 1 || 0.8 * room < area);
        s++) {
        if (s == first || !same_sheet(own[s - 1], own[s])) {
            if (expected > 0 && 0.8 * room >= area)
                break;

            expected++;
        }

        if (expected == 1)
            on.push_back(own[s]);

        room += net_area(sheets[own[s]]);
    }

    return on;
}

int NestJob::constructive_run(
    int batch, const on_constructive_settings& settings, on_constructive_batch& out
) {
    if (batch < 0 || batch >= std::max(1, batches))
        reject("No such batch.");

    const std::vector<int> own = sheets_of_batch(batch);

    if (own.empty() || groups.empty())
        reject("No parts or sheets.");

    if (static_cast<int>(runs.size()) < std::max(1, batches))
        runs.resize(std::max(1, batches));

    Runs& run = runs[batch];

    if (!run.started) {
        run.started = true;

        for (const GroupEntry& g : groups)
            run.left.push_back(g.batch == batch ? std::max(1, g.copies) : 0);
    }

    out = {};
    double left = 0;
    run.strict = settings.input_order == 2;

    if (run.ask.open) {
        std::vector<int> one(groups.size(), 0);
        one[run.ask.flat.groups[run.ask.at]] = 1;
        build_constructive(
            batch, {own[run.ask.on]},
            one,
            settings,
            out
        );
        flats[batch].first_sheet = run.ask.on;
        run.count = 1;
        out.reserved = 1000; // the answer comes at once or not at all

        return out.copy_count;
    }

    int copies = 0;

    for (size_t g = 0; g < groups.size(); g++) {
        copies += run.left[g];
        left += run.left[g] * net_area(groups[g]);
    }

    if (copies == 0 || run.next >= static_cast<int>(own.size()))
        return 0;

    int expected = 0;
    const std::vector<int> on = next_sheets(
        own,
        run.next,
        left,
        expected
    );
    build_constructive(
        batch,
        on,
        run.left,
        settings,
        out
    );
    flats[batch].first_sheet = run.next;
    run.count = static_cast<int>(on.size());
    out.reserved = expected;

    return out.copy_count;
}

NestJob::Question NestJob::question_of(
    const FlatBatch& flat,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    const size_t n = flat.groups.size();
    Question ask;
    ask.flat = flat;
    ask.tx.assign(tx, tx + n);
    ask.ty.assign(ty, ty + n);
    ask.angle.assign(angle, angle + n);
    ask.sheet.assign(sheet, sheet + n);
    ask.mirrored.assign(n, 0);

    if (mirrored)
        ask.mirrored.assign(mirrored, mirrored + n);

    return ask;
}

bool NestJob::Question::next_refused() {
    const int n = static_cast<int>(sheet.size());

    while (at < n && (sheet[at] >= 0 || std::count(
                                            nowhere.begin(),
                                            nowhere.end(),
                                            flat.groups[at]
                                        )))
        at++;

    return at < n;
}

bool NestJob::find_question(Question& ask, int from, int sheet_count) {
    while (from < sheet_count) {
        if (ask.on < 0) {
            if (!ask.next_refused())
                return false;

            ask.on = from;
        }

        if (ask.on < sheet_count)
            return true;

        ask.nowhere.push_back(ask.flat.groups[ask.at]);
        ask.on = -1;
    }

    return false;
}

int NestJob::set_run(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    if (batch < 0 || batch >= static_cast<int>(runs.size()) || runs[batch].count == 0)
        reject("There is no run to take this result.");

    Runs& run = runs[batch];

    if (!run.strict)
        return keep_run(
            batch,
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );

    const std::vector<int> own = sheets_of_batch(batch);
    const int sheet_count = static_cast<int>(own.size());
    Question& ask = run.ask;
    int end = run.next;
    bool close = false;

    if (ask.open) {
        close = sheet[0] >= 0;
        ask.on++;

        while (ask.on < sheet_count && same_sheet(own[ask.on - 1], own[ask.on]))
            ask.on++;
    } else {
        end += run.count;
        ask = question_of(
            flats[batch],
            tx,
            ty,
            angle,
            sheet,
            mirrored
        );
    }

    ask.open = !close && find_question(ask, end, sheet_count);
    // While a question is open, the parts after the refused one count as left: a solve stopped now
    // keeps the order.
    std::vector<int> kept = ask.sheet;

    if (close || ask.open)
        std::fill(kept.begin() + ask.at, kept.end(), -1);

    flats[batch] = ask.flat;
    run.next = ask.flat.first_sheet;
    run.count = end - run.next;

    return keep_run(
        batch,
        ask.tx.data(),
        ask.ty.data(),
        ask.angle.data(),
        kept.data(),
        ask.mirrored.data()
    );
}

int NestJob::keep_run(
    int batch,
    const double* tx,
    const double* ty,
    const double* angle,
    const int* sheet,
    const int* mirrored
) {
    Runs& run = runs[batch];
    std::vector<Instance> placed;
    std::vector<Instance> open;

    for (const Instance& i : place(
             batch,
             tx,
             ty,
             angle,
             sheet,
             mirrored
         ))
        (i.sheet >= 0 ? placed : open).push_back(i);

    std::fill(run.left.begin(), run.left.end(), 0);

    for (const Instance& i : open)
        run.left[i.group]++;

    int last = 0;

    for (const Instance& i : placed)
        last = std::max(last, i.sheet + 1);

    run.next += run.count;
    run.count = 0;
    EngineResult result{placed, last, true};
    result.parts.insert(result.parts.end(), open.begin(), open.end());
    std::stable_sort(
        result.parts.begin(), result.parts.end(), [](const Instance& a, const Instance& b) {
            return a.group < b.group;
        }
    );

    if (engine_results.size() < flats.size())
        engine_results.resize(flats.size());

    engine_results[batch] = std::move(result);
    flats[batch].before = std::move(placed);

    return static_cast<int>(open.size());
}

/// The engine's arrays for these sheets, all equal, and so many copies of every group. Holes of the
/// sheet, and what an outline that is no upright rectangle leaves of its box.
void NestJob::add_keep_outs(ConstructiveArrays& a, int sheet) const {
    const std::vector<std::vector<Point3>>& stock = sheets[sheet].rings;
    const Box box = box_of(stock[0]);
    const auto add = [&](std::vector<Point3> ring) {
        if (ring.size() >= 2 && distance(ring.front(), ring.back()) < CLOSED)
            ring.pop_back();

        if (ring.size() >= 3)
            a.add_ring(ring, -1, false);
    };

    for (size_t h = 1; h < stock.size(); h++) {
        std::vector<Point3> ring;

        for (const Point3& p : stock[h])
            ring.push_back(minus(p, box.lo));

        add(std::move(ring));
    }

    if (!unequal_sheets({sheet}))
        return;

    std::vector<double> outline;
    // frame_keepouts drops pieces that are tiny in mm
    const double unit = std::max(box.hi.x - box.lo.x, box.hi.y - box.lo.y) / 1000;

    for (const Point3& p : stock[0]) {
        outline.push_back((p.x - box.lo.x) / unit);
        outline.push_back((p.y - box.lo.y) / unit);
    }

    for (const std::vector<double>& piece :
        frame_keepouts(static_cast<int>(stock[0].size()), outline.data())) {
        std::vector<Point3> ring;

        for (size_t k = 0; k + 1 < piece.size(); k += 2)
            ring.push_back({piece[k] * unit, piece[k + 1] * unit, 0});

        add(std::move(ring));
    }
}

std::vector<int> NestJob::constructive_order(const std::vector<int>& copies, bool by_rank) const {
    std::vector<int> order;

    for (int g = 0; g < static_cast<int>(groups.size()); g++)
        if (copies[g] > 0)
            order.push_back(g);

    if (by_rank)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return groups[a].rank < groups[b].rank;
        });

    return order;
}

/// An empty list leaves the choice of the even steps to the engine.
std::vector<double> NestJob::constructive_angles(
    const GroupEntry& group,
    const std::vector<Point3>& outline,
    const on_constructive_settings& settings,
    double width,
    double height
) const {
    const int steps = std::max(1, settings.rotations);

    if (group.rotations > 0) {
        std::vector<double> even;

        for (int k = 0; k < group.rotations; k++)
            even.push_back(2 * PI * k / group.rotations);

        return even;
    }

    if (!allowed_angles.empty())
        return {allowed_angles.begin(), allowed_angles.end()};

    if (steps == 1)
        return {0.0};

    if (settings.extra_angles)
        return tilted_angles(
            outline,
            steps,
            width,
            height
        );

    return {};
}

void NestJob::build_constructive(
    int batch,
    const std::vector<int>& on,
    const std::vector<int>& copies,
    const on_constructive_settings& settings,
    on_constructive_batch& out
) {
    const Box box = box_of(sheets[on[0]].rings[0]);
    const double width = box.hi.x - box.lo.x;
    const double height = box.hi.y - box.lo.y;

    if (static_cast<int>(flats.size()) < std::max(1, batches))
        flats.resize(std::max(1, batches));

    if (built_batches.size() < flats.size())
        built_batches.resize(flats.size());

    FlatBatch f; // place() and set_result() read the group of every copy from here
    f.before = std::move(flats[batch].before);
    ConstructiveArrays a;
    add_keep_outs(a, on[0]);

    for (int g : constructive_order(copies, settings.input_order)) {
        const GroupEntry& group = groups[g];
        const int owner = static_cast<int>(a.quantities.size());
        const std::vector<std::vector<Point3>> local = local_rings(group);
        a.add_ring(local[0], owner, false);

        for (size_t h = 1; h < local.size() && settings.use_holes; h++)
            a.add_ring(local[h], owner, true);

        a.quantities.push_back(copies[g]);
        a.mirrors.push_back(settings.mirror && !group.no_mirror);
        f.groups.insert(f.groups.end(), copies[g], g);
        const std::vector<double> angles = constructive_angles(
            group,
            local[0],
            settings,
            width,
            height
        );
        a.angles.insert(a.angles.end(), angles.begin(), angles.end());
        a.end_angles();
    }

    double reach = std::max(width, height);

    for (double v : a.xy)
        reach = std::max(reach, std::fabs(v));

    built_batches[batch] = std::move(a);
    flats[batch] = std::move(f);
    out.input = built_batches[batch].input(static_cast<int>(on.size()), width, height);
    out.copy_count = static_cast<int>(flats[batch].groups.size());
    out.reserved = 0;
    out.scan_step = std::max(width, height) / 30.0;
    out.scale = std::clamp(
        1e8 / reach, 100.0, 1e7
    ); // whole numbers up to 1e12 must cover the sheet and all parts
}

on_placement NestJob::place_constructive(
    int group,
    int sheet,
    double tx,
    double ty,
    double angle,
    bool mirrored
) const {
    if (group < 0 || group >= static_cast<int>(groups.size()) || sheet < 0 ||
        sheet >= static_cast<int>(sheets.size()))
        reject("No such part or sheet.");

    const Point3 corner = box_of(sheets[sheet].rings[0]).lo;

    return turn_about_first(
        groups[group].rings[0][0],
        angle,
        mirrored,
        tx + corner.x,
        ty + corner.y,
        corner.z
    );
}

// ---- tidy finish --------------------------------------------------------------------------------

} // namespace on_core
