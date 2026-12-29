#pragma once
// Packs jobs in which every part and sheet is an upright rectangle, in less than a millisecond.
// capi/search.inc finds them.
//
// Reference: Jukka Jylanki, "A Thousand Ways to Pack the Bin" (2010), MaxRects-BSSF variant.
//
// BSSF puts an item where the smaller leftover is smallest. That can leave a rest just too small
// for the next item: 24 parts of 400 x 300 on sheets of 1000 x 1000 then take 5 sheets instead of
// 4. So several passes run and the best counts; over 500 random jobs that needed the fewest sheets
// of all rules tried (1529 against 1539 for one pass) and was never worse.

#include <vector>
#include <array>
#include <cmath>
#include <limits>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace nest {

/// A free rectangle inside a bin, in the frame of the bin's origin. The caller uses the coordinates
/// of the sheet.
struct RectFree {
    double x;
    double y;
    double w;
    double h;
};

/// An item to pack. w and h are its footprint: the caller adds the gap. canRotate: it may stand on
/// its side. canRotateMin: canRotate if the rotation setting of the whole job were off. It is true
/// for a part whose own setting lets it turn, so that the passes without rotation are a job the
/// user could really ask for.
struct RectToPack {
    double w;
    double h;
    int id;
    bool canRotate;
    bool canRotateMin = false;
};

/// Item `id` lies in bin `bin` with the lower left corner of its footprint at (x, y); `rotated`: it
/// stands on its side.
struct RectPacked {
    int id;
    int bin;
    double x;
    double y;
    bool rotated;
};

/// One bin's free-rectangle set with MaxRects split/prune.
class MaxRectsBin {
public:
    double W;
    double H;
    std::vector<RectFree> free;

    MaxRectsBin(
        double ox,
        double oy,
        double w,
        double h
    )
        : W(w), H(h) {
        free.push_back(
            {ox,
                oy,
                w,
                h}
        );
        refreshCaps();
    }

    /// Best-Short-Side-Fit scoring across all free rects. On success sets the placement corner
    /// (bx,by), whether the item was rotated, and returns true.
    bool score(
        const RectToPack& it,
        bool& outRot,
        double& bx,
        double& by
    ) const {
        constexpr double E = 1e-7;

        // A full bin is asked again for every later item: no free rectangle is as wide or as high
        // as this item.
        if ((it.w > capW + E || it.h > capH + E) &&
            !(it.canRotate && it.h <= capW + E && it.w <= capH + E))
            return false;

        double bestShort = std::numeric_limits<double>::max();
        double bestLong = std::numeric_limits<double>::max();
        bool found = false;
        auto consider = [&](const RectFree& f,
                            double w,
                            double h,
                            bool rot) {
            if (w > f.w + E || h > f.h + E)
                return;

            double leftH = std::fabs(f.w - w);
            double leftV = std::fabs(f.h - h);
            double shortS = std::min(leftH, leftV);
            double longS = std::max(leftH, leftV);

            if (shortS < bestShort - E || (shortS < bestShort + E && longS < bestLong - E)) {
                bestShort = shortS;
                bestLong = longS;
                outRot = rot;
                bx = f.x;
                by = f.y;
                found = true;
            }
        };

        for (const RectFree& f : free) {
            consider(
                f,
                it.w,
                it.h,
                false
            );

            if (it.canRotate)
                consider(
                    f,
                    it.h,
                    it.w,
                    true
                );
        }

        return found;
    }

