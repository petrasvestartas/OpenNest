# Check of work/readable (e5b2be84) against main (de331cb1)

Checked on Linux x64, 4 cores: GCC 13.3, Clang 18.1, .NET SDK 9.0.321, Python 3.13.

| What | Result |
| --- | --- |
| GCC and Clang, `-Wall -Wextra`, all five CMake projects with their tests | all build. The same warnings as main, message for message: none new, none gone (GCC 29, Clang 3, all in the collision engine, `opennest_job` and one in the NFP engine) |
| C#: `opennest_2`, `opennest_commands`, `opennest_gh2`, `opennest_console` for all their frameworks | build without errors. The only warnings say that the engines were not built beside them; the same on main |
| `tools/run_tests.py --full --base origin/main` | 54 passed, 0 failed, 0 not run (3879 s, two tests at a time) |
| Collision: 139 jobs with fixed rounds, `cloud/layouts.py` | 139 of 139 bit for bit as main, also what they print and their verdict. CPU 148.0 and 148.2 s |
| NFP: 101 jobs with fixed generations | 101 of 101 bit for bit as main. CPU 50.5 and 50.2 s |
| Constructive: 48 jobs with fixed restarts and moves | 48 of 48 bit for bit as main |
| Whole jobs of the core with each of the three solvers: 47 | 47 of 47 bit for bit as main. CPU with the row above 171.1 and 171.6 s |

Main has one commit that `work/readable` does not have (de331cb1, credits, no code). The branch starts at eba71f86.

Not checked: Windows and macOS (MSVC, universal binary), the WebAssembly build (`tools/web/wasm.sh` needs Emscripten), the plug-ins inside Rhino,
jobs with a time limit (they differ from run to run on the same build).
