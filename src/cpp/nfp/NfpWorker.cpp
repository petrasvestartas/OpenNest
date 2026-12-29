#include "NfpWorker.h"
#include "Constants.h"
#include <climits>
#include <cstdint>
#include <array>
#include "ClipperFast.h"
#include "ConvexDecomp.h"
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <cmath>
#include <cstring>
#include <chrono>
#include <thread>
#include <atomic>
#include <unordered_set>
#include <limits>

namespace nest {

// Fast hash combining for integer cache keys (replaces string concatenation)
namespace {
/// Env-gated section timers (NFP_PROFILE): accumulated ns per section, printed by the C API.
struct ProfTimer {
    std::atomic<long long>* acc;
    std::chrono::steady_clock::time_point t0;

    explicit ProfTimer(std::atomic<long long>* a) : acc(a) {
        if (acc)
            t0 = std::chrono::steady_clock::now();
    }

    ~ProfTimer() {
        if (acc)
            acc->fetch_add(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t0
                )
                    .count()
            );
    }
};

inline bool profOn() {
    static const bool on = std::getenv("NFP_PROFILE") != nullptr;
    return on;
}

inline std::atomic<long long>* prof(int i) {
    if (profOn())
        return &nest::NfpWorker::ProfNs[i];

    return nullptr;
}

inline void profCount(nest::NfpWorker::ProfCounter c, long long n = 1) {
    if (profOn())
        nest::NfpWorker::ProfCount[c].fetch_add(n, std::memory_order_relaxed);
}

inline long long pointCount(const Clipper2Lib::Paths64& paths) {
    long long n = 0;

    for (const Clipper2Lib::Path64& p : paths)
        n += static_cast<long long>(p.size());

    return n;
}

inline uint64_t hashCombine(uint64_t seed, uint64_t v) {
    return seed ^ (v + 0x9e3779b97f4a7c15ULL + (seed << 12) + (seed >> 4));
}

/// Key for two parts at two angles.
inline uint64_t makeProcessKey(
    int asrc,
    int bsrc,
    float aRot,
    float bRot
) {
    uint32_t ar;
    uint32_t br;
    std::memcpy(&ar, &aRot, sizeof(float));
    std::memcpy(&br, &bRot, sizeof(float));
    uint64_t k = 0;
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(asrc + 1)));
    k = hashCombine(k, static_cast<uint64_t>(static_cast<uint32_t>(bsrc + 1)));
    k = hashCombine(k, static_cast<uint64_t>(ar));
    k = hashCombine(k, static_cast<uint64_t>(br));

    return k;
}

inline uint64_t makeClipKey(int source, float rotation) {
    uint32_t r;
    std::memcpy(&r, &rotation, sizeof(float));

    return hashCombine(
        static_cast<uint64_t>(static_cast<uint32_t>(source + 1)), static_cast<uint64_t>(r)
    );
}
} // namespace

#include "worker/scoring.inc"
#include "worker/nfp_geometry.inc"

// --- Static member initialization ---
std::atomic<long long> NfpWorker::ProfNs[8];
std::atomic<long long> NfpWorker::ProfCount[NfpWorker::kProfCounters];

void NfpWorker::profReset() {
    for (std::atomic<long long>& t : ProfNs)
        t = 0;

    for (std::atomic<long long>& c : ProfCount)
        c = 0;
}

void NfpWorker::profPrint() {
    auto ms = [](int i) {
        return ProfNs[i].load() / 1e6;
    };
    auto n = [](ProfCounter c) {
        return ProfCount[c].load();
    };
    // Timers are summed over all threads: compare them with CPU time, not with wall time.
    std::cerr << "[NFP_PROFILE] ms: pairLookup+shift=" << std::fixed << std::setprecision(0)
              << ms(0) << " union=" << std::fixed << std::setprecision(0) << ms(1)
              << " difference=" << std::fixed << std::setprecision(0) << ms(6)
              << " convert+score=" << std::fixed << std::setprecision(0) << ms(2) << " (contact "
              << std::fixed << std::setprecision(0) << ms(3) << ") innerFit=" << std::fixed
              << std::setprecision(0) << ms(4) << " pairCompute=" << std::fixed
              << std::setprecision(0) << ms(5) << "\n";
    std::cerr << "[NFP_PROFILE] steps=" << n(kSteps) << " noPosition=" << n(kStepsNoPosition)
              << " orientations=" << n(kRotationCands) << " emptyDifference=" << n(kDiffEmpty)
              << " seededUnions=" << n(kUnionSeeded) << " unionPoints in=" << n(kUnionInPoints)
              << " out=" << n(kUnionOutPoints) << " positions=" << n(kPositions)
              << " contactEvals=" << n(kContactEvals) << " noRoomSkips=" << n(kNoRoomSkips)
              << " equivalentSkips=" << n(kEquivalentSkips) << "\n";
    std::cerr << "[NFP_PROFILE] pairLookups=" << n(kPairLookups)
              << " transformed=" << n(kPairTransforms) << " pairsComputed=" << n(kPairComputed)
              << " innerFitsComputed=" << n(kInnerComputed) << "\n";
}

