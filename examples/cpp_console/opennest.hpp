#pragma once
// opennest.hpp — a small, header-only C++ API over the native OpenNest engines.
//
// It mirrors the compas_nest Python binding: build a `nest_geo` of parts and a `nest_sheets`, call an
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
// `nesting` further below is the class Nesting of C#: one class for all three solvers with the same options, defaults and
// layouts. It keeps the spacing with every solver, takes sheets of any outline, and has OpenNestConstructive:
//
//   nesting nest;
//   nest.spacing = 2;
//   nest.add_sheet({{0,0},{1000,0},{1000,500},{0,500}});       // as many as needed; a number is a limit
//   nest.add_part({{0,0},{90,0},{0,60}}, {}, 20);
//   nesting_result r = nest.solve(solver::constructive);         // or solver::nfp, solver::collision
//
// The native engine libraries (nfp_nest, nest_physics, nest_constructive) are loaded at RUNTIME and must sit next to the
// executable (the CMake superbuild copies them there) — there is no link step.
//
// `placement.angle` is normalized to RADIANS for BOTH engines (the underlying C ABI returns degrees for
// NFP and radians for physics; this header hides that difference). See docs/api/cpp.md for the raw ABI.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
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

struct Point { double x = 0, y = 0; };
using Ring = std::vector<Point>;                  // a ring as a list of points (not closed)
struct Polygon { Ring outer; std::vector<Ring> holes; };

// ---- input: parts & sheets -----------------------------------------------------------------------
class nest_geo {
public:
    // outline = outer ring; holes = interior rings; copies = how many of this part to nest;
    // attributes = extra geometry (rings/polylines) carried with the part and transformed to the
    // placed pose (Python: add_part(..., attributes=[...])). A point is just a 1-vertex ring.
    // rotations = angles this part may use: 0 = the setting of the solver, 1 = not turned, 2 = 0 and 180 degrees,
    // N = steps of 360 / N degrees.
    void add_part(const Ring& outline, const std::vector<Ring>& holes = {}, int copies = 1,
                  const std::vector<Ring>& attributes = {}, int rotations = 0) {
        limits.resize(parts.size(), 0);
        limits.push_back(rotations < 0 ? 0 : rotations);
        parts.push_back({outline, holes});
        quantities.push_back(copies < 1 ? 1 : copies);
        attrs.push_back(attributes);
    }
    // A part without holes: add_part(outline, copies). Only for whole numbers, so add_part(outline, {}) keeps its meaning.
    template <class Count, class = std::enable_if_t<std::is_integral<Count>::value>>
    void add_part(const Ring& outline, Count copies) { add_part(outline, {}, (int)copies); }
    std::vector<Polygon>           parts;
    std::vector<int>               quantities;
    std::vector<std::vector<Ring>> attrs;       // per-part carried geometry (index-aligned with parts)
    std::vector<int>               limits;      // rotations of add_part; parts beyond its end have none
    int limit(size_t part) const { return part < limits.size() ? limits[part] : 0; }
};

class nest_sheets {
public:
    void add_sheet(const Ring& outline, const std::vector<Ring>& holes = {}) {
        items.push_back({outline, holes});
    }
    // A row of `count` identical W x H rectangular sheets, spaced by `gap`.
    static nest_sheets from_size(double w, double h, int count = 1, double gap = 0.0) {
        nest_sheets s;
        for (int i = 0; i < count; ++i) {
            double x = i * (w + gap);
            s.add_sheet({{x, 0}, {x + w, 0}, {x + w, h}, {x, h}});
        }
        return s;
    }
    std::vector<Polygon> items;
};

// ---- output --------------------------------------------------------------------------------------
struct Placement {
    int    part_index = -1;   // index of the source part in nest_geo.parts
    int    sheet_id   = -1;   // sheet it landed on (-1 = unplaced)
    double tx = 0, ty = 0;    // sheet-local translation
    double angle = 0;         // rotation in RADIANS
    bool placed() const { return sheet_id >= 0; }
};
struct PlacedPart  { int part_index; Polygon shape; std::vector<Ring> attributes; };  // already transformed
struct PlacedGroup { int sheet_id;   std::vector<PlacedPart> parts; };

class live_handle;   // background NFP solve (defined after the engines)

class nest_result {
public:
    std::vector<Placement> placements;
    int             n_sheets = 0;
    double          fitness  = 0.0;
    int             overlaps = 0;         // pairs of parts that overlap; only opennest_collision can leave some
    const nest_geo* geo      = nullptr;   // source parts, for placed_polylines()

    std::vector<Placement> placed() const {
        std::vector<Placement> out;
        for (const auto& p : placements) if (p.placed()) out.push_back(p);
        return out;
    }

    // Placed (transformed) outlines + holes, grouped per sheet — mirrors Python's placed_polylines().
    std::vector<PlacedGroup> placed_polylines() const {
        std::vector<PlacedGroup> groups;
        auto group_for = [&](int sid) -> PlacedGroup& {
            for (auto& g : groups) if (g.sheet_id == sid) return g;
            groups.push_back({sid, {}});
            return groups.back();
        };
        for (const auto& p : placements) {
            if (!p.placed() || !geo) continue;
            const Polygon& src = geo->parts[p.part_index];
            PlacedPart pp; pp.part_index = p.part_index;
            pp.shape.outer = xform(src.outer, p);
            for (const auto& h : src.holes) pp.shape.holes.push_back(xform(h, p));
            if (p.part_index < (int)geo->attrs.size())
                for (const auto& a : geo->attrs[p.part_index]) pp.attributes.push_back(xform(a, p));
            group_for(p.sheet_id).parts.push_back(std::move(pp));
        }
        return groups;
    }

private:
    static Ring xform(const Ring& r, const Placement& p) {
        Ring out; out.reserve(r.size());
        const double c = std::cos(p.angle), s = std::sin(p.angle);
        for (const auto& pt : r) out.push_back({pt.x * c - pt.y * s + p.tx, pt.x * s + pt.y * c + p.ty});
        return out;
    }
};

