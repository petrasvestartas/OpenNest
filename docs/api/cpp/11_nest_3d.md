# 11 · 3D nesting

Pack triangle meshes into a box with the 3D engine `nest_spectral` (voxel grid, 24 orientations, clearance).

The Grasshopper version is [OpenNest3D](../../components/opennest3d.md).

Project: [Download `11_nest_3d.zip`](downloads/11_nest_3d.zip) — Windows `run.bat`, macOS/Linux `./run.command`.

```cpp
// 11 3D nesting — pack triangle meshes into a box with nest_spectral (the engine behind OpenNest3D).
#include "nest_spectral_capi.h"
#include <stdio.h>
#include <vector>

// Append an extruded polygon (counter-clockwise outline, fan-triangulated: keep it star-shaped from point 0).
static void add_prism(const std::vector<double>& xy, double height,
                      std::vector<int>& vcount, std::vector<double>& xyz, std::vector<int>& tcount, std::vector<int>& tris) {
    int n = (int)xy.size() / 2, before = (int)tris.size() / 3;
    for (double z : {0.0, height})
        for (int i = 0; i < n; i++) { xyz.push_back(xy[2 * i]); xyz.push_back(xy[2 * i + 1]); xyz.push_back(z); }
    auto tri = [&](int a, int b, int c) { tris.push_back(a); tris.push_back(b); tris.push_back(c); };
    for (int i = 1; i + 1 < n; i++) { tri(0, i + 1, i); tri(n, n + i, n + i + 1); }            // bottom, top
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; tri(i, j, n + j); tri(i, n + j, n + i); } // sides
    vcount.push_back(2 * n);
    tcount.push_back((int)tris.size() / 3 - before);
}

int main(void) {
    std::vector<int> vcount, tcount, tris;          // indices are local to each part
    std::vector<double> xyz;
    add_prism({0,0, 40,0, 40,15, 15,15, 15,40, 0,40}, 20, vcount, xyz, tcount, tris);   // L block
    add_prism({0,0, 30,0, 0,30}, 30, vcount, xyz, tcount, tris);                        // wedge
    add_prism({0,0, 20,0, 20,20, 0,20}, 20, vcount, xyz, tcount, tris);                 // cube
    int quantity[] = { 6, 6, 8 };
    const int n = 20;                               // 6 + 6 + 8 instances

    NsParams q = {0};
    q.voxel_resolution = 40;                        // voxels along the longest side: 100 / 40 = 2.5 units each
    q.num_orientations = 24;                        // 1, 4, 6 or 24 right-angle orientations
    q.height_penalty = 0;                           // 0 = default (1e8): fill from the floor up
    q.sort_by_volume = 1; q.threads = 2;
    q.clearance = 2;                                // gap between parts and to the walls, rounded up to voxels

    std::vector<double> tx(n), ty(n), tz(n), rot(9 * n);
    std::vector<int> box(n), part(n);
    int boxes = 0, gpu = 0;
    int placed = nest_spectral(3, vcount.data(), xyz.data(), tcount.data(), tris.data(), quantity,
                               100, 100, 100, &q, tx.data(), ty.data(), tz.data(), rot.data(),
                               box.data(), part.data(), &boxes, &gpu);
    if (placed < 0) { printf("error %d\n", placed); return 1; }

    printf("placed %d/%d in a 100 x 100 x 100 box (%s)\n", placed, n, gpu ? "GPU" : "CPU");
    for (int i = 0; i < n; i++)                     // world point = R * p + t;  box -1 = did not fit
        printf("  part %d -> box %2d  t = (%6.1f, %6.1f, %6.1f)\n", part[i], box[i], tx[i], ty[i], tz[i]);
    return 0;
}
```
