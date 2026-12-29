// The individual before its placement, and the angles at which a part fits the open sheet.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

#include "worker_tools.h"
#include "rotations.h"
#include "placement_step.h"

namespace nest {

namespace {

/// The sweep over the angle grid of a part: `count` angles, `step` apart, starting at the angle of
/// the gene.
struct GridSweep {
    int count; // 0: the part's own angles were tried instead
    float step;
    int partRotations; // the part's own number of steps, 0 = none

    /// A limited part must stay on its own 360/N grid when the cap of 8 applies: 45 degree steps
    /// are not multiples of 360/18 or 360/36. The grid angles nearest to the even spread are taken
    /// instead.
    bool capOnGrid;

    float stepAfter(int k) const {
        if (!capOnGrid)
            return step;

        const auto gridIndex = [&](int m) {
            return (m * partRotations + count / 2) / count;
        };

        return (gridIndex(k + 1) - gridIndex(k)) * (360.0f / partRotations);
    }
};

/// The angles at which one part fits one sheet while it is empty, each with the inner-fit region of
/// the sheet. Three sources in this order: the part's own angles (smart rotations), the grid from
/// the angle of the gene, and, when none of them fits, the angles at which the box of the part fits
/// the box of the sheet.
struct CandidateList {
    Individual& all;
    const std::shared_ptr<NFP>& part; // at the angle of its gene
    const std::shared_ptr<NFP>& sheet;
    std::vector<RotationCandidate>& found;
    ClipperSheets& sheetRegions;
    int symmetry; // the part looks the same after a turn of 360 / symmetry

    /// Returns true when cand fits the sheet and was added as a candidate.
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

            if (keepTaken)
                return false;
        }

        auto innerNfp = all.worker.getInnerNfp(
            *sheet,
            *cand,
            0,
            all.config
        );

        if (innerNfp.empty())
            return false;

        if (innerNfp[0]->length() == 0) {
            throw std::runtime_error("sheetNfp[0] has 0 points");
        }

        // The Clipper form of the region is kept per (source, angle): every copy of the part and
        // every repeated angle would convert it again. Filled HERE, before the candidates are
        // evaluated, so the threads that evaluate them only read the map.
        uint64_t ck = makeClipKey(cand->source.value_or(-1), cand->Rotation);

        if (!sheetRegions.count(ck)) {
            sheetRegions[ck] = NfpWorker::innerNfpToClipperCoordinates(innerNfp, all.config);
        }

        if (sameShapeAs >= 0) {
            found[sameShapeAs] = {cand, innerNfp};
            return false; // no further candidate
        }

        found.push_back({cand, innerNfp});

        return true;
    }

    /// Tries the angles of the part itself, then those of the grid nearest to its gene. True when
    /// that was done; parts with their own limit keep the grid.
    bool addOwnAngles() {
        const NestConfig& config = all.config;

        if (!(config.smartRotations && part->rotationCount == 0 && !part->ownAngles.empty()))
            return false;

        const auto drawn = all.unrotatedById.find(part->Id);

        if (drawn == all.unrotatedById.end())
            return false;

        auto angles = NfpWorker::smartCandidateAngles(part->Rotation, part->ownAngles, config);

        if (config.inputOrder)
            for (float& a : angles)
                a = canonicalAngle(a, 0);

        for (size_t ai = 0; ai < angles.size(); ai++) {
            std::shared_ptr<NFP> cand = part; // ai == 0: the gene-rotated part

            if (ai > 0)
                cand = turnedCopy(
                    *drawn->second,
                    angles[ai],
                    *part,
                    false
                );

            if (add(cand) && !config.tryAllRotations)
                break;
        }

        return true;
    }

    /// The angles of the grid for this part. With all rotations tried at most 8, evenly spread,
    /// because time and memory grow with each of them.
    GridSweep sweep(bool ownAnglesTried) const {
        int count;

        if (part->rotationCount > 0)
            count = part->rotationCount;
        else
            count = all.config.rotations;

        if (all.config.tryAllRotations && count > 8)
            count = 8;

        if (ownAnglesTried)
            count = 0;

        return {count,
            360.0f / std::max(1, count),
            part->rotationCount,
            part->rotationCount > 8 && count == 8};
    }

