// The best position of a part at every candidate angle, and what a sheet scores.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "worker_tools.h"
#include "placement_step.h"

namespace nest {

namespace {

/// A place with its value.
struct CandPos {
    double sx;
    double sy;
    double area;
    double width;
};

/// Where the reference point of the part may lie: the inner-fit region of the sheet minus the union
/// of the no-fit polygons with the parts placed (`unionResult`, kept for the cache). False when
/// this angle ends here: known to have no room, a pair that was not computed, or an empty region
/// (then result.noRoom is set).
bool freeRegion(
    const Step& step,
    const std::shared_ptr<NFP>& candPart,
    CandResult& result,
    Clipper2Lib::Paths64& unionResult,
    Clipper2Lib::Paths64& room
) {
    const NestConfig& config = step.all.config;
    const OpenSheet& on = step.on;
    // the region of the sheet was put into the map when the candidates were collected (read-only
    // here)
    const auto& candClipperSheetNfp =
        on.regions.at(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));

    // Build outer NFP union — INCREMENTALLY (deepnest's clipCache scheme):
    // a cached entry for this (source, rotation) key holds the union over
    // placed[0..index]; seed the op with it and union only the parts placed
    // since. Re-unioning placed[index] is idempotent (deepnest exact
    // semantics). Cached unions are Execute outputs (already orientation-
    // normalized) — added as Subjects directly, NEVER re-passed through
    // nfpToClipperWithShift. clipCache is read here concurrently by the
    // rotation-candidate threads and written ONLY on the main thread after
    // join(), so the map is never mutated during the parallel section.
    Clipper2Lib::Clipper64 clipperOp;
    int startIndex = 0;

    if (on.noRoom.count(makeClipKey(candPart->source.value_or(-1), candPart->Rotation))) {
        profCount(NfpWorker::kNoRoomSkips);
        return false;
    }

    profCount(NfpWorker::kRotationCands);
    long long unionIn = 0;

    if (NfpWorker::EnableCaches) {
        auto itc =
            on.clipCache.find(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));

        if (itc != on.clipCache.end() && itc->second.index < static_cast<int>(on.placed.size())) {
            clipperOp.AddSubject(itc->second.nfpp);
            startIndex = itc->second.index;
            profCount(NfpWorker::kUnionSeeded);
            unionIn += pointCount(itc->second.nfpp);
        }
    }

    for (int jj = startIndex; jj < static_cast<int>(on.placed.size()); jj++) {
        ProfTimer ptNfp(prof(0));
        auto nfpRaw = step.all.worker.getOuterNfp(*on.placed[jj], *candPart, 0);

        if (!nfpRaw)
            return false; // the pair was not computed (stopped): no position at this angle

        auto clipperNfpPaths = NfpWorker::nfpToClipperWithShift(
            *nfpRaw,
            config.clipperScale,
            on.placements[jj].x,
            on.placements[jj].y
        );
        unionIn += pointCount(clipperNfpPaths);
        clipperOp.AddSubject(clipperNfpPaths);
    }

    result.work = unionIn;
    {
        ProfTimer ptU(prof(1));

        if (!clipperOp.Execute(
                Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionResult
            )) {
            return false;
        }
    }

    if (profOn()) {
        profCount(NfpWorker::kUnionInPoints, unionIn);
        profCount(NfpWorker::kUnionOutPoints, pointCount(unionResult));
    }

    // Difference with sheet polygon
    {
        ProfTimer ptDiff(prof(6));
        Clipper2Lib::Clipper64 clipper2;
        clipper2.AddClip(unionResult);
        Clipper2Lib::Paths64 sheetSubject(candClipperSheetNfp.begin(), candClipperSheetNfp.end());
        clipper2.AddSubject(sheetSubject);

        if (!clipper2.Execute(
                Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, room
            )) {
            return false;
        }
    }

    if (room.empty()) {
        profCount(NfpWorker::kDiffEmpty);
        result.noRoom = true;

        return false;
    }

    return true;
}

