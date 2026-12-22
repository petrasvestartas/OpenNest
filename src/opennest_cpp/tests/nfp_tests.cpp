// Regression tests for the nfp_nest engine internals and its C ABI (no framework: each CHECK that
// fails prints its line and the process exits non-zero). Build with -DNFP_BUILD_TESTS=ON; run
// `nfp_tests` (all) or `nfp_tests <name>`; `ctest` runs each test separately.
#include "NfpWorker.h"
#include "NestingEngine.h"
#include "capi/nfp_nest_capi.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

using namespace nest;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

using Ring = std::vector<std::pair<double, double>>;

static std::shared_ptr<NFP> poly(const Ring& r, int source) {
    auto p = std::make_shared<NFP>();
    for (auto& q : r) p->AddPoint(Point(q.first, q.second));
    p->source = source;
    return p;
}

static NFP rotated(const NFP& src, float deg) {
    NFP r = NfpWorker::rotatePolygon(src, deg);
    r.source = src.source;
    r.Rotation = deg;
    return r;
}

// Area of the intersection of two placed outlines (B moved by (tx, ty)).
static double overlapArea(const NFP& A, const NFP& B, double tx, double ty) {
    Clipper2Lib::Paths64 a{ClipperUtil::ScaleUpPaths(A, 1e4)};
    Clipper2Lib::Paths64 b{ClipperUtil::ScaleUpPathsShifted(B, 1e4, tx, ty)};
    double area = 0;
    for (auto& p : Clipper2Lib::Intersect(a, b, Clipper2Lib::FillRule::NonZero)) area += std::fabs(Clipper2Lib::Area(p)) / 1e8;
    return area;
}

// True when the engine would treat "B translated by (tx, ty)" as colliding with A: the reference
// point B[0] + t lies strictly inside the forbidden region the placement code builds from the NFP.
static bool forbidden(NfpWorker& w, NFP& A, NFP& B, double tx, double ty) {
    auto nfp = w.getOuterNfp(A, B, 0);
    if (!nfp) return true;
    Clipper2Lib::Clipper64 c;
    c.AddSubject(NfpWorker::nfpToClipperWithShift(*nfp, 1e5, 0, 0));
    Clipper2Lib::Paths64 region;
    c.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, region);
    Clipper2Lib::Point64 pt(std::llround((B[0].x + tx) * 1e5), std::llround((B[0].y + ty) * 1e5));
    int winding = 0;
    for (auto& path : region) {
        auto r = Clipper2Lib::PointInPolygon(pt, path);
        if (r == Clipper2Lib::PointInPolygonResult::IsOn) return false;
        if (r == Clipper2Lib::PointInPolygonResult::IsInside) winding += Clipper2Lib::Area(path) > 0 ? 1 : -1;
    }
    return winding != 0;
}

// Sample translations on a grid over the reach of the pair; every translation that makes the
// outlines overlap by more than `minArea` must be forbidden by the NFP. Returns the miss count.
static int nfpMisses(NfpWorker& w, NFP& A, NFP& B, int steps, double minArea) {
    auto ab = GeometryUtil::getPolygonBounds(A), bb = GeometryUtil::getPolygonBounds(B);
    int misses = 0;
    for (int i = 0; i <= steps; i++) {
        for (int j = 0; j <= steps; j++) {
            double tx = ab.x - bb.x - bb.width + (ab.width + bb.width) * (i + 0.37) / (steps + 1);
            double ty = ab.y - bb.y - bb.height + (ab.height + bb.height) * (j + 0.41) / (steps + 1);
            if (overlapArea(A, B, tx, ty) > minArea && !forbidden(w, A, B, tx, ty)) {
                if (misses < 3) std::printf("  overlap not forbidden at t=(%.3f, %.3f)\n", tx, ty);
                misses++;
            }
        }
    }
    return misses;
}

// ---------------------------------------------------------------------------------------------
// A part that fits wholly INSIDE the other's outline (no boundary crossing) is a deep overlap.
// The boundary sweep leaves that region as a hole of the NFP; when the hole touches the outer
// loop the union returns ONE self-touching loop, so the "is this hole genuine" filter never saw
// it and the engine placed a 400 x 100 bar inside an L-shaped part (jakobs1, seeds 2 and 4).
static void test_nfp_deep_overlap_fused_with_outer() {
    auto L = poly({{-600.02, 0.02}, {-600.02, -300.02}, {-400.02, -300.02}, {-400.02, -600.02}, {0.02, -600.02}, {0.02, 0.02}}, 0);
    auto bar = poly({{0.02, 100.02}, {-400.02, 100.02}, {-400.02, -0.02}, {0.02, -0.02}}, 1);
    for (bool symmetric : {false, true}) {
        NfpWorker::SymmetricNfp = symmetric;
        NfpWorker w;
        w.registerSources({L, bar});
        NFP A = rotated(*L, 0), B = rotated(*bar, 0);
        CHECK(overlapArea(A, B, -100, -200) > 39000);          // bar entirely inside the L
        CHECK(forbidden(w, A, B, -100, -200));
        CHECK(nfpMisses(w, A, B, 40, 1.0) == 0);
        for (float ra : {0.f, 90.f, 180.f, 270.f}) {
            for (float rb : {0.f, 90.f, 180.f, 270.f}) {
                NFP A2 = rotated(*L, ra), B2 = rotated(*bar, rb);
                CHECK(nfpMisses(w, A2, B2, 24, 1.0) == 0);
                NFP A3 = rotated(*bar, ra), B3 = rotated(*L, rb);   // the L around the bar
                CHECK(nfpMisses(w, A3, B3, 24, 1.0) == 0);
            }
        }
    }
    NfpWorker::SymmetricNfp = false;
}

// ---------------------------------------------------------------------------------------------
struct Test { const char* name; std::function<void()> fn; };
static const Test kTests[] = {
    {"nfp_deep_overlap_fused_with_outer", test_nfp_deep_overlap_fused_with_outer},
};

int main(int argc, char** argv) {
    int ran = 0;
    for (auto& t : kTests) {
        if (argc > 1 && std::strcmp(argv[1], t.name) != 0) continue;
        int before = g_failed;
        std::printf("[ RUN ] %s\n", t.name);
        t.fn();
        std::printf("[ %s ] %s\n", g_failed == before ? " OK " : "FAIL", t.name);
        ran++;
    }
    if (!ran) { std::printf("no such test\n"); return 2; }
    return g_failed ? 1 : 0;
}
