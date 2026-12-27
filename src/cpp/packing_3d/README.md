# packing_3d

The solver OpenNest3D, library `nest_spectral`: packs meshes in a box, with voxels and Fourier transforms. C functions in `nest_spectral_capi.h`.

```bash
cmake -S src/cpp/packing_3d -B build/spectral -DCMAKE_BUILD_TYPE=Release -DNEST_SPECTRAL_BUILD_CLI=ON
cmake --build build/spectral --parallel 2
build/spectral/correlator_test
build/spectral/gap_test --quick
```

How it works, limits and the version for NVIDIA cards: [research/solvers/packing_3d.md](../../../research/solvers/packing_3d.md)
