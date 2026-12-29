// 09 multi-sheet — more parts than one sheet holds: give np_nest several sheets and choose with
// fit_mode how it spreads the parts over them. One part type has a hole that small parts may use.
#include "nest_physics_capi.h"
#include <iostream>
#include <stdio.h>
#include <vector>

int main(void) {
    // outline (x,y pairs), number of copies, allowed orientations (0 = free, 1 = fixed, 2 = 0/180
    // deg ...)
    struct Part {
        std::vector<double> outer;
        std::vector<double> hole;
        int copies;
        int rotations;
    };

    std::vector<Part> parts = {
        {{0,
             0,
             420,
             0,
             420,
             300,
             0,
             300},
            {60,
                60,
                360,
                60,
                360,
                240,
                60,
                240},
            3,
            4}, // frame with a hole
        {{0,
             0,
             360,
             0,
             360,
             110,
             110,
             110,
             110,
             320,
             0,
             320},
            {},
            5,
            0}, // L
        {{0,
             0,
             500,
             0,
             500,
             90,
             0,
             90},
            {},
            6,
            2}, // long strip
        {{0,
             0,
             240,
             0,
             0,
             200},
            {},
            8,
            0}, // triangle
        {{0,
             0,
             110,
             0,
             110,
             70,
             0,
             70},
            {},
            12,
            0}, // small rectangle
    };

    // np_nest has no quantity array: repeat the outline once per copy
    std::vector<int> pvc;
    std::vector<int> prot;
    std::vector<int> phc;
    std::vector<int> phvc;
    std::vector<double> pxy;
    std::vector<double> phxy;

    for (const Part& p : parts)
        for (int c = 0; c < p.copies; c++) {
            pvc.push_back((int)p.outer.size() / 2);
            pxy.insert(pxy.end(), p.outer.begin(), p.outer.end());
            prot.push_back(p.rotations);
            phc.push_back(p.hole.empty() ? 0 : 1);

            if (!p.hole.empty()) {
                phvc.push_back((int)p.hole.size() / 2);
                phxy.insert(phxy.end(), p.hole.begin(), p.hole.end());
            }
        }

    const int n = (int)pvc.size();

    // five equal 1000 x 700 sheets, no keep-outs
    const int sheets = 5;
    std::vector<int> svc(sheets, 4);
    std::vector<int> shc(sheets, 0);
    std::vector<double> sxy;

    for (int s = 0; s < sheets; s++)
        for (double v : {0.,
                 0.,
                 1000.,
                 0.,
                 1000.,
                 700.,
                 0.,
                 700.})
            sxy.push_back(v);

    const char* names[] = {"0 fewest sheets",
        "1 one sheet    ",
        "2 global pack  ",
        "3 group & fill "};

    for (int fit = 0; fit < 4; fit++) {
        NpParams q = {0};
        q.num_rotations = 360;
        q.seed = 1;
        q.n_starts = 1;
        q.pole_max = 48;
        q.iter_mode = 1;
        q.iter_budget = 1000;  // a round count, not a time (under 500 = preview quality)
        q.max_sheets = sheets; // 0 would mean 6
        q.part_holes_mode = 1; // small parts may go into the frames
        q.final_compact = 1;
        q.fit_mode = fit;

        std::vector<double> tx(n);
        std::vector<double> ty(n);
        std::vector<double> ang(n);
        std::vector<int> sid(n);
        int used = 0;
        int rc = np_nest(
            n,
            pvc.data(),
            pxy.data(),
            prot.data(),
            sheets,
            svc.data(),
            sxy.data(),
            shc.data(),
            NULL,
            NULL,
            phc.data(),
            phvc.data(),
            phxy.data(),
            &q,
            tx.data(),
            ty.data(),
            ang.data(),
            sid.data(),
            &used
        );

        // always read the verdict: the solver relaxes overlaps, it does not exclude them by
        // construction
        int overlaps;
        int outside;
        int unplaced;
        int cancelled;
        int demoted;
        int clean = np_last_quality(
            &overlaps,
            &outside,
            &unplaced,
            &cancelled,
            &demoted
        );
        std::cout << "fit " << names[fit] << " rc=" << rc << "  sheets=" << used
                  << "  placed=" << n - unplaced << "/" << n << "  overlaps=" << overlaps
                  << "  clean=" << clean << "  per sheet:";

        for (int s = 0; s < sheets; s++) {
            int k = 0;

            for (int id : sid)
                k += id == s;

            std::cout << " " << k;
        }

        std::cout << "\n";
    }

    return 0;
}
