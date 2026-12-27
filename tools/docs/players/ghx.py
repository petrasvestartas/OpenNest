"""Reads a Grasshopper 1 file (.ghx): components with their bounds, values, wires and stored geometry.

Nothing is drawn by hand: the players on the pages are built from what stands in the example files.
"""

import base64
import re
import struct
import xml.etree.ElementTree as ET
import zlib

import rhino3dm

NOTES = {"Scribble", "Sketch"}


def chunks(e, *names):
    return [c for c in e.findall("chunks/chunk") if not names or c.get("name") in names]


def items(e, name):
    return ["".join(i.itertext()).strip() for i in e.findall("items/item") if i.get("name") == name]


def item(e, name, default=None):
    v = items(e, name)
    return v[0] if v else default


def rect(e):
    """Bounds and pivot from the Attributes chunk."""
    a = chunks(e, "Attributes")

    if not a:
        return None, None

    out = []

    for name, keys in (("Bounds", "XYWH"), ("Pivot", "XY")):
        node = next((i for i in a[0].findall("items/item") if i.get("name") == name), None)
        out.append([float(node.find(k).text) for k in keys] if node is not None else None)

    return out


def decode(b64):
    """Geometry of an ON_Data item: a .NET stream around the openNURBS bytes."""
    d = zlib.decompress(base64.b64decode(re.sub(r"\s", "", b64)), -15)

    for k in re.finditer(rb"\x0f(.{4})(.{4})\x02", d, re.S):
        n = struct.unpack("<i", k.group(2))[0]

        if (
            d[k.start() - 5 : k.start()] != b"\x09" + k.group(1)
            or d[k.end() + n : k.end() + n + 1] != b"\x0b"
        ):
            continue

        _, archive, opennurbs = struct.unpack("<iii", d[k.start() - 17 : k.start() - 5])
        raw = base64.b64encode(d[k.end() : k.end() + n]).decode()
        g = rhino3dm.CommonObject.Decode(
            {"version": 10000, "archive3dm": archive, "opennurbs": opennurbs, "data": raw}
        )

        if g is not None:
            return g

    return None


def persistent(p):
    """Stored values of a parameter: list of (path, value). Geometry is decoded."""
    out = []

    for data in chunks(p, "PersistentData"):
        for branch in chunks(data, "Branch"):
            path = item(branch, "Path", "{0}")

            for it in chunks(branch, "Item"):
                values = {
                    i.get("name"): "".join(i.itertext()).strip() for i in it.findall("items/item")
                }

                if "ON_Data" in values:
                    out.append((path, decode(values["ON_Data"])))
                elif "RefID" in values and values["RefID"].strip("0-"):
                    out.append((path, ("ref", values["RefID"])))
                else:
                    v = next(
                        (values[k] for k in ("number", "boolean", "string", "text") if k in values),
                        None,
                    )

                    if v is not None:
                        out.append((path, v))

    return out


class Node:
    def __init__(self, index, e):
        self.i, self.e = index, e
        c = self.c = chunks(e, "Container")[0]
        self.name, self.nick = item(e, "Name"), item(c, "NickName") or ""
        self.desc, self.guid = item(c, "Description", ""), item(c, "InstanceGuid")
        self.bounds, self.pivot = rect(c)
        self.hidden = item(c, "Hidden") == "true"
        self.members = items(c, "ID")
        ports = [c] + chunks(c, "ParameterData")
        self.ins = [p for q in ports for p in chunks(q, "param_input", "InputParam")]
        self.outs = [p for q in ports for p in chunks(q, "param_output", "OutputParam")]
        self.sources = items(c, "Source")
        self.options = {
            i.get("name")[4:]: "".join(i.itertext()).strip()
            for i in c.findall("items/item")
            if i.get("name", "").startswith("opt_")
        }
        self.expanded = item(c, "options_expanded") == "true"
        s = chunks(c, "Slider")
        self.slider = (
            {k: float(item(s[0], k)) for k in ("Min", "Max", "Value")}
            | {"Interval": int(item(s[0], "Interval", 0)), "Digits": int(item(s[0], "Digits", 0))}
            if s
            else None
        )
        self.text = item(c, "UserText")
        self.toggle = item(c, "ToggleValue")
        self.kind = (
            "group"
            if self.name == "Group"
            else "note"
            if self.name in NOTES
            else "slider"
            if s
            else "panel"
            if self.name == "Panel"
            else "toggle"
            if self.name == "Boolean Toggle"
            else "button"
            if self.name == "Button"
            else "comp"
            if self.ins or self.outs
            else "param"
        )

    def data(self, port=None):
        return persistent(self.c if port is None else self.ins[port])

    def port(self, name):
        return next(
            i
            for i, p in enumerate(self.ins)
            if item(p, "NickName") == name or item(p, "Name") == name
        )


def read(path):
    """All objects of the file and the wires between them as (node, output, node, input). A free parameter has port 0."""
    root = ET.parse(path).getroot()
    nodes = [
        Node(k, o) for k, o in enumerate(c for c in root.iter("chunk") if c.get("name") == "Object")
    ]
    outputs = {}

    for n in nodes:
        outputs[n.guid] = (n.i, 0)

        for k, p in enumerate(n.outs):
            outputs[item(p, "InstanceGuid")] = (n.i, k)

    wires = []

    for n in nodes:
        targets = (
            [(0, n.sources)]
            if n.kind not in ("comp", "group", "note")
            else [(k, items(p, "Source")) for k, p in enumerate(n.ins)]
        )

        for k, sources in targets:
            for s in sources:
                wires.append((*outputs[s], n.i, k))

    return nodes, wires
