// NfpWorker: compaction of a finished sheet
// (NestConfig::compactionPasses, off in the interfaces).
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

#include "scoring.h"
#include "nfp_geometry.h"

namespace nest {

namespace {

/// Share of a score below which two positions are equally good.
constexpr double BETTER_BY = 1e-6;

/// One part of a finished sheet, which may move to a better position among the others.
class MovablePart {
public:
    MovablePart(
        NfpWorker& worker,
        const std::vector<std::shared_ptr<NFP>>& placed,
        std::vector<PlacementItem>& placements,
        NFP& sheet,
        const NestConfig& config,
        int index
    )
        : worker_(worker),
          placed_(placed),
          placements_(placements),
          sheet_(sheet),
          config_(config),
          index_(index),
          part_(*placed[index]),
          at_(placements[index]),
          bottomLeft_(config.placementType == PlacementTypeEnum::bottomLeft),
          boxScore_(
              config.placementType == PlacementTypeEnum::gravity ||
              config.placementType == PlacementTypeEnum::box || bottomLeft_
          ) {
    }

    /// Moves the part when that is better; false when it stays.
    bool improve() {
        if (!findFree())
            return false;

        prepareScore();
        bool moved = moveToBest();

        if (config_.slideCompaction && !config_.faithful)
            moved = slide() || moved;

        return moved;
    }

private:
    /// The area the other parts cover for the reference point of this one.
    bool coveredByOthers(Clipper2Lib::Paths64& covered) {
        Clipper2Lib::Clipper64 clipper;

        for (int other = 0; other < static_cast<int>(placed_.size()); other++) {
            if (other == index_)
                continue;

            auto nfp = worker_.getOuterNfp(*placed_[other], part_, 0);

            if (!nfp)
                return false;

            clipper.AddSubject(
                NfpWorker::nfpToClipperWithShift(
                    *nfp,
                    config_.clipperScale,
                    placements_[other].x,
                    placements_[other].y
                )
            );
        }

        return clipper.Execute(
            Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, covered
        );
    }

    /// Where the reference point of the part may lie: on the sheet and outside the others.
    bool findFree() {
        auto onSheet = worker_.getInnerNfp(
            sheet_,
            part_,
            0,
            config_
        );

        if (onSheet.empty() || onSheet[0]->length() == 0)
            return false;

        auto sheetPaths = NfpWorker::innerNfpToClipperCoordinates(onSheet, config_);
        Clipper2Lib::Paths64 covered;

        if (!coveredByOthers(covered))
            return false;

        Clipper2Lib::Clipper64 clipper;
        clipper.AddClip(covered);
        clipper.AddSubject(Clipper2Lib::Paths64(sheetPaths.begin(), sheetPaths.end()));
        Clipper2Lib::Paths64 free;

        if (!clipper.Execute(
                Clipper2Lib::ClipType::Difference, Clipper2Lib::FillRule::EvenOdd, free
            ))
            return false;

        for (const Clipper2Lib::Path64& path : free)
            free_.push_back(NfpWorker::toNestCoordinates(path, config_.clipperScale));

        if (config_.edgeSamples > 0)
            for (NFP& ring : free_)
                ring = densifyPath(ring, config_.edgeSamples);

        return !free_.empty();
    }

    /// The boxes, the point of gravity and the sorted points that score() needs.
    void prepareScore() {
        NFP others;

        for (int other = 0; other < static_cast<int>(placed_.size()); other++) {
            if (other == index_)
                continue;

            const NFP& ring = *placed_[other];

            for (int m = 0; m < ring.length(); m++)
                others.AddPoint(
                    Point(ring[m].x + placements_[other].x, ring[m].y + placements_[other].y)
                );
        }

        othersBox_ = GeometryUtil::getPolygonBounds(others);
        NFP own;

        for (int m = 0; m < part_.length(); m++)
            own.AddPoint(Point(part_[m].x, part_[m].y));

        partBox_ = GeometryUtil::getPolygonBounds(own);

        // otherwise the parts are drawn to the origin, as in placeParts
        if (config_.faithful) {
            gravityX_ = (othersBox_.x + othersBox_.width / 2.0);
            gravityY_ = (othersBox_.y + othersBox_.height / 2.0);
        }

        if (!boxScore_) {
            othersSorted_ = sortedPoints(others);
            partSorted_ = sortedPoints(part_);
        }
    }

