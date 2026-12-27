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

struct VoxelizeResult {
    Grid grid; // binary occupancy, dims derived from the mesh bbox and pitch
    // clearance > 0: voxels closer to the part than that, with ceil(clearance) more on every side
    Grid near;
    // world coord of voxel (0,0,0)'s min corner (= mesh bbox min)
    double origin[3] = {0, 0, 0};
    double pitch = 1.0; // model units per voxel edge
    // size of the part's bounding box, in voxels
    double extent[3] = {0, 0, 0};
};

// Whole voxels for a clearance, rounded up; what rounding adds to a whole number does not count.
inline int clearance_cells(double voxels) {
    if (voxels > 0)
        return std::max(1, (int)std::ceil(voxels - 1e-6));

    return 0;
}

// Does the triangle enter the open cube with the given centre and half edge? Separating axes: the
// cube's axes, the triangle's normal, and the products of their edges.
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

// Marks every voxel that a triangle enters when the voxel is grown by `grow` on all sides
// (negative: made smaller). Voxel (0,0,0) of the grid lies `pad` voxels before the corner `mn`.
// Lengths in voxels.
inline void mark_surface(
    Grid& g,
    const double* verts,
    int n_verts,
    const int* tris,
    int n_tris,
    const double mn[3],
    double pitch,
    double grow,
    int pad = 0
) {
    const int dim[3] = {g.nx, g.ny, g.nz};

    for (int t = 0; t < n_tris; t++) {
        double p[3][3];
        bool valid = true;

        for (int a = 0; a < 3; a++) {
            const int v = tris[t * 3 + a];

            if (v < 0 || v >= n_verts) {
                valid = false;
                break;
            }

            for (int d = 0; d < 3; d++)
                p[a][d] = (verts[v * 3 + d] - mn[d]) / pitch + pad;
        }

        if (!valid)
            continue;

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

// Voxelize one mesh. `clearance` in voxels. `verts` = n_verts*3 doubles (x,y,z); `tris` = n_tris*3
// int vertex indices.
inline VoxelizeResult voxelize_mesh(
    const double* verts,
    int n_verts,
    const int* tris,
    int n_tris,
    double pitch,
    double clearance = 0
) {
    VoxelizeResult R;
    R.pitch = pitch;

    if (n_verts <= 0 || n_tris <= 0 || pitch <= 0) {
        R.grid = Grid(1, 1, 1);
        return R;
    }

    double mn[3] = {1e300, 1e300, 1e300};
    double mx[3] = {-1e300, -1e300, -1e300};

    for (int v = 0; v < n_verts; v++)
        for (int d = 0; d < 3; d++) {
            double c = verts[v * 3 + d];
            mn[d] = std::min(mn[d], c);
            mx[d] = std::max(mx[d], c);
        }

    for (int d = 0; d < 3; d++)
        R.origin[d] = mn[d];

    // Rhino meshes have single-precision vertices: what that rounds away must not cost a voxel.
    double far = 0;

    for (int d = 0; d < 3; d++)
        far = std::max({far, std::fabs(mn[d]), std::fabs(mx[d])});

    const double tolerance = std::min(0.01, 1e-6 + 4.0 * FLT_EPSILON * far / pitch); // in voxels

    int dim[3];

    for (int d = 0; d < 3; d++) {
        R.extent[d] = (mx[d] - mn[d]) / pitch;
        dim[d] = std::max(1, (int)std::ceil(R.extent[d] - tolerance));
    }

    const int nx = dim[0];
    const int ny = dim[1];
    const int nz = dim[2];
    R.grid = Grid(nx, ny, nz);

    // z-crossings per (i,j) column
    std::vector<std::vector<double>> col((size_t)nx * ny);

    for (int t = 0; t < n_tris; t++) {
        const int ia = tris[t * 3 + 0];
        const int ib = tris[t * 3 + 1];
        const int ic = tris[t * 3 + 2];

        if (ia < 0 || ib < 0 || ic < 0 || ia >= n_verts || ib >= n_verts || ic >= n_verts)
            continue;

        const double Ax = verts[ia * 3];
        const double Ay = verts[ia * 3 + 1];
        const double Az = verts[ia * 3 + 2];
        const double Bx = verts[ib * 3];
        const double By = verts[ib * 3 + 1];
        const double Bz = verts[ib * 3 + 2];
        const double Cx = verts[ic * 3];
        const double Cy = verts[ic * 3 + 1];
        const double Cz = verts[ic * 3 + 2];

        const double det = (By - Cy) * (Ax - Cx) + (Cx - Bx) * (Ay - Cy); // 2*signed area (xy)

        if (std::fabs(det) < 1e-18)
            continue; // edge-on / degenerate in xy

        const double inv = 1.0 / det;

        double tminx = std::min({Ax, Bx, Cx});
        double tmaxx = std::max({Ax, Bx, Cx});
        double tminy = std::min({Ay, By, Cy});
        double tmaxy = std::max({Ay, By, Cy});
        int i0 = std::max(0, (int)std::floor((tminx - mn[0]) / pitch));
        int i1 = std::min(nx - 1, (int)std::ceil((tmaxx - mn[0]) / pitch));
        int j0 = std::max(0, (int)std::floor((tminy - mn[1]) / pitch));
        int j1 = std::min(ny - 1, (int)std::ceil((tmaxy - mn[1]) / pitch));

        // Sub-voxel jitter breaks exact ties when a column centre lands on a shared triangle edge
        // (e.g. a box face's diagonal): without it the edge is counted by BOTH triangles, doubling
        // the crossing and corrupting the parity fill. The offset is negligible vs a voxel.
        const double JX = 1e-4 * pitch;
        const double JY = 7e-5 * pitch;

        for (int i = i0; i <= i1; i++) {
            const double px = mn[0] + (i + 0.5) * pitch + JX;

            for (int j = j0; j <= j1; j++) {
                const double py = mn[1] + (j + 0.5) * pitch + JY;
                const double l1 = ((By - Cy) * (px - Cx) + (Cx - Bx) * (py - Cy)) * inv;
                const double l2 = ((Cy - Ay) * (px - Cx) + (Ax - Cx) * (py - Cy)) * inv;
                const double l3 = 1.0 - l1 - l2;

                if (l1 < -1e-9 || l2 < -1e-9 || l3 < -1e-9)
                    continue; // outside triangle

                col[(size_t)i * ny + j].push_back(l1 * Az + l2 * Bz + l3 * Cz);
            }
        }
    }

    for (int i = 0; i < nx; i++)
        for (int j = 0; j < ny; j++) {
            std::vector<double>& zs = col[(size_t)i * ny + j];

            if (zs.size() < 2)
                continue;

            std::sort(zs.begin(), zs.end());

            for (size_t p = 0; p + 1 < zs.size(); p += 2) { // parity: fill between pairs
                const double z0 = zs[p];
                const double z1 = zs[p + 1];
                int k0 = std::max(0, (int)std::ceil((z0 - mn[2]) / pitch - 0.5));
                int k1 = std::min(nz - 1, (int)std::floor((z1 - mn[2]) / pitch - 0.5));

                for (int k = k0; k <= k1; k++)
                    R.grid(i, j, k) = 1;
            }
        }

    mark_surface(
        R.grid,
        verts,
        n_verts,
        tris,
        n_tris,
        mn,
        pitch,
        -tolerance
    );

    // A flat mesh lies between two layers of voxels and enters none of them.
    if (R.grid.occupied() == 0)
        mark_surface(
            R.grid,
            verts,
            n_verts,
            tris,
            n_tris,
            mn,
            pitch,
            tolerance
        );

    if (clearance > 0) {
        const int pad = clearance_cells(clearance);
        R.near = Grid(nx + 2 * pad, ny + 2 * pad, nz + 2 * pad);

        for (int i = 0; i < nx; i++)
            for (int j = 0; j < ny; j++)
                for (int k = 0; k < nz; k++)
                    R.near(i + pad, j + pad, k + pad) = R.grid(i, j, k);

        mark_surface(
            R.near,
            verts,
            n_verts,
            tris,
            n_tris,
            mn,
            pitch,
            clearance - tolerance,
            pad
        );
    }

    return R;
}

} // namespace nsp
#endif // NSP_VOXELIZE_HPP
