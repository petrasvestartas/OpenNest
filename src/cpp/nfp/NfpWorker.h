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

/// Computes no-fit polygons and places the parts of one layout.
class NfpWorker {
public:
    NfpWorker() = default;
    ~NfpWorker() = default;

    /// Move constructor/assignment — transfer state, create fresh mutex.
    NfpWorker(NfpWorker&& o) noexcept
        : cacheMutex_(std::make_unique<std::mutex>()),
          window(std::move(o.window)),
          callCounter(o.callCounter.load()),
          LastPlacePartTime(o.LastPlacePartTime),
          data(std::move(o.data)),
          parts_vec(std::move(o.parts_vec)),
          index(o.index),
          ResponseAction(std::move(o.ResponseAction)) {
    }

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

    /// Copy constructor/assignment — copy data, fresh mutex & window.
    NfpWorker(const NfpWorker& o)
        : cacheMutex_(std::make_unique<std::mutex>()),
          callCounter(o.callCounter.load()),
          LastPlacePartTime(o.LastPlacePartTime),
          data(o.data),
          parts_vec(o.parts_vec),
          index(o.index),
          ResponseAction(o.ResponseAction) {
    }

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
    static thread_local bool
        UseParallel; // of the search on this thread; its helper threads start no more of them

    // --- stop and time limit, asked per pair and per part ---
    // Abort: nfp_cancel(). DeadlineSteadyMs: the end of timeBudgetSecs on the steady clock, 0 =
    // none; the first generation alone can take longer than the limit. After an abort no-fit
    // polygons can be missing; a part is then left out, never overlaps.
    static std::atomic<bool> Abort;
    static std::atomic<long long> DeadlineSteadyMs;
    // Work done, in points handed to the unions of no-fit polygons and pairWork of the pairs: where
    // nearly all time goes, at most a microsecond or two each. The same on every computer and with
    // any number of threads.
    static std::atomic<long long> Work;

    /// A pair of outlines with so many points: from half of its microseconds to three times as many
    /// as it takes, on twelve jobs.
    static long long pairWork(long long a, long long b) {
        return a + b + a * b / 40;
    }

    static std::atomic<long long> LayoutWork; // a layout that takes more is given up; 0 = no limit
    static std::atomic<long long>
        WorkEnd; // at so much Work a generation begins no further layout; 0 = no limit
    // the same for a layout computed alone: it is given up there, pairs included
    static std::atomic<long long> LayoutEnd;
    static std::atomic<bool>
        CountsWork; // the call is limited by work, so the deadline is only its end by the clock
    // the deadline came before the limit by work: the layout depends on the computer
    static std::atomic<bool> ClockEnded;
    static std::atomic<long long> ProfNs[8]; // NFP_PROFILE section timers (ns)

    /// NFP_PROFILE work counters (see ProfCounter). Timers and counters cost one branch when the
    /// variable is not set; both are cleared by profReset() at the start of a solve.
    enum ProfCounter {
        kSteps, // (part, sheet) placement attempts after the first part of a sheet

        /// ... that found no position (all their unions and differences were wasted).
        kStepsNoPosition,
        kRotationCands,   // orientations evaluated (one union + one difference each)
        kUnionSeeded,     // unions that started from a cached union of the same (source, rotation)
        kUnionInPoints,   // points handed to the unions
        kUnionOutPoints,  // points of their results
        kDiffEmpty,       // differences with an empty result (orientation has no free position)
        kEquivalentSkips, // orientations not tried: the part looks the same as at one already taken
        kNoRoomSkips,  // orientations skipped because an earlier copy already had no free position
        kPositions,    // candidate positions scored
        kContactEvals, // contactLength calls
        kPairLookups,  // getOuterNfp calls
        kPairTransforms, // ... answered by rotating or reflecting a base entry
        kPairComputed,   // pair NFPs computed (Minkowski sums)
        kInnerComputed,  // inner-fit polygons computed
        kProfCounters
    };

    static std::atomic<long long> ProfCount[kProfCounters];
    static void profReset();

    /// Prints where the time went.
    static void profPrint();

    /// True when the solve has to stop.
    static bool aborted();

    /// Upper bound on worker threads for every parallel section (hardware threads, or NFP_THREADS).
    static int maxThreads();

