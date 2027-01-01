// How many sheets some pieces need, estimated quickly: to compare ways to cut a mesh, not to nest.
//
// Pieces and sheets become rows of cells. The largest piece comes first, in four directions along
// its smallest rectangle, to the lowest free place of the first sheet that has one. A nest of the
// solvers is tighter, but a cut that is better here is better there as a rule.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "sheet_fit.h"

namespace on_core::mesh_unrolling {

/// Rows of cells, 64 in a word.
struct CellRows {
    int width = 0;
    int height = 0;
    int words = 0; // per row
    std::vector<uint64_t> bits;
    int count = 0; // cells in use
    int first = 0; // all rows before it are full

    CellRows(int w, int h)
        : width(w), height(h), words(w / 64 + 2), bits(static_cast<size_t>(words) * h, 0) {
    }

    bool same_as(const CellRows& o) const {
        return width == o.width && height == o.height && bits == o.bits;
    }

    bool is_full(int y) const {
        for (int x = 0; x < width; x++)
            if (!(bits[static_cast<size_t>(y) * words + x / 64] >> (x % 64) & 1))
                return false;

        return true;
    }

    void set(int x, int y) {
        uint64_t& word = bits[static_cast<size_t>(y) * words + x / 64];
        const uint64_t bit = uint64_t{1} << (x % 64);
        count += !(word & bit);
        word |= bit;
    }
};

/// Estimates the sheets for pieces.
class SheetEstimate {
    const double width_;
    const double height_;
    double cell_;
    std::vector<CellRows> sheets_;
    int top_ = 0; // rows in use on the last sheet

    // the piece before this one: the same piece again fits no earlier place
    std::vector<CellRows> before_;
    int before_sheet_ = 0;
    int before_row_ = 0;

public:
    SheetEstimate(double width, double height) : width_(width), height_(height) {
        const double CELLS = 160; // along the longer side
        const double FEWEST = 8;  // along the shorter one
        const double MOST = 4096; // along the longer side of a very thin sheet
        const double longer = std::max(width, height);
        cell_ = std::max(std::min(longer / CELLS, std::min(width, height) / FEWEST), longer / MOST);
    }

    /// Sheets in use, the last one by its share. rings: of every piece its outline and holes.
    double count(std::vector<std::vector<std::vector<Point2a>>> pieces) {
        std::vector<std::pair<double, int>> order;

        for (size_t p = 0; p < pieces.size(); p++)
            order.push_back({-smallest_rectangle(hull_of(pieces[p][0])), static_cast<int>(p)});

        std::sort(order.begin(), order.end());
        int single = 0; // too large for a sheet: one each

        for (const auto& [size, p] : order)
            single += !place(pieces[p]);

        if (sheets_.empty())
            return single;

        return single + static_cast<double>(sheets_.size()) - 1 +
               static_cast<double>(top_) / sheets_.back().height;
    }

private:
    bool place(const std::vector<std::vector<Point2a>>& rings) {
        const std::vector<Point2a> hull = hull_of(rings[0]);
        double angle = angle_of_rectangle(hull);
        std::vector<CellRows> turned = quarters(rings, angle);

        if (turned.empty() && fits_along_side(
                                  hull,
                                  width_,
                                  height_,
                                  1e-4 * cell_,
                                  angle
                              ))
            turned = quarters(rings, angle);

        if (turned.empty())
            return false;

        const bool again = turned.size() == before_.size() &&
                           std::equal(
                               turned.begin(),
                               turned.end(),
                               before_.begin(), [](const CellRows& a, const CellRows& b) {
                                   return a.same_as(b);
                               }
                           );

        if (!again) {
            before_ = turned;
            before_sheet_ = 0;
            before_row_ = 0;
        }

        for (size_t s = before_sheet_; s <= sheets_.size(); s++) {
            if (s == sheets_.size()) {
                sheets_.emplace_back(sheet_width(), sheet_height());
                top_ = 0;
            }

            if (place_on(static_cast<int>(s), turned))
                return true;
        }

        return false;
    }

    /// The piece in four directions, those that fit the sheet.
    std::vector<CellRows> quarters(
        const std::vector<std::vector<Point2a>>& rings, double angle
    ) const {
        std::vector<CellRows> turned;

        for (int quarter = 0; quarter < 4; quarter++) {
            CellRows cells = cells_of(rings, -angle + quarter * std::acos(0.0));

            if (cells.width > 0 &&
                std::none_of(turned.begin(), turned.end(), [&](const CellRows& t) {
                    return t.same_as(cells);
                }))
                turned.push_back(std::move(cells));
        }

        return turned;
    }

    int sheet_width() const {
        return std::max(1, static_cast<int>(width_ / cell_ + 1e-6));
    }

    int sheet_height() const {
        return std::max(1, static_cast<int>(height_ / cell_ + 1e-6));
    }

