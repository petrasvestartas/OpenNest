// 02 nfp — nest parts into a sheet with the NFP + genetic-algorithm engine.
#include "capi/nfp_nest_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>

int main(void) {
    int pvc[] = {4,
        4,
        4,
        3}; // 4 parts
    double pxy[] = {0,
        0,
        30,
        0,
        30,
        12,
        0,
        12,
        0,
        0,
        20,
        0,
        20,
        20,
        0,
        20,
        0,
        0,
        40,
        0,
        40,
        8,
        0,
        8,
        0,
        0,
        24,
        0,
        0,
        24};
    int pqty[] = {3,
        3,
        3,
        3}; // 3 copies each -> 12 instances
    int svc[] = {4};
    double sxy[] = {0,
        0,
        150,
        0,
        150,
        150,
        0,
        150};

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

    int part_holes[4] = {0,
        0,
        0,
        0};                   // no part holes
    int sheet_holes[1] = {0}; // no sheet holes
    double tx[12];
    double ty[12];
    double ang[12];
    int sid[12];
    int pidx[12];
    int n_sheets;
    double fitness;
    int placed = nfp_nest(
        4,
        pvc,
        pxy,
        pqty,
        NULL,
        part_holes,
        NULL,
        NULL,
        1,
        svc,
        sxy,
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

    std::cout << "placed " << placed << "/12 on " << n_sheets << " sheet(s), fitness " << std::fixed
              << std::setprecision(3) << fitness << "\n";

    for (int i = 0; i < 12; i++)
        std::cout << "  part " << pidx[i] << " -> sheet " << sid[i] << "  (" << std::fixed
                  << std::setprecision(2) << tx[i] << ", " << std::fixed << std::setprecision(2)
                  << ty[i] << ") @ " << std::fixed << std::setprecision(1) << ang[i] << " deg\n";

    return 0;
}