    // --- Instance caches (per-NfpWorker, protected by cacheMutex_) ---
    std::unique_ptr<std::mutex> cacheMutex_ = std::make_unique<std::mutex>();
    /// NfpStore: other searches may use it as well.
    std::shared_ptr<NfpCache> window = std::make_shared<NfpCache>();
    std::atomic<int> callCounter{0};
    long long LastPlacePartTime = 0;

    /// --- Simple utility methods (pure, no mutable state) ---.
    static std::shared_ptr<NFP> clone(const NFP& nfp);

    /// Copies of the polygons.
    static std::vector<std::shared_ptr<NFP>> cloneNfp(
        const std::vector<std::shared_ptr<NFP>>& nfp, bool inner = false
    );

    /// The polygon turned by an angle.
    static NFP rotatePolygon(const NFP& polygon, float degrees);

    /// The convex hull of a polygon.
    static std::shared_ptr<NFP> getHull(const NFP& polygon);

    /// --- Smart rotations (NestConfig::smartRotations) --- Normalise to [0,360) and round to 1e-4
    /// deg so every copy of an angle has the SAME float bits (the rotation-keyed caches hash raw
    /// float bits / 1e-4-rounded values).
    static float normalizeOwnAngle(double degrees);

    /// A part's own sensible orientations: the rotation that aligns its min-area bounding rectangle
    /// (rotating calipers on the convex hull) with the axes, and the one that makes its longest
    /// outline edge horizontal, each with quarter turns; deduped within 0.5 deg.
    static std::vector<float> computeOwnAngles(const NFP& polygon);

    /// Ordered, deduped (0.5 deg) placement candidates: [gene, own..., own+-tilt..., grid angles
    /// nearest the gene], capped (see NestConfig::rotationCandidateCap).
    static std::vector<float> smartCandidateAngles(
        float geneAngle, const std::vector<float>& own, const NestConfig& config
    );

    /// Angles for a part that fits the empty sheet at none of its own: the middles of the widest
    /// ranges in which the box of its hull fits the box of the sheet, at most maxAngles. Empty when
    /// it fits at no angle or at all.
    static std::vector<float> computeFitAngles(
        const NFP& part, const NFP& sheet, int maxAngles = 4
    );

    /// The same for a part limited to steps of 360 / steps degrees, of which the All Rotations cap
    /// tried only a few (`tried`): the other steps at which the bounding box fits the sheet's, at
    /// most maxAngles, evenly spread. Empty when a tried angle fits the bounding box of any of
    /// `sheets` (width, height).
    static std::vector<float> computeFitSteps(
        const NFP& part,
        int steps,
        const std::vector<float>& tried,
        const NFP& sheet,
        const std::vector<std::pair<double, double>>& sheets,
        int maxAngles = 8
    );

    /// --- Coordinate conversion (pure, no mutable state) ---.
    static std::vector<Clipper2Lib::Path64> nfpToClipperCoordinates(
        NFP& nfp, double clipperScale = 10000000
    );

    /// A no-fit polygon on the grid of Clipper2, moved by dx and dy.
    static std::vector<Clipper2Lib::Path64> nfpToClipperWithShift(
        const NFP& nfp,
        double clipperScale,
        double dx,
        double dy
    );

    /// The region inside a sheet on the grid of Clipper2.
    static std::vector<Clipper2Lib::Path64> innerNfpToClipperCoordinates(
        std::vector<std::shared_ptr<NFP>>& nfp, const NestConfig& config
    );
    static NFP toNestCoordinates(const Clipper2Lib::Path64& polygon, double scale);

    /// --- NFP computation (instance — uses window) ---.
    std::shared_ptr<NFP> getOuterNfp(NFP& A, NFP& B, int type);

    /// Where part B can lie inside sheet or hole A.
    std::vector<std::shared_ptr<NFP>> getInnerNfp(
        NFP& A,
        NFP& B,
        int type,
        const NestConfig& config
    );

    // --- one no-fit polygon for all angles of a pair ---
    // It depends only on the two shapes and the angle between them:
    //     NFP(A@a, B@b) = R(a) * NFP(A@0, B@(b-a))        and        NFP(B, A) = -NFP(A, B)
    // so one is computed and then turned or mirrored: R per pair instead of R^2. Only for angles
    // that are multiples of 1/1024 degree, where b - a is exact, and the second rule only without
    // holes.
    static std::atomic<bool> SymmetricNfp;
    static bool latticeAngle(float degrees);
    void registerSources(const std::vector<std::shared_ptr<NFP>>& unrotatedParts);

