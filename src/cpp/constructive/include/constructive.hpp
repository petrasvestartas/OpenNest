#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace constructive {
struct Point {
    double x = 0;
    double y = 0;
};

using Ring = std::vector<Point>;

struct Shape {
    Ring outer;
    std::vector<Ring> holes;
};

struct Bounds {
    double min_x = 0;
    double min_y = 0;
    double max_x = 0;
    double max_y = 0;
};

struct Variant {
    int part = 0;
    double angle = 0;
    bool mirrored = false;
    Shape shape;
    Bounds bounds;
    double area = 0;
    // extra: 1 an added orientation of a large part (Config::large_share)
    int extra = 0;
};

struct Placement {
    int part = 0;
    int copy = 0;
    int sheet = 0;
    int variant = 0;
    double x = 0;
    double y = 0;
};

struct Start {
    int part = 0;
    int copy = 0;
    int sheet = 0;
    bool mirrored = false;
    double x = 0;
    double y = 0;
    double angle = 0;
};

struct Problem {
    std::vector<Shape> parts;
    std::vector<int> quantities;
    std::vector<std::vector<double>> angles; // radians; empty selects uniform Config.rotations
    std::vector<bool> mirror;
    std::vector<Shape> defects; // same keep-outs on each rectangular stock sheet
    double width = 0;
    double height = 0;
    // a layout of the same problem to go on from: only the layout search runs. Unknown angles: as
    // without
    std::vector<Start> start;
};

struct Config {
    int max_sheets = 100;
    int beam_width = 3;
    int branch_parts = 4;
    int position_limit = 6;
    int restarts = 20;
    int workers = 1;
    int seed = 100;
    int rotations = 16;
    int variant_limit =
        8; // sampled bounds-fitting variants per expansion; exhaustive failure fallback
    bool smart_orientations = true;
    bool conservative_proxies = true;
    double time_limit = 30;
    double scan_step = 20;
    double scale = 100000;
    // Appended search options. Off reproduces the earlier search exactly.
    bool skip_known_failures =
        true; // a part that found no position on a sheet is not retried as the sheet fills
    // every fourth restart keeps the densest sheets of the best layout and rebuilds the rest
    bool rebuild_worst = false;
    bool share_rotated_nfp =
        false; // quarter-turn copies of a part reuse one no-fit polygon per relative rotation
    bool area_first =
        false; // an incomplete layout with more placed area beats one with more placed parts
    double priority_feedback = 0;
    bool completion_guide =
        false; // beam states are selected by the area a greedy completion of the sheet reaches
    // Appended by the layout-search work. Zero reproduces the earlier search exactly.
    // 0: sheets (the smaller of used width and used height is the remnant measure);
    // 1: strip along x (positions column by column, used length along x is the measure); 2: strip
    // along y
    int pack_axis = 0;
    // >0: share of the time limit for the local search over whole layouts that follows the
    // constructions (1: no constructions at all). Without a time limit the search runs layout_moves
    // moves.
    double layout_search = 0;
    // upper bound on layout-search moves; 0: 100 per requested copy without a time limit, unbounded
    // with one
    long long layout_moves = 0;
    // orientation choice of the layout search: 0 nearest far edge of the bounding box, 1 nearest
    // near edge
    int layout_rule = 0;
    bool align_rotations =
        false; // a part drawn tilted also gets the uniform rotations that start where its
    // minimum-area bounding rectangle is axis-parallel (explicit angle lists stay as given)
    bool tight_proxies =
        false; // proxy outlines leave the exact outline to the outside only and keep straight edges
               // and notches exactly (no inflation); implies proxies
    // largest distance between proxy and exact outline, model units; 0: min(width,height)/2000
    double proxy_tolerance = 0;
    // layout search, forced entry: a stalled search lets a waiting part enter among the first
    int layout_force = -1;
    // `layout_force` places of a sheet, whatever it displaces; 0 off, -1 the default of the search
    // a plain greedy layout of all sheets comes before the first construction, so that a caller who
    // watches the solve, or stops it early, soon has every part on a sheet
    bool quick_start = false;
    // Large parts first. Zero reproduces the earlier search exactly.
    double large_share =
        0; // >0: a part without an angle list whose outline covers at least this share of the sheet
           // also gets the directions of its four longest hull edges and a grid of `large_grid` as
           // extra orientations. The constructions do not use them. The layout search first places
           // these parts alone, where trying many orientations is cheap, and then never gives them
           // up while it fills the sheets with the other parts.
    double large_grid =
        0.17453292519943295; // grid of the extra orientations in radians (10 degrees); 0: no grid
    double large_time =
        0.3; // largest share of the layout-search time that placing the large parts alone may take
    // a hole that another part fits into is cut out of the no-fit polygons, and a position inside
    // a hole comes before open ground (the smallest hole first); false: the earlier search
    bool hole_places = true;
    // after the search, parts on open ground move into free holes of other parts, and the parts
    bool fill_holes = true;
    // left out are tried again (part_order: only on the part's own sheet, nothing is added)
    // 0: the search chooses the order of the parts. 1 loose, 2 strict: see ordered_search.hpp. Then
    int part_order = 0;
    // the constructions and the layout search do not run
    // many equal parts: layouts that start with regular rows come before the first construction
    bool rows = false;
};

