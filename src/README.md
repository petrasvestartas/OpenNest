# Sources

```text
cpp/                  calculates
  core/               shared geometry and the whole solve; C functions in on_core_capi.h
    job/              one nest from sheets and parts to the result: NestJob, the steps of a solve, the report
    improve/          after the engine: fewer sheets, groups of parts, regular rows, the tidy finish
    geometry/         outlines, offsets, hulls, circles, boxes
    prepare/          parts out of plates, solids, drawings, curved faces and files
    capi/             the C functions of on_core_capi.h, by subject
    cutting/          kerf, cut lines, tool path, labels, check before cutting
  nfp/                OpenNest1 and OpenNest2: no-fit polygons and a genetic algorithm (nfp_nest)
  collision/          OpenNestCollision: lets parts overlap, then moves them apart (nest_physics)
  constructive/       OpenNestConstructive: places part by part (nest_constructive)
  packing_3d/         OpenNest3D: packs meshes in a box (nest_spectral)
  command_line/       reads a job as JSON, writes the result as JSON (opennest_job)
  third_party/        Clipper2 and pocketfft, unchanged, with their licences
api/                  calls it
  cpp/                opennest.hpp, one header for C++ programs
  dotnet/             C# classes for programs and for the plug-ins (opennest_net)
  grasshopper1/       plug-in for Grasshopper 1 (opennest_2.gha)
  grasshopper2/       plug-in for Grasshopper 2, Rhino 9 (opennest_gh2.rhp)
  rhino_command/      command OpenNest in Rhino (opennest_commands.rhp)
  mcp/                server for AI assistants (opennest-mcp)
```

Build and test: [DEVELOPING.md](../DEVELOPING.md)
