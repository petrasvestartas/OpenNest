#pragma once
// Collects the lines and curves of a drawing. OpenNest joins them to outlines and finds the holes,
// see on_drawing in on_core_capi.h.
#include "job.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

class Drawing {
public:
    explicit Drawing(const ReadOptions& options) : options_(options) {
    }

    double tolerance() const {
        return options_.tolerance;
    } // for curves

    // Lines from point to point. closed: also from the last point to the first.
    void add_lines(const Ring& points, bool closed, const std::string& layer);
    // A curve as points, from its start to its end. closed: both are the same point.
    void add_curve(const Ring& points, bool closed, const std::string& layer);

    // Something a reader does not know. All of one kind are reported in one line.
    void add_unknown(const std::string& kind) {
        ++unknown_[kind];
    }

    double size() const; // the longer side
    Job to_job() const;

private:
    struct Piece {
        Ring points;
        int kind;   // 0 = line, 2 = curve, as in on_drawing_create
        int closed; // pieces with the same number are one closed curve, -1 = loose
    };

    std::vector<Piece>& pieces_on(const std::string& layer);
    std::vector<Polygon> outlines(
        const std::vector<Piece>& pieces, std::vector<std::string>& remarks
    ) const;

    ReadOptions options_;
    std::vector<Piece> parts_;
    std::vector<Piece> sheets_;
    int closed_count_ = 0;
    std::map<std::string, int> unknown_;
};

// Calls `draw`, which adds everything in a file to a drawing. When no tolerance is given it is
// called twice: first with rough curves, for the size of the drawing.
Job job_from_drawing(const ReadOptions& options, const std::function<void(Drawing&)>& draw);
