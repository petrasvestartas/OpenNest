// placeParts: the placement of one individual, sheet after sheet.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "worker_tools.h"
#include "nfp_geometry.h"
#include "placement_step.h"

namespace nest {

/// Debug print (env NFP_VERIFY_PLACE=1): the reference point of the chosen position must lie ON the
/// union of the no-fit polygons (contact) or outside. Strictly inside means the part overlaps a
/// placed part; then the union is printed too.
static void reportPlacement(
    const NFP& part,
    const PlacementItem& position,
    const Clipper2Lib::Paths64& unionOfNfps,
    size_t placedBefore,
    double clipperScale
) {
    Clipper2Lib::Point64 refPt(
        static_cast<int64_t>(std::llround((part[0].x + position.x) * clipperScale)),
        static_cast<int64_t>(std::llround((part[0].y + position.y) * clipperScale))
    );
    int winding = 0;
    bool onBoundary = false;

    for (auto& pth : unionOfNfps) {
        auto rIn = Clipper2Lib::PointInPolygon(refPt, pth);

        if (rIn == Clipper2Lib::PointInPolygonResult::IsOn) {
            onBoundary = true;
            break;
        }

        if (rIn == Clipper2Lib::PointInPolygonResult::IsInside)
            winding += Clipper2Lib::Area(pth) > 0 ? 1 : -1;
    }

    std::cerr << "[NFP_VERIFY_PLACE] place id=" << part.Id << " src=" << part.source.value_or(-1)
              << " rot=" << part.Rotation << " pos=(" << position.x << "," << position.y << ")"
              << " placed_before=" << placedBefore << " unionPaths=" << unionOfNfps.size()
              << " refPt=" << (onBoundary ? "ON" : (winding != 0 ? "INSIDE" : "OUT")) << "\n";

    if (!onBoundary && winding != 0) {
        std::cerr << "[NFP_VERIFY_PLACE] BUG: part src=" << part.source.value_or(-1)
                  << " rot=" << part.Rotation << " placed STRICTLY INSIDE combined NFP at ("
                  << position.x << ", " << position.y << "), placed_count=" << placedBefore
                  << ", union paths=" << unionOfNfps.size() << "\n";

        for (auto& pth : unionOfNfps) {
            std::cerr << "  union path area="
                      << (Clipper2Lib::Area(pth) / (clipperScale * clipperScale)) << ":";

            for (auto& pt : pth)
                std::cerr << " " << (pt.x / clipperScale) << "," << (pt.y / clipperScale);

            std::cerr << "\n";
        }

        std::cerr << "  ref point: " << (part[0].x + position.x) << "," << (part[0].y + position.y)
                  << "\n";
    }
}

/// Debug print (env NFP_VERIFY_OVERLAP=1): every pair of placed outlines that overlaps, with its
/// no-fit polygon.
static void reportOverlaps(
    NfpWorker& worker, const std::vector<std::shared_ptr<NFP>>& placed,
    const std::vector<PlacementItem>& placements
) {
    for (size_t a = 0; a < placed.size(); a++) {
        for (size_t b = a + 1; b < placed.size(); b++) {
            Clipper2Lib::Paths64 pa{ClipperUtil::ScaleUpPathsShifted(
                *placed[a],
                1e4,
                placements[a].x,
                placements[a].y
            )};
            Clipper2Lib::Paths64 pb{ClipperUtil::ScaleUpPathsShifted(
                *placed[b],
                1e4,
                placements[b].x,
                placements[b].y
            )};
            double ia = 0;

            for (auto& q : Clipper2Lib::Intersect(pa, pb, Clipper2Lib::FillRule::NonZero))
                ia += std::fabs(Clipper2Lib::Area(q)) / 1e8;

            if (ia > 1e-3) {
                std::cerr << "[NFP_VERIFY_OVERLAP] area=" << ia << " A(order " << a
                          << ") src=" << placed[a]->source.value_or(-1)
                          << " rot=" << placed[a]->Rotation << " at (" << placements[a].x << ","
                          << placements[a].y << ")"
                          << "  B(order " << b << ") src=" << placed[b]->source.value_or(-1)
                          << " rot=" << placed[b]->Rotation << " at (" << placements[b].x << ","
                          << placements[b].y << ")\n";
                auto nf = worker.getOuterNfp(*placed[a], *placed[b], 0);

                if (nf) {
                    std::cerr << "  nfp(A,B) outer:";

                    for (auto& pt : nf->Points)
                        std::cerr << " " << pt.x << "," << pt.y;

                    std::cerr << "\n  children=" << nf->children.size()
                              << "  B[0]=" << (*placed[b])[0].x << "," << (*placed[b])[0].y << "\n";

                    for (auto& ch : nf->children) {
                        std::cerr << "   child lobe=" << ch->forbiddenLobe << ":";

                        for (auto& pt : ch->Points)
                            std::cerr << " " << pt.x << "," << pt.y;

                        std::cerr << "\n";
                    }
                }

                std::cerr << "  A:";

                for (auto& pt : placed[a]->Points)
                    std::cerr << " " << pt.x << "," << pt.y;

                std::cerr << "\n  B:";

                for (auto& pt : placed[b]->Points)
                    std::cerr << " " << pt.x << "," << pt.y;

                std::cerr << "\n";
            }
        }
    }
}

namespace {

/// Area without the holes.
double netArea(const NFP& part) {
    double area = std::fabs(GeometryUtil::polygonArea(part));

    for (const std::shared_ptr<NFP>& hole : part.children)
        area -= std::fabs(GeometryUtil::polygonArea(*hole));

    return area;
}

bool verifiesPlaces() {
    return std::getenv("NFP_VERIFY_PLACE") != nullptr;
}

/// The placement of one individual: the sheets are filled one after the other, each with the parts
/// that are left, in their order.
class PartPlacing {
public:
    PartPlacing(
        NfpWorker& worker,
        std::vector<std::shared_ptr<NFP>> sheets,
        std::vector<std::shared_ptr<NFP>> parts,
        const NestConfig& config,
        int nestindex
    )
        : worker_(worker),
          config_(config),
          nestindex_(nestindex),
          sheets_(std::move(sheets)),
          parts_(std::move(parts)),
          all_(startIndividual(
              worker,
              parts_,
              sheets_,
              config
          )) {
    }

