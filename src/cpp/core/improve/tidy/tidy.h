#pragma once
// How it works, sheet by sheet, on a whole-number grid:
//   1. Where the reference point of a part may lie is the sheet minus the no-fit polygons of all
//      other parts. Its corners are the positions in which the part touches something. The no-fit
//      polygons are built for the part drawn in by two grid units, so that a slot the part fits
//      exactly keeps a width and is not lost.
//   2. A corner is rated by the length the part shares there with other parts and with the sheet
//      edge. The part moves to the best corner if that is more than it shares now, and is then
//      seated: moved by the few grid units that bring its longest shared edges exactly onto their
//      neighbours.
//   3. Two loose copies of one part are also tried as one block: the two put together where they
//      share most.
// The box around the parts of a sheet is never left. Every accepted move raises the shared length,
// so it ends.
//   4. With TidySettings::fill, then: parts of the sheet with the largest rest go into free places
//      of the others.
// Holes of parts come first: parts on open ground go into them where they fit, before 2 and after
// every round, and what lies in a hole stays in holes, whatever it would share elsewhere. Open
// ground is worth more.
#include <chrono>
#include <map>
#include <tuple>

#include "../tidy_layout.h"
#include "shape.h"

namespace on_core::tidying {

/// One run of the tidy finish. The files of this folder hold its steps.
class Tidy {
public:
    Tidy(
        const std::vector<TidyGroup>& groups,
        const std::vector<TidySheet>& sheets,
        std::vector<TidyCopy>& copies,
        const TidySettings& settings
    );
    TidyReport run();
    PairBlock block();

private:
    /// Two copies of the part in one block, the second at x, y from the first.
    struct BestPair {
        int a = -1; // shapes
        int b = -1;
        double x = 0;
        double y = 0;
        double mutual = 0;
    };

    /// Two edges that should lie on each other: the normal, the distance, the length they share.
    struct Tie {
        double nx;
        double ny;
        double d;
        double len;
    };

    /// The box around all positions of a shape's origin.
    struct Range {
        double x0 = 0;
        double x1 = 0;
        double y0 = 0;
        double y1 = 0;
    };

    /// A place with the length it shares there.
    struct Spot {
        bool ok = false;
        double px = 0;
        double py = 0;
        double contact = 0;
    };

    /// A hole with room.
    struct Hole {
        int holder;
        Rect64 box;
        double room; // what the parts in it leave free
    };

    /// A place for a block of two.
    struct PairPlace {
        Spot spot;
        const PairShape* pair = nullptr;
        double angle = 0;
    };

    /// The moves above open places the search never saw. One sheet per batch keeps a rest: the one
    /// with the largest rest behind a straight cut. Only that sheet gives parts, so no move costs
    /// material. Then its front parts are put further back.
    struct Load {
        int count = 0;
        int side = 0;
        double rest = -1;
    }; // side: 0 cut from the left, 1 right, 2 bottom, 3 top

    /// How the search for a place ended.
    enum class Search {
        found,
        nothing,
        out_of_work
    };

    /// A place for an item, and how far it reaches there.
    struct Behind {
        Item item;
        double front = 1e300;
        double contact = 0;
    };

    // tidy.cpp: the order of the steps
    static bool on_steps(double angle, int rotations);
    bool on_a_sheet(const TidyCopy& c) const;
    bool set_grid();
    static double usual_tolerance(double size);
    void set_deadline();
    void tidy_open_sheet(TidyReport& report);
    void write_moved(
        const std::vector<Item>& now, const std::vector<Item>& start, TidyReport& report
    );
    void write(const Item& it);

    // block.cpp: pair_block: two equal parts as one block
    static Rect64 around(
        const Rect64& a,
        const Rect64& b,
        int64_t x,
        int64_t y
    );
    double set_grid_for_block();
    std::vector<double> main_edge_turns();
    void try_pairs(
        double base,
        double units,
        BestPair& best,
        PairBlock& out
    );
    Path64 block_ring(
        const Shape& A,
        const Shape& B,
        int64_t mx,
        int64_t my,
        const Rect64& box,
        bool& rectangle
    ) const;
    static void turn_to_drawn(PairBlock& block);

    // part_shapes.cpp: shapes of the parts, and where two of them may not lie
    bool halted();
    bool over();
    bool half_over();
    static long long angle_key(double a);
    int shape_of(int group, bool mirrored, double angle);
    Paths64 turned_rings(int group, bool mirrored, double angle) const;
    Paths64 edge_rings(const Paths64& rings) const;
    static double sum_work(size_t a, size_t b);
    const Paths64& nfp(int a, int b);
    bool own_edge() const;
    static bool only_rounding(const Paths64& over, double slack, double width);
    bool clear(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2
    );

