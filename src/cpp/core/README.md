# core

The code that all solvers and interfaces share: a whole solve from drawn outlines to placed parts, and the geometry around it (offsets, hulls,
simplification, sheet layout, cutting lines, labels, unrolling). It is compiled into `nfp_nest`, there is no library of its own.

C functions in `on_core_capi.h`, all start with `on_`. Add new ones at the end; do not change or remove existing ones.

```bash
cmake -S src/cpp/nfp -B build/nfp -DCMAKE_BUILD_TYPE=Release
cmake --build build/nfp --parallel 2
python src/cpp/core/tests/core_test.py build/nfp/nfp_nest.so      # Windows: .dll, Mac: .dylib
```

`python tools/run_tests.py` runs all tests in `tests/`.
