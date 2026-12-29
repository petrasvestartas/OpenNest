#pragma once
// Many equal parts laid in regular rows (src/cpp/core/improve/regular_rows.h) as the start of a sheet. The
// constructions place one part after another and seldom find a repeat of a part and its half turn.
#include "constructive.hpp"
#include "../../core/improve/regular_rows.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace constructive::detail {
/// First layouts with regular rows of equal parts.
class RowStarts {
public:
    static constexpr int kMany = 6; // copies of a part from which on rows are laid
    static constexpr int kFew = 4;  // fewer in a row block are left to the search
    // they pay where the copies cover this much of a sheet, or of what the job needs of one
    static constexpr double kCover = 0.25;

    RowStarts(
        const Problem& problem,
        const Config& config,
        const Geometry& geometry,
        const std::vector<int>& quantities
    )
        : problem_(problem),
          geometry_(geometry),
          quantities_(quantities),
          rows_(problem.parts.size()) {
        const double sheet = problem.width * problem.height;
        double all = 0;
        std::vector<double> cover(problem.parts.size(), 0);

        for (std::size_t p = 0; p < cover.size(); ++p) {
            const std::vector<int>& allowed = geometry.variants_for(static_cast<int>(p));

            if (allowed.empty())
                continue;

            const Ring& ring = problem.parts[p].outer;
            double twice = 0;

            for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
                twice += ring[j].x * ring[i].y - ring[i].x * ring[j].y;

            cover[p] = 0.5 * std::abs(twice) * quantities[p];
            all += cover[p];
        }

        for (std::size_t p = 0; p < cover.size(); ++p) {
            const Ring& ring = problem.parts[p].outer;

            if (quantities[p] < kMany || ring.size() < 3 || ring.size() > 400 ||
                cover[p] < kCover * std::min(sheet, all))
                continue;

            double x0 = ring[0].x;
            double x1 = x0;
            double y0 = ring[0].y;
            double y1 = y0;
            std::vector<double> xy;

            for (Point q : ring) {
                x0 = std::min(x0, q.x);
                x1 = std::max(x1, q.x);
                y0 = std::min(y0, q.y);
                y1 = std::max(y1, q.y);
                xy.push_back(q.x);
                xy.push_back(q.y);
            }

            if (cover[p] > 0.999 * quantities[p] * (x1 - x0) * (y1 - y0))
                continue; // a rectangle

            const int turns = even_turns(static_cast<int>(p), config.rotations);

            if (turns == 0)
                continue;

            rows_[p].emplace(
                xy,
                turns,
                false,
                0.0
            );

            if (rows_[p]->ok())
                order_.push_back(static_cast<int>(p));
        }

        std::stable_sort(order_.begin(), order_.end(), [&](int a, int b) {
            return cover[a] > cover[b];
        });

        if (!order_.empty())
            stock();
    }

    bool any() const {
        return !order_.empty() && !stock_.empty();
    }

    /// Rows on an empty sheet: `tenths` of the copies it takes, along x or `upwards`, of the part
    /// that covers most, and of a second one on the ground that is left. Every position passes the
    /// exact test.
    void lay(
        std::vector<Placement>& placed,
        std::vector<int>& used,
        int sheet,
        int tenths,
        bool upwards
    ) {
        std::vector<std::vector<double>> rest = stock_;
        int kinds = 0;

        for (int p : order_) {
            const int left = quantities_[p] - used[p];

            if (left < kFew || kinds == 2)
                continue;

            on_core::RowLayout found;

            if (rest.size() == 1 && whole_ && kinds == 0)
                found = rows_[p]->fill(
                    problem_.width,
                    problem_.height,
                    left,
                    upwards
                );
            else
                found = rows_[p]->fill(
                    rest,
                    0.0,
                    left,
                    upwards
                );

            found.seats.resize(found.seats.size() * tenths / 10);

            if (static_cast<int>(found.seats.size()) < kFew)
                continue;

            const std::vector<on_core::RowSeat> kept = seat(
                found.seats,
                p,
                sheet,
                placed,
                used
            );

            if (kept.empty())
                continue;

            ++kinds;

            if (order_.size() > 1)
                add_holes(rest, p, kept);
        }
    }

private:
    /// Puts copies of the part on the seats that pass the exact test. Returns those seats.
    std::vector<on_core::RowSeat> seat(
        const std::vector<on_core::RowSeat>& seats,
        int part,
        int sheet,
        std::vector<Placement>& placed,
        std::vector<int>& used
    ) {
        std::vector<on_core::RowSeat> kept;

        for (const on_core::RowSeat& s : seats) {
            const int vi = variant(part, s.angle);

            if (vi < 0 || !geometry_.valid(
                              vi, {s.x, s.y},
                              placed,
                              sheet
                          ))
                continue;

            placed.push_back(
                {part,
                    used[part]++,
                    sheet,
                    vi,
                    s.x,
                    s.y}
            );
            kept.push_back(s);
        }

        return kept;
    }

