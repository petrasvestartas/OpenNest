# rhino_command

The command `OpenNest` in Rhino. Grasshopper files (`.gha`) cannot have commands, so it is a plug-in of its own, which uses the classes of
`opennest_2.gha`: both files and the solver libraries lie in one folder.

```bash
dotnet build src/api/rhino_command/opennest_commands.csproj -c Release
```

What it does and its options: [Rhino command](https://petrasvestartas.github.io/OpenNest/rhino/)
