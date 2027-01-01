"""Downloads four models with many UV islands and writes them as OBJ files.

    python get_models.py [FOLDER]

From the glTF Sample Assets of the Khronos Group, all CC0. The authors are named in CREDITS.md.
"""

import json
import struct
import sys
import urllib.request
from pathlib import Path

SOURCE = (
    "https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/"
    "6927e3f720516e33929f0361d564a2c075f4b3d2/Models/{0}/glTF/{1}"
)
MODELS = ("BoomBox", "Lantern", "Corset", "SciFiHelmet")
NUMBERS = {5121: "B", 5123: "H", 5125: "I", 5126: "f"}  # of the glTF component types
COLUMNS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3}


def download(model, file):
    with urllib.request.urlopen(SOURCE.format(model, file)) as answer:
        return answer.read()


def read_rows(gltf, data, accessor):
    """The rows of an accessor: positions, texture coordinates or corner numbers."""
    about = gltf["accessors"][accessor]
    view = gltf["bufferViews"][about["bufferView"]]
    row = struct.Struct("<" + NUMBERS[about["componentType"]] * COLUMNS[about["type"]])
    start = view.get("byteOffset", 0) + about.get("byteOffset", 0)
    step = view.get("byteStride", row.size)

    return [row.unpack_from(data, start + i * step) for i in range(about["count"])]


def number_of(point, points):
    """The number of a point in the OBJ file, counted from 1. Equal points get the same one."""
    text = " ".join(f"{value:.7g}" for value in point)

    return points.setdefault(text, len(points) + 1)


def write_obj(gltf, data, path):
    positions, uvs, lines = {}, {}, []

    for mesh in gltf["meshes"]:
        for primitive in mesh["primitives"]:
            attributes = primitive["attributes"]
            corners = [
                (number_of(position, positions), number_of((u, 1 - v), uvs))
                for position, (u, v) in zip(
                    read_rows(gltf, data, attributes["POSITION"]),
                    read_rows(gltf, data, attributes["TEXCOORD_0"]),
                )
            ]
            index = [row[0] for row in read_rows(gltf, data, primitive["indices"])]
            lines.append(f"o {mesh.get('name', 'part')}")

            for i in range(0, len(index), 3):
                face = [corners[k] for k in index[i : i + 3]]

                if len({position for position, _ in face}) == 3:
                    lines.append("f " + " ".join(f"{position}/{uv}" for position, uv in face))

    with open(path, "w") as file:
        file.writelines(f"v {point}\n" for point in positions)
        file.writelines(f"vt {point}\n" for point in uvs)
        file.write("\n".join(lines) + "\n")


def main():
    folder = Path(sys.argv[1] if len(sys.argv) > 1 else "models")
    folder.mkdir(parents=True, exist_ok=True)

    for model in MODELS:
        gltf = json.loads(download(model, model + ".gltf"))
        data = download(model, gltf["buffers"][0]["uri"])
        path = folder / (model.lower() + ".obj")
        write_obj(gltf, data, path)
        print(path)


if __name__ == "__main__":
    main()
