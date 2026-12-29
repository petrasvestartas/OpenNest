#pragma once
// opennest.hpp — a small, header-only C++ API over the native OpenNest engines.
//
// It mirrors the compas_nest Python binding: build a `nest_geo` of parts and a `nest_sheets`, call
// an
// engine's .solve(geo, sheets), then read the placements (and the placed, transformed outlines):
//
//   #include "opennest.hpp"
//   using namespace opennest;
//
//   nest_geo geo;
//   geo.add_part({{0,0},{30,0},{30,12},{0,12}}, 4);                                  // 4 copies
//   geo.add_part({{0,0},{20,0},{20,20},{0,20}}, {{{6,6},{14,6},{14,14},{6,14}}}, 3);  // with a hole
//
//   nest_sheets sheets;
//   sheets.add_sheet({{0,0},{120,0},{120,120},{0,120}}, {{{50,50},{65,50},{65,65},{50,65}}});
//
//   nest_result r = opennest_collision{}.solve(geo, sheets);   // physics   (Python: opennest_collision)
//   // nest_result r = opennest_nfp{}.solve(geo, sheets);      // NFP + GA  (Python: opennest)
//   for (auto& g : r.placed_polylines())
//       for (auto& part : g.parts) { /* part.shape.outer, part.shape.holes are placed (transformed) */ }
//
// `nesting` further below is the class Nesting of C#: one class for all three solvers with the same
// options, defaults and layouts. It keeps the spacing with every solver, takes sheets of any
// outline, and has OpenNestConstructive:
//
//   nesting nest;
//   nest.spacing = 2;
//   nest.add_sheet({{0,0},{1000,0},{1000,500},{0,500}});       // as many as needed; a number is a limit
//   nest.add_part({{0,0},{90,0},{0,60}}, {}, 20);
//   nesting_result r = nest.solve(solver::constructive);         // or solver::opennest, solver::collision
//
// The native engine libraries (nfp_nest, nest_physics, nest_constructive) are loaded at RUNTIME and
// must sit next to the executable (the CMake superbuild copies them there) — there is no link step.
//
// `placement.angle` is normalized to RADIANS for BOTH engines (the underlying C ABI returns degrees
// for
// NFP and radians for physics; this header hides that difference). See docs/api/cpp.md for the raw
// ABI.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace opennest {

struct Point {
    double x = 0;
    double y = 0;
};

using Ring = std::vector<Point>; // a ring as a list of points (not closed)

struct Polygon {
    Ring outer;
    std::vector<Ring> holes;
};

// ---- input: parts & sheets ----------------------------------------------------------------------
class nest_geo {
public:
    // outline = outer ring; holes = interior rings; copies = how many of this part to nest;
    // attributes = extra geometry (rings/polylines) carried with the part and transformed to the
    // placed pose (Python: add_part(..., attributes=[...])). A point is just a 1-vertex ring.
    // rotations = angles this part may use: 0 = the setting of the solver, 1 = not turned, 2 = 0
    // and 180 degrees, N = steps of 360 / N degrees.
    void add_part(
        const Ring& outline,
        const std::vector<Ring>& holes = {},
        int copies = 1,
        const std::vector<Ring>& attributes = {},
        int rotations = 0
    ) {
        limits.resize(parts.size(), 0);
        limits.push_back(rotations < 0 ? 0 : rotations);
        parts.push_back({outline, holes});
        quantities.push_back(copies < 1 ? 1 : copies);
        attrs.push_back(attributes);
    }

    // A part without holes: add_part(outline, copies). Only for whole numbers, so add_part(outline,
    // {}) keeps its meaning.
    template <class Count, class = std::enable_if_t<std::is_integral<Count>::value>>
    void add_part(const Ring& outline, Count copies) {
        add_part(outline, {}, (int)copies);
    }

    std::vector<Polygon> parts;
    std::vector<int> quantities;
    std::vector<std::vector<Ring>> attrs; // per-part carried geometry (index-aligned with parts)
    std::vector<int> limits;              // rotations of add_part; parts beyond its end have none

    int limit(size_t part) const {
        if (part < limits.size())
            return limits[part];

        return 0;
    }
};

class nest_sheets {
public:
    void add_sheet(const Ring& outline, const std::vector<Ring>& holes = {}) {
        items.push_back({outline, holes});
    }

    // A row of `count` identical W x H rectangular sheets, spaced by `gap`.
    static nest_sheets from_size(
        double w,
        double h,
        int count = 1,
        double gap = 0.0
    ) {
        nest_sheets s;

        for (int i = 0; i < count; ++i) {
            double x = i * (w + gap);
            s.add_sheet({{x, 0}, {x + w, 0}, {x + w, h}, {x, h}});
        }

        return s;
    }

    std::vector<Polygon> items;
};

// ---- output -------------------------------------------------------------------------------------
struct Placement {
    int part_index = -1; // index of the source part in nest_geo.parts
    int sheet_id = -1;   // sheet it landed on (-1 = unplaced)
    double tx = 0;       // sheet-local translation
    double ty = 0;
    double angle = 0; // rotation in RADIANS

    bool placed() const {
        return sheet_id >= 0;
    }
};

struct PlacedPart {
    int part_index;
    Polygon shape;
    std::vector<Ring> attributes;
}; // already transformed

struct PlacedGroup {
    int sheet_id;
    std::vector<PlacedPart> parts;
};

class live_handle; // background NFP solve (defined after the engines)

class nest_result {
public:
    std::vector<Placement> placements;
    int n_sheets = 0;
    double fitness = 0.0;
    int overlaps = 0; // pairs of parts that overlap; only opennest_collision can leave some
    const nest_geo* geo = nullptr; // source parts, for placed_polylines()

    std::vector<Placement> placed() const {
        std::vector<Placement> out;

        for (const Placement& p : placements)
            if (p.placed())
                out.push_back(p);

        return out;
    }

    // Placed (transformed) outlines + holes, grouped per sheet — mirrors Python's
    // placed_polylines().
    std::vector<PlacedGroup> placed_polylines() const {
        std::vector<PlacedGroup> groups;
        auto group_for = [&](int sid) -> PlacedGroup& {
            for (PlacedGroup& g : groups)
                if (g.sheet_id == sid)
                    return g;

            groups.push_back({sid, {}});

            return groups.back();
        };

        for (const Placement& p : placements) {
            if (!p.placed() || !geo)
                continue;

            const Polygon& src = geo->parts[p.part_index];
            PlacedPart pp;
            pp.part_index = p.part_index;
            pp.shape.outer = xform(src.outer, p);

            for (const std::vector<Point>& h : src.holes)
                pp.shape.holes.push_back(xform(h, p));

            if (p.part_index < (int)geo->attrs.size())
                for (const std::vector<Point>& a : geo->attrs[p.part_index])
                    pp.attributes.push_back(xform(a, p));

            group_for(p.sheet_id).parts.push_back(std::move(pp));
        }

        return groups;
    }

private:
    static Ring xform(const Ring& r, const Placement& p) {
        Ring out;
        out.reserve(r.size());
        const double c = std::cos(p.angle);
        const double s = std::sin(p.angle);

        for (const Point& pt : r)
            out.push_back({pt.x * c - pt.y * s + p.tx, pt.x * s + pt.y * c + p.ty});

        return out;
    }
};