std::atomic<bool> NfpWorker::SymmetricNfp{false};
std::atomic<bool> NfpWorker::ConvolutionNfp{true};
std::atomic<bool> NfpWorker::SweepFill{true};
bool NfpWorker::EnableCaches = true;
thread_local bool NfpWorker::UseParallel = false;
std::atomic<bool> NfpWorker::Abort{false};
std::atomic<long long> NfpWorker::DeadlineSteadyMs{0};
std::atomic<long long> NfpWorker::Work{0};
std::atomic<long long> NfpWorker::LayoutWork{0};
std::atomic<long long> NfpWorker::WorkEnd{0};
std::atomic<long long> NfpWorker::LayoutEnd{0};
std::atomic<bool> NfpWorker::CountsWork{false};
std::atomic<bool> NfpWorker::ClockEnded{false};

int NfpWorker::maxThreads() {
    // One cap for every thread fan-out of the engine. NFP_THREADS (>0) limits it, e.g. on a shared
    // machine; the thread count never changes a result (see launchWorkersParallel).
    static const int cap = []() {
        int hw = static_cast<int>(std::thread::hardware_concurrency());

        if (hw < 1)
            hw = 1;

        if (const char* e = std::getenv("NFP_THREADS")) {
            int t = std::atoi(e);

            if (t > 0)
                hw = t;
        }

        return hw;
    }();
    return cap;
}

bool NfpWorker::aborted() {
    if (Abort.load(std::memory_order_relaxed))
        return true;

    long long dl = DeadlineSteadyMs.load(std::memory_order_relaxed);

    if (dl == 0)
        return false;

    long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    )
                        .count();

    if (now < dl)
        return false;

    if (CountsWork.load(std::memory_order_relaxed))
        ClockEnded = true;

    return true;
}

// =============================================================================
// Simple utility methods
// =============================================================================

std::shared_ptr<NFP> NfpWorker::clone(const NFP& nfp) {
    std::shared_ptr<NFP> newnfp = std::make_shared<NFP>();
    newnfp->source = nfp.source;
    newnfp->forbiddenLobe = nfp.forbiddenLobe;
    newnfp->Points.reserve(nfp.length());

    for (int i = 0; i < nfp.length(); i++) {
        newnfp->AddPoint(Point(nfp[i].x, nfp[i].y));
    }

    if (!nfp.children.empty()) {
        newnfp->children.reserve(nfp.children.size());

        for (size_t i = 0; i < nfp.children.size(); i++) {
            const std::shared_ptr<nest::NFP>& child = nfp.children[i];
            std::shared_ptr<NFP> newchild = std::make_shared<NFP>();
            newchild->forbiddenLobe = child->forbiddenLobe;
            newchild->Points.reserve(child->length());

            for (int j = 0; j < child->length(); j++) {
                newchild->AddPoint(Point((*child)[j].x, (*child)[j].y));
            }

            newnfp->children.push_back(newchild);
        }
    }

    return newnfp;
}

std::vector<std::shared_ptr<NFP>> NfpWorker::cloneNfp(
    const std::vector<std::shared_ptr<NFP>>& nfp, bool inner
) {
    // Empty = a "no NFP" cache doc (a pair whose Minkowski produced nothing, or one skipped by an
    // abort/deadline). front() on it was an access violation; an empty clone is the correct
    // identity.
    if (nfp.empty())
        return {};

    if (!inner) {
        return {clone(*nfp.front())};
    }

    std::vector<std::shared_ptr<NFP>> newnfp;
    newnfp.reserve(nfp.size());

    for (size_t i = 0; i < nfp.size(); i++) {
        newnfp.push_back(clone(*nfp[i]));
    }

    return newnfp;
}

NFP NfpWorker::rotatePolygon(const NFP& polygon, float degrees) {
    NFP rotated;
    double angle = degrees * PI / 180.0;
    double cosA = std::cos(angle);
    double sinA = std::sin(angle);

    for (int i = 0; i < polygon.length(); i++) {
        double x = polygon[i].x;
        double y = polygon[i].y;
        double x1 = x * cosA - y * sinA;
        double y1 = x * sinA + y * cosA;
        rotated.AddPoint(Point(x1, y1));
    }

    if (!polygon.children.empty()) {
        for (size_t j = 0; j < polygon.children.size(); j++) {
            std::shared_ptr<NFP> childRotated =
                std::make_shared<NFP>(rotatePolygon(*polygon.children[j], degrees));
            rotated.children.push_back(childRotated);
        }
    }

    return rotated;
}

std::shared_ptr<NFP> NfpWorker::getHull(const NFP& polygon) {
    std::vector<std::vector<double>> points(polygon.length());

    for (int i = 0; i < polygon.length(); i++) {
        points[i] = {polygon[i].x, polygon[i].y};
    }

    std::vector<std::vector<double>> hullpoints = D3::polygonHull(points);

    if (hullpoints.empty()) {
        return std::make_shared<NFP>(polygon);
    }

    std::shared_ptr<NFP> hull = std::make_shared<NFP>();

    for (size_t i = 0; i < hullpoints.size(); i++) {
        hull->AddPoint(Point(hullpoints[i][0], hullpoints[i][1]));
    }

    return hull;
}