    /// Puts the piece where its top is lowest.
    bool place_on(int s, const std::vector<CellRows>& turned) {
        CellRows& sheet = sheets_[s];

        if (sheet.count + turned[0].count > 1.02 * sheet.width * sheet.height)
            return false;

        int best_top = std::numeric_limits<int>::max();
        int best_x = 0;
        int best_y = 0;
        const CellRows* best = nullptr;

        for (const CellRows& piece : turned)
            for (int y = std::max(sheet.first, s == before_sheet_ ? before_row_ : 0);
                y + piece.height <= std::min(sheet.height, best_top - 1); y++) {
                const int x = free_place(sheet, piece, y);

                if (x < 0)
                    continue;

                best = &piece;
                best_top = y + piece.height;
                best_x = x;
                best_y = y;
                break;
            }

        if (!best)
            return false;

        before_sheet_ = s;
        before_row_ = turned.size() == 1 ? best_y : 0;

        for (int row = 0; row < best->height; row++)
            for (int x = 0; x < best->width; x++)
                if (best->bits[static_cast<size_t>(row) * best->words + x / 64] >> (x % 64) & 1)
                    sheet.set(best_x + x, best_y + row);

        while (sheet.first < sheet.height && sheet.is_full(sheet.first))
            sheet.first++;

        if (s + 1 == static_cast<int>(sheets_.size()))
            top_ = std::max(top_, best_top);

        return true;
    }

    /// The first free column for a piece on row y, -1 = none.
    static int free_place(const CellRows& sheet, const CellRows& piece, int y) {
        for (int x = 0; x + piece.width <= sheet.width; x++)
            if (is_free(
                    sheet,
                    piece,
                    x,
                    y
                ))
                return x;

        return -1;
    }

    static bool is_free(
        const CellRows& sheet,
        const CellRows& piece,
        int x,
        int y
    ) {
        const int word = x / 64;
        const int shift = x % 64;

        for (int row = 0; row < piece.height; row++) {
            const uint64_t* there = &sheet.bits[static_cast<size_t>(y + row) * sheet.words + word];
            const uint64_t* here = &piece.bits[static_cast<size_t>(row) * piece.words];

            for (int k = 0; k * 64 < piece.width; k++) {
                const uint64_t high = shift ? here[k] >> (64 - shift) : 0;

                if ((here[k] << shift & there[k]) ||
                    (high && word + k + 1 < sheet.words && (high & there[k + 1])))
                    return false;
            }
        }

        return true;
    }

    /// The cells of a piece, at least one; none when it does not fit the sheet.
    CellRows cells_of(const std::vector<std::vector<Point2a>>& rings, double angle) const {
        const double c = std::cos(angle) / cell_;
        const double s = std::sin(angle) / cell_;
        std::vector<std::vector<Point2a>> turned;
        double x0 = std::numeric_limits<double>::max();
        double y0 = x0;
        double x1 = -x0;
        double y1 = -x0;

        for (const std::vector<Point2a>& ring : rings) {
            turned.emplace_back();

            for (const Point2a& p : ring) {
                turned.back().push_back({c * p[0] - s * p[1], s * p[0] + c * p[1]});
                x0 = std::min(x0, turned.back().back()[0]);
                x1 = std::max(x1, turned.back().back()[0]);
                y0 = std::min(y0, turned.back().back()[1]);
                y1 = std::max(y1, turned.back().back()[1]);
            }
        }

        // what fits the sheet to a hair must not need a cell more
        const double HAIR = 1e-4;
        const double wide = std::max(1.0, std::ceil(x1 - x0 - HAIR));
        const double high = std::max(1.0, std::ceil(y1 - y0 - HAIR));

        if (wide > sheet_width() || high > sheet_height())
            return {0, 0};

        CellRows cells(static_cast<int>(wide), static_cast<int>(high));

        for (int y = 0; y < cells.height; y++)
            fill_row(
                turned,
                x0,
                y0 + y + 0.5,
                y,
                cells
            );

        if (cells.count == 0)
            cells.set(0, 0);

        return cells;
    }

    static void fill_row(
        const std::vector<std::vector<Point2a>>& rings,
        double x0,
        double at,
        int y,
        CellRows& cells
    ) {
        std::vector<double> crossings;

        for (const std::vector<Point2a>& ring : rings)
            for (size_t k = 0; k < ring.size(); k++) {
                const Point2a& p = ring[k];
                const Point2a& q = ring[(k + 1) % ring.size()];

                if ((p[1] <= at) != (q[1] <= at))
                    crossings.push_back(p[0] + (at - p[1]) / (q[1] - p[1]) * (q[0] - p[0]) - x0);
            }

        std::sort(crossings.begin(), crossings.end());

        for (size_t k = 0; k + 1 < crossings.size(); k += 2)
            for (int x = std::max(0, static_cast<int>(crossings[k] + 0.25));
                x < cells.width && x < crossings[k + 1] - 0.25; x++)
                cells.set(x, y);
    }
};

} // namespace on_core::mesh_unrolling
