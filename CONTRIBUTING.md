# Contributing

Bug reports, ideas and pull requests are welcome. For a bug, attach the `.gh`, `.ghx` or `.3dm` file.

- **Start reading:** [how a solve runs, and which file to open first](DEVELOPING.md#how-a-solve-runs).
- **Build and test:** `python tools/run_tests.py` builds the engines and runs the tests, without Rhino. [More](DEVELOPING.md#6-run-the-tests)
- **Write code:** [the style of the code](DEVELOPING.md#style-of-the-code).
- **Where code goes:** solver and geometry code is C++; C# and Python convert data and provide the interface. The C interfaces
  only grow: never change or remove an exported function. Vendored code stays as it is.
- **Code or an idea from elsewhere:** name the source in the file and in [CREDITS.md](CREDITS.md), and keep the notices that are there.
- **Pull request:** one topic, tests run, docs updated when behaviour changes, no built binaries.
