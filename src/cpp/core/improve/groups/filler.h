// Fills one sheet so that the parts lie edge to edge.
#pragma once
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../sheet_groups.h"
#include "poses.h"

namespace on_core::grouping {

/// Fills one sheet so that the parts lie edge to edge.
class Filler {

public:
    Filler(
        const std::vector<TidyGroup>& groups, const TidySheet& sheet,
        const GroupSearchSettings& settings
    );

    /// How a sheet is filled: width of the search, first part, prices of the parts.
    struct Rule {
        int beam = 24;
        int first = -1;
        std::vector<double> cost;
    }; // cost: per length of outline, for every group

    std::vector<double> even_cost() const {
        return std::vector<double>(parts_.size(), 0.2);
    }

    /// By edges alone, and once more begun with the longest part when that one fits the sheet only
    /// at some angles.
    State fill(const std::vector<int>& pool, int beam);
    /// `kept` stays where it is. rule.first: the group a sheet is begun with, -1: any.
    State fill(const std::vector<Pose>& kept, const std::vector<int>& pool, const Rule& rule);
    /// A sheet with the kept parts; `first` is placed if it is given.
    State first_state(const std::vector<Pose>& kept, const std::vector<int>& pool, int first);
    /// The 60 best next steps of every state, the best of all first.
    std::vector<Choice> choices(const std::vector<State>& states);
    static bool before(const Choice& a, const Choice& b);

    double sheet_area() const {
        return sheet_area_;
    }

    const Box& sheet_box() const {
        return sheet_box_;
    }

    bool rectangle() const {
        return rect_;
    }

    const std::vector<Part>& parts() const {
        return parts_;
    }

    /// A copy of a given layout.
    Pose pose_of(const TidyCopy& c);

    /// The places in which a part lies with one of its edges on an edge of `by` (null: of the
    /// sheet), free of that one alone. They come up in many layouts, so they are kept. half: a
    /// rectangle looks the same after half a turn.
    struct Place {
        Pose pose;
        Vec dir;
        bool aligned;
    };

    // fill_sheet.cpp: one sheet is filled: layouts grow part by part, the best ones go on
    void begin_with(State& state, int group);
    void add(State& state, const Pose& p) const;
    State with(const State& state, const Pose& pose);
    double value(const State& state, const Pose& p) const;

    // turned_parts.cpp: parts at an angle: their edges, the angles worth a try
    Part make_part(const TidyGroup& g);
    std::vector<Edge> guides(const std::vector<Vec>& r, bool& bent) const;
    std::vector<int> few_points(const std::vector<Vec>& ring) const;
    void drop_round_corners(std::vector<Edge>& own) const;
    std::shared_ptr<const Turned> turned(int group, double angle, bool placed = false);
    std::vector<double> free_angles(const Part& part) const;
    void lean(State& state, const Pose* by);

    // may_lie.cpp: whether a part may lie at a place: on the sheet, beside the others
    void reaching(
        const std::vector<std::vector<Vec>>& rings,
        Vec by,
        const Box& box,
        std::vector<std::pair<Vec, Vec>>& out
    );
    bool crossing(
        const std::vector<std::vector<Vec>>& a,
        Vec by,
        const std::vector<std::vector<Vec>>& b,
        const Box& both
    );
    bool deep_inside(
        const std::vector<Vec>& points,
        Vec by,
        const std::vector<std::vector<Vec>>& b,
        const Box& bb
    );
    bool overlap(const Turned& m, Vec at, const Pose& o);
    bool on_sheet(const Turned& m, Vec at);
    bool free_at(const Turned& m, Vec at, const State& state);
    bool close(const Turned& m, Vec at, const Pose& o) const;

    // places.cpp: places edge to edge with a part or with the sheet, and how much is shared there
    double contact(
        const Turned& m,
        Vec at,
        const std::vector<Edge>& edges,
        Vec by
    );
    double contact(const Turned& m, Vec at, const State& state);
    double slide(
        const Turned& m,
        Vec by,
        Vec dir,
        const State& state
    );
    void offer(State& state, const std::shared_ptr<const Turned>& m, Vec at);
    void meet_sheet(
        const Turned& m,
        Vec base,
        Vec dir,
        std::vector<Vec>& spots
    ) const;
    std::shared_ptr<const std::vector<Place>> places(const Pose* by, int group, bool half);
    std::vector<Edge> beside(const Pose& p) const;

    double work = 0; // edge pairs, about what a fill costs
    /// What else takes time; it ends the search, but no choice within it depends on it.
    double extra = 0;

    double all_work() const {
        return work + extra;
    }

    double clock() const {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
    }

    bool clock_out() const {
        return settings_.seconds > 0 && clock() > share_ * settings_.seconds;
    }

    bool out() const {
        return (settings_.stopped && settings_.stopped()) || all_work() > share_ * most_work() ||
               clock_out();
    }

    double most_work() const {
        if (settings_.work > 0)
            return settings_.work;

        return GROUP_WORK;
    }

    void share(double part) {
        share_ = part;
    } // of the limits, from now on

    void share_more(double part);
    double work_left() const;
    /// A twelfth of the work, or a tenth of what is done in the time when that is less, about 1e8 a
    /// second.
    double most_for_one() const;
    double seconds_left() const;

private:
public:
    /// A sheet of another engine keeps to the sheet and the other parts as exactly as one of
    /// fill(): sound() compares areas only, and a long edge a little too far out is a small area.
    /// Not counted as work.
    bool exact(const std::vector<Pose>& placed);
    /// The last word on a sheet, with code of its own: no two parts share more area than eps along
    /// their outline.
    bool sound(const std::vector<Pose>& placed);

private:
    std::uint64_t name(int group, double angle, Vec at) const {
        return mix(
            mix(mix(static_cast<std::uint64_t>(group) + 1) ^ grid(angle * size_)) ^
            mix(grid(at.x) * 31 + 7) ^ grid(at.y)
        );
    }

    static std::uint64_t mix(std::uint64_t x) {
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;

        return x ^ (x >> 31);
    }

    std::uint64_t grid(double v) const {
        return static_cast<std::uint64_t>(std::llround(v / (1e-5 * size_)));
    }

    GroupSearchSettings settings_;
    std::chrono::steady_clock::time_point started_ = std::chrono::steady_clock::now();
    std::vector<double> cost_;
    double share_ = 1;
    size_t held_ = 0; // points in the two below, about
    std::unordered_map<std::uint64_t, std::shared_ptr<const std::vector<Place>>> places_;
    std::vector<std::pair<Vec, Vec>> near_a_;
    std::vector<std::pair<Vec, Vec>> near_b_;
    std::vector<std::vector<Vec>> sheet_;
    std::vector<Edge> sheet_edges_;
    std::vector<Vec> inner_corners_; // of the sheet, where a part can touch it with an edge
    Box sheet_box_;
    bool rect_ = false;
    double size_ = 1;
    double eps_ = 0;
    double near_ = 0;
    double sheet_area_ = 0;
    std::vector<Part> parts_;
    std::unordered_map<std::uint64_t, std::shared_ptr<const Turned>> turned_;
};

} // namespace on_core::grouping
