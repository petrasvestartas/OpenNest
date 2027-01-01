# Files: SVG, DXF, JSON, OBJ

![The 147 texture islands of a lantern, before and after packing](../../assets/readme/lantern.svg)

`uv_atlas` packs the texture islands of any OBJ file into one square, as large as possible, and checks the result.
[Compared with xatlas and sparrow](https://github.com/petrasvestartas/OpenNest/blob/main/examples/cpp_files/README.md#compared-with-other-programs)

=== "Linux, macOS"

    ```bash
    git clone --depth 1 https://github.com/petrasvestartas/OpenNest
    cd OpenNest
    cmake -S examples/cpp_files -B build/files
    cmake --build build/files --config Release
    build/files/bin/from_memory
    build/files/bin/uv_atlas examples/cpp_files/data/lantern.obj
    build/files/bin/from_file examples/cpp_files/data/brackets.dxf --spacing 4
    ```

=== "Windows"

    ```bat
    git clone --depth 1 https://github.com/petrasvestartas/OpenNest
    cd OpenNest
    cmake -S examples/cpp_files -B build/files -A x64
    cmake --build build/files --config Release
    build\files\bin\Release\from_memory.exe
    build\files\bin\Release\uv_atlas.exe examples\cpp_files\data\lantern.obj
    build\files\bin\Release\from_file.exe examples\cpp_files\data\brackets.dxf --spacing 4
    ```

![Brackets, flanges and bars of a DXF file before and after nesting](files_dxf.svg)

`from_file` nests the shapes of SVG, DXF, JSON and OBJ files, on sheets from the file or of the size you type.

![Frames, angles and wedges on two sheets, one with a cut corner and one with a hole](files_memory.svg)

`from_memory` does the same with points in the source: [30 lines](https://github.com/petrasvestartas/OpenNest/blob/main/examples/cpp_files/from_memory.cpp). Options, limits and a
comparison: [README](https://github.com/petrasvestartas/OpenNest/blob/main/examples/cpp_files/README.md).

Lantern: Microsoft, CC0.
