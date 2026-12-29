#include "capi/nfp_nest_capi.h"
#include <cstring>
#include "OuterSimplify.h"

#include "NestingContext.h"
#include "NestingEngine.h"
#include "NfpWorker.h"
#include "EngineTurn.h"
#include "NFP.h"
#include "GeometryUtil.h"
#include "RectPack.h"
#include "../../core/improve/tidy_layout.h"
#include "../../core/geometry/clearance.h"
#include "../../core/geometry/unit_scale.h"
#include "../../core/geometry/shrink_outline.h"

#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <cstddef>
#include <functional>

using namespace nest;

#if defined(_WIN64) || defined(__x86_64__)
// ABI guard for the C# (NfpNestWrapper.cs) and ctypes (tools/bench3dm/engines.py) mirrors:
// new fields are only ever APPENDED.
static_assert(offsetof(NfpParams, exactVoids) == 136, "NfpParams layout changed");
static_assert(offsetof(NfpParams, smartRotations) == 140, "NfpParams layout changed");
static_assert(offsetof(NfpParams, rotationTiltDeg) == 144, "NfpParams layout changed");
static_assert(sizeof(NfpParams) == 152, "NfpParams layout changed");
static_assert(offsetof(NfpOptions, inputOrder) == 4, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, simplifiedSearch) == 8, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, extendedSearch) == 12, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, skipHoles) == 16, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, tidy) == 20, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, blocks) == 24, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, thinOutlines) == 28, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, exactFit) == 32, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, workLimit) == 36, "NfpOptions layout changed");
static_assert(offsetof(NfpOptions, startOrder) == 40, "NfpOptions layout changed");
static_assert(sizeof(NfpOptions) == 44, "NfpOptions layout changed");
#endif

// The solver behind nfp_nest_ex, in parts (one translation unit: other projects compile this file
// by name).
#include "solve.h"         // Job, Layout, the state of a call, the stages by name
#include "search.inc"      // one search: engine settings, rectangle packer, generations
#include "stage_holes.inc" // the stages: each changes the job or adds searches, and calls solve() again
#include "stage_tidy.inc"
#include "stage_exact_fit.inc"
#include "stage_thin_outlines.inc"
#include "stage_blocks.inc"
#include "stage_simplified_search.inc"

using namespace nfp_capi;

#ifdef OPENNEST_WEB
// tools/web/nfp_web.cpp
bool web_quiet() {
    return g_quiet;
}
#endif

