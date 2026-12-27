# constructive

The solver OpenNestConstructive, library `nest_constructive`: places part by part and repeats it from many starts. C functions in
`include/nest_constructive.h`.

```bash
cmake -S src/cpp/constructive -B build/constructive -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/constructive --parallel 2
ctest --test-dir build/constructive --output-on-failure
```

How it works, search options and switches: [research/solvers/constructive.md](../../../research/solvers/constructive.md)
