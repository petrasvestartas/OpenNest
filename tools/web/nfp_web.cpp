// OpenNest2 and OpenNest1 in the browser: solve, every candidate of the genetic search, and the
// regions around parts.
#include "web.h"
#include <cmath>
#include "NestingEngine.h"
#include "clipper2/clipper.h"

using namespace nest;
static on_nest* web_job = nullptr;
bool web_quiet(); // nfp_nest_capi.cpp

// One layout tried by the genetic search. Rows in the candidate's own order of parts.
void web_candidate_send(const NestingEngine& e, const SheetPlacement& layout) {
    static double best = 0;
    static int generation = 0, last = -1;
    const PopulationItem& gene = e.ga->population[layout.index];

    if (e.nests.empty()) {
        generation = 0;
        last = -1;
        best = INFINITY;
    }

    if (layout.index <= last)
        generation++; // a new round starts again at the front of the population

    last = layout.index;
    const double fitness = layout.fitness.value_or(INFINITY);
    const bool improved = fitness < best;

    if (improved)
        best = fitness;

    WebRows rows;

    for (const auto& part : gene.placements) {
        const int group = part->source.value_or(0);
        on_placement at{1,
            0,
            0,
            1,
            0,
            0,
            0};
        int sheet = -1;

        for (const auto& sheets : layout.placements)
            for (const auto& s : sheets)
                for (const auto& q : s.sheetplacements)
                    if (q.id == part->Id) {
                        const double a = q.rotation * 3.14159265358979323846 / 180;
                        double x0, y0;
                        web_first_point(group, x0, y0);
                        at = {std::cos(a),
                            -std::sin(a),
                            std::sin(a),
                            std::cos(a),
                            0,
                            0,
                            0};
                        at.tx = q.x - (at.m00 * x0 + at.m01 * y0);
                        at.ty = q.y - (at.m10 * x0 + at.m11 * y0);
                        sheet = s.sheetId;
                    }

        rows.add(
            group,
            part->Id,
            sheet,
            at
        );
    }

    send(
        WEB_CANDIDATE,
        rows,
        fitness,
        generation,
        layout.index,
        improved
    );

    if (web_late())
        on_nest_stop(web_job);
}

namespace nest {
void web_candidate(const NestingEngine& e, const SheetPlacement& l) {
    if (web_quiet()) {
        if (web_late())
            on_nest_stop(web_job);

        return;
    } // the job with pairs has other parts

    web_candidate_send(e, l);
}
}

// settings: rotations, placement, seed, mutation, population, generations, attempts, all rotations,
// exact, holes, order, spacing, tolerance
extern "C" int web_solve_nfp(on_nest* job, const double* s) {
    NfpWorker::UseParallel = false;
    web_job = job;
    on_nfp_settings p{};
    p.struct_size = sizeof p;
    p.rotations = (int)s[0];
    p.placement = (int)s[1];
    p.seed = (int)s[2];
    p.mutation = (int)s[3];
    p.population = (int)s[4];
    p.generations = (int)s[5];
    p.attempts = (int)s[6];
    p.all_rotations = (int)s[7];
    p.exact_nfp = (int)s[8];
    p.use_holes = (int)s[9];
    p.input_order = (int)s[10];

    // the finish and the pairs before the search, like the components
    if (p.input_order)
        p.tidy = 0;
    else
        p.tidy = 3;

    p.spacing = s[11];
    p.curve_tolerance = s[12];
    p.rotation_limit = 0;

    return on_nest_solve_nfp(job, &p);
}

// ---- where a part may go ------------------------------------------------------------------------
static void put(std::vector<double>& out, const std::vector<Point>& ring) {
    out.push_back(static_cast<double>(ring.size()));

    for (const Point& p : ring) {
        out.push_back(p.x);
        out.push_back(p.y);
    }
}

static std::vector<double> region_out;

// placed: rings at their positions. part: the ring to place, already turned; its first point is the
// reference point. Result: per placed part its no-fit loops, then the allowed loops, then the
// inner-fit loops. Each list starts with its number of loops, each loop with its number of points.
extern "C" const double* web_regions(
    int placed_count,
    const int* sizes,
    const double* xy,
    int n,
    const double* part_xy,
    double w,
    double h
) {
    using namespace Clipper2Lib;
    NfpWorker worker;
    NestConfig config;
    region_out.clear();
    auto make = [](int count, const double* p) {
        NFP a;

        for (int i = 0; i < count; i++)
            a.Points.push_back(nest::Point(p[2 * i], p[2 * i + 1]));

        if (GeometryUtil::polygonArea(a) > 0) {
            a.reverse();
            std::rotate(a.Points.begin(), a.Points.end() - 1, a.Points.end());
        }

        return a;
    };
    NFP part = make(n, part_xy);
    const double rx = part_xy[0], ry = part_xy[1];

    for (nest::Point& p : part.Points) {
        p.x -= rx;
        p.y -= ry;
    }

    const double scale = config.clipperScale;
    Paths64 blocked;

    for (int k = 0; k < placed_count; k++) {
        NFP a = make(sizes[k], xy);
        xy += 2 * sizes[k];
        std::shared_ptr<NFP> r = worker.computeOuterNfp(a, part);
        std::vector<const std::vector<nest::Point>*> loops{&r->Points};

        for (auto& c : r->children)
            loops.push_back(&c->Points);

        region_out.push_back(static_cast<double>(loops.size()));

        for (auto* l : loops)
            put(region_out, *l);

        Clipper64 u;
        Paths64 merged;
        u.AddSubject(blocked);
        u.AddClip(worker.nfpToClipperWithShift(
            *r,
            scale,
            0,
            0
        ));
        u.Execute(ClipType::Union, FillRule::NonZero, merged);
        blocked = std::move(merged);
    }

    const double corners[] = {0,
        0,
        w,
        0,
        w,
        h,
        0,
        h};
    NFP sheet = make(4, corners);
    auto inner = worker.getInnerNfp(
        sheet,
        part,
        0,
        config
    );
    Paths64 fit = NfpWorker::innerNfpToClipperCoordinates(inner, config), allowed;
    Clipper64 d;
    d.AddSubject(fit);
    d.AddClip(blocked);
    d.Execute(ClipType::Difference, FillRule::NonZero, allowed);

    for (const Paths64* list : {&allowed, &fit}) {
        region_out.push_back(static_cast<double>(list->size()));

        for (const Path64& loop : *list)
            put(region_out, NfpWorker::toNestCoordinates(loop, scale).Points);
    }

    return region_out.data();
}