// The stages of a call, outermost first. Each one that applies takes the job, runs solve() again
// with its own
// option switched off (or on other outlines) and returns the layout; kStageSkipped hands the job to
// the next one.
//
//   holes of parts    small parts into the holes of others, then the result as solid blocks
//                     stage_holes.inc
//   tidy              the search, then the finish that puts loose parts where they touch most
//                     stage_tidy.inc
//   exact fit         the search, then further searches if parts are left out or sheets wasted
//                     stage_exact_fit.inc
//   thin outlines     outlines with fewer points, never smaller
//                     stage_thin_outlines.inc
//   blocks            the search, then the job with pairs of equal parts as one part
//                     stage_blocks.inc
//   simplified search the search on enclosing outlines, then one placement on the given ones     stage_simplified_search.inc
//   search            the genetic search itself, or the rectangle packer
//                     search.inc
//
// The order matters: a stage sees the outlines of the stages above it. No stage but the search runs
// in the faithful mode (mode 0); holes, tidy and blocks do not run with an order of parts to keep.
int nfp_capi::solve(
    const Job& given,
    const NfpParams* params,
    const NfpOptions* options,
    const Layout& out
) {
    if (!params || given.part_count <= 0 || given.sheet_count <= 0)
        return -1;

    if (options && !NFP_HAS_OPTION(options, inputOrder))
        return -1;

    Job job = given;

    if (NFP_HAS_OPTION(options, skipHoles) && options->skipHoles != 0)
        job.part_hole_counts = nullptr; // a part that shows no hole offers no place in it

    const bool searchOnly = params->mode == 0;
    const bool ordered = NFP_HAS_OPTION(options, inputOrder) && options->inputOrder != 0;

    if (!g_inHoles && job.part_hole_counts && job.part_hole_vertex_counts && job.part_hole_xy &&
        job.part_quantities && !searchOnly && out.tx && out.ty && out.angle && out.sheet_id &&
        !ordered) {
        const int rc = holesSolve(
            job,
            params,
            options,
            out
        );

        if (rc != kStageSkipped)
            return rc;
    }

    if (NFP_HAS_OPTION(options, tidy) && options->tidy != 0)
        return tidySolve(
            job,
            params,
            options,
            out
        );

    if (!g_inStage && !searchOnly && NFP_HAS_OPTION(options, exactFit) && options->exactFit == 1)
        return exactFitSolve(
            job,
            params,
            options,
            out
        );

    if (NFP_HAS_OPTION(options, thinOutlines) && options->thinOutlines != 0) {
        const int rc = thinOutlinesSolve(
            job,
            params,
            options,
            out
        );

        if (rc != kStageSkipped)
            return rc;
    }

    if (!g_inStage && !searchOnly && NFP_HAS_OPTION(options, blocks) && options->blocks != 0 &&
        options->inputOrder == 0)
        return blocksSolve(
            job,
            params,
            options,
            out
        );

    if (!g_inStage && !searchOnly &&
        ((NFP_HAS_OPTION(options, simplifiedSearch) && options->simplifiedSearch != 0) ||
            envNumber("NFP_X_SIMPLIFIEDSEARCH", 0) != 0)) {
        const int rc = simplifiedSearchSolve(
            job,
            params,
            options,
            out
        );

        if (rc != kStageSkipped)
            return rc;
    }

    return search(
        job,
        params,
        options,
        out
    );
}

namespace {
/// One call of a caller, with the calls within it. nfp_cancel holds for the whole call: searches
/// within it do not clear it. What a caller may poll is cleared here first, so it never sees the
/// layout of the call before.
struct Call {
    Call() {
        if (g_depth++ != 0)
            return;

        g_cancel = false;
        nest::NfpWorker::ClockEnded = false;
        clearPolled();
    }

    ~Call() {
        g_depth--;
    }

    const NfpStore::Keep keep; // the searches of the call share their no-fit polygons
};

/// With workLimit every limit inside the call is work, and the time of the caller only the end by
/// the clock. The limits of the call around this one come back at its end.
struct WorkLimit {
    ~WorkLimit() {
        g_hardEnd = before;
        g_workBegan = began;
    }

    void start(double seconds) const {
        g_hardEnd = 0;

        if (seconds > 0)
            g_hardEnd = clockMs() + static_cast<long long>(seconds * 1000.0);

        g_workBegan = nest::NfpWorker::Work;
    }

    const long long before = g_hardEnd;
    const long long began = g_workBegan;
};
} // namespace

NFP_API int nfp_nest_ex(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_quantities,
    const int* part_rotations,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    int sheet_count,
    const int* sheet_vertex_counts,
    const double* sheet_xy,
    const int* sheet_hole_counts,
    const int* sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams* params,
    const NfpOptions* options,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_part_index,
    int* out_n_sheets,
    double* out_fitness
) {
    std::optional<EngineTurn>
        turn; // the calls within a call, and beside one of the same solve, belong to its turn

    if (g_depth == 0)
        turn.emplace(EngineTurn::nfp);

    const Call call;
    const WorkLimit limit;
    NfpParams limited;

    if (params && NFP_HAS_OPTION(options, workLimit) && options->workLimit > 0) {
        limited = *params;
        limit.start(params->timeBudgetSecs);
        limited.timeBudgetSecs = 1e-3 * options->workLimit;
        params = &limited;
    }

    return solve(
        Job{part_count,
            part_vertex_counts,
            part_xy,
            part_quantities,
            part_rotations,
            part_hole_counts,
            part_hole_vertex_counts,
            part_hole_xy,
            sheet_count,
            sheet_vertex_counts,
            sheet_xy,
            sheet_hole_counts,
            sheet_hole_vertex_counts,
            sheet_hole_xy},
        params,
        options,
        Layout{out_tx,
            out_ty,
            out_angle,
            out_sheet_id,
            out_part_index,
            out_n_sheets,
            out_fitness}
    );
}

