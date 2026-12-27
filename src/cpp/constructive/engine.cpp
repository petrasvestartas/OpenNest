#include "constructive.hpp"
#include "coverage_archive.hpp"
#include "variant_sampling.hpp"
#include "prefix_archive.hpp"
#include "sheet_patterns.hpp"
#include "search_extensions.hpp"
#include "layout_search.hpp"
#include "ordered_search.hpp"
#include "row_starts.hpp"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <mutex>
#include <numeric>
#include <random>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace constructive {
namespace {
using Clock = std::chrono::steady_clock;
struct Score {
    bool complete = false;
    int count = 0, sheets = 0;
    double area = 0, difficulty = 0, last_extent = 0, aggregate_extent = 0;
    double envelope_area = 0, envelope_perimeter = 0;
};
// Deliberate reconstruction choices, not recovered commercial numeric weights:
// completeness/count first, then covered area, stock count and reusable remnant.
bool better(const Score& a, const Score& b, bool area_first=false) {
    if (a.complete != b.complete) return a.complete;
    if (area_first && a.area != b.area) return a.area > b.area;
    if (a.count != b.count) return a.count > b.count;
    if (a.area != b.area) return a.area > b.area;
    if (a.sheets != b.sheets) return a.sheets < b.sheets;
    if (a.last_extent != b.last_extent) return a.last_extent < b.last_extent;
    if(a.aggregate_extent != b.aggregate_extent) return a.aggregate_extent < b.aggregate_extent;
    if(a.envelope_area != b.envelope_area) return a.envelope_area < b.envelope_area;
    return a.envelope_perimeter < b.envelope_perimeter;
}
struct State {
    std::vector<Placement> placed;
    std::vector<int> used;
    std::vector<char> blocked; // per part: no position found on the sheet being filled (monotone as it fills)
    double completion = -1;    // area on the sheet after a greedy completion of this state
};
bool same_layout(const State& a, const State& b) {
    if (a.placed.size() != b.placed.size()) return false;
    using Key = std::tuple<int,int,int,double,double>;
    auto keys = [](const State& state) {
        std::vector<Key> result;
        result.reserve(state.placed.size());
        for (const auto& p : state.placed) result.emplace_back(p.part,p.sheet,p.variant,p.x,p.y);
        std::sort(result.begin(), result.end());
        return result;
    };
    // Copy labels and insertion order don't create distinct geometric states.
    // Keep the first representative, preserving its contiguous copy identities.
    return keys(a) == keys(b);
}
struct Search {
    const Problem& problem;
    const Config& config;
    Geometry& geometry;
    const std::vector<int>& quantities;
    const std::vector<double>& difficulty;
    int requested;
    Stop stop;
    std::function<void(const State&)> publish;
    std::mt19937_64 rng;
    int strategy;
    std::vector<double> rank;
    std::function<void(const State&)> publish_prefix{};
    std::vector<double> blame{};                     // priority feedback snapshot, per part