// ---- internals: C ABI structs, runtime loader, flattening ---------------------------------------
namespace detail {

struct NfpParams {
    int placementType;
    int rotations;
    int mutationRate;
    int populationSize;
    int seed;
    double curveTolerance;
    double clipperScale;
    double spacing;
    double sheetSpacing;
    double rotationLimit;
    int useHoles;
    int exploreConcave;
    int clipByHull;
    int clipByRects;
    int simplify;
    int mode;
    int generations;
    int numSeeds;
    int useParallel;
    double timeBudgetSecs;
    int maxSheets;
    int edgeSamples;
    int compactionPasses;
    int tryAllRotations;
    int exactNfp;
    int stagnationGens;
    int exactVoids;
    int smartRotations;
    double rotationTiltDeg;
};

struct NfpOptions {
    int structSize;
    int inputOrder;
    int simplifiedSearch;
    int extendedSearch;
    int skipHoles;
    int tidy;
    int blocks;
    int thinOutlines;
    int exactFit;
    int workLimit;
    int startOrder;
};

struct NpParams {
    int num_rotations;
    double spacing;
    double simplify_tolerance;
    int seed;
    double time_budget_secs;
    long long iter_budget;
    int iter_mode;
    int max_sheets;
    int n_starts;
    int part_holes_mode;
    int pole_max;
    int final_compact;
    int fit_mode;
    int n_threads;
};

using nfp_nest_fn = int (*)(
    int,
    const int*,
    const double*,
    const int*,
    const int* /*part_rotations*/,
    const int*,
    const int*,
    const double*,
    int,
    const int*,
    const double*,
    const int*,
    const int*,
    const double*,
    const NfpParams*,
    double*,
    double*,
    double*,
    int*,
    int*,
    int*,
    double*
);
using nfp_nest_ex_fn = int (*)(
    int,
    const int*,
    const double*,
    const int*,
    const int*,
    const int*,
    const int*,
    const double*,
    int,
    const int*,
    const double*,
    const int*,
    const int*,
    const double*,
    const NfpParams*,
    const NfpOptions*,
    double*,
    double*,
    double*,
    int*,
    int*,
    int*,
    double*
);
using np_nest_fn = int (*)(
    int,
    const int*,
    const double*,
    const int* /*part_rotations*/,
    int,
    const int*,
    const double*,
    const int*,
    const int*,
    const double*,
    const int*,
    const int*,
    const double*,
    const NpParams*,
    double*,
    double*,
    double*,
    int*,
    int*
);
using nfp_pack_fn = int (*)(
    int,
    const int*,
    const double*,
    const int*,
    int,
    double,
    double,
    double,
    double*,
    double*,
    double*,
    int*
);
using nfp_offset_fn = int (*)(
    int,
    const double*,
    double,
    double,
    int,
    double*
);
using nfp_text_fn = int (*)(
    const char*,
    double,
    int,
    double,
    int,
    int*,
    int,
    double*,
    int*
);
using nfp_progress_fn = long long (*)();
using nfp_fitness_fn = double (*)();
using nfp_poll_fn = int (*)(
    int,
    double*,
    double*,
    double*,
    int*,
    int*,
    int*
);
using nfp_cancel_fn = void (*)();
using np_quality_fn = int (*)(
    int*,
    int*,
    int*,
    int*,
    int*
);

inline void* load_symbol(const char* const* lib_names, const char* symbol) {
    for (const char* const* n = lib_names; *n; ++n) {
#if defined(_WIN32)
        if (HMODULE h = LoadLibraryA(*n)) {
            if (void* s = (void*)GetProcAddress(h, symbol))
                return s;
        }
#else
        if (void* h = dlopen(*n, RTLD_NOW)) {
            if (void* s = dlsym(h, symbol))
                return s;
        }
#endif
    }

    throw std::runtime_error(
        std::string("opennest: could not load symbol '") + symbol +
        "' — is the engine library next to the executable?"
    );
}

inline nfp_nest_fn nfp_nest() {
    static const char* names[] = {"nfp_nest.dll",
        "./nfp_nest.dylib",
        "nfp_nest.dylib",
        "./nfp_nest.so",
        "nfp_nest.so",
        nullptr};
    static nfp_nest_fn fn = (nfp_nest_fn)load_symbol(names, "nfp_nest");

    return fn;
}

// nfp_nest, or nfp_nest_ex when the parts have to be placed in the order they were added or holes
// have to stay empty.
inline int nfp_solve(
    int input_order,
    bool use_holes,
    int pc,
    const int* pvc,
    const double* pxy,
    const int* pq,
    const int* prot,
    const int* phc,
    const int* phvc,
    const double* phxy,
    int sc,
    const int* svc,
    const double* sxy,
    const int* shc,
    const int* shvc,
    const double* shxy,
    const NfpParams* p,
    double* tx,
    double* ty,
    double* ang,
    int* sid,
    int* pidx,
    int* ns,
    double* fit
) {
    if (!input_order && use_holes)
        return nfp_nest()(
            pc,
            pvc,
            pxy,
            pq,
            prot,
            phc,
            phvc,
            phxy,
            sc,
            svc,
            sxy,
            shc,
            shvc,
            shxy,
            p,
            tx,
            ty,
            ang,
            sid,
            pidx,
            ns,
            fit
        );

    static const char* names[] = {"nfp_nest.dll",
        "./nfp_nest.dylib",
        "nfp_nest.dylib",
        "./nfp_nest.so",
        "nfp_nest.so",
        nullptr};
    static nfp_nest_ex_fn fn = (nfp_nest_ex_fn)load_symbol(names, "nfp_nest_ex");
    NfpOptions o{};
    o.structSize = (int)sizeof(NfpOptions);
    o.inputOrder = input_order;
    o.skipHoles = !use_holes;

    return fn(
        pc,
        pvc,
        pxy,
        pq,
        prot,
        phc,
        phvc,
        phxy,
        sc,
        svc,
        sxy,
        shc,
        shvc,
        shxy,
        p,
        &o,
        tx,
        ty,
        ang,
        sid,
        pidx,
        ns,
        fit
    );
}

inline np_nest_fn np_nest() {
    static const char* names[] = {"nest_physics.dll",
        "./nest_physics.dylib",
        "nest_physics.dylib",
        "./nest_physics.so",
        "nest_physics.so",
        nullptr};
    static np_nest_fn fn = (np_nest_fn)load_symbol(names, "np_nest");

    return fn;
}

inline const char* const* nfp_libs() {
    static const char* names[] = {"nfp_nest.dll",
        "./nfp_nest.dylib",
        "nfp_nest.dylib",
        "./nfp_nest.so",
        "nfp_nest.so",
        nullptr};
    return names;
}

template <class F>
inline F nfp_sym(const char* s) {
    return (F)load_symbol(nfp_libs(), s);
}

template <class F>
inline F physics_sym(const char* s) {
    static const char* names[] = {"nest_physics.dll",
        "./nest_physics.dylib",
        "nest_physics.dylib",
        "./nest_physics.so",
        "nest_physics.so",
        nullptr};
    return (F)load_symbol(names, s);
}

// Append one polygon set (parts or sheets) into the flat (counts, xy, hole-counts, ...) arrays.
struct FlatPolys {
    std::vector<int> vcount;      // outer vertex count per polygon
    std::vector<double> xy;       // outer points, x,y,...
    std::vector<int> hole_count;  // holes per polygon
    std::vector<int> hole_vcount; // vertex count per hole
    std::vector<double> hole_xy;  // hole points
};

inline void push_ring(std::vector<int>& vc, std::vector<double>& xy, const Ring& r) {
    vc.push_back((int)r.size());

    for (const Point& p : r) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }
}

inline void push_poly(FlatPolys& f, const Polygon& poly) {
    push_ring(f.vcount, f.xy, poly.outer);
    f.hole_count.push_back((int)poly.holes.size());

    for (const std::vector<Point>& h : poly.holes)
        push_ring(f.hole_vcount, f.hole_xy, h);
}

inline const int* ip(const std::vector<int>& v) {
    if (v.empty())
        return nullptr;

    return v.data();
}

inline const double* dp(const std::vector<double>& v) {
    if (v.empty())
        return nullptr;

    return v.data();
}

} // namespace detail

// ---- engines ------------------------------------------------------------------------------------

inline nest_geo offset_geo(const nest_geo& geo, double clearance);
inline nest_sheets offset_sheets(const nest_sheets& sheets, double clearance);

namespace detail {
inline Point corner(const Ring& r) {
    Point c = r.at(0);

    for (const Point& p : r)
        c = {(std::min)(c.x, p.x), (std::min)(c.y, p.y)};

    return c;
}

// np_nest fills the bounding box of a sheet: what the outline leaves free of it becomes holes.
inline Polygon boxed(Polygon sheet) {
    const Ring& r = sheet.outer;

    if (r.size() == 4 &&
        ((r[0].x == r[1].x && r[1].y == r[2].y && r[2].x == r[3].x && r[3].y == r[0].y) ||
            (r[0].y == r[1].y && r[1].x == r[2].x && r[2].y == r[3].y && r[3].x == r[0].x)))
        return sheet;

    std::vector<double> xy;
    std::vector<double> out;
    std::vector<int> counts;

    for (const Point& p : sheet.outer) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    int n = -4 * (int)sheet.outer.size();

    while (n < 0 && n > -2000000000) { // minus the room it needs
        counts.resize(-n);
        out.resize(-8 * (std::ptrdiff_t)n);
        n = nfp_sym<int (*)(
            int,
            const double*,
            int,
            int*,
            double*
        )>("on_frame_keepouts")(
            (int)sheet.outer.size(),
            xy.data(), (int)counts.size(),
            counts.data(),
            out.data()
        );
    }

    for (int i = 0; i < n; ++i) {
        Ring hole;

        for (int k = 0; k < counts[i]; ++k)
            hole.push_back({out[8 * i + 2 * k], out[8 * i + 2 * k + 1]});

        sheet.holes.push_back(std::move(hole));
    }

    return sheet;
}
} // namespace detail

