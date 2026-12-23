// Part of NfpWorker.cpp (included there, inside namespace nest): placeParts, the placement of one individual.

// =============================================================================
// placeParts — the core placement algorithm
// =============================================================================

// Same outline and holes, wherever the sheet lies.
static bool sameShape(const NFP& a, const NFP& b) {
    if (a.length() == 0 || a.children.size() != b.children.size()) return false;
    const Point oa = a[0], ob = b[0];
    const auto sameRing = [&](const NFP& p, const NFP& q) {
        if (p.length() != q.length()) return false;
        for (int k = 0; k < p.length(); k++)
            if (std::fabs((p[k].x - oa.x) - (q[k].x - ob.x)) > 1e-6 || std::fabs((p[k].y - oa.y) - (q[k].y - ob.y)) > 1e-6)
                return false;
        return true;
    };
    if (!sameRing(a, b)) return false;
    for (size_t c = 0; c < a.children.size(); c++) if (!sameRing(*a.children[c], *b.children[c])) return false;
    return true;
}

SheetPlacement NfpWorker::placeParts(std::vector<std::shared_ptr<NFP>> sheets, std::vector<std::shared_ptr<NFP>> parts, const NestConfig& config, int nestindex) {
    SheetPlacement nullResult;
    nullResult.fitness = std::nullopt;
    if (sheets.empty()) return nullResult;

    int i, j, k, m, n;
    double totalsheetarea = 0;

    // Smart-rotation and fit-angle candidates rotate from the UNROTATED part by an absolute angle
    // (keyed by instance Id, unique per GA individual), not cumulatively from the gene-rotated copy.
    std::unordered_map<int, std::shared_ptr<NFP>> unrotatedById;
    for (auto& p : parts) unrotatedById[p->Id] = p;
    if (SymmetricNfp && !config.faithful) registerSources(parts);

    // source -> k: the part maps onto itself after a turn of 360/k (see skipEquivalentRotations)
    std::unordered_map<int, int> symmetryOf;
    if (config.skipEquivalentRotations && !config.faithful) {
        std::lock_guard<std::mutex> lock(*cacheMutex_);
        for (auto& p : parts) {
            if (!p->source.has_value()) continue;
            auto it = sourceSymmetry.find(*p->source);
            if (it == sourceSymmetry.end())
                it = sourceSymmetry.emplace(*p->source, rotationalSymmetry(*p, 3.0 / config.clipperScale)).first;
            if (it->second > 1) symmetryOf[*p->source] = it->second;
        }
    }

    // rotate parts by given rotation
    std::vector<std::shared_ptr<NFP>> rotated;
    for (i = 0; i < static_cast<int>(parts.size()); i++) {
        // Per-part rotation override ENFORCEMENT: GA order-mutation swaps placements but
        // not the positional rotation genes, so a constrained part can inherit an angle
        // from another part's set. Snap the gene to this part's own N-orientation grid
        // before rotating — the constraint then holds for every evaluated candidate.
        float geneRot = parts[i]->Rotation;
        if (parts[i]->rotationCount > 0) {
            const float step = 360.0f / parts[i]->rotationCount;
            geneRot = std::floor(geneRot / step + 0.5f) * step;
            geneRot = std::fmod(geneRot, 360.0f);
            if (geneRot < 0) geneRot += 360.0f;
        }
        if (config.inputOrder) geneRot = canonicalAngle(geneRot, parts[i]->rotationCount);
        auto r = std::make_shared<NFP>(rotatePolygon(*parts[i], geneRot));
        r->Rotation = geneRot;
        r->source = parts[i]->source;
        r->Id = parts[i]->Id;
        r->rotationCount = parts[i]->rotationCount;
        r->ownAngles = parts[i]->ownAngles;
        r->rotationLocked = parts[i]->rotationLocked;
        r->placePolicy = parts[i]->placePolicy;
        rotated.push_back(r);
    }
    parts = rotated;

    std::vector<std::pair<double, double>> sheetSizes;   // of the whole job, for computeFitSteps
    for (const auto& sh : sheets) {
        const auto b = GeometryUtil::getPolygonBounds(*sh);
        if (std::find(sheetSizes.begin(), sheetSizes.end(), std::make_pair(b.width, b.height)) == sheetSizes.end())
            sheetSizes.push_back({b.width, b.height});
    }

    std::vector<SheetPlacementItem> allplacements;
    double fitness = 0;
    double sheetarea = -1;
    double skippedArea = 0, skippedCost = 0;   // of the empty sheets since the last one that took a part
    int totalPlaced = 0;

    while (!parts.empty()) {
        std::vector<std::shared_ptr<NFP>> placed;
        std::vector<PlacementItem> placements;

        // open a new sheet
        auto sheet = sheets.front();
        sheets.erase(sheets.begin());
        sheetarea = std::fabs(GeometryUtil::polygonArea(*sheet));
        const double sheetCost = config.faithful ? 1.0 : sheetarea;   // canonical C#: +1 per opened sheet

        std::unordered_map<uint64_t, ClipCacheItem> clipCache;
        Clipper2Lib::Paths64 combinedNfp;
        std::vector<Clipper2Lib::Path64> clipperSheetNfp;
        std::optional<double> minwidth;
        PlacementItem position;
        bool hasPosition = false;
        std::optional<double> minarea;

        // Reusable buffers — hoisted outside per-part loop to avoid re-allocation
        NFP allpoints;
        std::vector<NFP> finalNfpList;
        std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>> sheetNfpClipperCache;
        PlacedEdges placedEdges;                  // contact scoring: grows with `placed`
        // (source, rotation) keys that have no free position on this sheet. Parts are only added to
        // a sheet, so the free region of an orientation only shrinks: once empty, it stays empty, and
        // further copies of that part need no union and no difference here.
        std::unordered_set<uint64_t> noRoom;

        // strictOrder: a part closed the sheet. / Area of the smallest part that found no room here in either way.
        bool sheetClosed = false;
        double refusedArea = std::numeric_limits<double>::infinity();
        // strictOrder: the parts of this sheet and parts[next] placed anew, largest first. True when all of them fit;
        // the new layout then replaces the old one.
        const auto placeTogether = [&](int next) {
            const auto areaOf = [](const std::shared_ptr<NFP>& p) {
                double area = std::fabs(GeometryUtil::polygonArea(*p));
                for (const auto& hole : p->children) area -= std::fabs(GeometryUtil::polygonArea(*hole));
                return area;
            };
            double total = areaOf(parts[next]);
            for (const auto& p : placed) total += areaOf(p);
            if (total > sheetarea) return false;
            std::vector<std::shared_ptr<NFP>> together;
            for (const auto& p : placed) together.push_back(unrotatedById.at(p->Id));
            together.push_back(unrotatedById.at(parts[next]->Id));
            const auto larger = [&](const auto& a, const auto& b) { return areaOf(a) > areaOf(b); };
            if (std::is_sorted(together.begin(), together.end(), larger)) return false;     // that is how they were tried
            std::stable_sort(together.begin(), together.end(), larger);
            NestConfig plain = config;
            plain.strictOrder = false;
            const SheetPlacement again = placeParts({sheet}, together, plain, nestindex);
            if (again.placements.empty() || again.placements[0].empty() ||
                again.placements[0][0].sheetplacements.size() != together.size()) return false;
            placed.clear();
            placements = again.placements[0][0].sheetplacements;
            for (const PlacementItem& at : placements) {
                const auto& drawn = unrotatedById.at(at.id);
                auto turned = std::make_shared<NFP>(rotatePolygon(*drawn, at.rotation));
                turned->Rotation = at.rotation;
                turned->source = drawn->source;
                turned->Id = drawn->Id;
                turned->rotationCount = drawn->rotationCount;
                turned->ownAngles = drawn->ownAngles;
                turned->rotationLocked = drawn->rotationLocked;
                turned->placePolicy = drawn->placePolicy;
                placed.push_back(turned);
                for (auto& p : parts) if (p->Id == turned->Id) p = turned;
            }
            placedEdges = PlacedEdges();
            for (size_t p = 0; p < placed.size(); p++) placedEdges.add(*placed[p], placements[p].x, placements[p].y);
            clipCache.clear();
            noRoom.clear();
            totalPlaced++;
            return true;
        };

        for (i = 0; i < static_cast<int>(parts.size()); i++) {
            if (aborted()) break;   // cooperative budget/cancel: return the partial placement
            auto part = parts[i];

            // === Phase A: Collect all valid rotation candidates ===
            std::vector<RotationCandidate> rotationCandidates;
            // The sheet, the list and the cache of the sheet's inner-fit regions are arguments because strictOrder
            // also asks whether a later sheet can take the part.
            using ClipperSheets = std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>>;
            const auto collectCandidates = [&](const std::shared_ptr<NFP>& sheet, std::vector<RotationCandidate>& rotationCandidates,
                                               ClipperSheets& sheetNfpClipperCache) {
                auto trialPart = part; // don't modify part/parts[i] yet
                // Returns true when trialPart fits the sheet (and was added as a candidate).
                int symmetry = 1;
                if (!symmetryOf.empty() && part->source.has_value()) {
                    auto it = symmetryOf.find(*part->source);
                    if (it != symmetryOf.end()) symmetry = it->second;
                }
                auto tryCandidate = [&](const std::shared_ptr<NFP>& cand) -> bool {
                    // The same shape as an angle already taken: nothing new to find. Of such angles the
                    // smallest is the one evaluated, whatever the order they come in, so the reported
                    // angle does not depend on the gene (a locked gene, always first, keeps its own).
                    int sameShapeAs = -1;
                    if (symmetry > 1)
                        for (size_t t = 0; t < rotationCandidates.size(); t++)
                            if (equivalentAngles(rotationCandidates[t].rotatedPart->Rotation, cand->Rotation, symmetry)) {
                                sameShapeAs = static_cast<int>(t);
                                break;
                            }
                    if (sameShapeAs >= 0) {
                        profCount(kEquivalentSkips);
                        const bool keepTaken = (sameShapeAs == 0 && part->rotationLocked) ||
                                               !(cand->Rotation < rotationCandidates[sameShapeAs].rotatedPart->Rotation);
                        if (keepTaken) return false;
                    }
                    auto innerNfp = getInnerNfp(*sheet, *cand, 0, config);
                    if (innerNfp.empty()) return false;
                    if (innerNfp[0]->length() == 0) {
                        throw std::runtime_error("sheetNfp[0] has 0 points");
                    }
                    // Memoize the clipper conversion of the sheet IFP per (source,
                    // rotation) — it is recomputed identically for every duplicate
                    // part / repeated rotation otherwise. Populated HERE (serial
                    // Phase A) so the candidate threads only read the map.
                    uint64_t ck = makeClipKey(cand->source.value_or(-1), cand->Rotation);
                    if (!sheetNfpClipperCache.count(ck)) {
                        sheetNfpClipperCache[ck] = innerNfpToClipperCoordinates(innerNfp, config);
                    }
                    if (sameShapeAs >= 0) {
                        rotationCandidates[sameShapeAs] = {cand, innerNfp};
                        return false;                 // no further candidate
                    }
                    rotationCandidates.push_back({cand, innerNfp});
                    return true;
                };

                // SMART ROTATIONS (opt-in): the fixed sweep below steps 360/8 from the gene
                // angle, so a long plate that only fits within a few degrees of 0/180 is left
                // UNPLACED whenever the gene is off-grid of that window (rotations >= 12) —
                // and tilted parts are never tried. Instead try the part's OWN orientations
                // (min-area-rectangle / longest-edge alignment + quarter turns, optional tilts)
                // ahead of grid angles nearest the gene. Grain-constrained parts
                // (rotationCount > 0) keep the legacy path: they must stay on their N-grid.
                auto origIt = unrotatedById.end();
                if (config.smartRotations && part->rotationCount == 0 && !part->ownAngles.empty())
                    origIt = unrotatedById.find(part->Id);
                if (origIt != unrotatedById.end()) {
                    auto angles = smartCandidateAngles(part->Rotation, part->ownAngles, config);
                    if (config.inputOrder) for (float& a : angles) a = canonicalAngle(a, 0);
                    for (size_t ai = 0; ai < angles.size(); ai++) {
                        std::shared_ptr<NFP> cand = trialPart;   // ai == 0: the gene-rotated part
                        if (ai > 0) {
                            cand = std::make_shared<NFP>(rotatePolygon(*origIt->second, angles[ai]));
                            cand->Rotation = angles[ai];
                            cand->source = part->source;
                            cand->Id = part->Id;
                            cand->rotationCount = part->rotationCount;
                            cand->ownAngles = part->ownAngles;
                        }
                        if (tryCandidate(cand) && !config.tryAllRotations) break;
                    }
                }

                // SAFETY CAP (tryAllRotations only): with All-Rotations on we evaluate EVERY
                // orientation of EVERY part at EVERY placement, so cost/cache grow ~ rotations x parts^2.
                // A large "Rotations" value (e.g. 360/3600) then explodes the NFP cache -> OOM, which
                // shows up as "hung then died". Cap the number of orientations actually tried to 8 and
                // derive the angular STEP from the SAME capped count, so the 8 orientations stay evenly
                // spread over 360 (every 45). When tryAllRotations is OFF this is a no-op: effRotations
                // == config.rotations, the step is unchanged, and the loop still breaks at the first
                // valid rotation -> the fast path is byte-identical.
                // Per-part rotation override: a part with rotationCount > 0 is restricted
                // to ITS OWN N discrete orientations (e.g. grain-constrained rectangles
                // at 4 while freeform parts roam the global setting). 0 = global default.
                int effRotations = part->rotationCount > 0 ? part->rotationCount : config.rotations;
                if (config.tryAllRotations && effRotations > 8) effRotations = 8;
                if (origIt != unrotatedById.end()) effRotations = 0;   // smart path handled it
                const float rotStep = 360.0f / std::max(1, effRotations);
                // A limited part must stay on its own 360/N grid when the cap applies: 45 degree steps are not
                // multiples of 360/18 or 360/36. Take the grid angles nearest to the even spread instead.
                const int partRotations = part->rotationCount;
                const bool capOnGrid = partRotations > 8 && effRotations == 8;
                auto stepAfter = [&](int k) {
                    if (!capOnGrid) return rotStep;
                    auto gridIndex = [&](int m) { return (m * partRotations + effRotations / 2) / effRotations; };
                    return (gridIndex(k + 1) - gridIndex(k)) * (360.0f / partRotations);
                };
                for (j = 0; j < effRotations; j++) {
                    if (tryCandidate(trialPart) && !config.tryAllRotations) break;

                    // Rotate to next step
                    const float step = stepAfter(j);
                    auto r = std::make_shared<NFP>(rotatePolygon(*trialPart, step));
                    r->Rotation = trialPart->Rotation + step;
                    r->source = trialPart->source;
                    r->Id = trialPart->Id;
                    r->rotationCount = trialPart->rotationCount;
                    r->ownAngles = trialPart->ownAngles;
                    // >= so 360 normalizes to 0 — a float key of 360 is a DIFFERENT bit
                    // pattern than 0 and silently misses every rotation-keyed cache
                    // (DbCacheKey, clipCache).
                    if (r->Rotation >= 360.0f) {
                        r->Rotation = std::fmod(r->Rotation, 360.0f);
                    }
                    // From the unrotated part, not step by step: the caches shared by the threads are keyed
                    // by the angle, so the outline must depend on the angle only, not on the way to it.
                    if (config.inputOrder) r->Rotation = canonicalAngle(r->Rotation, part->rotationCount);
                    if (!config.faithful) {
                        const NFP fresh = rotatePolygon(*unrotatedById[part->Id], r->Rotation);
                        r->Points = fresh.Points;
                        r->children = fresh.children;
                    }
                    trialPart = r;
                }

                // FIT-ANGLE RESCUE: the part fits the empty sheet at NONE of its discrete
                // candidate angles (e.g. a 1250x100 plate on a 1200x800 sheet only fits in a
                // ~14 deg window around 27.5 deg, which a 45 deg grid never hits). Compute the
                // rotation intervals in which its convex hull's bounding box fits the sheet's
                // bounding rectangle and try the centres of the widest ones, for THIS part only.
                // The exact IFP in tryCandidate still decides containment (irregular sheets,
                // sheet holes). Costs nothing for parts that fit at a grid angle. Grain-
                // constrained parts (rotationCount > 0) are never rotated off their grid.
                // A limited part of which the cap above tried only 8 steps gets its other fitting steps.
                if (rotationCandidates.empty() && (part->rotationCount == 0 || capOnGrid)) {
                    auto it = unrotatedById.find(part->Id);
                    if (it != unrotatedById.end()) {
                        std::vector<float> angles;
                        if (capOnGrid) {
                            std::vector<float> tried;
                            float angle = part->Rotation;
                            for (int m = 0; m < effRotations; m++) { tried.push_back(angle); angle += stepAfter(m); }
                            // strictOrder asks for this very sheet: a step that fits another one does not help
                            const auto own = GeometryUtil::getPolygonBounds(*sheet);
                            angles = computeFitSteps(*it->second, partRotations, tried, *sheet,
                                                     config.strictOrder ? std::vector<std::pair<double, double>>{{own.width, own.height}} : sheetSizes);
                        } else {
                            angles = computeFitAngles(*it->second, *sheet);
                        }
                        for (float a : angles) {
                            if (config.inputOrder) a = canonicalAngle(a, part->rotationCount);
                            auto cand = std::make_shared<NFP>(rotatePolygon(*it->second, a));
                            cand->Rotation = a;
                            cand->source = part->source;
                            cand->Id = part->Id;
                            cand->rotationCount = part->rotationCount;
                            cand->ownAngles = part->ownAngles;
                            if (tryCandidate(cand) && !config.tryAllRotations) break;
                        }
                    }
                }
            };
            collectCandidates(sheet, rotationCandidates, sheetNfpClipperCache);

            // strictOrder: is there a later sheet that can take the part while it is empty?
            const auto fitsLaterSheet = [&]() {
                std::vector<const NFP*> refused;
                if (rotationCandidates.empty()) refused.push_back(sheet.get());
                for (const auto& later : sheets) {
                    if (!rotationCandidates.empty() && sameShape(*sheet, *later)) return true;
                    if (std::any_of(refused.begin(), refused.end(), [&](const NFP* s) { return sameShape(*s, *later); })) continue;
                    std::vector<RotationCandidate> there;
                    ClipperSheets unused;
                    collectCandidates(later, there, unused);
                    if (!there.empty()) return true;
                    refused.push_back(later.get());
                }
                return false;
            };

            // part unplaceable at any rotation: leave it unplaced (fitness penalty below)
            // and keep nesting the remaining parts.
            if (rotationCandidates.empty()) {
                if (config.strictOrder && !aborted() && fitsLaterSheet()) { sheetClosed = true; break; }
                continue;
            }

            // inputOrder: a locked gene uses the first candidate (its own angle, when the part fits
            // the sheet at it) and falls back to the others only where that one finds no position.
            const bool geneFirst = part->rotationLocked;
            const double partHeightWeight = (part->placePolicy >= 0 && !config.faithful)
                                                ? config.policyHeightWeight(part->placePolicy) : config.heightWeight;
            // exactFit: the first part of a sheet takes the angle of its gene too. Below, the candidate with the
            // smallest reference position wins, which is the same angle for a part whatever the search proposes;
            // a sheet that only fills with the first part turned was out of reach.
            if ((geneFirst || (config.exactFit)) && placed.empty())
                rotationCandidates.erase(rotationCandidates.begin() + 1, rotationCandidates.end());

            hasPosition = false;

            if (placed.empty()) {
                // first placement — top left corner across all rotation candidates
                for (auto& cand : rotationCandidates) {
                    auto& candPart = cand.rotatedPart;
                    auto& sheetNfp = cand.sheetNfp;
                    for (j = 0; j < static_cast<int>(sheetNfp.size()); j++) {
                        for (k = 0; k < sheetNfp[j]->length(); k++) {
                            if (!hasPosition ||
                                (((*sheetNfp[j])[k].x - (*candPart)[0].x) < position.x) ||
                                (GeometryUtil::_almostEqual((*sheetNfp[j])[k].x - (*candPart)[0].x, position.x)
                                 && (((*sheetNfp[j])[k].y - (*candPart)[0].y) < position.y))) {
                                position = PlacementItem();
                                position.x = (*sheetNfp[j])[k].x - (*candPart)[0].x;
                                position.y = (*sheetNfp[j])[k].y - (*candPart)[0].y;
                                position.id = candPart->Id;
                                position.rotation = candPart->Rotation;
                                position.source = candPart->source.value();
                                hasPosition = true;
                                part = candPart; // track winner
                            }
                        }
                    }
                }

                if (!hasPosition) {
                    throw std::runtime_error("position null");
                }
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr) {
                    std::cerr << "[NFP_VERIFY_PLACE] first id=" << part->Id
                              << " src=" << part->source.value_or(-1)
                              << " rot=" << part->Rotation
                              << " pos=(" << position.x << "," << position.y << ")\n";
                }
                parts[i] = part;
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                placements.push_back(position);
                placed.push_back(part);
                placedEdges.add(*part, position.x, position.y);
                totalPlaced++;
                continue;
            }

            // === Phase B: Score all rotation candidates, pick global best ===
            // Pre-compute allpoints for scoring (same for all rotations)
            allpoints.Points.clear();
            for (m = 0; m < static_cast<int>(placed.size()); m++) {
                for (n = 0; n < placed[m]->length(); n++) {
                    allpoints.AddPoint(Point(
                        (*placed[m])[n].x + placements[m].x,
                        (*placed[m])[n].y + placements[m].y));
                }
            }

            PolygonBounds allbounds;
            bool useHull = false;
            std::vector<HullPt> sortedAllPts;   // squeeze: layout hull, pre-sorted once per part
            if (config.placementType == PlacementTypeEnum::gravity || config.placementType == PlacementTypeEnum::box ||
                config.placementType == PlacementTypeEnum::bottomLeft) {
                allbounds = GeometryUtil::getPolygonBounds(allpoints);
            } else {
                auto hullResult = getHull(allpoints);
                allpoints = *hullResult;
                useHull = true;
                sortedAllPts.reserve(allpoints.length());
                for (n = 0; n < allpoints.length(); n++)
                    sortedAllPts.push_back({allpoints[n].x, allpoints[n].y});
                std::sort(sortedAllPts.begin(), sortedAllPts.end(), hullPtLess);
            }

            // Q4b: anchor the gravity pull at the SHEET ORIGIN, not the layout centroid
            // (non-faithful). Among candidates with equal bbox growth — e.g. every
            // position inside a hole island — the centroid pull scattered parts
            // mid-region and fragmented holes; an origin pull packs bottom-left both
            // globally and inside islands.
            double gravityCx = config.faithful ? (allbounds.x + allbounds.width / 2.0) : 0.0;
            double gravityCy = config.faithful ? (allbounds.y + allbounds.height / 2.0) : 0.0;

            minwidth = std::nullopt;
            minarea = std::nullopt;
            std::optional<double> minx;
            std::optional<double> miny;
            std::shared_ptr<NFP> winnerPart;
            Clipper2Lib::Paths64 winnerCombinedNfp;

            // Per-candidate result for parallel evaluation
            struct CandResult {
                bool valid = false;
                bool noRoom = false;      // the free region of this orientation is empty
                double bestArea = 0;
                double bestWidth = 0;
                double bestX = 0;
                double bestY = 0;
                PlacementItem position;
                std::shared_ptr<NFP> part;
                Clipper2Lib::Paths64 combinedNfp;
            };

            int numCands = static_cast<int>(rotationCandidates.size());
            std::vector<CandResult> candResults(numCands);

            auto evalCandidate = [&](int ci) {
                auto& cand = rotationCandidates[ci];
                auto& candPart = cand.rotatedPart;
                auto& sheetNfp = cand.sheetNfp;
                auto& result = candResults[ci];

                // Sheet IFP in clipper coordinates — memoized in Phase A (read-only here)
                const auto& candClipperSheetNfp =
                    sheetNfpClipperCache.at(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));
                (void)sheetNfp;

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
                bool localError = false;
                int startIndex = 0;

                if (noRoom.count(makeClipKey(candPart->source.value_or(-1), candPart->Rotation))) {
                    profCount(kNoRoomSkips);
                    return;
                }
                profCount(kRotationCands);
                long long unionIn = 0;
                if (EnableCaches) {
                    auto itc = clipCache.find(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));
                    if (itc != clipCache.end() && itc->second.index < static_cast<int>(placed.size())) {
                        clipperOp.AddSubject(itc->second.nfpp);
                        startIndex = itc->second.index;
                        profCount(kUnionSeeded);
                        if (profOn()) unionIn += pointCount(itc->second.nfpp);
                    }
                }

                for (int jj = startIndex; jj < static_cast<int>(placed.size()); jj++) {
                    ProfTimer ptNfp(prof(0));
                    auto nfpRaw = getOuterNfp(*placed[jj], *candPart, 0);
                    if (!nfpRaw) {
                        localError = true;
                        break;
                    }
                    auto clipperNfpPaths = nfpToClipperWithShift(*nfpRaw, config.clipperScale, placements[jj].x, placements[jj].y);
                    if (profOn()) unionIn += pointCount(clipperNfpPaths);
                    clipperOp.AddSubject(clipperNfpPaths);
                }

                if (localError) return;

                Clipper2Lib::Paths64 unionResult;
                {
                    ProfTimer ptU(prof(1));
                    if (!clipperOp.Execute(Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, unionResult)) {
                        return;
                    }
                }
                if (profOn()) {
                    profCount(kUnionInPoints, unionIn);
                    profCount(kUnionOutPoints, pointCount(unionResult));
                }

                // Difference with sheet polygon
                Clipper2Lib::Paths64 _finalNfp;
                {
                    ProfTimer ptDiff(prof(6));
                    Clipper2Lib::Clipper64 clipper2;
                    clipper2.AddClip(unionResult);
                    Clipper2Lib::Paths64 sheetSubject(candClipperSheetNfp.begin(), candClipperSheetNfp.end());
                    clipper2.AddSubject(sheetSubject);
                    if (!clipper2.Execute(Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, _finalNfp)) {
                        return;
                    }
                }
                ProfTimer ptRest(prof(2));

                if (_finalNfp.empty()) {
                    profCount(kDiffEmpty);
                    result.noRoom = true;
                    return;
                }

                std::vector<NFP> localFinalNfpList;
                for (int jj = 0; jj < static_cast<int>(_finalNfp.size()); jj++) {
                    localFinalNfpList.push_back(toNestCoordinates(_finalNfp[jj], config.clipperScale));
                }

                if (config.edgeSamples > 0) {
                    for (auto& nf : localFinalNfpList)
                        nf = densifyPath(nf, config.edgeSamples);
                }

                // Compute part bounds for this rotation
                PolygonBounds partbounds;
                if (!useHull) {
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

                const bool bboxScoring = (config.placementType == PlacementTypeEnum::gravity ||
                                          config.placementType == PlacementTypeEnum::box ||
                                          config.placementType == PlacementTypeEnum::bottomLeft);
                const bool bottomLeft = config.placementType == PlacementTypeEnum::bottomLeft;
                // Hoisted scalar bounds of the placed-parts layout (box/gravity scoring is
                // pure min/max arithmetic — no per-candidate polygon allocation).
                const double abMinX = allbounds.x, abMinY = allbounds.y;
                const double abMaxX = allbounds.x + allbounds.width;
                const double abMaxY = allbounds.y + allbounds.height;

                // Squeeze: part points sorted once per rotation candidate; per-position
                // hull = merge of the two pre-sorted sets (thread-local scratch).
                std::vector<HullPt> sortedPartPts, hullScratch;
                std::vector<int> upperScratch, lowerScratch;
                if (!bboxScoring) {
                    sortedPartPts.reserve(candPart->length());
                    for (int mm = 0; mm < candPart->length(); mm++)
                        sortedPartPts.push_back({(*candPart)[mm].x, (*candPart)[mm].y});
                    std::sort(sortedPartPts.begin(), sortedPartPts.end(), hullPtLess);
                }

                // Contact re-ranking (non-faithful, bbox modes): collect every candidate,
                // then among near-ties of the primary score pick the max contact length.
                struct CandPos { double sx, sy, area, width; };
                const bool useContact = bboxScoring && !config.faithful && !bottomLeft;
                std::vector<CandPos> contactCands;
                if (useContact) contactCands.reserve(256);

                for (int jj = 0; jj < static_cast<int>(localFinalNfpList.size()); jj++) {
                    auto& nf = localFinalNfpList[jj];
                    profCount(kPositions, nf.length());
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
                                area = partbounds.x + sx;          // left edge; ties: lowest (below)
                            } else if (config.placementType == PlacementTypeEnum::gravity) {
                                area = 2.0 * rectWidth + partHeightWeight * rectHeight;
                            } else {
                                area = rectWidth * rectHeight;
                            }

                            if (config.gravityWeight > 0 && !bottomLeft) {
                                double partCx = partbounds.x + partbounds.width / 2.0 + sx;
                                double partCy = partbounds.y + partbounds.height / 2.0 + sy;
                                double dist = std::sqrt((partCx - gravityCx) * (partCx - gravityCx) +
                                                        (partCy - gravityCy) * (partCy - gravityCy));
                                area += config.gravityWeight * dist;
                            }
                        } else {
                            area = hullAreaMergedSorted(sortedAllPts, sortedPartPts, sx, sy,
                                                        hullScratch, upperScratch, lowerScratch);
                        }

                        if (useContact) {
                            contactCands.push_back({sx, sy, area, rectWidth});
                            continue;
                        }

                        if (!localMinArea.has_value() ||
                            area < *localMinArea ||
                            (GeometryUtil::_almostEqual(*localMinArea, area) && (!localMinX.has_value() || sx < *localMinX)) ||
                            (GeometryUtil::_almostEqual(*localMinArea, area) && localMinX.has_value() && GeometryUtil::_almostEqual(sx, *localMinX) && sy < localMinY)) {
                            localMinArea = area;
                            result.bestArea = area;
                            result.bestWidth = bboxScoring ? rectWidth : 0;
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

                if (useContact && !contactCands.empty()) {
                    // Primary score: min area. Near-ties (within 0.2%) re-ranked by
                    // touching perimeter; remaining ties by min x, then min y.
                    double minArea = contactCands[0].area;
                    for (auto& c : contactCands) minArea = std::min(minArea, c.area);
                    const double tieTol = 0.01 * std::max(1.0, std::fabs(minArea));

                    const std::array<double, 4> partBox = {partbounds.x, partbounds.y,
                                                           partbounds.x + partbounds.width, partbounds.y + partbounds.height};
                    std::array<double, 4> partExtent = {(*candPart)[0].x, (*candPart)[0].y, (*candPart)[0].x, (*candPart)[0].y};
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
                        if (c.area > minArea + tieTol) continue;
                        if (evals < 64) profCount(kContactEvals);
                        double ct = (evals++ < 64)
                                        ? contactLength(*candPart, c.sx, c.sy, placedEdges, *sheet, 1e-3,
                                                        partBox, partExtent, closeEdges, closeSheetEdges)
                                        : 0;   // cap: degenerate flush runs stay bounded
                        if (!best || ct > bestContact + 1e-9 ||
                            (std::fabs(ct - bestContact) <= 1e-9 &&
                             (c.sx < best->sx || (GeometryUtil::_almostEqual(c.sx, best->sx) && c.sy < best->sy)))) {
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

                // Fill the winning PlacementItem + union copy ONCE after the scan (identical
                // outcome — previously rebuilt per improving candidate).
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
            };

            // Evaluate rotation candidates in parallel
            if (geneFirst) evalCandidate(0);
            if (geneFirst && candResults[0].valid) {}   // the locked angle works: no other is considered
            else
            if (UseParallel && numCands > 1) {
                int numThreads = std::min(maxThreads(), numCands);
                if (numThreads < 1) numThreads = 1;

                std::atomic<int> nextCand{0};
                auto candWorker = [&]() {
                    for (;;) {
                        int ci = nextCand.fetch_add(1);
                        if (ci >= numCands) break;
                        evalCandidate(ci);
                    }
                };
                std::vector<std::thread> threads;
                for (int t = 1; t < numThreads; t++) threads.emplace_back(candWorker);
                candWorker();
                for (auto& t : threads) t.join();
            } else {
                for (int ci = 0; ci < numCands; ci++) {
                    evalCandidate(ci);
                }
            }

            profCount(kSteps);
            // written here, after the candidate threads have joined (they only read the set)
            for (int ci = 0; ci < numCands; ci++) {
                if (!candResults[ci].noRoom) continue;
                const auto& full = rotationCandidates[ci].rotatedPart;
                noRoom.insert(makeClipKey(full->source.value_or(-1), full->Rotation));
            }
            // Pick global best from candidate results
            int winnerCi = -1;
            for (int ci = 0; ci < numCands; ci++) {
                auto& r = candResults[ci];
                if (!r.valid) continue;

                if (!minarea.has_value() ||
                    r.bestArea < *minarea ||
                    (GeometryUtil::_almostEqual(*minarea, r.bestArea) && (!minx.has_value() || r.bestX < *minx)) ||
                    (GeometryUtil::_almostEqual(*minarea, r.bestArea) && minx.has_value() && GeometryUtil::_almostEqual(r.bestX, *minx) && r.bestY < miny)) {
                    minarea = r.bestArea;
                    minwidth = r.bestWidth;
                    position = r.position;
                    hasPosition = true;
                    winnerPart = r.part;
                    winnerCi = ci;
                    if (!minx.has_value() || r.bestX < *minx) {
                        minx = r.bestX;
                    }
                    if (!miny.has_value() || r.bestY < *miny) {
                        miny = r.bestY;
                    }
                }
            }
            // end rotation candidates evaluation
            if (!hasPosition) profCount(kStepsNoPosition);

            if (hasPosition) {
                // Debug guard (env NFP_VERIFY_PLACE=1): the winning position's reference point
                // must lie ON the combined-NFP boundary (contact) or outside — strictly inside
                // means the part overlaps an already-placed part. Dumps the offending geometry.
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr) {
                    winnerCombinedNfp = candResults[winnerCi].combinedNfp;
                    Clipper2Lib::Point64 refPt(
                        static_cast<int64_t>(std::llround(((*winnerPart)[0].x + position.x) * config.clipperScale)),
                        static_cast<int64_t>(std::llround(((*winnerPart)[0].y + position.y) * config.clipperScale)));
                    int winding = 0;
                    bool onBoundary = false;
                    for (auto& pth : winnerCombinedNfp) {
                        auto rIn = Clipper2Lib::PointInPolygon(refPt, pth);
                        if (rIn == Clipper2Lib::PointInPolygonResult::IsOn) { onBoundary = true; break; }
                        if (rIn == Clipper2Lib::PointInPolygonResult::IsInside)
                            winding += Clipper2Lib::Area(pth) > 0 ? 1 : -1;
                    }
                    std::cerr << "[NFP_VERIFY_PLACE] place id=" << winnerPart->Id
                              << " src=" << winnerPart->source.value_or(-1)
                              << " rot=" << winnerPart->Rotation
                              << " pos=(" << position.x << "," << position.y << ")"
                              << " placed_before=" << placed.size()
                              << " unionPaths=" << winnerCombinedNfp.size()
                              << " refPt=" << (onBoundary ? "ON" : (winding != 0 ? "INSIDE" : "OUT"))
                              << "\n";
                    if (!onBoundary && winding != 0) {
                        std::cerr << "[NFP_VERIFY_PLACE] BUG: part src=" << winnerPart->source.value_or(-1)
                                  << " rot=" << winnerPart->Rotation
                                  << " placed STRICTLY INSIDE combined NFP at (" << position.x
                                  << ", " << position.y << "), placed_count=" << placed.size()
                                  << ", union paths=" << winnerCombinedNfp.size() << "\n";
                        for (auto& pth : winnerCombinedNfp) {
                            std::cerr << "  union path area=" << (Clipper2Lib::Area(pth) /
                                         (config.clipperScale * config.clipperScale)) << ":";
                            for (auto& pt : pth)
                                std::cerr << " " << (pt.x / config.clipperScale) << ","
                                          << (pt.y / config.clipperScale);
                            std::cerr << "\n";
                        }
                        std::cerr << "  ref point: " << ((*winnerPart)[0].x + position.x) << ","
                                  << ((*winnerPart)[0].y + position.y) << "\n";
                    }
                }

                // Cache EVERY valid candidate's union (not just the winner): each union
                // covers placed[0..size-1] for its (source, rotation) key, so duplicate-
                // quantity parts and losing rotations of later parts seed from it and
                // union only the parts placed since (deepnest's incremental clipCache).
                // Written on the main thread strictly after the candidate threads joined.
                if (EnableCaches) {
                    for (auto& r : candResults) {
                        if (!r.valid) continue;
                        ClipCacheItem cacheItem;
                        cacheItem.index = static_cast<int>(placed.size()) - 1;
                        cacheItem.nfpp = std::move(r.combinedNfp);
                        clipCache[makeClipKey(r.part->source.value_or(-1), r.part->Rotation)] =
                            std::move(cacheItem);
                    }
                }

                part = winnerPart;
                parts[i] = winnerPart;
                placed.push_back(part);
                totalPlaced++;
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                placements.push_back(position);
                placedEdges.add(*part, position.x, position.y);
            } else if (config.strictOrder && !aborted()) {
                const double area = std::fabs(GeometryUtil::polygonArea(*part));
                if (area < refusedArea && placeTogether(i)) continue;
                refusedArea = std::min(refusedArea, area);
                if (fitsLaterSheet()) { sheetClosed = true; break; }
            }
        }

        // Compaction: re-place each part into tighter positions
        if (!placed.empty() && config.compactionPasses > 0) {
            compactPlacements(placed, placements, *sheet, config);
        }

        // Debug guard (env NFP_VERIFY_OVERLAP=1): pairwise intersection area of the placed outlines.
        if (std::getenv("NFP_VERIFY_OVERLAP") != nullptr) {
            for (size_t a = 0; a < placed.size(); a++) {
                for (size_t b = a + 1; b < placed.size(); b++) {
                    Clipper2Lib::Paths64 pa{ClipperUtil::ScaleUpPathsShifted(*placed[a], 1e4, placements[a].x, placements[a].y)};
                    Clipper2Lib::Paths64 pb{ClipperUtil::ScaleUpPathsShifted(*placed[b], 1e4, placements[b].x, placements[b].y)};
                    double ia = 0;
                    for (auto& q : Clipper2Lib::Intersect(pa, pb, Clipper2Lib::FillRule::NonZero))
                        ia += std::fabs(Clipper2Lib::Area(q)) / 1e8;
                    if (ia > 1e-3) {
                        std::cerr << "[NFP_VERIFY_OVERLAP] area=" << ia << " A(order " << a << ") src=" << placed[a]->source.value_or(-1)
                                  << " rot=" << placed[a]->Rotation << " at (" << placements[a].x << "," << placements[a].y << ")"
                                  << "  B(order " << b << ") src=" << placed[b]->source.value_or(-1) << " rot=" << placed[b]->Rotation
                                  << " at (" << placements[b].x << "," << placements[b].y << ")\n";
                        auto nf = getOuterNfp(*placed[a], *placed[b], 0);
                        if (nf) {
                            std::cerr << "  nfp(A,B) outer:";
                            for (auto& pt : nf->Points) std::cerr << " " << pt.x << "," << pt.y;
                            std::cerr << "\n  children=" << nf->children.size() << "  B[0]=" << (*placed[b])[0].x << "," << (*placed[b])[0].y << "\n";
                            for (auto& ch : nf->children) {
                                std::cerr << "   child lobe=" << ch->forbiddenLobe << ":";
                                for (auto& pt : ch->Points) std::cerr << " " << pt.x << "," << pt.y;
                                std::cerr << "\n";
                            }
                        }
                        std::cerr << "  A:";
                        for (auto& pt : placed[a]->Points) std::cerr << " " << pt.x << "," << pt.y;
                        std::cerr << "\n  B:";
                        for (auto& pt : placed[b]->Points) std::cerr << " " << pt.x << "," << pt.y;
                        std::cerr << "\n";
                    }
                }
            }
        }

        // Recompute minwidth/minarea after compaction
        const bool ownFitnessWeight = !std::isnan(config.fitnessHeightWeight) && !config.faithful;
        if (!placed.empty() && (config.compactionPasses > 0 || ownFitnessWeight || (config.cleanFitness && !config.faithful) || config.strictOrder ||
                                config.placementType == PlacementTypeEnum::bottomLeft)) {
            // Recompute minwidth/minarea from compacted layout
            NFP allPtsFinal;
            for (i = 0; i < static_cast<int>(placed.size()); i++) {
                for (j = 0; j < placed[i]->length(); j++) {
                    allPtsFinal.AddPoint(Point(
                        (*placed[i])[j].x + placements[i].x,
                        (*placed[i])[j].y + placements[i].y));
                }
            }
            auto bounds = GeometryUtil::getPolygonBounds(allPtsFinal);
            minwidth = bounds.width;
            if (config.placementType == PlacementTypeEnum::gravity || config.placementType == PlacementTypeEnum::bottomLeft) {
                minarea = 2.0 * bounds.width + (ownFitnessWeight ? config.fitnessHeightWeight : config.heightWeight) * bounds.height;
            } else {
                minarea = bounds.width * bounds.height;
            }
        }

        // A sheet costs its area when it takes a part. One that takes none is skipped: it costs nothing when a later
        // sheet is used, and as before when the nest ends without one (parts are left over then).
        if (placements.empty()) {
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
            // canonical C#: only minwidth/sheetarea (minarea is the local position-selection metric)
            fitness += config.faithful ? (*minwidth / sheetarea) : ((*minwidth / sheetarea) + *minarea);
        }

        // Remove placed parts
        for (i = 0; i < static_cast<int>(placed.size()); i++) {
            for (j = 0; j < static_cast<int>(parts.size()); j++) {
                if (parts[j].get() == placed[i].get()) {
                    parts.erase(parts.begin() + j);
                    break;
                }
            }
        }

        if (!placements.empty()) {
            SheetPlacementItem item;
            item.sheetId = sheet->Id;
            item.sheetSource = sheet->source.value();
            item.sheetplacements = placements;
            allplacements.push_back(item);
        } else if (aborted()) {
            break;
        } else if (config.strictOrder) {
            if (!sheetClosed) break;       // no sheet from here on takes any of the parts left
        } else {
            // None of the parts left fits this sheet, so none will fit a later sheet of the same shape: those are
            // decided here, once. Sheets of another shape follow, they may be larger.
            sheets.erase(std::remove_if(sheets.begin(), sheets.end(),
                                        [&](const auto& later) { return sameShape(*sheet, *later); }), sheets.end());
        }

        if (sheets.empty()) break;
    }
    totalsheetarea += skippedArea;
    fitness += skippedCost;

    // Parts that couldn't be placed — penalty. Canonical C#: +2 per unplaced part.
    for (i = 0; i < static_cast<int>(parts.size()); i++) {
        fitness += config.faithful ? 2.0 : (100000000.0 * (std::fabs(GeometryUtil::polygonArea(*parts[i])) / totalsheetarea));
    }

    SheetPlacement result;
    result.placements = {allplacements};
    result.fitness = fitness;

    return result;
}
