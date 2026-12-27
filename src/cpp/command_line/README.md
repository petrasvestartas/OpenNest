# command_line

The program `opennest_job`: reads a nesting job as JSON, solves it with `../collision` and writes the result as JSON.

```bash
cmake -S src/cpp/command_line -B build/opennest_job -DCMAKE_BUILD_TYPE=Release
cmake --build build/opennest_job --parallel 2
build/opennest_job/opennest_job src/cpp/command_line/examples/clearance.json result.json
python src/cpp/command_line/tests/opennest_job_check.py src/cpp/command_line/examples/clearance.json result.json
```

One static file for every x86-64 Linux: `-DOPENNEST_JOB_STATIC=ON`. Container, from the root of the repository:
`docker build -f src/cpp/command_line/Dockerfile -t opennest-job .`

Every field of the job and the result: [FORMAT.md](FORMAT.md)
