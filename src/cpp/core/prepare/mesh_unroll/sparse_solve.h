// Solves a sparse symmetric system by Cholesky's method.
//
// The unknowns are numbered outwards from one end of the mesh (reverse Cuthill-McKee), which keeps
// what is not zero near the diagonal. Each row is then stored from its first number to the diagonal.
#pragma once
#include <algorithm>
#include <cmath>
#include <queue>
#include <stdexcept>
#include <utility>
#include <vector>

namespace on_core::mesh_unrolling {

/// Per row its neighbours with their values; the diagonal is stored apart.
struct SparseMatrix {
    std::vector<double> diagonal;
    std::vector<std::vector<std::pair<int, double>>> beside;
};

/// The factor of a positive definite matrix.
class Cholesky {
    std::vector<int> row_of_; // per unknown its row
    std::vector<int> first_;  // per row its first column
    std::vector<std::vector<double>> rows_;

public:
    explicit Cholesky(const SparseMatrix& matrix) {
        const int n = static_cast<int>(matrix.diagonal.size());
        const std::vector<int> order = order_of(matrix);
        row_of_.resize(n);

        for (int r = 0; r < n; r++)
            row_of_[order[r]] = r;

        for (int r = 0; r < n; r++) {
            int first = r;

            for (const auto& [other, value] : matrix.beside[order[r]])
                first = std::min(first, row_of_[other]);

            std::vector<double> row(r - first + 1, 0.0);
            row.back() = matrix.diagonal[order[r]];

            for (const auto& [other, value] : matrix.beside[order[r]])
                if (row_of_[other] < r)
                    row[row_of_[other] - first] += value;

            first_.push_back(first);
            rows_.push_back(std::move(row));
            factor(r);
        }
    }

    std::vector<double> solve(const std::vector<double>& right) const {
        const int n = static_cast<int>(rows_.size());
        std::vector<double> x(n);

        for (int k = 0; k < n; k++)
            x[row_of_[k]] = right[k];

        for (int r = 0; r < n; r++) {
            for (int c = first_[r]; c < r; c++)
                x[r] -= rows_[r][c - first_[r]] * x[c];

            x[r] /= rows_[r].back();
        }

        for (int r = n - 1; r >= 0; r--) {
            x[r] /= rows_[r].back();

            for (int c = first_[r]; c < r; c++)
                x[c] -= rows_[r][c - first_[r]] * x[r];
        }

        std::vector<double> out(n);

        for (int k = 0; k < n; k++)
            out[k] = x[row_of_[k]];

        return out;
    }

private:
    /// Turns row r into a row of the factor.
    void factor(int r) {
        std::vector<double>& row = rows_[r];
        const int first = first_[r];
        double rest = row.back();

        for (int c = first; c < r; c++) {
            const std::vector<double>& upper = rows_[c];
            const int from = std::max(first, first_[c]);
            double sum = row[c - first];

            for (int k = from; k < c; k++)
                sum -= row[k - first] * upper[k - first_[c]];

            row[c - first] = sum / upper.back();
            rest -= row[c - first] * row[c - first];
        }

        if (!(rest > 0))
            throw std::runtime_error("matrix");

        row.back() = std::sqrt(rest);
    }

    /// All unknowns from `start` outwards, neighbours with few neighbours first.
    static std::vector<int> walk(const SparseMatrix& matrix, int start, std::vector<char>& seen) {
        std::vector<int> out{start};
        seen[start] = 1;

        for (size_t next = 0; next < out.size(); next++) {
            const size_t begin = out.size();

            for (const auto& [other, value] : matrix.beside[out[next]])
                if (!seen[other]) {
                    seen[other] = 1;
                    out.push_back(other);
                }

            std::stable_sort(out.begin() + begin, out.end(), [&](int a, int b) {
                return matrix.beside[a].size() < matrix.beside[b].size();
            });
        }

        return out;
    }

    static std::vector<int> order_of(const SparseMatrix& matrix) {
        const int n = static_cast<int>(matrix.diagonal.size());
        std::vector<char> seen(n, 0);
        std::vector<int> order;

        for (int k = 0; k < n; k++) {
            if (seen[k])
                continue;

            // the last one of a walk is at an end of the mesh: start there
            std::vector<int> group = walk(matrix, k, seen);

            for (int round = 0; round < 2; round++) {
                for (int g : group)
                    seen[g] = 0;

                group = walk(matrix, group.back(), seen);
            }

            order.insert(order.end(), group.begin(), group.end());
        }

        std::reverse(order.begin(), order.end());

        return order;
    }
};

} // namespace on_core::mesh_unrolling