/// Of the positions whose score is within 1 % of the best, the one that touches placed parts and
/// sheet edges along the greatest length; ties by x, then y. Contact is measured for the first 64
/// of them.
void mostContact(
    const Step& step,
    const std::shared_ptr<NFP>& candPart,
    const PolygonBounds& partbounds,
    const std::vector<CandPos>& contactCands,
    CandResult& result
) {
    const OpenSheet& on = step.on;
    // Primary score: min area. Near-ties (within 1 %) re-ranked by
    // touching perimeter; remaining ties by min x, then min y.
    double minArea = contactCands[0].area;

    for (auto& c : contactCands)
        minArea = std::min(minArea, c.area);

    const double tieTol = 0.01 * std::max(1.0, std::fabs(minArea));

    const std::array<double, 4> partBox = {partbounds.x,
        partbounds.y,
        partbounds.x + partbounds.width,
        partbounds.y + partbounds.height};
    std::array<double, 4> partExtent = {
        (*candPart)[0].x, (*candPart)[0].y, (*candPart)[0].x, (*candPart)[0].y};

    for (const Point& pt : candPart->Points) {
        partExtent[0] = std::min(partExtent[0], pt.x);
        partExtent[1] = std::min(partExtent[1], pt.y);
        partExtent[2] = std::max(partExtent[2], pt.x);
        partExtent[3] = std::max(partExtent[3], pt.y);
    }

    std::vector<const PlacedEdges::Edge*> closeEdges;
    std::vector<int> closeSheetEdges;
    ProfTimer ptContact(prof(3));
    const CandPos* best = nullptr;
    double bestContact = -1;
    int evals = 0;

    for (auto& c : contactCands) {
        if (c.area > minArea + tieTol)
            continue;

        if (evals < 64)
            profCount(NfpWorker::kContactEvals);

        // cap: degenerate flush runs stay bounded
        double ct;

        if (evals++ < 64)
            ct = contactLength(
                *candPart,
                c.sx,
                c.sy,
                on.placedEdges,
                step.sheet,
                1e-3,
                partBox,
                partExtent,
                closeEdges,
                closeSheetEdges
            );
        else
            ct = 0;

        if (!best || ct > bestContact + 1e-9 ||
            (std::fabs(ct - bestContact) <= 1e-9 &&
                (c.sx < best->sx ||
                    (GeometryUtil::_almostEqual(c.sx, best->sx) && c.sy < best->sy)))) {
            best = &c;
            bestContact = ct;
        }
    }

    result.bestArea = best->area;
    result.bestWidth = best->width;
    result.bestX = best->sx;
    result.bestY = best->sy;
    result.valid = true;
}

