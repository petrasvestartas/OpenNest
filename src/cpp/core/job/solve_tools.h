// What the files of a solve share: the angles parts may take, outlines as arrays, the output of an engine in columns.
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "nest_job.h"
#include "../geometry/clearance.h"
#include "engines.h"

namespace on_core {

constexpr double TURN = 2.0 * 3.14159265358979323846;

/// The engines clear a stop when they start, so it is repeated until the solve has ended.
class StopRepeater {
public:
    explicit StopRepeater(std::function<void()> look)
        : thread_([this, look] {
              std::unique_lock<std::mutex> lock(mutex_);
              while (!ended_.wait_for(lock, std::chrono::milliseconds(20), [this] {
                  return done_;
              }))
                  look();
          }) {
    }

    ~StopRepeater() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            done_ = true;
        }
        ended_.notify_one();
        thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable ended_;
    bool done_ = false;
    std::thread thread_;
};

/// Steps of a full turn; 0 = the solver decides.
inline int turns_of(const on_nest_options& o) {
    if (o.rotations >= 0)
        return o.rotations;

    if (o.solver == ON_SOLVER_COLLISION)
        return 0;

    return 4;
}

/// The same for the finish and the exact fit, where 0 = any angle.
inline int steps_of(const on_nest_options& o) {
    if (turns_of(o) > 0)
        return turns_of(o);

    if (o.solver == ON_SOLVER_COLLISION)
        return 0;

    return 8;
}

/// For the search which parts share a sheet: with edge angles the steps are no limit, but nobody
/// types 1 or 2 without a reason (grain).
inline int search_turns(const on_nest_options& o) {
    if (o.edge_angles && turns_of(o) > 2)
        return 0;

    return turns_of(o);
}

/// The most equal steps of a full turn that lead from every allowed angle to an allowed angle; 1 =
/// no turn does.
inline bool allowed(const std::vector<double>& angles, double a) {
    return std::any_of(angles.begin(), angles.end(), [a](double b) {
        return std::fabs(std::remainder(a - b, TURN)) < 1e-9;
    });
}

inline int equal_steps(const std::vector<double>& angles) {
    for (int n = static_cast<int>(angles.size()); n > 1; n--)
        if (std::all_of(angles.begin(), angles.end(), [&](double a) {
                return allowed(angles, a + TURN / n);
            }))
            return n;

    return 1;
}

/// The finest of quarter turns, half turns and none, counted from 0 degrees, that are all allowed;
/// 0 = not even 0 degrees is.
inline int quarter_steps(const std::vector<double>& angles) {
    if (!allowed(angles, 0.0))
        return 0;

    if (!allowed(angles, TURN / 2))
        return 1;

    if (allowed(angles, TURN / 4) && allowed(angles, 3 * TURN / 4))
        return 4;

    return 2;
}

using Ring = std::vector<Point3>;

inline std::vector<double> flat(const Ring& ring) {
    std::vector<double> xy;

    for (const Point3& p : ring) {
        xy.push_back(p.x);
        xy.push_back(p.y);
    }

    return xy;
}

inline RingView view(const std::vector<double>& xy) {
    return {static_cast<int>(xy.size() / 2), xy.data()};
}

/// With the first point again at the end, at the height of the ring it was made from.
inline Ring closed(const std::vector<double>& xy, const Ring& from) {
    Ring ring;

    for (size_t i = 0; i < xy.size(); i += 2)
        ring.push_back({xy[i], xy[i + 1], from[0].z});

    if (!ring.empty())
        ring.push_back(ring.front());

    return ring;
}

/// Without closing points.
inline void open_rings(Rings& shape) {
    for (Ring& r : shape.rings) {
        if (r.size() >= 2 && r.front().x == r.back().x && r.front().y == r.back().y)
            r.pop_back();

        if (r.size() < 3)
            throw std::invalid_argument("An outline needs at least three points.");
    }
}

/// The output of nc_solve in columns.
struct Moves {

    explicit Moves(const std::vector<NcPlacement>& at) {
        for (const NcPlacement& a : at) {
            tx.push_back(a.tx);
            ty.push_back(a.ty);
            angle.push_back(a.angle);
            sheet.push_back(a.sheet);
            mirrored.push_back(a.mirrored);
        }
    }

    std::vector<double> tx;
    std::vector<double> ty;
    std::vector<double> angle;
    std::vector<int> sheet;
    std::vector<int> mirrored;
};

inline bool one_sheet(const on_nest_options& o) {
    return o.solver == ON_SOLVER_COLLISION && o.fit == 1;
}

} // namespace on_core
