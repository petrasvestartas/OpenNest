#include "tidy_layout.h"

#include <algorithm>

#include "tidy/tidy.h"

namespace on_core {

PairBlock pair_block(const TidyGroup& group, double gap) {
    const std::vector<TidyGroup> groups{group};
    const std::vector<TidySheet> sheets;
    std::vector<TidyCopy> copies;
    TidySettings settings;
    settings.gap = std::max(0.0, gap);

    return tidying::Tidy(
        groups,
        sheets,
        copies,
        settings
    )
        .block();
}

TidyReport tidy_layout(
    const std::vector<TidyGroup>& groups,
    const std::vector<TidySheet>& sheets,
    std::vector<TidyCopy>& copies,
    const TidySettings& settings
) {
    return tidying::Tidy(
        groups,
        sheets,
        copies,
        settings
    )
        .run();
}

} // namespace on_core
