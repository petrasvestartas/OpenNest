# collision

The solver OpenNestCollision, library `nest_physics`: parts may overlap at first and are then moved apart. C functions in `nest_physics_capi.h`.

One translation unit (`nest_physics_capi.cpp`) includes everything; the solver itself is header-only. The search is
a C++ port of [sparrow](https://github.com/JeroenGar/sparrow) on the collision engine of
[jagua-rs](https://github.com/JeroenGar/jagua-rs) (both by Jeroen Gardeyn, see `CREDITS.md`); the drivers for
several sheets, the passes after the nest and the checks are our own.

```bash
cmake -S src/cpp/collision -B build/physics -DCMAKE_BUILD_TYPE=Release -DNEST_PHYSICS_BUILD_TESTS=ON
cmake --build build/physics --parallel 2
build/physics/np_geom_test
build/physics/np_speed_equiv_test
```

How it works, defaults, switches and the state of the upstream code: [research/solvers/collision.md](../../../research/solvers/collision.md)
