// Part of NfpWorker.cpp (included there, inside namespace nest): compaction of a finished sheet
// (NestConfig::compactionPasses, off in the interfaces).

// =============================================================================
// Compaction — re-place parts into tighter positions using cached NFPs
// =============================================================================

void NfpWorker::compactPlacements(
    std::vector<std::shared_ptr<NFP>>& placed,
    std::vector<PlacementItem>& placements,
    NFP& sheet,
    const NestConfig& config
) {
    int numParts = static_cast<int>(placed.size());

    if (numParts <= 1)
        return;

    for (int pass = 0; pass < config.compactionPasses; pass++) {
        bool anyImproved = false;

        // Re-place last-placed parts first (they got worst positions)
        for (int ci = numParts - 1; ci >= 0; ci--) {
            if (aborted())
                return; // cooperative budget/cancel; placements stay valid as-is

            auto& part = placed[ci];

            // 1. Get inner NFP (sheet feasible region for this part)
            auto sheetNfp = getInnerNfp(
                sheet,
                *part,
                0,
                config
            );

            if (sheetNfp.empty() || sheetNfp[0]->length() == 0)
                continue;

            auto clipperSheetNfp = innerNfpToClipperCoordinates(sheetNfp, config);

            // 2. Build union of outer NFPs for all OTHER placed parts
            Clipper2Lib::Clipper64 clipper;
            bool error = false;

            for (int oj = 0; oj < numParts; oj++) {
                if (oj == ci)
                    continue;

                auto nfpResult = getOuterNfp(*placed[oj], *part, 0);

                if (!nfpResult) {
                    error = true;
                    break;
                }

                auto clipperNfpPaths = nfpToClipperWithShift(
                    *nfpResult,
                    config.clipperScale,
                    placements[oj].x,
                    placements[oj].y
                );
                clipper.AddSubject(clipperNfpPaths);
            }

            if (error)
                continue;

            // Union of all outer NFPs
            Clipper2Lib::Paths64 unionResult;

            if (!clipper.Execute(
                    Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionResult
                )) {
                continue;
            }

            // 3. Feasible region = sheetNfp - union(outerNfps)
            Clipper2Lib::Clipper64 clipper2;
            clipper2.AddClip(unionResult);
            Clipper2Lib::Paths64 sheetSubject(clipperSheetNfp.begin(), clipperSheetNfp.end());
            clipper2.AddSubject(sheetSubject);

            Clipper2Lib::Paths64 feasibleClip;

            if (!clipper2.Execute(
                    Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, feasibleClip
                )) {
                continue;
            }

            if (feasibleClip.empty())
                continue;

            // Convert to nest coordinates
            std::vector<NFP> feasibleList;

            for (int fi = 0; fi < static_cast<int>(feasibleClip.size()); fi++) {
                feasibleList.push_back(toNestCoordinates(feasibleClip[fi], config.clipperScale));
            }

            // Densify edges
            if (config.edgeSamples > 0) {
                for (auto& nf : feasibleList)
                    nf = densifyPath(nf, config.edgeSamples);
            }

            // 4. Score all candidates (same logic as main loop)
            // Build allpoints from all OTHER placed parts
            NFP allpoints;

            for (int oj = 0; oj < numParts; oj++) {
                if (oj == ci)
                    continue;

                for (int m = 0; m < placed[oj]->length(); m++) {
                    allpoints.AddPoint(Point(
                        (*placed[oj])[m].x + placements[oj].x, (*placed[oj])[m].y + placements[oj].y
                    ));
                }
            }

            PolygonBounds allbounds = GeometryUtil::getPolygonBounds(allpoints);
            NFP partpoints;

            for (int m = 0; m < part->length(); m++) {
                partpoints.AddPoint(Point((*part)[m].x, (*part)[m].y));
            }

            PolygonBounds partbounds = GeometryUtil::getPolygonBounds(partpoints);

            // Q4b: origin-anchored gravity (see placeParts) — same pull during compaction.
            double gravityCx;

            if (config.faithful)
                gravityCx = (allbounds.x + allbounds.width / 2.0);
            else
                gravityCx = 0.0;

            double gravityCy;

            if (config.faithful)
                gravityCy = (allbounds.y + allbounds.height / 2.0);
            else
                gravityCy = 0.0;

            std::optional<double> bestArea;
            std::optional<double> bestX;
            std::optional<double> bestY;
            double bestSx = 0;
            double bestSy = 0;
            bool foundBetter = false;

            const bool bboxScoring =
                (config.placementType == PlacementTypeEnum::gravity ||
                    config.placementType == PlacementTypeEnum::box ||
                    config.placementType == PlacementTypeEnum::bottomLeft);
            const bool bottomLeft = config.placementType == PlacementTypeEnum::bottomLeft;
            const double abMinX = allbounds.x;
            const double abMinY = allbounds.y;
            const double abMaxX = allbounds.x + allbounds.width;
            const double abMaxY = allbounds.y + allbounds.height;

            // Squeeze: pre-sort the other-parts points and this part's points once per ci.
            std::vector<HullPt> sortedAllPts;
            std::vector<HullPt> sortedPartPts;
            std::vector<HullPt> hullScratch;
            std::vector<int> upperScratch;
            std::vector<int> lowerScratch;

            if (!bboxScoring) {
                sortedAllPts.reserve(allpoints.length());

                for (int m = 0; m < allpoints.length(); m++)
                    sortedAllPts.push_back({allpoints[m].x, allpoints[m].y});

                std::sort(sortedAllPts.begin(), sortedAllPts.end(), hullPtLess);
                sortedPartPts.reserve(part->length());

                for (int m = 0; m < part->length(); m++)
                    sortedPartPts.push_back({(*part)[m].x, (*part)[m].y});

                std::sort(sortedPartPts.begin(), sortedPartPts.end(), hullPtLess);
            }

            // The score of one candidate shift.
            auto scoreShift = [&](double sx, double sy) -> double {
                double area;

                if (bboxScoring) {
                    const double cminx = std::min(abMinX, partbounds.x + sx);
                    const double cminy = std::min(abMinY, partbounds.y + sy);
                    const double cmaxx = std::max(abMaxX, partbounds.x + partbounds.width + sx);
                    const double cmaxy = std::max(abMaxY, partbounds.y + partbounds.height + sy);
                    const double rw = cmaxx - cminx;
                    const double rh = cmaxy - cminy;

                    if (bottomLeft)
                        area = (partbounds.x + sx) + 1e-6 * (partbounds.y + sy);
                    else if (config.placementType == PlacementTypeEnum::gravity)
                        area = 2.0 * rw + config.heightWeight * rh;
                    else
                        area = rw * rh;

                    if (config.gravityWeight > 0 && !bottomLeft) {
                        double partCx = partbounds.x + partbounds.width / 2.0 + sx;
                        double partCy = partbounds.y + partbounds.height / 2.0 + sy;
                        double dist = std::sqrt(
                            (partCx - gravityCx) * (partCx - gravityCx) +
                            (partCy - gravityCy) * (partCy - gravityCy)
                        );
                        area += config.gravityWeight * dist;
                    }
                } else {
                    // Squeeze mode: hull-area scoring (rewards interlocking)
                    area = hullAreaMergedSorted(
                        sortedAllPts,
                        sortedPartPts,
                        sx,
                        sy,
                        hullScratch,
                        upperScratch,
                        lowerScratch
                    );
                }

                return area;
            };

            for (int fi = 0; fi < static_cast<int>(feasibleList.size()); fi++) {
                auto& nf = feasibleList[fi];

                for (int k = 0; k < nf.length(); k++) {
                    const double sx = nf[k].x - (*part)[0].x;
                    const double sy = nf[k].y - (*part)[0].y;
                    double area = scoreShift(sx, sy);

                    if (!bestArea.has_value() || area < *bestArea ||
                        (GeometryUtil::_almostEqual(*bestArea, area) &&
                            (!bestX.has_value() || sx < *bestX)) ||
                        (GeometryUtil::_almostEqual(*bestArea, area) && bestX.has_value() &&
                            GeometryUtil::_almostEqual(sx, *bestX) && sy < bestY)) {
                        bestArea = area;
                        bestSx = sx;
                        bestSy = sy;
                        foundBetter = true;

                        if (!bestX.has_value() || sx < *bestX)
                            bestX = sx;

                        if (!bestY.has_value() || sy < *bestY)
                            bestY = sy;
                    }
                }
            }

            // 5. Update if better position found
            if (foundBetter) {
                double curArea = scoreShift(placements[ci].x, placements[ci].y);

                if (*bestArea < curArea - 1e-6) {
                    PlacementItem bestPos;
                    bestPos.id = part->Id;
                    bestPos.x = bestSx;
                    bestPos.y = bestSy;
                    bestPos.source = part->source.value();
                    bestPos.rotation = part->Rotation;

                    if (config.exactFit)
                        snapOntoSheet(
                            sheet,
                            *part,
                            bestPos.x,
                            bestPos.y,
                            1.0 / config.clipperScale
                        );

                    placements[ci] = bestPos;
                    anyImproved = true;
                }
            }

            // 6. NFP_SLIDE=1: slide the part left, down and diagonally to the first border and keep
            //    the best point on the way, which is often in the middle of an edge. feasibleList
            //    depends only on the other parts, so it stays valid.
            if (config.slideCompaction && !config.faithful) {
                static const double dirs[3][2] = {
                    {-1.0, 0.0}, {0.0, -1.0}, {-0.70710678118654752, -0.70710678118654752}};
                bool slid = true;

                for (int round = 0; slid && round < 4; round++) {
                    slid = false;

                    for (const auto& d : dirs) {
                        const double Rx = (*part)[0].x + placements[ci].x;
                        const double Ry = (*part)[0].y + placements[ci].y;
                        double tExit = rayFirstHit(
                            feasibleList,
                            Rx,
                            Ry,
                            d[0],
                            d[1]
                        );

                        if (tExit <= 1e-6)
                            continue;

                        // the ray may start ON the boundary heading outside — verify
                        if (!regionContains(
                                feasibleList, Rx + 0.5 * tExit * d[0], Ry + 0.5 * tExit * d[1]
                            ))
                            continue;

                        const double curScore = scoreShift(placements[ci].x, placements[ci].y);
                        // presample (handles non-convex box-mode score), then refine
                        double tBest = 0;
                        double sBest = curScore;
                        const int NS = 16;

                        for (int s = 1; s <= NS; s++) {
                            const double t = tExit * s / NS;
                            const double sc = scoreShift(
                                placements[ci].x + t * d[0], placements[ci].y + t * d[1]
                            );

                            if (sc < sBest) {
                                sBest = sc;
                                tBest = t;
                            }
                        }

                        // local ternary refinement around the best sample (gravity
                        // score is convex along the ray; box benefits too locally)
                        double lo = std::max(0.0, tBest - tExit / NS);
                        double hi = std::min(tExit, tBest + tExit / NS);

                        for (int it = 0; it < 24; it++) {
                            const double m1 = lo + (hi - lo) / 3.0;
                            const double m2 = hi - (hi - lo) / 3.0;
                            const double f1 = scoreShift(
                                placements[ci].x + m1 * d[0], placements[ci].y + m1 * d[1]
                            );
                            const double f2 = scoreShift(
                                placements[ci].x + m2 * d[0], placements[ci].y + m2 * d[1]
                            );

                            if (f1 <= f2)
                                hi = m2;
                            else
                                lo = m1;
                        }
                        {
                            const double tm = 0.5 * (lo + hi);
                            const double sm = scoreShift(
                                placements[ci].x + tm * d[0], placements[ci].y + tm * d[1]
                            );

                            if (sm < sBest) {
                                sBest = sm;
                                tBest = tm;
                            }
                        }

                        if (tBest <= 1e-7 || sBest >= curScore - 1e-6)
                            continue;

                        // landing feasibility insurance: halve on failure (rounding)
                        double tLand = tBest;
                        int halvings = 0;

                        while (halvings < 6 && !regionContains(
                                                   feasibleList,
                                                   Rx + tLand * d[0],
                                                   Ry + tLand * d[1]
                                               )) {
                            tLand *= 0.5;
                            halvings++;
                        }

                        if (halvings >= 6)
                            continue;

                        if (scoreShift(
                                placements[ci].x + tLand * d[0], placements[ci].y + tLand * d[1]
                            ) >= curScore - 1e-6)
                            continue;

                        placements[ci].x += tLand * d[0];
                        placements[ci].y += tLand * d[1];
                        anyImproved = true;
                        slid = true;
                    }
                }
            }
        }

        if (!anyImproved)
            break;
    }
}
