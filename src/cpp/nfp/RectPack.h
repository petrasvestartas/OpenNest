#pragma once
// MaxRects packer for jobs in which every part and every sheet is an axis-aligned rectangle: a dense layout in well
// under a millisecond, without the no-fit polygons. Pure geometry; capi/search.inc finds such jobs and maps the
// result back.
//
// Reference: Jukka Jylanki, "A Thousand Ways to Pack the Bin" (2010), MaxRects-BSSF variant.
//
// BSSF (best short side fit) puts an item where the smaller leftover is smallest. One such pass is not enough: a
// leftover just below the size of the next item is dead space. 24 parts of 400 x 300 on sheets of 1000 x 1000 with
// spacing 5: with rotation the third part leaves 290 instead of 390, the sheet takes 5 parts instead of 6 and the
// job 5 sheets instead of 4. No single rule wins everywhere. Bins used by 500 random jobs:
//     one BSSF pass 1539, bottom-left 1540 to 1576, best long side 1593, contact points 1535 (twice the time,
//     worse on 6 jobs), BSSF that charges dead strips 1620, the best of several BSSF passes 1529 and worse on none.
// So packMaxRects runs several complete passes and keeps the best.

#include <vector>
#include <array>
#include <cmath>
#include <limits>
#include <algorithm>
#include <unordered_map>

namespace nest {

// A free rectangle inside a bin, in the frame of the bin's origin. The caller uses the coordinates of the sheet.
struct RectFree {
    double x, y, w, h;
};

// An item to pack. w and h are its footprint: the caller adds the gap. canRotate: it may stand on its side.
// canRotateMin: canRotate if the rotation setting of the whole job were off. It is true for a part whose own
// setting lets it turn, so that the passes without rotation are a job the user could really ask for.
struct RectToPack {
    double w, h;
    int id;
    bool canRotate;
    bool canRotateMin = false;
};

// Item `id` lies in bin `bin` with the lower left corner of its footprint at (x, y); `rotated`: it stands on its side.
struct RectPacked {
    int id;
    int bin;
    double x, y;
    bool rotated;
};

// One bin's free-rectangle set with MaxRects split/prune.
class MaxRectsBin {
public:
    double W, H;
    std::vector<RectFree> free;

    MaxRectsBin(double ox, double oy, double w, double h) : W(w), H(h) {
        free.push_back({ox, oy, w, h});
        refreshCaps();
    }