    /// Place a footprint (already oriented) at (x,y): split every overlapping free rect, then
    /// prune.
    void place(
        double x,
        double y,
        double w,
        double h
    ) {
        constexpr double E = 1e-7;
        std::vector<RectFree> added;

        for (size_t i = 0; i < free.size();) {
            const RectFree& f = free[i];
            bool overlaps =
                !(x >= f.x + f.w - E || x + w <= f.x + E || y >= f.y + f.h - E || y + h <= f.y + E);

            if (!overlaps) {
                ++i;
                continue;
            }

            if (x > f.x + E)
                added.push_back(
                    {f.x,
                        f.y,
                        x - f.x,
                        f.h}
                );

            if (x + w < f.x + f.w - E)
                added.push_back(
                    {x + w,
                        f.y,
                        f.x + f.w - (x + w),
                        f.h}
                );

            if (y > f.y + E)
                added.push_back(
                    {f.x,
                        f.y,
                        f.w,
                        y - f.y}
                );

            if (y + h < f.y + f.h - E)
                added.push_back(
                    {f.x,
                        y + h,
                        f.w,
                        f.y + f.h - (y + h)}
                );

            free.erase(free.begin() + i);
        }

        size_t nKept = free.size();

        for (RectFree& a : added)
            free.push_back(a);

        prune(nKept);
        refreshCaps();
    }

private:
    /// Largest width / largest height anywhere in the free set (they may come from different rects,
    /// so this is only an upper bound — sound for rejection, never for acceptance).
    double capW = 0;
    double capH = 0;

    void refreshCaps() {
        capW = capH = 0;

        for (const RectFree& f : free) {
            capW = std::max(capW, f.w);
            capH = std::max(capH, f.h);
        }
    }

    static bool contains(const RectFree& a, const RectFree& b) {
        constexpr double E = 1e-7;
        return b.x >= a.x - E && b.y >= a.y - E && b.x + b.w <= a.x + a.w + E &&
               b.y + b.h <= a.y + a.h + E;
    }

    /// Drops every free rectangle that lies in another one. free[0..nKept) did not meet the new
    /// placement and do not contain each other, so only pairs with one of the new pieces are
    /// tested. Testing all pairs gives the same rectangles and took 72 to 88 % of the time with 500
    /// to 4000 items.
    void prune(size_t nKept) {
        for (size_t j = nKept; j < free.size();) {
            bool dropJ = false;

            for (size_t i = 0; i < free.size(); ++i) {
                if (i == j)
                    continue;

                if (contains(free[i], free[j])) {
                    dropJ = true;
                    break;
                }
            }

            if (dropJ) {
                free.erase(free.begin() + j);
                continue;
            }

            for (size_t i = 0; i < nKept;) {
                if (contains(free[j], free[i])) {
                    free.erase(free.begin() + i);
                    --j;
                    --nKept;
                } else
                    ++i;
            }

            ++j;
        }
    }
};

namespace detail {

/// The order of a pass. The first two are both "largest first" but differ on long thin items.
/// Input: as given (NestConfig::inputOrder). Strict: also never back to an earlier sheet
/// (NestConfig::strictOrder).
enum class RectOrder {
    MaxSide,
    Area,
    Input,
    Strict
};

/// One complete deterministic pass, plus the summary the portfolio ranks on.
struct RectPass {
    std::vector<RectPacked> placements;
    int bins = 0; // sheets that actually carry a part — the number the C API reports
    int placed = 0;
    double bboxArea = 0; // sum over used bins of the layout bounding-box area (compactness)
};

/// Bin b with its blocked regions and nothing else.
inline MaxRectsBin emptyBin(
    const std::vector<std::array<double, 4>>& binDims,
    const std::vector<std::vector<RectFree>>* blockedPerBin, size_t b
) {
    MaxRectsBin bin(
        binDims[b][0],
        binDims[b][1],
        binDims[b][2],
        binDims[b][3]
    );

    if (blockedPerBin && b < blockedPerBin->size())
        for (const RectFree& v : (*blockedPerBin)[b])
            bin.place(
                v.x,
                v.y,
                v.w,
                v.h
            );

    return bin;
}

/// Largest first. `id` is the final key so the comparator is a strict total order: equal-sized
/// items then sort identically regardless of std::sort's (unspecified) handling of ties, which
/// keeps the whole fast path reproducible across platforms and standard libraries.
inline void sortLargest(std::vector<RectToPack>& items, RectOrder order) {
    std::sort(items.begin(), items.end(), [order](const RectToPack& a, const RectToPack& b) {
        const double sideA = std::max(a.w, a.h);
        const double sideB = std::max(b.w, b.h);
        const double areaA = a.w * a.h;
        const double areaB = b.w * b.h;

        if (order == RectOrder::MaxSide && sideA != sideB)
            return sideA > sideB;

        if (areaA != areaB)
            return areaA > areaB;

        if (sideA != sideB)
            return sideA > sideB;

        return a.id < b.id;
    });
}

/// One pass over the items.
class RectPacker {
public:
    RectPacker(
        const std::vector<std::array<double, 4>>& binDims,
        const std::vector<std::vector<RectFree>>* blockedPerBin, RectOrder order
    )
        : binDims_(binDims), blockedPerBin_(blockedPerBin), order_(order) {
    }

