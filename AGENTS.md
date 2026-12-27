# For coding assistants

- Read [DEVELOPING.md](DEVELOPING.md): how the code is organised, its style, the tests.
- Solver, geometry and packing logic goes into C++, C# and Python only convert data. The C functions only grow.
- When code moves to C++, compare old and new output first, then add a test in `src/cpp/core/tests`.
- Keep credits and licence notices.
- Releases: follow `.agents/skills/release/SKILL.md`. State of all packages: `python tools/release.py status`.
