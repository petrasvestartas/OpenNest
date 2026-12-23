# Python

[compas_nest](https://petrasvestartas.github.io/compas_nest/) has the three solvers for COMPAS, with its own pages and examples.

```sh
pip install compas_nest
```

It needs Python 3.12 and COMPAS 3.

<div class="buttons" markdown>

[Documentation](https://petrasvestartas.github.io/compas_nest/){ .md-button } [Examples](https://petrasvestartas.github.io/compas_nest/examples/){ .md-button }

</div>

## In Rhino 8

Rhino 8 has Python 3.9 and gets the older version 0.1, with `opennest` and `opennest_collision`. Paste an example into the Script Editor; the line `# r: compas_nest` installs it on the first run.

| | |
| --- | --- |
| [Collision](01_collision.md) | Any angle, a sheet with a hole |
| [NFP + GA](02_nfp.md) | The same parts with `opennest` |
| [Live animation](03_live.md) | See the layout while it runs |
| [Clearance offset](04_offset.md) | A gap between the parts |
| [Attributes](05_attributes.md) | Points that move with a part |
| [Pack (array)](06_pack_array.md) | Rows with a fixed number of parts |
| [Pack (distance)](07_pack_distance.md) | Rows up to a width |
| [Text (font)](08_text.md) | Text as single lines |
| [Multi-sheet](09_multi_sheet.md) | More parts than one sheet holds |

## Limits of version 0.1 { .fold }

- It needs the Python 3 of Rhino 8, not IronPython.
- Draw with a COMPAS `Scene`. `compas_nest.viewer.animate()` opens its own window, not the Rhino viewport.
- `spacing` of `opennest_collision` has no effect. Use `offset_geo` and `offset_sheets`, as in [Clearance offset](04_offset.md).
- `opennest_collision` fills one sheet. For more, set `fit_mode=0` and `max_sheets`.
- Later versions: see [Migration from 0.1](https://petrasvestartas.github.io/compas_nest/migration/).

## If the first run does not install it { .fold }

- **Windows:** `%USERPROFILE%\.rhinocode\py39-rh8\python.exe -m pip install compas_nest`
- **macOS:** `~/.rhinocode/py39-rh8/python3.9 -m pip install compas_nest`