// ---- internals: C ABI structs, runtime loader, flattening ----------------------------------------
namespace detail {

struct NfpParams {
    int    placementType, rotations, mutationRate, populationSize, seed;
    double curveTolerance, clipperScale, spacing, sheetSpacing, rotationLimit;
    int    useHoles, exploreConcave, clipByHull, clipByRects, simplify,
           mode, generations, numSeeds, useParallel;
    double timeBudgetSecs;
    int    maxSheets, edgeSamples, compactionPasses, tryAllRotations, exactNfp,
           stagnationGens, exactVoids, smartRotations;
    double rotationTiltDeg;
};
struct NfpOptions { int structSize, inputOrder, simplifiedSearch, extendedSearch, skipHoles, tidy, blocks, thinOutlines, exactFit; };
struct NpParams {
    int       num_rotations;
    double    spacing, simplify_tolerance;
    int       seed;
    double    time_budget_secs;
    long long iter_budget;
    int       iter_mode, max_sheets, n_starts, part_holes_mode, pole_max, final_compact, fit_mode, n_threads;
};

using nfp_nest_fn = int (*)(int, const int*, const double*, const int*, const int* /*part_rotations*/,
                            const int*, const int*, const double*,
                            int, const int*, const double*, const int*, const int*, const double*,
                            const NfpParams*, double*, double*, double*, int*, int*, int*, double*);
using nfp_nest_ex_fn = int (*)(int, const int*, const double*, const int*, const int*,
                               const int*, const int*, const double*,
                               int, const int*, const double*, const int*, const int*, const double*,
                               const NfpParams*, const NfpOptions*,
                               double*, double*, double*, int*, int*, int*, double*);
using np_nest_fn  = int (*)(int, const int*, const double*, const int* /*part_rotations*/,
                            int, const int*, const double*,
                            const int*, const int*, const double*, const int*, const int*, const double*,
                            const NpParams*, double*, double*, double*, int*, int*);
using nfp_pack_fn = int (*)(int, const int*, const double*, const int*,
                            int, double, double, double, double*, double*, double*, int*);
using nfp_offset_fn = int (*)(int, const double*, double, double, int, double*);
using nfp_text_fn = int (*)(const char*, double, int, double, int, int*, int, double*, int*);
using nfp_progress_fn = long long (*)();
using nfp_fitness_fn  = double (*)();
using nfp_poll_fn   = int (*)(int, double*, double*, double*, int*, int*, int*);
using nfp_cancel_fn = void (*)();
using np_quality_fn = int (*)(int*, int*, int*, int*, int*);

inline void* load_symbol(const char* const* lib_names, const char* symbol) {
    for (const char* const* n = lib_names; *n; ++n) {
#if defined(_WIN32)
        if (HMODULE h = LoadLibraryA(*n)) {
            if (void* s = (void*)GetProcAddress(h, symbol)) return s;
        }
#else
        if (void* h = dlopen(*n, RTLD_NOW)) {
            if (void* s = dlsym(h, symbol)) return s;
        }
#endif
    }
    throw std::runtime_error(std::string("opennest: could not load symbol '") + symbol +
                             "' — is the engine library next to the executable?");
}

inline nfp_nest_fn nfp_nest() {
    static const char* names[] = {"nfp_nest.dll", "./nfp_nest.dylib", "nfp_nest.dylib",
                                  "./nfp_nest.so", "nfp_nest.so", nullptr};
    static auto fn = (nfp_nest_fn)load_symbol(names, "nfp_nest");
    return fn;
}
// nfp_nest, or nfp_nest_ex when the parts have to be placed in the order they were added or holes have to stay empty.
inline int nfp_solve(int input_order, bool use_holes, int pc, const int* pvc, const double* pxy, const int* pq, const int* prot,
                     const int* phc, const int* phvc, const double* phxy,
                     int sc, const int* svc, const double* sxy, const int* shc, const int* shvc, const double* shxy,
                     const NfpParams* p, double* tx, double* ty, double* ang, int* sid, int* pidx, int* ns, double* fit) {
    if (!input_order && use_holes)
        return nfp_nest()(pc, pvc, pxy, pq, prot, phc, phvc, phxy, sc, svc, sxy, shc, shvc, shxy,
                          p, tx, ty, ang, sid, pidx, ns, fit);
    static const char* names[] = {"nfp_nest.dll", "./nfp_nest.dylib", "nfp_nest.dylib",
                                  "./nfp_nest.so", "nfp_nest.so", nullptr};
    static auto fn = (nfp_nest_ex_fn)load_symbol(names, "nfp_nest_ex");
    NfpOptions o{}; o.structSize = (int)sizeof(NfpOptions); o.inputOrder = input_order; o.skipHoles = !use_holes;
    return fn(pc, pvc, pxy, pq, prot, phc, phvc, phxy, sc, svc, sxy, shc, shvc, shxy,
              p, &o, tx, ty, ang, sid, pidx, ns, fit);
}
inline np_nest_fn np_nest() {
    static const char* names[] = {"nest_physics.dll", "./nest_physics.dylib", "nest_physics.dylib",
                                  "./nest_physics.so", "nest_physics.so", nullptr};
    static auto fn = (np_nest_fn)load_symbol(names, "np_nest");
    return fn;
}
inline const char* const* nfp_libs() {
    static const char* names[] = {"nfp_nest.dll", "./nfp_nest.dylib", "nfp_nest.dylib",
                                  "./nfp_nest.so", "nfp_nest.so", nullptr};
    return names;
}
template <class F> inline F nfp_sym(const char* s) { return (F)load_symbol(nfp_libs(), s); }
template <class F> inline F physics_sym(const char* s) {
    static const char* names[] = {"nest_physics.dll", "./nest_physics.dylib", "nest_physics.dylib",
                                  "./nest_physics.so", "nest_physics.so", nullptr};
    return (F)load_symbol(names, s);
}
template <class F> inline F constructive_sym(const char* s) {
    static const char* names[] = {"nest_constructive.dll", "./nest_constructive.dylib", "nest_constructive.dylib",
                                  "./nest_constructive.so", "nest_constructive.so", nullptr};
    return (F)load_symbol(names, s);
}

// Append one polygon set (parts or sheets) into the flat (counts, xy, hole-counts, ...) arrays.
struct FlatPolys {
    std::vector<int>    vcount;       // outer vertex count per polygon
    std::vector<double> xy;           // outer points, x,y,...
    std::vector<int>    hole_count;   // holes per polygon
    std::vector<int>    hole_vcount;  // vertex count per hole
    std::vector<double> hole_xy;      // hole points
};
inline void push_ring(std::vector<int>& vc, std::vector<double>& xy, const Ring& r) {
    vc.push_back((int)r.size());
    for (const auto& p : r) { xy.push_back(p.x); xy.push_back(p.y); }
}
inline void push_poly(FlatPolys& f, const Polygon& poly) {
    push_ring(f.vcount, f.xy, poly.outer);
    f.hole_count.push_back((int)poly.holes.size());
    for (const auto& h : poly.holes) push_ring(f.hole_vcount, f.hole_xy, h);
}
inline const int*    ip(const std::vector<int>& v)    { return v.empty() ? nullptr : v.data(); }
inline const double* dp(const std::vector<double>& v) { return v.empty() ? nullptr : v.data(); }

} // namespace detail

// ---- engines -------------------------------------------------------------------------------------