    /// NFP of rotated A (holes = children) and rotated B, in the cache's frame (locus of B[0]).
    std::shared_ptr<NFP> computeOuterNfp(NFP& A, NFP& B);
    // Test hook only: false sweeps the outlines edge pair by edge pair instead (ClipperFast.h).
    // Same region either way.
    static std::atomic<bool> ConvolutionNfp;
    // Test hook only: false restores the bare boundary sweep (the defect fixed by
    // minkowskiNfpLoops).
    static std::atomic<bool> SweepFill;

    /// The kept no-fit polygon of two parts for one angle between them.
    std::shared_ptr<NFP> baseOuterNfp(int sourceA, int sourceB, float relDegrees);

    /// The no-fit polygon of two parts, turned or mirrored from the one that is kept.
    std::shared_ptr<NFP> symmetricOuterNfp(NFP& A, NFP& B, bool& handled);

    /// Compute, on up to maxThreads() threads, every base entry these (A@a, B@b) requests need.
    struct PairRequest {
        int sourceA;
        int sourceB;
        float rotA;
        float rotB;
        bool holeFree;
    };

    /// Computes the kept no-fit polygons for many pairs, on several threads.
    void prewarmSymmetric(const std::vector<PairRequest>& requests);
    /// Unrotated source parts (cacheMutex_).
    std::unordered_map<int, std::shared_ptr<NFP>> sourceGeom;

    /// Largest k for which the part of a source maps onto itself after a turn of 360/k (1 = none);
    /// see NestConfig::skipEquivalentRotations. Filled on first use (cacheMutex_).
    std::unordered_map<int, int> sourceSymmetry;

    /// By how many equal turns the part looks the same.
    static int rotationalSymmetry(const NFP& part, double tolerance);

    /// --- Placement (instance — calls NFP computation methods) ---.
    SheetPlacement placeParts(
        std::vector<std::shared_ptr<NFP>> sheets,
        std::vector<std::shared_ptr<NFP>> parts,
        const NestConfig& config,
        int nestindex
    );
    void compactPlacements(
        std::vector<std::shared_ptr<NFP>>& placed,
        std::vector<PlacementItem>& placements,
        NFP& sheet,
        const NestConfig& config
    );

    /// Adds to `feasible` the places of `candPart` in the holes of placed parts, less what lies
    /// there already (placedOfpUnion). excludeIndex: a host to leave out, as for the part that is
    /// being moved.
    void addHoleFillRegions(
        Clipper2Lib::Paths64& feasible,
        const Clipper2Lib::Paths64& placedOfpUnion,
        const std::vector<std::shared_ptr<NFP>>& placed,
        const std::vector<PlacementItem>& placements,
        NFP& candPart,
        const NestConfig& config,
        int excludeIndex
    );

    // --- Worker coordination (instance) ---
    DataInfo data;
    std::vector<std::shared_ptr<NFP>> parts_vec;
    int index = 0;
    std::function<void(SheetPlacement)> ResponseAction;

    /// Judges one layout of the search.
    void BackgroundStart(DataInfo data);

    /// Places the parts of one candidate. Uses only its own state and the shared caches, so several
    /// threads may call it. The placements in d must be its own copies, and the sheets must have
    /// their ids.
    SheetPlacement evaluateCandidate(DataInfo d);
    void sync();
    std::shared_ptr<NFP> getPart(int source, const std::vector<std::shared_ptr<NFP>>& parts);

    /// Keeps the no-fit polygon of a pair.
    void thenIterate(NfpPair& processed, const std::vector<std::shared_ptr<NFP>>& parts);

    /// Keeps the no-fit polygons, then places the parts.
    void thenDeepNest(
        std::vector<NfpPair>& processed, const std::vector<std::shared_ptr<NFP>>& parts
    );

    /// Computes the no-fit polygons of many pairs on several threads.
    std::vector<NfpPair> pmapDeepNest(std::vector<NfpPair>& pairs);

    /// Computes the no-fit polygon of one pair.
    NfpPair process(NfpPair pair);
};

} // namespace nest
