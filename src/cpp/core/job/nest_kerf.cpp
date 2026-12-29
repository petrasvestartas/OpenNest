#include "nest_job.h"

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>

#include "../cutting/kerf.h"

// The kerf in a nesting job: room for the tool between the parts, the lines to cut, and what a user
// should know about them.
namespace on_core {
namespace {

std::string number(double value) {
    std::ostringstream text;
    text << value;

    return text.str();
}

/// The rings without their heights.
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

using CutRing = NestJob::CutRing;
using Message = NestJob::Message;

/// The parts as drawn, moved to their places.
struct PlacedParts {
    std::vector<KerfPart> parts;
    std::vector<CutRing> of; // part, copy and sheet of every one of them
    std::vector<double> heights;
};

/// Moves the drawn parts to their places and counts the copies.
PlacedParts placed_parts(
    const std::vector<Instance>& placed, const std::vector<GroupEntry>& drawn
) {
    PlacedParts out;
    int copy = 0;

    for (size_t i = 0; i < placed.size(); i++) {
        if (i > 0 && placed[i].group == placed[i - 1].group)
            copy++;
        else
            copy = 0;

        if (placed[i].sheet < 0)
            continue;

        const on_placement& m = placed[i].at;
        const std::vector<std::vector<Point3>>& rings = drawn[placed[i].group].rings;
        out.parts.push_back({flat_rings(rings), placed[i].sheet});

        for (std::vector<double>& ring : out.parts.back().rings)
            for (size_t k = 0; k + 1 < ring.size(); k += 2) {
                const double x = ring[k];
                const double y = ring[k + 1];
                ring[k] = m.m00 * x + m.m01 * y + m.tx;
                ring[k + 1] = m.m10 * x + m.m11 * y + m.ty;
            }

        out.of.push_back(
            {placed[i].group,
                copy,
                placed[i].sheet,
                false, {}}
        );
        out.heights.push_back(rings[0][0].z + m.tz);
    }

    return out;
}

/// Without a kerf the tool follows the outlines.
std::vector<KerfLoop> outlines_of(const std::vector<KerfPart>& parts) {
    std::vector<KerfLoop> loops;

    for (size_t p = 0; p < parts.size(); p++)
        for (size_t r = 0; r < parts[p].rings.size(); r++)
            loops.push_back(
                {parts[p].rings[r],
                    static_cast<int>(p),
                    static_cast<int>(r),
                    r > 0}
            );

    return loops;
}

/// What the tool cannot cut in a part as drawn.
void tell_narrow(
    int part,
    const PartRings& rings,
    double kerf,
    std::vector<Message>& messages
) {
    int closed = 0;
    int narrow = 0;

    for (size_t r = 0; r < rings.size(); r++) {
        const int places = narrow_places(rings[r], r > 0, kerf);

        if (places < 0)
            closed++;
        else
            narrow += places;
    }

    const std::string name = "Part " + std::to_string(part) + ": ";

    if (closed) {
        std::string text = " holes are not cut: they are";

        if (closed == 1)
            text = " hole is not cut: it is";

        messages.push_back(
            {ON_MESSAGE_KERF_HOLE,
                part,
                closed,
                name + std::to_string(closed) + text + " narrower than the kerf."}
        );
    }

    if (narrow) {
        std::string text = " notches or inside corners that are";

        if (narrow == 1)
            text = " notch or inside corner that is";

        messages.push_back(
            {ON_MESSAGE_KERF_NARROW,
                part,
                narrow,
                name + "material stays in " + std::to_string(narrow) + text +
                    " too narrow for the kerf."}
        );
    }
}

std::string label(const CutRing& ring) {
    return std::to_string(ring.part) + ", copy " + std::to_string(ring.copy);
}

/// Writes a message for every pair of parts closer than the kerf.
void tell_near(const PlacedParts& placed, double kerf, std::vector<Message>& messages) {
    for (const KerfGap& gap : kerf_gaps(placed.parts, kerf)) {
        if (!gap.tight(kerf))
            continue;

        const CutRing& a = placed.of[gap.a];
        const CutRing& b = placed.of[gap.b];
        messages.push_back(
            {ON_MESSAGE_KERF_NEAR,
                a.part,
                b.part,
                "Part " + label(a) + ", and part " + label(b) + ", are " + number(gap.width) +
                    " apart at " + number(gap.x) + ", " + number(gap.y) +
                    ": that is less than the kerf, and one of them is damaged by the cut."}
        );
    }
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
    size_t first = 0;

    if (raised & 1) {
        first = std::min(text.find('\n'), text.size());
        kerf_messages.push_back(
            {ON_MESSAGE_KERF_ROOM,
                -1,
                1,
                text.substr(0, first)}
        );
    }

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

    const PlacedParts placed = placed_parts(drawn_result().parts, drawn_parts);
    std::vector<KerfLoop> loops;

    if (kerf > 0)
        loops = kerf_loops(placed.parts, kerf);
    else
        loops = outlines_of(placed.parts);

    for (const KerfLoop& loop : loops) {
        CutRing ring = placed.of[loop.part];
        ring.hole = loop.hole;

        for (size_t k = 0; k + 1 < loop.xy.size(); k += 2)
            ring.points.push_back({loop.xy[k], loop.xy[k + 1], placed.heights[loop.part]});

        cuts.push_back(std::move(ring));
    }

    if (kerf == 0)
        return;

    for (size_t p = 0; p < drawn_parts.size(); p++)
        tell_narrow(
            static_cast<int>(p),
            flat_rings(drawn_parts[p].rings),
            kerf,
            kerf_messages
        );

    tell_near(placed, kerf, kerf_messages);
}

} // namespace on_core