inline nest_geo    offset_geo(const nest_geo& geo, double clearance);
inline nest_sheets offset_sheets(const nest_sheets& sheets, double clearance);
namespace detail {
inline Point corner(const Ring& r) {
    Point c = r.at(0);
    for (const Point& p : r) c = {(std::min)(c.x, p.x), (std::min)(c.y, p.y)};
    return c;
}
// np_nest fills the bounding box of a sheet: what the outline leaves free of it becomes holes.
inline Polygon boxed(Polygon sheet) {
    const Ring& r = sheet.outer;
    if (r.size() == 4 && ((r[0].x == r[1].x && r[1].y == r[2].y && r[2].x == r[3].x && r[3].y == r[0].y) ||
                          (r[0].y == r[1].y && r[1].x == r[2].x && r[2].y == r[3].y && r[3].x == r[0].x))) return sheet;
    std::vector<double> xy, out;
    std::vector<int> counts;
    for (const Point& p : sheet.outer) { xy.push_back(p.x); xy.push_back(p.y); }
    int n = -4 * (int)sheet.outer.size();
    while (n < 0 && n > -2000000000) {                      // minus the room it needs
        counts.resize(-n); out.resize(-8 * (std::ptrdiff_t)n);
        n = nfp_sym<int (*)(int, const double*, int, int*, double*)>("on_frame_keepouts")((int)sheet.outer.size(), xy.data(), (int)counts.size(), counts.data(), out.data());
    }
    for (int i = 0; i < n; ++i) {
        Ring hole;
        for (int k = 0; k < counts[i]; ++k) hole.push_back({out[8 * i + 2 * k], out[8 * i + 2 * k + 1]});
        sheet.holes.push_back(std::move(hole));
    }
    return sheet;
}
} // namespace detail

// SUPERSEDED by the class nesting below, which has the options, defaults and layouts of the other interfaces.
// Physics / overlap-relaxation engine (Python: opennest_collision). Honors part copies by expanding them.
struct opennest_collision {
    int    iterations    = 2000;   // relaxation rounds (deterministic)
    int    num_rotations = 64;     // number of start angles; 1 = parts are not turned
    int    seed          = 100;
    double spacing       = 0.0;     // between parts and to the sheet edge
    int    n_starts      = 1;       // multi-start: keep the densest of N seeds
    int    pole_max      = 16;      // circles per part for the collision tests, 0 = 48
    int    final_compact = 2;       // 0 = off; 1 = down and left; 2 = in several directions
    int    fit_mode      = 0;       // 0 = fewest sheets; 1 = one sheet, max fill; 2 = all sheets at once; 3 = group and fill
    int    part_holes_mode = 0;     // 0 = leave them empty; 1 = fill them after the nest; 2 = before it
    int    max_sheets    = 0;       // use at most this many sheets. 0 = all sheets
    double simplify_tolerance = 0.0;

    nest_result solve(const nest_geo& given, const nest_sheets& stock) const {
        using namespace detail;
        // the engine ignores its spacing: the parts grow and the sheets shrink by half of it
        const nest_geo geo = spacing > 0 ? offset_geo(given, spacing / 2) : given;
        const nest_sheets sheets = spacing > 0 ? offset_sheets(stock, spacing / 2) : stock;
        // np_nest has no quantity concept -> expand each part `copies` times, remember the source index.
        FlatPolys parts;
        std::vector<int> src, limits;
        for (size_t i = 0; i < geo.parts.size(); ++i)
            for (int c = 0; c < geo.quantities[i]; ++c) { push_poly(parts, geo.parts[i]); src.push_back((int)i); limits.push_back(geo.limit(i)); }
        const int part_count = (int)src.size();

        FlatPolys sh;
        for (const auto& s : sheets.items) {
            if (s.outer.size() < 3) throw std::runtime_error("A sheet has no room left inside the spacing.");
            push_poly(sh, boxed(s));
        }
        const int sheet_count = (int)sheets.items.size();

        NpParams q{}; q.num_rotations = num_rotations; q.simplify_tolerance = simplify_tolerance;
        q.seed = seed; q.iter_mode = 1; q.iter_budget = iterations; q.max_sheets = max_sheets > 0 ? max_sheets : sheet_count; q.n_starts = n_starts;
        q.part_holes_mode = part_holes_mode; q.pole_max = pole_max; q.final_compact = final_compact; q.fit_mode = fit_mode;

        std::vector<double> tx(part_count), ty(part_count), ang(part_count);
        std::vector<int> sid(part_count); int n_sheets = 0;
        np_nest()(part_count, ip(parts.vcount), dp(parts.xy), ip(limits), sheet_count, ip(sh.vcount), dp(sh.xy),
                  ip(sh.hole_count), ip(sh.hole_vcount), dp(sh.hole_xy),
                  ip(parts.hole_count), ip(parts.hole_vcount), dp(parts.hole_xy),
                  &q, tx.data(), ty.data(), ang.data(), sid.data(), &n_sheets);

        nest_result r; r.geo = &given; r.n_sheets = n_sheets;
        physics_sym<np_quality_fn>("np_last_quality")(&r.overlaps, nullptr, nullptr, nullptr, nullptr);
        for (int i = 0; i < part_count; ++i) {
            Point moved;                                                      // from the corner of the sheet as given
            if (sid[i] >= 0) { const Point a = corner(sheets.items[sid[i]].outer), b = corner(stock.items[sid[i]].outer); moved = {a.x - b.x, a.y - b.y}; }
            r.placements.push_back({src[i], sid[i], tx[i] + moved.x, ty[i] + moved.y, ang[i]});   // np angle is radians
        }
        return r;
    }
};

// SUPERSEDED by the class nesting below. Only this one can be watched while it runs, see start().
// NFP + genetic-algorithm engine (Python: opennest). Expands copies internally; returns degrees.
struct opennest_nfp {
    int    generations   = 10;
    int    rotations     = 4;       // directions tried per part, as in C# (class Nesting)
    int    seed          = 30;
    double spacing       = 0.0;     // between parts and to the sheet edge
    bool   use_holes     = true;
    bool   try_all_rotations = false;
    bool   exact_nfp     = false;
    int    mode          = 1;
    double clipper_scale = 1e7;
    double curve_tolerance = 0.3;
    // Order of the parts. 0 or false, off: the solver chooses it. 1 or true, loose: parts are placed in the order they were
    // added, a later part may still fill a gap on an earlier sheet. 2, strict: a part that does not fit on the current sheet
    // goes to the next one, and no later part goes back. A part that fits nowhere is left out. Usually packs less tightly.
    int    input_order   = 0;

    // Run on a background thread; poll the evolving layout (Python: .start()).
    std::unique_ptr<live_handle> start(const nest_geo& geo, const nest_sheets& sheets) const;