    /// Places the rectangles in the given order.
    RectPass run(std::vector<RectToPack> items) {
        if (order_ == RectOrder::MaxSide || order_ == RectOrder::Area)
            sortLargest(items, order_);

        out_.placements.reserve(items.size());

        for (const RectToPack& it : items)
            if (order_ == RectOrder::Strict)
                addStrict(it);
            else
                add(it);

        out_.placed = static_cast<int>(out_.placements.size());

        // A bin counts as used only if a part actually landed on it, never by a blocked/void
        // region, matching the C API's distinct-sheet count.
        for (const Extent& e : extents_)
            if (e.x1 > e.x0) {
                out_.bins++;
                out_.bboxArea += (e.x1 - e.x0) * (e.y1 - e.y0);
            }

        return out_;
    }

private:
    /// Box of the layout on a bin.
    struct Extent {
        double x0 = 0;
        double y0 = 0;
        double x1 = 0;
        double y1 = 0;
    };

    /// A place for a rectangle.
    struct Place {
        size_t bin = 0;
        double x = 0;
        double y = 0;
        bool rotated = false;
    };

    /// Puts a rectangle on the first bin that takes it.
    void add(const RectToPack& it) {
        Place at;

        for (at.bin = 0; at.bin < bins_.size(); ++at.bin)
            if (takes(bins_[at.bin], it, at)) {
                put(it, at);
                return;
            }

        if (openBinFor(it, at))
            put(it, at);
    }

    /// Only the last bin is open. Without room on it the item goes to the next bin that can take
    /// it, and the bins in between stay empty; without such a bin the item is left out and the last
    /// bin stays open.
    void addStrict(const RectToPack& it) {
        Place at;

        if (!bins_.empty()) {
            at.bin = bins_.size() - 1;

            if (takes(bins_.back(), it, at)) {
                onBin_.push_back(it);
                onBinArea_ += it.w * it.h;
                put(it, at);
                return;
            }

            if (packTogether(it))
                return;
        }

        if (!laterBinTakes(it))
            return;

        onBin_ = {it};
        onBinArea_ = it.w * it.h;
        refusedArea_ = std::numeric_limits<double>::infinity();
        openBinFor(it, at);
        put(it, at);
    }

    static bool takes(const MaxRectsBin& bin, const RectToPack& it, Place& at) {
        return bin.score(
            it,
            at.rotated,
            at.x,
            at.y
        );
    }

    bool laterBinTakes(const RectToPack& it) const {
        Place at;

        for (size_t b = bins_.size(); b < binDims_.size(); ++b)
            if (takes(emptyBin(binDims_, blockedPerBin_, b), it, at))
                return true;

        return false;
    }

    /// Opens further bins until the item fits. Doesn't stop at the first empty bin that can't take
    /// it: with per-sheet voids (or differing sheet sizes) a LATER sheet may still fit it.
    bool openBinFor(const RectToPack& it, Place& at) {
        while (bins_.size() < binDims_.size()) {
            at.bin = bins_.size();
            bins_.push_back(emptyBin(binDims_, blockedPerBin_, at.bin));
            extents_.push_back({});

            if (takes(bins_.back(), it, at))
                return true;
        }

        return false;
    }