    SheetPlacement run() {
        while (!parts_.empty() && !sheets_.empty()) {
            openNextSheet();

            for (size_t i = 0; i < parts_.size() && !sheetClosed_; i++) {
                if (givenUp()) { // cooperative budget/cancel: return the partial placement
                    cutOff_ = true;
                    break;
                }

                placePart(i);
            }

            finishSheet();
            countSheet();
            takeOffPlacedParts();

            if (!goOnAfterSheet())
                break;
        }

        return result();
    }

private:
    bool givenUp() const {
        return NfpWorker::aborted() ||
               (NfpWorker::LayoutWork > 0 && work_ > NfpWorker::LayoutWork) ||
               (NfpWorker::LayoutEnd > 0 && NfpWorker::Work > NfpWorker::LayoutEnd);
    }

    void openNextSheet() {
        sheet_ = sheets_.front();
        sheets_.erase(sheets_.begin());
        on_ = OpenSheet();
        sheetArea_ = std::fabs(GeometryUtil::polygonArea(*sheet_));
        width_ = std::nullopt;
        score_ = std::nullopt;
        allPoints_ = NFP();
        sheetClosed_ = false;
        refusedArea_ = std::numeric_limits<double>::infinity();
    }

    /// Part i at its best place on the open sheet; it is left where it finds none.
    void placePart(size_t i) {
        const std::shared_ptr<NFP> part = parts_[i];
        std::vector<RotationCandidate> candidates;
        collectCandidates(
            all_,
            part,
            sheet_,
            candidates,
            on_.regions
        );

        // unplaceable at any rotation: left out (fitness penalty in result()), the others go on
        if (candidates.empty()) {
            if (config_.strictOrder && !givenUp() && fitsLater(part, false))
                sheetClosed_ = true;

            return;
        }

        // inputOrder: a locked gene uses the first candidate (its own angle, when the part fits
        // the sheet at it) and falls back to the others only where that one finds no position.
        const bool geneFirst = part->rotationLocked;

        if (on_.placed.empty()) {
            // exactFit: the first part of a sheet takes the angle of its gene too. Otherwise the
            // candidate with the smallest reference position wins, which is the same angle for a
            // part whatever the search proposes; a sheet that only fills with the first part turned
            // was out of reach.
            if (geneFirst || config_.exactFit)
                candidates.erase(candidates.begin() + 1, candidates.end());

            placeFirst(i, candidates);
            return;
        }

        if (!placeBest(i, candidates, geneFirst) && config_.strictOrder && !givenUp())
            afterRefusal(i, part);
    }