/// Every corner of the free region is a position; the score of the placement type picks one.
void bestPosition(
    const Step& step,
    const std::shared_ptr<NFP>& candPart,
    const Clipper2Lib::Paths64& room,
    CandResult& result
) {
    const NestConfig& config = step.all.config;
    const LayoutSoFar& layout = step.layout;
    ProfTimer ptRest(prof(2));
    std::vector<NFP> localFinalNfpList;

    for (int jj = 0; jj < static_cast<int>(room.size()); jj++) {
        localFinalNfpList.push_back(NfpWorker::toNestCoordinates(room[jj], config.clipperScale));
    }

    if (config.edgeSamples > 0) {
        for (auto& nf : localFinalNfpList)
            nf = densifyPath(nf, config.edgeSamples);
    }

    // Compute part bounds for this rotation
    PolygonBounds partbounds;

    if (!layout.useHull) {
        NFP partpoints;

        for (int mm = 0; mm < candPart->length(); mm++) {
            partpoints.AddPoint(Point((*candPart)[mm].x, (*candPart)[mm].y));
        }

        partbounds = GeometryUtil::getPolygonBounds(partpoints);
    }

    // Score all candidate positions — find local best
    std::optional<double> localMinArea;
    std::optional<double> localMinX;
    std::optional<double> localMinY;

    const bool bboxScoring =
        (config.placementType == PlacementTypeEnum::gravity ||
            config.placementType == PlacementTypeEnum::box ||
            config.placementType == PlacementTypeEnum::bottomLeft);
    const bool bottomLeft = config.placementType == PlacementTypeEnum::bottomLeft;
    // Hoisted scalar bounds of the placed-parts layout (box/gravity scoring is
    // pure min/max arithmetic — no per-candidate polygon allocation).
    const double abMinX = layout.bounds.x;
    const double abMinY = layout.bounds.y;
    const double abMaxX = layout.bounds.x + layout.bounds.width;
    const double abMaxY = layout.bounds.y + layout.bounds.height;

    // Squeeze: part points sorted once per rotation candidate; per-position
    // hull = merge of the two pre-sorted sets (thread-local scratch).
    std::vector<HullPt> sortedPartPts;
    std::vector<HullPt> hullScratch;
    std::vector<int> upperScratch;
    std::vector<int> lowerScratch;

    if (!bboxScoring) {
        sortedPartPts.reserve(candPart->length());

        for (int mm = 0; mm < candPart->length(); mm++)
            sortedPartPts.push_back({(*candPart)[mm].x, (*candPart)[mm].y});

        std::sort(sortedPartPts.begin(), sortedPartPts.end(), hullPtLess);
    }

    // Contact re-ranking (non-faithful, bbox modes): collect every candidate,
    // then among near-ties of the primary score pick the max contact length.
    const bool useContact = bboxScoring && !config.faithful && !bottomLeft;
    std::vector<CandPos> contactCands;

    if (useContact)
        contactCands.reserve(256);

    for (int jj = 0; jj < static_cast<int>(localFinalNfpList.size()); jj++) {
        auto& nf = localFinalNfpList[jj];
        profCount(NfpWorker::kPositions, nf.length());

        for (int kk = 0; kk < nf.length(); kk++) {
            const double sx = nf[kk].x - (*candPart)[0].x;
            const double sy = nf[kk].y - (*candPart)[0].y;

            double area = 0;
            double rectWidth = 0;

            if (bboxScoring) {
                const double cminx = std::min(abMinX, partbounds.x + sx);
                const double cminy = std::min(abMinY, partbounds.y + sy);
                const double cmaxx = std::max(abMaxX, partbounds.x + partbounds.width + sx);
                const double cmaxy = std::max(abMaxY, partbounds.y + partbounds.height + sy);
                rectWidth = cmaxx - cminx;
                const double rectHeight = cmaxy - cminy;

                if (bottomLeft) {
                    area = partbounds.x + sx; // left edge; ties: lowest (below)
                } else if (config.placementType == PlacementTypeEnum::gravity) {
                    area = 2.0 * rectWidth + step.heightWeight * rectHeight;
                } else {
                    area = rectWidth * rectHeight;
                }

                if (config.gravityWeight > 0 && !bottomLeft) {
                    double partCx = partbounds.x + partbounds.width / 2.0 + sx;
                    double partCy = partbounds.y + partbounds.height / 2.0 + sy;
                    double dist = std::sqrt(
                        (partCx - layout.gravityX) * (partCx - layout.gravityX) +
                        (partCy - layout.gravityY) * (partCy - layout.gravityY)
                    );
                    area += config.gravityWeight * dist;
                }
            } else {
                area = hullAreaMergedSorted(
                    layout.sortedHull,
                    sortedPartPts,
                    sx,
                    sy,
                    hullScratch,
                    upperScratch,
                    lowerScratch
                );
            }

            if (useContact) {
                contactCands.push_back(
                    {sx,
                        sy,
                        area,
                        rectWidth}
                );
                continue;
            }

            if (!localMinArea.has_value() || area < *localMinArea ||
                (GeometryUtil::_almostEqual(*localMinArea, area) &&
                    (!localMinX.has_value() || sx < *localMinX)) ||
                (GeometryUtil::_almostEqual(*localMinArea, area) && localMinX.has_value() &&
                    GeometryUtil::_almostEqual(sx, *localMinX) && sy < localMinY)) {
                localMinArea = area;
                result.bestArea = area;

                if (bboxScoring)
                    result.bestWidth = rectWidth;
                else
                    result.bestWidth = 0;

                result.bestX = sx;
                result.bestY = sy;
                result.valid = true;

                if (!localMinX.has_value() || sx < *localMinX) {
                    localMinX = sx;
                }

                if (!localMinY.has_value() || sy < *localMinY) {
                    localMinY = sy;
                }
            }
        }
    }

    if (useContact && !contactCands.empty())
        mostContact(
            step,
            candPart,
            partbounds,
            contactCands,
            result
        );
}

