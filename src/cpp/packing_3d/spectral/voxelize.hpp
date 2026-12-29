// Mesh to voxels, with one voxel size for all parts. The voxels cover the part: every voxel the
// surface enters (exact test of triangle and box) and every voxel whose middle lies inside (rays
// along +z). So parts whose voxels are apart are apart. Entering by less than `tolerance` does not
// count: a box of whole voxels fills exactly these.
#ifndef NSP_VOXELIZE_HPP
#define NSP_VOXELIZE_HPP

#include <vector>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include "grid.hpp"

namespace nsp {

/// A mesh as voxels.
struct VoxelizeResult {
    Grid grid; // binary occupancy, dims derived from the mesh bbox and pitch

    /// Clearance > 0: voxels closer to the part than that, with ceil(clearance) more on every side.
    Grid near;

    /// World coord of voxel (0,0,0)'s min corner (= mesh bbox min).
    double origin[3] = {0, 0, 0};
    double pitch = 1.0; // model units per voxel edge

    /// Size of the part's bounding box, in voxels.
    double extent[3] = {0, 0, 0};
};

/// Whole voxels for a clearance, rounded up; what rounding adds to a whole number does not count.
inline int clearance_cells(double voxels) {
    if (voxels > 0)
        return std::max(1, (int)std::ceil(voxels - 1e-6));

    return 0;
}

/// Does the triangle enter the open cube with the given centre and half edge? Separating axes: the
/// cube's axes, the triangle's normal, and the products of their edges.
inline bool triangle_enters(const double t[3][3], const double centre[3], double half) {
    double v[3][3];
    double e[3][3];

    for (int a = 0; a < 3; a++)
        for (int d = 0; d < 3; d++)
            v[a][d] = t[a][d] - centre[d];

    for (int d = 0; d < 3; d++) {
        if (std::min({v[0][d], v[1][d], v[2][d]}) >= half ||
            std::max({v[0][d], v[1][d], v[2][d]}) <= -half)
            return false;

        for (int a = 0; a < 3; a++)
            e[a][d] = v[(a + 1) % 3][d] - v[a][d];
    }

    auto apart = [&](double x, double y, double z) {
        if (x == 0 && y == 0 && z == 0)
            return false;

        double lo = 1e300;
        double hi = -1e300;

        for (int a = 0; a < 3; a++) {
            const double q = x * v[a][0] + y * v[a][1] + z * v[a][2];
            lo = std::min(lo, q);
            hi = std::max(hi, q);
        }

        const double r = half * (std::fabs(x) + std::fabs(y) + std::fabs(z));

        return lo >= r || hi <= -r;
    };

    if (apart(
            e[0][1] * e[1][2] - e[0][2] * e[1][1], e[0][2] * e[1][0] - e[0][0] * e[1][2],
            e[0][0] * e[1][1] - e[0][1] * e[1][0]
        ))
        return false;

    for (int a = 0; a < 3; a++)
        if (apart(0, -e[a][2], e[a][1]) || apart(e[a][2], 0, -e[a][0]) ||
            apart(-e[a][1], e[a][0], 0))
            return false;

    return true;
}

/// Three doubles a vertex, three vertex numbers a triangle.
struct MeshView {
    const double* verts;
    int n_verts;
    const int* tris;
    int n_tris;

