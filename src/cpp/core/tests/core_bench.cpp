// Time and result checksum of the core functions whose cost grows with the job, at three sizes
// each.
//
//   g++ -std=c++17 -O2 -I.. core_bench.cpp path/to/nfp_nest.so -Wl,-rpath,path/to -o core_bench
//   ./core_bench > new.txt        two builds agree when their last columns are equal
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iomanip>
#include <iostream>
#include <vector>

#include "../on_core_capi.h"

namespace {

constexpr double PI = 3.14159265358979323846;

struct Checksum {
    uint64_t h = 1469598103934665603ull;

    void add(const void* data, size_t bytes) {
        const unsigned char* p = static_cast<const unsigned char*>(data);

        for (size_t i = 0; i < bytes; i++)
            h = (h ^ p[i]) * 1099511628211ull;
    }

    template <class T>
    void add(const std::vector<T>& v) {
        add(v.data(), v.size() * sizeof(T));
    }

    template <class T>
    void value(const T& v) {
        add(&v, sizeof v);
    }
};

// Median of five runs of `work`, each long enough to be measured.
void measure(const char* name, int size, const std::function<void(Checksum&)>& work) {
    using clock = std::chrono::steady_clock;
    Checksum sum;
    work(sum);
    std::vector<double> ms;

    for (int run = 0; run < 5; run++) {
        const std::chrono::steady_clock::time_point start = clock::now();
        double spent = 0;
        int calls = 0;

        do {
            Checksum ignored;
            work(ignored);
            calls++;
            spent = std::chrono::duration<double, std::milli>(clock::now() - start).count();
        } while (spent < 20);

        ms.push_back(spent / calls);
    }

    std::sort(ms.begin(), ms.end());
    std::cout << std::left << std::setw(28) << name << " " << std::right << std::setw(7) << size
              << " " << std::right << std::setw(12) << std::fixed << std::setprecision(4) << ms[2]
              << " ms  " << std::setfill('0') << std::right << std::setw(16) << std::hex
              << static_cast<unsigned long long>(sum.h) << std::setfill(' ') << std::dec << "\n";
    std::fflush(stdout);
}

// A wavy closed curve, concave between its waves.
int wavy(
    void*,
    double t,
    double* x,
    double* y
) {
    const double r = 100 + 12 * std::sin(7 * t) + 3 * std::cos(31 * t);
    *x = 500 + r * std::cos(t);
    *y = 300 + r * std::sin(t);

    return 0;
}

std::vector<double> wavy_ring(int n) {
    std::vector<double> xy(2 * n);

    for (int i = 0; i < n; i++)
        wavy(
            nullptr,
            2 * PI * i / n,
            &xy[2 * i],
            &xy[2 * i + 1]
        );

    return xy;
}

std::vector<double> closed_xyz(const std::vector<double>& xy, double dx, double scale) {
    std::vector<double> xyz;
    const size_t n = xy.size() / 2;

    for (size_t i = 0; i <= n; i++) {
        xyz.push_back(xy[2 * (i % n)] * scale + dx);
        xyz.push_back(xy[2 * (i % n) + 1] * scale);
        xyz.push_back(0);
    }

    return xyz;
}

void curves() {
    for (int n : {32, 256, 2048}) {
        const std::vector<double> ring = wavy_ring(n);
        std::vector<double> seeds;

        for (int i = 0; i <= 64; i++)
            seeds.push_back(2 * PI * i / 64);

        for (int outside : {0, 1})
            measure(outside ? "escape outside" : "escape inside", n, [&](Checksum& sum) {
                int probes = 0;
                sum.value(on_max_escape(
                    n,
                    ring.data(),
                    wavy,
                    nullptr,
                    65,
                    seeds.data(),
                    outside,
                    4,
                    20000,
                    &probes
                ));
                sum.value(probes);
            });

        measure("simplify outline", n, [&](Checksum& sum) {
            std::vector<double> out(8 * n + 1000);
            double offset = 0;
            const int count = on_simplify_outline(
                n,
                ring.data(),
                0.8,
                4 * n + 500,
                out.data(),
                &offset
            );
            out.resize(std::max(0, 2 * count));
            sum.add(out);
            sum.value(offset);
        });
        measure("offset ring, round", n, [&](Checksum& sum) {
            std::vector<double> out(16 * n + 4000);
            const int count = on_offset_ring(
                n,
                ring.data(),
                5,
                0,
                0.02,
                8 * n + 2000,
                out.data()
            );
            out.resize(std::max(0, 2 * count));
            sum.add(out);
        });
        measure("frame keep-outs", n, [&](Checksum& sum) {
            std::vector<double> out(8 * (8 * n + 100));
            std::vector<int> counts(8 * n + 100);
            const int pieces = on_frame_keepouts(
                n,
                ring.data(),
                8 * n + 100,
                counts.data(),
                out.data()
            );
            for (int k = 0; k < pieces; k++)
                sum.add(&out[8 * k], 2 * counts[k] * sizeof(double));
            sum.value(pieces);
        });
        measure("inscribed circle", n, [&](Checksum& sum) {
            const std::vector<double> xyz = closed_xyz(ring, 0, 1);
            const int count = n + 1;
            std::vector<double> out(3);
            on_inscribed_circle(
                1,
                &count,
                xyz.data(),
                1,
                out.data()
            );
            sum.add(out);
        });
    }
}

void solids() {
    for (int n : {100, 1000, 10000}) {
        std::vector<double> xyz;

        for (int i = 0; i < n; i++) { // points on an ellipsoid: all of them are on the hull
            const double z = 1 - 2 * (i + 0.5) / n;
            const double r = std::sqrt(1 - z * z);
            const double a = i * 2.399963229728653;
            xyz.insert(xyz.end(), {30 * r * std::cos(a), 20 * r * std::sin(a), 10 * z});
        }

        const double world[12] = {0,
            0,
            0,
            1,
            0,
            0,
            0,
            1,
            0,
            0,
            0,
            1};

        if (n <= 1000)
            measure("oriented box", n, [&](Checksum& sum) {
                std::vector<double> out(24);
                on_oriented_box(
                    n,
                    xyz.data(),
                    world,
                    1,
                    out.data()
                );
                sum.add(out);
            });

        measure("convex hull 2D", n, [&](Checksum& sum) {
            std::vector<int> order(n + 1);
            order.resize(on_convex_hull(
                n,
                xyz.data(),
                n + 1,
                order.data()
            ));
            sum.add(order);
        });
    }
}

// One nest of `copies` copies in `batches` batches, taken through every step around the collision
// engine.
void jobs() {
    struct Size {
        int batches;
        int groups;
        int copies;
    };

    for (const Size size : {Size{1, 20, 5},
             Size{1, 200, 5},
             Size{1, 2000, 5},
             Size{10, 200, 5},
             Size{100, 2000, 5},
             Size{1000, 2000, 5}}) {
        const std::vector<double> part = closed_xyz(wavy_ring(48), 0, 1);
        const std::vector<double> sheet = closed_xyz(wavy_ring(64), 0, 10);
        const int part_size = 49;
        const int sheet_size = 65;
        char name[64];
        std::snprintf(
            name,
            sizeof name,
            "job, %d batches",
            size.batches
        );
        measure(name, size.groups * size.copies, [&](Checksum& sum) {
            on_nest* job = on_nest_create();
            on_nest_add_sheet(
                job,
                0,
                1,
                &sheet_size,
                sheet.data()
            );
            for (int g = 0; g < size.groups; g++)
                on_nest_add_group(
                    job,
                    g * size.batches / size.groups,
                    1,
                    &part_size,
                    part.data(),
                    size.copies,
                    0,
                    g
                );
            for (int b = 0; b < size.batches; b++) {
                on_flat flat;
                on_nest_flatten(job, b, &flat);
                std::vector<double> tx(flat.part_count);
                std::vector<double> ty(flat.part_count);
                std::vector<double> angle(flat.part_count);
                std::vector<int> on(flat.part_count);
                for (int i = 0; i < flat.part_count; i++) {
                    tx[i] = i;
                    ty[i] = 2 * i;
                    angle[i] = 0.1 * i;
                    if (i % 7)
                        on[i] = 0;
                    else
                        on[i] = -1;
                }
                sum.add(flat.part_xy, 2 * 48 * flat.part_count * sizeof(double));
                on_nest_set_result(
                    job,
                    b,
                    tx.data(),
                    ty.data(),
                    angle.data(),
                    on.data(),
                    1
                );
            }
            on_nest_assemble(job);
            const int n = size.groups * size.copies;
            std::vector<int> group(n);
            std::vector<int> where(n);
            std::vector<on_placement> at(n);
            on_nest_result(
                job,
                n,
                group.data(),
                where.data(),
                at.data()
            );
            sum.add(group);
            sum.add(where);
            sum.add(at);
            on_nest_destroy(job);
        });
    }
}

} // namespace

int main() {
    curves();
    solids();
    jobs();

    return 0;
}
