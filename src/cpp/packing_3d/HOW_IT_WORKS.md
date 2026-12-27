# nest_spectral — 3D mesh-mesh nesting (spectral / FFT packing, CPU)

Paths without a folder in front are in `src/cpp/packing_3d`.

A native OpenNest engine for packing **3D triangle meshes** into a container, using the MIT/Inkbit
**Spectral Packing** method (SIGGRAPH 2023): voxelize each part, find collision-free placements by
**FFT cross-correlation**, score them by proximity to existing geometry plus a height penalty, and place
greedily largest-first. It is a CPU port of [Vrroom/psacking](https://github.com/Vrroom/psacking) (MIT) —
the cuFFT core is replaced by header-only [pocketfft](https://github.com/mreineck/pocketfft) (BSD-3), so
`nest_spectral` runs anywhere the other OpenNest engines do, **with no GPU/CUDA requirement**.

## How it works

1. **Voxelize** (`spectral/voxelize.hpp`) — each mesh → a binary voxel grid at a shared pitch
   (`pitch = max(container) / voxel_resolution`), every voxel the part enters is
   solid, so parts whose voxels are apart never overlap.
2. **Distance field** (`spectral/distance.hpp`) — L1 distance from every empty tray cell to the nearest
   occupied cell (separable min-sweeps); correlating it with a part rewards snug placements.
3. **Spectral search** (`spectral/fft.hpp`, `spectral/packer.hpp`) — for each part, try a set of 90°
   cube orientations; the **collision count** at every candidate offset is the cross-correlation of the
   tray with the part, and the **proximity score** is the cross-correlation of the distance field with the
   part. Real transforms of the tray's own size are enough: offsets that keep the part inside the tray never
   wrap around (`spectral/correlator.hpp`). The lowest-scoring collision-free cell wins; score adds `P·(z/Lz)³`
   so parts settle toward the floor.
4. **Place** and repeat (greedy, biggest part first).

The placement (voxel position + cube orientation) is mapped back to a rigid world pose `world = R·p + t`.

## Build

```
cmake -S . -B build -A x64
cmake --build build --config Release
# -> build/Release/nest_spectral.dll   (Windows)
#    build/libnest_spectral.dylib       (Unix)
```

MinGW one-liner (what the plugin needs, self-contained):

```
g++ -std=c++17 -O3 -pthread -static -static-libgcc -static-libstdc++ -shared \
    -I. -o nest_spectral.dll nest_spectral_capi.cpp
```

Optional self-tests (`-DNEST_SPECTRAL_BUILD_CLI=ON` builds the CLI):

```
nest_spectral --meshtest                       # voxelizer + mesh→pack sanity
nest_spectral --tray 32 --items 24 --orient 24 # synthetic packing + density
```

## GPU acceleration (optional, cuFFT)

The FFTs can run on an NVIDIA GPU via cuFFT. It is **opt-in at build time** and **automatic at run time**:

```
cmake -S . -B build -A x64 -DNEST_SPECTRAL_CUDA=ON
cmake --build build --config Release
```

- Building needs the **CUDA toolkit**; running does **not**. cudart is static-linked and cufft is
  **delay-loaded**, so the same DLL still loads on machines with no CUDA and falls back to the CPU
  pocketfft path. At first use the engine probes for an NVIDIA device + a loadable cuFFT (resolved from
  `CUDA_PATH` if not on `PATH`) and, if present, runs `conv3` on the GPU; `conv3_cuda` is fully
  error-checked, so a GPU it wasn't compiled for (or any CUDA failure) cleanly reverts to the CPU.
- Default real-arch cubins are Ampere/Ada (`86;89`); override with `-DCMAKE_CUDA_ARCHITECTURES=...`.
- Verified on an RTX 4080: **identical packing** to the CPU path (float vs double FFT round to the same
  integer collision/proximity fields) at a healthy speedup that grows with voxel resolution.

## C ABI

One stateless entry point, `nest_spectral(...)` (see `nest_spectral_capi.h`), P/Invokable exactly like
`np_nest`. Parts cross as flat `double[]` vertices + `int[]` triangle indices; outputs are, per instance,
a 3×3 rotation `R`, a translation `(tx,ty,tz)`, and a container id (`-1` = did not fit). Apply as
`world = R·p + (tx,ty,tz)` in the container-local frame.

## Status & limitations

- **Working + validated**: mesh → voxelize → spectral pack → world pose, verified zero-overlap and
  in-container on box instances (`tools/abi_smoke.cpp`).
- **Voxel-approximate**: parts never overlap and keep the clearance (`tools/gap_test.cpp`), but round and slanted parts lie up to
  a voxel or so further apart than needed.
- **Single container** in v1; parts that don't fit are reported unplaced.
- **Cost**: the FFTs take about 80 % of the time; runtime grows with `voxel_resolution³`, the number of placed
  copies and the number of different orientations (equal ones, as of a box, are tried once; when one copy finds no
  place, the other copies of that part are skipped). One core, resolution 64, 30 parts, 6 orientations: 0.8 s.
  The GPU path still pads and transforms complex numbers; it has not been compared with the faster CPU path.

Tests: `tools/abi_smoke.cpp`, `tools/correlator_test.cpp` (against plain loops, built with the CLI) and
`python tools/pack_bench.py LIB [--base OLD_LIB]` (speed, and output equal bit for bit to another build).

Provenance: algorithm from *Dense, Interlocking-Free and Scalable Spectral Packing of Generic 3D Objects*
(Cui, Rong, Chen, Matusik; MIT/Inkbit). Reference implementation Vrroom/psacking (MIT). FFT by pocketfft
(Reinecke, BSD-3, vendored in `third_party/`).
