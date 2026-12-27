# nfp

The solver OpenNest1 and OpenNest2, library `nfp_nest`: no-fit polygons and a genetic algorithm. C functions in `capi/nfp_nest_capi.h`. The library
also holds the shared code of `../core`.

```bash
cmake -S src/cpp/nfp -B build/nfp -DCMAKE_BUILD_TYPE=Release -DNFP_BUILD_TESTS=ON
cmake --build build/nfp --parallel 2
build/nfp/nfp_tests
```

How it works, the stages of a call and what always holds: [research/solvers/nfp.md](../../../research/solvers/nfp.md)
