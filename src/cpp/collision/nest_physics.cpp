// Optimize-based 2D nester (100% C++ port; NO Rust executed).
//
// Command line for the collision solver: reads parts from an SVG, nests them on sheets of 510 x
// 635, writes an SVG.
#include "solver/driver.hpp"
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <algorithm>
#include <optional>
#include <limits>
#include <cmath>
#include <thread>

using namespace nest_physics;

// ---- minimal SVG <polyline points="..."> parser (from main_nest.cpp) ----
static std::vector<std::vector<Point>> parse_polylines(const std::string& path) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string txt = ss.str();
    std::vector<std::vector<Point>> out;
    const std::string key = "points=\"";
    size_t pos = 0;

    while ((pos = txt.find(key, pos)) != std::string::npos) {
        pos += key.size();
        size_t end = txt.find('"', pos);
        std::string body = txt.substr(pos, end - pos);
        pos = end + 1;
        std::vector<Point> pts;
        std::stringstream bs(body);
        std::string tok;

        while (bs >> tok) {
            size_t comma = tok.find(',');

            if (comma == std::string::npos)
                continue;

            float x = std::stof(tok.substr(0, comma));
            float y = std::stof(tok.substr(comma + 1));
            pts.push_back(Point(x, y));
        }

        if (pts.size() >= 3)
            out.push_back(std::move(pts));
    }

    return out;
}

// ---- parse the REAL part geometry from a CGSHOP parts_510x635.json ----

/// Each part has shape.data = [[x,y],...] at x100 scale; we read every "data" array after "parts"
/// and scale the coordinates (e.g. 0.01 to map the 51000x63500 instance to 510x635).
static std::vector<std::vector<Point>> parse_json_parts(const std::string& path, f32 scale) {
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    std::string txt = ss.str();
    std::vector<std::vector<Point>> out;
    const std::string key = "\"data\"";
    size_t pos = txt.find("\"parts\"");

    if (pos == std::string::npos)
        pos = 0;

    while ((pos = txt.find(key, pos)) != std::string::npos) {
        pos += key.size();
        size_t open = txt.find('[', pos);

        if (open == std::string::npos)
            break;

        int depth = 0;
        std::vector<f32> nums;
        std::string num;
        auto flush = [&]() {
            if (!num.empty()) {
                nums.push_back((f32)std::atof(num.c_str()));
                num.clear();
            }
        };
        size_t i = open;

        for (; i < txt.size(); ++i) {
            char c = txt[i];

            if (c == '[')
                ++depth;
            else if (c == ']') {
                flush();
                --depth;

                if (depth == 0) {
                    ++i;
                    break;
                }
            } else if (c == ',')
                flush();
            else if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' ||
                     c == 'E')
                num.push_back(c);
            else
                flush();
        }

        pos = i;
        std::vector<Point> pts;

        for (size_t k = 0; k + 1 < nums.size(); k += 2)
            pts.push_back(Point(nums[k] * scale, nums[k + 1] * scale));

        if (pts.size() >= 3)
            out.push_back(std::move(pts));
    }

    return out;
}

/// Writes a layout as an SVG picture.
static void export_svg(
    const std::string& out_path,
    const std::vector<SheetPlacement>& placements,
    int n_sheets,
    f32 sheet_w,
    f32 sheet_h
) {
    const f32 GAP = 40.0f;
    const f32 MARGIN = 20.0f;
    f32 total_w = MARGIN * 2 + n_sheets * sheet_w + (n_sheets - 1) * GAP;
    f32 total_h = MARGIN * 2 + sheet_h + 30;
    const char* colors[] = {"#4a4e69",
        "#e63946",
        "#2a9d8f",
        "#e9c46a",
        "#264653",
        "#f4a261",
        "#457b9d",
        "#a8dadc",
        "#6d6875",
        "#b5838d",
        "#e76f51",
        "#52b788"};
    std::ofstream svg(out_path);
    svg.precision(8); // faithfully represent f32 coords (avoid spurious near-edge crossings)
    svg << "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
    svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" width=\"" << (int)total_w
        << "\" height=\"" << (int)total_h << "\">\n";
    svg << "<rect width=\"" << (int)total_w << "\" height=\"" << (int)total_h
        << "\" fill=\"#1a1a2e\"/>\n";

    for (int b = 0; b < n_sheets; ++b) {
        f32 ox = MARGIN + b * (sheet_w + GAP);
        svg << "<rect x=\"" << ox << "\" y=\"" << MARGIN << "\" width=\"" << sheet_w
            << "\" height=\"" << sheet_h
            << "\" fill=\"#16213e\" stroke=\"#9a8c98\" stroke-width=\"1.5\"/>\n";
        svg << "<text x=\"" << (ox + sheet_w / 2) << "\" y=\"" << (MARGIN + sheet_h + 20)
            << "\" font-size=\"14\" font-family=\"monospace\" text-anchor=\"middle\" fill=\"#c9ada7\">Sheet "
            << (b + 1) << " (510x635)</text>\n";
    }

    for (const nest_physics::SheetPlacement& po : placements) {
        f32 ox = MARGIN + po.sheet * (sheet_w + GAP);
        const char* col = colors[po.color_id % 12];
        svg << "<polygon points=\"";

        for (const nest_physics::Point& p : po.verts)
            svg << (p.x + ox) << "," << (p.y + MARGIN) << " ";

        svg << "\" fill=\"" << col
            << "\" fill-opacity=\"0.65\" stroke=\"white\" stroke-width=\"0.8\"/>\n";
    }

    svg << "</svg>\n";
    svg.close();
}

