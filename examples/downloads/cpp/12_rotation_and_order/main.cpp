// 12 rotation and order — a rotation limit for every part, and parts placed in a fixed order.
#include "capi/nfp_nest_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>

int main(void) {
    int pvc[] = {4,
        6,
        3,
        4}; // 4 parts
    double pxy[] = {0,
        0,
        60,
        0,
        60,
        20,
        0,
        20, // 0 plate with a grain direction
        0,
        0,
        50,
        0,
        50,
        20,
        20,
        20,
        20,
        50,
        0,
        50, // 1 corner piece
        0,
        0,
        45,
        0,
        0,
        35, // 2 triangle
        0,
        0,
        80,
        0,
        80,
        45,
        0,
        45}; // 3 large plate
    int pqty[] = {3,
        3,
        3,
        2}; // 11 instances
    int prot[] = {1,
        4,
        0,
        2}; // 1 = never turned, 4 = quarter turns, 2 = half turns,

    // 0 = no own limit: params.rotations decides
    enum {
        N = 11,
        SHEETS = 4
    };

    int svc[SHEETS] = {4,
        4,
        4,
        4};
    int shc[SHEETS] = {0};
    int phc[4] = {0};
    double sxy[SHEETS * 8];

    for (int s = 0; s < SHEETS; s++) {
        double r[] = {0,
            0,
            150,
            0,
            150,
            100,
            0,
            100};

        for (int k = 0; k < 8; k++)
            sxy[8 * s + k] = r[k];
    }

    NfpParams p = {0};
    p.placementType = 1;
    p.rotations = 12;
    p.populationSize = 10;
    p.mutationRate = 10;
    p.spacing = 2;
    p.seed = 1;
    p.clipperScale = 1e7;
    p.curveTolerance = 0.3;
    p.mode = 1;
    p.generations = 10;
    p.useParallel = 1;
    p.tryAllRotations = 1;

    for (int fixed_order = 0; fixed_order < 2; fixed_order++) {
        NfpOptions o = {0};
        o.structSize = sizeof(NfpOptions);
        o.inputOrder = fixed_order; // 1 = place part 0 first, then 1, 2, 3

        double tx[N];
        double ty[N];
        double ang[N];
        int sid[N];
        int pidx[N];
        int n_sheets;
        double fitness;
        int placed = nfp_nest_ex(
            4,
            pvc,
            pxy,
            pqty,
            prot,
            phc,
            NULL,
            NULL,
            SHEETS,
            svc,
            sxy,
            shc,
            NULL,
            NULL,
            &p,
            &o,
            tx,
            ty,
            ang,
            sid,
            pidx,
            &n_sheets,
            &fitness
        );

        std::cout << "input order " << (fixed_order ? "on" : "off") << ": placed " << placed << "/"
                  << N << " on " << n_sheets << " sheet(s)\n";

        for (int i = 0; i < N; i++)
            std::cout << "  part " << pidx[i] << " (limit " << prot[pidx[i]] << ") -> sheet "
                      << sid[i] << "  (" << std::fixed << std::setprecision(2) << tx[i] << ", "
                      << std::fixed << std::setprecision(2) << ty[i] << ") @ " << std::fixed
                      << std::setprecision(1) << ang[i] << " deg\n";
    }

    return 0;
}
