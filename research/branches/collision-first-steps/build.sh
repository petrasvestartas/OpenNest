#!/bin/bash
# The measuring copy: engine as in the repository, with cold_only.diff applied to a copy of Collision. Then data and jobs.
set -e
cd "$(dirname "$0")"; root=$(cd .. && pwd); mkdir -p work/lib work/src/src/opennest_core
cmake -S "$root/src/opennest_cpp" -B work/nfp -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build work/nfp --target nfp_nest -j"$(nproc)"
cp "$(find work/nfp -name 'nfp_nest.so' | head -1)" work/lib/
rm -rf work/src/src/nest_physics_cpp; cp -r "$root/src/nest_physics_cpp" work/src/src/; cp "$root/src/opennest_core/unit_scale.h" work/src/src/opennest_core/
(cd work/src && patch -p1 < ../../cold_only.diff)
(cd work/src/src/nest_physics_cpp && g++ -std=c++20 -O3 -DNDEBUG -fPIC -shared -I. -I../opennest_core -o ../../../lib/nest_physics.so nest_physics_capi.cpp -lpthread)
python3 "$root/tools/bench3dm/bench.py" fetch --data "$PWD/work/data"
python3 new_jobs.py
ls work/lib work/new | head -60
