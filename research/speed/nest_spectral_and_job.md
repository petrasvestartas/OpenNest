# OpenNest3D (`nest_spectral`) and the job runner (`opennest_job`)

Measured on 2026-12-22, one core of a shared, busy machine. Jobs: `python src/nest_spectral_cpp/tools/pack_bench.py LIB`.

## OpenNest3D

| Job | Before, s | After, s |
| --- | ---: | ---: |
| boxes, 6 turns, resolution 32 | 5.3 | 0.08 |
| mixed solids, no turns | 4.7 | 0.08 |
| mixed solids, 24 turns | 6.3 | 0.11 |
| mixed solids, clearance 2 voxels | 5.1 | 0.07 |
| mixed solids, resolution 64 | 39.5 | 0.77 |
| container too small for 60 parts | 39.6 | 0.14 |
| resolution 96 | 101.8 | 2.1 |

Seconds of one run each, old and new build in turn. All layouts are equal bit for bit.

What was wrong, largest first:

1. The transforms were padded to 2N + 1 per axis, eight times the volume. Offsets that keep a part inside the tray
   never wrap around, so the tray's own size is enough.
2. Complex transforms of real data: twice the work. Now real to complex and back.
3. Rows that are empty, or whose result nobody reads, were transformed too.
4. Copies of a part that had just found no place were searched again. The tray only fills up, so they fail as well.
5. All 24 orientations of a box were searched; 6 of them differ.

Where the time goes now (tray of 128 cubed, 12 items, 4 orientations, instrumented copy):

| Phase | Share | Grows with | Verdict |
| --- | ---: | --- | --- |
| inverse transforms and rounding | 38 % | tray volume x orientations x copies | fine |
| forward transforms | 26 % | the same | fine |
| distance field, transforms of the tray | 22 % | tray volume x copies | fine |
| product of the spectra | 10 % | tray volume x orientations x copies | fine |
| choice of the best offset | 2 % | the same | fine |
| turning, exact overlap test | < 1 % | part volume | fine |

Threads: with two threads the gain was within the noise of the machine, below 64 cubed it was a loss. The number of
FFT threads now follows the size of the tray.

Not done:

- Searching orientations in parallel, one transform buffer per thread. Better than threads inside the FFT, since each
  task is long. Up to the number of cores for jobs with many orientations; half a day; needs a fixed order of the
  reduction so that ties stay as they are.
- Single precision. Halves memory and perhaps the time; proximity sums exceed 24 bits on large trays, so it would
  change layouts. Not recommended.
- The CUDA path still pads. With the new CPU path it may no longer pay off: measure on a machine with an NVIDIA card
  and CUDA, then adapt or remove it. Here it was only compiled as far as the C++ side.
- `OpenNest3DComponent.cs` solves on the user interface thread, so Rhino stands still during a solve. Not measured;
  the shorter solve helps, a background solve as in the other components would cure it.

## Job runner

The runner itself takes almost nothing: 4 to 20 ms from the start of the program to the start of the solver for 20 to
100 different parts, 0.5 s for 200 parts of 1000 points (8 MB of JSON, offsets included). It stays as it is.

The solver behind it is another matter; the numbers are for its owner (`speed-collision`), measured once each on the
state with "time limit covers the last passes" (6ebc229):

| Job | Budget | Wall limit | Wall time | Result |
| --- | ---: | ---: | ---: | --- |
| 400 parts, 20 kinds | 1 round | 60 s | 7.4 s | all placed |
| 1000 parts, 200 kinds | 1 round | 60 s | 30.5 s | all placed |
| the same | 500 rounds | 60 s | 75.0 s | 24 parts not placed |
| the same | 500 rounds | 20 s | 32.0 s | 24 parts not placed |

- One round costs 19 to 30 ms per part, in the initial placement and the gap filling. The budget does not limit these.
- The limit is overrun by 12 to 15 s.
- The run that is stopped by the limit reports 24 parts as unplaced ("demoted"), the run of one round places all of
  them in half the time. The cause was not looked into. Keeping the best complete layout seen so far would avoid it.