    void placeFirst(size_t i, const std::vector<RotationCandidate>& candidates) {
        PlacementItem position;
        std::shared_ptr<NFP> part = parts_[i];

        if (!firstPosition(candidates, position, part))
            throw std::runtime_error("position null");

        if (verifiesPlaces())
            std::cerr << "[NFP_VERIFY_PLACE] first id=" << part->Id
                      << " src=" << part->source.value_or(-1) << " rot=" << part->Rotation
                      << " pos=(" << position.x << "," << position.y << ")\n";

        lay(i, part, position);
    }

    /// Every candidate angle is evaluated and the best one taken. False when none has a position.
    bool placeBest(size_t i, const std::vector<RotationCandidate>& candidates, bool geneFirst) {
        double heightWeight;

        if (parts_[i]->placePolicy >= 0 && !config_.faithful)
            heightWeight = config_.policyHeightWeight(parts_[i]->placePolicy);
        else
            heightWeight = config_.heightWeight;

        const LayoutSoFar layout = measureLayout(on_, config_, allPoints_);
        const Step step{all_,
            on_,
            *sheet_,
            layout,
            heightWeight};
        width_ = std::nullopt;
        score_ = std::nullopt;
        std::vector<CandResult> results(candidates.size());
        evaluateCandidates(
            step,
            candidates,
            results,
            geneFirst
        );
        profCount(NfpWorker::kSteps);
        countWork(results);
        rememberNoRoom(candidates, results);
        const int best = pickWinner(results);

        if (best < 0) {
            profCount(NfpWorker::kStepsNoPosition);
            return false;
        }

        const PlacementItem position = results[best].position;
        const std::shared_ptr<NFP> part = results[best].part;
        score_ = results[best].bestArea;
        width_ = results[best].bestWidth;

        if (verifiesPlaces())
            reportPlacement(
                *part,
                position,
                results[best].combinedNfp,
                on_.placed.size(),
                config_.clipperScale
            );

        keepUnions(results);
        lay(i, part, position);

        return true;
    }

    void countWork(const std::vector<CandResult>& results) {
        long long step_work = 0;

        for (const CandResult& r : results)
            step_work += r.work;

        work_ += step_work;
        NfpWorker::Work += step_work;
    }

    /// Written here, after the candidate threads have joined (they only read the set).
    void rememberNoRoom(
        const std::vector<RotationCandidate>& candidates, const std::vector<CandResult>& results
    ) {
        for (size_t c = 0; c < candidates.size(); c++) {
            if (!results[c].noRoom)
                continue;

            const NFP& full = *candidates[c].rotatedPart;
            on_.noRoom.insert(makeClipKey(full.source.value_or(-1), full.Rotation));
        }
    }

    /// The union of EVERY valid candidate is kept, not just that of the winner: each covers
    /// placed[0..size-1] for its (source, rotation) key, so further copies and losing rotations of
    /// later parts start from it and add only the parts placed since (deepnest's incremental
    /// clipCache). Written after the candidate threads have joined.
    void keepUnions(std::vector<CandResult>& results) {
        if (!NfpWorker::EnableCaches)
            return;

        for (CandResult& r : results) {
            if (!r.valid)
                continue;

            ClipCacheItem item;
            item.index = static_cast<int>(on_.placed.size()) - 1;
            item.nfpp = std::move(r.combinedNfp);
            on_.clipCache[makeClipKey(r.part->source.value_or(-1), r.part->Rotation)] =
                std::move(item);
        }
    }

    void lay(size_t i, const std::shared_ptr<NFP>& part, PlacementItem position) {
        parts_[i] = part;

        if (config_.exactFit)
            snapOntoSheet(
                *sheet_,
                *part,
                position.x,
                position.y,
                1.0 / config_.clipperScale
            );

        on_.add(part, position);
    }

    bool fitsLater(const std::shared_ptr<NFP>& part, bool fitsHere) {
        return fitsLaterSheet(
            all_,
            part,
            sheet_,
            sheets_,
            fitsHere
        );
    }

