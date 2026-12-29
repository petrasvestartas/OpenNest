// Places the items one by one, largest first: tries the orientations by quarter turns and takes the
// free place with the least score, which is the distance to what is there plus a cubic penalty for
// height (z is up). This is the CPU port of psacking's pack loop.
#ifndef NSP_PACKER_HPP
#define NSP_PACKER_HPP

#include <vector>
#include <array>
#include <cmath>
#include <limits>
#include <algorithm>
#include <numeric>
#include "grid.hpp"
#include "fft.hpp"
#include "distance.hpp"
#include "correlator.hpp"

namespace nsp {

/// Settings of the 3D packer.
struct SpectralParams {
    int num_orientations = 1;    // 1, 4, 6, or 24 (cube-symmetry rotations sampled per item)
    double height_penalty = 1e8; // P: weight on (z/L)^3, biases items toward the floor
    bool sort_by_volume = true;  // greedy largest-first
    size_t nthreads = 1;         // pocketfft threads per transform
    int clearance_voxels = 0;    // >0 => keep this many empty voxels between parts (and from walls)

    /// Optional: per part, the voxels to keep free of other parts, `clearance_voxels` larger on
    /// every side than the part's own grid. Without them the part's voxels are grown by the
    /// clearance.
    std::vector<Grid> keep_free;

    /// Size of every part from the low corner of its voxels, in voxels. Optional: decides at the
    /// far walls when the container ends inside its last voxel.
    std::vector<std::array<double, 3>> extents;

    /// How far a part may reach: the container less the clearance.
    std::array<double, 3> reach = {1e300, 1e300, 1e300};
};

/// Where an item lies.
struct ItemPlacement {
    int item_index = -1; // index into the original input list
    bool placed = false;

    /// Tray voxel coord of the rotated item's min corner.
    int pos[3] = {0, 0, 0};
    int orient = 0; // index into cube_rotations()
    Mat3 R = MAT_IDENTITY;

    /// Shift produced when the item grid was rotated (for the world pose).
    int rotmin[3] = {0, 0, 0};
    double score = 0.0;
};

/// Exact voxel-overlap test of `item` placed at `pos` against the tray. Used to verify a candidate
/// the (single-precision GPU) FFT reported collision-free, since float rounding on a large tray can
/// turn a real few-voxel overlap into a metric of 0. O(item voxels); pos is guaranteed in-bounds by
/// the caller.
inline bool overlaps(
    const Grid& item,
    const Grid& tray,
    int pi,
    int pj,
    int pk
) {
    for (int i = 0; i < item.nx; i++)
        for (int j = 0; j < item.ny; j++)
            for (int k = 0; k < item.nz; k++)
                if (item(i, j, k) > 0 && tray(pi + i, pj + j, pk + k) > 0)
                    return true;

    return false;
}

/// OR an item's voxels into the tray at `pos`, tagged with `val`. Returns false on (unexpected)
/// overlap.
inline bool place(
    const Grid& item,
    Grid& tray,
    const int pos[3],
    int val
) {
    for (int i = 0; i < item.nx; i++)
        for (int j = 0; j < item.ny; j++)
            for (int k = 0; k < item.nz; k++)
                if (item(i, j, k) > 0) {
                    int ti = pos[0] + i;
                    int tj = pos[1] + j;
                    int tk = pos[2] + k;

                    if (ti < 0 || tj < 0 || tk < 0 || ti >= tray.nx || tj >= tray.ny ||
                        tk >= tray.nz)
                        return false;

                    if (tray(ti, tj, tk) > 0)
                        return false;

                    tray(ti, tj, tk) = val;
                }

    return true;
}

/// One orientation of a part: its voxels, and the voxels that must stay free of other parts.
struct Turned {
    int orient = 0;
    int rotmin[3] = {0, 0, 0};
    Grid solid, footprint; // footprint = solid grown by the clearance

