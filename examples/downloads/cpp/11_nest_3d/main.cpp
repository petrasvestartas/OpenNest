// 11 3D nesting — pack triangle meshes into a box with nest_spectral (the engine behind
// OpenNest3D).
#include "nest_spectral_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>
#include <vector>

// Append an extruded polygon (counter-clockwise outline, fan-triangulated: keep it star-shaped from
// point 0).
static void add_prism(
    const std::vector<double>& xy,
    double height,
    std::vector<int>& vcount,
    std::vector<double>& xyz,
    std::vector<int>& tcount,
    std::vector<int>& tris
) {
    int n = (int)xy.size() / 2;
    int before = (int)tris.size() / 3;

    for (double z : {0.0, height})
        for (int i = 0; i < n; i++) {
            xyz.push_back(xy[2 * i]);
            xyz.push_back(xy[2 * i + 1]);
            xyz.push_back(z);
        }

    auto tri = [&](int a, int b, int c) {
        tris.push_back(a);
        tris.push_back(b);
        tris.push_back(c);
    };

    for (int i = 1; i + 1 < n; i++) {
        tri(0, i + 1, i);
        tri(n, n + i, n + i + 1);
    } // bottom, top

    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        tri(i, j, n + j);
        tri(i, n + j, n + i);
    } // sides

    vcount.push_back(2 * n);
    tcount.push_back((int)tris.size() / 3 - before);
}

int main(void) {
    std::vector<int> vcount;
    std::vector<int> tcount;
    std::vector<int> tris; // indices are local to each part
    std::vector<double> xyz;
    add_prism(
        {0,
            0,
            40,
            0,
            40,
            15,
            15,
            15,
            15,
            40,
            0,
            40},
        20,
        vcount,
        xyz,
        tcount,
        tris
    ); // L block
    add_prism(
        {0,
            0,
            30,
            0,
            0,
            30},
        30,
        vcount,
        xyz,
        tcount,
        tris
    ); // wedge
    add_prism(
        {0,
            0,
            20,
            0,
            20,
            20,
            0,
            20},
        20,
        vcount,
        xyz,
        tcount,
        tris
    ); // cube
    int quantity[] = {6, 6, 8};
    const int n = 20; // 6 + 6 + 8 instances

    NsParams q = {0};
    q.voxel_resolution = 40; // voxels along the longest side: 100 / 40 = 2.5 units each
    q.num_orientations = 24; // 1, 4, 6 or 24 right-angle orientations
    q.height_penalty = 0;    // 0 = default (1e8): fill from the floor up
    q.sort_by_volume = 1;
    q.threads = 2;
    q.clearance = 2; // smallest distance between parts and to the walls

    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> tz(n);
    std::vector<double> rot(9 * n);
    std::vector<int> box(n);
    std::vector<int> part(n);
    int boxes = 0;
    int gpu = 0;
    int placed = nest_spectral(
        3,
        vcount.data(),
        xyz.data(),
        tcount.data(),
        tris.data(),
        quantity,
        100,
        100,
        100,
        &q,
        tx.data(),
        ty.data(),
        tz.data(),
        rot.data(),
        box.data(),
        part.data(),
        &boxes,
        &gpu
    );

    if (placed < 0) {
        std::cout << "error " << placed << "\n";
        return 1;
    }

    std::cout << "placed " << placed << "/" << n << " in a 100 x 100 x 100 box ("
              << (gpu ? "GPU" : "CPU") << ")\n";

    for (int i = 0; i < n; i++) // world point = R * p + t;  box -1 = did not fit
        std::cout << "  part " << part[i] << " -> box " << std::right << std::setw(2) << box[i]
                  << "  t = (" << std::right << std::setw(6) << std::fixed << std::setprecision(1)
                  << tx[i] << ", " << std::right << std::setw(6) << std::fixed
                  << std::setprecision(1) << ty[i] << ", " << std::right << std::setw(6)
                  << std::fixed << std::setprecision(1) << tz[i] << ")\n";

    return 0;
}