// SUPERSEDED by the class nesting below, which has the options, defaults and layouts of the other
// interfaces. Physics / overlap-relaxation engine (Python: opennest_collision). Honors part copies
// by expanding them.
struct opennest_collision {
    int iterations = 2000;  // relaxation rounds (deterministic)
    int num_rotations = 64; // number of start angles; 1 = parts are not turned
    int seed = 100;
    double spacing = 0.0;  // between parts and to the sheet edge
    int n_starts = 1;      // multi-start: keep the densest of N seeds
    int pole_max = 16;     // circles per part for the collision tests, 0 = 48
    int final_compact = 2; // 0 = off; 1 = down and left; 2 = in several directions
    int fit_mode =
        0; // 0 = fewest sheets; 1 = one sheet, max fill; 2 = all sheets at once; 3 = group and fill
    int part_holes_mode = 0; // 0 = leave them empty; 1 = fill them after the nest; 2 = before it
    int max_sheets = 0;      // use at most this many sheets. 0 = all sheets
    double simplify_tolerance = 0.0;

    nest_result solve(const nest_geo& given, const nest_sheets& stock) const {
        using namespace detail;
        // the engine ignores its spacing: the parts grow and the sheets shrink by half of it
        nest_geo geo;

        if (spacing > 0)
            geo = offset_geo(given, spacing / 2);
        else
            geo = given;

        nest_sheets sheets;

        if (spacing > 0)
            sheets = offset_sheets(stock, spacing / 2);
        else
            sheets = stock;

        // np_nest has no quantity concept -> expand each part `copies` times, remember the source
        // index.
        FlatPolys parts;
        std::vector<int> src;
        std::vector<int> limits;

        for (size_t i = 0; i < geo.parts.size(); ++i)
            for (int c = 0; c < geo.quantities[i]; ++c) {
                push_poly(parts, geo.parts[i]);
                src.push_back((int)i);
                limits.push_back(geo.limit(i));
            }

        const int part_count = (int)src.size();

        FlatPolys sh;

        for (const Polygon& s : sheets.items) {
            if (s.outer.size() < 3)
                throw std::runtime_error("A sheet has no room left inside the spacing.");

            push_poly(sh, boxed(s));
        }

        const int sheet_count = (int)sheets.items.size();

        NpParams q{};
        q.num_rotations = num_rotations;
        q.simplify_tolerance = simplify_tolerance;
        q.seed = seed;
        q.iter_mode = 1;
        q.iter_budget = iterations;

        if (max_sheets > 0)
            q.max_sheets = max_sheets;
        else
            q.max_sheets = sheet_count;

        q.n_starts = n_starts;
        q.part_holes_mode = part_holes_mode;
        q.pole_max = pole_max;
        q.final_compact = final_compact;
        q.fit_mode = fit_mode;

        std::vector<double> tx(part_count);
        std::vector<double> ty(part_count);
        std::vector<double> ang(part_count);
        std::vector<int> sid(part_count);
        int n_sheets = 0;
        np_nest()(
            part_count,
            ip(parts.vcount),
            dp(parts.xy),
            ip(limits),
            sheet_count,
            ip(sh.vcount),
            dp(sh.xy),
            ip(sh.hole_count),
            ip(sh.hole_vcount),
            dp(sh.hole_xy),
            ip(parts.hole_count),
            ip(parts.hole_vcount),
            dp(parts.hole_xy),
            &q,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            &n_sheets
        );

        nest_result r;
        r.geo = &given;
        r.n_sheets = n_sheets;
        physics_sym<np_quality_fn>("np_last_quality")(
            &r.overlaps,
            nullptr,
            nullptr,
            nullptr,
            nullptr
        );

        for (int i = 0; i < part_count; ++i) {
            Point moved; // from the corner of the sheet as given

            if (sid[i] >= 0) {
                const Point a = corner(sheets.items[sid[i]].outer);
                const Point b = corner(stock.items[sid[i]].outer);
                moved = {a.x - b.x, a.y - b.y};
            }

            r.placements.push_back(
                {src[i],
                    sid[i],
                    tx[i] + moved.x,
                    ty[i] + moved.y,
                    ang[i]}
            ); // np angle is radians
        }

        return r;
    }
};

// SUPERSEDED by the class nesting below. Only this one can be watched while it runs, see start().
// NFP + genetic-algorithm engine (Python: opennest). Expands copies internally; returns degrees.
struct opennest_nfp {
    int generations = 10;
    int rotations = 4; // directions tried per part, as in C# (class Nesting)
    int seed = 30;
    double spacing = 0.0; // between parts and to the sheet edge
    bool use_holes = true;
    bool try_all_rotations = false;
    bool exact_nfp = false;
    int mode = 1;
    double clipper_scale = 1e7;
    double curve_tolerance = 0.3;
    // Order of the parts. 0 or false, off: the solver chooses it. 1 or true, loose: parts are
    // placed in the order they were added, a later part may still fill a gap on an earlier sheet.
    // 2, strict: a part that does not fit on the current sheet goes to the next one, and no later
    // part goes back. A part that fits nowhere is left out. Usually packs less tightly.
    int input_order = 0;

    // Run on a background thread; poll the evolving layout (Python: .start()).
    std::unique_ptr<live_handle> start(const nest_geo& geo, const nest_sheets& sheets) const;

    nest_result solve(const nest_geo& geo, const nest_sheets& sheets) const {
        using namespace detail;
        FlatPolys parts;
        std::vector<int> qty;
        std::vector<int> limits;

        for (size_t i = 0; i < geo.parts.size(); ++i) {
            push_poly(parts, geo.parts[i]);
            qty.push_back(geo.quantities[i]);
            limits.push_back(geo.limit(i));
        }

        const int part_count = (int)geo.parts.size();

        FlatPolys sh;

        for (const Polygon& s : sheets.items)
            push_poly(sh, s);

        const int sheet_count = (int)sheets.items.size();

        int instances = 0;

        for (int q : qty)
            instances += q;

        NfpParams p{};
        p.placementType = 1;
        p.rotations = rotations;
        p.mutationRate = 10;
        p.populationSize = 10;
        p.seed = seed;
        p.curveTolerance = curve_tolerance;
        p.clipperScale = clipper_scale;
        p.spacing = p.sheetSpacing = spacing;
        p.rotationLimit = 360.0;

        if (use_holes)
            p.useHoles = 1;
        else
            p.useHoles = 0;

        p.mode = mode;
        p.generations = generations;
        p.numSeeds = 4;
        p.useParallel = 1;

        if (try_all_rotations)
            p.tryAllRotations = 1;
        else
            p.tryAllRotations = 0;

        if (exact_nfp)
            p.exactNfp = 1;
        else
            p.exactNfp = 0;

        std::vector<double> tx(instances);
        std::vector<double> ty(instances);
        std::vector<double> ang(instances);
        std::vector<int> sid(instances);
        std::vector<int> pidx(instances);
        int n_sheets = 0;
        double fitness = 0;
        nfp_solve(
            input_order,
            use_holes,
            part_count,
            ip(parts.vcount),
            dp(parts.xy),
            qty.data(),
            ip(limits),
            ip(parts.hole_count),
            ip(parts.hole_vcount),
            dp(parts.hole_xy),
            sheet_count,
            ip(sh.vcount),
            dp(sh.xy),
            ip(sh.hole_count),
            ip(sh.hole_vcount),
            dp(sh.hole_xy),
            &p,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            pidx.data(),
            &n_sheets,
            &fitness
        );

        nest_result r;
        r.geo = &geo;
        r.n_sheets = n_sheets;
        r.fitness = fitness;
        const double deg2rad = 3.14159265358979323846 / 180.0;

        for (int i = 0; i < instances; ++i)
            r.placements.push_back(
                {pidx[i],
                    sid[i],
                    tx[i],
                    ty[i],
                    ang[i] * deg2rad}
            ); // normalize deg -> rad

        return r;
    }
};

