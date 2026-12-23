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

// Debug print (env NFP_VERIFY_PLACE=1): the reference point of the chosen position must lie ON the union of the
// no-fit polygons (contact) or outside. Strictly inside means the part overlaps a placed part; then the union is
// printed too.
static void reportPlacement(const NFP& part, const PlacementItem& position, const Clipper2Lib::Paths64& unionOfNfps,
                            size_t placedBefore, double clipperScale) {
    Clipper2Lib::Point64 refPt(
        static_cast<int64_t>(std::llround((part[0].x + position.x) * clipperScale)),
        static_cast<int64_t>(std::llround((part[0].y + position.y) * clipperScale)));
    int winding = 0;
    bool onBoundary = false;
    for (auto& pth : unionOfNfps) {
        auto rIn = Clipper2Lib::PointInPolygon(refPt, pth);
        if (rIn == Clipper2Lib::PointInPolygonResult::IsOn) { onBoundary = true; break; }
        if (rIn == Clipper2Lib::PointInPolygonResult::IsInside)
            winding += Clipper2Lib::Area(pth) > 0 ? 1 : -1;
    }
    std::cerr << "[NFP_VERIFY_PLACE] place id=" << part.Id
              << " src=" << part.source.value_or(-1)
              << " rot=" << part.Rotation
              << " pos=(" << position.x << "," << position.y << ")"
              << " placed_before=" << placedBefore
              << " unionPaths=" << unionOfNfps.size()
              << " refPt=" << (onBoundary ? "ON" : (winding != 0 ? "INSIDE" : "OUT"))
              << "\n";
    if (!onBoundary && winding != 0) {
        std::cerr << "[NFP_VERIFY_PLACE] BUG: part src=" << part.source.value_or(-1)
                  << " rot=" << part.Rotation
                  << " placed STRICTLY INSIDE combined NFP at (" << position.x
                  << ", " << position.y << "), placed_count=" << placedBefore
                  << ", union paths=" << unionOfNfps.size() << "\n";
        for (auto& pth : unionOfNfps) {
            std::cerr << "  union path area=" << (Clipper2Lib::Area(pth) /
                         (clipperScale * clipperScale)) << ":";
            for (auto& pt : pth)
                std::cerr << " " << (pt.x / clipperScale) << ","
                          << (pt.y / clipperScale);
            std::cerr << "\n";
        }
        std::cerr << "  ref point: " << (part[0].x + position.x) << ","
                  << (part[0].y + position.y) << "\n";
    }
}

