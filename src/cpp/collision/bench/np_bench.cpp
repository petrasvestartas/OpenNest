// Calls nest_physics as the Grasshopper component does, puts the parts on their sheets by itself
// and measures the layout: parts placed, overlap (exact, convex pieces), area outside the sheet and
// on keep-outs. GATE CHECK compares that with what the solver says about its layout
// (np_last_quality). Exit code 0 = both agree.
//
//     cmake -S src/cpp/collision -B build -DNEST_PHYSICS_BUILD_BENCH=ON && cmake --build build --config Release --target np_bench
//
// Cases to run after a change; each must end in CLEAN or UNPLACED-SPILL:
//     np_bench --parts=24 --sheets=6 --iters=1000                              several sheets
//     np_bench --parts=24 --sheets=6 --sw2=600 --sh2=600                       small sheets later
//     np_bench --parts=24 --sheets=6 --sw=600 --sh=600 --sw2=1000 --sh2=1000   large sheets later
//     np_bench --parts=40 --sheets=6 --iters=4000 --cancel_ms=2500             stopped
//     the same with --fit=2; with sheets of several sizes the result must equal --fit=0
//     np_bench --frames=2 --parts=8 --holes=1 (and 2)                          parts in holes
//     np_bench --parts=2 --frames=1 --fshape=u --cl=0.1 (up to 5)              a U in a hole shaped like it
//     np_bench --shape=u --pw=250 --ph=250 --t=80 --parts=20 --sheets=1 --fit=1 --compact=2 --holes=0 --iters=2000 --seed=102
//     np_bench --parts=10 --sheets=3 --svoid=0.98                              no part on the keep-out of sheet 0
// These must be reported as bad (the poke only when it is about three times --cl or more; a NOTE
// says when nothing broke):
//     np_bench --frames=2 --parts=8 --holes=1 --poke=1.0                       a part pushed out of its hole
//     np_bench --parts=12 --sheets=4 --shift=0.5                               a part pushed off its sheet
// Every verdict must be the same with --scale=0.001.
//
// Options:
//   --shape=S         rect | mixed | ell | u | c | varied (plates, long and small parts)
//   --t=T             wall of u and c, and of a hole with --fshape=u
//   --frames=N        the first N parts are frames: outline and one hole
//   --fshape=S        shape of that hole: rect | u; with u the other parts are the U that fits it with --cl all round
//   --cl=C            that distance
//   --fhole=F         size of the hole against a part (1.15)
//   --svoid=F         a rectangular keep-out in the middle of a sheet, F = share of its area
//   --svoidsheet=I    on which sheet (0), -1 = on all
//   --sizes=WxH,...   sizes of the sheets, in turn
//   --outline=S       L | notch | trap: outline of the sheets, passed as keep-outs like the component does
//   --sholes=S        circ | rect | both: keep-outs inside every sheet
//   --scale=F         all lengths times F
//   --poke=F, --shift=F   break the layout, only in a build with NEST_PHYSICS_BUILD_BENCH
//   --dropinvalid=0|1 0 = bad parts stay, so that the check has to find them
//   --fit=3 --threads=N   group and fill with N threads
//   --dump=PATH       placements in full precision, to compare two builds
//   --json=PATH       layout for tools/bench3dm/validate_layout.py
#if defined(_WIN32) || defined(_WIN64)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#include <pthread.h>
#include <ctime>
// Minimal shims so the body below stays one implementation on both platforms.
typedef void* HMODULE;
typedef unsigned long DWORD;

static HMODULE LoadLibraryA(const char* p) {
    return dlopen(p, RTLD_NOW);
}

static void* GetProcAddress(HMODULE h, const char* n) {
    return dlsym(h, n);
}

static unsigned long GetLastError(void) {
    return 0;
}

static DWORD GetTickCount(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);

    return (DWORD)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000ull);
}

static void Sleep(DWORD ms) {
    usleep((useconds_t)ms * 1000);
}
#endif
#include <cstring>
#include <iomanip>
#include <iostream>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <string>
#include <map>
#include <algorithm>

// ---- mirror of NpParams (nest_physics_capi.h) -------------------------------------------------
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
    // fit_mode 3 portfolio threads (0 -> 4); sits in the old tail padding (sizeof 80)
    int n_threads;
};

