#pragma once

#include <vector>
#include <string>
#include <optional>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <functional>
#include <cmath>
#include <algorithm>
#include <numeric>

#include "Point.h"
#include "NFP.h"
#include "HelperTypes.h"
#include "NestConfig.h"
#include "GeometryUtil.h"
#include "D3.h"
#include "ClipperUtil.h"
#include "clipper2/clipper.h"

namespace nest {

class NfpWorker {
public:
    NfpWorker() = default;
    ~NfpWorker() = default;

    // Move constructor/assignment — transfer state, create fresh mutex
    NfpWorker(NfpWorker&& o) noexcept
        : cacheMutex_(std::make_unique<std::mutex>()),
          window(std::move(o.window)),
          callCounter(o.callCounter.load()),
          LastPlacePartTime(o.LastPlacePartTime),
          data(std::move(o.data)),
          parts_vec(std::move(o.parts_vec)),
          index(o.index),
          ResponseAction(std::move(o.ResponseAction)) {}

    NfpWorker& operator=(NfpWorker&& o) noexcept {
        if (this != &o) {
            cacheMutex_ = std::make_unique<std::mutex>();
            window = std::move(o.window);
            callCounter = o.callCounter.load();
            LastPlacePartTime = o.LastPlacePartTime;
            data = std::move(o.data);
            parts_vec = std::move(o.parts_vec);
            index = o.index;
            ResponseAction = std::move(o.ResponseAction);
        }
        return *this;
    }

    // Copy constructor/assignment — copy data, fresh mutex & window
    NfpWorker(const NfpWorker& o)
        : cacheMutex_(std::make_unique<std::mutex>()),
          callCounter(o.callCounter.load()),
          LastPlacePartTime(o.LastPlacePartTime),
          data(o.data),
          parts_vec(o.parts_vec),
          index(o.index),
          ResponseAction(o.ResponseAction) {}

    NfpWorker& operator=(const NfpWorker& o) {
        if (this != &o) {
            cacheMutex_ = std::make_unique<std::mutex>();
            window = std::make_shared<NfpCache>();
            callCounter = o.callCounter.load();
            LastPlacePartTime = o.LastPlacePartTime;
            data = o.data;
            parts_vec = o.parts_vec;
            index = o.index;
            ResponseAction = o.ResponseAction;
        }
        return *this;
    }

    // --- Configuration flags (shared, not mutable per-instance) ---
    static bool EnableCaches;
    static thread_local bool UseParallel; // of the search on this thread; its helper threads start no more of them

    // --- Cooperative abort for the heavy loops (shared; the C API serializes solves) ---
    // `Abort` mirrors the C API's nfp_cancel(); `DeadlineSteadyMs` (steady_clock time in ms, 0 = none)
    // enforces NfpParams.timeBudgetSecs INSIDE a generation — previously the budget/cancel was only
    // checked BETWEEN generations, so a heavy first generation (high-vertex exact NFP precompute)
    // overran a 5 s budget by 10x+ and ESC couldn't stop it. Polled at pair/part granularity; an
    // aborted precompute is safe: missing NFPs make evalCandidate REJECT candidates (localError), so
    // parts end up unplaced, never overlapping.
    static std::atomic<bool> Abort;
    static std::atomic<long long> DeadlineSteadyMs;
    // Work done, in points handed to the unions of no-fit polygons and pairWork of the pairs: where nearly all time goes, at
    // most a microsecond or two each. The same on every computer and with any number of threads.
    static std::atomic<long long> Work;
    // A pair of outlines with so many points: from half of its microseconds to three times as many as it takes, on twelve jobs.
    static long long pairWork(long long a, long long b) { return a + b + a * b / 40; }
    static std::atomic<long long> LayoutWork; // a layout that takes more is given up; 0 = no limit
    static std::atomic<long long> WorkEnd;    // at so much Work a generation begins no further layout; 0 = no limit
    // the same for a layout computed alone: it is given up there, pairs included
    static std::atomic<long long> LayoutEnd;
    static std::atomic<bool> CountsWork; // the call is limited by work, so the deadline is only its end by the clock
    // the deadline came before the limit by work: the layout depends on the computer
    static std::atomic<bool> ClockEnded;
    static std::atomic<long long> ProfNs[8]; // NFP_PROFILE section timers (ns)
    // NFP_PROFILE work counters (see ProfCounter). Timers and counters cost one branch when the
    // variable is not set; both are cleared by profReset() at the start of a solve.
    enum ProfCounter {
        kSteps,           // (part, sheet) placement attempts after the first part of a sheet
        kStepsNoPosition, // ... that found no position (all their unions and differences were wasted)
        kRotationCands,   // orientations evaluated (one union + one difference each)
        kUnionSeeded,     // unions that started from a cached union of the same (source, rotation)
        kUnionInPoints,   // points handed to the unions
        kUnionOutPoints,  // points of their results
        kDiffEmpty,       // differences with an empty result (orientation has no free position)
        kEquivalentSkips, // orientations not tried: the part looks the same as at one already taken
        kNoRoomSkips,     // orientations skipped because an earlier copy already had no free position
        kPositions,       // candidate positions scored
        kContactEvals,    // contactLength calls
        kPairLookups,     // getOuterNfp calls
        kPairTransforms,  // ... answered by rotating or reflecting a base entry
        kPairComputed,    // pair NFPs computed (Minkowski sums)
        kInnerComputed,   // inner-fit polygons computed
        kProfCounters
    };
    static std::atomic<long long> ProfCount[kProfCounters];
    static void profReset();
    static void profPrint();
    static bool aborted();
    // Upper bound on worker threads for every parallel section (hardware threads, or NFP_THREADS).
    static int maxThreads();