/// Finds the best place for one angle of a part.
void evalCandidate(const Step& step, const RotationCandidate& cand, CandResult& result) {
    const auto& candPart = cand.rotatedPart;
    Clipper2Lib::Paths64 unionResult;
    Clipper2Lib::Paths64 room;

    if (!freeRegion(
            step,
            candPart,
            result,
            unionResult,
            room
        ))
        return;

    bestPosition(
        step,
        candPart,
        room,
        result
    );

    if (result.valid) {
        PlacementItem shiftvector;
        shiftvector.id = candPart->Id;
        shiftvector.x = result.bestX;
        shiftvector.y = result.bestY;
        shiftvector.source = candPart->source.value();
        shiftvector.rotation = candPart->Rotation;
        result.position = shiftvector;
        result.part = candPart;
        result.combinedNfp = std::move(unionResult);
    }
}

} // namespace

/// The first part of a sheet goes to the corner of its inner-fit region that lies lowest in x, then
/// in y, over all candidate angles. Returns false when no candidate has a region; `part` becomes
/// the candidate that won.
bool firstPosition(
    const std::vector<RotationCandidate>& candidates, PlacementItem& position,
    std::shared_ptr<NFP>& part
) {
    bool hasPosition = false;

    for (const auto& cand : candidates) {
        const auto& candPart = cand.rotatedPart;
        const auto& sheetNfp = cand.sheetNfp;

        for (size_t j = 0; j < sheetNfp.size(); j++) {
            for (int k = 0; k < sheetNfp[j]->length(); k++) {
                if (!hasPosition || (((*sheetNfp[j])[k].x - (*candPart)[0].x) < position.x) ||
                    (GeometryUtil::_almostEqual(
                         (*sheetNfp[j])[k].x - (*candPart)[0].x, position.x
                     ) &&
                        (((*sheetNfp[j])[k].y - (*candPart)[0].y) < position.y))) {
                    position = PlacementItem();
                    position.x = (*sheetNfp[j])[k].x - (*candPart)[0].x;
                    position.y = (*sheetNfp[j])[k].y - (*candPart)[0].y;
                    position.id = candPart->Id;
                    position.rotation = candPart->Rotation;
                    position.source = candPart->source.value();
                    hasPosition = true;
                    part = candPart;
                }
            }
        }
    }

    return hasPosition;
}

/// `allpoints` is scratch memory kept from part to part.
LayoutSoFar measureLayout(const OpenSheet& on, const NestConfig& config, NFP& allpoints) {
    allpoints.Points.clear();

    for (size_t m = 0; m < on.placed.size(); m++) {
        for (int n = 0; n < on.placed[m]->length(); n++) {
            allpoints.AddPoint(Point(
                (*on.placed[m])[n].x + on.placements[m].x, (*on.placed[m])[n].y + on.placements[m].y
            ));
        }
    }

    LayoutSoFar layout;

    if (config.placementType == PlacementTypeEnum::gravity ||
        config.placementType == PlacementTypeEnum::box ||
        config.placementType == PlacementTypeEnum::bottomLeft) {
        layout.bounds = GeometryUtil::getPolygonBounds(allpoints);
    } else {
        auto hullResult = NfpWorker::getHull(allpoints);
        allpoints = *hullResult;
        layout.useHull = true;
        layout.sortedHull.reserve(allpoints.length());

        for (int n = 0; n < allpoints.length(); n++)
            layout.sortedHull.push_back({allpoints[n].x, allpoints[n].y});

        std::sort(layout.sortedHull.begin(), layout.sortedHull.end(), hullPtLess);
    }

    // Q4b: the gravity pull is anchored at the SHEET ORIGIN, not at the middle of the layout
    // (non-faithful). Among positions with equal box growth, for example all those inside a hole,
    // the pull to the middle scattered parts and cut the holes up; a pull to the origin packs
    // bottom-left, in holes too.
    if (config.faithful)
        layout.gravityX = (layout.bounds.x + layout.bounds.width / 2.0);
    else
        layout.gravityX = 0.0;

    if (config.faithful)
        layout.gravityY = (layout.bounds.y + layout.bounds.height / 2.0);
    else
        layout.gravityY = 0.0;

    return layout;
}