    /// strictOrder: a part without a place closes the sheet when a later one can take it, unless
    /// all parts of the sheet find room together in another order.
    void afterRefusal(size_t i, const std::shared_ptr<NFP>& part) {
        const double area = std::fabs(GeometryUtil::polygonArea(*part));

        if (area < refusedArea_ && placeTogether(i))
            return;

        refusedArea_ = std::min(refusedArea_, area);

        if (fitsLater(part, true))
            sheetClosed_ = true;
    }

    /// The parts of this sheet and parts_[next] placed anew, largest first. True when all of them
    /// fit; the new layout then replaces the old one.
    bool placeTogether(size_t next) {
        double total = netArea(*parts_[next]);

        for (const std::shared_ptr<NFP>& p : on_.placed)
            total += netArea(*p);

        if (total > sheetArea_)
            return false;

        std::vector<std::shared_ptr<NFP>> together;

        for (const std::shared_ptr<NFP>& p : on_.placed)
            together.push_back(all_.unrotatedById.at(p->Id));

        together.push_back(all_.unrotatedById.at(parts_[next]->Id));
        const auto larger = [](const std::shared_ptr<NFP>& a, const std::shared_ptr<NFP>& b) {
            return netArea(*a) > netArea(*b);
        };

        if (std::is_sorted(together.begin(), together.end(), larger))
            return false; // that is how they were tried

        std::stable_sort(together.begin(), together.end(), larger);
        NestConfig plain = config_;
        plain.strictOrder = false;
        const SheetPlacement again = worker_.placeParts(
            {sheet_},
            together,
            plain,
            nestindex_
        );

        if (again.placements.empty() || again.placements[0].empty() ||
            again.placements[0][0].sheetplacements.size() != together.size())
            return false;

        replaceLayout(again.placements[0][0].sheetplacements);

        return true;
    }

    void replaceLayout(const std::vector<PlacementItem>& placements) {
        on_.placed.clear();
        on_.placements = placements;
        on_.placedEdges = PlacedEdges();
        on_.clipCache.clear();
        on_.noRoom.clear();

        for (const PlacementItem& at : on_.placements) {
            const std::shared_ptr<NFP>& drawn = all_.unrotatedById.at(at.id);
            const std::shared_ptr<NFP> turned = turnedCopy(
                *drawn,
                at.rotation,
                *drawn,
                true
            );
            on_.placed.push_back(turned);
            on_.placedEdges.add(*turned, at.x, at.y);

            for (std::shared_ptr<NFP>& p : parts_)
                if (p->Id == turned->Id)
                    p = turned;
        }
    }

    /// Compaction, and the score of the sheet from the finished sheet, where the last placement
    /// step does not give it.
    void finishSheet() {
        if (!on_.placed.empty() && config_.compactionPasses > 0)
            worker_.compactPlacements(
                on_.placed,
                on_.placements,
                *sheet_,
                config_
            );

        if (std::getenv("NFP_VERIFY_OVERLAP") != nullptr)
            reportOverlaps(worker_, on_.placed, on_.placements);

        const bool ownFitnessWeight = !std::isnan(config_.fitnessHeightWeight) && !config_.faithful;
        const bool measured = config_.compactionPasses > 0 || ownFitnessWeight ||
                              config_.fitnessRest || (config_.cleanFitness && !config_.faithful) ||
                              config_.strictOrder ||
                              config_.placementType == PlacementTypeEnum::bottomLeft;

        if (on_.placed.empty() || !measured)
            return;

        const SheetMeasure measure = measureSheet(on_, config_, ownFitnessWeight);
        width_ = measure.width;
        score_ = measure.score;

        if (config_.fitnessRest && !config_.faithful) {
            // Never more than the sheet itself, so a layout with one sheet less stays ahead.
            const PolygonBounds box = GeometryUtil::getPolygonBounds(*sheet_);
            const double share =
                std::min(1.0, std::min(measure.width / box.width, measure.height / box.height));
            const double score = std::min(2.0 * box.width, sheetArea_) * share;
            score_ = score - lastScore_; // the sheets before are full, their ends say nothing
            lastScore_ = score;
        }
    }

