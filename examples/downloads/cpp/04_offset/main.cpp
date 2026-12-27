// 04 offset (clearance) — nest with a GAP between parts, for any engine: grow every PART and shrink
// the SHEET with nfp_offset_polygon, then nest the OFFSET geometry, like the Grasshopper
// Geometry/Sheets components. np_nest has no working spacing parameter, so there this is the only
// way; nfp_nest also takes NfpParams.spacing (between parts) and sheetSpacing (to the sheet edge).
#include "capi/nfp_nest_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>

int main(void) {
    const double CLEARANCE = 4.0; // gap between parts AND from the sheet edge

    double p0[] = {0,
        0,
        30,
        0,
        30,
        12,
        0,
        12}; // two rectangular parts ...
    double p1[] = {0,
        0,
        20,
        0,
        20,
        20,
        0,
        20};
    double sheet[] = {0,
        0,
        120,
        0,
        120,
        120,
        0,
        120}; // ... and one sheet (closed rings)

    // grow each PART by CLEARANCE/2, shrink the SHEET by CLEARANCE/2  ->  neighbours keep CLEARANCE apart
    double g0[64];
    double g1[64];
    double gs[64];
    int n0 = nfp_offset_polygon(
        4,
        p0,
        CLEARANCE * 0.5,
        2.0,
        32,
        g0
    );
    int n1 = nfp_offset_polygon(
        4,
        p1,
        CLEARANCE * 0.5,
        2.0,
        32,
        g1
    );
    int ns = nfp_offset_polygon(
        4,
        sheet,
        -CLEARANCE * 0.5,
        2.0,
        32,
        gs
    );

    // flatten the OFFSET part outlines into nfp_nest's arrays
    int pvc[] = {n0, n1};
    double pxy[128];
    int k = 0;

    for (int i = 0; i < 2 * n0; i++)
        pxy[k++] = g0[i];

    for (int i = 0; i < 2 * n1; i++)
        pxy[k++] = g1[i];

    int pqty[] = {4, 4}; // 4 copies each -> 8 instances
    int svc[] = {ns};

    NfpParams p = {0};
    p.placementType = 1;
    p.rotations = 4;
    p.populationSize = 10;
    p.mutationRate = 10;
    p.seed = 1;
    p.clipperScale = 1e7;
    p.curveTolerance = 0.3;
    p.mode = 1;
    p.generations = 10;
    p.useParallel = 1;

    int part_holes[2] = {0, 0};
    int sheet_holes[1] = {0};
    double tx[8];
    double ty[8];
    double ang[8];
    int sid[8];
    int pidx[8];
    int n_sheets;
    double fitness;
    int placed = nfp_nest(
        2,
        pvc,
        pxy,
        pqty,
        NULL,
        part_holes,
        NULL,
        NULL,
        1,
        svc,
        gs,
        sheet_holes,
        NULL,
        NULL,
        &p,
        tx,
        ty,
        ang,
        sid,
        pidx,
        &n_sheets,
        &fitness
    );

    // The poses fit the OFFSET parts; draw your ORIGINAL parts at (tx,ty,ang) and the CLEARANCE gap
    // shows.
    std::cout << "clearance " << std::fixed << std::setprecision(1) << CLEARANCE << " -> placed "
              << placed << "/8 on " << n_sheets << " sheet(s), fitness " << std::fixed
              << std::setprecision(3) << fitness << "\n";

    for (int i = 0; i < 8; i++)
        std::cout << "  part " << pidx[i] << " -> sheet " << sid[i] << "  (" << std::fixed
                  << std::setprecision(2) << tx[i] << ", " << std::fixed << std::setprecision(2)
                  << ty[i] << ") @ " << std::fixed << std::setprecision(1) << ang[i] << " deg\n";

    return 0;
}
