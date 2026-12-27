#include "constructive.hpp"
#include "coverage_archive.hpp"
#include "variant_sampling.hpp"
#include "prefix_archive.hpp"
#include "sheet_patterns.hpp"
#include "search_extensions.hpp"
#include <atomic>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <set>
#include <thread>
using namespace constructive;
static void require(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}
static Shape rectangle(double w, double h) {
    return {{{0, 0}, {w, 0}, {w, h}, {0, h}}, {}};
}
static Config cfg() {
    Config c;
    c.time_limit = 0;
    c.workers = 1;
    c.restarts = 3;
    c.rotations = 1;
    c.max_sheets = 2;
    c.beam_width = 2;
    c.branch_parts = 2;
    c.position_limit = 3;
    c.scan_step = 5;
    return c;
}
static std::vector<int> quantities_of(const Problem& p) {
    return p.quantities.empty() ? std::vector<int>(p.parts.size(), 1) : p.quantities;
}
static void verify(const Problem& p, const Config& c, const Result& r) {
    Geometry g(p, c);
    std::vector<Placement> previous;
    std::set<std::pair<int, int>> copies;
    for (const auto& v : r.placements) {
        require(copies.insert({v.part, v.copy}).second, "duplicate copy");
        require(g.valid(v.variant, {v.x, v.y}, previous, v.sheet), "invalid placement");
        previous.push_back(v);
    }
}
int main() {
    try {
        {
            // Geometric regression: construction fits four rectangles, then
            // compaction frees a contact region that admits a fifth rectangle.
            Problem p;
            p.width = 20;
            p.height = 20;
            for (auto d :
                 std::vector<std::pair<int, int>>{{9, 5}, {11, 4}, {12, 3}, {15, 11}, {6, 9}, {13, 11}, {12, 11}})
                p.parts.push_back(rectangle(d.first, d.second));
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.rotations = 4;
            c.smart_orientations = false;
            c.beam_width = 1;
            c.branch_parts = 1;
            c.position_limit = 4;
            c.scan_step = 2;
            std::atomic<bool> stop{false};
            auto r = solve(p, c, stop);
            require(r.refill_added == 1 && r.placements.size() == 5, "last-sheet compaction space was not refilled");
            verify(p, c, r);
        }
        {
            // Without a time limit the layout does not depend on the number of threads, nor on which one is faster: twenty
            // times each, four solves beside each other as load.
            Problem p;
            p.width = 100;
            p.height = 80;
            p.parts = {{{{0, 0}, {40, 0}, {40, 12}, {12, 12}, {12, 34}, {0, 34}}, {}},
                       {{{0, 0}, {31, 4}, {9, 27}}, {}},
                       {{{0, 0}, {26, 0}, {34, 15}, {8, 19}}, {}},
                       {{{0, 0}, {44, 0}, {44, 40}, {0, 40}}, {{{8, 8}, {36, 8}, {36, 32}, {8, 32}}}},
                       rectangle(22, 9)};
            p.quantities = {3, 4, 3, 1, 4};
            for (int kind = 0; kind < 4; ++kind) {
                auto c = cfg();
                c.max_sheets = 4;
                c.restarts = 6;
                c.rotations = 4;
                c.rebuild_worst = kind == 1;
                c.part_order = kind > 1 ? kind - 1 : 0;
                c.layout_search = kind < 2 ? .75 : 0;
                c.layout_moves = 60;
                c.fill_holes = c.hole_places = true;
                std::atomic<bool> stop{false};
                const auto wanted = solve(p, c, stop);
                verify(p, c, wanted);
                std::atomic<int> next{0}, others{0};
                std::vector<std::thread> load;
                for (int t = 0; t < 4; ++t)
                    load.emplace_back([&] {
                        for (int i; (i = next++) < 80;) {
                            auto own = c;
                            own.workers = 1 << (i % 4);
                            const auto r = solve(p, own, stop);
                            if (!std::equal(r.placements.begin(), r.placements.end(), wanted.placements.begin(),
                                            wanted.placements.end(), [](const auto& a, const auto& b) {
                                                return a.part == b.part && a.copy == b.copy && a.sheet == b.sheet &&
                                                       a.variant == b.variant && a.x == b.x && a.y == b.y;
                                            }))
                                ++others;
                        }
                    });
                for (auto& t : load) t.join();
                require(others == 0, "the layout depends on the number of threads or on their speed");
            }
        }
        {
            // Five complementary whole sheets from different constructions.
            detail::SheetPatterns pool(std::vector<int>(10, 1), std::vector<double>(10, 1), std::vector<double>(10, 1));
            for (int i = 0; i < 5; ++i) {
                std::vector<Placement> sheet{{2 * i, 9, 7, 2 * i, 0, 0}, {2 * i + 1, 4, 7, 2 * i + 1, 10, 0}};
                require(!pool.insert(false, sheet, 7), "partial sheet admitted to patterns");
                require(pool.insert(true, sheet, 7), "complementary sheet rejected");
                require(!pool.insert(true, sheet, 7), "duplicate quantity pattern admitted");
            }
            auto choices = pool.combine(5, [] { return false; });
            auto full = std::find_if(choices.candidates.begin(), choices.candidates.end(),
                                     [](const auto& c) { return c.count == 10; });
            require(full != choices.candidates.end() && full->patterns.size() == 5,
                    "five complementary sheets failed to combine");
            auto placements = pool.compose(*full);
            std::set<std::pair<int, int>> copies;
            for (auto p : placements) {
                require(p.copy == 0 && copies.insert({p.part, p.copy}).second, "combined copy identities invalid");
                require(p.y == 0 && (p.x == 0 || p.x == 10), "composition moved a placement");
            }
            Problem geometry_problem;
            geometry_problem.width = 20;
            geometry_problem.height = 10;
            geometry_problem.parts.assign(10, rectangle(10, 10));
            geometry_problem.angles.assign(10, {0});
            Result composed;
            composed.placements = placements;
            auto geometry_config = cfg();
            geometry_config.max_sheets = 5;
            verify(geometry_problem, geometry_config, composed);
            require(pool.combine(5, [] { return true; }).candidates.empty(), "precancelled recombination did work");
            auto bounded = pool.combine(5, [] { return false; }, 64, 3);
            require(bounded.stopped && bounded.attempts <= 3, "recombination exceeded node budget");
            auto again = pool.combine(5, [] { return false; });
            require(again.attempts == choices.attempts &&
                        again.candidates.back().patterns == choices.candidates.back().patterns,
                    "pattern recombination not deterministic");
        }
        {
            detail::SheetPatterns pool({2, 1}, {1, 1}, {1, 1});
            pool.insert(true, {{0, 0, 0, 0, 3, 4}}, 0);
            pool.insert(true, {{0, 0, 0, 0, 3, 4}, {1, 0, 0, 1, 8, 4}}, 0);
            auto choices = pool.combine(3, [] { return false; });
            bool full = false;
            for (const auto& choice : choices.candidates) {
                require(choice.used[0] <= 2 && choice.used[1] <= 1, "pattern demand overlap accepted");
                if (choice.count == 3) {
                    full = true;
                    auto out = pool.compose(choice);
                    std::set<std::pair<int, int>> ids;
                    for (auto p : out)
                        require(ids.insert({p.part, p.copy}).second, "multiple-copy relabeling duplicated identity");
                }
            }
            require(full, "multiple-copy patterns failed to combine");
            detail::SheetCombination invalid;
            invalid.patterns = {1, 1};
            bool rejected = false;
            try {
                pool.compose(invalid);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            require(rejected, "composition accepted duplicated demand");
            detail::SheetPatterns small(std::vector<int>(8, 1), {100, 1, 1, 1, 1, 1, 1, 1}, std::vector<double>(8, 1),
                                        3);
            for (int i = 0; i < 8; ++i) small.insert(true, {{i, 0, 0, i, 0, 0}}, 0);
            require(small.patterns().size() == 3, "sheet pattern pool unbounded");
            require(std::any_of(small.patterns().begin(), small.patterns().end(),
                                [](const auto& p) { return p.used[0] == 1; }),
                    "dense pattern evicted");
            detail::SheetPatterns rare({1, 1, 1}, {1, 100, 1}, {1, 1, 1}, 3);
            rare.insert(true, {{0, 0, 0, 0, 0, 0}}, 0);
            rare.insert(true, {{1, 0, 0, 1, 0, 0}}, 0);
            rare.insert(true, {{1, 0, 0, 1, 0, 0}, {2, 0, 0, 2, 10, 0}}, 0);
            rare.insert(true, {{2, 0, 0, 2, 0, 0}}, 0);
            require(std::any_of(rare.patterns().begin(), rare.patterns().end(),
                                [](const auto& p) { return p.used[0] == 1; }),
                    "rare-part coverage evicted by common small pattern");
        }
        {
            detail::PrefixArchive<int> prefixes(7);
            require(!prefixes.insert(false, {false, 20, 3, 2.8, 9, .8}, {20, 0}, 1),
                    "unfinished sheet entered prefix archive");
            require(prefixes.insert(true, {false, 20, 3, 2.8, 9, .8}, {20, 0}, 2), "dense completed prefix rejected");
            prefixes.insert(true, {false, 40, 5, 3.1, 12, .9}, {20, 20}, 3);
            require(prefixes.levels()[2].entries().size() == 1 && prefixes.levels()[2].entries()[0].payload.state == 2,
                    "sparse later-sheet solution erased dense shorter prefix");
            require(!prefixes.insert(true, {false, 20, 3, 2.8, 9, .1}, {20, 0}, 4),
                    "equivalent remaining quantity vector duplicated");
            require(prefixes.insert(true, {false, 20, 3, 2.8, 9, .8}, {0, 20}, 5),
                    "distinct equal-metric remaining demand erased");
            require(prefixes.levels()[2].entries().size() == 2, "equal-metric demand diversity missing");
            require(detail::PrefixArchive<int>(1000000).levels().size() == 32, "prefix level allocation unbounded");
        }
        {
            std::vector<int> allowed;
            for (int i = 0; i < 19; ++i) allowed.push_back(i);
            std::set<int> explored;
            for (int restart = 0; restart < 20; ++restart) {
                auto order = detail::variant_order(allowed, 8, restart, 123);
                require(order == detail::variant_order(allowed, 8, restart, 123), "variant sampling nondeterministic");
                require(std::set<int>(order.begin(), order.end()) == std::set<int>(allowed.begin(), allowed.end()),
                        "variant sampling changed allowed set");
                require(order.size() == allowed.size(), "duplicate sampled variants");
                explored.insert(order.begin(), order.begin() + 8);
            }
            require(explored.size() == allowed.size(), "restart strata failed to explore allowed rotations");
            require(detail::variant_order(allowed, 8, 1, 123) != detail::variant_order(allowed, 8, 2, 123),
                    "restart samples did not rotate");
        }
        {
            detail::CoverageArchive<int> archive(4);
            archive.insert({false, 10, 2, 10, 1, .9}, 10); // many small/easy parts
            archive.insert({false, 2, 1, 90, 9, .8}, 2);   // fewer large/difficult parts
            require(archive.entries().size() == 2, "coverage archive discarded fewer large parts");
            require(!archive.insert({false, 1, 1, 5, .5, .1}, 1), "dominated state admitted");
            for (int i = 11; i <= 50; ++i) archive.insert({false, i, 2, 100. - i, 10. - i * .1, .8}, i);
            require(archive.entries().size() <= 4, "archive exceeds bounded capacity");
            bool large = false, count = false;
            for (const auto& e : archive.entries()) {
                large |= e.payload == 2;
                count |= e.payload == 50;
            }
            require(large && count, "archive lost coverage extremes");
            archive.insert({true, 60, 5, 120, 20, .9}, 60);
            require(archive.entries().size() == 1 && archive.entries()[0].payload == 60,
                    "complete state must dominate partial archive");
        }
        std::atomic<bool> cancel{false};
        {
            // Both a 50x10 vertical stack and 90x5 side-by-side layout have
            // extent=min(xmax/100,ymax/10)=.5. Prefer the smaller occupied box.
            Problem p;
            p.width = 100;
            p.height = 10;
            p.parts = {rectangle(50, 5), rectangle(40, 5)};
            p.angles = {{0}, {0}};
            auto c = cfg();
            c.restarts = 1;
            c.max_sheets = 1;
            c.position_limit = 8;
            c.scan_step = 5;
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 2, "envelope tie fixture incomplete");
            Geometry g(p, c);
            double xmin = 1e10, ymin = 1e10, xmax = -1e10, ymax = -1e10;
            for (const auto& placed : r.placements) {
                auto b = g.variants()[placed.variant].bounds;
                xmin = std::min(xmin, placed.x + b.min_x);
                ymin = std::min(ymin, placed.y + b.min_y);
                xmax = std::max(xmax, placed.x + b.max_x);
                ymax = std::max(ymax, placed.y + b.max_y);
            }
            require((xmax - xmin) * (ymax - ymin) <= 450.00001, "extent tie did not prefer compact occupied envelope");
            verify(p, c, r);
        }
        {
            // Area-first puts the square on the only sheet; long-first must
            // retain its own branches instead of being overridden by area ties.
            Problem p;
            p.width = 10;
            p.height = 5;
            p.parts = {rectangle(5, 5), rectangle(10, 2)};
            p.quantities = {1, 2};
            p.angles = {{0}, {0}};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 2;
            c.beam_width = 1;
            c.branch_parts = 2;
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 2, "long-first worker ranking overridden by public area comparator");
            for (const auto& placed : r.placements) require(placed.part == 1, "wrong long-first construction");
            verify(p, c, r);
        }
        {
            // Both angles fit the stock bounds. The initially sampled angle is
            // blocked by a full-height defect; only the unsampled 90-degree one fits.
            Problem p;
            p.width = 30;
            p.height = 20;
            p.parts = {rectangle(20, 10)};
            p.angles = {{0, 1.57079632679489661923}};
            p.defects = {rectangle(15, 20)};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.variant_limit = 1;
            Geometry g(p, c);
            const auto& ids = g.variants_for(0);
            require(ids.size() == 2, "explicit rotations changed by implicit policy");
            require(g.positions(ids[0], {}, 0, 0, 3, [] { return false; }).empty(),
                    "fallback fixture sampled angle unexpectedly fits");
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 1 && r.placements[0].variant == ids[1],
                    "unsampled viable rotation was omitted");
            verify(p, c, r);
        }
        {
            Problem p;
            p.width = 40;
            p.height = 20;
            p.parts = {rectangle(20, 20)};
            p.quantities = {4};
            auto c = cfg();
            auto r = solve(p, c, cancel);
            require(r.requested == 4 && r.placements.size() == 4 && r.sheets == 2, "multiple copies across sheets");
            require(r.iterations == 3, "finite deterministic restart budget");
            verify(p, c, r);
            require(r.tail_rebuilds == 1 && r.retained_sheets == 1, "whole-sheet prefix reconstruction exercised");
            auto again = solve(p, c, cancel);
            require(again.placements.size() == r.placements.size(), "deterministic count");
            for (std::size_t i = 0; i < r.placements.size(); ++i) {
                auto a = r.placements[i], b = again.placements[i];
                require(a.part == b.part && a.copy == b.copy && a.sheet == b.sheet && a.variant == b.variant &&
                            a.x == b.x && a.y == b.y,
                        "single-worker seeded determinism");
            }
        }
        {
            Problem p;
            p.width = 20;
            p.height = 20;
            p.parts = {rectangle(50, 50), rectangle(10, 10)};
            p.quantities = {1, 2};
            auto c = cfg();
            c.branch_parts = 1;
            c.max_sheets = 1;
            auto r = solve(p, c, cancel);
            require(r.requested == 3 && r.placements.size() == 2,
                    "oversized demand retained and smaller parts eligible");
            for (auto v : r.placements) require(v.part == 1, "oversized part was placed");
            verify(p, c, r);
        }
        {
            Problem p;
            p.width = 20;
            p.height = 20;
            p.parts = {rectangle(20, 20)};
            p.quantities = {3};
            auto c = cfg();
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 2 && r.requested == 3 && r.sheets == 2,
                    "valid stock-limited partial result");
            verify(p, c, r);
        }
        {
            Problem p;
            p.width = 30;
            p.height = 20;
            p.parts = {rectangle(20, 10)};
            p.quantities = {1};
            p.angles = {{1.57079632679489661923}};
            p.defects = {rectangle(15, 20)};
            auto c = cfg();
            c.max_sheets = 1;
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 1, "allowed rotated variant with stock defect");
            verify(p, c, r);
        }
        {
            Problem p;
            p.width = 20;
            p.height = 20;
            p.parts = {rectangle(10, 10)};
            p.quantities = {0};
            auto c = cfg();
            auto r = solve(p, c, cancel);
            require(r.requested == 0 && r.placements.empty(), "zero quantity");
            p.quantities = {2};
            cancel.store(true);
            r = solve(p, c, cancel);
            require(r.cancelled && r.placements.empty() && r.requested == 2, "pre-cancel valid empty partial");
            cancel.store(false);
        }
        {
            Problem p;
            p.width = 40;
            p.height = 20;
            p.parts = {rectangle(10, 10)};
            p.quantities = {6};
            auto c = cfg();
            c.workers = 2;
            c.restarts = 4;
            auto r = solve(p, c, cancel);
            require(r.placements.size() == 6, "shared-cache parallel result");
            verify(p, c, r);
        }
        {
            std::vector<double> rank{5, 3, 1};
            detail::boost_rank(rank, {0, 0, 2}, .5);
            require(rank[0] == 5 && rank[1] == 3 && rank[2] == 6,
                    "blamed part did not move ahead in proportion to its blame");
            detail::boost_rank(rank, {0, 0, 2}, 0);
            require(rank[2] == 6, "zero feedback strength changed the order");
            auto label = detail::keep_densest({.9, .2, .9, .5}, 2);
            require(label == std::vector<int>({0, -1, 1, -1}), "densest sheets not kept in stable order");
            require(detail::keep_densest({.1, .2}, 5) == std::vector<int>({-1, -1}), "destroy count not clamped");
        }
        {
            // A part that finds no position on a filling sheet is not asked again: same layout, fewer queries.
            Problem p;
            p.width = p.height = 20;
            p.parts = {rectangle(15, 15), rectangle(12, 12), rectangle(5, 5)};
            p.quantities = {1, 3, 6};
            p.angles = {{0}, {0}, {0}};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.beam_width = 2;
            c.branch_parts = 2;
            c.skip_known_failures = false;
            auto plain = solve(p, c, cancel);
            c.skip_known_failures = true;
            auto skipped = solve(p, c, cancel);
            require(plain.placements.size() == skipped.placements.size() && plain.placements.size() >= 5,
                    "failure memo changed the count");
            for (std::size_t i = 0; i < plain.placements.size(); ++i) {
                const auto& a = plain.placements[i];
                const auto& b = skipped.placements[i];
                require(a.part == b.part && a.variant == b.variant && a.x == b.x && a.y == b.y,
                        "failure memo changed the layout");
            }
            require(skipped.geometry.hits + skipped.geometry.misses < plain.geometry.hits + plain.geometry.misses,
                    "known failures were retried");
            verify(p, c, skipped);
        }
        {
            // Ruin and recreate keeps whole sheets intact and returns a valid layout with unique copies.
            Problem p;
            p.width = 20;
            p.height = 10;
            p.parts = {rectangle(12, 10), rectangle(8, 5), rectangle(4, 5)};
            p.quantities = {3, 3, 5};
            p.angles = {{0}, {0}, {0}};
            auto c = cfg();
            c.max_sheets = 3;
            c.restarts = 8;
            c.rebuild_worst = true;
            c.priority_feedback = .5;
            auto r = solve(p, c, cancel);
            verify(p, c, r);
            auto plain = cfg();
            plain.max_sheets = 3;
            plain.restarts = 8;
            auto before = solve(p, plain, cancel);
            require(r.placements.size() >= before.placements.size(), "ruin and recreate lost parts on a small job");
            require(r.tail_rebuilds > 0, "no sheet was rebuilt");
        }
        {
            // Completion guide: children are chosen by what a greedy completion of the sheet reaches,
            // and the best completion is itself the sheet. Deterministic, valid, and here it finds the
            // full sheet that the plain order-first beam of width one misses or matches.
            Problem p;
            p.width = p.height = 20;
            p.parts = {rectangle(12, 12), rectangle(8, 20), rectangle(12, 8), rectangle(6, 6)};
            p.quantities = {1, 1, 1, 2};
            p.angles = {{0}, {0}, {0}, {0}};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.beam_width = 1;
            c.branch_parts = 4;
            c.position_limit = 4;
            c.area_first = true; // five parts cannot fit; compare what is covered, not how many small parts
            auto plain = solve(p, c, cancel);
            c.completion_guide = true;
            auto guided = solve(p, c, cancel);
            auto again = solve(p, c, cancel);
            verify(p, c, guided);
            double plain_area = 0, guided_area = 0;
            Geometry g(p, c);
            for (const auto& v : plain.placements) plain_area += g.variants()[v.variant].area;
            for (const auto& v : guided.placements) guided_area += g.variants()[v.variant].area;
            require(guided_area >= plain_area, "completion guide placed less area than the plain beam");
            require(guided_area >= 400 - 1e-9, "completion guide missed the exact cover of the sheet");
            require(guided.placements.size() == again.placements.size(), "completion guide not deterministic");
            for (std::size_t i = 0; i < guided.placements.size(); ++i)
                require(guided.placements[i].x == again.placements[i].x &&
                            guided.placements[i].y == again.placements[i].y &&
                            guided.placements[i].variant == again.placements[i].variant,
                        "completion guide not deterministic");
        }
        {
            // Strip along x: positions are tried column by column and the used length is the measure,
            // so six squares stand in three columns of two.
            Problem p;
            p.width = 100;
            p.height = 10;
            p.parts = {rectangle(5, 5)};
            p.quantities = {6};
            p.angles = {{0}};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.pack_axis = 1;
            auto r = solve(p, c, cancel);
            verify(p, c, r);
            require(r.placements.size() == 6, "strip packing lost parts");
            double length = 0;
            for (const auto& v : r.placements) length = std::max(length, v.x + 5);
            require(std::abs(length - 15) < 1e-6, "strip along x was not packed column by column");
            c.pack_axis = 3;
            bool rejected = false;
            try {
                solve(p, c, cancel);
            } catch (const std::invalid_argument&) {
                rejected = true;
            }
            require(rejected, "invalid packing axis accepted");
        }
        {
            // Layout search: deterministic for one worker and a move budget, never below the
            // constructions it starts from, every layout exact.
            Problem p;
            p.width = 20;
            p.height = 10;
            p.parts = {rectangle(12, 10), rectangle(8, 5), rectangle(4, 5), rectangle(7, 3), rectangle(3, 7)};
            p.quantities = {2, 3, 4, 3, 3};
            p.angles = {{0}, {0}, {0}, {0}, {0}};
            const auto area = [&](const Result& r) {
                double sum = 0;
                for (const auto& v : r.placements) {
                    const auto& o = p.parts[v.part].outer;
                    sum += (o[2].x - o[0].x) * (o[2].y - o[0].y);
                }
                return sum;
            };
            auto c = cfg();
            c.max_sheets = 3;
            c.restarts = 2;
            c.area_first = true;
            auto before = solve(p, c, cancel);
            verify(p, c, before);
            c.layout_search = .5;
            c.layout_moves = 300;
            auto a = solve(p, c, cancel);
            verify(p, c, a);
            auto b = solve(p, c, cancel);
            require(a.layout_moves > 0, "layout search did not run");
            require(area(a) >= area(before) - 1e-9, "layout search lost placed area");
            require(a.placements.size() == b.placements.size(), "layout search is not deterministic");
            for (std::size_t i = 0; i < a.placements.size(); ++i) {
                const auto& x = a.placements[i];
                const auto& y = b.placements[i];
                require(x.part == y.part && x.sheet == y.sheet && x.variant == y.variant && x.x == y.x && x.y == y.y,
                        "layout search is not deterministic");
            }
            c.layout_search = 1;
            auto alone = solve(p, c, cancel);
            verify(p, c, alone);
            require(alone.iterations == 0 && !alone.placements.empty(), "layout search alone did not build a layout");
            // A strip: one sheet, everything fits, the used length cannot grow.
            Problem s;
            s.width = 60;
            s.height = 10;
            s.parts = {rectangle(6, 4), rectangle(3, 7), rectangle(5, 5), rectangle(2, 9)};
            s.quantities = {3, 3, 2, 2};
            auto sc = cfg();
            sc.max_sheets = 1;
            sc.restarts = 1;
            sc.rotations = 2;
            sc.smart_orientations = false;
            sc.pack_axis = 1;
            const auto used = [&](const Result& r) {
                Geometry g(s, sc);
                double x = 0;
                for (const auto& v : r.placements) x = std::max(x, v.x + g.variants()[v.variant].bounds.max_x);
                return x;
            };
            auto plain = solve(s, sc, cancel);
            verify(s, sc, plain);
            sc.layout_search = .5;
            sc.layout_moves = 400;
            auto searched = solve(s, sc, cancel);
            verify(s, sc, searched);
            require(plain.placements.size() == 10 && searched.placements.size() == 10,
                    "strip layout search lost parts");
            require(used(searched) <= used(plain) + 1e-9, "strip layout search made the strip longer");
        }
        {
            // Forced entry: on a job with more parts than fit, the layout search pushes a part that stays
            // out into the front of a sheet when it stalls and holds it there for a while. Whatever
            // that displaces, the result stays exact, deterministic and not below the constructions;
            // the waiting parts here have several copies each.
            Problem p;
            p.width = 20;
            p.height = 10;
            p.parts = {rectangle(12, 10), rectangle(9, 6), rectangle(4, 5), rectangle(7, 3), rectangle(3, 7)};
            p.quantities = {3, 3, 4, 3, 3};
            p.angles = {{0}, {0}, {0}, {0}, {0}};
            const auto area = [&](const Result& r) {
                double sum = 0;
                for (const auto& v : r.placements) {
                    const auto& o = p.parts[v.part].outer;
                    sum += (o[2].x - o[0].x) * (o[2].y - o[0].y);
                }
                return sum;
            };
            for (bool area_first : {false, true}) {
                auto c = cfg();
                c.max_sheets = 2;
                c.restarts = 2;
                c.area_first = area_first;
                auto before = solve(p, c, cancel);
                verify(p, c, before);
                c.layout_search = .5;
                c.layout_moves = 900;
                c.layout_force = 6;
                auto a = solve(p, c, cancel);
                verify(p, c, a);
                auto b = solve(p, c, cancel);
                require(a.layout_entries > 0, "no forced entry on a job with parts left over");
                require(area_first ? area(a) >= area(before) - 1e-9 : a.placements.size() >= before.placements.size(),
                        "layout search with forced entries fell below the constructions");
                require(a.placements.size() == b.placements.size(), "forced entry is not deterministic");
                for (std::size_t i = 0; i < a.placements.size(); ++i) {
                    const auto& x = a.placements[i];
                    const auto& y = b.placements[i];
                    require(
                        x.part == y.part && x.sheet == y.sheet && x.variant == y.variant && x.x == y.x && x.y == y.y,
                        "forced entry is not deterministic");
                }
            }
        }
        {
            // Large parts first: a bar of 12 x 1 fits a sheet of 10 x 10 only diagonally. With the four
            // usual rotations the two bars stay out. As large parts they get a grid of orientations, are
            // placed first, alone, and are kept while the squares fill the rest.
            Problem p;
            p.width = 10;
            p.height = 10;
            p.parts = {rectangle(12, 1), rectangle(2, 2)};
            p.quantities = {2, 6};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 2;
            c.rotations = 4;
            c.smart_orientations = false;
            c.area_first = true;
            c.layout_search = .5;
            c.layout_moves = 400;
            const auto bars = [](const Result& r) {
                int n = 0;
                for (const auto& v : r.placements) n += v.part == 0;
                return n;
            };
            auto before = solve(p, c, cancel);
            verify(p, c, before);
            require(bars(before) == 0 && before.large_requested == 0,
                    "a bar longer than the sheet was placed without a diagonal orientation");
            c.large_share = .1;
            auto a = solve(p, c, cancel);
            verify(p, c, a);
            auto b = solve(p, c, cancel);
            require(a.large_requested == 2 && a.large_placed == 2, "the first phase did not place the two large parts");
            require(bars(a) == 2, "the large parts were given up after the first phase");
            require(a.placements.size() > 2, "nothing was filled in beside the large parts");
            require(a.placements.size() == b.placements.size(), "large parts first is not deterministic");
            for (std::size_t i = 0; i < a.placements.size(); ++i) {
                const auto& x = a.placements[i];
                const auto& y = b.placements[i];
                require(x.part == y.part && x.sheet == y.sheet && x.variant == y.variant && x.x == y.x && x.y == y.y,
                        "large parts first is not deterministic");
            }
            // Without the layout search the option changes nothing: the constructions do not use the extra orientations.
            c.layout_search = 0;
            auto plain = solve(p, c, cancel);
            verify(p, c, plain);
            require(bars(plain) == 0 && plain.placements.size() == 6, "the constructions used an extra orientation");
        }
        {
            // The groups of the large parts. Six strips as wide as the sheet, two of height 3.9 and four of
            // height 2.9, on two sheets of 10 x 10. Largest first, the two high strips share a sheet and the
            // fourth low one stays out. One high and two low strips per sheet place all six: the first
            // phase finds that split by testing sets of strips on one sheet, before any move is made.
            Problem p;
            p.width = 10;
            p.height = 10;
            p.parts = {rectangle(10, 3.9), rectangle(10, 2.9)};
            p.quantities = {2, 4};
            auto c = cfg();
            c.max_sheets = 2;
            c.restarts = 1;
            c.rotations = 4;
            c.smart_orientations = false;
            c.layout_search = .5;
            c.layout_moves = 400;
            c.large_share = .1;
            auto r = solve(p, c, cancel);
            verify(p, c, r);
            require(r.large_requested == 6 && r.large_placed == 6,
                    "the sets of large parts were not chosen so that all of them fit");
            require(r.placements.size() == 6, "a strip was lost after the first phase");
            int high[2] = {0, 0};
            for (const auto& v : r.placements)
                if (v.part == 0) ++high[v.sheet];
            require(high[0] == 1 && high[1] == 1, "the two high strips share a sheet");
        }
        {
            // Aligned rotations: a bar drawn at 30 degrees fits a sheet of its own size only when its
            // single allowed orientation starts from its bounding rectangle.
            Problem p;
            p.width = 10.5;
            p.height = 2.5;
            const double a = .5235987755982988, ca = std::cos(a), sa = std::sin(a);
            Shape bar;
            for (auto q : std::vector<Point>{{0, 0}, {10, 0}, {10, 2}, {0, 2}})
                bar.outer.push_back({ca * q.x - sa * q.y, sa * q.x + ca * q.y});
            p.parts = {bar};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.rotations = 1;
            c.smart_orientations = false;
            require(solve(p, c, cancel).placements.empty(), "tilted bar should not fit unrotated");
            c.align_rotations = true;
            auto r = solve(p, c, cancel);
            verify(p, c, r);
            require(r.placements.size() == 1, "aligned rotation did not lay the bar flat");
            // Explicit angle lists are never changed.
            p.angles = {{0}};
            require(solve(p, c, cancel).placements.empty(), "an explicit angle list was realigned");
        }
        {
            // Quick start: the first layout a watcher sees after the first sheet holds every part, long before the beam search
            // would get there, and the search still ends with a layout that is at least as good.
            Problem p;
            p.width = 10;
            p.height = 10;
            p.parts = {rectangle(4, 3), rectangle(2, 2)};
            p.quantities = {8, 12};
            auto c = cfg();
            c.max_sheets = 4;
            c.restarts = 2;
            const auto calls = [&](Result& r) {
                int n = 0, full = 0;
                r = solve(p, c, cancel, [&](const std::vector<Placement>& v, const Geometry&) {
                    ++n;
                    if (!full && v.size() == 20) full = n;
                });
                return full;
            };
            Result plain, quick;
            const int before = calls(plain);
            c.quick_start = true;
            const int after = calls(quick);
            verify(p, c, quick);
            require(after > 0 && after <= c.max_sheets && after < before,
                    "the quick start gave no complete layout first");
            require(quick.placements.size() == 20 && quick.sheets <= plain.sheets,
                    "the quick start made the result worse");
        }
        {
            // The order of the parts is given. Loose: the small square fills the gap beside the first one. Strict: it does not
            // go back, a bar that fits nowhere opens no sheet, and a sheet is packed anew before it is closed.
            Problem p;
            p.width = 10;
            p.height = 10;
            p.parts = {rectangle(9, 9), rectangle(20, 1), rectangle(8, 8), rectangle(1, 1)};
            auto c = cfg();
            c.max_sheets = 4;
            c.restarts = 6;
            const auto sheets = [&](int order) {
                c.part_order = order;
                auto r = solve(p, c, cancel);
                verify(p, c, r);
                std::vector<int> at;
                for (auto n : quantities_of(p)) at.resize(at.size() + n, -1);
                std::vector<int> first(p.parts.size(), 0);
                for (std::size_t i = 1; i < first.size(); ++i) first[i] = first[i - 1] + quantities_of(p)[i - 1];
                for (const auto& v : r.placements) at[first[v.part] + v.copy] = v.sheet;
                return at;
            };
            require(sheets(1) == std::vector<int>{0, -1, 1, 0}, "loose order");
            require(sheets(2) == std::vector<int>{0, -1, 1, 1}, "strict order");
            p.parts = {rectangle(3, 3), rectangle(9.5, 6), rectangle(9, 9)};
            p.quantities = {2, 1, 1};
            require(sheets(2) == std::vector<int>{0, 0, 0, 1}, "strict order closed a sheet with room");
        }
        {
            // Regular rows: a sheet takes more U in rows of a part and its half turn than the constructions place, beside a
            // keep-out too. A part that may not turn stays as it is, and few copies get no rows.
            Problem p;
            p.width = 1000;
            p.height = 700;
            p.parts = {{{{0, 0}, {163, 0}, {163, 113}, {127, 113}, {127, 31}, {36, 31}, {36, 113}, {0, 113}}, {}},
                       rectangle(90, 40)};
            p.quantities = {60, 4};
            auto c = cfg();
            c.max_sheets = 1;
            c.restarts = 1;
            c.rotations = 4;
            c.scan_step = 33;
            c.beam_width = 1;
            c.branch_parts = 1;
            const auto placed = [&](bool rows) {
                c.rows = rows;
                auto r = solve(p, c, cancel);
                verify(p, c, r);
                return static_cast<int>(r.placements.size());
            };
            const int plain = placed(false), rows = placed(true);
            require(rows > plain, "no gain from regular rows");
            auto again = solve(p, c, cancel);
            require(static_cast<int>(again.placements.size()) == rows, "rows are not repeatable");
            p.defects = {{{{400, 300}, {500, 300}, {500, 380}, {400, 380}}, {}}};
            require(placed(true) >= placed(false), "rows beside a keep-out");
            p.angles = {{0}, {0}};
            c.rows = true;
            auto upright = solve(p, c, cancel);
            verify(p, c, upright);
            for (const auto& v : upright.placements)
                require(v.variant == 0 || v.part == 1, "a part that may not turn was turned");
        }
        std::cout << "constructive search contracts passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