    Score score(const State& state) const {
        Score s;
        s.count = static_cast<int>(state.placed.size());
        s.complete = s.count == requested;
        for (const auto& p : state.placed) s.sheets = std::max(s.sheets, p.sheet + 1);
        std::vector<double> xmax(s.sheets, 0), ymax(s.sheets, 0);
        std::vector<double> xmin(s.sheets,std::numeric_limits<double>::infinity()), ymin=xmin;
        for (const auto& p : state.placed) {
            const auto& v = geometry.variants()[p.variant];
            xmax[p.sheet] = std::max(xmax[p.sheet], p.x + v.bounds.max_x);
            ymax[p.sheet] = std::max(ymax[p.sheet], p.y + v.bounds.max_y);
            xmin[p.sheet] = std::min(xmin[p.sheet],p.x+v.bounds.min_x);
            ymin[p.sheet] = std::min(ymin[p.sheet],p.y+v.bounds.min_y);
        }
        for(std::size_t p=0;p<state.used.size();++p) if(state.used[p]>0) {
            s.area += state.used[p]*geometry.variants()[geometry.variants_for(static_cast<int>(p)).front()].area;
            s.difficulty += state.used[p]*difficulty[p];
        }
        for (int i = 0; i < s.sheets; ++i) {
            // A rectangle spanning the unused right or top edge is reusable stock.
            const double extent = config.pack_axis == 1 ? xmax[i] / problem.width :
                                  config.pack_axis == 2 ? ymax[i] / problem.height :
                                  std::min(xmax[i] / problem.width, ymax[i] / problem.height);
            s.aggregate_extent += extent;
            if (i + 1 == s.sheets) s.last_extent = extent;
            if(std::isfinite(xmin[i])) {
                const double width=xmax[i]-xmin[i],height=ymax[i]-ymin[i];
                s.envelope_area+=width*height/(problem.width*problem.height);
                s.envelope_perimeter+=2*(width+height)/(problem.width+problem.height);
            }
        }
        return s;
    }
    void initialize_rank() {
        rank.assign(problem.parts.size(), 0);
        std::uniform_real_distribution<double> jitter(.8, 1.2);
        for (std::size_t p = 0; p < rank.size(); ++p) {
            const auto& variants = geometry.variants_for(static_cast<int>(p));
            if (variants.empty()) continue;
            const auto& v = geometry.variants()[variants.front()];
            double shortest_long = std::numeric_limits<double>::infinity();
            double shortest_short = std::numeric_limits<double>::infinity();
            for (int vi : variants) {
                if (geometry.variants()[vi].extra) continue; // the constructions do not use the extra orientations of large parts
                const auto& b = geometry.variants()[vi].bounds;
                const double w = b.max_x - b.min_x, h = b.max_y - b.min_y;
                shortest_long = std::min(shortest_long, std::max(w, h));
                shortest_short = std::min(shortest_short, std::min(w, h));
            }
            const double area = v.area / (problem.width * problem.height);
            const double length = shortest_long / std::max(problem.width, problem.height);
            const double aspect = shortest_long / std::max(shortest_short, 1e-12);
            switch (strategy % 5) {
                case 0: rank[p] = area; break;
                case 1: rank[p] = length * (1 + std::log1p(aspect)); break;
                case 2: rank[p] = area * (1 + length); break;
                case 3: rank[p] = 1 / std::max(area, 1e-12); break;
                default: rank[p] = (area + length) * jitter(rng); break;
            }
            if (strategy >= 5) rank[p] *= jitter(rng);
        }
        detail::boost_rank(rank, blame, config.priority_feedback);
    }
    // Direction of the position scan. A strip is always packed away from the edge its length is
    // measured from: along x column by column from the left, along y row by row from the bottom.
    int direction() const {
        if (config.pack_axis == 1) return ((strategy % 4) & 2) | 4;
        if (config.pack_axis == 2) return (strategy % 4) & 1;
        return strategy % 4;
    }
    bool fits_bounds(int vi) const {
        const auto& b = geometry.variants()[vi].bounds;
        return b.max_x - b.min_x <= problem.width + 1e-9 &&
               b.max_y - b.min_y <= problem.height + 1e-9;
    }
    bool prefer_branch(const State& a,const State& b) const {
        // Public incumbent comparison stays count/area based. Within a worker,
        // equal-depth branches must honor its construction policy; otherwise
        // covered area silently defeats the long-part and small-part strategies.
        if(a.placed.size()!=b.placed.size()) return a.placed.size()>b.placed.size();
        double ar=0,br=0;
        for(std::size_t p=0;p<rank.size();++p) {
            ar+=a.used[p]*rank[p]; br+=b.used[p]*rank[p];
        }
        if(ar!=br) return ar>br;
        return better(score(a),score(b));
    }
    // Greedy completion of the sheet: one pass over the remaining parts in rank order, first
    // position of the packing direction, no branching. A part that fails once cannot fit later.
    State complete_greedily(State state,int sheet) {
        std::vector<int> order;
        for(std::size_t p=0;p<quantities.size();++p)if(state.used[p]<quantities[p])order.push_back(static_cast<int>(p));
        std::stable_sort(order.begin(),order.end(),[&](int a,int b){return rank[a]>rank[b];});
        double occupied=0;
        for(const auto& placed:state.placed)if(placed.sheet==sheet)occupied+=geometry.variants()[placed.variant].area;
        for(int part:order) {
            while(!stop()&&state.used[part]<quantities[part]&&!state.blocked[part]) {
                const auto& allowed=geometry.variants_for(part);
                if(allowed.empty()||geometry.variants()[allowed.front()].area>problem.width*problem.height-occupied){state.blocked[part]=1;break;}
                std::vector<int> fitting;
                for(int vi:allowed)if(fits_bounds(vi)&&!geometry.variants()[vi].extra)fitting.push_back(vi);
                bool found=false;
                for(int vi:detail::variant_order(fitting,config.variant_limit,strategy,static_cast<std::uint64_t>(config.seed))) {
                    const auto positions=geometry.positions(vi,state.placed,sheet,direction(),1,stop);
                    if(positions.empty())continue;
                    state.placed.push_back({part,state.used[part]++,sheet,vi,positions.front().x,positions.front().y});
                    occupied+=geometry.variants()[vi].area;found=true;break;
                }
                if(!found)state.blocked[part]=1;
            }
        }
        state.completion=occupied;
        return state;
    }
    State fill_sheet(State initial, int sheet) {
        initial.blocked.assign(quantities.size(), 0);
        std::vector<State> beam{initial};
        State best = initial;
        Score best_score = score(best);
        while (!stop()) {
            std::vector<State> pool; // rollout mode: all children of this depth
            std::vector<State> next;
            // Retain only a bounded beam while expanding; don't materialize all branches.
            const auto retain = [&](State candidate) {
                const Score cs = score(candidate);
                if (config.area_first && cs.area != best_score.area ? cs.area > best_score.area : prefer_branch(candidate,best)) {
                    best = candidate;
                    best_score = cs;
                }
                for (const auto& existing : next) if (same_layout(existing, candidate)) return;
                publish(candidate); // retain diverse valid partials, not only count-rich states
                next.push_back(std::move(candidate));
                std::stable_sort(next.begin(), next.end(), [&](const State& a, const State& b) {
                    return prefer_branch(a,b);
                });
                if (next.size() > static_cast<std::size_t>(config.beam_width)) next.resize(config.beam_width);
            };
            for (const auto& state : beam) {
                if (stop()) break;
                std::vector<int> order;
                for (std::size_t p = 0; p < quantities.size(); ++p)
                    if (state.used[p] < quantities[p]) order.push_back(static_cast<int>(p));
                std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return rank[a] > rank[b]; });
                int eligible = 0;
                double occupied_area=0;
                for(const auto& placed:state.placed) if(placed.sheet==sheet)
                    occupied_area+=geometry.variants()[placed.variant].area;
                const double free_area=problem.width*problem.height-occupied_area;
                const double area_tolerance=std::max(1.,problem.width*problem.height)*1e-10;
                std::vector<State> children;
                std::vector<int> failed;
                for (int part : order) {
                    if (stop()) break;
                    const auto& allowed=geometry.variants_for(part);
                    if(allowed.empty()) continue;
                    if(config.skip_known_failures && state.blocked[part]) continue;
                    // Necessary material-area bound only. Do not subtract defect
                    // areas (they can overlap), or infer impossibility from a
                    // heuristic positions() query returning empty.
                    if(geometry.variants()[allowed.front()].area>free_area+area_tolerance) continue;
                    bool found = false;
                    std::vector<int> fitting;
                    for(int vi:geometry.variants_for(part)) if(fits_bounds(vi)&&!geometry.variants()[vi].extra) fitting.push_back(vi);
                    const auto variants=detail::variant_order(fitting,config.variant_limit,strategy,
                                                              static_cast<std::uint64_t>(config.seed));
                    const std::size_t sampled=std::min(variants.size(),static_cast<std::size_t>(config.variant_limit));
                    for (std::size_t vindex=0;vindex<variants.size();++vindex) {
                        if (stop()) break;
                        // A successful sampled set bounds expensive geometry queries.
                        // If all sampled orientations fail, exhaust the allowed tail.
                        if(vindex==sampled && found) break;
                        const int vi=variants[vindex];
                        auto positions = geometry.positions(vi, state.placed, sheet, direction(),
                                                            config.position_limit, stop);
                        for (Point pos : positions) {
                            if (stop()) break;
                            State candidate = state;
                            candidate.placed.push_back({part, candidate.used[part]++, sheet, vi, pos.x, pos.y});
                            children.push_back(std::move(candidate));
                            found = true;
                        }
                    }
                    if (!found && !stop() && config.skip_known_failures) {
                        // Obstacles only accumulate while a sheet fills, so a part with no
                        // position now has none in any descendant state either.
                        failed.push_back(part);
                    }
                    // Unplaceable/oversized parts don't consume branching slots. Every
                    // remaining part is eventually tried when higher-ranked parts cannot fit.
                    if (found && ++eligible >= config.branch_parts) break;
                }
                for (auto& child : children) {
                    for (int part : failed) child.blocked[part] = 1;
                    if (config.completion_guide) pool.push_back(std::move(child));
                    else retain(std::move(child));
                }
            }
            if (config.completion_guide) {
                // Select by a global estimate: the area a greedy completion of each child reaches on this
                // sheet (Bennell & Song 2010). The completions are layouts too, so the best one is kept.
                std::stable_sort(pool.begin(), pool.end(), [&](const State& a, const State& b) { return prefer_branch(a,b); });
                std::vector<State> kept;
                for (auto& candidate : pool) {
                    if (kept.size() >= static_cast<std::size_t>(2 * config.beam_width)) break;
                    bool duplicate = false;
                    for (const auto& existing : kept) if (same_layout(existing, candidate)) { duplicate = true; break; }
                    if (!duplicate) kept.push_back(std::move(candidate));
                }
                pool.clear();
                for (auto& candidate : kept) {
                    if (stop()) break;
                    State finished = complete_greedily(candidate, sheet);
                    candidate.completion = finished.completion;
                    const Score fs = score(finished);
                    // The completion with the least waste on this sheet is the result (ties: the usual order).
                    if (fs.area != best_score.area ? fs.area > best_score.area : prefer_branch(finished,best)) {
                        best = finished; best_score = fs;
                    }
                    publish(finished);
                }
                std::stable_sort(kept.begin(), kept.end(), [](const State& a, const State& b) { return a.completion > b.completion; });
                if (kept.size() > static_cast<std::size_t>(config.beam_width)) kept.resize(config.beam_width);
                next = std::move(kept);
            }
            if (next.empty()) break;
            beam = std::move(next);
            if (best_score.complete) break;
        }
        return best;
    }
    State construct(State state, int first_sheet) {
        const auto construction_start=Clock::now();
        const char* trace_env=std::getenv("NC_TRACE");
        const bool trace=trace_env && std::atoi(trace_env)!=0;
        int sheet = first_sheet;
        for (; sheet < config.max_sheets && !stop(); ++sheet) {
            const std::size_t before = state.placed.size();
            const bool had_items = std::any_of(state.placed.begin(), state.placed.end(),
                                               [sheet](const Placement& p) { return p.sheet == sheet; });
            state = fill_sheet(std::move(state), sheet);
            if(!stop() && state.placed.size()>before && publish_prefix)publish_prefix(state);
            if(trace) {
                const auto value=score(state);
                std::fprintf(stderr,"[nc-sheet] strategy=%d sheet=%d added=%zu cumulative=%zu/%d area_sheets=%.6f construction_elapsed=%.3f stopped=%d\n",
                    strategy,sheet,state.placed.size()-before,state.placed.size(),requested,
                    value.area/(problem.width*problem.height),
                    std::chrono::duration<double>(Clock::now()-construction_start).count(),stop()?1:0);
            }
            if (state.placed.size() == static_cast<std::size_t>(requested)) break;
            // Identical rectangular stocks/defects: failing on an empty sheet cannot
            // be cured by opening another identical empty sheet.
            if (state.placed.size() == before && !had_items) break;
        }
        publish(state);
        return state;
    }
    // Every sheet by complete_greedily(): one position query per placed copy instead of a beam of branches.
    void construct_quickly(const std::function<void(const State&)>& show) {
        State state; state.used.assign(quantities.size(), 0);
        for (int sheet = 0; sheet < config.max_sheets && !stop(); ++sheet) {
            const std::size_t before = state.placed.size();
            state.blocked.assign(quantities.size(), 0);
            state = complete_greedily(std::move(state), sheet);
            if (state.placed.size() == before) break;
            show(state);
            if (state.placed.size() == static_cast<std::size_t>(requested)) break;
        }
    }
    // Whole layouts whose sheets start with regular rows of the parts of which there are many: a full sheet of rows, 8 and 6
    // tenths of one, along both sides. The other parts, and the copies that are left, go around them.
    void construct_rows() {
        detail::RowStarts rows(problem, config, geometry, quantities);
        for (int tenths : {10, 8, 6})
            for (const bool upwards : {false, true}) {
                if (!rows.any() || stop()) return;
                State state; state.used.assign(quantities.size(), 0);
                for (int sheet = 0; sheet < config.max_sheets && !stop(); ++sheet) {
                    const std::size_t before = state.placed.size();
                    rows.lay(state.placed, state.used, sheet, tenths, upwards);
                    state.blocked.assign(quantities.size(), 0);
                    state = complete_greedily(std::move(state), sheet);
                    if (state.placed.size() == before) break;
                    publish(state);
                    if (state.placed.size() == static_cast<std::size_t>(requested)) break;
                }
            }
    }
    void compact(State& state, int immutable_sheets) {
        if (state.placed.empty() || stop()) return;
        int last = 0;
        for (const auto& p : state.placed) last = std::max(last, p.sheet);
        if (last < immutable_sheets) return;
        // Two bounded coordinate-descent passes; other sheets stay untouched.
        for (int pass = 0; pass < 2 && !stop(); ++pass) {
            bool improved = false;
            for (std::size_t i = 0; i < state.placed.size() && !stop(); ++i) {
                const Placement old = state.placed[i];
                if (old.sheet != last) continue;
                std::vector<Placement> others = state.placed;
                others.erase(others.begin() + i);
                Score current = score(state);
                Placement chosen = old;
                for (int vi : geometry.variants_for(old.part)) {
                    if (stop()) break;
                    if (!fits_bounds(vi) || geometry.variants()[vi].extra) continue;
                    for (Point pos : geometry.positions(vi, others, last, config.pack_axis == 1 ? 4 : 0, config.position_limit, stop)) {
                        if (stop()) break;
                        state.placed[i] = {old.part, old.copy, last, vi, pos.x, pos.y};
                        const Score candidate = score(state);
                        if (better(candidate, current)) { chosen = state.placed[i]; current = candidate; improved = true; }
                    }
                }
                state.placed[i] = chosen;
            }
            publish(state);
            if (!improved) break;
        }
    }
};
struct HolePass { int moves = 0, added = 0; };  // parts moved into holes; parts that were left out and found a place
// A part on open ground moves into a free hole of another part (the largest such part first, the smallest hole
// that holds it), and the parts left out are tried again on the ground this frees. A sheet that loses all its
// parts is closed and the later ones move up. With an order of parts a part stays on its sheet and nothing is added.
HolePass fill_holes(Geometry& geometry, const Config& config, const std::vector<int>& quantities, State& state, const Stop& stop) {
    HolePass pass;
    auto& placed = state.placed;
    int sheets = 0;
    for (const auto& p : placed) sheets = std::max(sheets, p.sheet + 1);
    std::vector<std::size_t> order(placed.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return geometry.variants()[placed[a].variant].area > geometry.variants()[placed[b].variant].area; });
    for (std::size_t index : order) {
        if (stop()) break;
        const Placement p = placed[index];
        std::vector<Placement> others;
        others.reserve(placed.size());
        for (std::size_t j = 0; j < placed.size(); ++j) if (j != index) others.push_back(placed[j]);
        if (geometry.in_hole(p.variant, {p.x, p.y}, others, p.sheet)) continue;
        bool moved = false;
        for (int k = 0; k < sheets && !moved; ++k) {
            const int sheet = k == 0 ? p.sheet : (k <= p.sheet ? k - 1 : k);   // the part's own sheet first
            if (config.part_order && sheet != p.sheet) continue;
            for (int vi : geometry.variants_for(p.part)) {
                if (geometry.variants()[vi].extra) continue;
                const auto at = geometry.positions(vi, others, sheet, 16, 1, stop);
                if (at.empty()) continue;
                placed[index] = Placement{p.part, p.copy, sheet, vi, at.front().x, at.front().y};
                ++pass.moves; moved = true; break;
            }
        }
    }
    if (pass.moves > 0 && !config.part_order) {
        std::vector<std::vector<bool>> have;
        for (int q : quantities) have.emplace_back(q, false);
        for (const auto& p : placed) have[p.part][p.copy] = true;
        std::vector<std::pair<int,int>> waiting;
        for (std::size_t part = 0; part < have.size(); ++part)
            for (std::size_t copy = 0; copy < have[part].size(); ++copy)
                if (!have[part][copy]) waiting.emplace_back(static_cast<int>(part), static_cast<int>(copy));
        std::stable_sort(waiting.begin(), waiting.end(), [&](const std::pair<int,int>& a, const std::pair<int,int>& b) {
            return geometry.variants()[geometry.variants_for(a.first).front()].area >
                   geometry.variants()[geometry.variants_for(b.first).front()].area; });
        for (const auto& w : waiting) {
            bool added = false;
            for (int sheet = 0; sheet < sheets && !added && !stop(); ++sheet)
                for (int vi : geometry.variants_for(w.first)) {
                    if (geometry.variants()[vi].extra) continue;
                    const auto at = geometry.positions(vi, placed, sheet, config.pack_axis == 1 ? 4 : 0, 1, stop);
                    if (at.empty()) continue;
                    placed.push_back(Placement{w.first, w.second, sheet, vi, at.front().x, at.front().y});
                    ++state.used[w.first];
                    ++pass.added; added = true; break;
                }
        }
        // A sheet that lost all its parts: the later ones move up.
        std::vector<int> count(static_cast<std::size_t>(sheets), 0), name(static_cast<std::size_t>(sheets), 0);
        for (const auto& p : placed) ++count[static_cast<std::size_t>(p.sheet)];
        int next_name = 0;
        for (int sheet = 0; sheet < sheets; ++sheet) { name[static_cast<std::size_t>(sheet)] = next_name; if (count[static_cast<std::size_t>(sheet)] > 0) ++next_name; }
        for (auto& p : placed) p.sheet = name[static_cast<std::size_t>(p.sheet)];
    }
    return pass;
}
// Options of the layout search for this configuration. The NC_LS_* variables are experiment switches and no
// part of the interface (research/solvers/constructive.md lists them).
detail::LayoutSearch::Options layout_options(const Config& config, bool trace) {
    detail::LayoutSearch::Options options;
    options.directions = config.pack_axis == 1 ? std::vector<int>{4} :
                         config.pack_axis == 2 ? std::vector<int>{0} : std::vector<int>{0, 4};
    options.variant_rule = config.layout_rule;
    options.corners = config.pack_axis == 1 ? std::vector<int>{4, 6} :
                      config.pack_axis == 2 ? std::vector<int>{0, 1} : std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7};
    if (config.layout_force >= 0) options.force = config.layout_force;
    options.trace = trace;
    // Experiment switches (not part of the interface).
    if (const char* v = std::getenv("NC_LS_SQUARES")) options.square_weight = std::atof(v);
    if (const char* v = std::getenv("NC_LS_CERT")) options.certificates = std::atoi(v) != 0;
    if (const char* v = std::getenv("NC_LS_FASTQ")) options.corner_query = std::atoi(v) != 0;
    if (const char* v = std::getenv("NC_LS_KICK")) options.kick = std::atof(v);
    if (const char* v = std::getenv("NC_LS_FOLLOW")) options.follow = std::atof(v);
    if (const char* v = std::getenv("NC_LS_WISH")) { options.wish_turn = std::atof(v); options.wish_corner = options.wish_turn / 2; }
    if (const char* v = std::getenv("NC_LS_TURN")) options.weight_turn = std::atof(v);
    if (const char* v = std::getenv("NC_LS_CORNER")) options.weight_corner = std::atof(v);
    if (const char* v = std::getenv("NC_LS_STARTS")) options.starts = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_RANK")) options.start_rank = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_HOLD")) options.hold = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_FORCE")) options.force = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_VARIANTS")) options.variants = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_RICH")) options.rich_choice = std::atoi(v) != 0;
    if (const char* v = std::getenv("NC_LS_TEMPERATURE")) options.temperature = std::atof(v);
    if (const char* v = std::getenv("NC_LS_COOLING")) options.cooling = std::atof(v);
    if (const char* v = std::getenv("NC_LS_PATIENCE")) options.patience = std::atoi(v);
    if (const char* v = std::getenv("NC_LS_DIRECTIONS")) {
        options.directions.clear();
        for (const char* c = v; *c; ++c) if (*c >= '0' && *c <= '7') options.directions.push_back(*c - '0');
    }
    return options;
}
// The layout that leaves the solver is tested once more, copy by copy, with the exact material test: whatever the
// search kept in its books, no copy is given out twice, on a sheet that does not exist, or overlapping another.
std::vector<Placement> verified_layout(const std::vector<Placement>& placed, const std::vector<int>& quantities,
                                       const Config& config, const Geometry& geometry) {
    std::vector<Placement> verified;
    std::vector<std::vector<bool>> copies;
    for (int q : quantities) copies.emplace_back(q, false);
    for (const auto& p : placed) {
        if (p.part < 0 || p.part >= static_cast<int>(quantities.size()) || p.copy < 0 ||
            p.copy >= quantities[p.part] || copies[p.part][p.copy] || p.sheet < 0 || p.sheet >= config.max_sheets ||
            p.variant < 0 || p.variant >= static_cast<int>(geometry.variants().size()) ||
            geometry.variants()[p.variant].part != p.part || !geometry.valid(p.variant, {p.x,p.y}, verified, p.sheet))
            throw std::runtime_error("constructive final snapshot verification failed");
        copies[p.part][p.copy] = true;
        verified.push_back(p);
    }
    return verified;
}
}

