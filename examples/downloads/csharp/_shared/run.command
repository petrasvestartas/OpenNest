#!/bin/bash
# OpenNest C# example — macOS/Linux. Builds the engine Program.cs imports from source, then runs.
cd "$(dirname "$0")" || exit 1
[ -d OpenNest ] || git clone --depth 1 https://github.com/petrasvestartas/OpenNest.git || exit 1
dotnet build -c Release || exit 1
for pair in nfp_nest:opennest_cpp nest_physics:nest_physics_cpp nest_constructive:nest_constructive_cpp nest_spectral:nest_spectral_cpp; do
  lib=${pair%%:*}; src=OpenNest/src/${pair##*:}
  grep -q -e "DllImport(\"$lib\"" -e "^// engines:.*$lib" Program.cs || continue
  cmake -S $src -B $src/build -DCMAKE_BUILD_TYPE=Release && cmake --build $src/build --target $lib || exit 1
  cp $src/build/$lib.* bin/Release/net8.0/ || exit 1
done
dotnet bin/Release/net8.0/example.dll