using Stop = std::function<bool()>;

struct GeometryStats {
    std::uint64_t hits = 0;
    std::uint64_t misses = 0;
};

// Independent integer polygon backend, shared cached reflected-polygon sums.
class Geometry {
public:
    Geometry(const Problem&, const Config&);
    ~Geometry();
    Geometry(const Geometry&) = delete;
    const std::vector<Variant>& variants() const;
    const std::vector<int>& variants_for(int part) const;
    // Every returned position has already passed valid() against `placed` on `sheet`.
    // Positions inside a hole of a placed part come first, the smallest hole that holds the shape
    // before larger ones. direction + 16 with limit 1: a position inside a hole, or none.
    std::vector<Point> positions(
        int moving,
        const std::vector<Placement>& placed,
        int sheet,
        int direction,
        int limit,
        const Stop& stop
    );
    bool valid(
        int moving,
        Point p,
        const std::vector<Placement>& placed,
        int sheet
    ) const;
    // Whether the variant at p lies inside a hole of one of `placed` on `sheet` (p is a valid
    // position).
    bool in_hole(
        int moving,
        Point p,
        const std::vector<Placement>& placed,
        int sheet
    ) const;
    // Whether some part has a hole that another part fits into (Config::hole_places).
    bool fills_holes() const;
    GeometryStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct Result {
    std::vector<Placement> placements;
    int requested = 0;
    int sheets = 0;
    int iterations = 0;
    int tail_rebuilds = 0;
    int retained_sheets = 0;
    int refill_added = 0;
    int hole_moves = 0,
        hole_added = 0;      // after the search: parts moved from open ground into holes, and parts
                             // that were left out and found a place afterwards
    double hole_reserve = 0; // seconds of the time limit kept for that pass (0: none, or no limit)
    long long layout_moves = 0; // layout search: evaluated moves, new best layouts
    long long layout_improvements = 0;
    long long layout_entries = 0; // layout search: forced entries of parts that stayed out
    int large_requested = 0,
        large_placed = 0; // large parts first: copies of large parts, and how many of them
                          // the first phase placed alone (0, 0: the phase did not run)
    bool cancelled = false;
    double elapsed = 0;
    GeometryStats geometry;
};

// Called with every new best layout, one call at a time, while the search goes on. It only reads.
using Watch = std::function<void(const std::vector<Placement>&, const Geometry&)>;
// Fresh constructive beam search, randomized strategy portfolio and tail rebuilding.
Result solve(
    const Problem&,
    const Config&,
    std::atomic<bool>& cancelled,
    const Watch& new_best = {}
);
}