// ---- pack: deterministic grid layout (no nesting) — Python: pack() ------------------------------
// array mode (max_width <= 0): wrap every `columns` items.
// distance mode (max_width  > 0): wrap when the next part would exceed `max_width`.
inline nest_result pack(
    const nest_geo& geo,
    int columns = 10,
    double gap_x = 10.0,
    double gap_y = 10.0,
    double max_width = 0.0
) {
    using namespace detail;
    FlatPolys parts;
    std::vector<int> qty;

    for (size_t i = 0; i < geo.parts.size(); ++i) {
        push_poly(parts, geo.parts[i]);
        qty.push_back(geo.quantities[i]);
    }

    int instances = 0;

    for (int q : qty)
        instances += q;

    std::vector<double> tx(instances);
    std::vector<double> ty(instances);
    std::vector<double> ang(instances);
    std::vector<int> sid(instances);
    auto fn = nfp_sym<nfp_pack_fn>("nfp_pack");
    int n =
        fn((int)geo.parts.size(),
            ip(parts.vcount),
            dp(parts.xy),
            qty.data(),
            columns,
            gap_x,
            gap_y,
            max_width,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data());
    // nfp_pack emits instances in expansion order; recover each instance's source part index.
    nest_result r;
    r.geo = &geo;
    r.n_sheets = (n > 0 ? 1 : 0);
    int k = 0;

    for (size_t i = 0; i < geo.parts.size(); ++i)
        for (int c = 0; c < qty[i] && k < n; ++c, ++k)
            r.placements.push_back(
                {(int)i,
                    sid[k],
                    tx[k],
                    ty[k],
                    ang[k]}
            );

    return r;
}

// ---- offset: grow (+) / shrink (-) one ring by `delta` — Python: offset_polyline() --------------
inline Ring offset_polygon(const Ring& ring, double delta, double miter_limit = 2.0) {
    using namespace detail;
    std::vector<double> xy;

    for (const Point& p : ring) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    auto fn = nfp_sym<nfp_offset_fn>("nfp_offset_polygon");
    int cap = (int)ring.size() * 4 + 16;
    std::vector<double> out(cap * 2);
    int n =
        fn((int)ring.size(),
            xy.data(),
            delta,
            miter_limit,
            cap,
            out.data());

    if (n < 0) {
        out.assign(-n * 2, 0.0);
        n =
            fn((int)ring.size(),
                xy.data(),
                delta,
                miter_limit,
                -n,
                out.data());
    }

    Ring res;

    for (int i = 0; i < n; ++i)
        res.push_back({out[2 * i], out[2 * i + 1]});

    return res;
}

// Offset every part's outer ring outward (and holes inward) for clearance — Python: offset_geo().
inline nest_geo offset_geo(const nest_geo& geo, double clearance) {
    nest_geo g;

    for (size_t i = 0; i < geo.parts.size(); ++i) {
        std::vector<Ring> holes;

        for (const std::vector<Point>& h : geo.parts[i].holes)
            if (Ring r = offset_polygon(h, -clearance); !r.empty())
                holes.push_back(std::move(r));

        g.add_part(
            offset_polygon(geo.parts[i].outer, clearance),
            holes,
            geo.quantities[i],
            i < geo.attrs.size() ? geo.attrs[i] : std::vector<Ring>{},
            geo.limit(i)
        );
    }

    return g;
}

// Shrink every sheet inward for clearance — Python: offset_sheets().
inline nest_sheets offset_sheets(const nest_sheets& sheets, double clearance) {
    nest_sheets s;

    for (const Polygon& it : sheets.items) {
        std::vector<Ring> holes;

        for (const std::vector<Point>& h : it.holes)
            holes.push_back(offset_polygon(h, clearance));

        s.add_sheet(offset_polygon(it.outer, -clearance), holes);
    }

    return s;
}

// ---- text: single-stroke engraving polylines — Python: text_to_polylines() ----------------------
// font: 0 = regular, 1 = bold. spacing <0 => 0.1 em default. Returns one Ring per stroke.
inline std::vector<Ring> text_to_polylines(
    const std::string& text,
    double height = 1.0,
    int font = 0,
    double spacing = -1.0
) {
    using namespace detail;
    auto fn = nfp_sym<nfp_text_fn>("nfp_text_to_polylines");
    int total = 0;
    int nstrokes =
        fn(text.c_str(),
            height,
            font,
            spacing,
            0,
            nullptr,
            0,
            nullptr,
            &total);
    std::vector<int> vc(nstrokes);
    std::vector<double> xy(total * 2);
    fn(text.c_str(),
        height,
        font,
        spacing,
        nstrokes,
        vc.data(),
        total,
        xy.data(),
        &total);
    std::vector<Ring> strokes;
    int k = 0;

    for (int s = 0; s < nstrokes; ++s) {
        Ring r;

        for (int j = 0; j < vc[s]; ++j, ++k)
            r.push_back({xy[2 * k], xy[2 * k + 1]});

        strokes.push_back(std::move(r));
    }

    return strokes;
}

// ---- live: run the NFP engine on a background thread, poll the evolving best layout -------------
// Python: opennest(...).start(geo, sheets) -> handle, then animate(handle, ...).
class live_handle {
public:
    // Built by opennest_nfp::start(); `run` performs the (blocking) native solve.
    live_handle(const nest_geo* g, int instances, std::function<void()> run)
        : geo_(g), instances_(instances), worker_([this, run] {
              run();
              done_.store(true);
          }) {
    }

    live_handle(const live_handle&) = delete;
    live_handle& operator=(const live_handle&) = delete;

    ~live_handle() {
        join();
    }

    long long progress() const {
        return detail::nfp_sym<detail::nfp_progress_fn>("nfp_progress")();
    }

    double fitness() const {
        return detail::nfp_sym<detail::nfp_fitness_fn>("nfp_fitness")();
    }

    bool running() const {
        return !done_.load();
    }

    void cancel() {
        detail::nfp_sym<detail::nfp_cancel_fn>("nfp_cancel")();
    }

    void join() {
        if (worker_.joinable())
            worker_.join();
    }

    // Snapshot the current best layout into a nest_result (placed instances so far).
    nest_result poll() const {
        std::vector<double> tx(instances_);
        std::vector<double> ty(instances_);
        std::vector<double> ang(instances_);
        std::vector<int> sid(instances_, -1);
        std::vector<int> pidx(instances_);
        int ns = 0; // -1 = not placed yet
        detail::nfp_sym<detail::nfp_poll_fn>("nfp_poll_layout")(
            instances_,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            pidx.data(),
            &ns
        );
        nest_result r;
        r.geo = geo_;
        r.n_sheets = ns;
        const double deg2rad = 3.14159265358979323846 / 180.0;

        for (int i = 0; i < instances_; ++i)
            r.placements.push_back(
                {pidx[i],
                    sid[i],
                    tx[i],
                    ty[i],
                    ang[i] * deg2rad}
            );

        return r;
    }

private:
    const nest_geo* geo_;
    int instances_;
    std::atomic<bool> done_{false};
    std::thread worker_;
};

// opennest_nfp::start — launch the NFP solve on a background thread (Python: .start()).
inline std::unique_ptr<live_handle> opennest_nfp::start(
    const nest_geo& geo, const nest_sheets& sheets
) const {
    using namespace detail;
    std::shared_ptr<detail::FlatPolys> parts = std::make_shared<FlatPolys>();
    std::shared_ptr<std::vector<int>> qty = std::make_shared<std::vector<int>>();
    std::shared_ptr<std::vector<int>> limits = std::make_shared<std::vector<int>>();

    for (size_t i = 0; i < geo.parts.size(); ++i) {
        push_poly(*parts, geo.parts[i]);
        qty->push_back(geo.quantities[i]);
        limits->push_back(geo.limit(i));
    }

    std::shared_ptr<detail::FlatPolys> sh = std::make_shared<FlatPolys>();

    for (const Polygon& s : sheets.items)
        push_poly(*sh, s);

    const int sheet_count = (int)sheets.items.size();
    const int part_count = (int)geo.parts.size();
    int instances = 0;

    for (int q : *qty)
        instances += q;

    std::shared_ptr<detail::NfpParams> p = std::make_shared<NfpParams>();
    *p = NfpParams{};
    p->placementType = 1;
    p->rotations = rotations;
    p->mutationRate = 10;
    p->populationSize = 10;
    p->seed = seed;
    p->curveTolerance = curve_tolerance;
    p->clipperScale = clipper_scale;
    p->spacing = p->sheetSpacing = spacing;
    p->rotationLimit = 360.0;

    if (use_holes)
        p->useHoles = 1;
    else
        p->useHoles = 0;

    p->mode = mode;
    p->generations = generations;
    p->numSeeds = 4;
    p->useParallel = 1;

    if (try_all_rotations)
        p->tryAllRotations = 1;
    else
        p->tryAllRotations = 0;

    if (exact_nfp)
        p->exactNfp = 1;
    else
        p->exactNfp = 0;

    std::shared_ptr<std::vector<double>> out =
        std::make_shared<std::vector<double>>(); // scratch the native call writes into
    const int in_order = input_order;
    const bool fill = use_holes;

    return std::make_unique<live_handle>(&geo, instances, [=]() {
        std::vector<double> tx(instances);
        std::vector<double> ty(instances);
        std::vector<double> ang(instances);
        std::vector<int> sid(instances);
        std::vector<int> pidx(instances);
        int n_sheets = 0;
        double fitness = 0;
        nfp_sym<nfp_cancel_fn>("nfp_cancel_reset")();
        nfp_solve(
            in_order,
            fill,
            part_count,
            ip(parts->vcount),
            dp(parts->xy),
            qty->data(),
            ip(*limits),
            ip(parts->hole_count),
            ip(parts->hole_vcount),
            dp(parts->hole_xy),
            sheet_count,
            ip(sh->vcount),
            dp(sh->xy),
            ip(sh->hole_count),
            ip(sh->hole_vcount),
            dp(sh->hole_xy),
            p.get(),
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            pidx.data(),
            &n_sheets,
            &fitness
        );
        (void)out;
    });
}

