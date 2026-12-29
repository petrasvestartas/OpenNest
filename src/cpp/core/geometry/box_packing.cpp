#include "box_packing.h"

#include <algorithm>
#include <array>
#include <numeric>
#include <random>
#include <tuple>

namespace on_core {

namespace {

using Size = std::array<double, 3>; // width, height, depth

/// An empty block.
struct Space {
    Size lo;
    Size hi;
};

/// Where an item went.
struct Spot {
    int item;
    Size at;
    Size size;
};

bool contains(const Space& a, const Space& b) {
    for (int k = 0; k < 3; k++)
        if (b.lo[k] < a.lo[k] || b.hi[k] > a.hi[k])
            return false;

    return true;
}

/// Every way the box may stand on its sides; the lying ones only with tilt.
std::vector<Size> turns(const PackItem& p, bool tilt) {
    const double w = p.width;
    const double h = p.height;
    const double d = p.depth;
    std::vector<Size> all = {{w, h, d}, {d, h, w}};

    if (tilt)
        all.insert(all.end(), {{w, d, h}, {h, d, w}, {h, w, d}, {d, w, h}});

    return all;
}

bool fits(const Size& s, const Size& room, double eps) {
    return s[0] <= room[0] + eps && s[1] <= room[1] + eps && s[2] <= room[2] + eps;
}

/// A bin with the free spaces that are left beside the packed boxes.
class OpenBin {
public:
    OpenBin(const Size& bin, double eps) : spaces_{{{0, 0, 0}, bin}}, eps_(eps) {
    }

    /// tight = false: lowest, then furthest back, then furthest left. tight = true: lowest, then
    /// the spot that leaves the least floor beside the box.
    bool place(int item, const std::vector<Size>& sizes, bool tight) {
        using Key = std::tuple<double, double, double, double>;
        bool found = false;
        Key best;
        Spot spot{item, {}, {}};

        for (const Space& e : spaces_) {
            const Size room = {e.hi[0] - e.lo[0], e.hi[1] - e.lo[1], e.hi[2] - e.lo[2]};

            for (const Size& s : sizes) {
                if (!fits(s, room, eps_))
                    continue;

                const double side = std::min(room[0] - s[0], room[2] - s[2]);
                Key key;

                if (tight)
                    key = Key{e.lo[1],
                        side,
                        e.lo[2],
                        e.lo[0]};
                else
                    key = Key{e.lo[1],
                        e.lo[2],
                        e.lo[0],
                        side};

                if (found && !(key < best))
                    continue;

                found = true;
                best = key;
                spot.at = e.lo;
                spot.size = s;
            }
        }

        if (!found)
            return false;

        cut(spot);
        spots.push_back(spot);

        return true;
    }

    std::vector<Spot> spots;

private:
    /// Splits every free space that the new box touches into the parts beside it.
    void cut(const Spot& b) {
        std::vector<Space> kept;
        std::vector<Space> pieces;

        for (const Space& e : spaces_) {
            bool apart = false;

            for (int k = 0; k < 3; k++)
                apart |= b.at[k] >= e.hi[k] - eps_ || b.at[k] + b.size[k] <= e.lo[k] + eps_;

            if (apart) {
                kept.push_back(e);
                continue;
            }

            for (int k = 0; k < 3; k++) {
                Space below = e;
                Space above = e;
                below.hi[k] = b.at[k];
                above.lo[k] = b.at[k] + b.size[k];

                if (below.hi[k] - below.lo[k] > eps_)
                    pieces.push_back(below);

                if (above.hi[k] - above.lo[k] > eps_)
                    pieces.push_back(above);
            }
        }

        // Kept blocks never contain each other, so only the new pieces need a check.
        for (size_t i = 0; i < pieces.size(); i++) {
            bool inside = false;

            for (const Space& e : kept)
                if ((inside = contains(e, pieces[i])))
                    break;

            for (size_t j = 0; j < pieces.size() && !inside; j++)
                inside = j != i && contains(pieces[j], pieces[i]) &&
                         (j < i || !contains(pieces[i], pieces[j]));

            if (!inside)
                kept.push_back(pieces[i]);
        }

        spaces_ = std::move(kept);
    }

    std::vector<Space> spaces_;
    double eps_;
};

/// The items in the order of try k: as given, largest first by four measures, then at random.
std::vector<int> order_of(
    int k,
    const std::vector<PackItem>& items,
    std::vector<int> order,
    std::mt19937& random
) {
    const auto measure = [&](int i) {
        const PackItem& p = items[i];

        if (k == 1)
            return p.width * p.height * p.depth;

        if (k == 2)
            return std::max({p.width, p.height, p.depth});

        if (k == 3)
            return p.width * p.depth;

        return p.height;
    };

    if (k > 4)
        for (size_t i = order.size(); i > 1; i--)
            std::swap(order[i - 1], order[random() % i]);
    else if (k > 0)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return measure(a) > measure(b);
        });

    return order;
}

/// One box filled from the items in `pending`, by volume the best of all tries.
std::vector<Spot> fullest_box(
    const Size& bin,
    double eps,
    const std::vector<PackItem>& items,
    const std::vector<std::vector<Size>>& sizes,
    const std::vector<int>& pending,
    int tries,
    std::mt19937& random
) {
    std::vector<Spot> best;
    double best_volume = -1;

    for (int k = 0; k < tries; k++) {
        const std::vector<int> order = order_of(
            k,
            items,
            pending,
            random
        );

        for (const bool tight : {false, true}) {
            OpenBin open(bin, eps);
            double filled = 0;

            for (int i : order)
                if (open.place(i, sizes[i], tight))
                    filled += items[i].width * items[i].height * items[i].depth;

            const bool more = open.spots.size() > best.size();

            if (filled > best_volume * (1 + 1e-12) || (filled == best_volume && more)) {
                best_volume = filled;
                best = std::move(open.spots);
            }

            if (best.size() == pending.size())
                return best; // everything is in, no fuller bin exists
        }
    }

    return best;
}

} // namespace

int pack_boxes(
    double width,
    double height,
    double depth,
    std::vector<PackItem>& items,
    bool tilt,
    int shuffles,
    int max_bins
) {
    const Size bin = {width, height, depth};
    const double eps = 1e-9 * std::max({width, height, depth});
    std::vector<std::vector<Size>> sizes;
    std::vector<int> pending;

    for (size_t i = 0; i < items.size(); i++) {
        items[i].bin = -1;
        std::vector<Size> own;

        for (const Size& s : turns(items[i], tilt))
            if (fits(s, bin, eps))
                own.push_back(s);

        if (!own.empty())
            pending.push_back(static_cast<int>(i));

        sizes.push_back(std::move(own));
    }

    std::mt19937 random(1);
    int bins = 0;

    while (!pending.empty() && bins < max_bins) {
        const std::vector<Spot> best = fullest_box(
            bin,
            eps,
            items,
            sizes,
            pending,
            5 + shuffles,
            random
        );

        for (const Spot& s : best) {
            PackItem& p = items[s.item];
            p.bin = bins;
            p.x = s.at[0];
            p.y = s.at[1];
            p.z = s.at[2];
            p.width = s.size[0];
            p.height = s.size[1];
            p.depth = s.size[2];
        }

        pending.erase(
            std::remove_if(
                pending.begin(), pending.end(),
                [&](int i) {
                    return items[i].bin >= 0;
                }
            ),
            pending.end()
        );
        bins++;
    }

    return bins;
}

} // namespace on_core
