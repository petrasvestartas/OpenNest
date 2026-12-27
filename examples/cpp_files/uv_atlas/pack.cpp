#include "pack.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace {

constexpr double first_share = 0.5; // of the square, covered at the first scale

// The scale at which the islands would fill the whole square. No layout can reach more.
double largest_scale(const std::vector<Island>& islands) {
    double area = 0;

    for (const Island& island : islands)
        area += island.area;

    return 1 / std::sqrt(area);
}

// Which scale to try next. All islands fit: larger by one step. They do not: half the step.
class ScaleSearch {
public:
    explicit ScaleSearch(double limit) : limit_(limit), next_(limit * std::sqrt(first_share)) {
    }

    double next() const {
        return next_;
    }

    double best() const {
        return best_;
    } // 0 = no layout yet

    int restarts() const {
        return restarts_;
    }

    void add(bool fits) {
        if (!fits && best_ == 0) {
            next_ *= 0.9;
            return;
        }

        if (fits)
            best_ = next_;
        else
            step_ /= 2;

        if (step_ <
            0.002) { // too small to be worth a run: once more from the best layout, with another seed
            step_ = 0.02;
            ++restarts_;
        }

        next_ = std::min(best_ * (1 + step_), (best_ + limit_) / 2);
    }

private:
    double limit_;
    double next_;
    double best_ = 0;
    double step_ = 0.1;
    int restarts_ = 0;
};

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

Packing pack(
    const std::vector<Island>& islands, const PackOptions& options, const Progress& progress
) {
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    ScaleSearch search(largest_scale(islands));
    Packing best;

    for (double left = options.seconds; left > 0; left = options.seconds - seconds_since(start)) {
        // The first layout may take half of the time, so that there is one. Later no run takes more
        // than a fifth.
        double seconds;

        if (search.best() == 0)
            seconds = left / 2;
        else
            seconds = std::min(left, options.seconds / 5);

        const double scale = search.next();
        const std::optional<std::vector<Move>> moves =
            fit(islands,
                options,
                scale,
                options.seed + search.restarts(),
                std::max(1.0, seconds));

        if (moves)
            best.moves = *moves;

        search.add(moves.has_value());
        progress(++best.runs, scale, moves.has_value());
    }

    if (search.best() == 0)
        throw std::runtime_error(
            "No layout with all islands was found in the time. Give more seconds or a smaller margin."
        );

    best.scale = search.best();
    best.seconds = seconds_since(start);

    return best;
}
