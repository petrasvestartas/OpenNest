# The sources of the core: include this file instead of naming them, then a new or moved one breaks no build.
#   ON_CORE_RINGS    outlines; the engine of nfp_nest uses these itself
#   ON_CORE_TIDY     the tidy finish, for programs that need nothing else
#   ON_CORE_SOURCES  all but the outlines
set(ON_CORE_DIR ${CMAKE_CURRENT_LIST_DIR})
set(ON_CORE_RINGS geometry/clearance.cpp geometry/ring_math.cpp)
set(ON_CORE_TIDY
    improve/tidy_layout.cpp
    improve/tidy/block.cpp
    improve/tidy/free_places.cpp
    improve/tidy/into_holes.cpp
    improve/tidy/one_rest.cpp
    improve/tidy/open_sheet.cpp
    improve/tidy/pairs.cpp
    improve/tidy/part_shapes.cpp
    improve/tidy/places.cpp
    improve/tidy/shape.cpp
    improve/tidy/single_parts.cpp
    improve/tidy/straighten.cpp
    improve/tidy/tidy.cpp
)
set(ON_CORE_SOURCES
    ${ON_CORE_TIDY}
    capi/check_cuts_capi.cpp
    capi/cutting_capi.cpp
    capi/drawings_capi.cpp
    capi/mesh_unroll_capi.cpp
    capi/nesting_job_capi.cpp
    capi/plates_and_bodies_capi.cpp
    capi/polygon_files_capi.cpp
    capi/report_capi.cpp
    capi/sheets_capi.cpp
    capi/tidy_and_groups_capi.cpp
    capi/tool_path_capi.cpp
    capi/unrolling_capi.cpp
    capi/version_and_rings_capi.cpp
    capi/whole_solve_capi.cpp
    cutting/check_cuts.cpp
    cutting/cut_lines.cpp
    cutting/kerf.cpp
    cutting/part_labels.cpp
    cutting/tool_path.cpp
    cutting/tool_room.cpp
    geometry/box_packing.cpp
    geometry/inscribed_circle.cpp
    geometry/oriented_box.cpp
    geometry/outline_simplify.cpp
    geometry/quick_hull3.cpp
    improve/constructive_fill.cpp
    improve/fewer_sheets.cpp
    improve/full_sheets.cpp
    improve/groups/fill_sheet.cpp
    improve/groups/group_search.cpp
    improve/groups/may_lie.cpp
    improve/groups/places.cpp
    improve/groups/turned_parts.cpp
    improve/pack_together.cpp
    improve/sheet_groups.cpp
    job/engines.cpp
    job/exact_fit.cpp
    job/nest_attempts.cpp
    job/nest_constructive.cpp
    job/nest_drawn.cpp
    job/nest_grain.cpp
    job/nest_job.cpp
    job/nest_kerf.cpp
    job/nest_nfp.cpp
    job/nest_report.cpp
    job/nest_solve.cpp
    job/nest_tidy.cpp
    job/run_engines.cpp
    job/sheet_layout.cpp
    prepare/drawing.cpp
    prepare/mesh_faces.cpp
    prepare/mesh_file.cpp
    prepare/mesh_unroll.cpp
    prepare/nurbs_surface.cpp
    prepare/plates.cpp
    prepare/polygon_file.cpp
    prepare/surface_develop.cpp
    prepare/unroll.cpp
)
list(TRANSFORM ON_CORE_TIDY PREPEND ${ON_CORE_DIR}/)
list(TRANSFORM ON_CORE_RINGS PREPEND ${ON_CORE_DIR}/)
list(TRANSFORM ON_CORE_SOURCES PREPEND ${ON_CORE_DIR}/)
