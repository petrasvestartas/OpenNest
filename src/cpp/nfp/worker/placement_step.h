// One placement step: the individual, the open sheet, the angles tried, what each comes to.
#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "scoring.h"

namespace nest {

/// What stays the same while one individual is placed.
struct Individual {
    NfpWorker& worker;
    const NestConfig& config;

    /// The parts as drawn, by instance Id (unique per individual): a candidate angle turns the part
    /// as drawn by an absolute angle, never the copy at the angle of the gene by a further step.
    std::unordered_map<int, std::shared_ptr<NFP>> unrotatedById;

    /// Source -> k: the part maps onto itself after a turn of 360/k (see skipEquivalentRotations).
    std::unordered_map<int, int> symmetryOf;

    /// Width and height of every sheet of the job, for computeFitSteps.
    std::vector<std::pair<double, double>> sheetSizes;
};

// The inner-fit region of a sheet in Clipper coordinates, by (source, angle) of the part.
using ClipperSheets = std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>>;

/// The sheet that is being filled.
struct OpenSheet {
    std::vector<std::shared_ptr<NFP>> placed; // at their angles
    std::vector<PlacementItem> placements;    // one per placed part

    /// The union of the no-fit polygons with placed[0..index], by (source, angle) of the part that
    /// asks. It only grows with the sheet: the next part at that angle adds the parts placed since.
    std::unordered_map<uint64_t, ClipCacheItem> clipCache;
    ClipperSheets regions;   // inner-fit regions of this sheet
    PlacedEdges placedEdges; // contact scoring: grows with `placed`

    /// (source, angle) keys that have no free position on this sheet. Parts are only added to a
    /// sheet, so the free region of an orientation only shrinks: once empty, it stays empty, and
    /// further copies of that part need no union and no difference here.
    std::unordered_set<uint64_t> noRoom;

    void add(const std::shared_ptr<NFP>& part, const PlacementItem& at) {
        placements.push_back(at);
        placed.push_back(part);
        placedEdges.add(*part, at.x, at.y);
    }
};

/// The layout on the open sheet as the scoring of one step needs it: its box (box, gravity,
/// bottom-left) or its hull (squeeze), and the point gravity pulls to.
struct LayoutSoFar {
    PolygonBounds bounds;
    bool useHull = false;
    std::vector<HullPt> sortedHull; // squeeze: the hull of the layout, sorted once per part
    double gravityX = 0;
    double gravityY = 0;
};

/// What one candidate angle of a placement step comes to.
struct CandResult {
    bool valid = false;
    bool noRoom = false; // the free region of this orientation is empty
    long long work = 0;  // see NfpWorker::Work
    double bestArea = 0;
    double bestWidth = 0;
    double bestX = 0;
    double bestY = 0;
    PlacementItem position;
    std::shared_ptr<NFP> part;
    Clipper2Lib::Paths64 combinedNfp; // the union of the no-fit polygons, for OpenSheet::clipCache
};

/// One placement step: a part is to be added to the open sheet. Shared, read-only, by the threads
/// that evaluate its candidate angles.
struct Step {
    Individual& all;
    const OpenSheet& on;
    const NFP& sheet;
    const LayoutSoFar& layout;
    double heightWeight; // of the gravity score, by the policy of the part
};

/// The width the parts of a sheet take and the score of the sheet, measured on the finished sheet.
/// The search compares individuals by it where the score of the last placement step is not the
/// measure wanted.
struct SheetMeasure {
    double width;
    double height;
    double score;
};

/// `drawn` turned by `degrees`, with what the search knows about the part `like`. A candidate angle
/// (whole = false) carries neither the lock of its gene nor the placement policy: both are read
/// from the part as the individual brought it.
std::shared_ptr<NFP> turnedCopy(
    const NFP& drawn,
    float degrees,
    const NFP& like,
    bool whole
);

/// Same outline and holes, wherever the sheet lies.
bool sameShape(const NFP& a, const NFP& b);

/// The state of an individual, and its parts turned to the angles of their genes (`parts` is
/// replaced by them).
Individual startIndividual(
    NfpWorker& worker,
    std::vector<std::shared_ptr<NFP>>& parts,
    const std::vector<std::shared_ptr<NFP>>& sheets,
    const NestConfig& config
);

/// Phase A of a placement step. The sheet, the list and the cache of the sheet's inner-fit regions
/// are arguments because strictOrder also asks whether a later sheet can take the part.
void collectCandidates(
    Individual& all,
    const std::shared_ptr<NFP>& part,
    const std::shared_ptr<NFP>& sheet,
    std::vector<RotationCandidate>& found,
    ClipperSheets& sheetRegions
);

/// strictOrder: is there a later sheet that can take the part while it is empty? `fitsHere`: it
/// fits this one empty.
bool fitsLaterSheet(
    Individual& all,
    const std::shared_ptr<NFP>& part,
    const std::shared_ptr<NFP>& sheet,
    const std::vector<std::shared_ptr<NFP>>& laterSheets,
    bool fitsHere
);

/// The first part of a sheet goes to the corner of its inner-fit region that lies lowest in x, then
/// in y, over all candidate angles. Returns false when no candidate has a region; `part` becomes
/// the candidate that won.
bool firstPosition(
    const std::vector<RotationCandidate>& candidates, PlacementItem& position,
    std::shared_ptr<NFP>& part
);

/// `allpoints` is scratch memory kept from part to part.
LayoutSoFar measureLayout(const OpenSheet& on, const NestConfig& config, NFP& allpoints);

/// All candidate angles of a step, side by side when there are threads. A locked gene (geneFirst)
/// uses the first candidate, its own angle, and the others only where that one finds no position.
void evaluateCandidates(
    const Step& step,
    const std::vector<RotationCandidate>& candidates,
    std::vector<CandResult>& results,
    bool geneFirst
);

/// The candidate with the lowest score; ties by x, then y, then the earlier candidate. -1 when none
/// is valid.
int pickWinner(const std::vector<CandResult>& candResults);

/// The numbers of a filled sheet that go into the fitness.
SheetMeasure measureSheet(const OpenSheet& on, const NestConfig& config, bool ownFitnessWeight);

} // namespace nest
