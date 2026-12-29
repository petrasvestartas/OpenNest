# The sources of nfp_nest beside the core: include this file instead of naming them, then a new or moved one breaks no build.
#   NFP_ENGINE_SOURCES  the search and the placement of parts
#   NFP_CAPI_SOURCES    the C interface and the stages of a call
set(NFP_DIR ${CMAKE_CURRENT_LIST_DIR})
set(NFP_ENGINE_SOURCES
    GeneticAlgorithm.cpp
    GeometryUtil.cpp
    NestingContext.cpp
    NestingEngine.cpp
    NfpWorker.cpp
    worker/best_position.cpp
    worker/candidate_angles.cpp
    worker/compaction.cpp
    worker/coordination.cpp
    worker/nfp_cache.cpp
    worker/nfp_geometry.cpp
    worker/place_parts.cpp
    worker/rotation_candidates.cpp
    worker/scoring.cpp
)
set(NFP_CAPI_SOURCES
    capi/nfp_nest_capi.cpp
    capi/search.cpp
    capi/stage_blocks.cpp
    capi/stage_exact_fit.cpp
    capi/stage_holes.cpp
    capi/stage_simplified_search.cpp
    capi/stage_thin_outlines.cpp
    capi/stage_tidy.cpp
)
list(TRANSFORM NFP_ENGINE_SOURCES PREPEND ${NFP_DIR}/)
list(TRANSFORM NFP_CAPI_SOURCES PREPEND ${NFP_DIR}/)
