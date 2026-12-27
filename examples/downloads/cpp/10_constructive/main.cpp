// 10 constructive — nest onto identical rectangular sheets with the constructive engine
// (nest_constructive). Parts are only allowed the angles you list. The run stops at the time limit
// and may return a partial layout.
#include "nest_constructive.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>

int main(void) {
    const double PI = 3.14159265358979323846;

    // All rings of all parts, one after the other. ring_part says which part a ring belongs to,
    // ring_hole marks holes. A ring with part -1 is a keep-out on every sheet.
    double xy[] = {0,
        0,
        420,
        0,
        420,
        300,
        0,
        300, // ring 0: part 0, frame
        60,
        60,
        360,
        60,
        360,
        240,
        60,
        240, // ring 1: part 0, its hole
        0,
        0,
        360,
        0,
        360,
        110,
        110,
        110,
        110,
        320,
        0,
        320, // ring 2: part 1, L
        0,
        0,
        240,
        0,
        0,
        200, // ring 3: part 2, triangle
        0,
        0,
        110,
        0,
        110,
        70,
        0,
        70, // ring 4: part 3, small rectangle
        0,
        0,
        80,
        0,
        80,
        80,
        0,
        80}; // ring 5: keep-out in the sheet corner
    int ring_start[] = {0,
        4,
        8,
        14,
        17,
        21}; // first point of each ring
    int ring_size[] = {4,
        4,
        6,
        3,
        4,
        4};
    int ring_part[] = {0,
        0,
        1,
        2,
        3,
        -1};
    int ring_hole[] = {0,
        1,
        0,
        0,
        0,
        0};
    int quantity[] = {3,
        5,
        8,
        12}; // 28 copies in total
    int mirror[] = {0,
        0,
        1,
        0}; // only the triangle may be flipped

    // allowed angles (radians): 0/90/180/270 for every part
    double angles[] = {0,
        PI / 2,
        PI,
        3 * PI / 2};
    int angle_start[] = {0,
        0,
        0,
        0};
    int angle_count[] = {4,
        4,
        4,
        4};

    NcParams q = {0};
    q.struct_size = sizeof(NcParams);
    q.max_sheets = 4;
    q.beam_width = 8;
    q.branch_parts = 4;
    q.position_limit = 32;
    q.restarts = 4;
    q.workers = 2;
    q.seed = 100;
    q.rotations = 8;
    q.time_limit = 10; // seconds
    q.scan_step = 1000.0 / 30;
    q.scale = 100000; // the Grasshopper component's values

    NcPlacement out[28];
    NcStats stats = {0};
    stats.struct_size = sizeof(NcStats);
    int rc = nc_solve(
        xy,
        25,
        ring_start,
        ring_size,
        ring_part,
        ring_hole,
        6,
        quantity,
        mirror,
        4,
        angles,
        angle_start,
        angle_count,
        4,
        1000,
        700,
        &q,
        out,
        28,
        &stats
    );

    // 0 = all placed, 1 = valid but partial layout, below 0 = error
    if (rc < 0) {
        std::cout << "error " << rc << ": " << nc_last_error() << "\n";
        return 1;
    }

    std::cout << nc_version() << ": " << (rc == 0 ? "complete" : "partial") << ", placed "
              << stats.placed << "/" << stats.requested << " on " << stats.sheets << " sheet(s) in "
              << std::fixed << std::setprecision(1) << stats.elapsed << " s\n";

    for (const NcPlacement& p : out)
        std::cout << "  part " << p.part << " copy " << std::right << std::setw(2) << p.copy
                  << " -> sheet " << std::right << std::setw(2) << p.sheet << "  (" << std::right
                  << std::setw(7) << std::fixed << std::setprecision(2) << p.tx << ", "
                  << std::right << std::setw(7) << std::fixed << std::setprecision(2) << p.ty
                  << ") @ " << std::right << std::setw(5) << std::fixed << std::setprecision(1)
                  << p.angle * 180 / PI << " deg" << (p.mirrored ? "  mirrored" : "") << "\n";

    return 0;
}
