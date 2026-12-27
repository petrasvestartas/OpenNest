# packing_3d

The solver OpenNest3D, library `nest_spectral`: packs meshes in a box, with voxels and Fourier transforms. C functions in `nest_spectral_capi.h`.

A native OpenNest engine for packing **3D triangle meshes** into a container, using the MIT/Inkbit
**Spectral Packing** method (SIGGRAPH 2023): voxelize each part, find collision-free placements by
**FFT cross-correlation**, score them by proximity to existing geometry plus a height penalty, and place
greedily largest-first. It is a CPU port of [Vrroom/psacking](https://github.com/Vrroom/psacking) (MIT) —
the cuFFT core is replaced by header-only [pocketfft](https://github.com/mreineck/pocketfft) (BSD-3), so
`nest_spectral` runs anywhere the other OpenNest engines do, **with no GPU/CUDA requirement**.

```bash
cmake -S src/cpp/packing_3d -B build/spectral -DCMAKE_BUILD_TYPE=Release -DNEST_SPECTRAL_BUILD_CLI=ON
cmake --build build/spectral --parallel 2
build/spectral/correlator_test
build/spectral/gap_test --quick
```

How it works, limits and the version for NVIDIA cards: [research/solvers/packing_3d.md](../../../research/solvers/packing_3d.md)

Provenance: algorithm from *Dense, Interlocking-Free and Scalable Spectral Packing of Generic 3D Objects*
(Cui, Rong, Chen, Matusik; MIT/Inkbit). Reference implementation Vrroom/psacking (MIT). FFT by pocketfft
(Reinecke, BSD-3, vendored in `../third_party/pocketfft`).