    // open_sheet.cpp: a sheet is opened: its parts, its outline, what lies in holes
    bool open_sheet(int s, size_t least = 2);
    void read_items(int s);
    bool read_outline(int s);
    void make_raster();
    void search_around_parts();
    bool in_hole(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2
    ) const;
    bool in_hole(int k) const;
    void mark_held();
    bool holes_kept();
    std::vector<int> held_on(int s);
    void rebuild();

    // places.cpp: where a shape may lie, how much it shares there, and its exact seat
    double shared_length() const;
    double contact_at(
        const Shape& b,
        double px,
        double py,
        int skip1,
        int skip2,
        std::vector<std::pair<int, double>>* with = nullptr
    );
    static void add_tie(const Edge& e, const Edge& q, std::vector<Tie>& ties);
    static std::pair<double, double> closing_move(const std::vector<Tie>& ties);
    void seat(
        const Shape& b,
        double& px,
        double& py,
        int skip1,
        int skip2
    );
    std::vector<Point64> corners(
        int shape,
        int skip1,
        int skip2,
        Range& range
    );
    Paths64 region(
        int shape,
        int skip1,
        int skip2,
        Range& range
    );
    bool add_taken(
        int shape,
        int skip1,
        int skip2,
        Clipper64& c,
        size_t& points
    );
    static Path64 everywhere();
    bool near_search_box(const Item& q) const;
    const Paths64& sheet_band(int shape);
    static bool fast_band(const Path64& ring, const Path64& pattern, Paths64& sum);

    /// Moves the shape by a few units so that its longest shared edges lie exactly on their
    /// neighbours. near(x0, x1, y0, y1, found) calls found for the edges of the neighbours around
    /// that box.
    template <class Near>
    static void seat_on(
        const Shape& b,
        double& px,
        double& py,
        Near&& near
    ) {
        std::vector<Tie> ties;

        for (const Edge& e : b.edges) {
            Edge at = e;
            at.x0 += px;
            at.y0 += py;
            at.x1 += px;
            at.y1 += py;
            near(
                std::min(at.x0, at.x1) - kReach,
                std::max(at.x0, at.x1) + kReach,
                std::min(at.y0, at.y1) - kReach,
                std::max(at.y0, at.y1) + kReach, [&](const Edge& q) {
                    add_tie(at, q, ties);
                }
            );
        }

        const auto [vx, vy] = closing_move(ties);

        if (std::fabs(vx) > kReach || std::fabs(vy) > kReach)
            return;

        px += vx;
        py += vy;
    }

    // one_rest.cpp: parts are pushed to one side, so that the rest is one piece
    void raster(
        const Paths64& rings,
        double px,
        double py,
        std::vector<char>& cells,
        char value
    ) const;
    double free_rect();
    bool slide(int k, int dx, int dy);
    void put_back(int k, const Item& was);
    double free_way(int k, int dx, int dy);
    static double way_along(
        const Paths64& pieces,
        int64_t x,
        int64_t y,
        int dx,
        int dy
    );
    void gather(double share);
    bool slide_all(
        std::vector<int>& order,
        int dx,
        int dy,
        double until
    );
    double from_side(const Item& it, int dx, int dy) const;
    bool rest_kept();

    // single_parts.cpp: one part to a better place
    Spot best_spot(
        int shape,
        int skip1,
        int skip2,
        bool held = false
    );
    std::vector<double> turns(int group) const;
    double snap_of(const Item& it) const;
    std::vector<double> angles(const Item& it) const;
    bool same_look(int a, int b) const;
    bool singles();
    bool find_better(int k, Item& it);

    // into_holes.cpp: small parts into holes of others
    bool into_holes();
    bool fill_holes();
    std::vector<int> parts_for_holes() const;
    std::vector<Hole> open_holes() const;
    bool best_in_holes(int k, const std::vector<Hole>& holes, Item& best);
    bool may_fit(int shape, const Hole& h) const;
    Spot best_spot_in(const Rect64& box, int shape, int k);