    /// Takes the copies of the part on these seats out of the free ground.
    void add_holes(
        std::vector<std::vector<double>>& ground, int part,
        const std::vector<on_core::RowSeat>& seats
    ) const {
        std::vector<double> xy;

        for (Point q : problem_.parts[part].outer) {
            xy.push_back(q.x);
            xy.push_back(q.y);
        }

        for (std::vector<double>& ring : on_core::asHoles(
                 xy,
                 seats,
                 0.0,
                 0.0
             ))
            ground.push_back(std::move(ring));
    }

    static constexpr double kTurn = 6.28318530717958647692;

    int variant(int part, double angle) const {
        for (int vi : geometry_.variants_for(part)) {
            const Variant& v = geometry_.variants()[vi];

            if (!v.mirrored && std::abs(std::remainder(v.angle - angle, kTurn)) < 1e-7)
                return vi;
        }

        return -1;
    }

    /// The most even steps of a full turn that are all allowed for the part.
    int even_turns(int part, int most) const {
        for (int n = std::max(most, static_cast<int>(geometry_.variants_for(part).size())); n > 0;
            --n) {
            bool all = true;

            for (int k = 0; k < n && all; ++k)
                all = variant(part, kTurn * k / n) >= 0;

            if (all)
                return n;
        }

        return 0;
    }

    /// The free ground of the sheet: the largest piece that the keep-outs leave, with its holes.
    void stock() {
        using namespace Clipper2Lib;
        const double scale = 1e9 / std::max(problem_.width, problem_.height);
        const auto at = [&](double v) {
            return static_cast<std::int64_t>(std::llround(v * scale));
        };
        whole_ = problem_.defects.empty();
        Paths64 free{Rect64(
            0,
            0,
            at(problem_.width),
            at(problem_.height)
        )
                .AsPath()};
        Paths64 taken;

        for (const Shape& d : problem_.defects) {
            Path64 ring;

            for (Point q : d.outer)
                ring.emplace_back(at(q.x), at(q.y));

            if (Area(ring) < 0)
                std::reverse(ring.begin(), ring.end());

            taken.push_back(std::move(ring));
        }

        if (!whole_)
            free = Difference(free, taken, FillRule::NonZero);

        const Path64* outer = nullptr;

        for (const Path64& p : free)
            if (Area(p) > 0 && (!outer || Area(p) > Area(*outer)))
                outer = &p;

        if (!outer)
            return;

        const auto add = [&](const Path64& p) {
            stock_.emplace_back();

            for (const Point64& q : p) {
                stock_.back().push_back(q.x / scale);
                stock_.back().push_back(q.y / scale);
            }
        };
        add(*outer);

        for (const Path64& p : free)
            if (Area(p) < 0 && PointInPolygon(p[0], *outer) != PointInPolygonResult::IsOutside)
                add(p);
    }

    const Problem& problem_;
    const Geometry& geometry_;
    const std::vector<int>& quantities_;
    std::vector<std::optional<on_core::RegularRows>> rows_;
    std::vector<int> order_; // the parts to lay, the one that covers most first
    std::vector<std::vector<double>> stock_;
    bool whole_ = true; // no keep-outs
};
}