    static std::vector<HullPt> sortedPoints(const NFP& ring) {
        std::vector<HullPt> points;
        points.reserve(ring.length());

        for (int m = 0; m < ring.length(); m++)
            points.push_back({ring[m].x, ring[m].y});

        std::sort(points.begin(), points.end(), hullPtLess);

        return points;
    }

    /// The score of the part moved by sx, sy; lower is better.
    double score(double sx, double sy) {
        if (boxScore_)
            return boxScore(sx, sy);

        // the area of the hull rewards parts that interlock
        return hullAreaMergedSorted(
            othersSorted_,
            partSorted_,
            sx,
            sy,
            hullScratch_,
            upperScratch_,
            lowerScratch_
        );
    }

    /// The same from the box around all parts.
    double boxScore(double sx, double sy) const {
        if (bottomLeft_)
            return (partBox_.x + sx) + 1e-6 * (partBox_.y + sy);

        const double x0 = std::min(othersBox_.x, partBox_.x + sx);
        const double y0 = std::min(othersBox_.y, partBox_.y + sy);
        const double x1 =
            std::max(othersBox_.x + othersBox_.width, partBox_.x + partBox_.width + sx);
        const double y1 =
            std::max(othersBox_.y + othersBox_.height, partBox_.y + partBox_.height + sy);
        const double width = x1 - x0;
        const double height = y1 - y0;
        double value;

        if (config_.placementType == PlacementTypeEnum::gravity)
            value = 2.0 * width + config_.heightWeight * height;
        else
            value = width * height;

        if (config_.gravityWeight > 0) {
            const double x = partBox_.x + partBox_.width / 2.0 + sx;
            const double y = partBox_.y + partBox_.height / 2.0 + sy;
            const double away =
                std::sqrt((x - gravityX_) * (x - gravityX_) + (y - gravityY_) * (y - gravityY_));
            value += config_.gravityWeight * away;
        }

        return value;
    }

    /// The score of the part at distance t from its place along d.
    double scoreAlong(const double (&d)[2], double t) {
        return score(at_.x + t * d[0], at_.y + t * d[1]);
    }

    /// Takes the best corner of the free area when it is better than the present place.
    bool moveToBest() {
        std::optional<double> best;
        std::optional<double> leftmost;
        std::optional<double> lowest;
        double bestX = 0;
        double bestY = 0;

        for (const NFP& ring : free_)
            for (int k = 0; k < ring.length(); k++) {
                const double sx = ring[k].x - part_[0].x;
                const double sy = ring[k].y - part_[0].y;
                const double value = score(sx, sy);

                if (best.has_value() && !(value < *best)) {
                    if (!GeometryUtil::_almostEqual(*best, value))
                        continue;

                    if (!(sx < *leftmost) &&
                        !(GeometryUtil::_almostEqual(sx, *leftmost) && sy < *lowest))
                        continue;
                }

                best = value;
                bestX = sx;
                bestY = sy;

                if (!leftmost.has_value() || sx < *leftmost)
                    leftmost = sx;

                if (!lowest.has_value() || sy < *lowest)
                    lowest = sy;
            }

        if (!best.has_value() || !(*best < score(at_.x, at_.y) - BETTER_BY))
            return false;

        PlacementItem place;
        place.id = part_.Id;
        place.x = bestX;
        place.y = bestY;
        place.source = part_.source.value();
        place.rotation = part_.Rotation;

        if (config_.exactFit)
            snapOntoSheet(
                sheet_,
                part_,
                place.x,
                place.y,
                1.0 / config_.clipperScale
            );

        at_ = place;

        return true;
    }

    /// Slides the part left, down and diagonally to the first border and keeps the best point on
    /// the way, which is often in the middle of an edge. The free area depends only on the other
    /// parts, so it stays valid.
    bool slide() {
        static const double directions[3][2] = {
            {-1.0, 0.0}, {0.0, -1.0}, {-0.70710678118654752, -0.70710678118654752}};
        bool moved = false;

        for (int round = 0; round < 4; round++) {
            bool again = false;

            for (const double (&d)[2] : directions)
                again = slideAlong(d) || again;

            if (!again)
                break;

            moved = true;
        }

        return moved;
    }