NFP_API int nfp_nest(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_quantities,
    const int* part_rotations,
    const int* part_hole_counts,
    const int* part_hole_vertex_counts,
    const double* part_hole_xy,
    int sheet_count,
    const int* sheet_vertex_counts,
    const double* sheet_xy,
    const int* sheet_hole_counts,
    const int* sheet_hole_vertex_counts,
    const double* sheet_hole_xy,
    const NfpParams* params,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_part_index,
    int* out_n_sheets,
    double* out_fitness
) {
    return nfp_nest_ex(
        part_count,
        part_vertex_counts,
        part_xy,
        part_quantities,
        part_rotations,
        part_hole_counts,
        part_hole_vertex_counts,
        part_hole_xy,
        sheet_count,
        sheet_vertex_counts,
        sheet_xy,
        sheet_hole_counts,
        sheet_hole_vertex_counts,
        sheet_hole_xy,
        params,
        nullptr,
        out_tx,
        out_ty,
        out_angle,
        out_sheet_id,
        out_part_index,
        out_n_sheets,
        out_fitness
    );
}

namespace {
/// Axis-parallel box of a part.
struct PartExtent {
    double minx = 0;
    double miny = 0;
    double maxx = 0;
    double maxy = 0;
};

/// The box around an outline.
PartExtent extentOf(const double* xy, int vertices) {
    PartExtent b;

    for (int v = 0; v < vertices; v++) {
        const double x = xy[2 * v];
        const double y = xy[2 * v + 1];

        if (v == 0)
            b = {x,
                y,
                x,
                y};

        b.minx = std::min(b.minx, x);
        b.maxx = std::max(b.maxx, x);
        b.miny = std::min(b.miny, y);
        b.maxy = std::max(b.maxy, y);
    }

    return b;
}

/// Boxes in rows: a row ends after `columns` of them or, with a `maxWidth`, before the box that
/// would reach beyond it.
class Rows {
public:
    Rows(
        int columns,
        double gapX,
        double gapY,
        double maxWidth
    )
        : columns_(std::max(1, columns)), gapX_(gapX), gapY_(gapY), maxWidth_(maxWidth) {
    }

    /// The lower left corner of the next box.
    void place(
        double w,
        double h,
        double& x,
        double& y
    ) {
        const bool byWidth = maxWidth_ > 0;

        if (byWidth && col_ > 0 && x_ + w > maxWidth_)
            newRow();

        x = x_;
        y = y_;
        x_ += w + gapX_;
        height_ = std::max(height_, h);
        col_++;

        if (!byWidth && col_ >= columns_)
            newRow();
    }

private:
    void newRow() {
        col_ = 0;
        x_ = 0;
        y_ += height_ + gapY_;
        height_ = 0;
    }

    const int columns_;
    const double gapX_;
    const double gapY_;
    const double maxWidth_;
    double x_ = 0;
    double y_ = 0;
    double height_ = 0; // of the row
    int col_ = 0;
};
} // namespace

