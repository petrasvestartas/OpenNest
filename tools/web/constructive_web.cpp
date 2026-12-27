// OpenNestConstructive in the browser.
#include "web.h"
#include "constructive/include/nest_constructive.h"
#include "constructive/include/constructive.hpp"
#include <algorithm>
#include <cmath>

static on_nest* web_job = nullptr;
static int web_copies = 0;

// A new best layout.
void web_best() {
    if (!web_job)
        return;

    std::vector<NcPlacement> now(web_copies);
    NcStats stats{};
    stats.struct_size = sizeof stats;

    if (nc_poll(now.data(), web_copies, &stats) <= 0)
        return;

    std::vector<double> tx, ty, angle;
    std::vector<int> sheet, mirrored;

    for (const NcPlacement& q : now) {
        tx.push_back(q.tx);
        ty.push_back(q.ty);
        angle.push_back(q.angle);
        sheet.push_back(q.sheet);
        mirrored.push_back(q.mirrored);
    }

    std::vector<int> group(web_copies);
    std::vector<on_placement> at(web_copies);
    const int n = on_nest_place_mirrored(
        web_job,
        0,
        tx.data(),
        ty.data(),
        angle.data(),
        sheet.data(),
        mirrored.data(),
        web_copies,
        group.data(),
        at.data()
    );
    WebRows rows;

    for (int i = 0; i < n; i++) {
        double x, y;
        web_first_point(group[i], x, y);
        rows.add(
            group[i],
            i,
            web_sheet_of(at[i], x, y),
            at[i]
        );
    }

    send(
        WEB_BEST,
        rows,
        stats.elapsed,
        stats.placed,
        stats.sheets
    );
}

// settings: seconds, rotations, seed, holes, mirror, extra angles, layout search
extern "C" int web_solve_constructive(on_nest* job, const double* s) {
    on_constructive_settings c{};
    c.struct_size = sizeof c;
    c.rotations = std::max(1, (int)s[1]);
    c.use_holes = (int)s[3];
    c.mirror = (int)s[4];
    c.extra_angles = s[5] != 0 && c.rotations > 1;
    on_constructive_batch b{};

    if (on_nest_constructive_batch(
            job,
            0,
            &c,
            &b
        ) < 0)
        return -1;

    NcParams p{};
    p.struct_size = sizeof p;
    p.beam_width = 8;
    p.branch_parts = 4;
    p.position_limit = 32;
    p.restarts = 1000000;
    p.workers = 1;
    p.seed = (int)s[2];
    p.rotations = c.rotations;
    p.flags = 32768 | (s[6] != 0 ? 8192 : 0) | (c.extra_angles ? 16384 : 0);
    p.time_limit = std::max(0.2, s[0]);
    p.max_sheets = b.input.sheet_limit;
    p.scan_step = b.scan_step;
    p.scale = b.scale;
    web_copies = b.copy_count;
    web_job = job;
    std::vector<NcPlacement> out(std::max(1, web_copies));

    for (NcPlacement& q : out)
        q.sheet = -1;

    NcStats stats{};
    stats.struct_size = sizeof stats;
    const on_constructive_input& in = b.input;
    const int code = nc_solve(
        in.xy,
        in.point_count,
        in.ring_starts,
        in.ring_sizes,
        in.ring_groups,
        in.ring_holes,
        in.ring_count,
        in.quantities,
        in.mirrors,
        in.group_count,
        in.angles,
        in.angle_starts,
        in.angle_counts,
        in.angle_count,
        in.width,
        in.height,
        &p,
        out.data(),
        web_copies,
        &stats
    );
    web_job = nullptr;

    if (code < 0)
        return -2;

    std::vector<double> tx, ty, angle;
    std::vector<int> sheet, mirrored;

    for (int i = 0; i < web_copies; i++) {
        tx.push_back(out[i].tx);
        ty.push_back(out[i].ty);
        angle.push_back(out[i].angle);
        sheet.push_back(out[i].sheet);
        mirrored.push_back(out[i].mirrored);
    }

    on_nest_set_mirrored(
        job,
        0,
        tx.data(),
        ty.data(),
        angle.data(),
        sheet.data(),
        mirrored.data(),
        stats.sheets
    );
    on_nest_assemble(job);
    web_tidy(job, std::max(1, (int)s[1]));

    return 1;
}

// The free positions for one more part, as the search asks for them. rings: every part's outline,
// one after another. placed: per placed part its number, angle in degrees, x, y. corner: 0 lower
// left, 1 lower right, 2 upper left, 3 upper right, + 4 column by column. Result: count, then
// angle, x, y and the box of the part at that position (x0, y0, x1, y1), up to `limit` per angle,
// nearest to the corner first.
extern "C" const double* web_positions(
    int parts,
    const int* sizes,
    const double* xy,
    int angles,
    int placed_count,
    const double* placed,
    int moving,
    int corner,
    int limit,
    double width,
    double height
) {
    using namespace constructive;
    static std::vector<double> out;
    constexpr double degree = 3.14159265358979323846 / 180;
    Problem p;
    Config c;
    p.width = width;
    p.height = height;

    for (int k = 0; k < parts; k++) {
        Shape s;

        for (int i = 0; i < sizes[k]; i++, xy += 2)
            s.outer.push_back({xy[0], xy[1]});

        p.parts.push_back(std::move(s));
        p.quantities.push_back(1);
        p.mirror.push_back(false);
        p.angles.emplace_back();

        for (int a = 0; a < angles; a++)
            p.angles.back().push_back(360.0 * a / angles * degree);
    }

    c.smart_orientations = c.conservative_proxies = false;
    c.tight_proxies = true;
    c.scan_step = std::max(width, height) / 30;
    c.scale = 100000;
    c.max_sheets = 1;
    Geometry g(p, c);
    std::vector<Placement> on_sheet;

    for (int i = 0; i < placed_count; i++) {
        const double* q = placed + 4 * i;

        for (int v : g.variants_for((int)q[0]))
            if (std::fabs(std::remainder(g.variants()[v].angle - q[1] * degree, 360 * degree)) <
                1e-6) {
                on_sheet.push_back(
                    {(int)q[0],
                        0,
                        0,
                        v,
                        q[2],
                        q[3]}
                );
                break;
            }
    }

    out.assign(1, 0.0);

    for (int v : g.variants_for(moving)) {
        const Variant& q = g.variants()[v];

        for (const Point& at : g.positions(
                 v,
                 on_sheet,
                 0,
                 corner,
                 limit, [] {
                     return false;
                 }
             )) {
            out[0]++;
            out.insert(
                out.end(), {q.angle / degree,
                               at.x,
                               at.y,
                               at.x + q.bounds.min_x,
                               at.y + q.bounds.min_y,
                               at.x + q.bounds.max_x,
                               at.y + q.bounds.max_y}
            );
        }
    }

    return out.data();
}