// Debug print (env NFP_VERIFY_OVERLAP=1): every pair of placed outlines that overlaps, with its no-fit polygon.
static void reportOverlaps(NfpWorker& worker, const std::vector<std::shared_ptr<NFP>>& placed, const std::vector<PlacementItem>& placements) {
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
                auto nf = worker.getOuterNfp(*placed[a], *placed[b], 0);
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

// `drawn` turned by `degrees`, with what the search knows about the part `like`. A candidate angle (whole = false)
// carries neither the lock of its gene nor the placement policy: both are read from the part as the individual
// brought it.
static std::shared_ptr<NFP> turnedCopy(const NFP& drawn, float degrees, const NFP& like, bool whole) {
    auto r = std::make_shared<NFP>(NfpWorker::rotatePolygon(drawn, degrees));
    r->Rotation = degrees;
    r->source = like.source;
    r->Id = like.Id;
    r->rotationCount = like.rotationCount;
    r->ownAngles = like.ownAngles;
    if (whole) {
        r->rotationLocked = like.rotationLocked;
        r->placePolicy = like.placePolicy;
    }
    return r;
}

namespace {

// What stays the same while one individual is placed.
struct Individual {
    NfpWorker& worker;
    const NestConfig& config;
    // The parts as drawn, by instance Id (unique per individual): a candidate angle turns the part as drawn by an
    // absolute angle, never the copy at the angle of the gene by a further step.
    std::unordered_map<int, std::shared_ptr<NFP>> unrotatedById;
    // source -> k: the part maps onto itself after a turn of 360/k (see skipEquivalentRotations)
    std::unordered_map<int, int> symmetryOf;
    std::vector<std::pair<double, double>> sheetSizes;   // width and height of every sheet of the job, for computeFitSteps
};

// The inner-fit region of a sheet in Clipper coordinates, by (source, angle) of the part.
using ClipperSheets = std::unordered_map<uint64_t, std::vector<Clipper2Lib::Path64>>;

// The sweep over the angle grid of a part: `count` angles, `step` apart, starting at the angle of the gene.
struct GridSweep {
    int count;            // 0: the part's own angles were tried instead
    float step;
    int partRotations;    // the part's own number of steps, 0 = none
    // A limited part must stay on its own 360/N grid when the cap of 8 applies: 45 degree steps are not multiples
    // of 360/18 or 360/36. The grid angles nearest to the even spread are taken instead.
    bool capOnGrid;
    float stepAfter(int k) const {
        if (!capOnGrid) return step;
        const auto gridIndex = [&](int m) { return (m * partRotations + count / 2) / count; };
        return (gridIndex(k + 1) - gridIndex(k)) * (360.0f / partRotations);
    }
};

// The angles at which one part fits one sheet while it is empty, each with the inner-fit region of the sheet.
// Three sources in this order: the part's own angles (smart rotations), the grid from the angle of the gene, and,
// when none of them fits, the angles at which the box of the part fits the box of the sheet.
struct CandidateList {
    Individual& all;
    const std::shared_ptr<NFP>& part;                 // at the angle of its gene
    const std::shared_ptr<NFP>& sheet;
    std::vector<RotationCandidate>& found;
    ClipperSheets& sheetRegions;
    int symmetry;                                     // the part looks the same after a turn of 360 / symmetry

    // Returns true when cand fits the sheet and was added as a candidate.
    bool add(const std::shared_ptr<NFP>& cand) {
        // The same shape as an angle already taken: nothing new to find. Of such angles the
        // smallest is the one evaluated, whatever the order they come in, so the reported
        // angle does not depend on the gene (a locked gene, always first, keeps its own).
        int sameShapeAs = -1;
        if (symmetry > 1)
            for (size_t t = 0; t < found.size(); t++)
                if (equivalentAngles(found[t].rotatedPart->Rotation, cand->Rotation, symmetry)) {
                    sameShapeAs = static_cast<int>(t);
                    break;
                }
        if (sameShapeAs >= 0) {
            profCount(NfpWorker::kEquivalentSkips);
            const bool keepTaken = (sameShapeAs == 0 && part->rotationLocked) ||
                                   !(cand->Rotation < found[sameShapeAs].rotatedPart->Rotation);
            if (keepTaken) return false;
        }
        auto innerNfp = all.worker.getInnerNfp(*sheet, *cand, 0, all.config);
        if (innerNfp.empty()) return false;
        if (innerNfp[0]->length() == 0) {
            throw std::runtime_error("sheetNfp[0] has 0 points");
        }
        // The Clipper form of the region is kept per (source, angle): every copy of the part and every
        // repeated angle would convert it again. Filled HERE, before the candidates are evaluated, so the
        // threads that evaluate them only read the map.
        uint64_t ck = makeClipKey(cand->source.value_or(-1), cand->Rotation);
        if (!sheetRegions.count(ck)) {
            sheetRegions[ck] = NfpWorker::innerNfpToClipperCoordinates(innerNfp, all.config);
        }
        if (sameShapeAs >= 0) {
            found[sameShapeAs] = {cand, innerNfp};
            return false;                 // no further candidate
        }
        found.push_back({cand, innerNfp});
        return true;
    }

    // SMART ROTATIONS (opt-in): the grid sweep steps 360/8 from the gene angle, so a long plate that only
    // fits within a few degrees of 0/180 is left UNPLACED whenever the gene is off-grid of that window
    // (rotations >= 12), and tilted parts are never tried. Instead the part's OWN orientations are tried
    // (min-area-rectangle / longest-edge alignment + quarter turns, optional tilts) ahead of grid angles
    // nearest the gene. Parts with their own limit (rotationCount > 0) keep the grid: they must stay on it.
    // Returns true when this path took the part.
    bool addOwnAngles() {
        const NestConfig& config = all.config;
        if (!(config.smartRotations && part->rotationCount == 0 && !part->ownAngles.empty())) return false;
        const auto drawn = all.unrotatedById.find(part->Id);
        if (drawn == all.unrotatedById.end()) return false;
        auto angles = NfpWorker::smartCandidateAngles(part->Rotation, part->ownAngles, config);
        if (config.inputOrder) for (float& a : angles) a = canonicalAngle(a, 0);
        for (size_t ai = 0; ai < angles.size(); ai++) {
            std::shared_ptr<NFP> cand = part;   // ai == 0: the gene-rotated part
            if (ai > 0) cand = turnedCopy(*drawn->second, angles[ai], *part, false);
            if (add(cand) && !config.tryAllRotations) break;
        }
        return true;
    }

    // SAFETY CAP (tryAllRotations only): with All Rotations on EVERY orientation of EVERY part is evaluated at
    // EVERY placement, so cost and cache grow with rotations x parts^2. A large "Rotations" value (360, 3600)
    // then exhausts the memory. The orientations tried are capped at 8 and the step follows the capped count,
    // so they stay evenly spread. With tryAllRotations off nothing changes: the sweep ends at the first angle
    // that fits. A part with its own number of steps (rotationCount > 0) sweeps those, 0 = the general setting.
    GridSweep sweep(bool ownAnglesTried) const {
        int count = part->rotationCount > 0 ? part->rotationCount : all.config.rotations;
        if (all.config.tryAllRotations && count > 8) count = 8;
        if (ownAnglesTried) count = 0;
        return {count, 360.0f / std::max(1, count), part->rotationCount, part->rotationCount > 8 && count == 8};
    }

    void addGridAngles(const GridSweep& grid) {
        const NestConfig& config = all.config;
        auto trialPart = part;
        for (int j = 0; j < grid.count; j++) {
            if (add(trialPart) && !config.tryAllRotations) break;

            const float step = grid.stepAfter(j);
            auto r = turnedCopy(*trialPart, step, *trialPart, false);
            r->Rotation = trialPart->Rotation + step;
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
                const NFP fresh = NfpWorker::rotatePolygon(*all.unrotatedById[part->Id], r->Rotation);
                r->Points = fresh.Points;
                r->children = fresh.children;
            }
            trialPart = r;
        }
    }

    // FIT-ANGLE RESCUE: the part fits the empty sheet at NONE of its candidate angles (a 1250x100 plate on a
    // 1200x800 sheet only fits in a window of about 14 degrees around 27.5, which a 45 degree grid never hits).
    // The rotation intervals in which the box of its convex hull fits the box of the sheet are computed and the
    // centres of the widest ones tried, for THIS part only. The exact region in add() still decides (irregular
    // sheets, sheet holes). Costs nothing for parts that fit at a grid angle. Parts with their own limit are never
    // turned off their grid; one of which the cap tried only 8 steps gets its other fitting steps.
    void addFittingAngles(const GridSweep& grid) {
        const NestConfig& config = all.config;
        auto it = all.unrotatedById.find(part->Id);
        if (it == all.unrotatedById.end()) return;
        std::vector<float> angles;
        if (grid.capOnGrid) {
            std::vector<float> tried;
            float angle = part->Rotation;
            for (int m = 0; m < grid.count; m++) { tried.push_back(angle); angle += grid.stepAfter(m); }
            // strictOrder asks for this very sheet: a step that fits another one does not help
            const auto own = GeometryUtil::getPolygonBounds(*sheet);
            angles = NfpWorker::computeFitSteps(*it->second, grid.partRotations, tried, *sheet,
                                                config.strictOrder ? std::vector<std::pair<double, double>>{{own.width, own.height}} : all.sheetSizes);
        } else {
            angles = NfpWorker::computeFitAngles(*it->second, *sheet);
        }
        for (float a : angles) {
            if (config.inputOrder) a = canonicalAngle(a, part->rotationCount);
            auto cand = turnedCopy(*it->second, a, *part, false);
            if (add(cand) && !config.tryAllRotations) break;
        }
    }
};

// Phase A of a placement step. The sheet, the list and the cache of the sheet's inner-fit regions are arguments
// because strictOrder also asks whether a later sheet can take the part.
void collectCandidates(Individual& all, const std::shared_ptr<NFP>& part, const std::shared_ptr<NFP>& sheet,
                       std::vector<RotationCandidate>& found, ClipperSheets& sheetRegions) {
    int symmetry = 1;
    if (!all.symmetryOf.empty() && part->source.has_value()) {
        auto it = all.symmetryOf.find(*part->source);
        if (it != all.symmetryOf.end()) symmetry = it->second;
    }
    CandidateList list{all, part, sheet, found, sheetRegions, symmetry};
    const GridSweep grid = list.sweep(list.addOwnAngles());
    list.addGridAngles(grid);
    if (found.empty() && (part->rotationCount == 0 || grid.capOnGrid)) list.addFittingAngles(grid);
}

} // namespace

