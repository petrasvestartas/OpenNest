// Filler: one sheet is filled. Layouts grow part by part, the best ones go on.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

#include "filler.h"

namespace on_core::grouping {

Filler::Filler(
    const std::vector<TidyGroup>& groups, const TidySheet& sheet,
    const GroupSearchSettings& settings
)
    : settings_(settings) {
    for (size_t k = 0; k < sheet.rings.size(); k++)
        if (sheet.rings[k].size() >= 6)
            sheet_.push_back(to_ring(sheet.rings[k], k == 0));

    Box b;

    for (Vec p : sheet_[0])
        b.add(p);

    sheet_box_ = b;
    size_ = std::max(b.x1 - b.x0, b.y1 - b.y0);
    eps_ = 1e-7 * size_;
    near_ = 2e-3 * size_;
    rect_ =
        sheet_.size() == 1 && sheet_[0].size() == 4 &&
        std::fabs(signed_area(sheet_[0]) - (b.x1 - b.x0) * (b.y1 - b.y0)) < 1e-9 * size_ * size_;
    sheet_area_ = 0;

    for (const std::vector<Vec>& r : sheet_) {
        sheet_area_ += signed_area(r);

        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++) {
            sheet_edges_.push_back(edge(r[j], r[i]));

            if (cross(r[i] - r[j], r[(i + 1) % r.size()] - r[i]) < 0)
                inner_corners_.push_back(r[i]);
        }
    }

    for (const TidyGroup& g : groups)
        parts_.push_back(make_part(g));
}

/// By edges alone, and once more begun with the longest part when that one fits the sheet only
/// at some angles.
State Filler::fill(const std::vector<int>& pool, int beam) {
    State best = fill({}, pool, {beam, -1, even_cost()});
    int longest = -1;

    for (int g : pool)
        if (longest < 0 || parts_[g].reach > parts_[longest].reach)
            longest = g;

    if (best.placed.size() < pool.size() && longest >= 0 && !parts_[longest].angles.empty()) {
        State other = fill({}, pool, {beam, longest, even_cost()});

        if (other.area > best.area)
            best = std::move(other);
    }

    return best;
}

/// `kept` stays where it is. rule.first: the group a sheet is begun with, -1: any.
State Filler::fill(const std::vector<Pose>& kept, const std::vector<int>& pool, const Rule& rule) {
    cost_ = rule.cost;

    if (held_ > 12000000) { // about 200 MB
        turned_.clear();
        places_.clear();
        held_ = 0;
    }

    std::vector<State> states;
    states.push_back(first_state(kept, pool, rule.first));
    State best = states[0];

    while (!states.empty() && !out()) {
        size_t most = static_cast<size_t>(rule.beam);

        if (states[0].placed.empty())
            most = static_cast<size_t>(std::max(2 * rule.beam, 24));

        std::vector<State> next;
        std::unordered_set<std::uint64_t> seen;

        for (const Choice& c : choices(states)) {
            if (next.size() >= most || out())
                break;

            if (!seen.insert(c.key).second)
                continue;

            next.push_back(with(states[c.parent], states[c.parent].open[c.pose]));

            if (next.back().area > best.area + 1e-9)
                best = next.back();
        }

        states = std::move(next);

        if (best.placed.size() == kept.size() + pool.size())
            break;
    }

    return best;
}

/// A sheet with the kept parts; `first` is placed if it is given.
State Filler::first_state(const std::vector<Pose>& kept, const std::vector<int>& pool, int first) {
    State start;
    start.left.assign(parts_.size(), 0);

    for (int g : pool)
        start.left[g]++;

    for (const Pose& p : kept)
        add(start, p);

    if (first >= 0 && kept.empty()) {
        begin_with(start, first);
        return start;
    }

    lean(start, nullptr);

    for (const Pose& p : kept)
        lean(start, &p);

    return start;
}