// ---- nesting: one class for the three solvers — C#: Nesting -------------------------------------
namespace detail {

struct on_placement {
    double m00;
    double m01;
    double m10;
    double m11;
    double tx;
    double ty;
    double tz;
};

struct on_nest_options {
    int struct_size;
    int solver;
    int rotations;
    int order;
    int use_holes;
    int tidy;
    int exact_fit;
    int seed;
    int generations;
    int placement;
    int mutation;
    int population;
    int all_rotations;
    int rounds;
    int starts;
    int poles;
    int compact;
    int fit;
    int threads;
    int mirror;
    int layout_search;
    int restarts;
    double seconds;
    double spacing;
    double margin;
    int attempts;
    int sheet_order;
    double time_limit;
    int fewer_sheets;
    int reserved;
    int max_sheets;
    int edge_angles;
    int strip;
    int angle_count;
    const double* angles;
    int start_angles;
    double kerf;
};

struct on_message {
    int struct_size;
    int code;
    int number;
    int count;
    const char* text;
};

struct on_cut_ring {
    int struct_size;
    int part;
    int copy;
    int sheet;
    int hole;
    int points;
};

// A nesting job of the OpenNest core, see on_nest_create in on_core_capi.h.
class core_job {
public:
    core_job() : job_(nfp_sym<void* (*)()>("on_nest_create")()) {
    }

    ~core_job() {
        nfp_sym<void (*)(void*)>("on_nest_destroy")(job_);
    }

    core_job(const core_job&) = delete;
    core_job& operator=(const core_job&) = delete;

    template <class... Args>
    int call(const char* function, Args... args) const {
        const int code = nfp_sym<int (*)(void*, Args...)>(function)(job_, args...);

        if (code <= -2000000000)
            throw std::runtime_error(nfp_sym<const char* (*)(void*)>("on_nest_error")(job_));

        return code;
    }

    void stop() const {
        nfp_sym<void (*)(void*)>("on_nest_stop")(job_);
    }

private:
    void* job_;
};

} // namespace detail

// opennest is the solver of OpenNest1 and OpenNest2 in Grasshopper; nfp, for no-fit polygon, is its
// older name.
enum class solver {
    nfp,
    opennest = nfp,
    collision,
    constructive
};
enum class part_order {
    off = 0,
    loose = 1,
    strict = 2
};

// One copy of a part: x' = m00 px + m01 py + x,  y' = m10 px + m11 py + y. Sheet -1 = left out, it lies beside the sheets.
struct nested_part {
    int part = 0;
    int copy = 0;
    int sheet = -1;
    double m00 = 1;
    double m01 = 0;
    double m10 = 0;
    double m11 = 1;
    double x = 0;
    double y = 0;

    // Radians, counter-clockwise, after the part was turned over (x to -x) when mirrored.
    double angle() const {
        return std::atan2(-m01, m11);
    }

    bool mirrored() const {
        return m00 * m11 - m01 * m10 < 0;
    }

    // The part, or anything drawn on it, where the copy lies.
    Ring apply(const Ring& ring) const {
        Ring out;
        out.reserve(ring.size());

        for (const Point& p : ring)
            out.push_back({m00 * p.x + m01 * p.y + x, m10 * p.x + m11 * p.y + y});

        return out;
    }
};

namespace detail {
struct on_finding {
    int struct_size;
    int kind;
    int level;
    int part;
    int copy;
    int other_part;
    int other_copy;
    int sheet;
    int ring;
    int edge;
    int count;
    int placed;
    double x;
    double y;
    double amount;
    const char* text;
};
} // namespace detail

enum class finding_kind {
    too_near =
        1,     // two copies overlap or are closer than the kerf. amount: the gap, below 0 = overlap
    slant = 2, // the leaning tool of a slanted part cuts into a neighbour. amount: how deep
    reach = 3, // a stretch of an edge the tool cannot reach. amount: its length
    // material stays in sharp inside corners or on twisted edges, one for each part. amount: the
    // largest
    corner = 4,
    sheet = 5,   // over the edge or a hole of the sheet. amount: how far
    grain = 6,   // against the grain. amount: degrees
    twice = 7,   // the kerf is set twice, or not at all (level 2)
    mark = 8,    // an engraving outside its part. amount: length
    left_out = 9 // copies on no sheet. amount: how many
};

struct finding {
    finding_kind kind = finding_kind::too_near;
    int level = 1; // 1 = has to be changed, 2 = to be looked at
    int part = -1; // -1 = none; copy -1 = every copy
    int copy = -1;
    int other_part = -1;
    int other_copy = -1;
    int sheet = -1;
    int ring = -1;
    int edge = -1;
    int count = 1; // corner: number of places, the largest one is given
    // `at` is on the sheet, for every copy on that of the first one; false: in the drawing
    bool placed = true;
    Point at;
    double amount = 0;
    std::string text;
};

struct polygon {
    std::string name; // of its object in the file, may be empty
    Ring outline;
    std::vector<Ring> holes;
};

// A nest before it is cut: what would go wrong, in plain words. nesting_result::check fills one
// with a nest. Geometry only: speed, clamps, tabs and the limits of a machine are not in it. No
// finding never means that all is fine, so show summary() too.
class check_cuts {
public:
    static constexpr int LEFT_OUT =
        -1; // for the sheet of place(): on none; the one around the copy
    static constexpr int FIND = -2;

    // kerf: full width of the cut, 0 = not known, then everything about the tool is left out.
    // tolerance: how far the points may be from the true curves, 0 = exact. first_number: of parts,
    // copies, sheets and edges in the sentences.
    explicit check_cuts(double kerf, double tolerance = 0, int first_number = 0)
        : check_(
              detail::nfp_sym<void* (*)(double, double, int)>("on_check_create")(
                  kerf, tolerance, first_number
              ),
              detail::nfp_sym<void (*)(void*)>("on_check_destroy")
          ) {
        if (!check_)
            throw std::invalid_argument("first_number is 0 or 1");
    }

    // The outline first, then the holes. Both return the number.
    int add_sheet(const std::vector<Ring>& rings, double grain = 0) {
        const lines_of l(rings, true);
        return call(
            "on_check_add_sheet",
            l.count(),
            l.sizes.data(),
            l.xy.data(),
            grain
        );
    }

    // The part as drawn. copies: how many are wanted, 0 = as many as place() gets.
    int add_part(const std::vector<Ring>& rings, int copies = 0) {
        const lines_of l(rings, true);
        points_.push_back(l.sizes);

        return call(
            "on_check_add_part",
            l.count(),
            l.sizes.data(),
            l.xy.data(),
            copies
        );
    }

    void name(int part, const std::string& text) {
        call("on_check_part_name", part, text.c_str());
    }

    void grain(int part, double degrees, bool not_opposite = false) {
        call(
            "on_check_part_grain",
            part,
            degrees, (int)not_opposite
        );
    }

    void marks(int part, const std::vector<Ring>& engravings) {
        const lines_of l(engravings, false);
        call(
            "on_check_part_marks",
            part,
            l.count(),
            l.sizes.data(),
            l.xy.data()
        );
    }