    /// Adds the part at every angle of the grid.
    void addGridAngles(const GridSweep& grid) {
        const NestConfig& config = all.config;
        auto trialPart = part;

        for (int j = 0; j < grid.count; j++) {
            if (add(trialPart) && !config.tryAllRotations)
                break;

            const float step = grid.stepAfter(j);
            auto r = turnedCopy(
                *trialPart,
                step,
                *trialPart,
                false
            );
            r->Rotation = trialPart->Rotation + step;

            // >= so 360 normalizes to 0 — a float key of 360 is a DIFFERENT bit
            // pattern than 0 and silently misses every rotation-keyed cache
            // (DbCacheKey, clipCache).
            if (r->Rotation >= 360.0f) {
                r->Rotation = std::fmod(r->Rotation, 360.0f);
            }

            // From the unrotated part, not step by step: the caches shared by the threads are keyed
            // by the angle, so the outline must depend on the angle only, not on the way to it.
            if (config.inputOrder)
                r->Rotation = canonicalAngle(r->Rotation, part->rotationCount);

            if (!config.faithful) {
                const NFP fresh =
                    NfpWorker::rotatePolygon(*all.unrotatedById[part->Id], r->Rotation);
                r->Points = fresh.Points;
                r->children = fresh.children;
            }

            trialPart = r;
        }
    }

    /// Tries angles between those of the grid when the part fits the empty sheet at none of them,
    /// as a plate that is longer than the sheet. Parts with their own limit stay on their steps.
    void addFittingAngles(const GridSweep& grid) {
        const NestConfig& config = all.config;
        auto it = all.unrotatedById.find(part->Id);

        if (it == all.unrotatedById.end())
            return;

        std::vector<float> angles;

        if (grid.capOnGrid) {
            std::vector<float> tried;
            float angle = part->Rotation;

            for (int m = 0; m < grid.count; m++) {
                tried.push_back(angle);
                angle += grid.stepAfter(m);
            }

            // strictOrder asks for this very sheet: a step that fits another one does not help
            const auto own = GeometryUtil::getPolygonBounds(*sheet);
            angles = NfpWorker::computeFitSteps(
                *it->second,
                grid.partRotations,
                tried,
                *sheet,
                config.strictOrder ? std::vector<std::pair<double, double>>{{own.width, own.height}}
                                   : all.sheetSizes
            );
        } else {
            angles = NfpWorker::computeFitAngles(*it->second, *sheet);
        }

        for (float a : angles) {
            if (config.inputOrder)
                a = canonicalAngle(a, part->rotationCount);

            auto cand = turnedCopy(
                *it->second,
                a,
                *part,
                false
            );

            if (add(cand) && !config.tryAllRotations)
                break;
        }

        // The box says nothing about the holes of a sheet, and which 8 of many steps were tried
        // depends on the gene. strictOrder passes the sheet for good when the part is refused here,
        // so it asks for every step until one fits.
        int steps;

        if (part->rotationCount > 0)
            steps = part->rotationCount;
        else
            steps = config.rotations;

        if (!config.strictOrder || !found.empty() || steps <= grid.count)
            return;

        for (float a : NfpWorker::computeFitSteps(
                 *it->second,
                 steps, {},
                 *sheet, {},
                 steps
             ))
            if (add(turnedCopy(
                    *it->second,
                    canonicalAngle(a, part->rotationCount),
                    *part,
                    false
                )))
                break;
    }
};

} // namespace