    /// Places a rectangle and writes it to the result.
    void put(const RectToPack& it, const Place& at) {
        double w = it.w;
        double h = it.h;

        if (at.rotated)
            std::swap(w, h);

        bins_[at.bin].place(
            at.x,
            at.y,
            w,
            h
        );
        out_.placements.push_back(
            {it.id,
                static_cast<int>(at.bin),
                at.x,
                at.y,
                at.rotated}
        );
        Extent& e = extents_[at.bin];

        if (e.x1 <= e.x0) { // first item on this bin
            e = {at.x,
                at.y,
                at.x + w,
                at.y + h};
            return;
        }

        e.x0 = std::min(e.x0, at.x);
        e.y0 = std::min(e.y0, at.y);
        e.x1 = std::max(e.x1, at.x + w);
        e.y1 = std::max(e.y1, at.y + h);
    }

    /// The parts of the last bin and `it` packed anew, largest first. True when the bin takes them
    /// all.
    bool packTogether(const RectToPack& it) {
        const size_t b = bins_.size() - 1;
        const double area = it.w * it.h;

        if (area >= refusedArea_ ||
            onBinArea_ + area > binDims_[b][2] * binDims_[b][3] * (1 + 1e-9))
            return false;

        onBin_.push_back(it);
        std::vector<std::vector<RectFree>> voids(1);

        if (blockedPerBin_ && b < blockedPerBin_->size())
            voids[0] = (*blockedPerBin_)[b];

        const std::vector<std::array<double, 4>> bin{binDims_[b]};

        for (RectOrder largest : {RectOrder::MaxSide, RectOrder::Area}) {
            const RectPass again = RectPacker(bin, &voids, largest).run(onBin_);

            if (again.placed != static_cast<int>(onBin_.size()))
                continue;

            out_.placements.resize(out_.placements.size() - (onBin_.size() - 1));
            bins_[b] = emptyBin(binDims_, blockedPerBin_, b);
            extents_[b] = {};

            for (const RectPacked& p : again.placements) {
                const auto item =
                    std::find_if(onBin_.begin(), onBin_.end(), [&](const RectToPack& q) {
                        return q.id == p.id;
                    });
                put(*item, {b,
                               p.x,
                               p.y,
                               p.rotated});
            }

            onBinArea_ += area;

            return true;
        }

        onBin_.pop_back();
        refusedArea_ = area;

        return false;
    }

    const std::vector<std::array<double, 4>>& binDims_;
    const std::vector<std::vector<RectFree>>* blockedPerBin_;
    const RectOrder order_;
    std::vector<MaxRectsBin> bins_;
    std::vector<Extent> extents_;
    RectPass out_;

    /// Strict order: the items of the last bin, their area, and that of the smallest one refused.
    std::vector<RectToPack> onBin_;
    double onBinArea_ = 0;
    double refusedArea_ = std::numeric_limits<double>::infinity();
};

/// Strict order: a pass that turns nothing, or turns everything, asks a bin for one of the two ways
/// an item may stand. It is refused when an item passes, or is left out before, a bin that takes it
/// as `items` allow.
inline bool passesABin(
    const std::vector<RectToPack>& items,
    const std::vector<std::array<double, 4>>& binDims,
    const std::vector<std::vector<RectFree>>* blockedPerBin,
    const RectPass& pass
) {
    std::vector<MaxRectsBin> empty;

    for (size_t b = 0; b < binDims.size(); b++)
        empty.push_back(emptyBin(binDims, blockedPerBin, b));

    std::unordered_map<int, size_t> binOf;

    for (const RectPacked& p : pass.placements)
        binOf[p.id] = static_cast<size_t>(p.bin);

    size_t from = 0; // the first bin after the last one used so far

    for (const RectToPack& it : items) {
        const auto placed = binOf.find(it.id);
        size_t bin = binDims.size();

        if (placed != binOf.end())
            bin = placed->second;

        bool rot = false;
        double x = 0;
        double y = 0;

        for (size_t b = from; b < bin; b++)
            if (empty[b].score(
                    it,
                    rot,
                    x,
                    y
                ))
                return true;

        if (bin < binDims.size())
            from = std::max(from, bin + 1);
    }

    return false;
}

inline bool betterPass(const RectPass& a, const RectPass& b) {
    if (a.placed != b.placed)
        return a.placed > b.placed;

    if (a.bins != b.bins)
        return a.bins < b.bins;

    return a.bboxArea < b.bboxArea - 1e-6;
}

} // namespace detail