/// All candidate angles of a step, side by side when there are threads. A locked gene (geneFirst)
/// uses the first candidate, its own angle, and the others only where that one finds no position.
void evaluateCandidates(
    const Step& step,
    const std::vector<RotationCandidate>& candidates,
    std::vector<CandResult>& results,
    bool geneFirst
) {
    const int numCands = static_cast<int>(candidates.size());

    if (geneFirst)
        evalCandidate(step, candidates[0], results[0]);

    if (geneFirst && results[0].valid)
        return;

    if (NfpWorker::UseParallel && numCands > 1) {
        int numThreads = std::min(NfpWorker::maxThreads(), numCands);

        if (numThreads < 1)
            numThreads = 1;

        std::atomic<int> nextCand{0};
        auto candWorker = [&]() {
            for (;;) {
                int ci = nextCand.fetch_add(1);

                if (ci >= numCands)
                    break;

                evalCandidate(step, candidates[ci], results[ci]);
            }
        };
        std::vector<std::thread> threads;

        for (int t = 1; t < numThreads; t++)
            threads.emplace_back(candWorker);

        candWorker();

        for (auto& t : threads)
            t.join();
    } else {
        for (int ci = 0; ci < numCands; ci++)
            evalCandidate(step, candidates[ci], results[ci]);
    }
}

/// The candidate with the lowest score; ties by x, then y, then the earlier candidate. -1 when none
/// is valid.
int pickWinner(const std::vector<CandResult>& candResults) {
    std::optional<double> minarea;
    std::optional<double> minx;
    std::optional<double> miny;
    int winnerCi = -1;

    for (int ci = 0; ci < static_cast<int>(candResults.size()); ci++) {
        const auto& r = candResults[ci];

        if (!r.valid)
            continue;

        if (!minarea.has_value() || r.bestArea < *minarea ||
            (GeometryUtil::_almostEqual(*minarea, r.bestArea) &&
                (!minx.has_value() || r.bestX < *minx)) ||
            (GeometryUtil::_almostEqual(*minarea, r.bestArea) && minx.has_value() &&
                GeometryUtil::_almostEqual(r.bestX, *minx) && r.bestY < miny)) {
            minarea = r.bestArea;
            winnerCi = ci;

            if (!minx.has_value() || r.bestX < *minx) {
                minx = r.bestX;
            }

            if (!miny.has_value() || r.bestY < *miny) {
                miny = r.bestY;
            }
        }
    }

    return winnerCi;
}

/// The numbers of a filled sheet that go into the fitness.
SheetMeasure measureSheet(const OpenSheet& on, const NestConfig& config, bool ownFitnessWeight) {
    NFP allPtsFinal;

    for (size_t i = 0; i < on.placed.size(); i++) {
        for (int j = 0; j < on.placed[i]->length(); j++) {
            allPtsFinal.AddPoint(Point(
                (*on.placed[i])[j].x + on.placements[i].x, (*on.placed[i])[j].y + on.placements[i].y
            ));
        }
    }

    auto bounds = GeometryUtil::getPolygonBounds(allPtsFinal);

    if (config.placementType == PlacementTypeEnum::gravity ||
        config.placementType == PlacementTypeEnum::bottomLeft)
        return {bounds.width, bounds.height,
            2.0 * bounds.width +
                (ownFitnessWeight ? config.fitnessHeightWeight : config.heightWeight) *
                    bounds.height};

    return {bounds.width, bounds.height, bounds.width * bounds.height};
}

} // namespace nest