/// `drawn` turned by `degrees`, with what the search knows about the part `like`. A candidate angle
/// (whole = false) carries neither the lock of its gene nor the placement policy: both are read
/// from the part as the individual brought it.
std::shared_ptr<NFP> turnedCopy(
    const NFP& drawn,
    float degrees,
    const NFP& like,
    bool whole
) {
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

/// Same outline and holes, wherever the sheet lies.
bool sameShape(const NFP& a, const NFP& b) {
    if (a.length() == 0 || a.children.size() != b.children.size())
        return false;

    const Point oa = a[0];
    const Point ob = b[0];
    const auto sameRing = [&](const NFP& p, const NFP& q) {
        if (p.length() != q.length())
            return false;

        for (int k = 0; k < p.length(); k++)
            if (std::fabs((p[k].x - oa.x) - (q[k].x - ob.x)) > 1e-6 ||
                std::fabs((p[k].y - oa.y) - (q[k].y - ob.y)) > 1e-6)
                return false;

        return true;
    };

    if (!sameRing(a, b))
        return false;

    for (size_t c = 0; c < a.children.size(); c++)
        if (!sameRing(*a.children[c], *b.children[c]))
            return false;

    return true;
}

/// The state of an individual, and its parts turned to the angles of their genes (`parts` is
/// replaced by them).
Individual startIndividual(
    NfpWorker& worker,
    std::vector<std::shared_ptr<NFP>>& parts,
    const std::vector<std::shared_ptr<NFP>>& sheets,
    const NestConfig& config
) {
    Individual all{worker,
        config, {}, {}, {}};

    for (auto& p : parts)
        all.unrotatedById[p->Id] = p;

    if (NfpWorker::SymmetricNfp && !config.faithful)
        worker.registerSources(parts);

    if (config.skipEquivalentRotations && !config.faithful) {
        std::lock_guard<std::mutex> lock(*worker.cacheMutex_);

        for (auto& p : parts) {
            if (!p->source.has_value())
                continue;

            auto it = worker.sourceSymmetry.find(*p->source);

            if (it == worker.sourceSymmetry.end())
                it =
                    worker.sourceSymmetry
                        .emplace(
                            *p->source, NfpWorker::rotationalSymmetry(*p, 3.0 / config.clipperScale)
                        )
                        .first;

            if (it->second > 1)
                all.symmetryOf[*p->source] = it->second;
        }
    }

    std::vector<std::shared_ptr<NFP>> rotated;

    for (size_t i = 0; i < parts.size(); i++) {
        // A part with its own number of steps: the search swaps parts in the order but not the
        // angles that belong to the positions, so such a part can inherit an angle of another
        // part's set. The gene is snapped to the part's own grid before turning; the limit then
        // holds for every candidate evaluated.
        float geneRot = parts[i]->Rotation;

        if (parts[i]->rotationCount > 0) {
            const float step = 360.0f / parts[i]->rotationCount;
            geneRot = std::floor(geneRot / step + 0.5f) * step;
            geneRot = std::fmod(geneRot, 360.0f);

            if (geneRot < 0)
                geneRot += 360.0f;
        }

        if (config.inputOrder)
            geneRot = canonicalAngle(geneRot, parts[i]->rotationCount);

        rotated.push_back(turnedCopy(
            *parts[i],
            geneRot,
            *parts[i],
            true
        ));
    }

    parts = rotated;

    for (const auto& sh : sheets) {
        const auto b = GeometryUtil::getPolygonBounds(*sh);

        if (std::find(
                all.sheetSizes.begin(), all.sheetSizes.end(), std::make_pair(b.width, b.height)
            ) == all.sheetSizes.end())
            all.sheetSizes.push_back({b.width, b.height});
    }

    return all;
}

/// Phase A of a placement step. The sheet, the list and the cache of the sheet's inner-fit regions
/// are arguments because strictOrder also asks whether a later sheet can take the part.
void collectCandidates(
    Individual& all,
    const std::shared_ptr<NFP>& part,
    const std::shared_ptr<NFP>& sheet,
    std::vector<RotationCandidate>& found,
    ClipperSheets& sheetRegions
) {
    int symmetry = 1;

    if (!all.symmetryOf.empty() && part->source.has_value()) {
        auto it = all.symmetryOf.find(*part->source);

        if (it != all.symmetryOf.end())
            symmetry = it->second;
    }

    CandidateList list{all,
        part,
        sheet,
        found,
        sheetRegions,
        symmetry};
    const GridSweep grid = list.sweep(list.addOwnAngles());
    list.addGridAngles(grid);

    if (found.empty() && (part->rotationCount == 0 || grid.capOnGrid))
        list.addFittingAngles(grid);
}

/// strictOrder: is there a later sheet that can take the part while it is empty? `fitsHere`: it
/// fits this one empty.
bool fitsLaterSheet(
    Individual& all,
    const std::shared_ptr<NFP>& part,
    const std::shared_ptr<NFP>& sheet,
    const std::vector<std::shared_ptr<NFP>>& laterSheets,
    bool fitsHere
) {
    std::vector<const NFP*> refused;

    if (!fitsHere)
        refused.push_back(sheet.get());

    for (const auto& later : laterSheets) {
        if (fitsHere && sameShape(*sheet, *later))
            return true;

        if (std::any_of(refused.begin(), refused.end(), [&](const NFP* s) {
                return sameShape(*s, *later);
            }))
            continue;

        std::vector<RotationCandidate> there;
        ClipperSheets unused;
        collectCandidates(
            all,
            part,
            later,
            there,
            unused
        );

        if (!there.empty())
            return true;

        refused.push_back(later.get());
    }

    return false;
}

} // namespace nest