    // pairs.cpp: two equal parts moved as one block
    PairShape pair_at(
        int group,
        bool mirrored,
        double angle,
        double turn
    );
    bool best_touch(int a, int b, PairShape& out);
    double mutual_contact(const Shape& A, const Shape& B, const Point64& p);
    void seat_on_part(
        const Shape& B,
        double& x,
        double& y,
        const Shape& A
    );
    static Paths64 pair_outline(const Shape& A, const Shape& B, const Point64& at);
    const PairShape& pair_shape(
        int group,
        bool mirrored,
        double angle,
        double turn
    );
    double pair_turn(int group, bool mirrored, double& mutual);
    static double with_item(const Item& it, int other);
    bool try_pair(
        int ia,
        int ib,
        double turn,
        bool fresh,
        TidyReport& report
    );
    void lay_pair(
        int ia,
        int ib,
        const PairPlace& at,
        double turn
    );
    PairPlace best_pair_place(int ia, int ib, double turn);
    int partner(int k);
    bool pairs(TidyReport& report);
    bool new_pairs(const std::vector<int>& equal, double turn, TidyReport& report);

    // straighten.cpp: crooked layouts are laid again, upright
    void straighten();
    std::vector<double> small_snaps();
    std::vector<int> movable_from_left() const;
    bool lay(const Item& start, int k, double angle);
    bool lay_late(const Item& start, int k, double snap);
    bool seat_if_clear(
        int shape,
        double& px,
        double& py,
        int except
    );

    // free_places.cpp: parts of the emptiest sheet and those left out go to free places
    static double reach(
        int side,
        const Rect64& b,
        double px,
        double py,
        const Rect64& on
    );
    Rect64 sheet_box(int s) const;
    Load load(int s);
    double inner_radius(int shape);
    void search_whole_sheet();
    Paths64 uncovered();
    bool inner_circle_fits(const Paths64& open, const std::pair<int, bool>& kind, int shape);
    Search find_place(Item& it);
    bool seen_before(std::vector<int>& seen, int shape) const;
    void take(int s, const std::vector<int>& from, TidyReport& report);
    void close_up(int s, int side, TidyReport& report);
    std::pair<int, double> front_item(int side, const Rect64& on) const;
    void search_behind(
        int side,
        const Rect64& on,
        double front,
        double step
    );
    Behind furthest_back(int k, int side, const Rect64& on);
    Behind furthest_back_as(
        int shape,
        int k,
        int side,
        const Rect64& on
    );
    double net_area(int shape) const;
    void fill(TidyReport& report, double total);
    void allow(double work);
    void fill_batch(int batch, double share, TidyReport& report);
    std::vector<int> lying_on(int sheet, int batch);
    void place_left_out(
        int batch,
        std::vector<int> order,
        const std::vector<Load>& loads,
        double share,
        TidyReport& report
    );
    int sheet_with_rest(const std::vector<int>& mine, std::vector<Load>& loads);
    void give_parts(
        int giver,
        int batch,
        const std::vector<int>& mine,
        const std::vector<Load>& loads,
        TidyReport& report
    );
    void use_emptied(const std::vector<int>& mine);

    const std::vector<TidyGroup>& groups_;
    const std::vector<TidySheet>& sheets_in_;
    std::vector<TidyCopy>& copies_;
    TidySettings set_;
    double scale_ = 1;
    double tol_ = 2;
    double work_ = 0;
    double limit_ = 0;
    bool halt_ = false;
    double begin_ = 0;     // work done when the sheet was opened, and what into_holes used since
    double hole_work_ = 0; // work of into_holes, not counted in the share of a sheet
    std::chrono::steady_clock::time_point deadline_;

    std::vector<Shape> shapes_;
    std::map<std::tuple<int, int, long long>, int> shape_ids_;
    std::map<std::pair<int, int>, Paths64> nfps_;
    std::map<std::tuple<int, int, long long, long long>, PairShape> pair_shapes_;
    std::map<std::pair<int, int>, std::pair<double, double>> pair_turns_;

    std::map<std::pair<int, bool>, double> radius_; // inner_radius per group and mirror

    Paths64 sheet_;
    Paths64 sheet_drawn_; // the sheet without the distance: what Shape::edge is tested against
    std::vector<Edge> sheet_edges_;
    std::map<int, Paths64> sheet_bands_;
    std::vector<Item> items_;
    std::vector<char> out_;  // items taken off the sheet for the moment
    std::vector<char> held_; // items that lie in a hole of another one
    EdgeGrid grid_;
    double bx0_ = 0; // box around the parts of the sheet
    double by0_ = 0;
    double bx1_ = 0;
    double by1_ = 0;
    double sx0_ = 0; // box of the sheet
    double sy0_ = 0;
    double sx1_ = 0;
    double sy1_ = 0;
    double cell_ = 0;
    double rx0_ = 0;
    double ry0_ = 0;
    double free_floor_ = 0;
    int cols_ = 0;
    int rows_ = 0;
    std::vector<char> sheet_cells_; // 1 = on the sheet
};

} // namespace on_core::tidying
