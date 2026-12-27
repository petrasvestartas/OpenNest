#!/bin/bash
# build.sh OUT [SHORT LONG]: the three libraries of this checkout in cloud/out/OUT, one thread. SHORT and LONG replace the work
# limits of the step (pack_together.cpp), in a copy of the sources.
set -e
root=$(cd "$(dirname "$0")/.." && pwd); out=$root/cloud/out/$1; source=$root/src
mkdir -p "$out"
if [ -n "$2" ]; then
  rm -rf "$out/copy"; mkdir "$out/copy"; cp -r "$root/src" "$out/copy/src"; source=$out/copy/src
  sed -i "s/SHORT_WORK = [0-9.e]*, LONG_WORK = [0-9.e]*;/SHORT_WORK = $2, LONG_WORK = $3;/" "$source/cpp/core/pack_together.cpp"
  grep -q "SHORT_WORK = $2, LONG_WORK = $3;" "$source/cpp/core/pack_together.cpp"
fi
for part in cpp/nfp:nfp_nest cpp/collision:nest_physics cpp/constructive:nest_constructive; do
  cmake -S "$source/${part%:*}" -B "$out/build/${part#*:}" -DCMAKE_BUILD_TYPE=Release > /dev/null
  cmake --build "$out/build/${part#*:}" --parallel ${JOBS:-1}
  cp "$(find "$out/build/${part#*:}" -name "${part#*:}.so" | head -1)" "$out/"
done
