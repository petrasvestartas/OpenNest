// 08 text — render a label to single-stroke engraving polylines (the OpenNest VDA font).
#include "capi/nfp_nest_capi.h"
#include <iomanip>
#include <iostream>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    const char* text = "compas_nest\n0 1 2 3";
    double height = 10.0;
    int font = 0; // 0 = regular, 1 = bold

    // size the buffers (max_strokes = max_points = 0 just returns the counts)
    int total_points = 0;
    int n_strokes = nfp_text_to_polylines(
        text,
        height,
        font,
        -1.0,
        0,
        NULL,
        0,
        NULL,
        &total_points
    );

    int* vcount = (int*)malloc(sizeof(int) * n_strokes);
    double* xy = (double*)malloc(sizeof(double) * total_points * 2);
    nfp_text_to_polylines(
        text,
        height,
        font,
        -1.0,
        n_strokes,
        vcount,
        total_points,
        xy,
        &total_points
    );

    std::cout << n_strokes << " stroke(s), " << total_points << " point(s)\n";
    int k = 0;

    for (int s = 0; s < n_strokes && s < 3; s++) { // show the first few strokes
        std::cout << "  stroke " << s << ": " << vcount[s] << " pts, first (" << std::fixed
                  << std::setprecision(2) << xy[2 * k] << ", " << std::fixed << std::setprecision(2)
                  << xy[2 * k + 1] << ")\n";
        k += vcount[s];
    }

    free(vcount);
    free(xy);

    return 0;
}
