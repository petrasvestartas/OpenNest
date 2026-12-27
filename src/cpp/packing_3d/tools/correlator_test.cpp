// Compares spectral/correlator.hpp and spectral/distance.hpp with plain loops on random grids of
// odd and even sizes. Exit code 0 = passed. Built with -DNEST_SPECTRAL_BUILD_CLI=ON.
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <random>

#include "spectral/correlator.hpp"
#include "spectral/distance.hpp"

using namespace nsp;

static int failed = 0;

static void check(bool ok, const char* what, int round) {
    if (ok)
        return;

    std::cout << "FAIL " << what << ", round " << round << "\n";
    failed++;
}

static long long plain(
    const Grid& a,
    const Grid& item,
    int i,
    int j,
    int k
) {
    long long sum = 0;

    for (int u = 0; u < item.nx; u++)
        for (int v = 0; v < item.ny; v++)
            for (int w = 0; w < item.nz; w++)
                sum += (long long)a(i + u, j + v, k + w) * item(u, v, w);

    return sum;
}

static int nearest(
    const Grid& occupied,
    int i,
    int j,
    int k
) {
    int best = occupied.nx + occupied.ny + occupied.nz + 10;

    for (int u = 0; u < occupied.nx; u++)
        for (int v = 0; v < occupied.ny; v++)
            for (int w = 0; w < occupied.nz; w++)
                if (occupied(u, v, w) > 0)
                    best = std::min(best, std::abs(u - i) + std::abs(v - j) + std::abs(w - k));

    return best;
}

int main() {
    std::mt19937 rng(5);
    const auto upto = [&](int n) {
        return 1 + (int)(rng() % n);
    };

    for (int round = 0; round < 60; round++) {
        Grid tray(upto(13), upto(13), upto(13));
        const unsigned filled = rng() % 60; // per cent; 0 = empty tray

        for (int& v : tray.data)
            v = rng() % 100 < filled ? upto(900) : 0;

        Grid phi;
        distance_field(tray, phi);

        Correlator corr(tray.nx, tray.ny, tray.nz);
        corr.set_tray(tray);
        corr.set_phi(phi);

        for (int turn = 0; turn < 3; turn++) { // several items on the same tray
            Grid item(upto(tray.nx), upto(tray.ny), upto(tray.nz));

            for (int& v : item.data)
                v = rng() % 4 > 0;

            Grid collision;
            Grid proximity;
            const bool free_cell = corr.correlate(item, collision, proximity);
            bool found = false;
            bool same = true;

            for (int i = 0; i + item.nx <= tray.nx; i++)
                for (int j = 0; j + item.ny <= tray.ny; j++)
                    for (int k = 0; k + item.nz <= tray.nz; k++) {
                        const long long overlap = plain(
                            tray,
                            item,
                            i,
                            j,
                            k
                        );
                        found |= overlap == 0;
                        same &= collision(i, j, k) == overlap;

                        if (free_cell)
                            same &= proximity(i, j, k) == plain(
                                                              phi,
                                                              item,
                                                              i,
                                                              j,
                                                              k
                                                          );
                    }

            check(same, "correlation", round);
            check(found == free_cell, "free cell", round);
        }

        bool same = true;

        for (int i = 0; i < tray.nx; i++)
            for (int j = 0; j < tray.ny; j++)
                for (int k = 0; k < tray.nz; k++)
                    same &= phi(i, j, k) == nearest(
                                                tray,
                                                i,
                                                j,
                                                k
                                            );

        check(same, "distance field", round);
    }

    std::printf(failed ? "%d failed\n" : "ok\n", failed);

    if (failed)
        return 1;

    return 0;
}
