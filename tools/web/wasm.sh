#!/usr/bin/env bash
# Compiles the engines for the live examples of the documentation (docs/javascripts/wasm). One thread, no servers.
#
#   git clone https://github.com/emscripten-core/emsdk && ./emsdk/emsdk install 7.0.5 && ./emsdk/emsdk activate 7.0.5
#   source emsdk/emsdk_env.sh
#   tools/web/wasm.sh [folder for object files]
#
# Commit the files it writes. tools/web/check.py compares them with the native engines.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
obj="${1:-$root/build/web}"
out="$root/docs/javascripts/wasm"
src="$root/src/cpp"; nfp="$src/nfp"; web="$root/tools/web"
mkdir -p "$obj" "$out"

flags=(-std=c++20 -include "$web/std.h" -DNDEBUG -DOPENNEST_WEB -fwasm-exceptions -flto -ffp-contract=off -fno-math-errno
       -I"$src" -I"$src/core" -I"$nfp" -I"$nfp/capi" -I"$src/third_party" -I"$src/constructive/include")
link=(-fwasm-exceptions -flto -sMODULARIZE -sENVIRONMENT=web,worker,node -sALLOW_MEMORY_GROWTH -sSTACK_SIZE=4MB
      -sMALLOC=emmalloc -sFILESYSTEM=0 -sEXPORTED_RUNTIME_METHODS=HEAPF64,HEAP32,UTF8ToString --js-library "$web/library.js")
objects=()
cc() {   # level, source, further flags
    local level="$1" file="$2" name; shift 2
    name="$obj/$(echo "${file#$root/}" | tr '/' '_').o"
    objects+=("$name")
    if [ ! -e "$name" ] || [ "$file" -nt "$name" ] || [ -n "$(find "$src" "$web" -newer "$name" \( -name '*.h' -o -name '*.hpp' -o -name '*.inc' \) -print -quit)" ]; then
        echo "${file#$root/}"; em++ "${flags[@]}" "$level" "$@" -c "$file" -o "$name"
    fi
}

fast="${WEB_OPT:--O2}"
for f in clipper.engine clipper.offset clipper.rectclip; do cc "$fast" "$src/third_party/clipper2/$f.cpp"; done
for f in GeometryUtil NfpWorker GeneticAlgorithm NestingEngine NestingContext; do cc "$fast" "$nfp/$f.cpp"; done
cc "$fast" "$nfp/capi/nfp_nest_capi.cpp"
for f in on_core_capi box_packing check_cuts clearance cut_lines drawing engines fewer_sheets full_sheets inscribed_circle kerf mesh_faces mesh_file polygon_file nest_grain nest_job nest_kerf nest_solve nest_report nurbs_surface oriented_box outline_simplify part_labels plates quick_hull3 ring_math sheet_groups constructive_fill pack_together sheet_layout surface_develop tidy_layout tool_path unroll; do
    cc -Os "$src/core/$f.cpp"
done
cc -Os "$web/common_web.cpp"
shared=("${objects[@]}")   # the job and its geometry need the NFP sources; the linker drops what a module does not use

module() {   # name, further exported functions
    em++ "$fast" "${link[@]}" -sEXPORT_NAME="OpenNestWasm_$1" -sEXPORTED_FUNCTIONS="$functions${2:+,$2}" "${objects[@]}" \
        -o "$out/opennest_$1.js"
}
functions=_malloc,_free,_web_setup,_on_nest_create,_on_nest_destroy,_on_nest_error,_on_nest_add_sheet,_on_nest_add_group
functions+=,_on_nest_result,_on_offset_ring

cc -Os "$web/nfp_web.cpp"
module nfp _web_solve_nfp,_web_regions

objects=("${shared[@]}")
cc "$fast" "$web/collision_web.cpp" -I"$src/collision"
module collision _web_solve_collision,_web_circles

objects=("${shared[@]}")
cc "$fast" "$src/constructive/geometry.cpp"
cc "$fast" "$src/constructive/engine.cpp"
cc "$fast" "$src/constructive/capi.cpp"
cc -Os "$web/constructive_web.cpp"
module constructive _web_solve_constructive,_web_positions,_nc_last_error

em++ "${flags[@]}" "$fast" "${link[@]}" -sEXPORT_NAME=OpenNestWasm_3d -sEXPORTED_FUNCTIONS=_malloc,_free,_nest_spectral \
    -I"$src/packing_3d" "$src/packing_3d/nest_spectral_capi.cpp" -DPOCKETFFT_NO_MULTITHREADING -o "$out/opennest_3d.js"
ls -l "$out"
