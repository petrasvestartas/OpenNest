// nest_spectral C ABI implementation. Voxelize every part at a shared pitch, greedily spectral-pack
// into the container, then map each placement (voxel position + cube orientation) back to a world
// pose.
#include "nest_spectral_capi.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "spectral/grid.hpp"
#include "spectral/voxelize.hpp"
#include "spectral/packer.hpp"

using namespace nsp;

/// The parameters with their defaults.
struct Settings {
    int resolution = 64;
    int orientations = 1;
    double height_penalty = 1e8;
    bool sort_by_volume = true;
    size_t threads = 1;
    double clearance = 0.0;

    explicit Settings(const NsParams* given) {
        if (!given)
            return;

        if (given->voxel_resolution > 0)
            resolution = given->voxel_resolution;

        const int n = given->num_orientations;

        if (n == 4 || n == 6 || n == 24)
            orientations = n;

        if (given->height_penalty > 0)
            height_penalty = given->height_penalty;

        sort_by_volume = given->sort_by_volume != 0;

        if (given->threads > 0)
            threads = (size_t)given->threads;

        clearance = std::max(0.0, given->clearance);
    }
};

/// Where the voxels of a part lie in the model.
struct PartFrame {
    double origin[3]; // corner of its bounding box
    int crop[3];      // empty voxels cut off in front
};

/// Where a placed part ends up in the model: turned by rot9, then moved by t. The voxelization,
/// crop, rotation and placement compose to one rigid transform world = R*p + t with t = pc - R*oc,
/// where oc and pc are the middle of the part's first voxel before and after.
static void placement_pose(
    const ItemPlacement& place,
    const PartFrame& frame,
    double pitch,
    double t[3],
    double* rot9
) {
    const Mat3& R = place.R;
    double oc[3];

    for (int d = 0; d < 3; d++)
        oc[d] = frame.origin[d] + (frame.crop[d] + 0.5) * pitch;

    for (int d = 0; d < 3; d++) {
        const double pc = (place.pos[d] - place.rotmin[d] + 0.5) * pitch;
        t[d] = pc - (R[3 * d] * oc[0] + R[3 * d + 1] * oc[1] + R[3 * d + 2] * oc[2]);
    }

    for (int i = 0; i < 9; i++)
        rot9[i] = (double)R[i];
}

/// Every part as voxels.
struct VoxelParts {
    std::vector<Grid> grids;
    std::vector<PartFrame> frames;

    /// Also gives `sp` the true size of every part and the voxels to keep free around it.
    void add(
        const MeshView& mesh,
        double pitch,
        double clearance,
        SpectralParams& sp
    ) {
        const VoxelizeResult voxels = voxelize_mesh(mesh, pitch, clearance / pitch);
        PartFrame frame;
        Grid grid = make_tight(voxels.grid, frame.crop);

        if (sp.clearance_voxels > 0)
            sp.keep_free.push_back(window(
                voxels.near,
                frame.crop,
                grid.nx + 2 * sp.clearance_voxels,
                grid.ny + 2 * sp.clearance_voxels,
                grid.nz + 2 * sp.clearance_voxels
            ));

        std::array<double, 3> extent;

        for (int d = 0; d < 3; d++) {
            frame.origin[d] = voxels.origin[d];
            extent[d] = voxels.extent[d] - frame.crop[d];
        }

        sp.extents.push_back(extent);
        grids.push_back(std::move(grid));
        frames.push_back(frame);
    }
};

/// The part of every copy, in the order of the host's arrays.
static std::vector<int> part_of_copies(int part_count, const int* quantities) {
    std::vector<int> out;

    for (int p = 0; p < part_count; p++) {
        int copies = 1;

        if (quantities)
            copies = std::max(0, quantities[p]);

        out.insert(out.end(), copies, p);
    }

    return out;
}

NS_EXPORT int nest_spectral(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xyz,
    const int* part_tri_counts,
    const int* part_tris,
    const int* part_quantities,
    double container_x,
    double container_y,
    double container_z,
    const NsParams* params,
    double* out_tx,
    double* out_ty,
    double* out_tz,
    double* out_rot,
    int* out_container_id,
    int* out_part_index,
    int* out_n_containers,
    int* out_used_gpu
) {
    if (out_n_containers)
        *out_n_containers = 0;

    if (out_used_gpu)
        *out_used_gpu = 0;

    if (part_count <= 0 || !part_vertex_counts || !part_xyz || !part_tri_counts || !part_tris)
        return -1;

    if (container_x <= 0 || container_y <= 0 || container_z <= 0)
        return -2;

    const Settings settings(params);
    const double pitch =
        std::max({container_x, container_y, container_z}) / (double)settings.resolution;

    if (!(pitch > 0))
        return -3;

    const double clearance = settings.clearance;
    SpectralParams sp;
    sp.num_orientations = settings.orientations;
    sp.height_penalty = settings.height_penalty;
    sp.sort_by_volume = settings.sort_by_volume;
    sp.nthreads = settings.threads;
    sp.clearance_voxels = clearance_cells(clearance / pitch);
    sp.reach = {(container_x - clearance) / pitch, (container_y - clearance) / pitch,
        (container_z - clearance) / pitch};
    VoxelParts parts;

    for (int p = 0; p < part_count; p++) {
        const MeshView mesh{part_xyz,
            part_vertex_counts[p],
            part_tris,
            part_tri_counts[p]};
        parts.add(
            mesh,
            pitch,
            clearance,
            sp
        );
        part_xyz += 3 * (size_t)mesh.n_verts;
        part_tris += 3 * (size_t)mesh.n_tris;
    }

    const std::vector<int> copies = part_of_copies(part_count, part_quantities);

    if (copies.empty())
        return 0;

    // Whole voxels that cover the container; where it ends inside the last one, the packer checks
    // the true sizes. What rounding adds to a whole number does not count.
    const auto whole = [&](double length) {
        return std::max(1, (int)std::ceil(length / pitch - 1e-6));
    };
    Grid tray;
    bool used_gpu = false;
    const std::vector<ItemPlacement> places = pack(
        parts.grids,
        copies,
        whole(container_x),
        whole(container_y),
        whole(container_z),
        sp,
        tray,
        &used_gpu
    );

    if (out_used_gpu)
        *out_used_gpu = used_gpu ? 1 : 0;

    int placed = 0;

    for (size_t i = 0; i < copies.size(); i++) {
        double t[3] = {0, 0, 0};
        double* rot9 = out_rot + 9 * i;

        for (int d = 0; d < 9; d++)
            rot9[d] = (d % 4 == 0) ? 1.0 : 0.0; // identity

        if (places[i].placed) {
            placement_pose(
                places[i],
                parts.frames[copies[i]],
                pitch,
                t,
                rot9
            );
            placed++;
        }

        out_tx[i] = t[0];
        out_ty[i] = t[1];
        out_tz[i] = t[2];
        out_container_id[i] = places[i].placed ? 0 : -1;

        if (out_part_index)
            out_part_index[i] = copies[i];
    }

    if (out_n_containers)
        *out_n_containers = (placed > 0) ? 1 : 0;

    return placed;
}