    nest_result solve(const nest_geo& geo, const nest_sheets& sheets) const {
        using namespace detail;
        FlatPolys parts;
        std::vector<int> qty, limits;
        for (size_t i = 0; i < geo.parts.size(); ++i) { push_poly(parts, geo.parts[i]); qty.push_back(geo.quantities[i]); limits.push_back(geo.limit(i)); }
        const int part_count = (int)geo.parts.size();

        FlatPolys sh;
        for (const auto& s : sheets.items) push_poly(sh, s);
        const int sheet_count = (int)sheets.items.size();

        int instances = 0; for (int q : qty) instances += q;

        NfpParams p{}; p.placementType = 1; p.rotations = rotations; p.mutationRate = 10; p.populationSize = 10;
        p.seed = seed; p.curveTolerance = curve_tolerance; p.clipperScale = clipper_scale; p.spacing = p.sheetSpacing = spacing;
        p.rotationLimit = 360.0; p.useHoles = use_holes ? 1 : 0; p.mode = mode; p.generations = generations;
        p.numSeeds = 4; p.useParallel = 1; p.tryAllRotations = try_all_rotations ? 1 : 0; p.exactNfp = exact_nfp ? 1 : 0;

        std::vector<double> tx(instances), ty(instances), ang(instances);
        std::vector<int> sid(instances), pidx(instances); int n_sheets = 0; double fitness = 0;
        nfp_solve(input_order, use_holes, part_count, ip(parts.vcount), dp(parts.xy), qty.data(), ip(limits),
                   ip(parts.hole_count), ip(parts.hole_vcount), dp(parts.hole_xy),
                   sheet_count, ip(sh.vcount), dp(sh.xy), ip(sh.hole_count), ip(sh.hole_vcount), dp(sh.hole_xy),
                   &p, tx.data(), ty.data(), ang.data(), sid.data(), pidx.data(), &n_sheets, &fitness);

        nest_result r; r.geo = &geo; r.n_sheets = n_sheets; r.fitness = fitness;
        const double deg2rad = 3.14159265358979323846 / 180.0;
        for (int i = 0; i < instances; ++i)
            r.placements.push_back({pidx[i], sid[i], tx[i], ty[i], ang[i] * deg2rad});   // normalize deg -> rad
        return r;
    }
};

// ---- pack: deterministic grid layout (no nesting) — Python: pack() -------------------------------
// array mode (max_width <= 0): wrap every `columns` items.
// distance mode (max_width  > 0): wrap when the next part would exceed `max_width`.
inline nest_result pack(const nest_geo& geo, int columns = 10, double gap_x = 10.0,
                        double gap_y = 10.0, double max_width = 0.0) {
    using namespace detail;
    FlatPolys parts; std::vector<int> qty;
    for (size_t i = 0; i < geo.parts.size(); ++i) { push_poly(parts, geo.parts[i]); qty.push_back(geo.quantities[i]); }
    int instances = 0; for (int q : qty) instances += q;
    std::vector<double> tx(instances), ty(instances), ang(instances); std::vector<int> sid(instances);
    auto fn = nfp_sym<nfp_pack_fn>("nfp_pack");
    int n = fn((int)geo.parts.size(), ip(parts.vcount), dp(parts.xy), qty.data(),
               columns, gap_x, gap_y, max_width, tx.data(), ty.data(), ang.data(), sid.data());
    // nfp_pack emits instances in expansion order; recover each instance's source part index.
    nest_result r; r.geo = &geo; r.n_sheets = (n > 0 ? 1 : 0);
    int k = 0;
    for (size_t i = 0; i < geo.parts.size(); ++i)
        for (int c = 0; c < qty[i] && k < n; ++c, ++k)
            r.placements.push_back({(int)i, sid[k], tx[k], ty[k], ang[k]});
    return r;
}

// ---- offset: grow (+) / shrink (-) one ring by `delta` — Python: offset_polyline() ---------------
inline Ring offset_polygon(const Ring& ring, double delta, double miter_limit = 2.0) {
    using namespace detail;
    std::vector<double> xy; for (auto& p : ring) { xy.push_back(p.x); xy.push_back(p.y); }
    auto fn = nfp_sym<nfp_offset_fn>("nfp_offset_polygon");
    int cap = (int)ring.size() * 4 + 16;
    std::vector<double> out(cap * 2);
    int n = fn((int)ring.size(), xy.data(), delta, miter_limit, cap, out.data());
    if (n < 0) { out.assign(-n * 2, 0.0); n = fn((int)ring.size(), xy.data(), delta, miter_limit, -n, out.data()); }
    Ring res; for (int i = 0; i < n; ++i) res.push_back({out[2*i], out[2*i+1]});
    return res;
}
// Offset every part's outer ring outward (and holes inward) for clearance — Python: offset_geo().
inline nest_geo offset_geo(const nest_geo& geo, double clearance) {
    nest_geo g;
    for (size_t i = 0; i < geo.parts.size(); ++i) {
        std::vector<Ring> holes;
        for (auto& h : geo.parts[i].holes) if (Ring r = offset_polygon(h, -clearance); !r.empty()) holes.push_back(std::move(r));
        g.add_part(offset_polygon(geo.parts[i].outer, clearance), holes, geo.quantities[i],
                   i < geo.attrs.size() ? geo.attrs[i] : std::vector<Ring>{}, geo.limit(i));
    }
    return g;
}
// Shrink every sheet inward for clearance — Python: offset_sheets().
inline nest_sheets offset_sheets(const nest_sheets& sheets, double clearance) {
    nest_sheets s;
    for (auto& it : sheets.items) {
        std::vector<Ring> holes;
        for (auto& h : it.holes) holes.push_back(offset_polygon(h, clearance));
        s.add_sheet(offset_polygon(it.outer, -clearance), holes);
    }
    return s;
}

// ---- text: single-stroke engraving polylines — Python: text_to_polylines() -----------------------
// font: 0 = regular, 1 = bold. spacing <0 => 0.1 em default. Returns one Ring per stroke.
inline std::vector<Ring> text_to_polylines(const std::string& text, double height = 1.0,
                                           int font = 0, double spacing = -1.0) {
    using namespace detail;
    auto fn = nfp_sym<nfp_text_fn>("nfp_text_to_polylines");
    int total = 0;
    int nstrokes = fn(text.c_str(), height, font, spacing, 0, nullptr, 0, nullptr, &total);
    std::vector<int> vc(nstrokes); std::vector<double> xy(total * 2);
    fn(text.c_str(), height, font, spacing, nstrokes, vc.data(), total, xy.data(), &total);
    std::vector<Ring> strokes; int k = 0;
    for (int s = 0; s < nstrokes; ++s) {
        Ring r; for (int j = 0; j < vc[s]; ++j, ++k) r.push_back({xy[2*k], xy[2*k+1]});
        strokes.push_back(std::move(r));
    }
    return strokes;
}

// ---- live: run the NFP engine on a background thread, poll the evolving best layout --------------
// Python: opennest(...).start(geo, sheets) -> handle, then animate(handle, ...).
class live_handle {
public:
    // Built by opennest_nfp::start(); `run` performs the (blocking) native solve.
    live_handle(const nest_geo* g, int instances, std::function<void()> run)
        : geo_(g), instances_(instances), worker_([this, run]{ run(); done_.store(true); }) {}
    live_handle(const live_handle&) = delete;
    live_handle& operator=(const live_handle&) = delete;
    ~live_handle() { join(); }