namespace {

// The sheet that is being filled.
struct OpenSheet {
    std::vector<std::shared_ptr<NFP>> placed;         // at their angles
    std::vector<PlacementItem> placements;            // one per placed part
    // The union of the no-fit polygons with placed[0..index], by (source, angle) of the part that asks. It only
    // grows with the sheet: the next part at that angle adds the parts placed since.
    std::unordered_map<uint64_t, ClipCacheItem> clipCache;
    ClipperSheets regions;                            // inner-fit regions of this sheet
    PlacedEdges placedEdges;                          // contact scoring: grows with `placed`
    // (source, angle) keys that have no free position on this sheet. Parts are only added to a sheet, so the
    // free region of an orientation only shrinks: once empty, it stays empty, and further copies of that part
    // need no union and no difference here.
    std::unordered_set<uint64_t> noRoom;

    void add(const std::shared_ptr<NFP>& part, const PlacementItem& at) {
        placements.push_back(at);
        placed.push_back(part);
        placedEdges.add(*part, at.x, at.y);
    }
};

// The first part of a sheet goes to the corner of its inner-fit region that lies lowest in x, then in y, over
// all candidate angles. Returns false when no candidate has a region; `part` becomes the candidate that won.
bool firstPosition(const std::vector<RotationCandidate>& candidates, PlacementItem& position, std::shared_ptr<NFP>& part) {
    bool hasPosition = false;
    for (const auto& cand : candidates) {
        const auto& candPart = cand.rotatedPart;
        const auto& sheetNfp = cand.sheetNfp;
        for (size_t j = 0; j < sheetNfp.size(); j++) {
            for (int k = 0; k < sheetNfp[j]->length(); k++) {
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
                    part = candPart;
                }
            }
        }
    }
    return hasPosition;
}

} // namespace

