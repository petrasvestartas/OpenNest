#include "nest_constructive.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x))                                                         \
            throw std::runtime_error(std::string("check failed: ") + #x); \
    } while (0)

int main() {
    try {
        static_assert(sizeof(NcParams) == 64);
        static_assert(sizeof(NcPlacement) == 40);
        static_assert(sizeof(NcStats) == 48);
        NcParams p{sizeof(NcParams),
            2,
            2,
            2,
            6,
            2,
            1,
            17,
            4,
            0,
            0,
            2,
            100000};
        NcStats stats{};
        stats.struct_size = sizeof(stats);
        double xy[] = {-3,
            -5,
            7,
            -5,
            7,
            5,
            -3,
            5};
        int start = 0;
        int size = 4;
        int part = 0;
        int hole = 0;
        int qty = 2;
        int mirror = 0;
        NcPlacement output[2];
        auto call = [&](int cap = 2) {
            stats.struct_size = sizeof(stats);
            return nc_solve(
                xy,
                4,
                &start,
                &size,
                &part,
                &hole,
                1,
                &qty,
                &mirror,
                1,
                nullptr,
                nullptr,
                nullptr,
                0,
                20,
                10,
                &p,
                output,
                cap,
                &stats
            );
        };
        CHECK(call() == 0);
        CHECK(stats.placed == 2);
        CHECK(stats.sheets == 1);
        CHECK(output[0].sheet == 0 && output[1].sheet == 0);
        CHECK(output[0].copy != output[1].copy);
        const NcPlacement first0 = output[0];
        const NcPlacement first1 = output[1];
        CHECK(call() == 0);
        CHECK(
            first0.tx == output[0].tx && first0.ty == output[0].ty &&
            first0.angle == output[0].angle
        );
        CHECK(
            first1.tx == output[1].tx && first1.ty == output[1].ty &&
            first1.angle == output[1].angle
        );
        CHECK(call(1) == -2);
        // Packing axis 2048 or 4096 (not both), layout search 8192, aligned rotations 16384,
        // one-sided proxies 32768, large parts first 65536 (ignored without 8192).
        p.flags = 2048 | 4096;
        CHECK(call() == -1);
        p.flags = 131072 | 262144;
        CHECK(call() == -1);
        p.flags = 1048576;
        CHECK(call() == -1);

        for (int flag : {2048,
                 4096,
                 8192,
                 16384,
                 32768,
                 65536,
                 8192 | 2048 | 512,
                 8192 | 16384 | 32768 | 512,
                 8192 | 65536,
                 8192 | 16384 | 65536 | 512,
                 131072,
                 262144,
                 8192 | 16384 | 32768 | 262144}) {
            p.flags = flag;
            CHECK(call() == 0);
            CHECK(stats.placed == 2);
        }

        p.flags = 0;
        p.struct_size = 1;
        CHECK(call() == -1);
        p.struct_size = sizeof(p);
        xy[0] = std::numeric_limits<double>::quiet_NaN();
        CHECK(call() == -1);
        xy[0] = -3;
        size = 2;
        CHECK(call() == -1);
        size = 4;
        qty = -1;
        CHECK(call() == -1);
        qty = 2;
        p.time_limit = -1;
        CHECK(call() == -1);
        p.time_limit = 0;
        p.scan_step = 0;
        CHECK(call() == -1);
        p.scan_step = 2;
        part = 2;
        CHECK(call() == -1);
        part = 0;
        mirror = 7;
        CHECK(call() == -1);
        mirror = 0;

        // Every documented option flag solves this job; reserved and unknown bits are rejected.
        for (int flag : {1,
                 2,
                 16,
                 64,
                 256,
                 512,
                 1024,
                 16 | 64 | 256 | 512 | 1024}) {
            p.flags = flag;
            CHECK(call() == 0);
            CHECK(stats.placed == 2);
        }

        for (int flag : {4,
                 8,
                 32,
                 128,
                 1048576}) {
            p.flags = flag;
            CHECK(call() == -1);
        }

        p.flags = 0;
        // nc_poll: nothing without a solve, the running layout in the output's order, and a cancel
        // that ends the solve.
        NcPlacement seen[2];
        NcStats now{};
        CHECK(nc_poll(seen, 2, &now) == 0);
        p.flags = 8192;
        p.time_limit = 20;
        int code = -9;
        std::thread solve([&] {
            code = call();
        });
        const std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();
        const auto waited = [&] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        };
        int shown = 0;

        while (shown != 2 && waited() < 15) {
            shown = nc_poll(seen, 2, &now);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }

        const int small = nc_poll(seen, 1, nullptr);
        nc_cancel();
        solve.join();
        CHECK(shown == 2);
        CHECK(small == -2);
        CHECK(code == 0 && waited() < 15);
        CHECK(now.placed == 2 && now.requested == 2 && now.sheets == 1 && now.elapsed >= 0);

        for (int k = 0; k < 2; ++k)
            CHECK(seen[k].part == 0 && seen[k].copy == k && seen[k].sheet == 0);

        CHECK(nc_poll(seen, 2, &now) == 0);
        p.flags = 0;
        p.time_limit = 0;
        // Going on from a layout: it stays when nothing better is found, and input that it does not
        // belong to is refused.
        p.flags = 8192 | 524288;
        p.time_limit = 0.2;
        output[0] = {0,
            0,
            0,
            0,
            3,
            5,
            0};
        output[1] = {0,
            1,
            1,
            0,
            3,
            5,
            0};
        CHECK(call() == 0);
        CHECK(stats.iterations == 0 && stats.placed == 2 && stats.sheets == 1);
        output[0].part = 3;
        output[1].part = 3;
        CHECK(call() == -1);
        p.flags = 0;
        p.time_limit = 0;

        // A stock keep-out smaller than the grid (1e-5 here) is left out; one that has area keeps
        // the second part off the sheet.
        for (double side : {1e-7, 4.0}) {
            double all[16] = {-3,
                -5,
                7,
                -5,
                7,
                5,
                -3,
                5,
                15,
                4,
                15 + side,
                4,
                15 + side,
                4 + side,
                15,
                4 + side};
            int starts[] = {0, 4};
            int sizes[] = {4, 4};
            int owners[] = {0, -1};
            int holes[] = {0, 0};
            stats.struct_size = sizeof(stats);
            CHECK(
                nc_solve(
                    all,
                    8,
                    starts,
                    sizes,
                    owners,
                    holes,
                    2,
                    &qty,
                    &mirror,
                    1,
                    nullptr,
                    nullptr,
                    nullptr,
                    0,
                    20,
                    10,
                    &p,
                    output,
                    2,
                    &stats
                ) == 0
            );
            CHECK(stats.placed == 2 && stats.sheets == (side < 1 ? 1 : 2));
        }

        qty = 0;
        CHECK(call() == 0);
        CHECK(stats.placed == 0 && stats.requested == 0);
        CHECK(std::string(nc_version()).find("Constructive") != std::string::npos);
        std::cout << "C API validation, quantity, deterministic solve and ABI checks passed\n";

        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "; native: " << nc_last_error() << "\n";
        return 1;
    }
}
