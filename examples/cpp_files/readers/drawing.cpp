#include "drawing.hpp"

#include "on_core_capi.h"

#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>

namespace {

// The roles of on_drawing_result.
enum Role {
    outline,
    hole,
    engraving,
    open_line,
    crosses_itself,
    paper_frame,
    pointer_line,
    role_count
};

const std::array<const char*, role_count> left_out{
    "",
    "",
    "lines inside of parts are engravings. They were left out.",
    "open lines were left out. A larger --gap joins ends that do not meet.",
    "outlines cross themselves. They were left out.",
    "lines of a paper frame or title block were left out.",
    "pointer lines or centre marks were left out.",
};

struct DestroyDrawing {
    void operator()(on_drawing* drawing) const {
        on_drawing_destroy(drawing);
    }
};

using JoinedLines = std::unique_ptr<on_drawing, DestroyDrawing>;

// Lines and curves that OpenNest joined end to end, with what they are good for.
struct Chain {
    int role = 0;
    int owner = -1; // of a hole: the chain around it
    Ring points;
};

struct JoinResult {
    std::vector<Chain> chains;
    int doubles = 0; // lines that lie on others, of which one was taken
};

// curves: the points of every piece that was given to on_drawing_create.
JoinResult read_result(const JoinedLines& joined, const std::vector<const Ring*>& curves) {
    int counts[3]; // chains, pieces of all chains, marks
    on_drawing_counts(joined.get(), counts);
    // One mark more than there are: the function takes no empty list.
    std::vector<int> roles(counts[0]);
    std::vector<int> owners(counts[0]);
    std::vector<int> sizes(counts[0]);
    std::vector<int> flags(counts[1]);
    std::vector<int> sources(counts[1]);
    std::vector<int> marks(counts[2] + 1);
    std::vector<double> ends(6 * (size_t)counts[1]);
    std::vector<double> places(2 * (size_t)counts[2] + 2);
    const int error = on_drawing_result(
        joined.get(),
        roles.data(),
        owners.data(),
        sizes.data(),
        flags.data(),
        sources.data(),
        ends.data(),
        marks.data(),
        places.data()
    );

    if (error != 0)
        throw std::runtime_error("The joined outlines could not be read.");

    JoinResult result;
    result.doubles = (int)std::count(marks.begin(), marks.end() - 1, 0);
    size_t piece = 0;

    for (size_t c = 0; c < roles.size(); ++c) {
        Chain chain{roles[c], owners[c], {}};

        for (const size_t end = piece + sizes[c]; piece < end; ++piece) {
            const bool is_curve = (flags[piece] & 2) != 0;
            const bool turned = (flags[piece] & 4) != 0;
            Ring points{{ends[6 * piece], ends[6 * piece + 1]}}; // a line may have got new ends

            if (is_curve)
                points = *curves[sources[piece]];

            if (is_curve && turned)
                std::reverse(points.begin(), points.end());

            if (is_curve)
                points.pop_back(); // it is the start of the next piece

            chain.points.insert(chain.points.end(), points.begin(), points.end());
        }

        result.chains.push_back(chain);
    }

    return result;
}

std::vector<Polygon> polygons_of(const std::vector<Chain>& chains) {
    std::vector<Polygon> polygons;
    std::vector<int> polygon_of(chains.size(), -1);

    for (size_t c = 0; c < chains.size(); ++c) {
        if (chains[c].role != outline)
            continue;

        polygon_of[c] = (int)polygons.size();
        polygons.push_back({chains[c].points, {}});
    }

    for (const Chain& chain : chains)
        if (chain.role == hole)
            polygons[polygon_of[chain.owner]].holes.push_back(chain.points);

    return polygons;
}

} // namespace

std::vector<Drawing::Piece>& Drawing::pieces_on(const std::string& layer) {
    if (options_.is_sheet_layer(layer))
        return sheets_;

    return parts_;
}

void Drawing::add_lines(const Ring& points, bool closed, const std::string& layer) {
    int number;

    if (closed)
        number = closed_count_++;
    else
        number = -1;

    size_t count;

    if (closed)
        count = points.size();
    else
        count = points.size() - 1;

    for (size_t i = 0; i < count; ++i) {
        const Point start = points[i];
        const Point end = points[(i + 1) % points.size()];

        if (distance(start, end) > 0)
            pieces_on(layer).push_back({{start, end}, 0, number});
    }
}

void Drawing::add_curve(const Ring& points, bool closed, const std::string& layer) {
    pieces_on(layer).push_back({points, 2, closed ? closed_count_++ : -1});
}

double Drawing::size() const {
    Box box;

    for (const std::vector<Piece>* pieces : {&parts_, &sheets_})
        for (const Piece& piece : *pieces)
            box.add(piece.points);

    return std::fmax(0, std::fmax(box.width(), box.height()));
}

std::vector<Polygon> Drawing::outlines(
    const std::vector<Piece>& pieces, std::vector<std::string>& remarks
) const {
    if (pieces.empty())
        return {};

    std::vector<int> kinds;
    std::vector<int> closed;
    std::vector<int> sizes;
    std::vector<double> xy;
    std::vector<const Ring*> curves;

    for (const Piece& piece : pieces) {
        kinds.push_back(piece.kind);
        closed.push_back(piece.closed);
        sizes.push_back((int)piece.points.size());
        curves.push_back(&piece.points);

        for (const Point& p : piece.points)
            xy.insert(xy.end(), {p.x, p.y});
    }

    const JoinedLines joined(on_drawing_create(
        (int)pieces.size(),
        kinds.data(),
        closed.data(),
        sizes.data(),
        xy.data(),
        options_.tolerance,
        std::max(options_.gap, options_.tolerance),
        0
    ));

    if (!joined)
        throw std::runtime_error("The lines of the drawing could not be joined.");

    const auto [chains, doubles] = read_result(joined, curves);

    if (doubles > 0)
        remarks.push_back(std::to_string(doubles) + " lines lay on others. They were taken once.");

    for (int role = engraving; role < role_count; ++role) {
        const auto found = std::count_if(chains.begin(), chains.end(), [&](const Chain& c) {
            return c.role == role;
        });

        if (found > 0)
            remarks.push_back(std::to_string(found) + " " + left_out[role]);
    }

    return polygons_of(chains);
}

Job Drawing::to_job() const {
    Job job;

    for (const Polygon& part : outlines(parts_, job.remarks))
        job.parts.push_back({part});

    job.sheets = outlines(sheets_, job.remarks);
    job.tolerance = options_.tolerance;

    for (const auto& [kind, count] : unknown_)
        job.remarks.push_back("Not read: " + kind + ", " + std::to_string(count) + " times.");

    return job;
}

Job job_from_drawing(const ReadOptions& options, const std::function<void(Drawing&)>& draw) {
    ReadOptions with_tolerance = options;

    if (options.tolerance == 0) {
        with_tolerance.tolerance = 1e100; // a few points per curve
        Drawing rough(with_tolerance);
        draw(rough);
        with_tolerance.tolerance = invisible * rough.size();
    }

    if (with_tolerance.tolerance == 0)
        return {}; // nothing in it, or all in one point

    Drawing drawing(with_tolerance);
    draw(drawing);

    return drawing.to_job();
}