    /// Largest position of the footprint at which the part keeps off the far walls.
    double last[3] = {1e300, 1e300, 1e300};
};

/// The orientations of a part that fit the tray. One that repeats the voxels of an earlier one is
/// left out: it would score the same everywhere, and the earlier one wins ties.
inline std::vector<Turned> turned_part(
    const Grid& part,
    const Grid* keep_free,
    const std::array<double, 3>* extent,
    int TX,
    int TY,
    int TZ,
    const SpectralParams& p
) {
    std::vector<Turned> all;

    for (int orient : orientation_indices(p.num_orientations)) {
        Turned t;
        t.orient = orient;
        t.solid = rotate_by(part, cube_rotations()[orient], t.rotmin);
        bool repeated = false;

        for (const Turned& u : all)
            repeated |= u.solid.nx == t.solid.nx && u.solid.ny == t.solid.ny &&
                        u.solid.data == t.solid.data;

        if (repeated)
            continue;

        // The search looks for a cell where the footprint is free, but only the part itself is
        // placed: the clearance is a gap, not extra material.
        int shift[3];

        if (keep_free)
            t.footprint = rotate_by(*keep_free, cube_rotations()[orient], shift);
        else
            t.footprint = dilate_box(t.solid, p.clearance_voxels);

        if (extent) {
            // Turned to its other side, the part starts at the end of its voxels and what they add
            // lies in front of it.
            const Mat3& R = cube_rotations()[orient];
            const int cells[3] = {t.solid.nx, t.solid.ny, t.solid.nz};

            for (int d = 0; d < 3; d++) {
                double end = cells[d];

                for (int a = 0; a < 3; a++)
                    if (R[3 * d + a] > 0)
                        end = std::min(end, (*extent)[a]);

                t.last[d] = p.reach[d] - end - std::max(0, p.clearance_voxels) + 1e-6;
            }
        }

        if (t.footprint.nx <= TX && t.footprint.ny <= TY && t.footprint.nz <= TZ)
            all.push_back(std::move(t));
    }

    return all;
}

/// The items in the order they are placed.
inline std::vector<int> packing_order(
    const std::vector<Grid>& parts, const std::vector<int>& item_part, bool by_volume
) {
    std::vector<int> order(item_part.size());
    std::iota(order.begin(), order.end(), 0);

    if (by_volume) {
        std::vector<long long> volume;

        for (const Grid& g : parts)
            volume.push_back(g.occupied());

        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return volume[item_part[a]] > volume[item_part[b]];
        });
    }

    return order;
}

/// Packs the items one after another into the tray.
class Packer {
public:
    Packer(const std::vector<Grid>& parts, const SpectralParams& params, Grid& tray)
        : parts_(parts),
          params_(params),
          tray_(tray),
          correlator_(
              tray.nx,
              tray.ny,
              tray.nz,
              params.nthreads
          ),
          part_failed_(parts.size(), 0) {
        for (int k = 0; k < tray.nz; k++) {
            const double qz = (double)k / (double)tray.nz;
            height_cost_.push_back(params.height_penalty * qz * qz * qz);
        }
    }

    bool on_gpu() const {
        return correlator_.on_gpu();
    }

    /// Places one more copy of a part where it scores best, if it fits anywhere.
    void add(int part, ItemPlacement& item) {
        if (part_failed_[part])
            return;

        turn(part);
        read_tray();
        const Best best = search();

        if (!best.turn) {
            part_failed_[part] = 1;
            return;
        }

        item.placed = true;
        item.orient = best.turn->orient;
        item.R = cube_rotations()[item.orient];
        item.score = best.score;

        for (int d = 0; d < 3; d++) {
            // min corner of the part itself
            item.pos[d] = best.pos[d] + std::max(0, params_.clearance_voxels);
            item.rotmin[d] = best.turn->rotmin[d];
        }

        place(
            best.turn->solid,
            tray_,
            item.pos,
            ++placed_
        );
        tray_changed_ = true;
    }

private:
    /// The best place found so far.
    struct Best {
        double score = std::numeric_limits<double>::infinity();
        const Turned* turn = nullptr;
        int pos[3] = {0, 0, 0}; // of the footprint
    };