    long long progress() const { return detail::nfp_sym<detail::nfp_progress_fn>("nfp_progress")(); }
    double    fitness()  const { return detail::nfp_sym<detail::nfp_fitness_fn>("nfp_fitness")(); }
    bool      running()  const { return !done_.load(); }
    void      cancel()         { detail::nfp_sym<detail::nfp_cancel_fn>("nfp_cancel")(); }
    void      join()           { if (worker_.joinable()) worker_.join(); }

    // Snapshot the current best layout into a nest_result (placed instances so far).
    nest_result poll() const {
        std::vector<double> tx(instances_), ty(instances_), ang(instances_);
        std::vector<int> sid(instances_, -1), pidx(instances_); int ns = 0;   // -1 = not placed yet
        detail::nfp_sym<detail::nfp_poll_fn>("nfp_poll_layout")(
            instances_, tx.data(), ty.data(), ang.data(), sid.data(), pidx.data(), &ns);
        nest_result r; r.geo = geo_; r.n_sheets = ns;
        const double deg2rad = 3.14159265358979323846 / 180.0;
        for (int i = 0; i < instances_; ++i)
            r.placements.push_back({pidx[i], sid[i], tx[i], ty[i], ang[i] * deg2rad});
        return r;
    }

private:
    const nest_geo*  geo_;
    int              instances_;
    std::atomic<bool> done_{false};
    std::thread      worker_;
};

// opennest_nfp::start — launch the NFP solve on a background thread (Python: .start()).
inline std::unique_ptr<live_handle> opennest_nfp::start(const nest_geo& geo, const nest_sheets& sheets) const {
    using namespace detail;
    auto parts = std::make_shared<FlatPolys>();
    auto qty   = std::make_shared<std::vector<int>>(), limits = std::make_shared<std::vector<int>>();
    for (size_t i = 0; i < geo.parts.size(); ++i) { push_poly(*parts, geo.parts[i]); qty->push_back(geo.quantities[i]); limits->push_back(geo.limit(i)); }
    auto sh = std::make_shared<FlatPolys>();
    for (const auto& s : sheets.items) push_poly(*sh, s);
    const int sheet_count = (int)sheets.items.size();
    const int part_count  = (int)geo.parts.size();
    int instances = 0; for (int q : *qty) instances += q;

    auto p = std::make_shared<NfpParams>();
    *p = NfpParams{}; p->placementType = 1; p->rotations = rotations; p->mutationRate = 10; p->populationSize = 10;
    p->seed = seed; p->curveTolerance = curve_tolerance; p->clipperScale = clipper_scale; p->spacing = p->sheetSpacing = spacing;
    p->rotationLimit = 360.0; p->useHoles = use_holes ? 1 : 0; p->mode = mode; p->generations = generations;
    p->numSeeds = 4; p->useParallel = 1; p->tryAllRotations = try_all_rotations ? 1 : 0; p->exactNfp = exact_nfp ? 1 : 0;

    auto out = std::make_shared<std::vector<double>>();   // scratch the native call writes into
    const int in_order = input_order;
    const bool fill = use_holes;
    return std::make_unique<live_handle>(&geo, instances, [=]() {
        std::vector<double> tx(instances), ty(instances), ang(instances);
        std::vector<int> sid(instances), pidx(instances); int n_sheets = 0; double fitness = 0;
        nfp_sym<nfp_cancel_fn>("nfp_cancel_reset")();
        nfp_solve(in_order, fill, part_count, ip(parts->vcount), dp(parts->xy), qty->data(), ip(*limits),
                   ip(parts->hole_count), ip(parts->hole_vcount), dp(parts->hole_xy),
                   sheet_count, ip(sh->vcount), dp(sh->xy), ip(sh->hole_count), ip(sh->hole_vcount), dp(sh->hole_xy),
                   p.get(), tx.data(), ty.data(), ang.data(), sid.data(), pidx.data(), &n_sheets, &fitness);
        (void)out;
    });
}

// ---- nesting: one class for the three solvers — C#: Nesting ---------------------------------------
namespace detail {

struct on_placement { double m00, m01, m10, m11, tx, ty, tz; };
struct on_nfp_settings {
    int    struct_size, rotations, placement, seed, mutation, population, generations, attempts,
           all_rotations, exact_nfp, use_holes, simplify, input_order, tidy;
    double spacing, curve_tolerance, rotation_limit;
};
struct on_flat {
    int part_count, sheet_count;
    const int* part_sizes; const double* part_xy; const int* part_rotations;
    const int* sheet_sizes; const double* sheet_xy; const int* sheet_hole_counts;
    const int* sheet_hole_sizes; const double* sheet_hole_xy;
    const int* part_hole_counts; const int* part_hole_sizes; const double* part_hole_xy;
};
struct on_constructive_input {
    int    point_count, ring_count, group_count, angle_count, sheet_limit, reserved;
    double width, height;
    const double* xy; const int* ring_starts; const int* ring_sizes; const int* ring_groups; const int* ring_holes;
    const int* quantities; const int* mirrors;
    const double* angles; const int* angle_starts; const int* angle_counts;
};
struct on_constructive_settings { int struct_size, rotations, mirror, use_holes, extra_angles, input_order; };
struct on_constructive_batch { on_constructive_input input; int copy_count, reserved; double scan_step, scale; };
struct on_tidy_settings { int struct_size, passes, pairs, reserved; double gap, edge_gap, tolerance, work; };
struct NcParams {
    int    struct_size, max_sheets, beam_width, branch_parts, position_limit, restarts, workers, seed, rotations, flags;
    double time_limit, scan_step, scale;
};
struct NcPlacement { int part, copy, sheet, mirrored; double tx, ty, angle; };
struct NcStats { int struct_size, placed, requested, sheets, iterations, cancelled; std::int64_t nfp_hits, nfp_misses; double elapsed; };

using nc_solve_fn = int (*)(const double*, int, const int*, const int*, const int*, const int*, int, const int*, const int*, int,
                            const double*, const int*, const int*, int, double, double, const NcParams*, NcPlacement*, int, NcStats*);

// A nesting job of the OpenNest core, see on_nest_create in on_core_capi.h.
class core_job {
public:
    core_job() : job_(nfp_sym<void* (*)()>("on_nest_create")()) {}
    ~core_job() { nfp_sym<void (*)(void*)>("on_nest_destroy")(job_); }
    core_job(const core_job&) = delete;
    core_job& operator=(const core_job&) = delete;
    template <class... Args> int call(const char* function, Args... args) const {
        const int code = nfp_sym<int (*)(void*, Args...)>(function)(job_, args...);
        if (code <= -2000000000) throw std::runtime_error(nfp_sym<const char* (*)(void*)>("on_nest_error")(job_));
        return code;
    }
    void stop() const { nfp_sym<void (*)(void*)>("on_nest_stop")(job_); }
private:
    void* job_;
};

} // namespace detail

enum class solver { nfp, collision, constructive };   // OpenNest1 and OpenNest2, OpenNestCollision, OpenNestConstructive
enum class part_order { off = 0, loose = 1, strict = 2 };