    // Slanted edges: the rings of add_part are the lower face, these are the same points on the
    // upper face.
    void above(int part, const std::vector<Ring>& rings, double thickness) {
        const lines_of l(rings, true);

        if (l.sizes != points_.at((size_t)part))
            throw std::invalid_argument(
                "The upper outlines need the same number of points as the lower ones."
            );

        call(
            "on_check_part_above",
            part,
            l.xy.data(),
            thickness
        );
    }

    // The same for a part that was nested with the room of its tool_path: both faces of the plate
    // take the place of its rings.
    void faces(
        int part,
        const polygon& below,
        const polygon& above,
        double thickness
    ) {
        std::vector<Ring> rings = {below.outline};
        rings.insert(rings.end(), below.holes.begin(), below.holes.end());
        std::vector<Ring> upper = {above.outline};
        upper.insert(upper.end(), above.holes.begin(), above.holes.end());
        const lines_of l(rings, true);
        const lines_of u(upper, true);

        if (l.sizes != u.sizes)
            throw std::invalid_argument("Both faces need the same number of points.");

        points_.at((size_t)part) = l.sizes;
        call(
            "on_check_part_faces",
            part,
            l.count(),
            l.sizes.data(),
            l.xy.data(),
            u.xy.data(),
            thickness
        );
    }

    void place(const nested_part& p) {
        const detail::on_placement at{p.m00,
            p.m01,
            p.m10,
            p.m11,
            p.x,
            p.y,
            0};
        call(
            "on_check_place",
            p.part,
            p.sheet,
            &at
        );
    }

    // Lines that will be cut, where they lie: tells when the kerf is in them twice. A closed line
    // ends with its first point.
    void lines(const std::vector<Ring>& cuts) {
        const lines_of l(cuts, false);
        call(
            "on_check_lines",
            l.count(),
            l.sizes.data(),
            l.xy.data()
        );
    }

    std::vector<finding> run() {
        std::vector<finding> out((size_t)call("on_check_run"));

        for (size_t i = 0; i < out.size(); ++i) {
            detail::on_finding f{};
            f.struct_size = (int)sizeof f;
            call("on_check_finding", (int)i, &f);
            out[i] = {(finding_kind)f.kind,
                f.level,
                f.part,
                f.copy,
                f.other_part,
                f.other_copy,
                f.sheet,
                f.ring,
                f.edge,
                f.count,
                f.placed != 0, {f.x, f.y},
                f.amount,
                f.text};
        }

        return out;
    }

    // After run(): where nothing was found, and what was not looked at and why.
    std::string summary() const {
        return detail::nfp_sym<const char* (*)(void*)>("on_check_summary")(check_.get());
    }

private:
    struct lines_of {
        std::vector<int> sizes;
        std::vector<double> xy;

        lines_of(const std::vector<Ring>& rings, bool open) {
            for (const Ring& r : rings) {
                const size_t n = r.size() - (open && r.size() > 3 && r.front().x == r.back().x &&
                                                r.front().y == r.back().y);
                sizes.push_back((int)n);

                for (size_t i = 0; i < n; ++i) {
                    xy.push_back(r[i].x);
                    xy.push_back(r[i].y);
                }
            }
        }

        int count() const {
            return (int)sizes.size();
        }
    };

    template <class... Args>
    int call(const char* function, Args... args) const {
        const int code = detail::nfp_sym<int (*)(void*, Args...)>(function)(check_.get(), args...);

        if (code <= -2000000000)
            throw std::invalid_argument(
                detail::nfp_sym<const char* (*)(void*)>("on_check_error")(check_.get())
            );

        return code;
    }

    std::unique_ptr<void, void (*)(void*)> check_;
    std::vector<std::vector<int>> points_; // per part and ring
};

struct nesting_result {
    std::vector<nested_part> parts; // one per copy, part after part
    int overlaps = 0; // pairs of parts that still overlap. Only collision can leave some
    // Outline and holes of every sheet: those that were added, then the copies in use of the ones
    // without a number.
    std::vector<std::vector<Ring>> sheets;
    // Numbers of the sheets that hold no part because they are too small for the margin, or have a
    // hole that cannot be grown by it.
    std::vector<int> not_used;

    // With a kerf the path of the tool, one entry per outline and hole of every placed part, with
    // the part on its left: half the kerf outside the outlines and inside the holes. Otherwise
    // empty.
    struct cut {
        int part = 0;
        int copy = 0;
        int sheet = 0;
        bool hole = false;
        Ring path;
    };

    std::vector<cut> cuts;
    // What a user should know, one sentence each: sheets that are not used, parts left out, a
    // spacing raised to the kerf, holes and notches that are too narrow for it.
    std::vector<std::string> messages;

    // The parts as they were drawn, the grain of every sheet and the kerf of the nest: for check().
    struct drawn_part {
        std::vector<Ring> rings;
        int copies = 1;
        double grain = std::nan("");
        bool not_opposite = false;
    };

    std::vector<drawn_part> drawn;
    std::vector<double> sheet_grains;
    double kerf = 0;

    // What would go wrong when this nest is cut: call run() of it, after adding what a nest does
    // not know (marks, above, name, lines). width: the kerf, when it was not set for the nest; -1 =
    // that of the nest.
    check_cuts check(double width = -1, int first_number = 0) const {
        check_cuts out(width < 0 ? kerf : width, 0, first_number);

        for (size_t s = 0; s < sheets.size(); ++s)
            out.add_sheet(sheets[s], sheet_grains[s]);

        for (const drawn_part& p : drawn) {
            const int number = out.add_part(p.rings, p.copies);

            if (!std::isnan(p.grain))
                out.grain(number, p.grain, p.not_opposite);
        }

        for (const nested_part& p : parts)
            out.place(p);

        return out;
    }

    int placed() const {
        return (int)std::count_if(parts.begin(), parts.end(), [](const nested_part& p) {
            return p.sheet >= 0;
        });
    }

    int sheets_used() const {
        std::vector<int> on;

        for (const nested_part& p : parts)
            if (p.sheet >= 0)
                on.push_back(p.sheet);

        std::sort(on.begin(), on.end());

        return (int)(std::unique(on.begin(), on.end()) - on.begin());
    }
};

// solve() blocks; stop() may come from another thread. Every solver runs one nest at a time in a
// process.
class nesting {
public:
    double spacing = 0; // between parts
    // To the edge and the holes of a sheet, -1 = as spacing. A sheet that is too small for it
    // is not used, see nesting_result::not_used.
    double margin = -1;
    // Full width of the cut. The spacing is at least the kerf and the margin at least half of it,
    // and nesting_result::cuts is the path of the tool. 0 = no room for the cut.
    double kerf = 0;
    // 0 = any angle the solver finds. Above 0 a limit, in steps of a full turn: 4 = quarter turns,
    // 2 = along the grain, 1 = not turned. A part that fits at none of the given steps is left out.
    // add_part can set another number for a part.
    int rotations = 0;
    // loose: the parts in the order they were added, gaps on earlier sheets may still be filled.
    // strict: no part goes back to an earlier sheet. Not with collision.
    part_order order = part_order::off;
    bool use_holes =
        true; // small parts may lie in holes of others; loose parts are put where they touch most
    bool tidy = true;
    int seed = 1;
    int generations = 10; // nfp
    int rounds = 4000;    // collision, below 500 = a quick look
    double seconds = 0;   // constructive, 0 = 10, at least 1; above 0 a limit for fewer_sheets too
    int threads = 2;      // constructive
    bool mirror = false;  // constructive: parts may be turned over
    // collision, constructive: also try the search of nfp when parts or sheets are left over
    bool exact_fit = true;
    int placement =
        1; // nfp: 0 smallest rectangle, 1 towards one side, 2 smallest convex hull, 3 bottom left
    int mutation = 10; // nfp: percent, layouts per generation
    int population = 10;
    bool all_rotations = true; // nfp: several angles are compared at every placement
    // nfp: complete searches from different orders of the parts, the best layout is kept. 0 = 3,
    // and 1 for more than 1000 copies
    int attempts = 0;
    double time_limit = 0; // nfp: seconds for all attempts, 0 = none
    // Few parts per sheet (up to about 13, equal sheets): after the solve, search which parts share
    // a sheet, then move all parts at once onto one sheet fewer: typically 40 seconds more, at most
    // about two minutes. It turns parts to any angle when rotations is 0, and gains most then
    bool fewer_sheets = true;
    // nfp: the largest sheets first are tried as well. false: in the order they were added
    bool any_sheet_order = false;
    int max_sheets = 0; // the first ones that can be used, 0 = all
    bool edge_angles =
        false;      // nfp, constructive: parts also turn to the directions of their own edges
    int starts = 1; // collision: runs with other seeds; inscribed circles per part, 0 = 48
    int poles = 0;
    int compact = 1; // collision: 0 off, 1 down and left, 2 in several directions
    int fit = 0; // collision: 0 fewest sheets, 1 one sheet, 2 all sheets at once, 3 group and fill
    bool layout_search = true; // constructive: most of the time goes into improving whole layouts
    int restarts =
        0; // constructive: 0 = until the seconds are over; N = so many constructions, no time limit
    std::vector<double>
        angles; // constructive: the only angles, in degrees, in place of `rotations`
    int strip =
        0; // constructive: one long sheet of which only the used length counts, 1 = in x, 2 = in y

