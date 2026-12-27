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

struct SpectralParams {
    int num_orientations = 1;    // 1, 4, 6, or 24 (cube-symmetry rotations sampled per item)
    double height_penalty = 1e8; // P: weight on (z/L)^3, biases items toward the floor
    bool sort_by_volume = true;  // greedy largest-first
    size_t nthreads = 1;         // pocketfft threads per transform
    int clearance_voxels = 0;    // >0 => keep this many empty voxels between parts (and from walls)
    // Optional: per part, the voxels to keep free of other parts, `clearance_voxels` larger on
    // every side than the part's own grid. Without them the part's voxels are grown by the
    // clearance.
    std::vector<Grid> keep_free;
    // Optional: the container may end inside its last voxel. Then the true size of the parts
    // decides at the far walls.
    std::vector<std::array<double, 3>>
        extents; // of the parts from the low corner of their voxels, in voxels
    // how far a part may reach: the container less the clearance
    std::array<double, 3> reach = {1e300, 1e300, 1e300};
};

struct ItemPlacement {
    int item_index = -1; // index into the original input list
    bool placed = false;
    // tray voxel coord of the rotated item's min corner
    int pos[3] = {0, 0, 0};
    int orient = 0; // index into cube_rotations()
    Mat3 R = MAT_IDENTITY;
    // shift produced when the item grid was rotated (for the world pose)
    int rotmin[3] = {0, 0, 0};
    double score = 0.0;
};

// Exact voxel-overlap test of `item` placed at `pos` against the tray. Used to verify a candidate
// the (single-precision GPU) FFT reported collision-free, since float rounding on a large tray can
// turn a real few-voxel overlap into a metric of 0. O(item voxels); pos is guaranteed in-bounds by
// the caller.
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

// OR an item's voxels into the tray at `pos`, tagged with `val`. Returns false on (unexpected)
// overlap.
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

// One orientation of a part: its voxels, and the voxels that must stay free of other parts.
struct Turned {
    int orient = 0;
    int rotmin[3] = {0, 0, 0};
    Grid solid, footprint; // footprint = solid grown by the clearance
    // largest position of the footprint at which the part keeps off the far walls
    double last[3] = {1e300, 1e300, 1e300};
};

// The orientations of a part that fit the tray. One that repeats the voxels of an earlier one is
// left out: it would score the same everywhere, and the earlier one wins ties.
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

// Greedy pack of items into a TX*TY*TZ tray; item i is a copy of the binary voxel grid
// parts[item_part[i]]. Fills `tray_out` (voxels tagged 1..n_placed) and returns a placement per
// item.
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
    const int n = (int)item_part.size();
    std::vector<int> order(n);
    std::iota(order.begin(), order.end(), 0);

    if (p.sort_by_volume) {
        std::vector<long long> volume;

        for (const Grid& g : parts)
            volume.push_back(g.occupied());

        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return volume[item_part[a]] > volume[item_part[b]];
        });
    }

    tray_out.resize(TX, TY, TZ);
    std::vector<ItemPlacement> result(n);

    for (int i = 0; i < n; i++)
        result[i].item_index = i;

    std::vector<double> height_cost(TZ);

    for (int k = 0; k < TZ; k++) {
        const double qz = (double)k / (double)TZ;
        height_cost[k] = p.height_penalty * qz * qz * qz;
    }

    Correlator corr(
        TX,
        TY,
        TZ,
        p.nthreads
    );

    if (used_gpu)
        *used_gpu = corr.on_gpu();

    int n_placed = 0;
    bool tray_changed = true;
    std::vector<char> part_failed(
        parts.size(), 0
    );                         // the tray only fills up, so its other copies fail as well
    std::vector<Turned> turns; // of the part `turned`
    int turned = -1;

    Grid phi;
    Grid collision;
    Grid prox;

    for (int idx : order) {
        const int part = item_part[idx];

        if (part_failed[part])
            continue;

        if (turned != part) {
            turns = turned_part(
                parts[part],
                part < (int)p.keep_free.size() ? &p.keep_free[part] : nullptr,
                part < (int)p.extents.size() ? &p.extents[part] : nullptr,
                TX,
                TY,
                TZ,
                p
            );
            turned = part;
        }

        if (tray_changed) {
            distance_field(tray_out, phi);
            corr.set_tray(tray_out);
            corr.set_phi(phi);
            tray_changed = false;
        }

        double best_score = std::numeric_limits<double>::infinity();
        const Turned* best_turn = nullptr;
        ItemPlacement& best = result[idx];

        for (const Turned& t : turns) {
            const Grid& item = t.footprint;

            if (!corr.correlate(item, collision, prox))
                continue; // no free cell

            auto limit = [&](int cells, int d) {
                return (int)std::floor(std::min((double)cells, std::max(-1.0, t.last[d])));
            };
            const int maxI = limit(TX - item.nx, 0);
            const int maxJ = limit(TY - item.ny, 1);
            const int maxK = limit(TZ - item.nz, 2);

            for (int i = 0; i <= maxI; i++)
                for (int j = 0; j <= maxJ; j++)
                    for (int k = 0; k <= maxK; k++) {
                        if (collision(i, j, k) != 0)
                            continue;

                        const double s = (double)prox(i, j, k) + height_cost[k];

                        if (!(s < best_score))
                            continue;

                        if (overlaps(
                                item,
                                tray_out,
                                i,
                                j,
                                k
                            ))
                            continue; // exact guard against rounding in the FFT

                        best_score = s;
                        best_turn = &t;
                        best.pos[0] = i;
                        best.pos[1] = j;
                        best.pos[2] = k;
                    }
        }

        if (!best_turn) {
            part_failed[part] = 1;
            continue;
        }

        best.placed = true;
        best.orient = best_turn->orient;
        best.R = cube_rotations()[best.orient];
        best.score = best_score;

        for (int d = 0; d < 3; d++) {
            best.pos[d] += std::max(0, p.clearance_voxels); // min corner of the part itself
            best.rotmin[d] = best_turn->rotmin[d];
        }

        place(
            best_turn->solid,
            tray_out,
            best.pos,
            ++n_placed
        );
        tray_changed = true;
    }

    return result;
}

// Density of the packed tray = occupied voxels / volume of the occupied bounding box.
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