typedef int (*np_nest_fn)(
    int,
    const int*,
    const double*,
    const int*,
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
typedef void (*np_cancel_fn)(void);
typedef void (*np_cancel_reset_fn)(void);
typedef int (*np_last_quality_fn)(
    int*,
    int*,
    int*,
    int*,
    int*
);

// Set an environment variable the DLL reads at np_nest entry (the NP_* dev/harness switches), so a
// regression case is one self-contained command line instead of a shell prelude.
static void set_env(const char* k, const char* v) {
#if defined(_WIN32) || defined(_WIN64)
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

// Mirrors what component_nest.cs does on ESC: np_cancel() from the UI thread while np_nest runs on
// a background thread. The solve returns its best-so-far; the component then PUBLISHES that layout.
static np_cancel_fn g_np_cancel = nullptr;
static DWORD g_cancel_after_ms = 0;
#if defined(_WIN32) || defined(_WIN64)
static DWORD WINAPI cancel_thread(LPVOID) {
    Sleep(g_cancel_after_ms);

    if (g_np_cancel)
        g_np_cancel();

    return 0;
}

static void start_cancel_timer() {
    CloseHandle(CreateThread(
        NULL,
        0,
        cancel_thread,
        NULL,
        0,
        NULL
    ));
}
#else
static void* cancel_thread(void*) {
    Sleep(g_cancel_after_ms);

    if (g_np_cancel)
        g_np_cancel();

    return nullptr;
}

static void start_cancel_timer() {
    pthread_t t;
    pthread_create(
        &t,
        nullptr,
        cancel_thread,
        nullptr
    );
    pthread_detach(t);
}
#endif

// ---- tiny 2D polygon toolkit ------------------------------------------------------------------
struct P2 {
    double x;
    double y;
};

typedef std::vector<P2> Poly;

static double poly_area(const Poly& p) {
    double a = 0.0;
    size_t n = p.size();

    for (size_t i = 0; i < n; ++i) {
        const P2& u = p[i];
        const P2& v = p[(i + 1) % n];
        a += u.x * v.y - v.x * u.y;
    }

    return std::fabs(a) * 0.5;
}

// Sutherland-Hodgman: clip `sub` by the CONVEX polygon `clip` (CCW). Both test shapes are convex
// rectangles, so this yields the EXACT intersection area.
static Poly clip_convex(const Poly& sub, const Poly& clip) {
    Poly out = sub;
    size_t m = clip.size();

    for (size_t i = 0; i < m && !out.empty(); ++i) {
        P2 a = clip[i];
        P2 b = clip[(i + 1) % m];
        double ex = b.x - a.x;
        double ey = b.y - a.y;
        Poly in;
        in.swap(out);
        size_t n = in.size();

        for (size_t j = 0; j < n; ++j) {
            P2 c = in[j];
            P2 d = in[(j + 1) % n];
            double sc = ex * (c.y - a.y) - ey * (c.x - a.x); // >0 == left of edge == inside (CCW)
            double sd = ex * (d.y - a.y) - ey * (d.x - a.x);

            if (sc >= 0)
                out.push_back(c);

            if ((sc > 0 && sd < 0) || (sc < 0 && sd > 0)) {
                double t = sc / (sc - sd);
                out.push_back(P2{c.x + t * (d.x - c.x), c.y + t * (d.y - c.y)});
            }
        }
    }

    return out;
}

static double inter_area(const Poly& a, const Poly& b) {
    return poly_area(clip_convex(a, b));
}

static Poly make_rect(
    double x,
    double y,
    double w,
    double h
) {
    Poly p;
    p.push_back(P2{x, y});
    p.push_back(P2{x + w, y});
    p.push_back(P2{x + w, y + h});
    p.push_back(P2{x, y + h});

    return p; // CCW
}

// Irregular sheet outline inside the bbox [ox,ox+w] x [oy,oy+h] (CCW). NULL / unknown kind => the
// rectangle.
static Poly irregular_outline(
    const char* kind,
    double ox,
    double oy,
    double w,
    double h
) {
    Poly p;

    if (kind && strcmp(kind, "L") == 0) {
        p.push_back(P2{ox, oy});
        p.push_back(P2{ox + w, oy});
        p.push_back(P2{ox + w, oy + 0.45 * h});
        p.push_back(P2{ox + 0.55 * w, oy + 0.45 * h});
        p.push_back(P2{ox + 0.55 * w, oy + h});
        p.push_back(P2{ox, oy + h});

        return p;
    }

    if (kind && strcmp(kind, "trap") == 0) {
        p.push_back(P2{ox, oy});
        p.push_back(P2{ox + w, oy});
        p.push_back(P2{ox + 0.8 * w, oy + h});
        p.push_back(P2{ox + 0.2 * w, oy + h});

        return p;
    }

    if (kind && strcmp(kind, "notch") == 0) {
        // bottom edge, right edge with a rectangular notch, top edge with a curved (semicircular)
        // bite
        double r = 0.22 * std::min(w, h);
        double cx = ox + 0.5 * w;
        double top = oy + h;
        p.push_back(P2{ox, oy});
        p.push_back(P2{ox + w, oy});
        p.push_back(P2{ox + w, oy + 0.4 * h});
        p.push_back(P2{ox + 0.88 * w, oy + 0.4 * h});
        p.push_back(P2{ox + 0.88 * w, oy + 0.6 * h});
        p.push_back(P2{ox + w, oy + 0.6 * h});
        p.push_back(P2{ox + w, top});
        p.push_back(P2{cx + r, top});

        for (int k = 1; k < 16; ++k) {
            double a = 3.141592653589793 * k / 16.0;
            p.push_back(P2{cx + r * std::cos(a), top - r * std::sin(a)});
        }

        p.push_back(P2{cx - r, top});
        p.push_back(P2{ox, top});

        return p;
    }

    return make_rect(
        ox,
        oy,
        w,
        h
    );
}

// Port of component_nest.cs NonRectFrameKeepouts: keep-out trapezoids tiling bbox(outer) - outer
// (horizontal slab sweep, even-odd). Empty for a rectangle.
static std::vector<Poly> frame_keepouts(const Poly& v) {
    std::vector<Poly> out;
    size_t n = v.size();

    if (n < 3)
        return out;

    double minx = 1e300;
    double miny = 1e300;
    double maxx = -1e300;
    double maxy = -1e300;

    for (size_t i = 0; i < n; ++i) {
        minx = std::min(minx, v[i].x);
        miny = std::min(miny, v[i].y);
        maxx = std::max(maxx, v[i].x);
        maxy = std::max(maxy, v[i].y);
    }

    double bw = maxx - minx;
    double bh = maxy - miny;

    if (poly_area(v) >= bw * bh * (1.0 - 1e-6))
        return out;

    double EPS = std::max(1e-7, bh * 1e-9);
    double areaTol = std::max(1e-4, bw * bh * 1e-9);
    std::vector<double> ys;

    for (size_t i = 0; i < n; ++i)
        ys.push_back(v[i].y);

    std::sort(ys.begin(), ys.end());
    ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    auto emit = [&](double lx0,
                    double lx1,
                    double rx0,
                    double rx1,
                    double y0,
                    double y1) {
        Poly t;
        t.push_back(P2{lx0, y0});
        t.push_back(P2{rx0, y0});
        t.push_back(P2{rx1, y1});
        t.push_back(P2{lx1, y1});
        Poly c;

        for (size_t k = 0; k < t.size(); ++k) {
            if (c.empty() || std::fabs(c.back().x - t[k].x) > 1e-9 ||
                std::fabs(c.back().y - t[k].y) > 1e-9)
                c.push_back(t[k]);
        }

        if (c.size() > 1 && std::fabs(c.front().x - c.back().x) < 1e-9 &&
            std::fabs(c.front().y - c.back().y) < 1e-9)
            c.pop_back();

        if (c.size() >= 3 && poly_area(c) > areaTol)
            out.push_back(c);
    };

    for (size_t si = 0; si + 1 < ys.size(); ++si) {
        double y0 = ys[si];
        double y1 = ys[si + 1];

        if (y1 - y0 <= EPS)
            continue;

        double ym = 0.5 * (y0 + y1);
        std::vector<std::vector<double>> cr;

        for (size_t i = 0; i < n; ++i) {
            P2 a = v[i];
            P2 b = v[(i + 1) % n];
            double lo = std::min(a.y, b.y);
            double hi = std::max(a.y, b.y);

            if (ym < lo || ym > hi || hi - lo <= EPS)
                continue;

            double t0 = (y0 - a.y) / (b.y - a.y);
            double t1 = (y1 - a.y) / (b.y - a.y);
            double tm = (ym - a.y) / (b.y - a.y);
            cr.push_back({a.x + (b.x - a.x) * tm, a.x + (b.x - a.x) * t0, a.x + (b.x - a.x) * t1});
        }

        if (cr.size() < 2)
            continue;

        std::sort(
            cr.begin(), cr.end(), [](const std::vector<double>& p, const std::vector<double>& q) {
                return p[0] < q[0];
            }
        );
        size_t m = cr.size();
        emit(
            minx,
            minx,
            cr[0][1],
            cr[0][2],
            y0,
            y1
        );

        for (size_t i = 1; i + 1 < m; i += 2)
            emit(
                cr[i][1],
                cr[i][2],
                cr[i + 1][1],
                cr[i + 1][2],
                y0,
                y1
            );

        emit(
            cr[m - 1][1],
            cr[m - 1][2],
            maxx,
            maxx,
            y0,
            y1
        );
    }

    return out;
}

int main(int argc, char** argv) {
    // ---- scenario knobs (defaults = the reported class of input) --------------------------------
    int nparts = 24;
    double pw = 400;
    double ph = 300; // part size
    int nsheets = 6;
    double sw = 1000;
    double sh = 1000; // sheet 0 size
    double sw2 = -1;
    double sh2 = -1;        // size of sheets 1.. (default: same as sheet 0)
    long long iters = 4000; // component's "Iterations" default
    int maxSheetsArg = -1;  // -1 => pass nsheets (what component_nest.cs does)
    int nstarts = 1;
    int poles = 48;
    int compact = 1;
    int fitmode = 0;
    int holes = 1;
    int rots = 32;
    int seed = 100;
    const char* shape = "rect";
    int nframes = 0;             // first N parts are frames (outer ring + one hole)
    double fhole = 1.15;         // frame hole size as a multiple of the nominal part: ~1.0 = a
                                 //   SNUG fit, the case where the containment certificate is
                                 //   knife-edge against f32 round-off
    const char* fshape = "rect"; // frame CAVITY shape: rect | u  (u => non-convex cavity)
    double wallt = -1;           // --t: wall thickness for u/c parts and u cavities (<=0 => auto)
    double clear = 2.0;          // --cl: uniform clearance of the U child inside the U cavity
    double svoid = 0.0;          // --svoid: sheet keep-out as a fraction of the sheet's area
    int svoidsheet = 0;          // which sheet carries it (-1 = all)
    double scale = 1.0;          // multiplies every length: 1 = mm-ish, 0.001 = the same job in m
    double poke = 0.0;
    double shift = 0.0;      // defect injection through the DLL's harness seams
    int dropinvalid = -1;    // -1 = leave the DLL default (on); 0/1 forces NP_DROP_INVALID
    const char* sizes = 0;   // "WxH,WxH,..." explicit per-sheet sizes, cycled; beats sw/sw2
    const char* dump = 0;    // if set, write every raw placement here for a byte-exact A/B
    const char* outline = 0; // --outline=L|notch|trap (irregular sheet outline on every sheet)
    const char* sholes = 0;  // --sholes=circ|rect|both (interior sheet keep-outs)
    const char* jsonp = 0;   // --json=PATH (export for the shapely validator)
    int nthreads = 0;        // --threads=N (fit_mode 3 portfolio)
#if defined(_WIN32) || defined(_WIN64)
    const char* dll = "./nest_physics.dll";
#else
    const char* dll = "./nest_physics.dylib";
#endif

    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        // Return a pointer INTO argv, which lives for the whole run. (It used to point into a
        // std::string local to this loop iteration, so any value kept past the iteration — --shape,
        // and now --sizes — was read back from freed storage. Short values survived on the
        // small-string buffer by luck.)
        auto val = [&](const char* k) -> const char* {
            size_t kl = strlen(k);

            if (strncmp(a, k, kl) == 0 && a[kl] != '\0')
                return a + kl;

            return nullptr;
        };

        if (const char* v = val("--parts="))
            nparts = atoi(v);
        else if (const char* v = val("--pw="))
            pw = atof(v);
        else if (const char* v = val("--ph="))
            ph = atof(v);
        else if (const char* v = val("--sheets="))
            nsheets = atoi(v);
        else if (const char* v = val("--sw="))
            sw = atof(v);
        else if (const char* v = val("--sh="))
            sh = atof(v);
        else if (const char* v = val("--sw2="))
            sw2 = atof(v); // size of sheets 1..n-1 (default = sheet 0)
        else if (const char* v = val("--sh2="))
            sh2 = atof(v);
        else if (const char* v = val("--iters="))
            iters = atoll(v);
        else if (const char* v = val("--maxsheets="))
            maxSheetsArg = atoi(v);
        else if (const char* v = val("--starts="))
            nstarts = atoi(v);
        else if (const char* v = val("--poles="))
            poles = atoi(v);
        else if (const char* v = val("--compact="))
            compact = atoi(v);
        else if (const char* v = val("--fit="))
            fitmode = atoi(v);
        else if (const char* v = val("--holes="))
            holes = atoi(v);
        else if (const char* v = val("--rots="))
            rots = atoi(v);
        else if (const char* v = val("--seed="))
            seed = atoi(v);
        else if (const char* v = val("--cancel_ms="))
            g_cancel_after_ms = (DWORD)atoi(v);
        else if (const char* v = val("--shape="))
            shape = v; // rect | mixed | ell | u | c
        else if (const char* v = val("--frames="))
            nframes = atoi(v);
        else if (const char* v = val("--fhole="))
            fhole = atof(v);
        else if (const char* v = val("--fshape="))
            fshape = v; // rect | u  (cavity shape)
        else if (const char* v = val("--t="))
            wallt = atof(v);
        else if (const char* v = val("--cl="))
            clear = atof(v);
        else if (const char* v = val("--svoid="))
            svoid = atof(v);
        else if (const char* v = val("--svoidsheet="))
            svoidsheet = atoi(v);
        else if (const char* v = val("--scale="))
            scale = atof(v);
        else if (const char* v = val("--poke="))
            poke = atof(v);
        else if (const char* v = val("--shift="))
            shift = atof(v);
        else if (const char* v = val("--dropinvalid="))
            dropinvalid = atoi(v);
        else if (const char* v = val("--sizes="))
            sizes = v; // WxH,WxH,... per sheet (cycled)
        else if (const char* v = val("--dump="))
            dump = v; // write raw placements for an exact A/B
        else if (const char* v = val("--dll="))
            dll = v;
        else if (const char* v = val("--outline="))
            outline = v;
        else if (const char* v = val("--sholes="))
            sholes = v;
        else if (const char* v = val("--json="))
            jsonp = v;
        else if (const char* v = val("--threads="))
            nthreads = atoi(v);
    }

    if (scale <= 0)
        scale = 1.0;

    pw *= scale;
    ph *= scale;
    sw *= scale;
    sh *= scale;

    if (sw2 > 0)
        sw2 *= scale;

    if (sh2 > 0)
        sh2 *= scale;

    if (wallt > 0)
        wallt *= scale;

    clear *= scale;
    // Defect injection + A/B switches go in as env before the first np_nest call (the DLL reads
    // them there).
    {
        char b[64];
        snprintf(
            b,
            sizeof b,
            "%.6f",
            poke
        );
        set_env("NP_TEST_POKE", b);
    }
    {
        char b[64];
        snprintf(
            b,
            sizeof b,
            "%.6f",
            shift
        );
        set_env("NP_TEST_SHIFT", b);
    }

    if (dropinvalid >= 0) {
        char b[16];
        snprintf(
            b,
            sizeof b,
            "%d",
            dropinvalid
        );
        set_env("NP_DROP_INVALID", b);
    }

    HMODULE h = LoadLibraryA(dll);

    if (!h) {
        std::cerr << "LoadLibrary failed (" << GetLastError() << ") for " << dll << "\n";
        return 2;
    }

    np_nest_fn np_nest = (np_nest_fn)GetProcAddress(h, "np_nest");

    if (!np_nest) {
        std::cerr << "np_nest not exported\n";
        return 2;
    }

    g_np_cancel = (np_cancel_fn)GetProcAddress(h, "np_cancel");
    {
        np_cancel_reset_fn r = (np_cancel_reset_fn)GetProcAddress(h, "np_cancel_reset");

        if (r)
            r();
    }

    // ---- parts in their own coordinates
    // local[i]: the outline for the solver. pieces[i]: the same in convex pieces, without the hole.
    // holeRing[i]: its hole.
    std::vector<int> pvc(nparts);
    std::vector<double> pxy;
    pxy.reserve((size_t)nparts * 16);
    std::vector<Poly> local(nparts);
    std::vector<std::vector<Poly>> pieces(nparts);
    std::vector<Poly> holeRing(nparts);
    // The hole in convex pieces too: the overlap is measured with a convex clipper.
    std::vector<std::vector<Poly>> holePieces(nparts);
    bool is_ell = (strcmp(shape, "ell") == 0);
    bool is_mixed = (strcmp(shape, "mixed") == 0);
    bool is_u = (strcmp(shape, "u") == 0);
    bool is_c = (strcmp(shape, "c") == 0);
    bool ucav = (strcmp(fshape, "u") == 0);
    // Geometry of the frame cavity, shared by the frame parts and (for --fshape=u) by their
    // children.
    double FW = 2.4 * pw;
    double FH = 2.4 * ph;
    double chw = fhole * pw;
    double chh = fhole * ph;
    double cx0 = 0.5 * (FW - chw);
    double cy0 = 0.5 * (FH - chh);
    double cx1 = cx0 + chw;
    double cy1 = cy0 + chh;
    // cavity wall thickness
    double ut;

    if (wallt > 0)
        ut = wallt;
    else
        ut = 0.3 * std::min(chw, chh);

    if (ut > 0.45 * std::min(chw, chh))
        ut = 0.45 * std::min(chw, chh);

    if (clear >= 0.45 * ut)
        clear = 0.45 * ut; // legs must survive the inset

    if (nframes > nparts)
        nframes = nparts;

    const bool is_varied = (strcmp(shape, "varied") == 0);

    for (int i = 0; i < nparts; ++i) {
        double w = pw;
        double hh = ph;

        if (is_mixed) {
            double f = 0.5 + 0.5 * ((i % 4) / 3.0);
            w = pw * f;
            hh = ph * (1.5 - 0.5 * ((i % 3) / 2.0));
        }

        if (is_varied) {
            // per-part kind cycle (frames, if any, come first and are unaffected)
            int kd = i % 6;
            is_ell = (kd == 1);
            is_u = (kd == 2);
            is_c = (kd == 3);

            if (kd == 0) {
                w = 1.6 * pw;
                hh = 1.6 * ph;
            } else if (kd == 1) {
                w = 1.2 * pw;
                hh = 1.2 * ph;
            } else if (kd == 3) {
                w = 0.8 * pw;
                hh = 0.8 * ph;
            } else if (kd == 4) {
                w = 0.5 * pw;
                hh = 0.5 * ph;
            } else if (kd == 5) {
                w = 2.2 * pw;
                hh = 0.35 * ph;
            }
        }

        if (i < nframes) {
            // FRAME: outer 2.4x the nominal part with a centred hole 1.15x it, so a plain pw x ph
            // part fits inside the hole with real clearance (fill_cavities needs child area < hole
            // area and the child's rotated bbox to fit the hole bbox).
            local[i] = make_rect(
                0,
                0,
                FW,
                FH
            );

            if (ucav) {
                // U-shaped CAVITY (channel opening up). The material is the outer rect minus the U,
                // which includes the block BETWEEN the U's legs — so a child seated in the U still
                // measures zero overlap against the host, exactly like the rectangular case.
                holeRing[i].clear();
                holeRing[i].push_back(P2{cx0, cy0});
                holeRing[i].push_back(P2{cx1, cy0});
                holeRing[i].push_back(P2{cx1, cy1});
                holeRing[i].push_back(P2{cx1 - ut, cy1});
                holeRing[i].push_back(P2{cx1 - ut, cy0 + ut});
                holeRing[i].push_back(P2{cx0 + ut, cy0 + ut});
                holeRing[i].push_back(P2{cx0 + ut, cy1});
                holeRing[i].push_back(P2{cx0, cy1});
                holePieces[i].push_back(make_rect(
                    cx0,
                    cy0,
                    chw,
                    ut
                )); // base
                holePieces[i].push_back(make_rect(
                    cx0,
                    cy0 + ut,
                    ut,
                    chh - ut
                )); // left leg
                holePieces[i].push_back(make_rect(
                    cx1 - ut,
                    cy0 + ut,
                    ut,
                    chh - ut
                )); // right leg
                pieces[i].push_back(make_rect(
                    0,
                    0,
                    FW,
                    cy0
                )); // bottom band
                pieces[i].push_back(make_rect(
                    0,
                    cy1,
                    FW,
                    FH - cy1
                )); // top band
                pieces[i].push_back(make_rect(
                    0,
                    cy0,
                    cx0,
                    chh
                )); // left band
                pieces[i].push_back(make_rect(
                    cx1,
                    cy0,
                    FW - cx1,
                    chh
                )); // right band
                pieces[i].push_back(make_rect(
                    cx0 + ut,
                    cy0 + ut,
                    chw - 2 * ut,
                    chh - ut
                )); // block in the channel
            } else {
                holeRing[i] = make_rect(
                    cx0,
                    cy0,
                    chw,
                    chh
                );
                holePieces[i].push_back(holeRing[i]);
                // the four MATERIAL bands (outer rect minus the hole), disjoint and convex
                pieces[i].push_back(make_rect(
                    0,
                    0,
                    FW,
                    cy0
                )); // bottom band
                pieces[i].push_back(make_rect(
                    0,
                    cy1,
                    FW,
                    FH - cy1
                )); // top band
                pieces[i].push_back(make_rect(
                    0,
                    cy0,
                    cx0,
                    chh
                )); // left band
                pieces[i].push_back(make_rect(
                    cx1,
                    cy0,
                    FW - cx1,
                    chh
                )); // right band
            }

            pvc[i] = (int)local[i].size();

            for (size_t k = 0; k < local[i].size(); ++k) {
                pxy.push_back(local[i][k].x);
                pxy.push_back(local[i][k].y);
            }

            continue;
        }

        if (ucav && nframes > 0) {
            // The U that fits the hole with `clear` on every side.
            double x0 = cx0 + clear;
            double x1 = cx1 - clear;
            double y0 = cy0 + clear;
            double y1 = cy1 - clear;
            double i0 = cx0 + ut - clear;
            double i1 = cx1 - ut + clear;
            double iy = cy0 + ut - clear;
            local[i].clear();
            local[i].push_back(P2{x0, y0});
            local[i].push_back(P2{x1, y0});
            local[i].push_back(P2{x1, y1});
            local[i].push_back(P2{i1, y1});
            local[i].push_back(P2{i1, iy});
            local[i].push_back(P2{i0, iy});
            local[i].push_back(P2{i0, y1});
            local[i].push_back(P2{x0, y1});
            pieces[i].push_back(make_rect(
                x0,
                y0,
                x1 - x0,
                iy - y0
            )); // base
            pieces[i].push_back(make_rect(
                x0,
                iy,
                i0 - x0,
                y1 - iy
            )); // left leg
            pieces[i].push_back(make_rect(
                i1,
                iy,
                x1 - i1,
                y1 - iy
            )); // right leg
        } else if (is_u || is_c) {
            // CONCAVE profile whose AREA CENTROID LIES OUTSIDE THE MATERIAL — the family every
            // earlier shape here missed, and the one a shrink-toward-the-centroid gets wrong.
            double t;

            if (wallt > 0)
                t = wallt;
            else
                t = 0.3 * std::min(w, hh);

            if (t > 0.45 * std::min(w, hh))
                t = 0.45 * std::min(w, hh);

            local[i].clear();

            if (is_u) { // channel opens upward
                local[i].push_back(P2{0, 0});
                local[i].push_back(P2{w, 0});
                local[i].push_back(P2{w, hh});
                local[i].push_back(P2{w - t, hh});
                local[i].push_back(P2{w - t, t});
                local[i].push_back(P2{t, t});
                local[i].push_back(P2{t, hh});
                local[i].push_back(P2{0, hh});
                pieces[i].push_back(make_rect(
                    0,
                    0,
                    w,
                    t
                )); // base
                pieces[i].push_back(make_rect(
                    0,
                    t,
                    t,
                    hh - t
                )); // left leg
                pieces[i].push_back(make_rect(
                    w - t,
                    t,
                    t,
                    hh - t
                ));  // right leg
            } else { // C: opens to the right
                local[i].push_back(P2{0, 0});
                local[i].push_back(P2{w, 0});
                local[i].push_back(P2{w, t});
                local[i].push_back(P2{t, t});
                local[i].push_back(P2{t, hh - t});
                local[i].push_back(P2{w, hh - t});
                local[i].push_back(P2{w, hh});
                local[i].push_back(P2{0, hh});
                pieces[i].push_back(make_rect(
                    0,
                    0,
                    t,
                    hh
                )); // spine
                pieces[i].push_back(make_rect(
                    t,
                    0,
                    w - t,
                    t
                )); // bottom arm
                pieces[i].push_back(make_rect(
                    t,
                    hh - t,
                    w - t,
                    t
                )); // top arm
            }
        } else if (is_ell) {
            // concave L: the pole surrogate covers concave shapes worst, so this is the stress case
            double a = w * 0.4;
            double b = hh * 0.4;
            local[i].clear();
            local[i].push_back(P2{0, 0});
            local[i].push_back(P2{w, 0});
            local[i].push_back(P2{w, b});
            local[i].push_back(P2{a, b});
            local[i].push_back(P2{a, hh});
            local[i].push_back(P2{0, hh});
            pieces[i].push_back(make_rect(
                0,
                0,
                w,
                b
            ));
            pieces[i].push_back(make_rect(
                0,
                b,
                a,
                hh - b
            ));
        } else {
            local[i] = make_rect(
                0,
                0,
                w,
                hh
            );
            pieces[i].push_back(local[i]);
        }

        pvc[i] = (int)local[i].size();

        for (size_t k = 0; k < local[i].size(); ++k) {
            pxy.push_back(local[i][k].x);
            pxy.push_back(local[i][k].y);
        }
    }

    std::vector<int> prot(nparts, 0); // 0 = free continuous rotation (the component default)

    // ---- sheets: tiled left-to-right with a gap, like nest_sheets' copy grid --------------------
    std::vector<int> sovc(nsheets, 4);
    std::vector<double> soxy;
    soxy.reserve((size_t)nsheets * 8);
    std::vector<P2> sheetOrigin(nsheets);
    std::vector<Poly> sheetPoly(nsheets);
    double gap = 0.3 * sw;

    if (sw2 <= 0)
        sw2 = sw;

    if (sh2 <= 0)
        sh2 = sh;

    // --sizes gives every sheet its own W x H (cycled if fewer entries than sheets). Three or more
    // DISTINCT widths is what actually exercises per-sheet column geometry; --sw/--sw2 only ever
    // produces two, and past sheet 0 the tail is uniform again, which hides banding defects.
    std::vector<P2> sizeList;

    if (sizes && *sizes) {
        const char* p = sizes;

        while (*p) {
            double w = atof(p);
            const char* x = strchr(p, 'x');
            double hgt;

            if (x)
                hgt = atof(x + 1);
            else
                hgt = w;

            sizeList.push_back(P2{w * scale, hgt * scale});
            const char* c = strchr(p, ',');

            if (!c)
                break;

            p = c + 1;
        }
    }

    std::vector<Poly> sheetOutline(nsheets); // TRUE outline (== sheetPoly unless --outline)
    double maxw_all = sw;

    for (size_t q = 0; q < sizeList.size(); ++q)
        maxw_all = std::max(maxw_all, sizeList[q].x);

    if (sw2 > maxw_all)
        maxw_all = sw2;

    for (int s = 0; s < nsheets; ++s) {
        double w;

        if (s == 0)
            w = sw;
        else
            w = sw2;

        double hgt;

        if (s == 0)
            hgt = sh;
        else
            hgt = sh2;

        if (!sizeList.empty()) {
            w = sizeList[(size_t)s % sizeList.size()].x;
            hgt = sizeList[(size_t)s % sizeList.size()].y;
        }

        double ox = s * (sw + gap);
        double oy = 0.0; // unchanged origins (dumps stay comparable)
        sheetOrigin[s] = P2{ox, oy};
        sheetPoly[s] = make_rect(
            ox,
            oy,
            w,
            hgt
        );
        sheetOutline[s] = irregular_outline(
            outline,
            ox,
            oy,
            w,
            hgt
        );
        sovc[s] = (int)sheetOutline[s].size();

        for (const P2& v : sheetOutline[s]) {
            soxy.push_back(v.x);
            soxy.push_back(v.y);
        }
    }

    // A keep-out in the middle of a sheet. Keep-outs belong to one sheet: a part moved to another
    // sheet of the same size must still be checked against its own.
    std::vector<int> shc(nsheets, 0);
    std::vector<int> hvc;
    std::vector<double> hxy;
    std::vector<std::vector<Poly>> sheetVoids(
        nsheets
    ); // world coords, for the independent measurement

    if (svoid > 0.0) {
        if (svoid > 0.999)
            svoid = 0.999;

        double f = std::sqrt(svoid);

        for (int s = 0; s < nsheets; ++s) {
            if (svoidsheet >= 0 && s != svoidsheet)
                continue;

            double W = sheetPoly[s][2].x - sheetPoly[s][0].x;
            double H = sheetPoly[s][2].y - sheetPoly[s][0].y;
            double vw = f * W;
            double vh = f * H;
            Poly v = make_rect(
                sheetPoly[s][0].x + 0.5 * (W - vw),
                sheetPoly[s][0].y + 0.5 * (H - vh),
                vw,
                vh
            );
            sheetVoids[s].push_back(v);
            shc[s] = 1;
        }
    }

    // TRUE interior holes (--sholes) and the outline FRAME keep-outs (--outline): both are
    // keep-outs for the engine; the frame pieces are convex trapezoids, so the convex-clip
    // measurement below stays exact.
    std::vector<std::vector<Poly>> trueHoles(nsheets);

    for (int s = 0; s < nsheets; ++s) {
        double W = sheetPoly[s][2].x - sheetPoly[s][0].x;
        double H = sheetPoly[s][2].y - sheetPoly[s][0].y;
        double ox = sheetPoly[s][0].x;
        double oy = sheetPoly[s][0].y;

        if (sholes && (strcmp(sholes, "circ") == 0 || strcmp(sholes, "both") == 0)) {
            Poly c;
            double r = 0.12 * std::min(W, H);
            double cx = ox + 0.3 * W;
            double cy = oy + 0.5 * H;

            for (int k = 0; k < 32; ++k) {
                double a = 6.283185307179586 * k / 32.0;
                c.push_back(P2{cx + r * std::cos(a), cy + r * std::sin(a)});
            }

            trueHoles[s].push_back(c);
        }

        if (sholes && (strcmp(sholes, "rect") == 0 || strcmp(sholes, "both") == 0))
            trueHoles[s].push_back(make_rect(
                ox + 0.7 * W - 0.075 * W,
                oy + 0.35 * H - 0.1 * H,
                0.15 * W,
                0.2 * H
            ));

        for (size_t k = 0; k < trueHoles[s].size(); ++k) {
            sheetVoids[s].push_back(trueHoles[s][k]);
            shc[s]++;
        }

        std::vector<Poly> frame = frame_keepouts(sheetOutline[s]);

        for (size_t k = 0; k < frame.size(); ++k) {
            sheetVoids[s].push_back(frame[k]);
            shc[s]++;
        }
    }

    for (int s = 0; s < nsheets; ++s)
        for (size_t k = 0; k < sheetVoids[s].size(); ++k) {
            hvc.push_back((int)sheetVoids[s][k].size());

            for (size_t v = 0; v < sheetVoids[s][k].size(); ++v) {
                hxy.push_back(sheetVoids[s][k][v].x);
                hxy.push_back(sheetVoids[s][k][v].y);
            }
        }

    if (hvc.empty()) {
        hvc.push_back(0);
        hxy.push_back(0.0);
    } // never hand the ABI a null data pointer

    // part_hole_* ABI arrays, part-major (same marshalling as NestPhysicsWrapper).
    std::vector<int> phc(nparts, 0);
    std::vector<int> phvc;
    std::vector<double> phxy;

    for (int i = 0; i < nparts; ++i) {
        if (holeRing[i].empty())
            continue;

        phc[i] = 1;
        phvc.push_back((int)holeRing[i].size());

        for (size_t k = 0; k < holeRing[i].size(); ++k) {
            phxy.push_back(holeRing[i][k].x);
            phxy.push_back(holeRing[i][k].y);
        }
    }

    if (phvc.empty()) {
        phvc.push_back(0);
        phxy.push_back(0.0);
    } // never hand the ABI a null data pointer

    NpParams np{};
    np.num_rotations = rots;
    np.spacing = 0.0;
    np.simplify_tolerance = 0.0;
    np.seed = seed;
    np.time_budget_secs = 0;
    np.iter_budget = iters;
    np.iter_mode = 1;

    // component: nsheet>0 ? nsheet : 6
    if (maxSheetsArg >= 0)
        np.max_sheets = maxSheetsArg;
    else
        np.max_sheets = nsheets;

    np.n_starts = nstarts;
    np.part_holes_mode = holes;
    np.pole_max = poles;
    np.final_compact = compact;
    np.fit_mode = fitmode;
    np.n_threads = nthreads;

    std::vector<double> otx(nparts);
    std::vector<double> oty(nparts);
    std::vector<double> oang(nparts);
    std::vector<int> osid(nparts);
    int nsheets_used = 0;

    std::cout << "== np_nest: " << nparts << " parts " << std::defaultfloat << std::setprecision(6)
              << pw << "x" << std::defaultfloat << std::setprecision(6) << ph << " shape=" << shape
              << " (" << nframes << " frame, cavity=" << fshape << ") | " << nsheets << " sheets "
              << std::defaultfloat << std::setprecision(6) << sw << "x" << std::defaultfloat
              << std::setprecision(6) << sh << " (later " << std::defaultfloat
              << std::setprecision(6) << sw2 << "x" << std::defaultfloat << std::setprecision(6)
              << sh2 << ") | scale=" << std::defaultfloat << std::setprecision(6) << scale
              << " | iters=" << (long long)iters << " max_sheets=" << np.max_sheets
              << " starts=" << nstarts << " compact=" << compact << " fit=" << fitmode
              << " holes=" << holes << " poles=" << poles << " rots=" << rots << " seed=" << seed
              << "\n";

    if (ucav && nframes > 0)
        std::cout << "   U-cavity: " << std::defaultfloat << std::setprecision(6) << chw << "x"
                  << std::defaultfloat << std::setprecision(6) << chh << ", wall "
                  << std::defaultfloat << std::setprecision(6) << ut
                  << ", child = cavity inset by cl=" << std::defaultfloat << std::setprecision(6)
                  << clear << " on every wall\n";

    if (svoid > 0.0)
        std::cout << "   sheet keep-out: " << std::fixed << std::setprecision(1) << 100.0 * svoid
                  << "% of the area of sheet "
                  << (svoidsheet < 0 ? "EVERY" : (svoidsheet == 0 ? "0" : "N")) << "\n";

    if (!sizeList.empty()) {
        std::cout << "   per-sheet sizes:";

        for (int s = 0; s < nsheets; ++s)
            std::cout << " [" << s << "]=" << std::defaultfloat << std::setprecision(6)
                      << sheetPoly[s][2].x - sheetPoly[s][0].x << "x" << std::defaultfloat
                      << std::setprecision(6) << sheetPoly[s][2].y - sheetPoly[s][0].y;

        std::cout << "\n";
    }

    if (poke > 0 || shift > 0 || dropinvalid >= 0)
        std::cout << "   (INJECTED: NP_TEST_POKE=" << std::defaultfloat << std::setprecision(6)
                  << poke << " NP_TEST_SHIFT=" << std::defaultfloat << std::setprecision(6) << shift
                  << " NP_DROP_INVALID="
                  << (dropinvalid >= 0 ? (dropinvalid ? "1" : "0") : "default") << ")\n";

    if (g_cancel_after_ms > 0) {
        std::cout << "   (ESC simulation: np_cancel() after " << (unsigned long)g_cancel_after_ms
                  << " ms — the component publishes this snapshot)\n";
        start_cancel_timer();
    }

    DWORD t0 = GetTickCount();
    int rc = np_nest(
        nparts,
        pvc.data(),
        pxy.data(),
        prot.data(),
        nsheets,
        sovc.data(),
        soxy.data(),
        shc.data(),
        hvc.data(),
        hxy.data(),
        phc.data(),
        phvc.data(),
        phxy.data(),
        &np,
        otx.data(),
        oty.data(),
        oang.data(),
        osid.data(),
        &nsheets_used
    );
    DWORD t1 = GetTickCount();
    std::cout << "   rc=" << rc << "  n_sheets_used=" << nsheets_used << "  wall=" << std::fixed
              << std::setprecision(1) << (t1 - t0) / 1000.0 << "s\n";
    int q_ovl = -1;
    int q_oob = -1;
    int q_unp = -1;
    int q_can = -1;
    int q_dem = -1;
    int q_clean = -1;
    int q_have = 0;

    if (np_last_quality_fn q = (np_last_quality_fn)GetProcAddress(h, "np_last_quality")) {
        q_clean =
            q(&q_ovl,
                &q_oob,
                &q_unp,
                &q_can,
                &q_dem);
        q_have = 1;
        std::cout << "   ENGINE SELF-REPORT (np_last_quality): clean=" << q_clean
                  << " overlap_pairs=" << q_ovl << " out_of_bounds=" << q_oob
                  << " unplaced=" << q_unp << " cancelled=" << q_can << " demoted=" << q_dem
                  << "\n";
    } else
        std::cout << "   ENGINE SELF-REPORT: np_last_quality not exported (old DLL)\n";

    // Raw ABI output, full precision — the artefact an A/B against another build diffs. Anything
    // that is supposed to leave uniform-sheet layouts untouched must produce a byte-identical file
    // here.
    if (dump) {
        if (FILE* f = fopen(dump, "w")) {
            fprintf(f, "n_sheets_used %d\n", nsheets_used);

            for (int i = 0; i < nparts; ++i)
                fprintf(
                    f,
                    "%d sheet=%d tx=%.17g ty=%.17g ang=%.17g\n",
                    i,
                    osid[i],
                    otx[i],
                    oty[i],
                    oang[i]
                );

            fclose(f);
        } else
            std::cerr << "could not write dump " << dump << "\n";
    }

    // ---- reassemble world placements exactly like NpRun.PartTransform ---------------------------
    std::vector<Poly> world(nparts);
    std::vector<std::vector<Poly>> wpieces(nparts);
    std::vector<std::vector<Poly>> wholes(
        nparts
    ); // each frame's hole, in world coords, CONVEX pieces
    std::vector<int> placed_sid(nparts, -1);
    int placed = 0;
    int unplaced = 0;
    std::map<int, int> per_sheet;

    for (int i = 0; i < nparts; ++i) {
        int sid = osid[i];

        if (sid < 0 || sid >= nsheets) {
            ++unplaced;
            continue;
        }

        ++placed;
        per_sheet[sid]++;
        placed_sid[i] = sid;
        double c = std::cos(oang[i]);
        double s = std::sin(oang[i]);
        double dx = otx[i] + sheetOrigin[sid].x;
        double dy = oty[i] + sheetOrigin[sid].y;
        auto xf = [&](const Poly& p) {
            Poly w;
            w.reserve(p.size());

            for (size_t k = 0; k < p.size(); ++k) // rotate about origin, + tx,ty, + sheet origin
                w.push_back(P2{c * p[k].x - s * p[k].y + dx, s * p[k].x + c * p[k].y + dy});

            return w;
        };
        world[i] = xf(local[i]);

        for (size_t k = 0; k < pieces[i].size(); ++k)
            wpieces[i].push_back(xf(pieces[i][k]));

        for (size_t k = 0; k < holePieces[i].size(); ++k)
            wholes[i].push_back(xf(holePieces[i][k]));
    }

    std::cout << "   placed=" << placed << "  unplaced=" << unplaced
              << "  distinct sheets=" << (int)per_sheet.size() << "\n";
    std::cout << "   per-sheet:";

    for (int s = 0; s < nsheets; ++s)
        std::cout << " [" << s << "]=" << (per_sheet.count(s) ? per_sheet[s] : 0);

    std::cout << "\n";
    { // USED WIDTH per sheet (max x of its parts, sheet-local): the secondary objective of fit 0 / fit 2
        // (a narrower last sheet leaves a usable remnant). total = sum over used sheets.
        std::vector<double> uw(nsheets, 0.0);

        for (int i = 0; i < nparts; ++i) {
            int sid = placed_sid[i];

            if (sid < 0)
                continue;

            for (const P2& p : world[i])
                uw[sid] = std::max(uw[sid], p.x - sheetOrigin[sid].x);
        }

        double tot = 0.0;
        double last = 0.0;

        for (int s = 0; s < nsheets; ++s)
            if (uw[s] > 0.0) {
                tot += uw[s];
                last = uw[s];
            }

        std::cout << "   USEDWIDTH total=" << std::fixed << std::setprecision(1) << tot
                  << " last=" << std::fixed << std::setprecision(1) << last << "\n";
    }

    // Every threshold below is expressed as a FRACTION of one part's area / one sheet's span, never
    // as an absolute number of model units — otherwise the harness would itself be scale-blind and
    // could not check that the engine is not (which is one of the things it is here to check).
    double part_area = 0.0;
    double placed_area = 0.0;
    std::vector<double> area_of(nparts, 0.0);

    for (int i = 0; i < nparts; ++i) {
        for (size_t u = 0; u < pieces[i].size(); ++u)
            area_of[i] += poly_area(pieces[i][u]);

        part_area = std::max(part_area, area_of[i]);

        if (placed_sid[i] >= 0)
            placed_area += area_of[i];
    }

    const double NOISE =
        1e-4 * part_area; // 0.01% of the biggest part: f32 round-off lives far below
    // Touching is wanted. The solver shrinks each part by a thousandth before its check, so the
    // same is allowed here.
    const double OVERLAP_EPS_FRAC = 1e-3;

    // ---- overlap on the same sheet; a part in the hole of a frame gives 0
    double ovl = 0.0;
    double ovl_grazing = 0.0;
    int ovl_pairs = 0;
    double worst = 0.0;
    int wi = -1;
    int wj = -1;

    for (int i = 0; i < nparts; ++i) {
        if (placed_sid[i] < 0)
            continue;

        for (int j = i + 1; j < nparts; ++j) {
            if (placed_sid[j] != placed_sid[i])
                continue;

            double a = 0.0;

            for (size_t u = 0; u < wpieces[i].size(); ++u)
                for (size_t v = 0; v < wpieces[j].size(); ++v)
                    a += inter_area(wpieces[i][u], wpieces[j][v]);

            if (a > OVERLAP_EPS_FRAC * std::min(area_of[i], area_of[j])) {
                ovl += a;
                ++ovl_pairs;

                if (a > worst) {
                    worst = a;
                    wi = i;
                    wj = j;
                }
            } else
                ovl_grazing +=
                    a; // below the engine's contracted tolerance: contact, not interpenetration
        }
    }

    // ---- out-of-bounds area + max linear excursion past the sheet edge --------------------------
    // `oob_rel` is the excursion as a fraction of the sheet's own span: THAT is the number that
    // must match across --scale, and the number an absolute model-unit tolerance in the engine
    // cannot see.
    double oob = 0.0;
    int oob_parts = 0;
    double oob_depth = 0.0;
    double oob_rel = 0.0;

    for (int i = 0; i < nparts; ++i) {
        if (placed_sid[i] < 0)
            continue;

        const Poly& S = sheetPoly[placed_sid[i]];
        double sx0 = S[0].x;
        double sy0 = S[0].y;
        double sx1 = S[2].x;
        double sy1 = S[2].y;
        double inside = 0.0;
        double a = 0.0;

        for (size_t u = 0; u < wpieces[i].size(); ++u) {
            inside += inter_area(wpieces[i][u], S);
            a += poly_area(wpieces[i][u]);
        }

        double d = a - inside;
        double dep = 0.0;

        for (const P2& v : world[i]) {
            dep = std::max(dep, sx0 - v.x);
            dep = std::max(dep, v.x - sx1);
            dep = std::max(dep, sy0 - v.y);
            dep = std::max(dep, v.y - sy1);
        }

        oob_depth = std::max(oob_depth, dep);
        oob_rel = std::max(oob_rel, dep / std::max(1e-30, (sx1 - sx0) + (sy1 - sy0)));

        if (d > NOISE) {
            oob += d;
            ++oob_parts;
        }
    }

    // ---- parts on the keep-out of the sheet they were reported on, as a share of their area
    double void_area = 0.0;
    double void_worst_frac = 0.0;
    int void_parts = 0;

    for (int i = 0; i < nparts; ++i) {
        if (placed_sid[i] < 0 || area_of[i] <= 0)
            continue;

        double a = 0.0;

        for (size_t k = 0; k < sheetVoids[placed_sid[i]].size(); ++k)
            for (size_t u = 0; u < wpieces[i].size(); ++u)
                a += inter_area(wpieces[i][u], sheetVoids[placed_sid[i]][k]);

        if (a > OVERLAP_EPS_FRAC * area_of[i]) {
            void_area += a;
            ++void_parts;
        }

        void_worst_frac = std::max(void_worst_frac, a / area_of[i]);
    }

    std::cout << "   OVERLAP  total=" << std::defaultfloat << std::setprecision(6) << ovl << " ("
              << std::fixed << std::setprecision(5) << 100.0 * ovl / part_area
              << "% of one part) pairs=" << ovl_pairs << " worst=" << std::defaultfloat
              << std::setprecision(6) << worst << " (" << wi << "," << wj
              << ") grazing=" << std::defaultfloat << std::setprecision(6) << ovl_grazing << "\n";
    std::cout << "   OUTOFBND total=" << std::defaultfloat << std::setprecision(6) << oob
              << " over " << oob_parts << " part(s), max edge excursion=" << std::defaultfloat
              << std::setprecision(6) << oob_depth << " units (" << std::defaultfloat
              << std::setprecision(3) << 100.0 * oob_rel << "% of the sheet span)\n";

    if (svoid > 0.0)
        std::cout << "   SHEETVOID " << void_parts
                  << " part(s) sitting on their sheet's keep-out, area=" << std::defaultfloat
                  << std::setprecision(6) << void_area << ", worst part " << std::fixed
                  << std::setprecision(1) << 100.0 * void_worst_frac << "% inside it\n";

    // Utilisation over the sheets actually used, summing each part's REAL area (frames are mostly
    // hole) and each used sheet's OWN size — the old "placed x biggest part / sheet-0 area" was
    // meaningless for mixed part or mixed sheet sizes.
    double used_sheet_area = 0.0;

    for (std::map<int, int>::const_iterator it = per_sheet.begin(); it != per_sheet.end(); ++it) {
        used_sheet_area += poly_area(sheetOutline[it->first]);

        for (size_t k = 0; k < trueHoles[it->first].size(); ++k)
            used_sheet_area -= poly_area(trueHoles[it->first][k]);
    }

    std::cout << "   utilisation on used sheets = " << std::fixed << std::setprecision(1)
              << 100.0 * placed_area / std::max(1e-30, used_sheet_area) << "%\n";

    // ---- parts in holes: wholly inside is right, across the border is an error. Without the count, "no overlap" could also
    // mean that no part went into a hole.
    int nested_in = 0;
    int nested_straddle = 0;
    double worst_straddle = 0.0;

    for (int j = 0; j < nparts; ++j) {
        if (placed_sid[j] < 0 || area_of[j] <= 0)
            continue;

        double best_in = 0.0;

        for (int i = 0; i < nparts; ++i) {
            if (i == j || placed_sid[i] != placed_sid[j] || wholes[i].empty())
                continue;

            double inside = 0.0;

            for (size_t v = 0; v < wholes[i].size(); ++v) // hole handed over in CONVEX pieces
                for (size_t u = 0; u < wpieces[j].size(); ++u)
                    inside += inter_area(wpieces[j][u], wholes[i][v]);

            best_in = std::max(best_in, inside);
        }

        double frac = best_in / area_of[j];

        if (frac > 0.999)
            ++nested_in;
        else if (frac > 1e-6) {
            ++nested_straddle;
            worst_straddle = std::max(worst_straddle, frac);
        }
    }

    if (nframes > 0) {
        std::cout << "   HOLE-NEST: " << nested_in << " part(s) fully inside another part's hole, "
                  << nested_straddle << " straddling a hole wall"
                  << (nested_straddle ? "" : " (worst straddle n/a)") << "\n";

        if (nested_straddle)
            std::cout << "              worst straddling part is " << std::fixed
                      << std::setprecision(1) << 100.0 * worst_straddle << "% inside the hole\n";

        // The one sentence the U-cavity regression turns on: an independent, engine-free statement
        // that the child really is wholly inside the (non-convex) cavity with no material overlap
        // anywhere.
        std::cout << "   GROUND TRUTH: child wholly inside host hole = "
                  << (nested_in > 0 ? "YES" : "NO") << " (material overlap pairs = " << ovl_pairs
                  << ")\n";
    }

    // ---- ACCOUNTING: every input part must have exactly one outcome -----------------------------
    // The ESC/cancel path on mixed-size sheets is the case this guards: parts deferred to a taller
    // sheet must come back visibly UNPLACED, never vanish from both columns.
    std::cout << "   ACCOUNTING: placed=" << placed << " + unplaced=" << unplaced << " = "
              << placed + unplaced << " of " << nparts << " input part(s) -> "
              << ((placed + unplaced == nparts) ? "ALL ACCOUNTED FOR" : "*** PARTS LOST ***")
              << "\n";

    // ---- GATE CHECK: engine self-report vs this harness's independent measurement ---------------
    // Both columns describe the SAME final layout. A disagreement is a defect in the gate, whichever way
    // it points: over-reporting (crying wolf on a legal hole-nest) is as bad as under-reporting.
    int gate_bad = 0;

    if (q_have) {
        bool ovl_agree = ((q_ovl > 0) == (ovl_pairs > 0));
        // The solver counts parts outside the sheet and parts on a keep-out together.
        int harness_unusable = oob_parts + void_parts;
        bool oob_agree = ((q_oob > 0) == (harness_unusable > 0));
        bool unp_agree = (q_unp == unplaced);

        if (!ovl_agree || !oob_agree || !unp_agree)
            gate_bad = 1;
        else
            gate_bad = 0;

        std::cout << "   GATE CHECK: overlap engine=" << q_ovl << " harness=" << ovl_pairs << " ["
                  << (ovl_agree ? "agree" : "DISAGREE")
                  << "] | off-sheet-or-on-keepout engine=" << q_oob
                  << " harness=" << harness_unusable << " (oob " << oob_parts << " + keepout "
                  << void_parts << ") [" << (oob_agree ? "agree" : "DISAGREE")
                  << "] | unplaced engine=" << q_unp << " harness=" << unplaced << " ["
                  << (unp_agree ? "agree" : "DISAGREE") << "] | demoted=" << q_dem << "\n";

        // A push that is smaller than the distance around the part breaks nothing. Say so: the case has then tested nothing.
        if ((poke > 0 || shift > 0) && ovl_pairs == 0 && oob_parts == 0 && void_parts == 0 &&
            q_dem == 0)
            std::cout
                << "   NOTE: --poke/--shift produced NO measurable defect. Either the displacement is smaller than the clearance it has to cross (try a snugger --cl / --fhole), or this DLL was built without -DNEST_PHYSICS_BUILD_BENCH=ON and has the seams compiled out.\n";
    }

    if (jsonp) {
        if (FILE* f = fopen(jsonp, "w")) {
            auto ring = [&](const Poly& r) {
                fprintf(f, "[");

                for (size_t k = 0; k < r.size(); ++k)
                    fprintf(
                        f,
                        "%s[%.17g,%.17g]",
                        k ? "," : "",
                        r[k].x,
                        r[k].y
                    );

                fprintf(f, "]");
            };
            fprintf(
                f,
                "{\"n_sheets_used\": %d, \"wall_s\": %.3f, \"fit\": %d, \"seed\": %d, \"clearance\": 0, \"sheets\": [",
                nsheets_used, (t1 - t0) / 1000.0,
                fitmode,
                seed
            );

            for (int s2 = 0; s2 < nsheets; ++s2) {
                fprintf(f, "%s{\"outer\": ", s2 ? "," : "");
                ring(sheetOutline[s2]);
                fprintf(f, ", \"holes\": [");

                for (size_t k = 0; k < trueHoles[s2].size(); ++k) {
                    if (k)
                        fprintf(f, ",");

                    ring(trueHoles[s2][k]);
                }

                fprintf(f, "]}");
            }

            fprintf(f, "], \"parts\": [");

            for (int i = 0; i < nparts; ++i) {
                fprintf(
                    f,
                    "%s{\"id\": %d, \"sheet\": %d",
                    i ? "," : "",
                    i,
                    placed_sid[i]
                );
                Poly loc = local[i];
                fprintf(f, ", \"local\": ");
                ring(loc);
                fprintf(f, ", \"local_holes\": [");

                if (!holeRing[i].empty())
                    ring(holeRing[i]);

                fprintf(f, "]");

                if (placed_sid[i] >= 0) {
                    double c = std::cos(oang[i]);
                    double sn = std::sin(oang[i]);
                    double dx = otx[i] + sheetOrigin[placed_sid[i]].x;
                    double dy = oty[i] + sheetOrigin[placed_sid[i]].y;
                    auto xf = [&](const Poly& pp) {
                        Poly w;

                        for (size_t k = 0; k < pp.size(); ++k)
                            w.push_back(
                                P2{c * pp[k].x - sn * pp[k].y + dx, sn * pp[k].x + c * pp[k].y + dy}
                            );

                        return w;
                    };
                    fprintf(f, ", \"outer\": ");
                    ring(xf(local[i]));
                    fprintf(f, ", \"holes\": [");

                    if (!holeRing[i].empty())
                        ring(xf(holeRing[i]));

                    fprintf(f, "]");
                }

                fprintf(f, "}");
            }

            fprintf(f, "]}\n");
            fclose(f);
        } else
            std::cerr << "could not write json " << jsonp << "\n";
    }

    const char* verdict;

    if (ovl > NOISE)
        verdict = "OVERLAPPING";
    else if (oob > NOISE)
        verdict = "OUT-OF-BOUNDS";
    else if (void_parts > 0)
        verdict = "ON-KEEPOUT";
    else if (unplaced > 0)
        verdict = "UNPLACED-SPILL";
    else
        verdict = "CLEAN";

    std::cout << "   VERDICT: " << verdict
              << (gate_bad ? "   *** GATE DISAGREES WITH GROUND TRUTH ***" : "") << "\n";

    return gate_bad;
}
