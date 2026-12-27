#include "nest_job.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

#include "kerf.h"

// The kerf in a nesting job: room for the tool between the parts, the lines to cut, and what a user
// should know about them.
namespace on_core {
namespace {

std::string number(double value) {
    std::ostringstream text;
    text << value;

    return text.str();
}

std::vector<std::vector<double>> flat_rings(const std::vector<std::vector<Point3>>& rings) {
    std::vector<std::vector<double>> out;

    for (const std::vector<Point3>& ring : rings) {
        out.emplace_back();

        for (const Point3& p : ring) {
            out.back().push_back(p.x);
            out.back().push_back(p.y);
        }
    }

    return out;
}

} // namespace

int kerf_room(
    double kerf,
    double& spacing,
    double& margin,
    std::string& text
) {
    int raised = 0;
    text.clear();

    // The edge of the sheet needs no whole kerf: a margin "as the spacing" follows the spacing that
    // was asked for.
    if (margin < 0)
        margin = std::max(spacing, 0.5 * kerf);

    if (kerf == 0)
        return 0;

    if (spacing < kerf) {
        text = "The spacing is " + number(kerf) + " instead of " + number(std::max(0.0, spacing)) +
               ": parts need the width of the cut between them.";
        spacing = kerf;
        raised = 1;
    }

    if (margin < 0.5 * kerf) {
        text += std::string(raised ? "\n" : "") + "The margin is " + number(0.5 * kerf) +
                " instead of " + number(margin) + ": the cut needs half its width beside a part.";
        margin = 0.5 * kerf;
        raised |= 2;
    }

    return raised;
}

on_nest_options NestJob::with_kerf(const on_nest_options& options) {
    on_nest_options o = options;
    kerf = o.kerf;
    kerf_messages.clear();
    cuts.clear();

    if (!(kerf >= 0) || std::isinf(kerf))
        throw std::invalid_argument("The kerf must be 0 or more.");

    if (kerf == 0)
        return o;

    if (!drawn())
        throw std::invalid_argument("A kerf needs sheets and parts as drawn.");

    std::string text;
    const int raised = kerf_room(
        kerf,
        o.spacing,
        o.margin,
        text
    );
    size_t first;

    if (raised & 1)
        first = std::min(text.find('\n'), text.size());
    else
        first = 0;

    if (raised & 1)
        kerf_messages.push_back(
            {ON_MESSAGE_KERF_ROOM,
                -1,
                1,
                text.substr(0, first)}
        );

    if (raised & 2)
        kerf_messages.push_back(
            {ON_MESSAGE_KERF_ROOM,
                -1,
                2,
                text.substr((raised & 1) ? first + 1 : 0)}
        );

    return o;
}

void NestJob::make_cuts() {
    if (!drawn())
        return;

    const std::vector<Instance> placed = drawn_result().parts;
    std::vector<KerfPart> parts;
    std::vector<CutRing> of; // part, copy and sheet of every one of them
    std::vector<double> heights;
    int copy = 0;

    for (size_t i = 0; i < placed.size(); i++) {
        if (i > 0 && placed[i].group == placed[i - 1].group)
            copy = copy + 1;
        else
            copy = 0;

        if (placed[i].sheet < 0)
            continue;

        const on_placement& m = placed[i].at;
        const std::vector<std::vector<Point3>>& rings = drawn_parts[placed[i].group].rings;
        parts.push_back({flat_rings(rings), placed[i].sheet});

        for (std::vector<double>& ring : parts.back().rings)
            for (size_t k = 0; k + 1 < ring.size(); k += 2) {
                const double x = ring[k];
                const double y = ring[k + 1];
                ring[k] = m.m00 * x + m.m01 * y + m.tx;
                ring[k + 1] = m.m10 * x + m.m11 * y + m.ty;
            }

        of.push_back(
            {placed[i].group,
                copy,
                placed[i].sheet,
                false, {}}
        );
        heights.push_back(rings[0][0].z + m.tz);
    }

    std::vector<KerfLoop> loops;

    if (kerf > 0)
        loops = kerf_loops(parts, kerf);
    else
        for (size_t p = 0; p < parts.size(); p++)
            for (size_t r = 0; r < parts[p].rings.size(); r++)
                loops.push_back(
                    {parts[p].rings[r],
                        static_cast<int>(p),
                        static_cast<int>(r),
                        r > 0}
                );

    for (const KerfLoop& loop : loops) {
        CutRing ring = of[loop.part];
        ring.hole = loop.hole;

        for (size_t k = 0; k + 1 < loop.xy.size(); k += 2)
            ring.points.push_back({loop.xy[k], loop.xy[k + 1], heights[loop.part]});

        cuts.push_back(std::move(ring));
    }

    if (kerf == 0)
        return;

    for (size_t p = 0; p < drawn_parts.size(); p++) {
        int closed = 0;
        int narrow = 0;
        const std::vector<std::vector<double>> rings = flat_rings(drawn_parts[p].rings);

        for (size_t r = 0; r < rings.size(); r++) {
            const int places = narrow_places(rings[r], r > 0, kerf);

            if (places < 0)
                closed++;
            else
                narrow += places;
        }

        const std::string part = "Part " + std::to_string(p) + ": ";
        const int at = static_cast<int>(p);

        if (closed)
            kerf_messages.push_back(
                {ON_MESSAGE_KERF_HOLE,
                    at,
                    closed,
                    part + std::to_string(closed) +
                        (closed == 1 ? " hole is not cut: it is" : " holes are not cut: they are") +
                        " narrower than the kerf."}
            );

        if (narrow)
            kerf_messages.push_back(
                {ON_MESSAGE_KERF_NARROW,
                    at,
                    narrow,
                    part + "material stays in " + std::to_string(narrow) +
                        (narrow == 1 ? " notch or inside corner that is"
                                     : " notches or inside corners that are") +
                        " too narrow for the kerf."}
            );
    }

    for (const KerfGap& gap : kerf_gaps(parts, kerf)) {
        if (!gap.tight(kerf))
            continue;

        const CutRing& a = of[gap.a];
        const CutRing& b = of[gap.b];
        kerf_messages.push_back(
            {ON_MESSAGE_KERF_NEAR,
                a.part,
                b.part,
                "Part " + std::to_string(a.part) + ", copy " + std::to_string(a.copy) +
                    ", and part " + std::to_string(b.part) + ", copy " + std::to_string(b.copy) +
                    ", are " + number(gap.width) + " apart at " + number(gap.x) + ", " +
                    number(gap.y) +
                    ": that is less than the kerf, and one of them is damaged by the cut."}
        );
    }
}

} // namespace on_core