NFP_API int nfp_pack(
    int part_count,
    const int* part_vertex_counts,
    const double* part_xy,
    const int* part_quantities,
    int columns,
    double gap_x,
    double gap_y,
    double max_width,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id
) {
    if (part_count <= 0 || !part_vertex_counts || !part_xy || !out_tx || !out_ty || !out_angle ||
        !out_sheet_id)
        return -1;

    Rows rows(
        columns,
        gap_x,
        gap_y,
        max_width
    );
    int k = 0;

    for (int i = 0; i < part_count; i++) {
        const PartExtent box = extentOf(part_xy, part_vertex_counts[i]);
        part_xy += static_cast<ptrdiff_t>(part_vertex_counts[i]) * 2;
        int copies = 1;

        if (part_quantities && part_quantities[i] > 0)
            copies = part_quantities[i];

        for (int c = 0; c < copies; c++, k++) {
            double x;
            double y;
            rows.place(
                box.maxx - box.minx,
                box.maxy - box.miny,
                x,
                y
            );
            out_tx[k] = x - box.minx;
            out_ty[k] = y - box.miny;
            out_angle[k] = 0.0;
            out_sheet_id[k] = 0;
        }
    }

    return k;
}

NFP_API int nfp_offset_polygon(
    int vertex_count,
    const double* xy,
    double delta,
    double miter_limit,
    int max_out_vertices,
    double* out_xy
) {
    if (vertex_count < 3 || !xy || !out_xy || max_out_vertices < 0)
        return -1;

    const double SCALE = 1e7;

    if (vertex_count > 1 && xy[2 * vertex_count - 2] == xy[0] && xy[2 * vertex_count - 1] == xy[1])
        vertex_count--; // the first point again

    Clipper2Lib::Path64 ring;

    for (int i = 0; i < vertex_count; i++)
        ring.emplace_back(
            static_cast<int64_t>(std::llround(xy[2 * i] * SCALE)),
            static_cast<int64_t>(std::llround(xy[2 * i + 1] * SCALE))
        );

    if (ring.size() < 3)
        return -1;

    Clipper2Lib::Paths64 result = Clipper2Lib::InflatePaths(
        delta < 0 ? on_core::shrinkable(ring) : Clipper2Lib::Paths64{ring},
        delta * SCALE,
        Clipper2Lib::JoinType::Miter,
        Clipper2Lib::EndType::Polygon,
        miter_limit > 0 ? miter_limit : 2.0
    );

    if (result.empty())
        return 0; // offset vanished (e.g. over-shrunk)

    // Largest-area loop is the main result.
    size_t best = 0;
    double bestArea = -1;

    for (size_t i = 0; i < result.size(); i++) {
        const double a = std::fabs(Clipper2Lib::Area(result[i]));

        if (a > bestArea) {
            bestArea = a;
            best = i;
        }
    }

    const int n = static_cast<int>(result[best].size());

    if (n > max_out_vertices)
        return -n; // caller's buffer too small: required size, negated

    for (int i = 0; i < n; i++) {
        out_xy[2 * i] = result[best][i].x / SCALE;
        out_xy[2 * i + 1] = result[best][i].y / SCALE;
    }

    return n;
}

// ---- engraving font (single-stroke text) -----------------------------------
#include "engraving_font.inc"

