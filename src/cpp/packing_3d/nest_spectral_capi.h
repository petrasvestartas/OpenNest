// C interface of nest_spectral: one function without state. The caller allocates the outputs.
//
// This is the CPU spectral packer - the same method as the MIT/Inkbit "Spectral Packing" paper, ported off CUDA
// to pocketfft.
#ifndef NEST_SPECTRAL_CAPI_H
#define NEST_SPECTRAL_CAPI_H

#if defined(_WIN32) || defined(_WIN64)
  #define NS_EXPORT __declspec(dllexport)
#else
  #define NS_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NsParams {
    int    voxel_resolution;   // voxels along the container's LONGEST axis; sets the global voxel pitch
                               //   (pitch = max(cx,cy,cz)/voxel_resolution). Higher = finer + slower. 0 -> 64.
    int    num_orientations;   // discrete cube orientations tried per part: 1, 4 (z-spins), 6 (per face),
                               //   or 24 (full cube group). Other values fall back to 1.
    double height_penalty;     // weight on (z/Lz)^3 in the placement score: biases parts toward the floor
                               //   (z is the "up" axis). <=0 -> default 1e8.
    int    sort_by_volume;     // 1 = greedy largest-first (default); 0 = input order.
    int    threads;            // FFT worker threads per transform. <=0 -> 1.
    double clearance;          // smallest distance between parts AND to the container walls, in MODEL units.
                               //   <=0 -> parts may touch, but never overlap. The real gap can be up to about one
                               //   voxel larger.
} NsParams;

// Packs meshes into one box of cx x cy x cz with its lowest corner at the origin.
//
// Inputs:
//   part_vertex_counts[part_count]          vertices per part
//   part_xyz[3*sum(part_vertex_counts)]     x,y,z of all parts, one after another
//   part_tri_counts[part_count]             triangles per part
//   part_tris[3*sum(part_tri_counts)]       vertex numbers, from 0 in every part
//   part_quantities[part_count]             copies per part, NULL = 1 each
//
// Outputs, one per copy: all of part 0, then all of part 1, ... A point p of the mesh goes to R * p + (tx, ty, tz).
//   out_tx, out_ty, out_tz    move
//   out_rot[9*instance_count] R, row by row, a rotation by quarter turns
//   out_container_id          0 in the box, -1 no room
//   out_part_index            number of the part
//   out_n_containers          (one value) boxes used, 0 or 1
//   out_used_gpu              (one value, may be NULL) 1 = computed on the graphics card
//
// Returns the number of copies placed, below 0 an error.
NS_EXPORT int nest_spectral(
    int           part_count,
    const int*    part_vertex_counts,
    const double* part_xyz,
    const int*    part_tri_counts,
    const int*    part_tris,
    const int*    part_quantities,
    double        container_x,
    double        container_y,
    double        container_z,
    const NsParams* params,
    double*       out_tx,
    double*       out_ty,
    double*       out_tz,
    double*       out_rot,
    int*          out_container_id,
    int*          out_part_index,
    int*          out_n_containers,
    int*          out_used_gpu);

#ifdef __cplusplus
}
#endif

#endif // NEST_SPECTRAL_CAPI_H