SheetPlacement NfpWorker::placeParts(std::vector<std::shared_ptr<NFP>> sheets, std::vector<std::shared_ptr<NFP>> parts, const NestConfig& config, int nestindex) {
    SheetPlacement nullResult;
    nullResult.fitness = std::nullopt;
    if (sheets.empty()) return nullResult;

    int i, j, k, m, n;
    double totalsheetarea = 0;

    Individual all{*this, config, {}, {}, {}};
    auto& unrotatedById = all.unrotatedById;
    for (auto& p : parts) unrotatedById[p->Id] = p;
    if (SymmetricNfp && !config.faithful) registerSources(parts);

    auto& symmetryOf = all.symmetryOf;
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
        rotated.push_back(turnedCopy(*parts[i], geneRot, *parts[i], true));
    }
    parts = rotated;

    auto& sheetSizes = all.sheetSizes;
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
        // open a new sheet
        auto sheet = sheets.front();
        sheets.erase(sheets.begin());
        OpenSheet on;
        sheetarea = std::fabs(GeometryUtil::polygonArea(*sheet));
        const double sheetCost = config.faithful ? 1.0 : sheetarea;   // canonical C#: +1 per opened sheet

        std::optional<double> minwidth;
        PlacementItem position;
        bool hasPosition = false;
        std::optional<double> minarea;

        NFP allpoints;                            // reused from part to part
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
            for (const auto& p : on.placed) total += areaOf(p);
            if (total > sheetarea) return false;
            std::vector<std::shared_ptr<NFP>> together;
            for (const auto& p : on.placed) together.push_back(unrotatedById.at(p->Id));
            together.push_back(unrotatedById.at(parts[next]->Id));
            const auto larger = [&](const auto& a, const auto& b) { return areaOf(a) > areaOf(b); };
            if (std::is_sorted(together.begin(), together.end(), larger)) return false;     // that is how they were tried
            std::stable_sort(together.begin(), together.end(), larger);
            NestConfig plain = config;
            plain.strictOrder = false;
            const SheetPlacement again = placeParts({sheet}, together, plain, nestindex);
            if (again.placements.empty() || again.placements[0].empty() ||
                again.placements[0][0].sheetplacements.size() != together.size()) return false;
            on.placed.clear();
            on.placements = again.placements[0][0].sheetplacements;
            for (const PlacementItem& at : on.placements) {
                const auto& drawn = unrotatedById.at(at.id);
                auto turned = turnedCopy(*drawn, at.rotation, *drawn, true);
                on.placed.push_back(turned);
                for (auto& p : parts) if (p->Id == turned->Id) p = turned;
            }
            on.placedEdges = PlacedEdges();
            for (size_t p = 0; p < on.placed.size(); p++) on.placedEdges.add(*on.placed[p], on.placements[p].x, on.placements[p].y);
            on.clipCache.clear();
            on.noRoom.clear();
            totalPlaced++;
            return true;
        };

        for (i = 0; i < static_cast<int>(parts.size()); i++) {
            if (aborted()) break;   // cooperative budget/cancel: return the partial placement
            auto part = parts[i];

            // === Phase A: Collect all valid rotation candidates ===
            std::vector<RotationCandidate> rotationCandidates;
            collectCandidates(all, part, sheet, rotationCandidates, on.regions);

            // strictOrder: is there a later sheet that can take the part while it is empty?
            const auto fitsLaterSheet = [&]() {
                std::vector<const NFP*> refused;
                if (rotationCandidates.empty()) refused.push_back(sheet.get());
                for (const auto& later : sheets) {
                    if (!rotationCandidates.empty() && sameShape(*sheet, *later)) return true;
                    if (std::any_of(refused.begin(), refused.end(), [&](const NFP* s) { return sameShape(*s, *later); })) continue;
                    std::vector<RotationCandidate> there;
                    ClipperSheets unused;
                    collectCandidates(all, part, later, there, unused);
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
                              << " src=" << part->source.value_or(-1)
                              << " rot=" << part->Rotation
                              << " pos=(" << position.x << "," << position.y << ")\n";
                }
                parts[i] = part;
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                on.add(part, position);
                totalPlaced++;
                continue;
            }

            // === Phase B: Score all rotation candidates, pick global best ===
            // Pre-compute allpoints for scoring (same for all rotations)
            allpoints.Points.clear();
            for (m = 0; m < static_cast<int>(on.placed.size()); m++) {
                for (n = 0; n < on.placed[m]->length(); n++) {
                    allpoints.AddPoint(Point(
                        (*on.placed[m])[n].x + on.placements[m].x,
                        (*on.placed[m])[n].y + on.placements[m].y));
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
                auto& result = candResults[ci];

                // Sheet IFP in clipper coordinates — memoized in Phase A (read-only here)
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
                bool localError = false;
                int startIndex = 0;

                if (on.noRoom.count(makeClipKey(candPart->source.value_or(-1), candPart->Rotation))) {
                    profCount(kNoRoomSkips);
                    return;
                }
                profCount(kRotationCands);
                long long unionIn = 0;
                if (EnableCaches) {
                    auto itc = on.clipCache.find(makeClipKey(candPart->source.value_or(-1), candPart->Rotation));
                    if (itc != on.clipCache.end() && itc->second.index < static_cast<int>(on.placed.size())) {
                        clipperOp.AddSubject(itc->second.nfpp);
                        startIndex = itc->second.index;
                        profCount(kUnionSeeded);
                        if (profOn()) unionIn += pointCount(itc->second.nfpp);
                    }
                }

                for (int jj = startIndex; jj < static_cast<int>(on.placed.size()); jj++) {
                    ProfTimer ptNfp(prof(0));
                    auto nfpRaw = getOuterNfp(*on.placed[jj], *candPart, 0);
                    if (!nfpRaw) {
                        localError = true;
                        break;
                    }
                    auto clipperNfpPaths = nfpToClipperWithShift(*nfpRaw, config.clipperScale, on.placements[jj].x, on.placements[jj].y);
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
                                        ? contactLength(*candPart, c.sx, c.sy, on.placedEdges, *sheet, 1e-3,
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
                on.noRoom.insert(makeClipKey(full->source.value_or(-1), full->Rotation));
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
                if (std::getenv("NFP_VERIFY_PLACE") != nullptr)
                    reportPlacement(*winnerPart, position, candResults[winnerCi].combinedNfp, on.placed.size(), config.clipperScale);

                // Cache EVERY valid candidate's union (not just the winner): each union
                // covers placed[0..size-1] for its (source, rotation) key, so duplicate-
                // quantity parts and losing rotations of later parts seed from it and
                // union only the parts placed since (deepnest's incremental clipCache).
                // Written on the main thread strictly after the candidate threads joined.
                if (EnableCaches) {
                    for (auto& r : candResults) {
                        if (!r.valid) continue;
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
                if (config.exactFit) snapOntoSheet(*sheet, *part, position.x, position.y, 1.0 / config.clipperScale);
                on.add(part, position);
            } else if (config.strictOrder && !aborted()) {
                const double area = std::fabs(GeometryUtil::polygonArea(*part));
                if (area < refusedArea && placeTogether(i)) continue;
                refusedArea = std::min(refusedArea, area);
                if (fitsLaterSheet()) { sheetClosed = true; break; }
            }
        }

        // Compaction: re-place each part into tighter positions
        if (!on.placed.empty() && config.compactionPasses > 0) {
            compactPlacements(on.placed, on.placements, *sheet, config);
        }

        if (std::getenv("NFP_VERIFY_OVERLAP") != nullptr) reportOverlaps(*this, on.placed, on.placements);

        // Recompute minwidth/minarea after compaction
        const bool ownFitnessWeight = !std::isnan(config.fitnessHeightWeight) && !config.faithful;
        if (!on.placed.empty() && (config.compactionPasses > 0 || ownFitnessWeight || (config.cleanFitness && !config.faithful) || config.strictOrder ||
                                config.placementType == PlacementTypeEnum::bottomLeft)) {
            // Recompute minwidth/minarea from compacted layout
            NFP allPtsFinal;
            for (i = 0; i < static_cast<int>(on.placed.size()); i++) {
                for (j = 0; j < on.placed[i]->length(); j++) {
                    allPtsFinal.AddPoint(Point(
                        (*on.placed[i])[j].x + on.placements[i].x,
                        (*on.placed[i])[j].y + on.placements[i].y));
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
            // canonical C#: only minwidth/sheetarea (minarea is the local position-selection metric)
            fitness += config.faithful ? (*minwidth / sheetarea) : ((*minwidth / sheetarea) + *minarea);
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
