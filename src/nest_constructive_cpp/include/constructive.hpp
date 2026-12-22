#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace constructive {
struct Point { double x=0, y=0; };
using Ring = std::vector<Point>;
struct Shape { Ring outer; std::vector<Ring> holes; };
struct Bounds { double min_x=0,min_y=0,max_x=0,max_y=0; };
struct Variant { int part=0; double angle=0; bool mirrored=false; Shape shape; Bounds bounds; double area=0; };
struct Placement { int part=0,copy=0,sheet=0,variant=0; double x=0,y=0; };
struct Problem {
    std::vector<Shape> parts;
    std::vector<int> quantities;
    std::vector<std::vector<double>> angles; // radians; empty selects uniform Config.rotations
    std::vector<bool> mirror;
    std::vector<Shape> defects; // same keep-outs on each rectangular stock sheet
    double width=0,height=0;
};
struct Config {
    int max_sheets=100,beam_width=3,branch_parts=4,position_limit=6;
    int restarts=20,workers=1,seed=100,rotations=16;
    int variant_limit=8; // sampled bounds-fitting variants per expansion; exhaustive failure fallback
    bool smart_orientations=true;
    bool conservative_proxies=true;
    double time_limit=30,scan_step=20,scale=100000;
    // Appended search options. Off reproduces the earlier search exactly.
    bool skip_known_failures=true;  // a part that found no position on a sheet is not retried as the sheet fills
    bool rebuild_worst=false;       // every fourth restart keeps the densest sheets of the best layout and rebuilds the rest
    bool share_rotated_nfp=false;   // quarter-turn copies of a part reuse one no-fit polygon per relative rotation
    bool area_first=false;          // an incomplete layout with more placed area beats one with more placed parts
    double priority_feedback=0;
    bool completion_guide=false;    // beam states are selected by the area a greedy completion of the sheet reaches
    // Appended by the layout-search work. Zero reproduces the earlier search exactly.
    int pack_axis=0;                // 0: sheets (the smaller of used width and used height is the remnant measure);
                                    // 1: strip along x (positions column by column, used length along x is the measure); 2: strip along y
    double layout_search=0;         // >0: share of the time limit for the local search over whole layouts that follows the
                                    // constructions (1: no constructions at all). Without a time limit the search runs layout_moves moves.
    long long layout_moves=0;       // upper bound on layout-search moves; 0: 100 per requested copy without a time limit, unbounded with one
    int layout_rule=0;              // orientation choice of the layout search: 0 nearest far edge of the bounding box, 1 nearest near edge
    bool align_rotations=false;     // a part drawn tilted also gets the uniform rotations that start where its
                                    // minimum-area bounding rectangle is axis-parallel (explicit angle lists stay as given)
    bool tight_proxies=false;       // proxy outlines leave the exact outline to the outside only and keep straight edges
                                    // and notches exactly (no inflation); implies proxies
    double proxy_tolerance=0;       // largest distance between proxy and exact outline, model units; 0: min(width,height)/2000
    int layout_force=-1;            // layout search, forced entry: a stalled search lets a waiting part enter among the first
                                    // `layout_force` places of a sheet, whatever it displaces; 0 off, -1 the default of the search
};
using Stop = std::function<bool()>;
struct GeometryStats { std::uint64_t hits=0,misses=0; };
// Independent integer polygon backend, shared cached reflected-polygon sums.
class Geometry {
public:
    Geometry(const Problem&,const Config&);
    ~Geometry();
    Geometry(const Geometry&)=delete;
    const std::vector<Variant>& variants() const;
    const std::vector<int>& variants_for(int part) const;
    // Every returned position has already passed valid() against `placed` on `sheet`.
    std::vector<Point> positions(int moving,const std::vector<Placement>& placed,
                                int sheet,int direction,int limit,const Stop& stop);
    bool valid(int moving,Point p,const std::vector<Placement>& placed,int sheet) const;
    GeometryStats stats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
struct Result {
    std::vector<Placement> placements;
    int requested=0,sheets=0,iterations=0;
    int tail_rebuilds=0,retained_sheets=0;
    int refill_added=0;
    long long layout_moves=0,layout_improvements=0; // layout search: evaluated moves, new best layouts
    long long layout_entries=0;                     // layout search: forced entries of parts that stayed out
    bool cancelled=false;
    double elapsed=0;
    GeometryStats geometry;
};
// Fresh constructive beam search, randomized strategy portfolio and tail rebuilding.
Result solve(const Problem&,const Config&,std::atomic<bool>& cancelled);
}