    // Best-Short-Side-Fit scoring across all free rects. On success sets the placement corner
    // (bx,by), whether the item was rotated, and returns true.
    bool score(const RectToPack& it, bool& outRot, double& bx, double& by) const {
        constexpr double E = 1e-7;
        // A full bin is asked again for every later item: no free rectangle is as wide or as high as this item.
        if ((it.w > capW + E || it.h > capH + E) && !(it.canRotate && it.h <= capW + E && it.w <= capH + E))
            return false;
        double bestShort = std::numeric_limits<double>::max();
        double bestLong = std::numeric_limits<double>::max();
        bool found = false;
        auto consider = [&](const RectFree& f, double w, double h, bool rot) {
            if (w > f.w + E || h > f.h + E) return;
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
        for (const auto& f : free) {
            consider(f, it.w, it.h, false);
            if (it.canRotate) consider(f, it.h, it.w, true);
        }
        return found;
    }

    // Place a footprint (already oriented) at (x,y): split every overlapping free rect, then prune.
    void place(double x, double y, double w, double h) {
        constexpr double E = 1e-7;
        std::vector<RectFree> added;
        for (size_t i = 0; i < free.size();) {
            const RectFree& f = free[i];
            bool overlaps = !(x >= f.x + f.w - E || x + w <= f.x + E || y >= f.y + f.h - E || y + h <= f.y + E);
            if (!overlaps) {
                ++i;
                continue;
            }
            if (x > f.x + E) added.push_back({f.x, f.y, x - f.x, f.h});
            if (x + w < f.x + f.w - E) added.push_back({x + w, f.y, f.x + f.w - (x + w), f.h});
            if (y > f.y + E) added.push_back({f.x, f.y, f.w, y - f.y});
            if (y + h < f.y + f.h - E) added.push_back({f.x, y + h, f.w, f.y + f.h - (y + h)});
            free.erase(free.begin() + i);
        }
        size_t nKept = free.size();
        for (auto& a : added) free.push_back(a);
        prune(nKept);
        refreshCaps();
    }

private:
    // Largest width / largest height anywhere in the free set (they may come from different
    // rects, so this is only an upper bound — sound for rejection, never for acceptance).
    double capW = 0, capH = 0;
    void refreshCaps() {
        capW = capH = 0;
        for (const auto& f : free) {
            capW = std::max(capW, f.w);
            capH = std::max(capH, f.h);
        }
    }

    static bool contains(const RectFree& a, const RectFree& b) {
        constexpr double E = 1e-7;
        return b.x >= a.x - E && b.y >= a.y - E && b.x + b.w <= a.x + a.w + E && b.y + b.h <= a.y + a.h + E;
    }

    // Drops every free rectangle that lies in another one. free[0..nKept) did not meet the new placement and do not
    // contain each other, so only pairs with one of the new pieces are tested. Testing all pairs gives the same
    // rectangles and took 72 to 88 % of the time with 500 to 4000 items.
    void prune(size_t nKept) {
        for (size_t j = nKept; j < free.size();) {
            bool dropJ = false;
            for (size_t i = 0; i < free.size(); ++i) {
                if (i == j) continue;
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

// Item ordering for one pass. Both are "largest first"; they disagree on long-thin vs bulky
// items, which is where the two passes complement each other.
// Input keeps the caller's order (NestConfig::inputOrder).
// Strict also keeps the bin number from falling along that order (NestConfig::strictOrder).
enum class RectOrder { MaxSide, Area, Input, Strict };

// One complete deterministic pass, plus the summary the portfolio ranks on.
struct RectPass {
    std::vector<RectPacked> placements;
    int bins = 0; // sheets that actually carry a part — the number the C API reports
    int placed = 0;
    double bboxArea = 0; // sum over used bins of the layout bounding-box area (compactness)
};

// Bin b with its blocked regions and nothing else.
inline MaxRectsBin emptyBin(const std::vector<std::array<double, 4>>& binDims,
                            const std::vector<std::vector<RectFree>>* blockedPerBin, size_t b) {
    MaxRectsBin bin(binDims[b][0], binDims[b][1], binDims[b][2], binDims[b][3]);
    if (blockedPerBin && b < blockedPerBin->size())
        for (const auto& v : (*blockedPerBin)[b]) bin.place(v.x, v.y, v.w, v.h);
    return bin;
}

inline RectPass packOnce(std::vector<RectToPack> items, const std::vector<std::array<double, 4>>& binDims,
                         const std::vector<std::vector<RectFree>>* blockedPerBin, RectOrder order, bool allowRotation) {
    if (!allowRotation)
        for (auto& it : items) it.canRotate = it.canRotateMin;

    // Largest-first. `id` is the final key so the comparator is a strict total order: equal-sized
    // items then sort identically regardless of std::sort's (unspecified) handling of ties, which
    // keeps the whole fast path reproducible across platforms and standard libraries.
    if (order != RectOrder::Input && order != RectOrder::Strict)
        std::sort(items.begin(), items.end(), [order](const RectToPack& a, const RectToPack& b) {
            if (order == RectOrder::MaxSide) {
                double am = std::max(a.w, a.h), bm = std::max(b.w, b.h);
                if (am != bm) return am > bm;
                if (a.w * a.h != b.w * b.h) return a.w * a.h > b.w * b.h;
            } else {
                if (a.w * a.h != b.w * b.h) return a.w * a.h > b.w * b.h;
                double am = std::max(a.w, a.h), bm = std::max(b.w, b.h);
                if (am != bm) return am > bm;
            }
            return a.id < b.id;
        });

    std::vector<MaxRectsBin> bins;
    std::vector<double> lox, loy, hix, hiy; // per-bin layout bbox
    RectPass out;
    out.placements.reserve(items.size());

    // The parts of the last bin and `it` packed anew, largest first. True when the bin takes them all.
    std::vector<RectToPack> onBin;
    // of its parts / of the smallest one refused
    double onBinArea = 0, refusedArea = std::numeric_limits<double>::infinity();
    const auto packTogether = [&](const RectToPack& it) {
        const size_t b = bins.size() - 1;
        const double area = it.w * it.h;
        if (area >= refusedArea || onBinArea + area > binDims[b][2] * binDims[b][3] * (1 + 1e-9)) return false;
        onBin.push_back(it);
        const std::vector<std::vector<RectFree>> voids{
            blockedPerBin && b < blockedPerBin->size() ? (*blockedPerBin)[b] : std::vector<RectFree>{}};
        for (RectOrder largest : {RectOrder::MaxSide, RectOrder::Area}) {
            const RectPass again = packOnce(onBin, {binDims[b]}, &voids, largest, true);
            if (again.placed != static_cast<int>(onBin.size())) continue;
            out.placements.resize(out.placements.size() - (onBin.size() - 1));
            bins[b] = MaxRectsBin(binDims[b][0], binDims[b][1], binDims[b][2], binDims[b][3]);
            for (const auto& v : voids[0]) bins[b].place(v.x, v.y, v.w, v.h);
            lox[b] = loy[b] = std::numeric_limits<double>::infinity();
            hix[b] = hiy[b] = -std::numeric_limits<double>::infinity();
            for (const auto& p : again.placements) {
                const auto& r =
                    *std::find_if(onBin.begin(), onBin.end(), [&](const RectToPack& q) { return q.id == p.id; });
                const double w = p.rotated ? r.h : r.w, h = p.rotated ? r.w : r.h;
                bins[b].place(p.x, p.y, w, h);
                out.placements.push_back({p.id, static_cast<int>(b), p.x, p.y, p.rotated});
                lox[b] = std::min(lox[b], p.x);
                loy[b] = std::min(loy[b], p.y);
                hix[b] = std::max(hix[b], p.x + w);
                hiy[b] = std::max(hiy[b], p.y + h);
            }
            onBinArea += area;
            return true;
        }
        onBin.pop_back();
        refusedArea = area;
        return false;
    };

    for (const auto& it : items) {
        int placedBin = -1;
        bool rot = false;
        double px = 0, py = 0;
        if (order == RectOrder::Strict) {
            // Only the last bin is open. Without room on it the item goes to the next bin that can take it, and the
            // bins in between stay empty; without such a bin the item is left out and the last bin stays open.
            if (!bins.empty() && bins.back().score(it, rot, px, py))
                placedBin = static_cast<int>(bins.size()) - 1;
            else if (!bins.empty() && packTogether(it))
                continue;
            size_t next = bins.size();
            for (; placedBin < 0 && next < binDims.size(); ++next) {
                const MaxRectsBin trial = emptyBin(binDims, blockedPerBin, next);
                if (trial.score(it, rot, px, py)) break;
            }
            if (placedBin < 0 && next == binDims.size()) continue;
            if (placedBin < 0) {
                onBin.clear();
                onBinArea = 0;
                refusedArea = std::numeric_limits<double>::infinity();
            }
            onBin.push_back(it);
            onBinArea += it.w * it.h;
        }
        for (size_t b = 0; b < bins.size() && order != RectOrder::Strict; ++b) {
            if (bins[b].score(it, rot, px, py)) {
                placedBin = (int)b;
                break;
            }
        }
        // Open further bins until the item fits. Don't stop at the first empty bin that can't take
        // it: with per-sheet voids (or differing sheet sizes) a LATER sheet may still fit it.
        while (placedBin < 0 && bins.size() < binDims.size()) {
            size_t b = bins.size();
            bins.emplace_back(binDims[b][0], binDims[b][1], binDims[b][2], binDims[b][3]);
            lox.push_back(0);
            loy.push_back(0);
            hix.push_back(0);
            hiy.push_back(0);
            if (blockedPerBin && b < blockedPerBin->size())
                for (const auto& v : (*blockedPerBin)[b]) bins[b].place(v.x, v.y, v.w, v.h);
            if (bins[b].score(it, rot, px, py)) placedBin = (int)b;
        }
        if (placedBin < 0) continue;
        double fw = rot ? it.h : it.w;
        double fh = rot ? it.w : it.h;
        bins[placedBin].place(px, py, fw, fh);
        out.placements.push_back({it.id, placedBin, px, py, rot});
        if (hix[placedBin] <= lox[placedBin]) { // first item on this bin
            lox[placedBin] = px;
            loy[placedBin] = py;
            hix[placedBin] = px + fw;
            hiy[placedBin] = py + fh;
        } else {
            lox[placedBin] = std::min(lox[placedBin], px);
            loy[placedBin] = std::min(loy[placedBin], py);
            hix[placedBin] = std::max(hix[placedBin], px + fw);
            hiy[placedBin] = std::max(hiy[placedBin], py + fh);
        }
    }
    out.placed = (int)out.placements.size();
    // A bin counts as used only if a part actually landed on it (hix>lox is set by the first
    // placement, never by a blocked/void region), matching the C API's distinct-sheet count.
    for (size_t b = 0; b < hix.size(); b++)
        if (hix[b] > lox[b]) {
            out.bins++;
            out.bboxArea += (hix[b] - lox[b]) * (hiy[b] - loy[b]);
        }
    return out;
}

} // namespace detail

// Packs items into bins. binDims[i] = {originX, originY, W, H} of sheet i. Items that fit nowhere are left out.
//
// Items are footprints with the gap added, so W and H need one gap more too: k items in a row take
// k * size + (k - 1) * gap. The same holds for the blocked rectangles.
//
// Passes: {longest side first, largest area first} x {rotation as given, rotation off}. The best one places most
// items, then uses fewest bins, then has the smallest bounding boxes, then comes first. Therefore:
//   * More freedom to rotate never places fewer parts. (4000 random jobs with more parts than fit: 0 times;
//     one pass alone: 1273 times.)
//   * While all parts are placed either way it never takes more sheets. When they are not, more parts can take
//     more sheets: 199 of the 4000 jobs, each time with more parts placed.
// The passes without rotation are left out when they are the same: rotation off for the job, no part with its own.
//
// Time: a pass sorts the items and scans the free rectangles of all open bins for each. With rotation the four
// passes take at most 1.6 times as long as one up to 1000 parts, about twice as long at 8000 parts on 41 sheets
// (1 s); use the dataset `manyrects` of the benchmark after a change here. To make large jobs faster, leave out a
// pass that cannot win; one pass alone loses sheets.
//
// blockedPerBin: rectangles of each bin that stay free, in the frame of its binDims. They are placed when the bin
// is opened, like items; holes of sheets are given this way.
inline std::vector<RectPacked> packMaxRects(
    std::vector<RectToPack> items, const std::vector<std::array<double, 4>>& binDims,
    const std::vector<std::vector<RectFree>>* blockedPerBin = nullptr,
    bool inputOrder = false,  // pack strictly in the order of `items` instead of largest first
    bool turnedPass = false,  // items left out: try once more with every item that may turn standing on its side
    bool strictOrder = false) // with inputOrder: no item goes to a bin before that of the item ahead of it
{
    using detail::RectOrder;
    const std::vector<RectOrder> orders =
        inputOrder ? std::vector<RectOrder>{strictOrder ? RectOrder::Strict : RectOrder::Input}
                   : std::vector<RectOrder>{RectOrder::MaxSide, RectOrder::Area};

    // The rotation-floor passes only differ from the as-given passes when the global setting is
    // actually unlocking something; otherwise they would duplicate work for no gain.
    bool floorDiffers = false;
    for (const auto& it : items)
        if (it.canRotate != it.canRotateMin) {
            floorDiffers = true;
            break;
        }

    // Strict: a pass that turns nothing, or turns everything, asks a bin for one of the two ways an item may stand. It is
    // refused when an item passes, or is left out before, a bin that takes it as `items` allow.
    const auto passesABin = [&](const detail::RectPass& pass) {
        if (!strictOrder || !inputOrder) return false;
        std::vector<MaxRectsBin> empty;
        for (size_t b = 0; b < binDims.size(); b++) empty.push_back(detail::emptyBin(binDims, blockedPerBin, b));
        std::unordered_map<int, size_t> binOf;
        for (const auto& p : pass.placements) binOf[p.id] = static_cast<size_t>(p.bin);
        size_t from = 0; // the first bin after the last one used so far
        for (const auto& it : items) {
            const auto placed = binOf.find(it.id);
            const size_t bin = placed == binOf.end() ? binDims.size() : placed->second;
            bool rot = false;
            double x = 0, y = 0;
            for (size_t b = from; b < bin; b++)
                if (empty[b].score(it, rot, x, y)) return true;
            if (bin < binDims.size()) from = std::max(from, bin + 1);
        }
        return false;
    };

    detail::RectPass best;
    bool haveBest = false;
    // rotPass 0 = rotation as the caller asked, 1 = rotation at its floor (skipped when identical).
    for (int rotPass = 0; rotPass < (floorDiffers ? 2 : 1); ++rotPass) {
        for (RectOrder order : orders) {
            detail::RectPass cand = detail::packOnce(items, binDims, blockedPerBin, order, rotPass == 0);
            bool better =
                !haveBest || cand.placed > best.placed || (cand.placed == best.placed && cand.bins < best.bins) ||
                (cand.placed == best.placed && cand.bins == best.bins && cand.bboxArea < best.bboxArea - 1e-6);
            if (better && !(rotPass > 0 && passesABin(cand))) {
                best = std::move(cand);
                haveBest = true;
            }
        }
    }
    // Each pass above chooses the turn of an item by the room it leaves at that moment, so n equal items that fill
    // the sheet only when ALL stand on their side (four 300 x 200 on 400 x 600) lose one. Only a pass that places
    // more items is taken, so a job that was placed in full keeps its layout.
    if (turnedPass && haveBest && best.placed < static_cast<int>(items.size())) {
        std::vector<RectToPack> turned = items;
        std::vector<char> swapped;
        for (auto& it : turned) {
            if (static_cast<int>(swapped.size()) <= it.id) swapped.resize(static_cast<size_t>(it.id) + 1, 0);
            if (!it.canRotate) continue;
            std::swap(it.w, it.h);
            it.canRotate = it.canRotateMin = false;
            swapped[it.id] = 1;
        }
        for (RectOrder order : orders) {
            detail::RectPass cand = detail::packOnce(turned, binDims, blockedPerBin, order, true);
            if (cand.placed <= best.placed || passesABin(cand)) continue;
            for (auto& p : cand.placements)
                if (swapped[p.id]) p.rotated = !p.rotated;
            best = std::move(cand);
        }
    }
    return best.placements;
}

} // namespace nest
