# 13 · Zero distance and common cut lines

Nest parts without a gap, then turn them into cutting lines with `on_cut_lines`: a line that two parts share is cut only once, and nothing is cut on the edge of the sheet.

The function belongs to the shared core inside `nfp_nest`. What to know before you use it, for example about the kerf: [Cut Lines](../../components/cut_lines.md).

Project: [Download `13_cut_lines.zip`](downloads/13_cut_lines.zip) — Windows `run.bat`, macOS/Linux `./run.command`.

```cpp
// 13 cut lines — nest parts with zero distance, then cut every line that two parts share only once.
#include "capi/nfp_nest_capi.h"
#include "on_core_capi.h"
#include <math.h>
#include <stdio.h>
#include <vector>

int main(void) {
    int    pvc[]  = { 4, 3, 4 };                         // 3 parts
    double pxy[]  = { 0,0, 40,0, 40,20, 0,20,            // 0 rectangle
                      0,0, 40,0, 0,30,                   // 1 triangle
                      0,0, 50,0, 40,20, 10,20 };         // 2 trapezoid
    int    pqty[] = { 6, 4, 4 }, phc[] = { 0, 0, 0 };    // 14 instances
    const int N = 14;
    double sheet[] = { 0,0, 160,0, 160,120, 0,120 };
    int    svc[] = { 4 }, shc[] = { 0 };

    NfpParams p = {0};
    p.placementType = 1; p.rotations = 4; p.populationSize = 10; p.mutationRate = 10;
    p.seed = 1; p.clipperScale = 1e7; p.mode = 1; p.generations = 10; p.useParallel = 1; p.tryAllRotations = 1;
    p.spacing = 0;                                       // the parts touch ...
    p.exactNfp = 1;                                      // ... also along slanted edges

    double tx[N], ty[N], ang[N]; int sid[N], pidx[N]; int n_sheets; double fitness;
    int placed = nfp_nest(3, pvc, pxy, pqty, NULL, phc, NULL, NULL, 1, svc, sheet, shc, NULL, NULL,
                          &p, tx, ty, ang, sid, pidx, &n_sheets, &fitness);
    printf("placed %d/%d\n", placed, N);

    // the placed outlines, and the sheet: lines on its edge need no cut
    std::vector<int> sizes, kinds; std::vector<double> xy;
    int start[] = { 0, 4, 7 };                           // first vertex of every part
    for (int i = 0; i < N; i++) {
        if (sid[i] < 0) continue;
        double c = cos(ang[i] * 3.14159265358979323846 / 180), s = sin(ang[i] * 3.14159265358979323846 / 180);
        for (int k = start[pidx[i]]; k < start[pidx[i]] + pvc[pidx[i]]; k++) {
            xy.push_back(c * pxy[2 * k] - s * pxy[2 * k + 1] + tx[i]);
            xy.push_back(s * pxy[2 * k] + c * pxy[2 * k + 1] + ty[i]);
        }
        sizes.push_back(pvc[pidx[i]]); kinds.push_back(0);   // 0 = closed outline
    }
    xy.insert(xy.end(), sheet, sheet + 8); sizes.push_back(4); kinds.push_back(2);   // 2 = sheet

    // first call: how much room the result needs. tolerance 0 = automatic, order 1 = short way between the lines
    on_cut_report r; int count = (int)sizes.size();
    if (on_cut_lines(count, sizes.data(), xy.data(), kinds.data(), NULL, 0, 1,
                     0, NULL, NULL, NULL, 0, NULL, 0, NULL, &r) <= ON_ERR_INPUT) return 1;
    std::vector<int> n(r.lines + 1), on_sheet(r.lines + 1), source(r.lines + 1), at(r.points + 1), shared(2 * r.shared + 1);
    on_cut_lines(count, sizes.data(), xy.data(), kinds.data(), NULL, 0, 1,
                 r.lines, n.data(), on_sheet.data(), source.data(), r.points, at.data(), r.shared, shared.data(), &r);

    printf("length %.1f instead of %.1f (%.1f on the sheet edge), %d starts instead of %d\n",
           r.length_after, r.length_before, r.sheet_edge, r.lines, r.starts_before);
    for (int k = 0, i = 0; k < r.lines; k++) {
        printf("  line %d:", k);
        for (int e = i + n[k]; i < e; i++) printf(" (%.1f, %.1f)", xy[2 * at[i]], xy[2 * at[i] + 1]);
        printf("\n");
    }
    return 0;
}
```
