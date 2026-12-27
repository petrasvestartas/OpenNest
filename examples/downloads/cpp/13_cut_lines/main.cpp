// 13 cut lines — nest parts with zero distance, then cut every line that two parts share only once.
#include "capi/nfp_nest_capi.h"
#include "on_core_capi.h"
#include <iomanip>
#include <iostream>
#include <math.h>
#include <stdio.h>
#include <vector>

int main(void) {
    int pvc[] = {4, 3, 4}; // 3 parts
    double pxy[] = {0,
        0,
        40,
        0,
        40,
        20,
        0,
        20, // 0 rectangle
        0,
        0,
        40,
        0,
        0,
        30, // 1 triangle
        0,
        0,
        50,
        0,
        40,
        20,
        10,
        20}; // 2 trapezoid
    int pqty[] = {6, 4, 4};
    int phc[] = {0, 0, 0}; // 14 instances
    const int N = 14;
    double sheet[] = {0,
        0,
        160,
        0,
        160,
        120,
        0,
        120};
    int svc[] = {4};
    int shc[] = {0};

    NfpParams p = {0};
    p.placementType = 1;
    p.rotations = 4;
    p.populationSize = 10;
    p.mutationRate = 10;
    p.seed = 1;
    p.clipperScale = 1e7;
    p.mode = 1;
    p.generations = 10;
    p.useParallel = 1;
    p.tryAllRotations = 1;
    p.spacing = 0;  // the parts touch ...
    p.exactNfp = 1; // ... also along slanted edges

    double tx[N];
    double ty[N];
    double ang[N];
    int sid[N];
    int pidx[N];
    int n_sheets;
    double fitness;
    int placed = nfp_nest(
        3,
        pvc,
        pxy,
        pqty,
        NULL,
        phc,
        NULL,
        NULL,
        1,
        svc,
        sheet,
        shc,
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
    std::cout << "placed " << placed << "/" << N << "\n";

    // the placed outlines, and the sheet: it only tells which lines belong together
    std::vector<int> sizes;
    std::vector<int> kinds;
    std::vector<double> xy;
    int start[] = {0, 4, 7}; // first vertex of every part

    for (int i = 0; i < N; i++) {
        if (sid[i] < 0)
            continue;

        double c = cos(ang[i] * 3.14159265358979323846 / 180);
        double s = sin(ang[i] * 3.14159265358979323846 / 180);

        for (int k = start[pidx[i]]; k < start[pidx[i]] + pvc[pidx[i]]; k++) {
            xy.push_back(c * pxy[2 * k] - s * pxy[2 * k + 1] + tx[i]);
            xy.push_back(s * pxy[2 * k] + c * pxy[2 * k + 1] + ty[i]);
        }

        sizes.push_back(pvc[pidx[i]]);
        kinds.push_back(0); // 0 = closed outline
    }

    xy.insert(xy.end(), sheet, sheet + 8);
    sizes.push_back(4);
    kinds.push_back(3); // 3 = sheet

    // first call: how much room the result needs. tolerance 0 = automatic, order 1 = short way
    // between the lines
    on_cut_report r;
    int count = (int)sizes.size();

    if (on_cut_lines(
            count,
            sizes.data(),
            xy.data(),
            kinds.data(),
            NULL,
            0,
            1,
            0,
            NULL,
            NULL,
            NULL,
            0,
            NULL,
            0,
            NULL,
            &r
        ) <= ON_ERR_INPUT)
        return 1;

    std::vector<int> n(r.lines + 1);
    std::vector<int> on_sheet(r.lines + 1);
    std::vector<int> source(r.lines + 1);
    std::vector<int> at(r.points + 1);
    std::vector<int> shared(2 * r.shared + 1);
    on_cut_lines(
        count,
        sizes.data(),
        xy.data(),
        kinds.data(),
        NULL,
        0,
        1,
        r.lines,
        n.data(),
        on_sheet.data(),
        source.data(),
        r.points,
        at.data(),
        r.shared,
        shared.data(),
        &r
    );

    std::cout << "length " << std::fixed << std::setprecision(1) << r.length_after << " instead of "
              << std::fixed << std::setprecision(1) << r.length_before << ", " << r.lines
              << " starts instead of " << r.starts_before << "\n";

    for (int k = 0, i = 0; k < r.lines; k++) {
        std::cout << "  line " << k << ":";

        for (int e = i + n[k]; i < e; i++)
            std::cout << " (" << std::fixed << std::setprecision(1) << xy[2 * at[i]] << ", "
                      << std::fixed << std::setprecision(1) << xy[2 * at[i] + 1] << ")";

        std::cout << "\n";
    }

    return 0;
}