// Without a time limit the layout must not depend on the number of threads or on which of them is faster. Iterations read what
// earlier ones found, so what they find is published in their order: the iteration in turn publishes at once, a later one that
// runs beside it keeps its layouts until it is in turn. An odd iteration starts from the layouts before it and waits for them,
// an even one starts from nothing and does not. With a time limit nobody waits.
class Turns {
public:
    Turns(int count, bool in_order, const Stop& stop) : in_order_(in_order), count_(count), done_(in_order ? static_cast<std::size_t>(count) : 0, 0), stop_(stop) {}
    // The next iteration to run, or -1. `free`: whether it may start before the earlier ones are done.
    template<class Free> int next(const Free& free) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!in_order_) return given_ < count_ ? given_++ : -1;
        while (!stop_()) {
            while (given_ < count_ && done_[given_] != 0) ++given_;
            if (given_ == count_) return -1;
            for (int i = given_; i < std::min(count_, given_ + 64); ++i)      // no thread is further ahead
                if (done_[i] == 0 && (i == turn_ || free(i))) { done_[i] = 1; return i; }
            changed_.wait_for(lock, std::chrono::milliseconds(20));
        }
        return -1;
    }
    // For `free`: whether iteration i is done and all before it.
    bool after(int i) const { return i < turn_; }
    bool in_turn(int i) { std::lock_guard<std::mutex> lock(mutex_); return !in_order_ || i == turn_; }
    // Until iteration i is in turn or the solve is stopped.
    void wait(int i) {
        std::unique_lock<std::mutex> lock(mutex_);
        while (in_order_ && i != turn_ && !stop_()) changed_.wait_for(lock, std::chrono::milliseconds(20));
    }
    void finish(int i) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!in_order_) return;
        done_[i] = 2;
        while (turn_ < count_ && done_[turn_] == 2) ++turn_;
        changed_.notify_all();
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool in_order_;
    int count_, given_ = 0, turn_ = 0;
    std::vector<char> done_;        // 0 open, 1 given to a thread, 2 done
    const Stop& stop_;
};