    /// A sheet costs its area when it takes a part. One that takes none is skipped: it costs
    /// nothing when a later sheet is used, and as before when the nest ends without one (parts are
    /// left over then).
    void countSheet() {
        double cost = sheetArea_;

        if (config_.faithful)
            cost = 1.0; // canonical C#: +1 per opened sheet

        if (on_.placements.empty()) {
            skippedArea_ += sheetArea_;
            skippedCost_ += cost;
        } else {
            skippedArea_ = skippedCost_ = 0;
            totalSheetArea_ += sheetArea_;
            fitness_ += cost;
        }

        if (!width_.has_value())
            return;

        // canonical C#: only width / sheetArea (the score is the local position-selection metric)
        if (config_.faithful)
            fitness_ += *width_ / sheetArea_;
        else
            fitness_ += (*width_ / sheetArea_) + *score_;
    }

    void takeOffPlacedParts() {
        for (const std::shared_ptr<NFP>& placed : on_.placed) {
            const auto at = std::find(parts_.begin(), parts_.end(), placed);

            if (at != parts_.end())
                parts_.erase(at);
        }
    }

    /// Keeps the layout of the sheet. False when no further sheet can take a part.
    bool goOnAfterSheet() {
        if (!on_.placements.empty()) {
            SheetPlacementItem item;
            item.sheetId = sheet_->Id;
            item.sheetSource = sheet_->source.value();
            item.sheetplacements = on_.placements;
            placements_.push_back(item);
            return true;
        }

        if (givenUp())
            return false;

        if (config_.strictOrder)
            return sheetClosed_; // else no sheet from here on takes any of the parts left

        // None of the parts left fits this sheet, so none will fit a later sheet of the same
        // shape: those are decided here, once. Sheets of another shape follow, they may be
        // larger.
        sheets_.erase(
            std::remove_if(
                sheets_.begin(), sheets_.end(),
                [&](const std::shared_ptr<NFP>& later) {
                    return sameShape(*sheet_, *later);
                }
            ),
            sheets_.end()
        );

        return true;
    }

    SheetPlacement result() {
        totalSheetArea_ += skippedArea_;
        fitness_ += skippedCost_;

        // Parts that couldn't be placed — penalty. Canonical C#: +2 per unplaced part.
        for (const std::shared_ptr<NFP>& part : parts_) {
            if (config_.faithful)
                fitness_ += 2.0;
            else
                fitness_ +=
                    100000000.0 * (std::fabs(GeometryUtil::polygonArea(*part)) / totalSheetArea_);
        }

        SheetPlacement out;
        out.placements = {placements_};
        out.fitness = fitness_;

        if (cutOff_)
            out.missing = static_cast<int>(parts_.size());

        return out;
    }

    NfpWorker& worker_;
    const NestConfig& config_;
    int nestindex_;
    std::vector<std::shared_ptr<NFP>> sheets_; // still to be opened
    std::vector<std::shared_ptr<NFP>> parts_;  // still to be placed
    Individual all_;
    std::vector<SheetPlacementItem> placements_;
    double fitness_ = 0;
    double totalSheetArea_ = 0;
    double skippedArea_ = 0;
    double skippedCost_ = 0; // of the empty sheets since the last one that took a part
    double lastScore_ = 0;   // fitnessRest: what the last used sheet gave to the fitness
    long long work_ = 0;
    bool cutOff_ = false;

    // the open sheet
    std::shared_ptr<NFP> sheet_;
    OpenSheet on_;
    double sheetArea_ = 0;
    std::optional<double> width_; // of the layout, and its score, after the last step
    std::optional<double> score_;
    NFP allPoints_;            // reused from part to part
    bool sheetClosed_ = false; // strictOrder: a part closed the sheet
    double refusedArea_ = 0;   // of the smallest part that found no room here in either way
};

} // namespace

SheetPlacement NfpWorker::placeParts(
    std::vector<std::shared_ptr<NFP>> sheets,
    std::vector<std::shared_ptr<NFP>> parts,
    const NestConfig& config,
    int nestindex
) {
    if (sheets.empty()) {
        SheetPlacement none;
        none.fitness = std::nullopt;
        return none;
    }

    return PartPlacing(
        *this,
        std::move(sheets),
        std::move(parts),
        config,
        nestindex
    )
        .run();
}

} // namespace nest
