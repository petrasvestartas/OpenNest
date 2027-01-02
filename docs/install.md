# Install

One package for Grasshopper and the Rhino command, on Rhino 8 and 9, Windows and Mac.

1. Type `_PackageManager` in Rhino.
2. Search **OpenNest** and press **Install**.
3. Restart Rhino.

| | You find it |
| --- | --- |
| **Grasshopper 1** | Tab **Params**, panel **OpenNest2** |
| **Grasshopper 2** (Rhino 9) | Tab **OpenNest** |
| **Rhino** | Command `OpenNest` |

[How the toolbars look](components/index.md)

## Grasshopper 2 on a Mac

Load the plug-in once by hand:

1. Open Grasshopper 2 and its window for plug-ins (menu **Grasshopper**, **Plugins**).
2. Choose `opennest_gh2.rhp` in the folder `grasshopper2` of the package. Leave the file there: it needs the files next to it.
3. Restart Rhino.

Do not load the file with the Plug-in Manager of Rhino. Releases up to 2.96 need these steps on Windows too.

## Python

`pip install compas_nest`, for Python 3.12 or newer.

In the Script Editor of Rhino 8 write `# r: compas_nest==0.1.0` at the top of the script: the last version for its Python 3.9. All three solvers in Rhino 8: the OpenNest plug-in. [More](api/python/index.md)

## AI assistants

`uvx opennest-mcp` [Step by step](mcp.md)

## Versions

- Rhino 6 and 7 are not supported.
- Grasshopper 2 needs Rhino 9.
- Rhino 8 for Windows: works with .NET Core and with .NET Framework 4.8.
- If you loaded `opennest_gh2.rhp` by hand for a release before 2.97, remove that entry in the plug-in window of Grasshopper 2.

<div class="files" markdown>

<b>All examples</b> [Grasshopper 1](components/files/opennestexamplesgh1.zip) [Grasshopper 2](components/files/opennestexamplesgh2.zip)

</div>
