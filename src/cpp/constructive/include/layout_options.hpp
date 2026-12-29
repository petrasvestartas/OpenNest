// Options of the layout search from the configuration and from the experiment switches.
#pragma once
#include "layout_search.hpp"
#include <cstdlib>
#include <type_traits>

namespace constructive::detail {

/// Experiment switches, NC_LS_*, listed in src/cpp/constructive/HOW_IT_WORKS.md. They are no part
/// of the interface.
template <class T>
void read_switch(const char* name, T& value) {
    const char* text = std::getenv(name);

    if (!text)
        return;

    if constexpr (std::is_same_v<T, double>)
        value = std::atof(text);
    else if constexpr (std::is_same_v<T, bool>)
        value = std::atoi(text) != 0;
    else
        value = std::atoi(text);
}

/// Switches for measurements, from the environment.
inline void read_switches(LayoutSearch::Options& options) {
    read_switch("NC_LS_SQUARES", options.square_weight);
    read_switch("NC_LS_CERT", options.certificates);
    read_switch("NC_LS_FASTQ", options.corner_query);
    read_switch("NC_LS_KICK", options.kick);
    read_switch("NC_LS_FOLLOW", options.follow);
    read_switch("NC_LS_TURN", options.weight_turn);
    read_switch("NC_LS_CORNER", options.weight_corner);
    read_switch("NC_LS_STARTS", options.starts);
    read_switch("NC_LS_RANK", options.start_rank);
    read_switch("NC_LS_HOLD", options.hold);
    read_switch("NC_LS_FORCE", options.force);
    read_switch("NC_LS_VARIANTS", options.variants);
    read_switch("NC_LS_RICH", options.rich_choice);
    read_switch("NC_LS_TEMPERATURE", options.temperature);
    read_switch("NC_LS_COOLING", options.cooling);
    read_switch("NC_LS_PATIENCE", options.patience);

    if (const char* v = std::getenv("NC_LS_WISH")) {
        options.wish_turn = std::atof(v);
        options.wish_corner = options.wish_turn / 2;
    }

    if (const char* v = std::getenv("NC_LS_DIRECTIONS")) {
        options.directions.clear();

        for (const char* c = v; *c; ++c)
            if (*c >= '0' && *c <= '7')
                options.directions.push_back(*c - '0');
    }
}

/// The options of the layout search for this configuration.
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

    read_switches(options);

    return options;
}

}
