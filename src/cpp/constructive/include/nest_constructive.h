#pragma once
#include <stdint.h>
#ifdef _WIN32
#ifdef NC_BUILD
#define NC_API __declspec(dllexport)
#else
#define NC_API __declspec(dllimport)
#endif
#else
#define NC_API __attribute__((visibility("default")))
#endif
#ifdef __cplusplus
extern "C" {
#endif
/* Versioned, cdecl ABI. Geometry is pre-offset solve space: no implicit spacing.
   Coordinates use x,y pairs. Ring part=-1 is a stock keep-out; other indices
   address quantity/angle arrays. Each part has exactly one outer and any holes.
   Angles are radians. Outputs index input parts; each copy appears at most once.
   Missing copies are returned with sheet=-1. Reflection is local x -> -x,
   followed by rotation about origin and translation.
   Precision: rotated outlines and translations are snapped to a grid of 1/scale
   input units and tested exactly on that grid. Measured on the unsnapped input,
   two placed parts can therefore interpenetrate, or cross the stock edge, by up
   to about 1.5/scale. A caller that needs a strict gap grows the geometry by
   2/scale (and insets the stock by as much), or accepts that tolerance. */
typedef struct NcParams {
    int struct_size, max_sheets, beam_width, branch_parts, position_limit;
    int restarts, workers, seed, rotations,
        flags; /* bit 0: implicit smart angles; bit 1: conservative NFP proxies;
        search options, all off by default (values, not bit numbers):
          16    priority feedback: parts left unplaced are ordered earlier in later restarts
          64    every fourth restart keeps the densest sheets of the best layout and rebuilds the emptiest
          256   no-fit polygons are shared between exact quarter-turn copies of an orientation
          512   an incomplete result is ranked by placed area before part count
          1024  completion guide: beam states are chosen by the area a greedy completion of the sheet
                reaches (denser sheets, about four times the work per restart)
          2048  strip along x: positions column by column, the used length along x is the measure
          4096  strip along y (2048 and 4096 together are rejected)
          8192  layout search: a local search over whole layouts in the last three quarters of time_limit
                (many equal parts are tried in regular rows first; not on a strip or with an order)
          16384 aligned rotations: a part drawn tilted also gets the uniform rotations that start where its
                minimum-area bounding rectangle is axis-parallel (explicit angle lists are not changed)
          32768 one-sided NFP proxies: the simplified outline leaves the exact one to the outside only,
                straight edges and notches are kept exactly, nothing is inflated (includes bit 1;
                placements are still checked against the exact outlines)
          65536 large parts first (ignored without 8192): a part without an angle list that covers at least a
                tenth of the sheet also gets the directions of its four longest hull edges and a grid
                of 10 degrees as orientations; the layout search places these parts alone first (it
                tests which sets of them fit on one sheet and takes the best split into such sets). If
                that places more of them than its usual start, it keeps them and fills the sheets with
                the other parts; otherwise it runs as without this bit (includes bit 256)
          131072 loose order: parts are placed one after another in the order of their indices, copies of one
                part together; a part may still fill a gap on an earlier sheet
          262144 strict order: as 131072, but a part without room on the sheet being filled opens the next one
                and no later part goes back; a part that fits on no empty sheet is left out and opens none
                (131072 and 262144 together are rejected; with one of them 16, 64, 1024 and 8192 have no effect)
          524288 go on: `output` holds the layout of an earlier solve of the same input on entry. The constructions are left
                out and the layout search improves that layout for the whole time (without 8192, or on input it does
                not belong to, no effect)
        4, 8, 32 and 128 are reserved and rejected. */
    double time_limit, scan_step, scale;
} NcParams;

typedef struct NcPlacement {
    int part, copy, sheet, mirrored;
    double tx, ty, angle;
} NcPlacement;

/// Numbers of a solve.
typedef struct NcStats {
    int struct_size, placed, requested, sheets, iterations, cancelled;
    int64_t nfp_hits, nfp_misses;
    double elapsed;
} NcStats;

/// Version of the engine.
NC_API const char* nc_version(void);

/// Why the last call on this thread failed.
NC_API const char* nc_last_error(void);

/// Stops the running solve, from any thread.
NC_API void nc_cancel(void);
/* 0 complete, 1 valid partial/budget exhaustion, -1 invalid input/error,
   -2 insufficient output capacity, -3 another solve is active. */
NC_API int nc_solve(
    const double* xy,
    int point_count,
    const int* ring_starts,
    const int* ring_sizes,
    const int* ring_parts,
    const int* ring_holes,
    int ring_count,
    const int* quantities,
    const int* mirror_flags,
    int part_count,
    const double* angles,
    const int* angle_starts,
    const int* angle_counts,
    int angle_count,
    double width,
    double height,
    const NcParams* params,
    NcPlacement* output,
    int capacity,
    NcStats* stats
);
/* For another thread while nc_solve runs: the best layout so far, in the order of nc_solve's output.
   Returns the number of placed copies (0 before the first layout and when no solve runs), or -2 when
   capacity is below the requested quantity. Of stats, which may be null, it sets placed, requested,
   sheets and elapsed; elapsed counts from the start of the solve. */
NC_API int nc_poll(NcPlacement* output, int capacity, NcStats* stats);
#ifdef __cplusplus
}
#endif
