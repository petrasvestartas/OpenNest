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

SheetPlacement NfpWorker::placeParts(
    std::vector<std::shared_ptr<NFP>> sheets,
    std::vector<std::shared_ptr<NFP>> parts,
    const NestConfig& config,
    int nestindex
) {
    SheetPlacement nullResult;
    nullResult.fitness = std::nullopt;

    if (sheets.empty())
        return nullResult;

    int i;
    int j;
    double totalsheetarea = 0;
    double lastScore = 0; // fitnessRest: the part of the fitness that the last used sheet gave

    Individual all = startIndividual(
        *this,
        parts,
        sheets,
        config
    );

    std::vector<SheetPlacementItem> allplacements;
    double fitness = 0;
    double sheetarea = -1;
    double skippedArea = 0;
    double skippedCost = 0; // of the empty sheets since the last one that took a part
    int totalPlaced = 0;
    long long work = 0;
    bool cutOff = false;
    const auto givenUp = [&] {
        return aborted() || (LayoutWork > 0 && work > LayoutWork) ||
               (LayoutEnd > 0 && Work > LayoutEnd);
    };

    while (!parts.empty()) {
        // open a new sheet
        auto sheet = sheets.front();
        sheets.erase(sheets.begin());
        OpenSheet on;
        sheetarea = std::fabs(GeometryUtil::polygonArea(*sheet));
        // canonical C#: +1 per opened sheet
        double sheetCost;

        if (config.faithful)
            sheetCost = 1.0;
        else
            sheetCost = sheetarea;

        std::optional<double> minwidth;
        PlacementItem position;
        bool hasPosition = false;
        std::optional<double> minarea;

        NFP allpoints; // reused from part to part
        // strictOrder: a part closed the sheet. / Area of the smallest part that found no room here
        // in either way.
        bool sheetClosed = false;
        double refusedArea = std::numeric_limits<double>::infinity();
        // strictOrder: the parts of this sheet and parts[next] placed anew, largest first. True
        // when all of them fit; the new layout then replaces the old one.
        const auto placeTogether = [&](int next) {
            const auto areaOf = [](const std::shared_ptr<NFP>& p) {
                double area = std::fabs(GeometryUtil::polygonArea(*p));

                for (const auto& hole : p->children)
                    area -= std::fabs(GeometryUtil::polygonArea(*hole));

                return area;
            };
            double total = areaOf(parts[next]);

            for (const auto& p : on.placed)
                total += areaOf(p);

            if (total > sheetarea)
                return false;

            std::vector<std::shared_ptr<NFP>> together;

            for (const auto& p : on.placed)
                together.push_back(all.unrotatedById.at(p->Id));

            together.push_back(all.unrotatedById.at(parts[next]->Id));
            const auto larger = [&](const auto& a, const auto& b) {
                return areaOf(a) > areaOf(b);
            };

            if (std::is_sorted(together.begin(), together.end(), larger))
                return false; // that is how they were tried

            std::stable_sort(together.begin(), together.end(), larger);
            NestConfig plain = config;
            plain.strictOrder = false;
            const SheetPlacement again = placeParts(
                {sheet},
                together,
                plain,
                nestindex
            );

            if (again.placements.empty() || again.placements[0].empty() ||
                again.placements[0][0].sheetplacements.size() != together.size())
                return false;

            on.placed.clear();
            on.placements = again.placements[0][0].sheetplacements;

            for (const PlacementItem& at : on.placements) {
                const auto& drawn = all.unrotatedById.at(at.id);
                auto turned = turnedCopy(
                    *drawn,
                    at.rotation,
                    *drawn,
                    true
                );
                on.placed.push_back(turned);

                for (auto& p : parts)
                    if (p->Id == turned->Id)
                        p = turned;
            }

            on.placedEdges = PlacedEdges();

            for (size_t p = 0; p < on.placed.size(); p++)
                on.placedEdges.add(*on.placed[p], on.placements[p].x, on.placements[p].y);

            on.clipCache.clear();
            on.noRoom.clear();
            totalPlaced++;

            return true;
        };

        for (i = 0; i < static_cast<int>(parts.size()); i++) {
            if (givenUp()) { // cooperative budget/cancel: return the partial placement
                cutOff = true;
                break;
            }

            auto part = parts[i];

            // === Phase A: Collect all valid rotation candidates ===
            std::vector<RotationCandidate> rotationCandidates;
            collectCandidates(
                all,
                part,
                sheet,
                rotationCandidates,
                on.regions
            );

            const auto fitsLaterSheet = [&] {
                return nest::fitsLaterSheet(
                    all,
                    part,
                    sheet,
                    sheets,
                    !rotationCandidates.empty()
                );
            };

            // part unplaceable at any rotation: leave it unplaced (fitness penalty below)
            // and keep nesting the remaining parts.
            if (rotationCandidates.empty()) {
                if (config.strictOrder && !givenUp() && fitsLaterSheet()) {
                    sheetClosed = true;
                    break;
                }

                continue;
            }

            // inputOrder: a locked gene uses the first candidate (its own angle, when the part fits
            // the sheet at it) and falls back to the others only where that one finds no position.
            const bool geneFirst = part->rotationLocked;
            double partHeightWeight;

            if (part->placePolicy >= 0 && !config.faithful)
                partHeightWeight = config.policyHeightWeight(part->placePolicy);
            else
                partHeightWeight = config.heightWeight;

            // exactFit: the first part of a sheet takes the angle of its gene too. Below, the
            // candidate with the smallest reference position wins, which is the same angle for a
            // part whatever the search proposes; a sheet that only fills with the first part turned
            // was out of reach.
            if ((geneFirst || (config.exactFit)) && on.placed.empty())
                rotationCandidates.erase(rotationCandidates.begin() + 1, rotationCandidates.end());

            hasPosition = false;

            if (on.placed.empty()) {
                hasPosition = firstPosition(rotationCandidates, position, part);

                if (!hasPosition) {
                    throw std::runtime_error("position null");
                }

                if (std::getenv("NFP_VERIFY_PLACE") != nullptr) {
                    std::cerr << "[NFP_VERIFY_PLACE] first id=" << part->Id
                              << " src=" << part->source.value_or(-1) << " rot=" << part->Rotation
                              << " pos=(" << position.x << "," << position.y << ")\n";
                }

                parts[i] = part;

                if (config.exactFit)
                    snapOntoSheet(
                        *sheet,
                        *part,
                        position.x,
                        position.y,
                        1.0 / config.clipperScale
                    );

                on.add(part, position);
                totalPlaced++;
                continue;
            }

            // === Phase B: every candidate angle evaluated, the best one taken ===
            const LayoutSoFar layout = measureLayout(on, config, allpoints);
            const Step step{all,
                on,
                *sheet,
                layout,
                partHeightWeight};
            minwidth = std::nullopt;
            minarea = std::nullopt;
            const int numCands = static_cast<int>(rotationCandidates.size());
            std::vector<CandResult> candResults(numCands);
            evaluateCandidates(
                step,
                rotationCandidates,
                candResults,
                geneFirst
            );

            profCount(kSteps);
            long long step_work = 0;

            for (const CandResult& r : candResults)
                step_work += r.work;

            work += step_work;
            Work += step_work;

            // written here, after the candidate threads have joined (they only read the set)
            for (int ci = 0; ci < numCands; ci++) {
                if (!candResults[ci].noRoom)
                    continue;

                const auto& full = rotationCandidates[ci].rotatedPart;
                on.noRoom.insert(makeClipKey(full->source.value_or(-1), full->Rotation));
            }

            std::shared_ptr<NFP> winnerPart;
            const int winnerCi = pickWinner(candResults);

            if (winnerCi >= 0) {
                minarea = candResults[winnerCi].bestArea;
                minwidth = candResults[winnerCi].bestWidth;
                position = candResults[winnerCi].position;
                winnerPart = candResults[winnerCi].part;
                hasPosition = true;
            }

            // end rotation candidates evaluation
            if (!hasPosition)
                profCount(kStepsNoPosition);

            if (hasPosition) {
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr)
                    reportPlacement(
                        *winnerPart,
                        position,
                        candResults[winnerCi].combinedNfp,
                        on.placed.size(),
                        config.clipperScale
                    );

                // Cache EVERY valid candidate's union (not just the winner): each union
                // covers placed[0..size-1] for its (source, rotation) key, so duplicate-
                // quantity parts and losing rotations of later parts seed from it and
                // union only the parts placed since (deepnest's incremental clipCache).
                // Written on the main thread strictly after the candidate threads joined.
                if (EnableCaches) {
                    for (auto& r : candResults) {
                        if (!r.valid)
                            continue;

                        ClipCacheItem cacheItem;
                        cacheItem.index = static_cast<int>(on.placed.size()) - 1;
                        cacheItem.nfpp = std::move(r.combinedNfp);
                        on.clipCache[makeClipKey(r.part->source.value_or(-1), r.part->Rotation)] =
                            std::move(cacheItem);
                    }
                }

                part = winnerPart;
                parts[i] = winnerPart;
                totalPlaced++;

                if (config.exactFit)
                    snapOntoSheet(
                        *sheet,
                        *part,
                        position.x,
                        position.y,
                        1.0 / config.clipperScale
                    );

                on.add(part, position);
            } else if (config.strictOrder && !givenUp()) {
                const double area = std::fabs(GeometryUtil::polygonArea(*part));

                if (area < refusedArea && placeTogether(i))
                    continue;

                refusedArea = std::min(refusedArea, area);

                if (fitsLaterSheet()) {
                    sheetClosed = true;
                    break;
                }
            }
        }

        // Compaction: re-place each part into tighter positions
        if (!on.placed.empty() && config.compactionPasses > 0) {
            compactPlacements(
                on.placed,
                on.placements,
                *sheet,
                config
            );
        }

        if (std::getenv("NFP_VERIFY_OVERLAP") != nullptr)
            reportOverlaps(*this, on.placed, on.placements);

        // The score of the sheet from the finished sheet, where the last placement step does not
        // give it.
        const bool ownFitnessWeight = !std::isnan(config.fitnessHeightWeight) && !config.faithful;

        if (!on.placed.empty() &&
            (config.compactionPasses > 0 || ownFitnessWeight || config.fitnessRest ||
                (config.cleanFitness && !config.faithful) || config.strictOrder ||
                config.placementType == PlacementTypeEnum::bottomLeft)) {
            const SheetMeasure measure = measureSheet(on, config, ownFitnessWeight);
            minwidth = measure.width;
            minarea = measure.score;

            if (config.fitnessRest && !config.faithful) {
                // Never more than the sheet itself, so a layout with one sheet less stays ahead.
                const auto box = GeometryUtil::getPolygonBounds(*sheet);
                const double share =
                    std::min(1.0, std::min(measure.width / box.width, measure.height / box.height));
                const double score = std::min(2.0 * box.width, sheetarea) * share;
                minarea = score - lastScore; // the sheets before are full, their ends say nothing
                lastScore = score;
            }
        }

        // A sheet costs its area when it takes a part. One that takes none is skipped: it costs
        // nothing when a later sheet is used, and as before when the nest ends without one (parts
        // are left over then).
        if (on.placements.empty()) {
            skippedArea += sheetarea;
            skippedCost += sheetCost;
        } else {
            skippedArea = skippedCost = 0;
            totalsheetarea += sheetarea;
            fitness += sheetCost;
        }

        if (!minwidth.has_value()) {
            // no placement
        } else {
            // canonical C#: only minwidth/sheetarea (minarea is the local position-selection
            // metric)
            fitness +=
                config.faithful ? (*minwidth / sheetarea) : ((*minwidth / sheetarea) + *minarea);
        }

        // Remove placed parts
        for (i = 0; i < static_cast<int>(on.placed.size()); i++) {
            for (j = 0; j < static_cast<int>(parts.size()); j++) {
                if (parts[j].get() == on.placed[i].get()) {
                    parts.erase(parts.begin() + j);
                    break;
                }
            }
        }

        if (!on.placements.empty()) {
            SheetPlacementItem item;
            item.sheetId = sheet->Id;
            item.sheetSource = sheet->source.value();
            item.sheetplacements = on.placements;
            allplacements.push_back(item);
        } else if (givenUp()) {
            break;
        } else if (config.strictOrder) {
            if (!sheetClosed)
                break; // no sheet from here on takes any of the parts left
        } else {
            // None of the parts left fits this sheet, so none will fit a later sheet of the same
            // shape: those are decided here, once. Sheets of another shape follow, they may be
            // larger.
            sheets.erase(
                std::remove_if(
                    sheets.begin(), sheets.end(),
                    [&](const auto& later) {
                        return sameShape(*sheet, *later);
                    }
                ),
                sheets.end()
            );
        }

        if (sheets.empty())
            break;
    }

    totalsheetarea += skippedArea;
    fitness += skippedCost;

    // Parts that couldn't be placed — penalty. Canonical C#: +2 per unplaced part.
    for (i = 0; i < static_cast<int>(parts.size()); i++) {
        fitness += config.faithful
                       ? 2.0
                       : (100000000.0 *
                             (std::fabs(GeometryUtil::polygonArea(*parts[i])) / totalsheetarea));
    }

    SheetPlacement result;
    result.placements = {allplacements};
    result.fitness = fitness;

    if (cutOff)
        result.missing = static_cast<int>(parts.size());

    return result;
}

} // namespace nest