    /// The corners of a triangle, false when one of its numbers is no vertex.
    bool corners(int triangle, const double* out[3]) const {
        for (int a = 0; a < 3; a++) {
            const int v = tris[triangle * 3 + a];

            if (v < 0 || v >= n_verts)
                return false;

            out[a] = verts + v * 3;
        }

        return true;
    }
};

/// Marks every voxel that a triangle enters when the voxel is grown by `grow` on all sides
/// (negative: made smaller). Voxel (0,0,0) of the grid lies `pad` voxels before the corner `mn`.
/// Lengths in voxels.
inline void mark_surface(
    Grid& g,
    const MeshView& mesh,
    const double mn[3],
    double pitch,
    double grow,
    int pad = 0
) {
    const int dim[3] = {g.nx, g.ny, g.nz};

    for (int t = 0; t < mesh.n_tris; t++) {
        const double* corner[3];

        if (!mesh.corners(t, corner))
            continue;

        double p[3][3];

        for (int a = 0; a < 3; a++)
            for (int d = 0; d < 3; d++)
                p[a][d] = (corner[a][d] - mn[d]) / pitch + pad;

        int lo[3];
        int hi[3];

        for (int d = 0; d < 3; d++) {
            lo[d] = std::max(0, (int)std::floor(std::min({p[0][d], p[1][d], p[2][d]}) - grow) - 1);
            hi[d] = std::min(
                dim[d] - 1, (int)std::floor(std::max({p[0][d], p[1][d], p[2][d]}) + grow) + 1
            );
        }

        for (int i = lo[0]; i <= hi[0]; i++)
            for (int j = lo[1]; j <= hi[1]; j++)
                for (int k = lo[2]; k <= hi[2]; k++) {
                    int& cell = g(i, j, k);
                    const double centre[3] = {i + 0.5, j + 0.5, k + 0.5};

                    if (!cell && triangle_enters(p, centre, 0.5 + grow))
                        cell = 1;
                }
    }
}

/// Marks the voxels whose middle lies inside the mesh, by rays along +z.
class InsideFill {
public:
    InsideFill(Grid& grid, const double corner[3], double pitch)
        : grid_(grid), mn_(corner), pitch_(pitch), crossings_((size_t)grid.nx * grid.ny) {
    }

    /// Fills the inside: a voxel is in when the lines through it cross the mesh an odd number of
    /// times.
    void run(const MeshView& mesh) {
        for (int t = 0; t < mesh.n_tris; t++) {
            const double* corner[3];

            if (mesh.corners(t, corner))
                cross(corner[0], corner[1], corner[2]);
        }

        for (int i = 0; i < grid_.nx; i++)
            for (int j = 0; j < grid_.ny; j++)
                fill(i, j);
    }

private:
    /// The columns a triangle may cover along one axis.
    void range(
        const double* A,
        const double* B,
        const double* C,
        int d,
        int cells,
        int& first,
        int& last
    ) const {
        const double least = std::min({A[d], B[d], C[d]});
        const double most = std::max({A[d], B[d], C[d]});
        first = std::max(0, (int)std::floor((least - mn_[d]) / pitch_));
        last = std::min(cells - 1, (int)std::ceil((most - mn_[d]) / pitch_));
    }

    /// The heights at which the rays cross one triangle.
    void cross(const double* A, const double* B, const double* C) {
        // 2*signed area (xy)
        const double det = (B[1] - C[1]) * (A[0] - C[0]) + (C[0] - B[0]) * (A[1] - C[1]);

        if (std::fabs(det) < 1e-18)
            return; // edge-on / degenerate in xy

        const double inv = 1.0 / det;
        int i0;
        int i1;
        int j0;
        int j1;
        range(
            A,
            B,
            C,
            0,
            grid_.nx,
            i0,
            i1
        );
        range(
            A,
            B,
            C,
            1,
            grid_.ny,
            j0,
            j1
        );

        // Sub-voxel jitter breaks exact ties when a column centre lands on a shared triangle edge
        // (e.g. a box face's diagonal): without it the edge is counted by BOTH triangles, doubling
        // the crossing and corrupting the parity fill. The offset is negligible vs a voxel.
        const double JX = 1e-4 * pitch_;
        const double JY = 7e-5 * pitch_;

        for (int i = i0; i <= i1; i++) {
            const double px = mn_[0] + (i + 0.5) * pitch_ + JX;

            for (int j = j0; j <= j1; j++) {
                const double py = mn_[1] + (j + 0.5) * pitch_ + JY;
                const double l1 = ((B[1] - C[1]) * (px - C[0]) + (C[0] - B[0]) * (py - C[1])) * inv;
                const double l2 = ((C[1] - A[1]) * (px - C[0]) + (A[0] - C[0]) * (py - C[1])) * inv;
                const double l3 = 1.0 - l1 - l2;

                if (l1 < -1e-9 || l2 < -1e-9 || l3 < -1e-9)
                    continue; // outside triangle

                column(i, j).push_back(l1 * A[2] + l2 * B[2] + l3 * C[2]);
            }
        }
    }

