// Options of the layout search from the configuration and from the experiment switches.
#pragma once
#include "layout_search.hpp"
#include <cstdlib>

namespace constructive::detail {

// Options of the layout search for this configuration. The NC_LS_* variables are experiment
// switches and no part of the interface (src/cpp/constructive/HOW_IT_WORKS.md lists them).
inline detail::LayoutSearch::Options layout_options(const Config& config, bool trace) {
    detail::LayoutSearch::Options options;

    if (config.pack_axis == 1)
        options.directions = std::vector<int>{4};
    else if (config.pack_axis == 2)
        options.directions = std::vector<int>{0};
    else
        options.directions = std::vector<int>{0, 4};

    options.variant_rule = config.layout_rule;

    if (config.pack_axis == 1)
        options.corners = std::vector<int>{4, 6};
    else if (config.pack_axis == 2)
        options.corners = std::vector<int>{0, 1};
    else
        options.corners = std::vector<int>{0,
            1,
            2,
            3,
            4,
            5,
            6,
            7};

    if (config.layout_force >= 0)
        options.force = config.layout_force;

    options.trace = trace;

    // Experiment switches (not part of the interface).
    if (const char* v = std::getenv("NC_LS_SQUARES"))
        options.square_weight = std::atof(v);

    if (const char* v = std::getenv("NC_LS_CERT"))
        options.certificates = std::atoi(v) != 0;

    if (const char* v = std::getenv("NC_LS_FASTQ"))
        options.corner_query = std::atoi(v) != 0;

    if (const char* v = std::getenv("NC_LS_KICK"))
        options.kick = std::atof(v);

    if (const char* v = std::getenv("NC_LS_FOLLOW"))
        options.follow = std::atof(v);

    if (const char* v = std::getenv("NC_LS_WISH")) {
        options.wish_turn = std::atof(v);
        options.wish_corner = options.wish_turn / 2;
    }

    if (const char* v = std::getenv("NC_LS_TURN"))
        options.weight_turn = std::atof(v);

    if (const char* v = std::getenv("NC_LS_CORNER"))
        options.weight_corner = std::atof(v);

    if (const char* v = std::getenv("NC_LS_STARTS"))
        options.starts = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_RANK"))
        options.start_rank = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_HOLD"))
        options.hold = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_FORCE"))
        options.force = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_VARIANTS"))
        options.variants = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_RICH"))
        options.rich_choice = std::atoi(v) != 0;

    if (const char* v = std::getenv("NC_LS_TEMPERATURE"))
        options.temperature = std::atof(v);

    if (const char* v = std::getenv("NC_LS_COOLING"))
        options.cooling = std::atof(v);

    if (const char* v = std::getenv("NC_LS_PATIENCE"))
        options.patience = std::atoi(v);

    if (const char* v = std::getenv("NC_LS_DIRECTIONS")) {
        options.directions.clear();

        for (const char* c = v; *c; ++c)
            if (*c >= '0' && *c <= '7')
                options.directions.push_back(*c - '0');
    }

    return options;
}

}
