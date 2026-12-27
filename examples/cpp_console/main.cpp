// OpenNest — standalone C++ console example (no Rhino).
//
// Runs the 8 examples from the docs site (the same set as the compas_nest Python examples), through
// the header-only opennest.hpp binding which mirrors that Python API: build a nest_geo of parts +
// a nest_sheets, call an engine, read the placed (transformed) outlines. See docs/api/cpp/.

#include "opennest.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <thread>

using namespace opennest;

// A couple of reusable shapes.
static Ring rect(double w, double h) {
    return {{0, 0}, {w, 0}, {w, h}, {0, h}};
}

static Point centroid(const Ring& r) {
    double x = 0;
    double y = 0;

    for (const Point& p : r) {
        x += p.x;
        y += p.y;
    }

    return {x / r.size(), y / r.size()};
}

int main() {
    try {
        // 01 · Collision — physics nest, parts (one with a hole) into a sheet (with a hole).
        {
            nest_geo geo;
            geo.add_part(rect(30, 12), {}, 4);
            geo.add_part(rect(20, 20), {rect(8, 8) /*hole, shifted below*/}, 3);
            geo.parts.back().holes[0] = {{6, 6}, {14, 6}, {14, 14}, {6, 14}};
            nest_sheets sheets;
            sheets.add_sheet(rect(120, 120), {{{50, 50}, {65, 50}, {65, 65}, {50, 65}}});
            nest_result r = opennest_collision{}.solve(geo, sheets);
            std::cout << "01 collision    : placed " << r.placed().size() << " instance(s) on "
                      << r.n_sheets << " sheet(s)\n";
        }

        // 02 · NFP + GA — the NFP + genetic-algorithm engine (triangles + holes).
        {
            nest_geo geo;
            geo.add_part(rect(30, 12), {}, 4);
            geo.add_part(rect(20, 20), {{{6, 6}, {14, 6}, {14, 14}, {6, 14}}}, 2);
            geo.add_part({{0, 0}, {22, 0}, {0, 22}}, {}, 4);
            nest_sheets sheets;
            sheets.add_sheet(rect(120, 120), {{{50, 50}, {65, 50}, {65, 65}, {50, 65}}});
            nest_result r = opennest_nfp{20, 8, 7}.solve(geo, sheets);
            std::cout << "02 nfp+ga       : placed " << r.placed().size()
                      << " instance(s), fitness " << std::fixed << std::setprecision(3) << r.fitness
                      << "\n";
        }

        // 03 · Live animation — run the NFP engine on a thread; poll the evolving best layout.
        {
            nest_geo geo;

            for (int i = 0; i < 12; ++i)
                geo.add_part(rect(20 + i % 4 * 6, 14), {}, 1);

            nest_sheets sheets = nest_sheets::from_size(200, 200, 1);
            std::unique_ptr<live_handle> handle = opennest_nfp{200, 8, 7}.start(geo, sheets);

            for (int frame = 0; frame < 3 && handle->running(); ++frame) {
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                nest_result snap = handle->poll();
                std::cout << "03 live         : gen " << handle->progress() << ", fitness "
                          << std::fixed << std::setprecision(3) << handle->fitness() << ", placed "
                          << snap.placed().size() << " so far\n";
            }

            handle->cancel();
            handle->join();
        }

        // 04 · Clearance offset — grow parts / shrink sheets, then nest on the offset geometry.
        {
            nest_geo geo;
            geo.add_part(rect(30, 12), {}, 6);
            geo.add_part(rect(24, 24), {}, 4);
            nest_sheets sheets = nest_sheets::from_size(120, 120, 1);
            nest_geo g = offset_geo(geo, 1.0);
            nest_sheets s = offset_sheets(sheets, 1.0);
            nest_result r = opennest_collision{}.solve(g, s);
            std::cout << "04 offset       : placed " << r.placed().size()
                      << " instance(s) with 1.0 clearance\n";
        }

        // 05 · Attributes — carry a point at each part's centroid; read it at the placed pose.
        {
            Ring a = rect(30, 12);
            Ring b = rect(20, 20);
            nest_geo geo;
            geo.add_part(
                a, {},
                4, {{centroid(a)}}
            ); // attribute = a 1-point ring at the centroid
            geo.add_part(
                b, {},
                4, {{centroid(b)}}
            );
            nest_sheets sheets;
            sheets.add_sheet(rect(120, 120));
            nest_result r = opennest_collision{}.solve(geo, sheets);
            int with_attr = 0;

            for (PlacedGroup& grp : r.placed_polylines())
                for (PlacedPart& part : grp.parts)
                    with_attr += !part.attributes.empty();

            std::cout << "05 attributes   : " << with_attr
                      << " placed part(s) carry their centroid marker\n";
        }

        // 06 · Pack (array) — deterministic grid, a fixed number of columns per row.
        {
            nest_geo geo;
            geo.add_part(rect(30, 12), {}, 6);
            geo.add_part(rect(20, 20), {{{6, 6}, {14, 6}, {14, 14}, {6, 14}}}, 6);
            nest_result r = pack(
                geo,
                /*columns*/ 5,
                /*gap_x*/ 1.0,
                /*gap_y*/ 1.0
            );
            std::cout << "06 pack array   : laid out " << r.placed().size()
                      << " instance(s) in rows of 5\n";
        }

        // 07 · Pack (distance) — fill a row up to max_width, then wrap.
        {
            nest_geo geo;
            geo.add_part(rect(30, 12), {}, 6);
            geo.add_part(rect(20, 20), {}, 6);
            nest_result r = pack(
                geo,
                /*columns*/ 0,
                /*gap_x*/ 5.0,
                /*gap_y*/ 5.0,
                /*max_width*/ 120.0
            );
            std::cout << "07 pack dist    : laid out " << r.placed().size()
                      << " instance(s), wrapping at width 120\n";
        }

        // 08 · Text — render a label to single-stroke engraving polylines (OpenNest VDA font).
        {
            std::vector<Ring> strokes = text_to_polylines("compas_nest\n0 1 2 3", /*height*/ 10.0);
            size_t pts = 0;

            for (std::vector<Point>& s : strokes)
                pts += s.size();

            std::cout << "08 text         : " << strokes.size() << " stroke(s), " << pts
                      << " point(s)\n";
        }

        return 0;
    } catch (const std::exception& e) {
        std::cout << "error: " << e.what() << "\n";
        return 1;
    }
}