    /// Inside is between the first and the second crossing, the third and the fourth, ...
    void fill(int i, int j) {
        std::vector<double>& zs = column(i, j);

        if (zs.size() < 2)
            return;

        std::sort(zs.begin(), zs.end());

        for (size_t p = 0; p + 1 < zs.size(); p += 2) {
            const int k0 = std::max(0, (int)std::ceil((zs[p] - mn_[2]) / pitch_ - 0.5));
            const int k1 =
                std::min(grid_.nz - 1, (int)std::floor((zs[p + 1] - mn_[2]) / pitch_ - 0.5));

            for (int k = k0; k <= k1; k++)
                grid_(i, j, k) = 1;
        }
    }

    std::vector<double>& column(int i, int j) {
        return crossings_[(size_t)i * grid_.ny + j];
    }

    Grid& grid_;
    const double* mn_;
    const double pitch_;
    std::vector<std::vector<double>> crossings_; // heights, per column of voxels
};

/// The voxels within `clearance` of the mesh, `pad` more on every side than its own.
inline Grid near_voxels(
    const Grid& own,
    const MeshView& mesh,
    const double corner[3],
    double pitch,
    double clearance,
    double tolerance
) {
    const int pad = clearance_cells(clearance);
    Grid out(own.nx + 2 * pad, own.ny + 2 * pad, own.nz + 2 * pad);

    for (int i = 0; i < own.nx; i++)
        for (int j = 0; j < own.ny; j++)
            for (int k = 0; k < own.nz; k++)
                out(i + pad, j + pad, k + pad) = own(i, j, k);

    mark_surface(
        out,
        mesh,
        corner,
        pitch,
        clearance - tolerance,
        pad
    );

    return out;
}

/// `clearance` in voxels.
inline VoxelizeResult voxelize_mesh(const MeshView& mesh, double pitch, double clearance = 0) {
    VoxelizeResult R;
    R.pitch = pitch;

    if (mesh.n_verts <= 0 || mesh.n_tris <= 0 || pitch <= 0) {
        R.grid = Grid(1, 1, 1);
        return R;
    }

    double mn[3] = {1e300, 1e300, 1e300};
    double mx[3] = {-1e300, -1e300, -1e300};

    for (int v = 0; v < mesh.n_verts; v++)
        for (int d = 0; d < 3; d++) {
            const double c = mesh.verts[v * 3 + d];
            mn[d] = std::min(mn[d], c);
            mx[d] = std::max(mx[d], c);
        }

    // Rhino meshes have single-precision vertices: what that rounds away must not cost a voxel.
    double far = 0;

    for (int d = 0; d < 3; d++)
        far = std::max({far, std::fabs(mn[d]), std::fabs(mx[d])});

    const double tolerance = std::min(0.01, 1e-6 + 4.0 * FLT_EPSILON * far / pitch); // in voxels
    int dim[3];

    for (int d = 0; d < 3; d++) {
        R.origin[d] = mn[d];
        R.extent[d] = (mx[d] - mn[d]) / pitch;
        dim[d] = std::max(1, (int)std::ceil(R.extent[d] - tolerance));
    }

    R.grid = Grid(dim[0], dim[1], dim[2]);
    InsideFill(R.grid, mn, pitch).run(mesh);
    mark_surface(
        R.grid,
        mesh,
        mn,
        pitch,
        -tolerance
    );

    // A flat mesh lies between two layers of voxels and enters none of them.
    if (R.grid.occupied() == 0)
        mark_surface(
            R.grid,
            mesh,
            mn,
            pitch,
            tolerance
        );

    if (clearance > 0)
        R.near = near_voxels(
            R.grid,
            mesh,
            mn,
            pitch,
            clearance,
            tolerance
        );

    return R;
}

} // namespace nsp
#endif // NSP_VOXELIZE_HPP