// One copy of a part: x' = m00 px + m01 py + x,  y' = m10 px + m11 py + y. Sheet -1 = left out, it lies beside the sheets.
struct nested_part {
    int    part = 0, copy = 0, sheet = -1;
    double m00 = 1, m01 = 0, m10 = 0, m11 = 1, x = 0, y = 0;
    // Radians, counter-clockwise, after the part was turned over (x to -x) when mirrored.
    double angle() const { return std::atan2(-m01, m11); }
    bool   mirrored() const { return m00 * m11 - m01 * m10 < 0; }
    // The part, or anything drawn on it, where the copy lies.
    Ring apply(const Ring& ring) const {
        Ring out; out.reserve(ring.size());
        for (const Point& p : ring) out.push_back({m00 * p.x + m01 * p.y + x, m10 * p.x + m11 * p.y + y});
        return out;
    }
};

struct nesting_result {
    std::vector<nested_part> parts;   // one per copy, part after part
    int overlaps = 0;                 // pairs of parts that still overlap. Only collision can leave some
    // Outline and holes of every sheet: those that were added, then the copies in use of the ones without a number.
    std::vector<std::vector<Ring>> sheets;
    // Numbers of the sheets that hold no part because they are too small for the margin, or have a hole that cannot be grown by it.
    std::vector<int> not_used;
    int placed() const { return (int)std::count_if(parts.begin(), parts.end(), [](const nested_part& p) { return p.sheet >= 0; }); }
    int sheets_used() const {
        std::vector<int> on;
        for (const nested_part& p : parts) if (p.sheet >= 0) on.push_back(p.sheet);
        std::sort(on.begin(), on.end());
        return (int)(std::unique(on.begin(), on.end()) - on.begin());
    }
};

// solve() blocks; stop() may come from another thread. Every solver runs one nest at a time in a process.
class nesting {
public:
    double spacing = 0;                 // between parts
    // To the edge and the holes of a sheet, never less than half of the spacing. -1 = as spacing. A sheet that is too small for it
    // is not used, see nesting_result::not_used.
    double margin = -1;
    // Steps of a full turn a part may take: 4 = quarter turns, 1 = not turned. 0 = the solver decides, and with collision
    // parts end at any angle. -1 = 4 steps, and 0 with collision. add_part can set another number for a part.
    int    rotations = -1;
    // loose: the parts in the order they were added, gaps on earlier sheets may still be filled. strict: no part goes back
    // to an earlier sheet. Not with collision.
    part_order order = part_order::off;
    bool   use_holes = true, tidy = true;   // small parts may lie in holes of others; loose parts are put where they touch most
    int    seed = 1;
    int    generations = 10;            // nfp
    int    rounds = 4000;               // collision, below 500 = a quick look
    double seconds = 10;                // constructive, at least 1
    int    threads = 2;                 // constructive
    bool   mirror = false;              // constructive: parts may be turned over
    bool   exact_fit = true;            // collision, constructive: also try the search of nfp when parts or sheets are left over
    int    placement = 1;               // nfp: 0 smallest rectangle, 1 towards one side, 2 smallest convex hull, 3 bottom left
    int    mutation = 10, population = 10;  // nfp: percent, layouts per generation
    bool   all_rotations = true;        // nfp: several angles are compared at every placement
    int    starts = 1, poles = 0;       // collision: runs with other seeds; inscribed circles per part, 0 = 48
    int    compact = 1;                 // collision: 0 off, 1 down and left, 2 in several directions
    int    fit = 0;                     // collision: 0 fewest sheets, 1 one sheet, 2 all sheets at once, 3 group and fill
    bool   layout_search = true;        // constructive: most of the time goes into improving whole layouts
    int    restarts = 0;                // constructive: 0 = until the seconds are over; N = so many constructions, no time limit

    // Holes stay empty. Returns the number of the first copy.
    // copies: as many as you have, all in the same place. 0 = as many as the parts need: the first where it is drawn, the others
    // to the right of everything. They are numbered after all sheets that were added, see nesting_result::sheets.
    int add_sheet(const Ring& outline, const std::vector<Ring>& holes = {}, int copies = 0) {
        if (copies < 0) throw std::invalid_argument("copies must not be negative");
        const int first = (int)sheets_.size();
        for (int i = 0; i < (std::max)(1, copies); ++i) { sheets_.push_back(rings(outline, holes)); open_.push_back(copies == 0); }
        return first;
    }
    // rotations: 0 = as `rotations` above. Returns the number of the part.
    int add_part(const Ring& outline, const std::vector<Ring>& holes = {}, int copies = 1, int limit = 0) {
        if (copies < 1) throw std::invalid_argument("copies must be at least 1");
        parts_.push_back({rings(outline, holes), copies, limit});
        return (int)parts_.size() - 1;
    }
    // Ends the running solve soon; it returns the best layout so far.
    void stop() { stop_ = true; }

    nesting_result solve(solver engine) {
        using namespace detail;
        stop_ = false;
        if (sheets_.empty() || parts_.empty()) throw std::invalid_argument("Add sheets and parts first.");
        if (engine == solver::collision && order != part_order::off) throw std::invalid_argument("OpenNestCollision cannot keep an order of the parts.");
        if (nfp_sym<int (*)()>("on_core_version")() < 15) throw std::runtime_error("The library nfp_nest is older than this header.");
        core_job job;
        const int turns = rotations >= 0 ? rotations : engine == solver::collision ? 0 : 4;
        fill(job, turns);
        int overlaps = 0;
        std::atomic<bool> finishing{engine == solver::nfp};
        watch stopper([&] {     // the engines clear a stop when they start, so it is repeated until the solve has ended
            if (!stop_) return;
            if (engine == solver::collision) physics_sym<nfp_cancel_fn>("np_cancel")();
            if (engine == solver::constructive) constructive_sym<nfp_cancel_fn>("nc_cancel")();
            if (finishing) job.stop();
        });
        if (engine == solver::nfp) {
            on_nfp_settings s = search(turns > 0 ? turns : 4, tidy && order == part_order::off ? 3 : 0);
            s.placement = placement; s.mutation = mutation; s.population = population;
            s.generations = (std::max)(1, generations); s.all_rotations = all_rotations;
            job.call("on_nest_solve_nfp", (const on_nfp_settings*)&s);
        } else {
            const auto started = std::chrono::steady_clock::now();
            if (engine == solver::collision) overlaps = run_collision(job); else run_constructive(job, turns);
            const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            finishing = true;
            const int steps = turns > 0 ? turns : engine == solver::collision ? 0 : 8;
            if (exact_fit && !stop_ && !(engine == solver::collision && fit == 1)) {
                on_nfp_settings s = search(steps % 4 == 0 ? 4 : steps % 2 == 0 ? 2 : 1, 2);
                s.generations = 20;
                if (job.call("on_nest_exact_fit", 0, (const on_nfp_settings*)&s, (std::max)(0.25, (std::min)(3.0, 0.1 * took))) == 1) overlaps = 0;
            }
            job.call("on_nest_assemble");
            on_tidy_settings t{}; t.struct_size = (int)sizeof t; t.pairs = 1;
            // free places are filled as the order allows it; free sheets for parts left out, but not when one sheet is to be filled
            const bool one_sheet = engine == solver::collision && fit == 1;
            t.reserved = order == part_order::off ? (one_sheet ? 6 : 14) : order == part_order::loose ? 4 : 2;
            const bool no_holes = std::all_of(parts_.begin(), parts_.end(), [](const shape& p) { return p.rings.size() == 1; });
            if (tidy && !stop_ && (use_holes || no_holes)) job.call("on_nest_tidy", (const on_tidy_settings*)&t, steps, (void*)nullptr);
        }
        return read(job, overlaps);
    }

private:
    struct shape { std::vector<Ring> rings; int copies, limit; };
    std::vector<shape> parts_;
    std::vector<std::vector<Ring>> sheets_, all_;     // all_: the sheets of the running solve
    std::vector<int> open_;                           // 1 = as many of this sheet as needed
    std::vector<int> used_, not_used_;                // those of all_ the solver gets, and those given that it does not
    std::atomic<bool> stop_{false};

