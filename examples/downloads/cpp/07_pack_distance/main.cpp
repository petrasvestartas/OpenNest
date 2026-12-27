// 07 pack distance — lay parts out in a grid: wrap to a new row at a max width.
#include "capi/nfp_nest_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>

int main(void) {
    int pvc[] = {4, 4, 3};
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
        24,
        0,
        0,
        24};
    int pqty[] = {4, 4, 4}; // 12 instances

    double tx[12];
    double ty[12];
    double ang[12];
    int sid[12];
    int n = nfp_pack(
        3,
        pvc,
        pxy,
        pqty,
        /*columns*/ 0,
        /*gap_x*/ 2.0,
        /*gap_y*/ 2.0,
        /*max_width*/ 120.0, // distance mode
        tx,
        ty,
        ang,
        sid
    );

    std::cout << "packed " << n << " instances (wrap at x=120)\n";

    for (int i = 0; i < n; i++)
        std::cout << "  (" << std::fixed << std::setprecision(1) << tx[i] << ", " << std::fixed
                  << std::setprecision(1) << ty[i] << ")\n";

    return 0;
}