    /// One slide along d; false when the part stays.
    bool slideAlong(const double (&d)[2]) {
        const double x = part_[0].x + at_.x;
        const double y = part_[0].y + at_.y;
        const double toBorder = rayFirstHit(
            free_,
            x,
            y,
            d[0],
            d[1]
        );

        if (toBorder <= 1e-6)
            return false;

        // the ray may start on the border and run outside
        if (!regionContains(free_, x + 0.5 * toBorder * d[0], y + 0.5 * toBorder * d[1]))
            return false;

        const double present = score(at_.x, at_.y);
        double t = 0;
        const double value = bestAlong(
            d,
            toBorder,
            present,
            t
        );

        if (t <= 1e-7 || value >= present - BETTER_BY)
            return false;

        // rounding may put the point just outside: then half the way
        int halvings = 0;

        while (halvings < 6 && !regionContains(
                                   free_,
                                   x + t * d[0],
                                   y + t * d[1]
                               )) {
            t *= 0.5;
            halvings++;
        }

        if (halvings >= 6 || scoreAlong(d, t) >= present - BETTER_BY)
            return false;

        at_.x += t * d[0];
        at_.y += t * d[1];

        return true;
    }

    /// The best score within `length` along d and its distance t; `present` is the score at 0.
    double bestAlong(
        const double (&d)[2],
        double length,
        double present,
        double& t
    ) {
        const int SAMPLES = 16; // the score of a box may have several valleys
        double best = present;

        for (int k = 1; k <= SAMPLES; k++) {
            const double here = length * k / SAMPLES;
            const double value = scoreAlong(d, here);

            if (value < best) {
                best = value;
                t = here;
            }
        }

        // then the third of the interval that is worse is cut off again and again
        double low = std::max(0.0, t - length / SAMPLES);
        double high = std::min(length, t + length / SAMPLES);

        for (int k = 0; k < 24; k++) {
            const double first = low + (high - low) / 3.0;
            const double second = high - (high - low) / 3.0;
            const double atFirst = scoreAlong(d, first);
            const double atSecond = scoreAlong(d, second);

            if (atFirst <= atSecond)
                high = second;
            else
                low = first;
        }

        const double middle = 0.5 * (low + high);
        const double value = scoreAlong(d, middle);

        if (value < best) {
            best = value;
            t = middle;
        }

        return best;
    }

    NfpWorker& worker_;
    const std::vector<std::shared_ptr<NFP>>& placed_;
    std::vector<PlacementItem>& placements_;
    NFP& sheet_;
    const NestConfig& config_;
    const int index_;
    NFP& part_;
    PlacementItem& at_; // the place of the part
    const bool bottomLeft_;
    const bool boxScore_;
    std::vector<NFP> free_;
    PolygonBounds othersBox_;
    PolygonBounds partBox_;
    double gravityX_ = 0.0;
    double gravityY_ = 0.0;
    std::vector<HullPt> othersSorted_;
    std::vector<HullPt> partSorted_;
    std::vector<HullPt> hullScratch_;
    std::vector<int> upperScratch_;
    std::vector<int> lowerScratch_;
};

} // namespace

void NfpWorker::compactPlacements(
    std::vector<std::shared_ptr<NFP>>& placed,
    std::vector<PlacementItem>& placements,
    NFP& sheet,
    const NestConfig& config
) {
    const int count = static_cast<int>(placed.size());

    if (count <= 1)
        return;

    for (int pass = 0; pass < config.compactionPasses; pass++) {
        bool moved = false;

        // the parts placed last got the worst positions
        for (int index = count - 1; index >= 0; index--) {
            if (aborted())
                return; // the placements are valid as they are

            MovablePart part(
                *this,
                placed,
                placements,
                sheet,
                config,
                index
            );
            moved = part.improve() || moved;
        }

        if (!moved)
            break;
    }
}

} // namespace nest
