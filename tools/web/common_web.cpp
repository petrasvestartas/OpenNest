// Shared by the three modules: where the sheets lie and the first point of every part.
#include "web.h"
#include <cmath>

double web_pitch = 0, web_deadline = 0;
static std::vector<double> first_points;

void web_first_point(int group, double& x, double& y) {
    x = first_points[2 * group];
    y = first_points[2 * group + 1];
}

int web_sheet_of(const on_placement& p, double x, double y) {
    return static_cast<int>(std::floor((p.m00 * x + p.m01 * y + p.tx) / web_pitch + 0.1));
}

void web_tidy(on_nest* job, int rotations) {
    on_tidy_settings s{};
    s.struct_size = sizeof s;
    s.pairs = 1;
    s.reserved = 14;
    on_nest_tidy(
        job,
        &s,
        rotations,
        nullptr
    );
}

extern "C" void web_setup(
    double seconds,
    double pitch,
    int groups,
    const double* firsts
) {
    if (seconds > 0)
        web_deadline = emscripten_get_now() + 1000 * seconds;
    else
        web_deadline = 0;

    web_pitch = pitch;
    first_points.assign(firsts, firsts + 2 * groups);
}