/// Nests the shapes of an SVG file, for tries from the command line.
int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr
            << "use: nest_physics parts.svg layout.svg [seconds, or rounds as 3000i] [workers] [circles] [seed] [runs]\n";
        return 2;
    }

    std::string svg_in = argv[1];
    std::string svg_out = argv[2];
    // Budget arg: "120" = 120 SECONDS (anytime, wall-clock). "3000i" = 3000 RELAXATION ROUNDS
    // (deterministic, machine-independent, fully reproducible). Iteration mode is the way to get
    // identical results every run regardless of CPU speed.
    std::string budget_arg;

    if (argc > 3)
        budget_arg = std::string(argv[3]);
    else
        budget_arg = std::string("120");

    if (!budget_arg.empty() && (budget_arg.back() == 'i' || budget_arg.back() == 'I')) {
        g_iter_mode = true;
        budget_arg.pop_back();
    }

    g_iter_count = 0;
    double total_budget = std::atof(budget_arg.c_str());

    // arg 4 (optional): worker count for best-of-N (0/absent => all hardware cores).
    if (argc > 4)
        nest_physics::g_n_workers = (unsigned)std::atoi(argv[4]);

    if (argc > 5)
        nest_physics::g_pole_max = (unsigned)std::atoi(argv[5]);

    // arg 6 (optional): base_seed override for basin sweeps (the spill partition is seed-decided).
    uint64_t base_seed;

    if (argc > 6)
        base_seed = (uint64_t)std::atoll(argv[6]);
    else
        base_seed = 1ull;

    // Argument 7: so many solves at once with seeds one after another; the best one is kept.
    int portfolio_k;

    if (argc > 7)
        portfolio_k = std::atoi(argv[7]);
    else
        portfolio_k = 1;

    if (portfolio_k < 1)
        portfolio_k = 1;

    std::cout << "budget = " << std::fixed << std::setprecision(0) << total_budget << " "
              << (g_iter_mode ? "relaxation rounds (deterministic)" : "seconds (wall-clock)")
              << " | workers = " << nest_physics::resolve_n_workers() << "\n";

    const f32 SHEET_W = 510.0f;
    const f32 SHEET_H = 635.0f;
    nest_physics::ROT_N_SAMPLES =
        32; // finer orientation search for elongated ribbon parts (default 16)
    // The search ends without overlap, not with contact: slide the parts together afterwards.
    nest_physics::g_final_compact = true;
    nest_physics::g_compact_multidir = true;
    // In-loop ruin-and-recreate: re-insert spilled parts into the current sheet's free space BEFORE
    // they reach the next sheet's strip solve, so that solve runs on fewer parts and packs
    // narrower.
    nest_physics::g_reinsert_spill = true;
    // Best-of-2 on the (now binding) spill sheet: re-solve its fixed carried set at a second seed
    // and keep the post-compaction tighter result. Monotone-safe => packing never worse; wall-only
    // cost.
    nest_physics::g_spill_best_of2 = true;
    // g_compact_rot stays off: it brought nothing here.

    // .json => REAL CGSHOP geometry (all entries are parts, x100 scale -> /100 for 510x635 units).
    // .svg  => display catalog (polyline[0] is the container thumbnail; parts are the rest).
    bool is_json = svg_in.size() >= 5 && svg_in.substr(svg_in.size() - 5) == ".json";
    std::vector<std::vector<Point>> polylines;
    usize first_part;

    if (is_json) {
        polylines = parse_json_parts(svg_in, 0.01f);
        first_part = 0;
    } else {
        polylines = parse_polylines(svg_in);
        first_part = 1;
    }

    std::cout << "parsed " << polylines.size() << " "
              << (is_json ? "real-geometry parts" : "polylines") << " from " << svg_in.c_str()
              << "\n";

    if (polylines.size() < (is_json ? 1u : 2u)) {
        std::cout << "not enough geometry\n";
        return 1;
    }

    std::vector<std::pair<Part, usize>> parts;

    for (usize i = first_part; i < polylines.size(); ++i) {
        std::optional<Part> it = build_part(parts.size(), polylines[i]);

        if (it)
            parts.emplace_back(std::move(*it), 1);
    }

    std::cout << "built " << parts.size() << " parts (free continuous rotation)\n";

    f32 total_material = 0.0f;

    for (auto& pr : parts)
        total_material += pr.first.area();

    std::cout << "total material area = " << std::fixed << std::setprecision(1) << total_material
              << " (" << std::fixed << std::setprecision(2)
              << 100.0 * total_material / (SHEET_W * SHEET_H) << "% of one 510x635 sheet)\n";

    CollisionConfig engine;
    engine.quadtree_depth = 4;
    engine.cd_threshold = 16;
    engine.part_surrogate_config = surrogate_config();

    // Greedy sequential bin fill: fill each 510x635 sheet as much as possible, spill the rest to
    // the next sheet (one strip pack of the remainder per sheet, take the first 510-wide column).
    std::cout << "\n--- greedy sequential bin fill (fill each sheet, spill the rest) ---\n";
    double t0 = now_seconds();
    // base_seed: the per-sheet strip-pack basin is seed-decided (the spill partition — how many
    // parts land on the dense first sheet vs carry over — flips with the seed). On parts_510x635
    // seed 1 lands a better partition than seed 100.
    Sheets res;

    if (portfolio_k <= 1) {
        res = greedy_fill(
            parts,
            engine,
            SHEET_W,
            SHEET_H,
            total_budget,
            6, {},
            base_seed
        );
    } else {
        // Parallel basin portfolio: K independent deterministic solves, one thread each.
        // greedy_fill only READS parts/engine/config globals; the live-preview publisher is
        // disabled for all runs (the CLI never polls it) and the iteration budget is per-thread
        // (thread_local g_iter_count).
        std::vector<Sheets> results((usize)portfolio_k);
        std::vector<std::thread> pool;
        pool.reserve((usize)portfolio_k);

        for (int k = 0; k < portfolio_k; ++k)
            pool.emplace_back([&, k] {
                g_iter_count = 0; // fresh per-run iteration budget in this thread
                results[(usize)k] = greedy_fill(
                    parts,
                    engine,
                    SHEET_W,
                    SHEET_H,
                    total_budget,
                    6, {},
                    base_seed + (uint64_t)k,
                    /*publish_live=*/false
                );
            });

        for (std::thread& t : pool)
            t.join();

        auto better = [](const Sheets& a, const Sheets& b) {
            if (a.ok != b.ok)
                return a.ok; // valid solves first

            if (a.n_sheets != b.n_sheets)
                return a.n_sheets < b.n_sheets;

            f32 wa = 0.0f;
            f32 wb = 0.0f;

            for (f32 w : a.widths)
                wa += w;

            for (f32 w : b.widths)
                wb += w;

            return wa < wb; // then smallest total used width
        };
        int best = 0;

        for (int k = 1; k < portfolio_k; ++k)
            if (better(results[(usize)k], results[(usize)best]))
                best = k;

        std::cout << "portfolio: " << portfolio_k << " basins (seeds "
                  << (unsigned long long)base_seed << ".."
                  << (unsigned long long)(base_seed + portfolio_k - 1) << "), winner seed "
                  << (unsigned long long)(base_seed + best) << "\n";
        res = std::move(results[(usize)best]);
    }

    double elapsed = now_seconds() - t0;

    std::vector<SheetPlacement> placements = std::move(res.placements);
    int n_sheets = res.n_sheets;

    std::cout << "\n=== RESULT ===\n";
    std::cout << n_sheets << " sheet" << (n_sheets == 1 ? "" : "s") << " for " << parts.size()
              << " parts:\n";

    for (int s = 0; s < n_sheets; ++s)
        std::cout << "  sheet " << s + 1 << ": " << res.counts[s] << " parts, used width "
                  << std::fixed << std::setprecision(1) << res.widths[s] << " / " << std::fixed
                  << std::setprecision(0) << SHEET_W << " (" << std::fixed << std::setprecision(0)
                  << 100.0f * res.widths[s] / SHEET_W << "% of sheet width)\n";

    std::cout << "  bounds violations = " << res.inf << " | brute-force overlaps = " << res.bf
              << " | all parts placed: " << (res.ok ? "YES" : "NO") << "\n";
    std::cout << "  total material = " << std::fixed << std::setprecision(1)
              << 100.0 * total_material / (SHEET_W * SHEET_H) << "% of one sheet | wall time "
              << std::fixed << std::setprecision(1) << elapsed << "s\n";

    export_svg(
        svg_out,
        placements,
        n_sheets,
        SHEET_W,
        SHEET_H
    );
    std::cout << "wrote " << svg_out.c_str() << " (" << n_sheets << " sheet"
              << (n_sheets == 1 ? "" : "s") << ")\n";

    return 0;
}