/// Packs items into bins. binDims[i] = {originX, originY, W, H}. Items that fit nowhere are left
/// out.
///
/// Items have the gap added, so W and H and the blocked rectangles need one gap more too: k items
/// take
/// k * size + (k - 1) * gap.
///
/// Passes: {longest side first, largest area first} x {with rotation, without}. The best one places
/// most items, then uses fewest bins, then has the smallest boxes. So more freedom to turn never
/// places fewer parts. The passes without rotation are left out when they would be the same.
///
/// Time: at most 1.6 times one pass up to 1000 parts, 1 s for 8000 parts on 41 sheets. After a
/// change run the dataset `manyrects` of the benchmark.
///
/// blockedPerBin: rectangles that stay free, such as holes of sheets.
inline std::vector<RectPacked> packMaxRects(
    std::vector<RectToPack> items,
    const std::vector<std::array<double, 4>>& binDims,
    const std::vector<std::vector<RectFree>>* blockedPerBin = nullptr,
    bool inputOrder = false, // pack strictly in the order of `items` instead of largest first
    bool turnedPass =
        false, // items left out: try once more with every item that may turn standing on its side
    bool strictOrder = false
) // with inputOrder: no item goes to a bin before that of the item ahead of it
{
    using detail::RectOrder;

    std::vector<RectOrder> orders;

    if (inputOrder)
        orders = std::vector<RectOrder>{strictOrder ? RectOrder::Strict : RectOrder::Input};
    else
        orders = std::vector<RectOrder>{RectOrder::MaxSide, RectOrder::Area};

    const auto refused = [&](const detail::RectPass& pass) {
        return strictOrder && inputOrder &&
               detail::passesABin(
                   items,
                   binDims,
                   blockedPerBin,
                   pass
               );
    };
    // The same items without the turns that only the setting of the whole job allows. These passes
    // are left out where they would only repeat the others.
    std::vector<RectToPack> floored = items;
    bool floorDiffers = false;

    for (RectToPack& it : floored) {
        floorDiffers = floorDiffers || it.canRotate != it.canRotateMin;
        it.canRotate = it.canRotateMin;
    }

    detail::RectPass best = detail::RectPacker(binDims, blockedPerBin, orders[0]).run(items);

    for (size_t k = 1; k < orders.size(); k++) {
        detail::RectPass cand = detail::RectPacker(binDims, blockedPerBin, orders[k]).run(items);

        if (detail::betterPass(cand, best))
            best = std::move(cand);
    }

    if (floorDiffers)
        for (RectOrder order : orders) {
            detail::RectPass cand = detail::RectPacker(binDims, blockedPerBin, order).run(floored);

            if (detail::betterPass(cand, best) && !refused(cand))
                best = std::move(cand);
        }

    // Each pass above chooses the turn of an item by the room it leaves at that moment, so n equal
    // items that fill the sheet only when ALL stand on their side (four 300 x 200 on 400 x 600)
    // lose one. Only a pass that places more items is taken, so a job that was placed in full keeps
    // its layout.
    if (turnedPass && best.placed < static_cast<int>(items.size())) {
        std::vector<RectToPack> turned = items;
        std::unordered_set<int> swapped;

        for (RectToPack& it : turned) {
            if (!it.canRotate)
                continue;

            std::swap(it.w, it.h);
            it.canRotate = it.canRotateMin = false;
            swapped.insert(it.id);
        }

        for (RectOrder order : orders) {
            detail::RectPass cand = detail::RectPacker(binDims, blockedPerBin, order).run(turned);

            if (cand.placed <= best.placed || refused(cand))
                continue;

            for (RectPacked& p : cand.placements)
                if (swapped.count(p.id))
                    p.rotated = !p.rotated;

            best = std::move(cand);
        }
    }

    return best.placements;
}

} // namespace nest