/// The 60 best next steps of every state, the best of all first.
std::vector<Choice> Filler::choices(const std::vector<State>& states) {
    std::vector<Choice> found;

    for (size_t s = 0; s < states.size(); s++) {
        std::vector<Choice> own;

        for (size_t k = 0; k < states[s].open.size(); k++) {
            const Pose& p = states[s].open[k];
            own.push_back(
                {static_cast<int>(s),
                    k,
                    value(states[s], p),
                    states[s].key + mix(p.name)}
            );
        }

        const auto end = own.begin() + static_cast<long>(std::min<size_t>(own.size(), 60));
        std::partial_sort(
            own.begin(),
            end,
            own.end(),
            before
        );
        found.insert(found.end(), own.begin(), end);
    }

    std::sort(found.begin(), found.end(), before);

    return found;
}

bool Filler::before(const Choice& a, const Choice& b) {
    if (a.value != b.value)
        return a.value > b.value;

    return a.key < b.key;
}

/// A copy of a given layout.
Pose Filler::pose_of(const TidyCopy& c) {
    return {turned(c.group, c.angle, true), {c.tx, c.ty},
        0,
        name(c.group, c.angle, {c.tx, c.ty})};
}

void Filler::share_more(double part) {
    // beyond what is used
    double used = all_work() / most_work();

    if (settings_.seconds > 0)
        used = std::max(used, clock() / settings_.seconds);

    share_ = std::min(1.0, used + part);
}

double Filler::work_left() const {
    return share_ * most_work() - all_work();
}

/// A twelfth of the work, or a tenth of what is done in the time when that is less, about 1e8 a
/// second.
double Filler::most_for_one() const {
    if (settings_.seconds > 0)
        return std::min(most_work() / 12, 1e7 * settings_.seconds);

    return most_work() / 12;
}

double Filler::seconds_left() const {
    if (settings_.seconds <= 0)
        return 0; // no limit

    return std::max(0.05, share_ * settings_.seconds - clock());
}

/// The places in which a long part begins a sheet that it leans on with corners only.
void Filler::begin_with(State& state, int group) {
    for (double angle : parts_[group].angles) {
        if (rect_ && parts_[group].rotations % 2 == 0 &&
            (std::remainder(angle, 2 * kPi) <= -1e-9 ||
                std::remainder(angle, 2 * kPi) > kPi - 1e-9))
            continue;

        const std::shared_ptr<const Turned> m = turned(group, angle);

        for (double u : {0.0, 0.5, 1.0})
            for (double v : {0.0, 0.5, 1.0}) {
                const Vec at{sheet_box_.x0 - m->box.x0 +
                                 u * (sheet_box_.x1 - sheet_box_.x0 - m->box.x1 + m->box.x0),
                    sheet_box_.y0 - m->box.y0 +
                        v * (sheet_box_.y1 - sheet_box_.y0 - m->box.y1 + m->box.y0)};

                if (on_sheet(*m, at))
                    offer(state, m, at);
            }
    }
}

void Filler::add(State& state, const Pose& p) const {
    const Part& part = parts_[p.part->group];
    state.placed.push_back(p);
    state.area += part.area;
    state.cost += part.perimeter * cost_[p.part->group];
    state.contact += p.contact;
    state.key += mix(p.name);
}

/// The layout with one more part: the open places it leaves free, and new ones beside it.
State Filler::with(const State& state, const Pose& pose) {
    State next;
    next.placed = state.placed;
    next.left = state.left;
    next.left[pose.part->group]--;
    next.area = state.area;
    next.cost = state.cost;
    next.contact = state.contact;
    next.key = state.key;
    add(next, pose);
    const std::vector<Edge> edges = beside(pose);
    const double room = sheet_area_ - next.area + eps_ * size_;

    if (state.placed.empty())
        lean(next, nullptr); // the first list had half the angles
    else
        for (const Pose& o : state.open) {
            if (next.left[o.part->group] <= 0 || parts_[o.part->group].area > room ||
                overlap(*o.part, o.at, pose))
                continue;

            next.open.push_back(o);

            if (close(*o.part, o.at, pose))
                next.open.back().contact += contact(
                    *o.part,
                    o.at,
                    edges, {}
                );
        }

    lean(next, &pose);

    return next;
}

double Filler::value(const State& state, const Pose& p) const {
    return state.contact + p.contact - state.cost -
           parts_[p.part->group].perimeter * cost_[p.part->group];
}

} // namespace on_core::grouping
