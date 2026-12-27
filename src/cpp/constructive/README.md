# constructive

The solver OpenNestConstructive, library `nest_constructive`: places part by part and repeats it from many starts. C functions in
`include/nest_constructive.h`.

```bash
cmake -S src/cpp/constructive -B build/constructive -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/constructive --parallel 2
ctest --test-dir build/constructive --output-on-failure
```

How it works, search options and switches: [research/solvers/constructive.md](../../../research/solvers/constructive.md)

## Reference provenance

OpenNest Constructive is independently maintained C++ code. Historical analysis and provenance records are kept privately by the maintainer. This implementation does not claim original-source or full behavioral equivalence.

Current limitations include bounded cavity placement, heuristic orientation sampling, uniform rectangular stock, approximate bulk contours when enabled, and incomplete benchmark optimization. The historical analysis does not establish equivalent numeric weights or runtime defaults.

Completed-sheet pattern recombination is an independent extension: it combines quantity-compatible sheets from different constructions with a bounded native beam, and offers shorter combinations as prefixes for further construction. Post-compaction refill attempts to use newly opened space on the last mutable sheet. Neither feature is claimed to be recovered original source.
