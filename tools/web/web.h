#pragma once
// Glue between the engines and docs/javascripts/opennest_worker.js. See wasm.sh.
#include <emscripten.h>
#include <vector>
#include "core/on_core_capi.h"

// What a message to the page is about; the numbers are repeated in opennest_worker.js.
enum WebKind {
    WEB_CANDIDATE = 1,
    WEB_ROUND = 2,
    WEB_BEST = 3,
    WEB_RESULT = 4
};

// Nine numbers per copy: group, number (engine's own), sheet (-1 = not placed), then x' = m0 x + m1
// y + tx, y' = m2 x + m3 y + ty.
constexpr int WEB_ROW = 9;

struct WebRows {
    std::vector<double> v;

    void add(
        int group,
        int number,
        int sheet,
        const on_placement& p
    ) {
        v.insert(
            v.end(), {double(group),
                         double(number),
                         double(sheet),
                         p.m00,
                         p.m01,
                         p.m10,
                         p.m11,
                         p.tx,
                         p.ty}
        );
    }

    int count() const {
        return static_cast<int>(v.size()) / WEB_ROW;
    }
};

extern "C" void web_send(
    int kind,
    int count,
    const double* rows,
    double a,
    double b,
    double c,
    double d
);

inline void send(
    int kind,
    const WebRows& r,
    double a = 0,
    double b = 0,
    double c = 0,
    double d = 0
) {
    web_send(
        kind,
        r.count(),
        r.v.data(),
        a,
        b,
        c,
        d
    );
}

// Time after which the engine is asked to finish with what it has (emscripten_get_now); 0 = none.
extern double web_deadline;

inline bool web_late() {
    return web_deadline > 0 && emscripten_get_now() > web_deadline;
}

// The sheets lie side by side, WEB_PITCH apart, so that a position tells the sheet.
extern double web_pitch;
int web_sheet_of(const on_placement& p, double x, double y); // x, y: a point of the part
void web_first_point(int group, double& x, double& y);
// The finish of the components: loose parts go where they touch most. rotations as in on_nest_tidy.
void web_tidy(on_nest* job, int rotations);