    // --- Instance caches (per-NfpWorker, protected by cacheMutex_) ---
    std::unique_ptr<std::mutex> cacheMutex_ = std::make_unique<std::mutex>();
    std::shared_ptr<NfpCache> window = std::make_shared<NfpCache>(); // NfpStore: other searches may use it as well
    std::atomic<int> callCounter{0};
    long long LastPlacePartTime = 0;

    // --- Simple utility methods (pure, no mutable state) ---
    static std::shared_ptr<NFP> clone(const NFP& nfp);
    static std::vector<std::shared_ptr<NFP>> cloneNfp(const std::vector<std::shared_ptr<NFP>>& nfp, bool inner = false);
    static NFP rotatePolygon(const NFP& polygon, float degrees);
    static std::shared_ptr<NFP> getHull(const NFP& polygon);

    // --- Smart rotations (NestConfig::smartRotations) ---
    // Normalise to [0,360) and round to 1e-4 deg so every copy of an angle has the SAME float bits
    // (the rotation-keyed caches hash raw float bits / 1e-4-rounded values).
    static float normalizeOwnAngle(double degrees);
    // A part's own sensible orientations: the rotation that aligns its min-area bounding rectangle
    // (rotating calipers on the convex hull) with the axes, and the one that makes its longest
    // outline edge horizontal, each with quarter turns; deduped within 0.5 deg.
    static std::vector<float> computeOwnAngles(const NFP& polygon);
    // Ordered, deduped (0.5 deg) placement candidates: [gene, own..., own+-tilt..., grid angles
    // nearest the gene], capped (see NestConfig::rotationCandidateCap).
    static std::vector<float> smartCandidateAngles(float geneAngle, const std::vector<float>& own,
                                                   const NestConfig& config);
    // Fit-angle rescue (always on, used only when a part fits the empty sheet at NONE of its
    // discrete candidate angles): the rotation intervals in which the part's convex-hull bounding
    // box fits strictly inside the sheet's bounding rectangle; returns the centres of the widest
    // intervals (at most maxAngles, widest first, normalised). Empty when the bbox fits at no
    // angle, or at every angle. Exact containment is still decided by the sheet IFP.
    static std::vector<float> computeFitAngles(const NFP& part, const NFP& sheet, int maxAngles = 4);
    // The same for a part limited to steps of 360 / steps degrees, of which the All Rotations cap tried
    // only a few (`tried`): the other steps at which the bounding box fits the sheet's, at most maxAngles,
    // evenly spread. Empty when a tried angle fits the bounding box of any of `sheets` (width, height).
    static std::vector<float> computeFitSteps(const NFP& part, int steps, const std::vector<float>& tried,
                                              const NFP& sheet, const std::vector<std::pair<double, double>>& sheets,
                                              int maxAngles = 8);

    // --- Coordinate conversion (pure, no mutable state) ---
    static std::vector<Clipper2Lib::Path64> nfpToClipperCoordinates(NFP& nfp, double clipperScale = 10000000);
    static std::vector<Clipper2Lib::Path64> nfpToClipperWithShift(const NFP& nfp, double clipperScale, double dx,
                                                                  double dy);
    static std::vector<Clipper2Lib::Path64> innerNfpToClipperCoordinates(std::vector<std::shared_ptr<NFP>>& nfp,
                                                                         const NestConfig& config);
    static NFP toNestCoordinates(const Clipper2Lib::Path64& polygon, double scale);

    // --- NFP computation (instance — uses window) ---
    std::shared_ptr<NFP> getOuterNfp(NFP& A, NFP& B, int type);
    std::vector<std::shared_ptr<NFP>> getInnerNfp(NFP& A, NFP& B, int type, const NestConfig& config);

