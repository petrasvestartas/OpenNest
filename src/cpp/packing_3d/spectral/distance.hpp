// Distance of every voxel to the nearest occupied one, counted in steps along the axes: a sweep
// there and back along x, y and z. CPU port of psacking's calculate_distance. Items at small
// distances lie close to what is there.
#ifndef NSP_DISTANCE_HPP
#define NSP_DISTANCE_HPP

#include "grid.hpp"

namespace nsp {

/// Distance from every voxel to the nearest filled one.
inline void distance_field(const Grid& occ, Grid& dist) {
    const int N = occ.nx;
    const int M = occ.ny;
    const int L = occ.nz;
    const int BIG = N + M + L + 10;
    dist.resize(N, M, L);

    for (size_t i = 0; i < occ.size(); i++)
        dist.data[i] = (occ.data[i] > 0) ? 0 : BIG;

    // The x and y sweeps go plane by plane and row by row, so memory is read in order.
    const auto closer = [](int* to, const int* from, size_t count) {
        for (size_t n = 0; n < count; n++)
            to[n] = std::min(to[n], from[n] + 1);
    };
    const size_t row = L;
    const size_t plane = (size_t)M * L;
    int* d = dist.data.data();

    // sweep along x
    for (int i = 1; i < N; i++)
        closer(d + i * plane, d + (i - 1) * plane, plane);

    for (int i = N - 2; i >= 0; i--)
        closer(d + i * plane, d + (i + 1) * plane, plane);

    // sweep along y
    for (int i = 0; i < N; i++) {
        int* p = d + i * plane;

        for (int j = 1; j < M; j++)
            closer(p + j * row, p + (j - 1) * row, row);

        for (int j = M - 2; j >= 0; j--)
            closer(p + j * row, p + (j + 1) * row, row);
    }

    // sweep along z
    for (int i = 0; i < N; i++)
        for (int j = 0; j < M; j++) {
            for (int k = 1; k < L; k++)
                dist(i, j, k) = std::min(dist(i, j, k), dist(i, j, k - 1) + 1);

            for (int k = L - 2; k >= 0; k--)
                dist(i, j, k) = std::min(dist(i, j, k), dist(i, j, k + 1) + 1);
        }
}

} // namespace nsp
#endif // NSP_DISTANCE_HPP