    // Calls `look` every 20 ms until it goes out of scope.
    class watch {
    public:
        explicit watch(std::function<void()> look) : thread_([this, look] {
            while (!done_) { look(); std::this_thread::sleep_for(std::chrono::milliseconds(20)); } }) {}
        ~watch() { done_ = true; thread_.join(); }
    private:
        std::atomic<bool> done_{false};
        std::thread thread_;
    };

    detail::on_nfp_settings search(int steps, int tidy_mode) const {
        detail::on_nfp_settings s{};
        s.struct_size = (int)sizeof s; s.rotations = steps; s.placement = 1; s.seed = seed; s.mutation = 10; s.population = 10;
        s.attempts = 1; s.all_rotations = 1; s.exact_nfp = 1; s.use_holes = use_holes; s.input_order = (int)order;
        s.tidy = tidy_mode; s.rotation_limit = 360;
        return s;
    }

    // The sheets as given, then copies of those without a number.
    std::vector<std::vector<Ring>> all_sheets(double half, double edge) {
        std::vector<int> counts, sizes, copies, from;
        std::vector<double> xy, boxes, moves;
        for (const auto& sheet : sheets_) {
            counts.push_back((int)sheet.size());
            for (const Ring& r : sheet) detail::push_ring(sizes, xy, r);
        }
        std::vector<int> problem(sheets_.size()), open = open_;
        if (detail::nfp_sym<int (*)(int, const int*, const int*, const double*, double, int*)>("on_usable_sheets")(
                (int)counts.size(), counts.data(), sizes.data(), xy.data(), edge, problem.data()) < 1)
            throw std::runtime_error("No sheet can be used: there is no room left inside the margin, or a hole cannot be grown by it.");
        used_.clear(); not_used_.clear();
        for (int s = 0; s < (int)problem.size(); ++s) { (problem[s] ? not_used_ : used_).push_back(s); if (problem[s]) open[s] = 0; }
        if (std::find(open.begin(), open.end(), 1) == open.end()) return sheets_;
        for (const shape& p : parts_) {
            const auto [x0, x1] = std::minmax_element(p.rings[0].begin(), p.rings[0].end(), [](const Point& a, const Point& b) { return a.x < b.x; });
            const auto [y0, y1] = std::minmax_element(p.rings[0].begin(), p.rings[0].end(), [](const Point& a, const Point& b) { return a.y < b.y; });
            boxes.insert(boxes.end(), {x1->x - x0->x + 2 * half, y1->y - y0->y + 2 * half});
            copies.push_back(p.copies);
        }
        int n = -(int)sheets_.size() - 100;
        while (n < 0 && n > -2000000000) {                // minus the room it needs
            from.resize(-n); moves.resize(2 * from.size());
            n = detail::nfp_sym<int (*)(int, const int*, const int*, const double*, const int*, const double*, double, int, const double*, const int*, int, int, int*, double*)>("on_sheets_as_needed")(
                (int)counts.size(), counts.data(), sizes.data(), xy.data(), open.data(), nullptr, edge, (int)copies.size(), boxes.data(), copies.data(),
                order == part_order::strict, (int)from.size(), from.data(), moves.data());
        }
        if (n < 0) throw std::runtime_error("OpenNest core: unusable sheets");
        std::vector<std::vector<Ring>> all;
        used_.clear();
        for (int i = 0; i < n; ++i) {
            if (!problem[from[i]]) used_.push_back(i);
            all.push_back(sheets_[from[i]]);
            for (Ring& r : all.back()) for (Point& p : r) { p.x += moves[2 * i]; p.y += moves[2 * i + 1]; }
        }
        return all;
    }

    void fill(const detail::core_job& job, int turns) {
        const double half = 0.5 * (std::max)(0.0, spacing), edge = (std::max)(0.0, (margin >= 0 ? margin : spacing) - half);
        std::vector<int> sizes; std::vector<double> xyz;
        all_ = all_sheets(half, edge);
        for (int s : used_) {
            std::vector<Ring> all;
            for (size_t i = 0; i < all_[s].size(); ++i) all.push_back(offset(all_[s][i], edge, i == 0, false));
            closed(all, sizes, xyz);
            job.call("on_nest_add_sheet", 0, (int)sizes.size(), (const int*)sizes.data(), (const double*)xyz.data());
        }
        for (size_t p = 0; p < parts_.size(); ++p) {
            std::vector<Ring> all;
            for (size_t i = 0; i < parts_[p].rings.size(); ++i) {
                Ring r = offset(parts_[p].rings[i], half, i > 0, true);
                if (i == 0 && r.empty()) throw std::runtime_error("Part " + std::to_string(p) + " has no usable outline.");
                if (!r.empty()) all.push_back(std::move(r));          // a hole that closes is material
            }
            closed(all, sizes, xyz);
            const int limit = parts_[p].limit > 0 ? parts_[p].limit : turns;
            job.call("on_nest_add_group", 0, (int)sizes.size(), (const int*)sizes.data(), (const double*)xyz.data(), parts_[p].copies, limit, (int)p);
        }
    }