    // Holes stay empty. Returns the number of the first copy.
    // copies: as many as you have, all in the same place. 0 = as many as the parts need: the first
    // where it is drawn, the others to the right of everything. They are numbered after all sheets
    // that were added, see nesting_result::sheets.
    int add_sheet(const Ring& outline, const std::vector<Ring>& holes = {}, int copies = 0) {
        if (copies < 0)
            throw std::invalid_argument("copies must not be negative");

        const int first = sheet_count_;
        sheets_.push_back({rings(outline, holes), copies, 0});
        sheet_count_ += (std::max)(1, copies);

        return first;
    }

    // rotations: 0 = as `rotations` above. Returns the number of the part.
    int add_part(
        const Ring& outline,
        const std::vector<Ring>& holes = {},
        int copies = 1,
        int limit = 0
    ) {
        if (copies < 1)
            throw std::invalid_argument("copies must be at least 1");

        parts_.push_back(
            {rings(outline, holes),
                copies,
                limit,
                std::nan(""),
                false}
        );

        return (int)parts_.size() - 1;
    }

    // Direction of the grain of a part in the drawing, in degrees from X, counter-clockwise: the
    // part lies with it along the grain of the sheet, and `rotations` does not count for it, only
    // its own number does. not_opposite: the grain points the same way on every part, for patterns
    // with a top and a bottom; otherwise parts may also be turned by 180 degrees.
    void grain(int part, double degrees, bool not_opposite = false) {
        parts_.at((size_t)part).grain = degrees;
        parts_[(size_t)part].one_way = not_opposite;
    }

    // The same of a sheet, by the number add_sheet returned; it counts for all its copies. 0 =
    // along X, as long as nothing is given. Sheets of one nest may differ by 90 degrees only.
    void sheet_grain(int number, double degrees) {
        int first = 0;

        for (sheet& s : sheets_) {
            if (first == number) {
                s.grain = degrees;
                return;
            }

            first += (std::max)(1, s.copies);
        }

        throw std::out_of_range("There is no such sheet.");
    }

    // Ends the running solve soon; it returns the best layout so far.
    void stop() {
        const std::lock_guard<std::mutex> lock(mutex_);

        if (job_)
            job_->stop();
    }

    nesting_result solve(solver engine) {
        using namespace detail;

        if (sheets_.empty() || parts_.empty())
            throw std::invalid_argument("Add sheets and parts first.");

        if (nfp_sym<int (*)()>("on_core_version")() < 27)
            throw std::runtime_error("The library nfp_nest is older than this header.");

        core_job job;
        const running now(*this, job);
        std::vector<int> sizes;
        std::vector<double> xyz;

        for (const sheet& s : sheets_) {
            flat(s.rings, sizes, xyz);
            const int first = job.call(
                "on_nest_add_sheet_drawn",
                0, (int)sizes.size(), (const int*)sizes.data(), (const double*)xyz.data(),
                s.copies
            );

            for (int c = 0; s.grain != 0 && c < (std::max)(1, s.copies); ++c)
                job.call("on_nest_sheet_grain", first + c, s.grain);
        }

        for (size_t p = 0; p < parts_.size(); ++p) {
            flat(parts_[p].rings, sizes, xyz);
            job.call(
                "on_nest_add_part_drawn",
                0, (int)sizes.size(), (const int*)sizes.data(), (const double*)xyz.data(),
                parts_[p].copies,
                parts_[p].limit, (int)p
            );

            if (!std::isnan(parts_[p].grain))
                job.call(
                    "on_nest_part_grain", (int)p,
                    parts_[p].grain, (int)parts_[p].one_way
                );
        }

        on_nest_options o{};
        o.struct_size = (int)sizeof o;
        o.solver = (int)engine;
        o.rotations = rotations;
        o.order = (int)order;
        o.use_holes = use_holes;
        o.tidy = tidy;
        o.exact_fit = exact_fit;
        o.seed = seed;
        o.generations = generations;
        o.placement = placement;
        o.mutation = mutation;
        o.population = population;
        o.all_rotations = all_rotations;
        o.rounds = rounds;
        o.starts = starts;
        o.poles = poles;
        o.compact = compact;
        o.fit = fit;
        o.threads = threads;
        o.mirror = mirror;
        o.layout_search = layout_search;
        o.restarts = restarts;
        o.seconds = seconds;
        o.spacing = spacing;
        o.margin = margin;
        o.attempts = attempts;
        o.sheet_order = any_sheet_order;
        o.time_limit = time_limit;
        o.fewer_sheets = fewer_sheets;
        o.max_sheets = max_sheets;
        o.edge_angles = edge_angles;
        o.strip = strip;
        o.angle_count = (int)angles.size();
        o.angles = angles.data();
        o.kerf = kerf;
        job.call("on_nest_solve", (const on_nest_options*)&o);

        return read(job);
    }

private:
    struct shape {
        std::vector<Ring> rings;
        int copies;
        int limit;
        double grain;
        bool one_way;
    };

    std::vector<shape> parts_;

    struct sheet {
        std::vector<Ring> rings;
        int copies;
        double grain;
    };

    std::vector<sheet> sheets_;
    int sheet_count_ = 0;
    std::mutex mutex_;
    const detail::core_job* job_ = nullptr; // of the running solve, for stop()

    struct running {
        running(nesting& of, const detail::core_job& job) : nest(of) {
            set(&job);
        }

        ~running() {
            set(nullptr);
        }

        void set(const detail::core_job* job) {
            const std::lock_guard<std::mutex> lock(nest.mutex_);
            nest.job_ = job;
        }

        nesting& nest;
    };

    nesting_result read(const detail::core_job& job) const {
        int count = 0;
        int total[3] = {};

        for (const shape& p : parts_)
            count += p.copies;

        std::vector<int> part(count);
        std::vector<int> copy(count);
        std::vector<int> on(count);
        std::vector<detail::on_placement> at(count);
        job.call(
            "on_nest_result_drawn",
            count,
            part.data(),
            copy.data(),
            on.data(),
            at.data()
        );
        nesting_result out;
        job.call("on_nest_verdict", &out.overlaps, (int*)nullptr);

        for (int i = 0; i < count; ++i) {
            nested_part p;
            p.part = part[i];
            p.copy = copy[i];
            p.sheet = on[i];
            p.m00 = at[i].m00;
            p.m01 = at[i].m01;
            p.m10 = at[i].m10;
            p.m11 = at[i].m11;
            p.x = at[i].tx;
            p.y = at[i].ty;
            out.parts.push_back(p);
        }

        job.call(
            "on_nest_sheets_drawn", (int*)total, (int*)nullptr, (int*)nullptr, (double*)nullptr,
            (int*)nullptr
        );
        std::vector<int> rings(total[0]);
        std::vector<int> sizes(total[1]);
        std::vector<int> problem(total[0]);
        std::vector<double> xyz(3 * total[2]);
        job.call(
            "on_nest_sheets_drawn", (int*)total,
            rings.data(),
            sizes.data(),
            xyz.data(),
            problem.data()
        );
        const int* size = sizes.data();
        const double* p = xyz.data();

        for (int s = 0; s < total[0]; ++s) {
            if (problem[s])
                out.not_used.push_back(s);

            out.sheets.emplace_back(rings[s]);

            for (Ring& r : out.sheets.back())
                for (int n = *size++; n > 0; --n, p += 3)
                    r.push_back({p[0], p[1]});
        }

        out.kerf = kerf;

        for (const shape& s : parts_)
            out.drawn.push_back(
                {s.rings,
                    s.copies,
                    s.grain,
                    s.one_way}
            );

        out.sheet_grains.resize(out.sheets.size());
        job.call("on_nest_sheets_grain", (int)out.sheets.size(), out.sheet_grains.data());
        detail::on_message told{(int)sizeof(detail::on_message),
            0,
            0,
            0,
            nullptr};

        for (int i = 0; i < job.call(
                                "on_nest_message",
                                i,
                                &told
                            );
            ++i)
            out.messages.push_back(told.text);

        if (kerf > 0) {
            int size_of[2] = {};
            job.call(
                "on_nest_cuts", (int*)size_of, (detail::on_cut_ring*)nullptr, (double*)nullptr
            );
            std::vector<detail::on_cut_ring> lines((size_t)(std::max)(1, size_of[0]));
            std::vector<double> points(3 * (size_t)size_of[1]);
            lines[0].struct_size = (int)sizeof(detail::on_cut_ring);
            job.call(
                "on_nest_cuts", (int*)size_of,
                lines.data(),
                points.data()
            );
            const double* q = points.data();

            for (int k = 0; k < size_of[0]; ++k) {
                const detail::on_cut_ring& l = lines[(size_t)k];
                nesting_result::cut c;
                c.part = l.part;
                c.copy = l.copy;
                c.sheet = l.sheet;
                c.hole = l.hole != 0;

                for (int i = 0; i < l.points; ++i, q += 3)
                    c.path.push_back({q[0], q[1]});

                out.cuts.push_back(std::move(c));
            }
        }

        return out;
    }

