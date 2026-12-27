// Packs a few boxes through the C interface and checks the poses: every box inside the container,
// no two overlap. Boxes turned by quarter turns stay upright, so the check is exact.
#include "../nest_spectral_capi.h"
#include <iomanip>
#include <iostream>
#include <vector>
#include <cmath>
#include <algorithm>

static void box_mesh(
    double a,
    double b,
    double c,
    std::vector<double>& V,
    std::vector<int>& T
) {
    V = {0,
        0,
        0,
        a,
        0,
        0,
        a,
        b,
        0,
        0,
        b,
        0,
        0,
        0,
        c,
        a,
        0,
        c,
        a,
        b,
        c,
        0,
        b,
        c};
    T = {0,
        1,
        2,
        0,
        2,
        3,
        4,
        6,
        5,
        4,
        7,
        6,
        0,
        4,
        5,
        0,
        5,
        1,
        3,
        2,
        6,
        3,
        6,
        7,
        0,
        3,
        7,
        0,
        7,
        4,
        1,
        5,
        6,
        1,
        6,
        2};
}

int main() {
    const double CX = 40;
    const double CY = 40;
    const double CZ = 40;
    const double sizes[][3] = {{16, 12, 10}, {10, 10, 20}, {24, 8, 8}, {14, 14, 14}, {8, 8, 8}};
    const int NP = 5;

    std::vector<int> vcount;
    std::vector<int> tcount;
    std::vector<int> quantities;
    std::vector<double> xyz;
    std::vector<int> tris;

    for (int p = 0; p < NP; p++) {
        std::vector<double> V;
        std::vector<int> T;
        box_mesh(
            sizes[p][0],
            sizes[p][1],
            sizes[p][2],
            V,
            T
        );
        vcount.push_back((int)V.size() / 3);
        tcount.push_back((int)T.size() / 3);
        quantities.push_back(2); // two of each
        xyz.insert(xyz.end(), V.begin(), V.end());
        tris.insert(tris.end(), T.begin(), T.end());
    }

    int inst = 0;

    for (int q : quantities)
        inst += q;

    NsParams prm{};
    prm.voxel_resolution = 40;
    prm.num_orientations = 6;
    prm.height_penalty = 1e8;
    prm.sort_by_volume = 1;
    prm.threads = 4;

    std::vector<double> tx(inst);
    std::vector<double> ty(inst);
    std::vector<double> tz(inst);
    std::vector<double> rot(9 * inst);
    std::vector<int> cid(inst);
    std::vector<int> pidx(inst);
    int ncont = 0;
    int used_gpu = 0;

    int placed = nest_spectral(
        NP,
        vcount.data(),
        xyz.data(),
        tcount.data(),
        tris.data(),
        quantities.data(),
        CX,
        CY,
        CZ,
        &prm,
        tx.data(),
        ty.data(),
        tz.data(),
        rot.data(),
        cid.data(),
        pidx.data(),
        &ncont,
        &used_gpu
    );
    std::cout << "nest_spectral: placed " << placed << "/" << inst << " instances, " << ncont
              << " container(s)\n";

    if (placed < 0) {
        std::cout << "ERROR code " << placed << "\n";
        return 1;
    }

    // Per-instance world bbox from transformed corners; check containment + pairwise non-overlap.
    struct Box {
        double lo[3];
        double hi[3];
    };

    std::vector<Box> boxes;
    bool ok = true;
    size_t voff = 0;
    // rebuild per-part vertex offsets
    std::vector<size_t> partVoff(NP);
    {
        size_t o = 0;

        for (int p = 0; p < NP; p++) {
            partVoff[p] = o;
            o += vcount[p];
        }
    }

    for (int i = 0; i < inst; i++) {
        if (cid[i] < 0)
            continue;

        const double* R = &rot[9 * i];
        size_t vo = partVoff[pidx[i]];
        Box b;

        for (int d = 0; d < 3; d++) {
            b.lo[d] = 1e300;
            b.hi[d] = -1e300;
        }

        for (int v = 0; v < vcount[pidx[i]]; v++) {
            double px = xyz[(vo + v) * 3 + 0];
            double py = xyz[(vo + v) * 3 + 1];
            double pz = xyz[(vo + v) * 3 + 2];
            double wx = R[0] * px + R[1] * py + R[2] * pz + tx[i];
            double wy = R[3] * px + R[4] * py + R[5] * pz + ty[i];
            double wz = R[6] * px + R[7] * py + R[8] * pz + tz[i];
            double w[3] = {wx, wy, wz};

            for (int d = 0; d < 3; d++) {
                b.lo[d] = std::min(b.lo[d], w[d]);
                b.hi[d] = std::max(b.hi[d], w[d]);
            }
        }

        const double eps = 1e-6;

        if (b.lo[0] < -eps || b.lo[1] < -eps || b.lo[2] < -eps || b.hi[0] > CX + eps ||
            b.hi[1] > CY + eps || b.hi[2] > CZ + eps) {
            std::cout << "  instance " << i << " OUT OF CONTAINER: [" << std::fixed
                      << std::setprecision(2) << b.lo[0] << "," << std::fixed
                      << std::setprecision(2) << b.lo[1] << "," << std::fixed
                      << std::setprecision(2) << b.lo[2] << "]-[" << std::fixed
                      << std::setprecision(2) << b.hi[0] << "," << std::fixed
                      << std::setprecision(2) << b.hi[1] << "," << std::fixed
                      << std::setprecision(2) << b.hi[2] << "]\n";
            ok = false;
        }

        boxes.push_back(b);
    }

    // pairwise overlap (open-interval; touching faces are fine)
    const double tol = 1e-4;

    for (size_t a = 0; a < boxes.size(); a++)
        for (size_t c = a + 1; c < boxes.size(); c++) {
            const Box& A = boxes[a];
            const Box& B = boxes[c];
            bool ov = true;

            for (int d = 0; d < 3; d++)
                if (A.hi[d] <= B.lo[d] + tol || B.hi[d] <= A.lo[d] + tol)
                    ov = false;

            if (ov) {
                std::cout << "  OVERLAP between placed boxes " << a << " and " << c << "\n";
                ok = false;
            }
        }

    std::cout << "verify: " << (ok ? "OK (all inside container, no overlap)" : "FAILED") << "\n";

    if (ok)
        return 0;

    return 1;
}