    // --- Symmetric pair-NFP cache (NfpWorker::SymmetricNfp) ---
    // A pair NFP depends only on the two shapes and their RELATIVE rotation:
    //     NFP(A@a, B@b) = R(a) * NFP(A@0, B@(b-a))        and        NFP(B, A) = -NFP(A, B).
    // So ONE Minkowski sum per (unordered pair, relative angle) serves every absolute orientation
    // and both placement orders; the requested NFP is that base entry rotated / point-reflected.
    // Without it the cache key is (A, B, a, b): R^2 sums per ordered pair where R are enough.
    // Used when both angles are exact multiples of 1/1024 degree (grid angles of 360/N for the
    // usual N, and every own / tilt / fit angle, which normalizeOwnAngle snaps to that lattice),
    // so b-a is exact in float and the base entry is the same whoever asks first (deterministic
    // under any thread count). The swap is used only when neither part has holes.
    static std::atomic<bool> SymmetricNfp;
    static bool latticeAngle(float degrees);
    void registerSources(const std::vector<std::shared_ptr<NFP>>& unrotatedParts);
    // NFP of rotated A (holes = children) and rotated B, in the cache's frame (locus of B[0]).
    std::shared_ptr<NFP> computeOuterNfp(NFP& A, NFP& B);
    // Test hook only: false sweeps the outlines edge pair by edge pair instead (ClipperFast.h). Same region either way.
    static std::atomic<bool> ConvolutionNfp;
    // Test hook only: false restores the bare boundary sweep (the defect fixed by minkowskiNfpLoops).
    static std::atomic<bool> SweepFill;
    std::shared_ptr<NFP> baseOuterNfp(int sourceA, int sourceB, float relDegrees);
    std::shared_ptr<NFP> symmetricOuterNfp(NFP& A, NFP& B, bool& handled);
    // Compute, on up to maxThreads() threads, every base entry these (A@a, B@b) requests need.
    struct PairRequest {
        int sourceA, sourceB;
        float rotA, rotB;
        bool holeFree;
    };
    void prewarmSymmetric(const std::vector<PairRequest>& requests);
    std::unordered_map<int, std::shared_ptr<NFP>> sourceGeom; // unrotated source parts (cacheMutex_)
    // Largest k for which the part of a source maps onto itself after a turn of 360/k (1 = none);
    // see NestConfig::skipEquivalentRotations. Filled on first use (cacheMutex_).
    std::unordered_map<int, int> sourceSymmetry;
    static int rotationalSymmetry(const NFP& part, double tolerance);

    // --- Placement (instance — calls NFP computation methods) ---
    SheetPlacement placeParts(std::vector<std::shared_ptr<NFP>> sheets, std::vector<std::shared_ptr<NFP>> parts,
                              const NestConfig& config, int nestindex);
    void compactPlacements(std::vector<std::shared_ptr<NFP>>& placed, std::vector<PlacementItem>& placements,
                           NFP& sheet, const NestConfig& config);

    // Opt-in hole-filling: union into `feasible` the positions where `candPart` fits INSIDE the holes
    // of already-placed parts (excludeIndex skips one host, e.g. the part being re-placed in compaction).
    // `placedOfpUnion` is the union of placed-part outer-NFPs already used for the sheet difference; the
    // hole regions are clipped against it so a part can't be offered a spot another part already occupies.
    void addHoleFillRegions(Clipper2Lib::Paths64& feasible, const Clipper2Lib::Paths64& placedOfpUnion,
                            const std::vector<std::shared_ptr<NFP>>& placed,
                            const std::vector<PlacementItem>& placements, NFP& candPart, const NestConfig& config,
                            int excludeIndex);

    // --- Worker coordination (instance) ---
    DataInfo data;
    std::vector<std::shared_ptr<NFP>> parts_vec;
    int index = 0;
    std::function<void(SheetPlacement)> ResponseAction;

    void BackgroundStart(DataInfo data);
    // Evaluate one candidate end-to-end using ONLY local transient state (no this->data/parts_vec/index)
    // and the shared thread-safe caches (cacheProcess, window->db). Safe to call concurrently for the
    // parallel-population path. Returns the placement (does NOT invoke ResponseAction).
    // Precondition: d.individual.placements are deep-cloned (caller owns them) and d.sheets already have
    // Id/source/children assigned (set once by the caller, read-only here).
    SheetPlacement evaluateCandidate(DataInfo d);
    void sync();
    std::shared_ptr<NFP> getPart(int source, const std::vector<std::shared_ptr<NFP>>& parts);
    void thenIterate(NfpPair& processed, const std::vector<std::shared_ptr<NFP>>& parts);
    void thenDeepNest(std::vector<NfpPair>& processed, const std::vector<std::shared_ptr<NFP>>& parts);
    std::vector<NfpPair> pmapDeepNest(std::vector<NfpPair>& pairs);
    NfpPair process(NfpPair pair);
};

} // namespace nest