    /// Prepares the turns of a part once.
    void turn(int part) {
        if (turned_ == part)
            return;

        const bool own_room = part < (int)params_.keep_free.size();
        const bool own_size = part < (int)params_.extents.size();
        turns_ = turned_part(
            parts_[part],
            own_room ? &params_.keep_free[part] : nullptr,
            own_size ? &params_.extents[part] : nullptr,
            tray_.nx,
            tray_.ny,
            tray_.nz,
            params_
        );
        turned_ = part;
    }

    void read_tray() {
        if (!tray_changed_)
            return;

        distance_field(tray_, phi_);
        correlator_.set_tray(tray_);
        correlator_.set_phi(phi_);
        tray_changed_ = false;
    }

    Best search() {
        Best best;

        for (const Turned& t : turns_)
            if (correlator_.correlate(t.footprint, collision_, proximity_)) // else no free cell
                search_turn(t, best);

        return best;
    }

    /// The last position along one axis.
    static int limit(const Turned& t, int cells, int d) {
        return (int)std::floor(std::min((double)cells, std::max(-1.0, t.last[d])));
    }

    /// Tries all places for one turn.
    void search_turn(const Turned& t, Best& best) const {
        const Grid& item = t.footprint;
        const int maxI = limit(t, tray_.nx - item.nx, 0);
        const int maxJ = limit(t, tray_.ny - item.ny, 1);
        const int maxK = limit(t, tray_.nz - item.nz, 2);

        for (int i = 0; i <= maxI; i++)
            for (int j = 0; j <= maxJ; j++)
                for (int k = 0; k <= maxK; k++) {
                    if (collision_(i, j, k) != 0)
                        continue;

                    const double score = (double)proximity_(i, j, k) + height_cost_[k];

                    if (!(score < best.score))
                        continue;

                    if (overlaps(
                            item,
                            tray_,
                            i,
                            j,
                            k
                        ))
                        continue; // exact guard against rounding in the FFT

                    best = {score, &t, {i, j, k}};
                }
    }

    const std::vector<Grid>& parts_;
    const SpectralParams& params_;
    Grid& tray_;
    Correlator correlator_;
    std::vector<double> height_cost_; // per layer of voxels
    std::vector<char> part_failed_;   // the tray only fills up, so its other copies fail as well
    std::vector<Turned> turns_;       // of the part `turned_`
    int turned_ = -1;
    int placed_ = 0;
    bool tray_changed_ = true;
    Grid phi_; // distance to what is there
    Grid collision_;
    Grid proximity_;
};

/// Greedy pack of items into a TX*TY*TZ tray; item i is a copy of the binary voxel grid
/// parts[item_part[i]]. Fills `tray_out` (voxels tagged 1..n_placed) and returns a placement per
/// item.
inline std::vector<ItemPlacement> pack(
    const std::vector<Grid>& parts,
    const std::vector<int>& item_part,
    int TX,
    int TY,
    int TZ,
    const SpectralParams& p,
    Grid& tray_out,
    bool* used_gpu = nullptr
) {
    tray_out.resize(TX, TY, TZ);
    Packer packer(parts, p, tray_out);

    if (used_gpu)
        *used_gpu = packer.on_gpu();

    std::vector<ItemPlacement> result(item_part.size());

    for (size_t i = 0; i < result.size(); i++)
        result[i].item_index = (int)i;

    for (int item : packing_order(parts, item_part, p.sort_by_volume))
        packer.add(item_part[item], result[item]);

    return result;
}

/// Density of the packed tray = occupied voxels / volume of the occupied bounding box.
inline double packing_density(const Grid& tray) {
    int lo[3];
    int hi[3];

    if (!occupied_bounds(tray, lo, hi))
        return 0.0;

    double bbox = (double)(hi[0] - lo[0] + 1) * (hi[1] - lo[1] + 1) * (hi[2] - lo[2] + 1);

    if (bbox > 0)
        return (double)tray.occupied() / bbox;

    return 0.0;
}

} // namespace nsp
#endif // NSP_PACKER_HPP