    // Returns the number of overlaps the solver could not remove.
    int run_collision(const detail::core_job& job) const {
        using namespace detail;
        on_flat f{};
        job.call("on_nest_flatten", 0, &f);
        NpParams q{};
        q.num_rotations = rotations > 0 ? rotations : 3600; q.seed = seed; q.n_starts = (std::max)(1, starts); q.iter_mode = 1;
        q.iter_budget = (std::max)(1, rounds); q.max_sheets = f.sheet_count; q.part_holes_mode = use_holes;
        q.pole_max = (std::max)(0, poles); q.final_compact = compact; q.fit_mode = fit;
        const int n = f.part_count;
        std::vector<double> tx(n), ty(n), angle(n);
        std::vector<int> sheet(n);
        int used = 0, overlaps = 0;
        const int code = np_nest()(n, f.part_sizes, f.part_xy, f.part_rotations, f.sheet_count, f.sheet_sizes, f.sheet_xy,
            f.sheet_hole_counts, f.sheet_hole_sizes, f.sheet_hole_xy, f.part_hole_counts, f.part_hole_sizes, f.part_hole_xy, &q,
            tx.data(), ty.data(), angle.data(), sheet.data(), &used);
        if (code != 0) throw std::runtime_error("The solver could not use the outlines (code " + std::to_string(code) + ").");
        physics_sym<np_quality_fn>("np_last_quality")(&overlaps, nullptr, nullptr, nullptr, nullptr);
        job.call("on_nest_set_result", 0, (const double*)tx.data(), (const double*)ty.data(), (const double*)angle.data(), (const int*)sheet.data(), used);
        return overlaps;
    }

    void run_constructive(const detail::core_job& job, int turns) const {
        using namespace detail;
        on_constructive_settings s{};
        s.struct_size = (int)sizeof s; s.rotations = turns > 0 ? turns : 8; s.mirror = mirror; s.use_holes = use_holes;
        s.extra_angles = turns == 0; s.input_order = (int)order;
        const auto nc_solve = constructive_sym<nc_solve_fn>("nc_solve");
        const double limit = restarts > 0 ? 0.0 : (std::max)(1.0, seconds);
        double left = limit;            // for all runs; one that ends early leaves its time to the others
        do {
            on_constructive_batch run{};
            job.call("on_nest_constructive_run", 0, (const on_constructive_settings*)&s, &run);
            if (run.copy_count == 0) return;
            const on_constructive_input& in = run.input;
            NcParams p{};
            p.struct_size = (int)sizeof p; p.max_sheets = in.sheet_limit; p.beam_width = 8; p.branch_parts = 4; p.position_limit = 32;
            p.restarts = restarts > 0 ? restarts : 1000000; p.workers = (std::max)(1, threads); p.seed = (std::max)(0, seed); p.rotations = s.rotations;
            p.flags = 32768 | (layout_search ? 8192 : 0) | (s.extra_angles ? 16384 : 0)     // see NcParams in nest_constructive.h
                    | (order == part_order::loose ? 131072 : order == part_order::strict ? 262144 : 0)
                    | (run.reserved > 1 && order == part_order::off ? 512 : 0);
            p.time_limit = limit > 0 ? (std::max)((std::min)(1.0, left), left / (std::max)(1, run.reserved)) : 0.0;
            p.scan_step = run.scan_step; p.scale = run.scale;
            std::vector<NcPlacement> at(run.copy_count);
            NcStats stats{}; stats.struct_size = (int)sizeof stats;
            if (nc_solve(in.xy, in.point_count, in.ring_starts, in.ring_sizes, in.ring_groups, in.ring_holes, in.ring_count, in.quantities,
                         in.mirrors, in.group_count, in.angles, in.angle_starts, in.angle_counts, in.angle_count, in.width, in.height,
                         &p, at.data(), run.copy_count, &stats) < 0)
                throw std::runtime_error(constructive_sym<const char* (*)()>("nc_last_error")());
            left = (std::max)(0.1, left - stats.elapsed);
            std::vector<double> tx, ty, angle; std::vector<int> sheet, mirrored;
            for (const NcPlacement& a : at) { tx.push_back(a.tx); ty.push_back(a.ty); angle.push_back(a.angle); sheet.push_back(a.sheet); mirrored.push_back(a.mirrored); }
            job.call("on_nest_set_run", 0, (const double*)tx.data(), (const double*)ty.data(), (const double*)angle.data(), (const int*)sheet.data(), (const int*)mirrored.data());
        } while (!stop_);
    }

    nesting_result read(const detail::core_job& job, int overlaps) const {
        int count = 0;
        for (const shape& p : parts_) count += p.copies;
        std::vector<int> part(count), sheet(count), sheets(2 * used_.size()), copies(parts_.size());
        std::vector<detail::on_placement> at(count);
        job.call("on_nest_result", count, part.data(), sheet.data(), at.data());
        job.call("on_nest_result_sheets", (int)used_.size(), sheets.data());       // pairs: sheet set, position in the set
        nesting_result out; out.overlaps = overlaps; out.not_used = not_used_;
        for (int i = 0; i < count; ++i) {
            nested_part p;
            p.part = part[i]; p.copy = copies[part[i]]++; p.sheet = sheet[i] < 0 ? -1 : used_[sheets[2 * sheet[i] + 1]];
            p.m00 = at[i].m00; p.m01 = at[i].m01; p.m10 = at[i].m10; p.m11 = at[i].m11; p.x = at[i].tx; p.y = at[i].ty;
            out.parts.push_back(p);
        }
        size_t shown = sheets_.size();
        for (const nested_part& p : out.parts) shown = (std::max)(shown, (size_t)(p.sheet + 1));
        out.sheets.assign(all_.begin(), all_.begin() + shown);
        return out;
    }

    // Without a closing point.
    static std::vector<Ring> rings(const Ring& outline, const std::vector<Ring>& holes) {
        std::vector<Ring> all{outline};
        all.insert(all.end(), holes.begin(), holes.end());
        for (Ring& r : all) {
            if (r.size() >= 2 && r.front().x == r.back().x && r.front().y == r.back().y) r.pop_back();
            if (r.size() < 3) throw std::invalid_argument("An outline needs at least three points.");
        }
        return all;
    }

    // Empty when nothing is left. Parts get round corners, sheets sharp ones.
    static Ring offset(const Ring& ring, double distance, bool shrink, bool part) {
        if (distance <= 0) return ring;
        std::vector<double> xy;
        for (const Point& p : ring) { xy.push_back(p.x); xy.push_back(p.y); }
        const auto make = detail::nfp_sym<int (*)(int, const double*, double, int, double, int, double*)>(part ? "on_clearance_ring" : "on_offset_ring");
        std::vector<double> out(2 * (4 * ring.size() + 64));
        int n = make((int)ring.size(), xy.data(), distance, shrink, 0.0, (int)out.size() / 2, out.data());
        if (n < 0 && n > -2000000000) { out.resize(2 * (size_t)-n); n = make((int)ring.size(), xy.data(), distance, shrink, 0.0, -n, out.data()); }
        Ring result;
        for (int i = 0; i < n && n >= 3; ++i) result.push_back({out[2 * i], out[2 * i + 1]});
        return result;
    }

    // A job takes x, y, z with the first point again at the end.
    static void closed(const std::vector<Ring>& all, std::vector<int>& sizes, std::vector<double>& xyz) {
        sizes.clear(); xyz.clear();
        for (const Ring& r : all) {
            sizes.push_back((int)r.size() + 1);
            for (size_t i = 0; i <= r.size(); ++i) { const Point& p = r[i % r.size()]; xyz.insert(xyz.end(), {p.x, p.y, 0.0}); }
        }
    }
};

} // namespace opennest