    // Without a closing point.
    static std::vector<Ring> rings(const Ring& outline, const std::vector<Ring>& holes) {
        std::vector<Ring> all{outline};
        all.insert(all.end(), holes.begin(), holes.end());

        for (Ring& r : all) {
            if (r.size() >= 2 && r.front().x == r.back().x && r.front().y == r.back().y)
                r.pop_back();

            if (r.size() < 3)
                throw std::invalid_argument("An outline needs at least three points.");
        }

        return all;
    }

    static void flat(
        const std::vector<Ring>& all, std::vector<int>& sizes, std::vector<double>& xyz
    ) {
        sizes.clear();
        xyz.clear();

        for (const Ring& r : all) {
            sizes.push_back((int)r.size());

            for (const Point& p : r)
                xyz.insert(xyz.end(), {p.x, p.y, 0.0});
        }
    }
};

// Outlines with holes from an OBJ, PLY or JSON file, for add_sheet and add_part. path: UTF-8. Flat
// objects keep their place, solids are laid on their largest flat side. tolerance: a length, 0 =
// 1/100000 of the size of the file. Throws std::runtime_error with the reason.
inline std::vector<polygon> read_polygons(const std::string& path, double tolerance = 0) {
    using namespace detail;
    struct handle;
    const std::unique_ptr<handle, void (*)(handle*)> file(
        nfp_sym<handle* (*)(const char*, double)>("on_polygons_read")(path.c_str(), tolerance),
        nfp_sym<void (*)(handle*)>("on_polygons_destroy")
    );
    const std::string error =
        nfp_sym<const char* (*)(const handle*)>("on_polygons_error")(file.get());

    if (!error.empty())
        throw std::runtime_error(error);

    int counts[3] = {};
    nfp_sym<int (*)(const handle*, int*)>("on_polygons_counts")(file.get(), counts);
    std::vector<int> ring_counts((size_t)counts[0]);
    std::vector<int> ring_sizes((size_t)counts[1]);
    std::vector<double> xy(2 * (size_t)counts[2]);
    nfp_sym<int (*)(
        const handle*,
        int*,
        int*,
        double*
    )>("on_polygons_get")(
        file.get(),
        ring_counts.data(),
        ring_sizes.data(),
        xy.data()
    );
    const auto name = nfp_sym<const char* (*)(const handle*, int)>("on_polygons_name");
    std::vector<polygon> out;
    size_t ring = 0;
    size_t at = 0;

    for (int i = 0; i < counts[0]; ++i) {
        std::vector<Ring> rings((size_t)ring_counts[(size_t)i]);

        for (Ring& r : rings)
            for (int k = ring_sizes[ring++]; k > 0; --k, at += 2)
                r.push_back({xy[at], xy[at + 1]});

        out.push_back({name(file.get(), i), rings.front(), {rings.begin() + 1, rings.end()}});
    }

    return out;
}

// Where a round tool stands: the middle of its flat end, and the unit vector towards the holder.
struct tool_pose {
    double x, y, z;
    double ax, ay, az;
};

struct tool_move {
    int ring = 0;        // of the plate, 0 = the outline
    bool joined = false; // starts where the move before it ends
    std::vector<tool_pose> poses;
};

// The way of a leaning tool around a flat plate with slanted edges, for a machine with five axes.
// Geometry only: no feeds, entries, tabs or limits of a machine.
class tool_path {
public:
    // Both faces seen from above, the lower one on z = 0. Point i below and point i above are the
    // ends of one corner line. through: so far below the sheet the highest point of the flat end
    // of the tool is. tolerance: 0 = a thousandth of the diameter. Throws std::invalid_argument
    // with the reason.
    tool_path(
        const polygon& below,
        const polygon& above,
        double thickness,
        double diameter,
        double through = 0,
        double tolerance = 0
    ) {
        std::vector<int> sizes;
        std::vector<int> sizes_above;
        const std::vector<double> xy = flat(below, sizes);
        const std::vector<double> xy_above = flat(above, sizes_above);

        if (sizes != sizes_above)
            throw std::invalid_argument("Both faces need the same number of points.");

        path_ = std::shared_ptr<void>(
            detail::nfp_sym<void* (*)(
                int,
                const int*,
                const double*,
                const double*,
                double,
                double,
                double,
                double
            )>("on_tool_path_create")(
                (int)sizes.size(),
                sizes.data(),
                xy.data(),
                xy_above.data(),
                thickness,
                diameter,
                through,
                tolerance
            ),
            detail::nfp_sym<void (*)(void*)>("on_tool_path_destroy")
        );
        const std::string error =
            detail::nfp_sym<const char* (*)(const void*)>("on_tool_path_error")(path_.get());

        if (!error.empty())
            throw std::invalid_argument(error);

        detail::nfp_sym<int (*)(const void*, int*)>("on_tool_path_counts")(path_.get(), counts_);
    }

    // What to nest in place of the plate, with a spacing and a margin of one diameter: the plate
    // seen from above, larger where the leaning tool goes further away from it.
    polygon room() const {
        std::vector<int> sizes((size_t)counts_[2]);
        std::vector<double> xy(2 * (size_t)counts_[3]);
        detail::nfp_sym<int (*)(const void*, int*, double*)>("on_tool_path_room")(
            path_.get(), sizes.data(), xy.data()
        );
        std::vector<Ring> rings;
        size_t at = 0;

        for (int size : sizes) {
            rings.emplace_back();

            for (int i = 0; i < size; ++i, at += 2)
                rings.back().push_back({xy[at], xy[at + 1]});
        }

        return {"", rings.front(), {rings.begin() + 1, rings.end()}};
    }

    // The openings first, the plate on the left of the tool. Where this copy lies on its sheet;
    // nested_part() = as drawn.
    std::vector<tool_move> moves(const nested_part& p) const {
        const detail::on_placement at{p.m00,
            p.m01,
            p.m10,
            p.m11,
            p.x,
            p.y,
            0};
        std::vector<int> rings((size_t)counts_[0]);
        std::vector<int> joined(rings.size());
        std::vector<int> sizes(rings.size());
        std::vector<tool_pose> poses((size_t)counts_[1]);
        detail::nfp_sym<int (*)(
            const void*,
            const detail::on_placement*,
            int*,
            int*,
            int*,
            tool_pose*
        )>("on_tool_path_moves")(
            path_.get(),
            &at,
            rings.data(),
            joined.data(),
            sizes.data(),
            poses.data()
        );
        std::vector<tool_move> out;
        std::vector<tool_pose>::const_iterator from = poses.begin();

        for (size_t i = 0; i < rings.size(); ++i) {
            out.push_back({rings[i], joined[i] != 0, {from, from + sizes[i]}});
            from += sizes[i];
        }

        return out;
    }

private:
    static std::vector<double> flat(const polygon& face, std::vector<int>& sizes) {
        std::vector<Ring> rings = {face.outline};
        rings.insert(rings.end(), face.holes.begin(), face.holes.end());
        std::vector<double> xy;

        for (const Ring& ring : rings) {
            sizes.push_back((int)ring.size());

            for (const Point& point : ring) {
                xy.push_back(point.x);
                xy.push_back(point.y);
            }
        }

        return xy;
    }

    std::shared_ptr<void> path_;
    int counts_[4] = {}; // moves, poses, rings and points of the room
};

} // namespace opennest
