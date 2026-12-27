# Timber plates

An arch and a folding: the plates laid flat, nested, and back in their places.

<figure class="shot pair" markdown>
[![Drawing: an arch of timber plates, 16 of them black](../img/timber_arch_model.webp)](../img/timber_arch_model.webp){ target=_blank }
[![The nest that the example writes: 16 plates on two sheets](../img/timber_arch_nest.webp)](../img/timber_arch_nest.webp){ target=_blank }
[![The nest that the example writes: 20 plates of the folding on two sheets](../img/timber_folding_nest.webp)](../img/timber_folding_nest.webp){ target=_blank }
</figure>

The edges are slanted by up to 58 degrees. Cut upright along the outline they are too large; a tool that leans needs more spacing.

Research: IBOIS, EPFL ([Annen](https://www.epfl.ch/labs/ibois/techtransfers/ongoing-projects/annen-head-office/)).

[Download `17_timber_plates.zip`](downloads/17_timber_plates.zip): Windows `run.bat`, macOS and Linux `./run.command`.

```cpp
// 17 timber plates — an arch and a folding: from the 3D plates to nested sheets and back into the
// model. Plates: annen.txt, folding.txt. Research: IBOIS, EPFL
#include "capi/nfp_nest_capi.h"
#include "nest_physics_capi.h"
#include "on_core_capi.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using Vec = std::array<double, 3>;
using Ring = std::vector<Vec>;

struct Plate {
    int number;
    double thickness;
    std::vector<Ring> low;
    std::vector<Ring> high;
}; // point i of low belongs to point i of high

static Vec cross(const Vec& a, const Vec& b, const Vec& c) { // of the corner a b c
    const Vec u{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const Vec v{c[0] - a[0], c[1] - a[1], c[2] - a[2]};

    return {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
}

static Vec area(const Ring& r) { // direction and twice the size
    Vec n{};

    for (size_t i = 1; i + 1 < r.size(); i++) {
        const Vec c = cross(r[0], r[i], r[i + 1]);

        for (int k = 0; k < 3; k++)
            n[k] += c[k];
    }

    return n;
}

static double dot(const Vec& a, const Vec& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static int nest(
    const std::string& name,
    double width,
    double height,
    double gap
) {
    // 1. the plates in the model
    std::vector<Plate> plates;
    std::ifstream file(name + ".txt");

    for (std::string line, word; std::getline(file, line);) {
        std::istringstream in(line);

        if (line.empty() || line[0] == '#')
            continue;

        in >> word;
        int n = 0;

        if (word == "plate") {
            Plate p;
            in >> p.number >> p.thickness;
            plates.push_back(p);
        } else if (word == "ring") {
            in >> n;
            Ring low(n);
            Ring high(n);

            for (int i = 0; i < n; i++)
                for (Ring* r : {&low, &high})
                    for (double& v : (*r)[i])
                        file >> v;

            plates.back().low.push_back(low);
            plates.back().high.push_back(high);
        }
    }

    const int N = (int)plates.size();

    if (N == 0) {
        std::cout << name.c_str() << ".txt not found\n";
        return 1;
    }

    // 2. laid flat: every plate as a body with flat faces, two sides and one wall per edge
    on_bodies* bodies = on_bodies_new();

    for (const Plate& p : plates) {
        std::vector<int> kinds;
        std::vector<int> loops;
        std::vector<int> sizes;
        std::vector<int> normals;
        std::vector<double> xyz;
        std::vector<double> points;
        std::vector<double> directions;
        std::vector<int> edge_sizes;
        std::vector<double> edges;
        const auto face = [&](const std::vector<Ring>& rings, Vec n) {
            kinds.push_back(1);
            loops.push_back((int)rings.size());
            normals.push_back(1);

            for (const Ring& r : rings) {
                sizes.push_back((int)r.size());

                for (const Vec& q : r)
                    xyz.insert(xyz.end(), q.begin(), q.end());
            }

            points.insert(points.end(), rings[0][0].begin(), rings[0][0].end());
            directions.insert(directions.end(), n.begin(), n.end());
        };
        Vec up = area(p.high[0]); // from the lower to the upper side
        const Vec& a = p.low[0][0];
        const Vec& b = p.high[0][0];

        if (dot(up, {b[0] - a[0], b[1] - a[1], b[2] - a[2]}) < 0)
            for (double& v : up)
                v = -v;

        face(p.high, up);
        face(p.low, {-up[0], -up[1], -up[2]});

        for (size_t r = 0; r < p.low.size(); r++) {
            const Ring& l = p.low[r];
            const Ring& h = p.high[r];
            // walls look away from the wood
            double way;

            if ((dot(area(l), up) > 0) == (r == 0))
                way = 1;
            else
                way = -1;

            for (size_t i = 0, j = l.size() - 1; i < l.size(); j = i++) {
                Vec n = cross(l[j], l[i], h[i]);

                if (dot(n, n) < 1e-6)
                    n = cross(l[j], h[i], h[j]);

                for (double& v : n)
                    v *= way;

                face(
                    {{l[j],
                        l[i],
                        h[i],
                        h[j]}},
                    n
                );

                for (const std::array<std::array<double, 3>, 2>& e :
                    {std::array<Vec, 2>{l[j], l[i]}, {h[j], h[i]}, {l[i], h[i]}}) {
                    edge_sizes.push_back(2);

                    for (const Vec& q : e)
                        edges.insert(edges.end(), q.begin(), q.end());
                }
            }
        }

        on_bodies_add(
            bodies, (int)kinds.size(),
            kinds.data(),
            loops.data(),
            sizes.data(),
            xyz.data(),
            normals.data(),
            points.data(),
            directions.data(), (int)edge_sizes.size(),
            edge_sizes.data(),
            edges.data()
        );
    }

    on_plates* flat = on_bodies_solve(
        bodies,
        NULL,
        0.01,
        0.1,
        0,
        0,
        0,
        100
    );
    on_bodies_destroy(bodies);
    int count[4]; // parts, thicknesses, rings, points
    on_plates_counts(flat, count);
    std::vector<int> state(N);
    std::vector<int> part(N);
    std::vector<int> rings(count[0]);
    std::vector<int> sizes(count[2]);
    std::vector<double> thickness(N);
    std::vector<double> move(16 * N);
    std::vector<double> xy(2 * count[3]);
    std::vector<double> slant(N);
    on_plates_solids(
        flat,
        state.data(),
        part.data(),
        thickness.data(),
        move.data()
    );
    on_plates_parts(
        flat,
        NULL,
        NULL,
        rings.data(),
        sizes.data(),
        NULL,
        NULL,
        xy.data(),
        NULL
    );
    on_bodies_slants(flat, slant.data());
    on_plates_destroy(flat);
    std::cout << N << " plates, " << count[0] << " different, " << std::fixed
              << std::setprecision(0) << thickness[0] << " mm thick, edges up to " << std::fixed
              << std::setprecision(1) << *std::max_element(slant.begin(), slant.end())
              << " degrees from upright\n";

    // 3. the nest. The gap is enough for an upright tool of that diameter; one that leans needs
    //    more room
    on_nest* job = on_nest_create();
    const double sheet[] = {0,
        0,
        0,
        width,
        0,
        0,
        width,
        height,
        0,
        0,
        height,
        0};
    const int corners[] = {4};
    on_nest_add_sheet_drawn(
        job,
        0,
        1,
        corners,
        sheet,
        2
    ); // two sheets in the same place

    for (int p = 0, r = 0, at = 0; p < count[0]; r += rings[p++]) {
        std::vector<double> xyz;
        const int copies = (int)std::count(part.begin(), part.end(), p);

        for (int k = r; k < r + rings[p]; k++)
            for (int i = 0; i < sizes[k]; i++, at++)
                xyz.insert(xyz.end(), {xy[2 * at], xy[2 * at + 1], 0.0});

        on_nest_add_part_drawn(
            job,
            0,
            rings[p],
            &sizes[r],
            xyz.data(),
            copies,
            0,
            p
        );
    }

    on_nest_options options;
    options.struct_size = sizeof options;
    on_nest_options_default(ON_SOLVER_COLLISION, &options);
    options.spacing = gap;
    options.rounds = 1000; // a quarter of the default is enough here
    options.fit = 2;       // all sheets at once, for a tight job

    if (on_nest_solve(job, &options) < 0) {
        std::cout << on_nest_error(job) << "\n";
        return 1;
    }

    std::vector<int> of(N);
    std::vector<int> copy(N);
    std::vector<int> on(N);
    std::vector<on_placement> place(N);
    on_nest_result_drawn(
        job,
        N,
        of.data(),
        copy.data(),
        on.data(),
        place.data()
    );
    on_nest_destroy(job);

    // 4. every plate from the model to its sheet, drawn, and back into the model
    std::ofstream svg(name + ".svg");
    const double row = 1.1 * height; // from one sheet to the next
    svg << std::fixed;
    svg << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 " << width << ' ' << row + height
        << "'>\n";

    for (int s = 0; s < 2; s++)
        svg << "<rect y='" << row * s << "' width='" << width << "' height='" << height
            << "' fill='#f6f6f6'/>\n";

    std::vector<int> used(count[0]);
    int placed = 0;
    double away = 0;

    for (int k = 0; k < N; k++) {
        int e = 0; // copies in the order of the plates

        while (of[e] != part[k] || copy[e] != used[part[k]])
            e++;

        used[part[k]]++;

        if (on[e] < 0) {
            std::cout << "plate " << plates[k].number << " is left out\n";
            continue;
        }

        placed++;
        const double* m = &move[16 * k];
        const on_placement& a = place[e];
        const auto to_sheet = [&](const Vec& q) {
            const double x = m[0] * q[0] + m[1] * q[1] + m[2] * q[2] + m[3];
            const double y = m[4] * q[0] + m[5] * q[1] + m[6] * q[2] + m[7];

            return Vec{a.m00 * x + a.m01 * y + a.tx, a.m10 * x + a.m11 * y + a.ty,
                m[8] * q[0] + m[9] * q[1] + m[10] * q[2] + m[11]};
        };
        const auto to_model =
            [&](const Vec& q) { // both are turns and shifts: backwards with the transposed matrix
                const double u = q[0] - a.tx;
                const double v = q[1] - a.ty;
                const double x = a.m00 * u + a.m10 * v - m[3];
                const double y = a.m01 * u + a.m11 * v - m[7];
                const double z = q[2] - m[11];

                return Vec{m[0] * x + m[4] * y + m[8] * z, m[1] * x + m[5] * y + m[9] * z,
                    m[2] * x + m[6] * y + m[10] * z};
            };

        for (const std::vector<std::vector<std::array<double, 3>>>* side :
            {&plates[k].low, &plates[k].high}) {
            svg << "<path fill-rule='evenodd' d='";

            for (const Ring& r : *side) {
                for (size_t i = 0; i < r.size(); i++) {
                    const Vec q = to_sheet(r[i]);
                    const Vec back = to_model(q);

                    for (int c = 0; c < 3; c++)
                        away = std::max(away, std::fabs(back[c] - r[i][c]));

                    svg << (i ? 'L' : 'M') << q[0] << ' ' << row * on[e] + height - q[1];
                }

                svg << 'Z';
            }

            svg << "'/>\n";
        }
    }

    svg << "</svg>\n";
    std::cout << "placed " << placed << "/" << N << " on "
              << 1 + *std::max_element(on.begin(), on.end()) << " sheets, see " << name.c_str()
              << ".svg\n";
    std::cout << "back in the model to " << std::fixed << std::setprecision(6) << away << " mm\n";

    return 0;
}

int main(void) {
    return nest(
               "annen",
               5000,
               2000,
               10
           ) +
           nest(
               "folding",
               1000,
               600,
               3
           );
}
```