namespace {
/// Find a glyph index for a Unicode code point, or -1.
int eng_glyph_index(const EngFont& f, int code) {
    for (int i = 0; i < f.n_glyphs; i++)
        if (f.g_code[i] == code)
            return i;

    return -1;
}

/// Next code point of a UTF-8 string; p moves past it. A byte that starts no valid sequence counts
/// as itself, so plain Latin-1 text works too.
int eng_next_code(const char*& p) {
    const unsigned char lead = static_cast<unsigned char>(*p++);
    int more;

    if (lead >= 0xF0 && lead < 0xF8)
        more = 3;
    else if (lead >= 0xE0 && lead < 0xF0)
        more = 2;
    else if (lead >= 0xC2 && lead < 0xE0)
        more = 1;
    else
        more = 0;

    int code;

    if (more)
        code = lead & (0x3F >> more);
    else
        code = lead;

    for (int i = 0; i < more; i++) {
        const unsigned char c =
            static_cast<unsigned char>(p[i]); // the terminating 0 fails this test

        if ((c & 0xC0) != 0x80)
            return lead;

        code = code << 6 | (c & 0x3F);
    }

    p += more;

    return code;
}

using Stroke = std::vector<std::pair<double, double>>;

/// The strokes of a text, its first line on y = 0. `spacing` = gap between glyphs per height.
std::vector<Stroke> eng_strokes(
    const EngFont& f,
    const char* text,
    double height,
    double spacing
) {
    const double lineHeight = 1.4;
    const int fallback = eng_glyph_index(f, 0); // the empty box
    std::vector<Stroke> strokes;
    double x = 0;
    double y = 0;

    while (*text != '\0') {
        const int code = eng_next_code(text);

        if (code == '\n') {
            x = 0;
            y -= lineHeight * height;
            continue;
        }

        int glyph = eng_glyph_index(f, code);

        if (glyph < 0)
            glyph = fallback;

        if (glyph < 0) {
            x += (0.5 + spacing) * height;
            continue;
        }

        x -= f.g_start[glyph] * height; // left bearing

        for (int s = f.g_s0[glyph]; s < f.g_s0[glyph] + f.g_ns[glyph]; ++s) {
            const float* pts = f.pts + 2 * f.stroke_off[s];
            Stroke stroke;

            for (int k = 0; k < f.stroke_n[s]; ++k)
                stroke.emplace_back(x + pts[2 * k] * height, y + pts[2 * k + 1] * height);

            strokes.push_back(std::move(stroke));
        }

        x += f.g_end[glyph] * height + spacing * height;
    }

    return strokes;
}
} // namespace

NFP_API int nfp_text_to_polylines(
    const char* text,
    double height,
    int font,
    double spacing,
    int max_strokes,
    int* out_stroke_vertex_counts,
    int max_points,
    double* out_xy,
    int* out_total_points
) {
    if (out_total_points)
        *out_total_points = 0;

    if (!text)
        return 0;

    if (spacing < 0)
        spacing = 0.1;

    const EngFont& f = (font == 1) ? eng_bold_font : eng_regular_font;
    const std::vector<Stroke> strokes = eng_strokes(
        f,
        text,
        height,
        spacing
    );
    int points = 0;

    // The arrays of the caller take what fits.
    for (size_t s = 0; s < strokes.size(); ++s) {
        if (static_cast<int>(s) < max_strokes && out_stroke_vertex_counts)
            out_stroke_vertex_counts[s] = static_cast<int>(strokes[s].size());

        for (const std::pair<double, double>& p : strokes[s]) {
            if (points < max_points && out_xy) {
                out_xy[2 * points] = p.first;
                out_xy[2 * points + 1] = p.second;
            }

            ++points;
        }
    }

    if (out_total_points)
        *out_total_points = points;

    return static_cast<int>(strokes.size());
}

NFP_API void nfp_cancel(void) {
    g_cancel = true;
    NfpWorker::Abort = true;
}

NFP_API void nfp_cancel_reset(void) {
    g_cancel = false;
    NfpWorker::Abort = false;
}

NFP_API long long nfp_progress(void) {
    return g_shown.progress.load();
}

NFP_API double nfp_fitness(void) {
    return g_shown.fitness.load();
}

NFP_API int nfp_clock_ended(void) {
    if (nest::NfpWorker::ClockEnded)
        return 1;

    return 0;
}

NFP_API int nfp_poll_layout(
    int instance_count,
    double* out_tx,
    double* out_ty,
    double* out_angle,
    int* out_sheet_id,
    int* out_part_index,
    int* out_n_sheets
) {
    std::lock_guard<std::mutex> lock(g_shown.snap.mtx);
    int n = std::min<int>(instance_count, static_cast<int>(g_shown.snap.tx.size()));

    for (int k = 0; k < n; k++) {
        out_tx[k] = g_shown.snap.tx[k];
        out_ty[k] = g_shown.snap.ty[k];
        out_angle[k] = g_shown.snap.angle[k];
        out_sheet_id[k] = g_shown.snap.sheetId[k];
        out_part_index[k] = g_shown.snap.partIndex[k];
    }

    if (out_n_sheets)
        *out_n_sheets = g_shown.snap.nSheets;

    return g_shown.snap.placed;
}