Result solve(const Problem& problem, const Config& config, std::atomic<bool>& cancelled, const Watch& new_best) {
    const auto start = Clock::now();
    if (!(problem.width > 0) || !(problem.height > 0) || config.beam_width < 1 ||
        config.branch_parts < 1 || config.position_limit < 1 || config.variant_limit < 1 || config.max_sheets < 0 ||
        config.restarts < 0 || config.workers < 1 || config.time_limit < 0 ||
        config.pack_axis < 0 || config.pack_axis > 2 || !(config.layout_search >= 0) || config.layout_search > 1 ||
        config.layout_moves < 0 || !(config.large_time >= 0) || config.large_time > 1 ||
        config.part_order < 0 || config.part_order > 2)
        throw std::invalid_argument("invalid constructive search configuration");
    std::vector<int> quantities(problem.parts.size(), 1);
    if (!problem.quantities.empty()) {
        if (problem.quantities.size() != quantities.size()) throw std::invalid_argument("quantity count mismatch");
        quantities = problem.quantities;
    }
    long long total = 0;
    for (int q : quantities) { if (q < 0) throw std::invalid_argument("negative quantity"); total += q; }
    if (total > std::numeric_limits<int>::max()) throw std::invalid_argument("too many copies");
    const int requested = static_cast<int>(total);
    Geometry geometry(problem, config);
    std::vector<double> difficulty(problem.parts.size(),0);
    for (std::size_t p=0;p<difficulty.size();++p) {
        double longest=std::numeric_limits<double>::infinity(), shortest=longest;
        for(int vi:geometry.variants_for(static_cast<int>(p))) {
            if(geometry.variants()[vi].extra)continue;
            const auto& b=geometry.variants()[vi].bounds;
            longest=std::min(longest,std::max(b.max_x-b.min_x,b.max_y-b.min_y));
            shortest=std::min(shortest,std::min(b.max_x-b.min_x,b.max_y-b.min_y));
        }
        if(std::isfinite(longest)) difficulty[p]=longest/std::max(problem.width,problem.height)*
            (1+std::log1p(longest/std::max(shortest,1e-12)));
    }
    std::vector<double> blame(problem.parts.size(), 0);
    std::atomic<bool> abort{false};
    // With a layout search the constructions own the first part of the time limit.
    // The pass that moves parts into holes after the search has its share of the time limit, so that the
    // solve ends inside it. Without holes that some part fits the search keeps all of it.
    const double hole_share = config.fill_holes && config.hole_places && config.time_limit > 0 && geometry.fills_holes() ?
        std::min(2.0, std::max(0.05, 0.05 * config.time_limit)) : 0;
    // Seconds after which the search ends. The layout search sets it later, when it knows how long the pass takes.
    std::atomic<double> search_limit{config.time_limit - hole_share};
    const double construction_limit = config.layout_search > 0 ?
        config.time_limit * std::max(0., 1 - config.layout_search) : search_limit.load();
    std::atomic<bool> searching{false};
    const Stop stop = [&] {
        if (cancelled.load(std::memory_order_relaxed) || abort.load(std::memory_order_relaxed)) return true;
        if (!(config.time_limit > 0)) return false;
        return std::chrono::duration<double>(Clock::now() - start).count() >=
            (searching.load(std::memory_order_relaxed) ? search_limit.load(std::memory_order_relaxed) : construction_limit);
    };
    State incumbent; incumbent.used.assign(quantities.size(), 0);
    Score incumbent_score;
    incumbent_score.complete = requested == 0;
    // The quick layout is shown until the search has a better one. The search never sees it: as a start it is complete but
    // plain, and hides a partial layout that the search would do better with.
    State quick; Score quick_score;
    std::mutex best_mutex, error_mutex;
    detail::CoverageArchive<State> archive(8);
    detail::PrefixArchive<State> prefixes(config.max_sheets);
    std::vector<double> part_areas(problem.parts.size(),0);
    for(std::size_t p=0;p<part_areas.size();++p)
        if(!geometry.variants_for(static_cast<int>(p)).empty())
            part_areas[p]=geometry.variants()[geometry.variants_for(static_cast<int>(p)).front()].area;
    detail::SheetPatterns sheet_patterns(quantities,part_areas,difficulty);
    std::size_t new_patterns=0;
    std::atomic<bool> combining{false};
    std::exception_ptr error;
    std::atomic<int> iterations{0};
    const bool in_order = !(config.time_limit > 0);
    Turns turns(config.restarts, in_order, stop);
    std::atomic<int> tail_rebuilds{0}, retained_sheets{0};
    std::atomic<int> refill_added{0};
    const char* trace_env = std::getenv("NC_TRACE");
    const bool trace = trace_env && std::atoi(trace_env) != 0;
    auto last_trace = start - std::chrono::seconds(2);
    auto publish = [&](const State& state) {
        Search measure{problem, config, geometry, quantities, difficulty, requested, stop, {}, {}, 0, {}};
        const Score value = measure.score(state);
        std::lock_guard<std::mutex> lock(best_mutex);
        archive.insert({value.complete,value.count,value.sheets,value.area,value.difficulty,value.last_extent},state);
        if (better(value, incumbent_score, config.area_first)) {
            incumbent = state; incumbent_score = value;
            if (new_best && !better(quick_score, value, config.area_first)) new_best(incumbent.placed, geometry);
            const auto now = Clock::now();
            if (trace && now - last_trace >= std::chrono::seconds(1)) {
                last_trace = now;
                const auto cache = geometry.stats();
                std::fprintf(stderr,"[nc] iter=%d best=%d/%d sheets=%d elapsed=%.3f cache=%llu/%llu\n",
                    iterations.load(),value.count,requested,value.sheets,
                    std::chrono::duration<double>(now-start).count(),
                    static_cast<unsigned long long>(cache.hits),static_cast<unsigned long long>(cache.misses));
            }
        }
    };
    const auto show_quick = [&](const State& state) {
        Search measure{problem, config, geometry, quantities, difficulty, requested, stop, {}, {}, 0, {}};
        const Score value = measure.score(state);
        std::lock_guard<std::mutex> lock(best_mutex);
        if (!better(value, quick_score, config.area_first)) return;
        quick = state; quick_score = value;
        if (new_best && better(value, incumbent_score, config.area_first)) new_best(quick.placed, geometry);
    };
    const auto recombine = [&](bool force) {
        if(stop()||combining.exchange(true))return;
        struct Reset {std::atomic<bool>& flag;~Reset(){flag.store(false);}} reset{combining};
        std::unique_ptr<detail::SheetPatterns> snapshot;
        {
            std::lock_guard<std::mutex> lock(best_mutex);
            if(new_patterns==0 || (!force && new_patterns<8))return;
            snapshot=std::make_unique<detail::SheetPatterns>(sheet_patterns);
            new_patterns=0;
        }
        // Combinatorial search runs outside the publication lock and consumes
        // the same global cancellation/time budget as geometric construction.
        const auto combinations=snapshot->combine(config.max_sheets,stop);
        for(const auto& combination:combinations.candidates) {
            State composed;composed.used=combination.used;composed.placed=snapshot->compose(combination);
            publish(composed);
            if(combination.patterns.size()<static_cast<std::size_t>(config.max_sheets)) {
                Search measure{problem,config,geometry,quantities,difficulty,requested,stop,{},{},0,{}};
                const Score value=measure.score(composed);
                std::lock_guard<std::mutex> lock(best_mutex);
                prefixes.insert(true,{value.complete,value.count,value.sheets,value.area,value.difficulty,value.last_extent},
                                composed.used,composed);
            }
        }
        if(trace)std::fprintf(stderr,"[nc-patterns] pool=%zu attempts=%zu offers=%zu stopped=%d\n",
            snapshot->patterns().size(),combinations.attempts,combinations.candidates.size(),combinations.stopped?1:0);
    };
    auto publish_prefix = [&](const State& state) {
        Search measure{problem, config, geometry, quantities, difficulty, requested, stop, {}, {}, 0, {}};
        const Score value=measure.score(state);
        {
            std::lock_guard<std::mutex> lock(best_mutex);
            prefixes.insert(true,{value.complete,value.count,value.sheets,value.area,value.difficulty,value.last_extent},state.used,state);
            if(sheet_patterns.insert(true,state.placed,value.sheets-1))++new_patterns;
        }
        recombine(false);
    };
    // What an iteration publishes: at once, or when it is its turn.
    struct Findings {
        Turns& turns;
        int iteration;
        const std::function<void(const State&)> layout, prefix;
        std::vector<std::pair<State, bool>> waiting;
        std::size_t kept = 0;
        void add(const State& state, bool is_prefix) {
            if (!waiting.empty() || !turns.in_turn(iteration)) {
                waiting.emplace_back(state, is_prefix);
                kept += state.placed.size() * sizeof(Placement) + sizeof(State);
                if (kept < (std::size_t{1} << 27) && !turns.in_turn(iteration)) return;     // no more than 128 MB
                turns.wait(iteration);
                flush();
                return;
            }
            (is_prefix ? prefix : layout)(state);
        }
        void flush() {
            for (const auto& [state, is_prefix] : waiting) (is_prefix ? prefix : layout)(state);
            waiting.clear();
            kept = 0;
        }
        void end() { if (!waiting.empty()) { turns.wait(iteration); flush(); } turns.finish(iteration); }
    };
    auto worker = [&] {
        try {
            while (!stop()) {
                const int iteration = requested == 0 ? -1 : turns.next([&](int i) { return i % 2 == 0 && !(config.priority_feedback > 0); });
                if (iteration < 0) break;
                iterations.fetch_add(1);
                Findings findings{turns, iteration, publish, publish_prefix, {}};
                const auto found = [&](const State& state) { findings.add(state, false); };
                const auto found_prefix = [&](const State& state) { findings.add(state, true); };
                Search search{problem, config, geometry, quantities, difficulty, requested, stop, found,
                    std::mt19937_64(static_cast<std::uint64_t>(config.seed) + 0x9e3779b97f4a7c15ULL * iteration), iteration, {}};
                if (config.priority_feedback > 0) { std::lock_guard<std::mutex> lock(best_mutex); search.blame = blame; }
                search.initialize_rank();
                if (config.quick_start && iteration == 0) search.construct_quickly(show_quick);
                if (config.rows && iteration == 0) search.construct_rows();
                search.publish_prefix=found_prefix;
                State seed; seed.used.assign(quantities.size(), 0);
                int first_sheet = 0;
                bool rebuilt_worst = false;
                if (config.rebuild_worst && iteration % 4 == 3) {
                    // Ruin and recreate: keep the densest sheets of the incumbent, whatever their
                    // position (identical stock), and rebuild the one or two emptiest with the rest.
                    std::lock_guard<std::mutex> lock(best_mutex);
                    if (incumbent_score.sheets >= 2) {
                        std::vector<double> fill(incumbent_score.sheets, 0);
                        for (const auto& p : incumbent.placed) fill[p.sheet] += geometry.variants()[p.variant].area;
                        const int destroy = std::min(incumbent_score.sheets - 1, 1 + (iteration / 4) % 2);
                        const int keep = incumbent_score.sheets - destroy;
                        const auto label = detail::keep_densest(fill, destroy);
                        seed.placed.clear();
                        for (auto p : incumbent.placed) if (label[p.sheet] >= 0) { p.sheet = label[p.sheet]; seed.placed.push_back(p); }
                        std::stable_sort(seed.placed.begin(), seed.placed.end(),
                                         [](const Placement& a, const Placement& b) { return a.sheet < b.sheet; });
                        // Copy labels stay unique because the kept placements are a subset of a valid layout,
                        // but later copies must not collide with them: renumber per part.
                        std::fill(seed.used.begin(), seed.used.end(), 0);
                        for (auto& p : seed.placed) p.copy = seed.used[p.part]++;
                        first_sheet = keep;
                        rebuilt_worst = true;
                        tail_rebuilds.fetch_add(1); retained_sheets.fetch_add(keep);
                    }
                }
                if (!rebuilt_worst && iteration % 2 == 1) {
                    std::lock_guard<std::mutex> lock(best_mutex);
                    std::vector<std::size_t> available;
                    for(std::size_t level=0;level<prefixes.levels().size();++level)
                        if(!prefixes.levels()[level].entries().empty())available.push_back(level);
                    if(!available.empty()) {
                        const auto level=available[(static_cast<std::uint64_t>(config.seed)+iteration/2)%available.size()];
                        const auto& entries=prefixes.levels()[level].entries();
                        std::size_t chosen=search.rng()%entries.size();
                        if((iteration/2)%2==0)
                            chosen=static_cast<std::size_t>(std::max_element(entries.begin(),entries.end(),
                                [](const auto& a,const auto& b){return a.metric.area<b.metric.area;})-entries.begin());
                        seed=entries[chosen].payload.state;
                        first_sheet=static_cast<int>(level)+1;
                        tail_rebuilds.fetch_add(1);retained_sheets.fetch_add(first_sheet);
                    } else {
                    seed = archive.entries().empty() ? incumbent :
                        archive.entries()[search.rng()%archive.entries().size()].payload;
                    int sheet_count = 0;
                    for (const auto& p : seed.placed) sheet_count = std::max(sheet_count, p.sheet + 1);
                    if (sheet_count > 1) {
                        // CNS ReducedSolution retains complete nesting/sheet records.
                        // Keep a nonempty proper prefix; never reopen its last sheet.
                        first_sheet = 1 + static_cast<int>(search.rng() % (sheet_count - 1));
                        tail_rebuilds.fetch_add(1);
                        retained_sheets.fetch_add(first_sheet);
                        seed.placed.erase(std::remove_if(seed.placed.begin(), seed.placed.end(),
                            [first_sheet](const Placement& p) { return p.sheet >= first_sheet; }), seed.placed.end());
                        std::fill(seed.used.begin(), seed.used.end(), 0);
                        for (const auto& p : seed.placed) ++seed.used[p.part];
                    } else {
                        seed.placed.clear();
                        std::fill(seed.used.begin(), seed.used.end(), 0);
                    }
                    }
                }
                const auto preserved = seed.placed;
                State result = search.construct(std::move(seed), first_sheet);
                search.compact(result, first_sheet);
                if(!stop() && result.placed.size()<static_cast<std::size_t>(requested) && !result.placed.empty()) {
                    int last=0;for(const auto& p:result.placed)last=std::max(last,p.sheet);
                    if(last>=first_sheet) {
                        const auto before=result.placed.size();
                        result=search.fill_sheet(std::move(result),last);
                        refill_added.fetch_add(static_cast<int>(result.placed.size()-before));
                        found(result);
                        if(!stop())found_prefix(result);
                    }
                }
                if (config.priority_feedback > 0 && !stop()) {
                    std::lock_guard<std::mutex> lock(best_mutex);
                    for (std::size_t p = 0; p < blame.size(); ++p)
                        if (result.used[p] < quantities[p]) blame[p] += 1;
                }
                if (result.placed.size() < preserved.size()) throw std::logic_error("lost retained sheet prefix");
                for (std::size_t i=0; i<preserved.size(); ++i) {
                    const auto& a=preserved[i]; const auto& b=result.placed[i];
                    if (a.part!=b.part || a.copy!=b.copy || a.sheet!=b.sheet || a.variant!=b.variant || a.x!=b.x || a.y!=b.y)
                        throw std::logic_error("modified retained sheet prefix");
                }
                findings.end();
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(error_mutex);
            if (!error) error = std::current_exception();
            abort.store(true);
        }
    };
    // The order of the parts is given: nothing of the search above keeps it, so it has its own. In order an iteration starts
    // from the best layout after the last but one before it, so two threads have work: of the even and of the odd iterations.
    std::vector<Placement> best_after[2];
    auto ordered_worker = [&](int index) {
        try {
            detail::OrderedSearch search(problem, config, geometry, quantities, stop,
                static_cast<std::uint64_t>(config.seed) * 0x9e3779b97f4a7c15ULL + 0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(index + 1));
            while (!stop()) {
                const int iteration = requested == 0 ? -1 : turns.next([&](int i) { return turns.after(i - 2); });
                if (iteration < 0) break;
                iterations.fetch_add(1);
                std::vector<Placement> best;
                {
                    std::lock_guard<std::mutex> lock(best_mutex);
                    best = in_order ? best_after[iteration % 2] : incumbent.placed;
                }
                if (in_order) search.reseed(static_cast<std::uint64_t>(config.seed) * 0x9e3779b97f4a7c15ULL +
                                            0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(iteration + 1));
                State state; state.used.assign(quantities.size(), 0);
                state.placed = search.layout(iteration, best);
                for (const auto& p : state.placed) ++state.used[p.part];
                turns.wait(iteration);
                publish(state);
                if (in_order) { std::lock_guard<std::mutex> lock(best_mutex); best_after[iteration % 2] = incumbent.placed; }
                turns.finish(iteration);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(error_mutex);
            if (!error) error = std::current_exception();
            abort.store(true);
        }
    };
    const bool go_on = !problem.start.empty() && [&] {
        State start; start.used.assign(quantities.size(), 0);
        for (const Start& s : problem.start) {
            int variant = -1;
            for (int v : geometry.variants_for(s.part)) {
                const Variant& known = geometry.variants()[v];
                if (known.mirrored == s.mirrored && std::abs(std::remainder(known.angle - s.angle, 6.2831853071795864769)) < 1e-9) { variant = v; break; }
            }
            if (variant < 0 || s.sheet >= config.max_sheets || !geometry.valid(variant, {s.x, s.y}, start.placed, s.sheet)) return false;
            start.placed.push_back({s.part, s.copy, s.sheet, variant, s.x, s.y});
            ++start.used[s.part];
        }
        publish(start);
        return true;
    }();
    const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
    const int workers = std::max(1, std::min({config.workers, 32, static_cast<int>(hardware), std::max(1, config.restarts)}));
    std::vector<std::thread> threads;
    if (config.part_order) {
        searching.store(true);                          // the whole time limit
        for (int i = 1; i < workers; ++i) threads.emplace_back(ordered_worker, i);
        ordered_worker(0);
        for (auto& thread : threads) thread.join();
        threads.clear();
        if (error) std::rethrow_exception(error);
    } else if (!go_on && !(config.layout_search >= 1)) {
        for (int i = 1; i < workers; ++i) threads.emplace_back(worker);
        worker();
        for (auto& thread : threads) thread.join();
        threads.clear();
        if (error) std::rethrow_exception(error);
        recombine(true);
    }
    std::atomic<long long> layout_moves{0}, layout_improvements{0}, layout_entries{0};
    std::atomic<int> large_requested{0}, large_placed{0};
    if (!config.part_order && config.layout_search > 0 && requested > 0 && !cancelled.load() && !abort.load()) {
        // Local search over whole layouts (layout_search.hpp), started from the best construction.
        State base;
        { std::lock_guard<std::mutex> lock(best_mutex); base = incumbent; }
        if (hole_share > 0) {
            // The reserved share is a guess. The pass on a copy of the best layout tells how long it really takes;
            // four times that (at least 10 ms) stays reserved and the search gets the rest back.
            State rehearsal = base;
            const auto rehearsal_start = Clock::now();
            const Stop rehearsal_stop = [&] {
                return cancelled.load() || std::chrono::duration<double>(Clock::now() - rehearsal_start).count() >= hole_share; };
            fill_holes(geometry, config, quantities, rehearsal, rehearsal_stop);
            const double took = std::chrono::duration<double>(Clock::now() - rehearsal_start).count();
            search_limit.store(config.time_limit - std::min(hole_share, std::max(0.01, 4 * took)));
        }
        searching.store(true);
        const auto search_start = Clock::now();
        const double budget = config.time_limit > 0 ?
            std::max(0., search_limit.load() - std::chrono::duration<double>(search_start - start).count()) : 0;
        const long long unbounded = std::numeric_limits<long long>::max();
        const long long move_limit = config.layout_moves > 0 ? config.layout_moves :
            (config.time_limit > 0 ? unbounded : 100LL * requested);
        // Without a time limit the moves are divided among two searches, however many threads there are.
        const int threads_here = std::max(1, std::min({config.workers, 32, static_cast<int>(hardware)}));
        const int searchers = in_order ? 2 : threads_here;
        Turns search_turns(searchers, in_order, stop);
        auto layout_search = [&](int index) {
            try {
                Findings findings{search_turns, index, publish, publish, {}};
                const detail::LayoutSearch::Options options = layout_options(config, trace);
                detail::LayoutSearch search(problem, config, geometry, quantities, stop,
                    [&](const std::vector<Placement>& placed) {
                        State state; state.placed = placed; state.used.assign(quantities.size(), 0);
                        for (const auto& p : placed) ++state.used[p.part];
                        findings.add(state, false);
                    },
                    static_cast<std::uint64_t>(config.seed) * 0x9e3779b97f4a7c15ULL + 0x632be59bd9b4e019ULL * static_cast<std::uint64_t>(index + (go_on ? 101 : 1)),
                    options);
                const long long share = move_limit == unbounded ? unbounded : std::max(1LL, move_limit / searchers);
                if (config.large_share > 0) {
                    // Large parts first: they are placed alone, within a share of the time or of the moves.
                    search.large_first([&] {
                        return !(budget > 0) ||
                            std::chrono::duration<double>(Clock::now() - search_start).count() < budget * config.large_time;
                    }, share == unbounded ? unbounded : std::max(1LL, share / 4));
                    if (search.large_requested() > 0 && search.large_placed() >= large_placed.load()) {
                        large_requested.store(search.large_requested()); large_placed.store(search.large_placed());
                    }
                    if (trace) std::fprintf(stderr,"[nc-ls] worker=%d large first: placed=%d/%d moves=%lld sets_tested=%lld sets_fit=%lld entries=%lld queries=%lld positions=%lld elapsed=%.1f\n", index,
                        search.large_placed(), search.large_requested(), search.counters().large_moves,
                        search.counters().group_tests, search.counters().group_fits, search.counters().kicks,
                        search.counters().queries, search.counters().positions,
                        std::chrono::duration<double>(Clock::now() - start).count());
                }
                search.start(base.placed);
                auto last_report = Clock::now();
                long long done = 0;
                while (!stop() && done < share) {
                    const int chunk = static_cast<int>(std::min<long long>(8, share - done));
                    double progress = share == unbounded ? 0 : static_cast<double>(done) / static_cast<double>(share);
                    if (budget > 0) progress = std::max(progress,
                        std::chrono::duration<double>(Clock::now() - search_start).count() / budget);
                    search.run(chunk, progress);
                    done += chunk;
                    if (trace && Clock::now() - last_report >= std::chrono::seconds(5)) {
                        last_report = Clock::now();
                        const auto& c = search.counters();
                        std::fprintf(stderr,"[nc-ls] worker=%d elapsed=%.1f moves=%lld accepted=%lld improved=%lld best=%d/%d area_sheets=%.6f objective=%.6f\n",
                            index, std::chrono::duration<double>(last_report - start).count(), c.moves, c.accepted, c.improved,
                            search.best_count(), requested, search.best_area(), search.best_objective());
                    }
                }
                const auto& c = search.counters();
                layout_moves.fetch_add(c.moves); layout_improvements.fetch_add(c.improved); layout_entries.fetch_add(c.kicks);
                if (trace) std::fprintf(stderr,"[nc-ls] worker=%d final moves=%lld accepted=%lld improved=%lld queries=%lld positions=%lld memo_hits=%lld certified=%lld kicks=%lld pool_queries=%lld pool_positions=%lld pool_found=%lld failed=%lld published=%lld rejected=%lld best=%d/%d area_sheets=%.6f objective=%.6f\n",
                    index, c.moves, c.accepted, c.improved, c.queries, c.positions, c.memo_hits, c.certified, c.kicks,
                    c.pool_queries, c.pool_positions, c.pool_found, c.failed, c.published, c.rejected_invalid,
                    search.best_count(), requested, search.best_area(), search.best_objective());
                findings.end();
            } catch (...) {
                std::lock_guard<std::mutex> lock(error_mutex);
                if (!error) error = std::current_exception();
                abort.store(true);
            }
        };
        auto layout_worker = [&] {
            for (int index; (index = search_turns.next([](int) { return true; })) >= 0;) layout_search(index);
        };
        for (int i = 1; i < std::min(searchers, threads_here); ++i) threads.emplace_back(layout_worker);
        layout_worker();
        for (auto& thread : threads) thread.join();
        if (error) std::rethrow_exception(error);
    }
    if (better(quick_score, incumbent_score, config.area_first)) { incumbent = quick; incumbent_score = quick_score; }
    // After the search: parts move into free holes of other parts (fill_holes).
    HolePass holes;
    if (config.fill_holes && config.hole_places && !incumbent.placed.empty() && !cancelled.load() && !abort.load()) {
        // Up to the time limit; without one the pass runs to its end, so the result does not depend on the clock.
        const Stop pass_stop = [&] {
            return cancelled.load() || (config.time_limit > 0 &&
                std::chrono::duration<double>(Clock::now() - start).count() >= config.time_limit); };
        holes = fill_holes(geometry, config, quantities, incumbent, pass_stop);
        if (holes.moves > 0) {
            incumbent_score.count = static_cast<int>(incumbent.placed.size());
            incumbent_score.complete = incumbent_score.count == requested;
            incumbent_score.sheets = 0;
            for (const auto& p : incumbent.placed) incumbent_score.sheets = std::max(incumbent_score.sheets, p.sheet + 1);
            if (new_best) new_best(incumbent.placed, geometry);
        }
    }
    Result result;
    result.placements = verified_layout(incumbent.placed, quantities, config, geometry);
    result.requested = requested;
    result.sheets = incumbent_score.sheets;
    result.iterations = iterations.load();
    result.tail_rebuilds = tail_rebuilds.load();
    result.retained_sheets = retained_sheets.load();
    result.refill_added=refill_added.load();
    result.hole_reserve=hole_share>0?config.time_limit-search_limit.load():0;
    result.hole_moves=holes.moves;
    result.hole_added=holes.added;
    result.layout_moves=layout_moves.load();
    result.layout_improvements=layout_improvements.load();
    result.layout_entries=layout_entries.load();
    result.large_requested=large_requested.load();
    result.large_placed=large_placed.load();
    result.cancelled = stop();
    result.elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    result.geometry = geometry.stats();
    if (trace) std::fprintf(stderr,"[nc] final best=%zu/%d sheets=%d iterations=%d tail_rebuilds=%d retained_sheets=%d refill_added=%d elapsed=%.3f\n",
        result.placements.size(),requested,result.sheets,result.iterations,result.tail_rebuilds,
        result.retained_sheets,result.refill_added,result.elapsed);
    return result;
}
}
