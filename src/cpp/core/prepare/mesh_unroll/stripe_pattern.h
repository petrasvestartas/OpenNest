// Where the borders of the stripes cross the edges of a mesh.
//
// Stripe patterns after Knoeppel, Crane, Pinkall and Schroeder, "Stripe Patterns on Surfaces" (ACM
// Transactions on Graphics 34/4, 2015), written anew from the paper: every point has a place in a
// wave that runs across the stripes, as a complex number. Neighbours should differ by their way
// across the stripes over the width. The smoothest such wave is the lowest eigenvector of a sparse
// matrix. It keeps the width of the stripes even, and starts or ends one where there is no room.
#pragma once
#include <cmath>
#include <complex>
#include <map>
#include <utility>
#include <vector>

#include "direction_field.h"

namespace on_core::mesh_unrolling {

/// Places on an edge between 0 and 1, from its smaller point, in rising order.
using Crossings = std::map<std::pair<int, int>, std::vector<double>>;

/// The wave and how it changes along every edge.
class StripePattern {
    using Complex = std::complex<double>;

    struct Step {
        int a;
        int b;
        double weight;
        double turn;  // of the wave from a to b
        bool against; // the stripes at b are counted the other way round
    };

    const TriangleMesh& mesh_;
    std::vector<Step> steps_;
    std::vector<double> diagonal_;
    std::vector<Complex> wave_;

public:
    /// directions: per point the unit vector along its stripe.
    StripePattern(const TriangleMesh& mesh, const std::vector<Point3a>& directions, double width)
        : mesh_(mesh), diagonal_(mesh.points.size(), 0) {
        const double FULL = 2 * std::acos(-1.0);

        for (const auto& [edge, weight] : mesh.edges) {
            const auto [a, b] = edge;
            const Point3a way = minus(mesh.points[b], mesh.points[a]);
            const Point3a across_a = outer(mesh.normals[a], directions[a]);
            const Point3a across_b = outer(mesh.normals[b], directions[b]);
            const bool against = inner(across_a, across_b) < 0;
            const double turn = FULL / width * 0.5 *
                                (inner(way, across_a) + (against ? -1 : 1) * inner(way, across_b));
            steps_.push_back(
                {a,
                    b,
                    weight,
                    turn,
                    against}
            );
            diagonal_[a] += weight;
            diagonal_[b] += weight;
        }

        solve();
    }

    Crossings crossings() const {
        const double FULL = 2 * std::acos(-1.0);
        Crossings out;

        for (const Step& s : steps_) {
            const double from = std::arg(wave_[s.a]);
            const double to = s.against ? -std::arg(wave_[s.b]) : std::arg(wave_[s.b]);
            const double turn = s.turn + std::remainder(to - from - s.turn, FULL);
            std::vector<double>& places = out[{s.a, s.b}];

            if (turn == 0)
                continue;

            const double low = std::min(from, from + turn);
            const double high = std::max(from, from + turn);

            for (double k = std::ceil(low / FULL); k * FULL < high; k++) {
                const double at = (k * FULL - from) / turn;

                if (at > 0 && at < 1)
                    places.push_back(at);
            }

            std::sort(places.begin(), places.end());
        }

        return out;
    }

private:
    /// The matrix of the energy plus a little of the areas, which keeps it positive.
    std::vector<Complex> times(const std::vector<Complex>& x, double shift) const {
        std::vector<Complex> y(x.size());

        for (size_t p = 0; p < x.size(); p++)
            y[p] = (diagonal_[p] + shift * mesh_.areas[p]) * x[p];

        for (const Step& s : steps_) {
            const Complex turned = std::polar(1.0, s.turn);

            if (s.against) {
                y[s.b] -= s.weight * std::conj(turned * x[s.a]);
                y[s.a] -= s.weight * std::conj(turned * x[s.b]);
            } else {
                y[s.b] -= s.weight * turned * x[s.a];
                y[s.a] -= s.weight * std::conj(turned) * x[s.b];
            }
        }

        return y;
    }

    static double dot(const std::vector<Complex>& a, const std::vector<Complex>& b) {
        double sum = 0;

        for (size_t k = 0; k < a.size(); k++)
            sum += a[k].real() * b[k].real() + a[k].imag() * b[k].imag();

        return sum;
    }

    /// Solves for the next wave with conjugate gradients, from the last one on.
    void improve(const std::vector<Complex>& right, double shift, std::vector<Complex>& x) const {
        const int MOST = 400;
        const double CLOSE = 1e-5;
        std::vector<Complex> rest = times(x, shift);
        std::vector<Complex> scaled(x.size());
        const auto scale = [&] {
            for (size_t p = 0; p < x.size(); p++)
                scaled[p] = rest[p] / std::max(diagonal_[p] + shift * mesh_.areas[p], 1e-300);
        };

        for (size_t p = 0; p < x.size(); p++)
            rest[p] = right[p] - rest[p];

        scale();
        std::vector<Complex> way = scaled;
        double now = dot(rest, scaled);
        const double stop = CLOSE * CLOSE * dot(right, right);

        for (int k = 0; k < MOST && dot(rest, rest) > stop; k++) {
            const std::vector<Complex> moved = times(way, shift);
            const double step = now / std::max(dot(way, moved), 1e-300);

            for (size_t p = 0; p < x.size(); p++) {
                x[p] += step * way[p];
                rest[p] -= step * moved[p];
            }

            scale();
            const double next = dot(rest, scaled);

            for (size_t p = 0; p < x.size(); p++)
                way[p] = scaled[p] + next / now * way[p];

            now = next;
        }
    }

    /// The lowest eigenvector by inverse iteration. The start is the same every time.
    void solve() {
        const int ROUNDS = 25;
        double area = 0;
        double weight = 0;

        for (size_t p = 0; p < diagonal_.size(); p++) {
            area += mesh_.areas[p];
            weight += diagonal_[p];
        }

        const double shift = 1e-5 * weight / std::max(area, 1e-300);

        for (size_t p = 0; p < diagonal_.size(); p++)
            wave_.push_back(std::polar(1.0, 2.399963 * static_cast<double>(p % 1000)));

        for (int round = 0; round < ROUNDS; round++) {
            std::vector<Complex> right = wave_;

            for (size_t p = 0; p < right.size(); p++)
                right[p] *= mesh_.areas[p];

            improve(right, shift, wave_);
            double size = 0;

            for (size_t p = 0; p < wave_.size(); p++)
                size += mesh_.areas[p] * std::norm(wave_[p]);

            size = std::sqrt(std::max(size / std::max(area, 1e-300), 1e-300));

            for (Complex& v : wave_)
                v /= size;
        }
    }
};

} // namespace on_core::mesh_unrolling