#include "worker/rotation_candidates.inc"

// =============================================================================
// Coordinate conversion
// =============================================================================

NFP NfpWorker::toNestCoordinates(const Clipper2Lib::Path64& polygon, double scale) {
    NFP result;

    for (size_t i = 0; i < polygon.size(); i++) {
        result.AddPoint(Point(
            static_cast<double>(polygon[i].x) / scale, static_cast<double>(polygon[i].y) / scale
        ));
    }

    return result;
}

std::vector<Clipper2Lib::Path64> NfpWorker::nfpToClipperCoordinates(NFP& nfp, double clipperScale) {
    std::vector<Clipper2Lib::Path64> clipperNfp;

    // children first. Holes get hole-winding (positive SVGNest area); forbidden lobes
    // (extra disjoint regions of a multi-region NFP) get OUTER winding (negative), so
    // they survive the downstream NonZero union as forbidden area instead of cancelling.
    if (!nfp.children.empty()) {
        for (size_t j = 0; j < nfp.children.size(); j++) {
            double carea = GeometryUtil::polygonArea(*nfp.children[j]);

            if (nfp.children[j]->forbiddenLobe ? (carea > 0) : (carea < 0)) {
                nfp.children[j]->reverse();
            }

            Clipper2Lib::Path64 childNfp =
                ClipperUtil::ScaleUpPaths(*nfp.children[j], clipperScale);
            clipperNfp.push_back(childNfp);
        }
    }

    if (GeometryUtil::polygonArea(nfp) > 0) {
        nfp.reverse();
    }

    Clipper2Lib::Path64 outerNfp = ClipperUtil::ScaleUpPaths(nfp, clipperScale);
    clipperNfp.push_back(outerNfp);

    return clipperNfp;
}

std::vector<Clipper2Lib::Path64> NfpWorker::nfpToClipperWithShift(
    const NFP& nfp,
    double clipperScale,
    double dx,
    double dy
) {
    std::vector<Clipper2Lib::Path64> clipperNfp;

    // children first: holes need positive winding, forbidden lobes (extra regions of a
    // multi-region NFP) need OUTER (negative) winding so the NonZero union keeps them
    // as forbidden area instead of cancelling them like holes.
    if (!nfp.children.empty()) {
        for (size_t j = 0; j < nfp.children.size(); j++) {
            nest::NFP& child = *nfp.children[j];
            double carea = GeometryUtil::polygonArea(child);
            bool needReverse;

            if (child.forbiddenLobe)
                needReverse = (carea > 0);
            else
                needReverse = (carea < 0);

            if (needReverse) {
                // Reverse during conversion
                Clipper2Lib::Path64 childPath;
                childPath.reserve(child.Points.size());

                for (int k = static_cast<int>(child.Points.size()) - 1; k >= 0; k--) {
                    childPath.emplace_back(
                        std::llround((child.Points[k].x + dx) * clipperScale),
                        std::llround((child.Points[k].y + dy) * clipperScale)
                    );
                }

                clipperNfp.push_back(std::move(childPath));
            } else {
                clipperNfp.push_back(
                    ClipperUtil::ScaleUpPathsShifted(
                        child,
                        clipperScale,
                        dx,
                        dy
                    )
                );
            }
        }
    }

    // outer path (needs negative winding)
    if (GeometryUtil::polygonArea(nfp) > 0) {
        // Need to reverse — do it during conversion
        Clipper2Lib::Path64 outerPath;
        outerPath.reserve(nfp.Points.size());

        for (int i = static_cast<int>(nfp.Points.size()) - 1; i >= 0; i--) {
            outerPath.emplace_back(
                std::llround((nfp.Points[i].x + dx) * clipperScale),
                std::llround((nfp.Points[i].y + dy) * clipperScale)
            );
        }

        clipperNfp.push_back(std::move(outerPath));
    } else {
        clipperNfp.push_back(
            ClipperUtil::ScaleUpPathsShifted(
                nfp,
                clipperScale,
                dx,
                dy
            )
        );
    }

    return clipperNfp;
}

std::vector<Clipper2Lib::Path64> NfpWorker::innerNfpToClipperCoordinates(
    std::vector<std::shared_ptr<NFP>>& nfp, const NestConfig& config
) {
    std::vector<Clipper2Lib::Path64> clipperNfp;

    for (size_t i = 0; i < nfp.size(); i++) {
        Clipper2Lib::Paths64 clip = nfpToClipperCoordinates(*nfp[i], config.clipperScale);
        clipperNfp.insert(clipperNfp.end(), clip.begin(), clip.end());
    }

    return clipperNfp;
}

// The rest of the class, in parts. One translation unit: other projects compile NfpWorker.cpp by
// name.
#include "worker/nfp_cache.inc"
#include "worker/place_parts.inc"
#include "worker/compaction.inc"
#include "worker/coordination.inc"

} // namespace nest
