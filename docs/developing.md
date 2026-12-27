# Build from source

For developers. Everything the engines need is in the repository.

```sh
git clone https://github.com/petrasvestartas/OpenNest
```

## 1. Tools

CMake 3.20 or newer, Visual Studio 2022 on Windows or Clang on macOS, and the .NET SDK 9.0.

## 2. Plug-ins need the engines first

C++ does the work, C# and Python are the interface. So build the engines before the plug-ins.

## 3. Build the native engines

=== "Windows"

    ```powershell
    cmake -S . -B build -A x64
    cmake --build build --config Release
    ```

=== "macOS, Linux"

    ```sh
    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build
    ```

## 4. Build the plug-ins

```sh
dotnet build src/api/grasshopper1/opennest_2.csproj -c Release
dotnet build src/api/rhino_command/opennest_commands.csproj -c Release
dotnet build src/api/grasshopper2/opennest_gh2.csproj -c Release
```

These are Grasshopper 1, the Rhino command and Grasshopper 2. The engines are copied next to `opennest_2.gha`. Close Rhino before you replace files.

<div class="buttons" markdown>

[Full guide: folders, tests, publishing](https://github.com/petrasvestartas/OpenNest/blob/main/DEVELOPING.md){ .md-button }

</div>
