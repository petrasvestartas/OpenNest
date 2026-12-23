#!/usr/bin/env python3
"""Derive the example files for components that have none yet, from existing Grasshopper 1 examples.

    python tools/derive_ghx.py

  files/nest_options/nest_options.ghx                    <- opennest2.ghx + a NestOptions component
  files/opennest2/order_of_parts.ghx                              <- rotation_per_part.ghx, opennest2.ghx, opennest1.ghx
  files/fixed_order/fixed_order.ghx                               <- the same; the job is in tools/players/order_job.py
  files/cut_lines/cut_lines.ghx                                   <- rotation_per_part.ghx, opennest2.ghx + Cut Lines

Component ids, inputs and defaults follow the C# source. The files are written by this script, not saved by
Grasshopper: until somebody opens and solves them they stay marked as untested (file name + pages).
"""
import base64
import copy
import glob
import math
import os
import re
import struct
import sys
import uuid
import xml.etree.ElementTree as ET
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FILES = os.path.join(ROOT, "docs", "components", "files")
LIB = "69663e7d-f412-4b90-ba83-520c906eaeec"      # opennest_2 assembly id
CODES = {"gh_bool": 1, "gh_int32": 3, "gh_double": 6, "gh_guid": 9, "gh_string": 10}
STORED = {int: ("number", "gh_int32"), float: ("number", "gh_double"), bool: ("boolean", "gh_bool"), str: ("string", "gh_string")}


def guid(*key):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "opennest-docs/" + "/".join(map(str, key))))   # stable between runs


def item(name, kind, value, **attrs):
    e = ET.Element("item", {"name": name, **attrs, "type_name": kind, "type_code": str(CODES[kind])})
    e.text = str(value).lower() if isinstance(value, bool) else str(value)
    return e


def rect(x, y, w, h):
    out = []
    for name, kind, code, vals in (("Bounds", "gh_drawing_rectanglef", 35, (("X", x), ("Y", y), ("W", w), ("H", h))),
                                   ("Pivot", "gh_drawing_pointf", 31, (("X", x + w / 2), ("Y", y + h / 2)))):
        e = ET.Element("item", {"name": name, "type_name": kind, "type_code": str(code)})
        for k, v in vals:
            ET.SubElement(e, k).text = f"{v:g}"
        out.append(e)
    return chunk("Attributes", out)


def chunk(name, items=(), chunks=(), index=None):
    e = ET.Element("chunk", {"name": name} if index is None else {"name": name, "index": str(index)})
    for tag, content in (("items", items), ("chunks", chunks)):
        if content:
            ET.SubElement(e, tag, {"count": str(len(content))}).extend(content)
    return e


def persistent(value):
    name, kind = STORED[type(value)]
    leaf = chunk("Item", [item(name, kind, value)], index=0)
    branch = chunk("Branch", [item("Count", "gh_int32", 1), item("Path", "gh_string", "{0}")], [leaf], index=0)
    return chunk("PersistentData", [item("Count", "gh_int32", 1)], [branch])


def component(key, type_guid, name, nick, description, x, y, inputs, outputs, extra=()):
    """inputs: (name, nick, description, access 0/1, default or None, source guid or None, optional)."""
    row, wi, wo = 20, 90, 70
    h = row * max(len(inputs), len(outputs)) + 4
    params = []
    for i, (n, nn, d, access, default, source, optional) in enumerate(inputs):
        its = ([item("Access", "gh_int32", access)] if access else []) + [
            item("Description", "gh_string", d), item("InstanceGuid", "gh_guid", guid(key, "in", i)),
            item("Name", "gh_string", n), item("NickName", "gh_string", nn), item("Optional", "gh_bool", optional)]
        if source:
            its.append(item("Source", "gh_guid", source, index="0"))
        its.append(item("SourceCount", "gh_int32", 1 if source else 0))
        params.append(chunk("param_input", its, [rect(x + 2, y + 2 + row * i, wi, row)] +
                            ([persistent(default)] if default is not None else []), index=i))
    for i, (n, d, access) in enumerate(outputs):
        its = ([item("Access", "gh_int32", access)] if access else []) + [
            item("Description", "gh_string", d), item("InstanceGuid", "gh_guid", guid(key, "out", i)),
            item("Name", "gh_string", n), item("NickName", "gh_string", n), item("Optional", "gh_bool", False),
            item("SourceCount", "gh_int32", 0)]
        params.append(chunk("param_output", its, [rect(x + wi + 26, y + 2 + row * i, wo, row)], index=i))
    body = chunk("Container", [item("Description", "gh_string", description), item("InstanceGuid", "gh_guid", guid(key)),
                               item("Name", "gh_string", name), item("NickName", "gh_string", nick), *extra],
                 [rect(x, y, wi + wo + 28, h)] + params)
    return chunk("Object", [item("GUID", "gh_guid", type_guid), item("Lib", "gh_guid", LIB), item("Name", "gh_string", name)], [body])


class Definition:
    def __init__(self, rel):
        parser = ET.XMLParser(target=ET.TreeBuilder(insert_comments=True))
        self.tree = ET.parse(os.path.join(FILES, rel), parser)
        root = self.tree.getroot()
        self.objects = next(c for c in root.iter("chunk") if c.get("name") == "DefinitionObjects")
        self.list = self.objects.find("chunks")
        self.objects_parent = next(c for c in root.iter("chunks") if self.objects in list(c))
        top = root.find("chunks")
        for c in [c for c in top if c.get("name") == "Thumbnail"]:      # shows the old canvas
            top.remove(c)
        top.set("count", str(len(top)))
        self.props = next(c for c in root.iter("chunk") if c.get("name") == "DefinitionProperties")
        header = next(i for i in root.iter("item") if i.get("name") == "DocumentID")
        header.text = guid(rel, "document")

    @staticmethod
    def value(c, name):
        return next((i.text for i in c.findall("./items/item") if i.get("name") == name), None)

    def find(self, name):
        return next(o for o in self.list if self.value(o, "Name") == name)

    def param(self, obj, kind, name):
        kinds = (kind, {"param_input": "InputParam", "param_output": "OutputParam"}[kind])
        return next(c for c in obj.iter("chunk") if c.get("name") in kinds and self.value(c, "Name") == name)

    def output(self, obj, name):
        return self.value(self.param(self.find(obj), "param_output", name), "InstanceGuid")

    def save(self, rel):
        for i, o in enumerate(self.list):
            o.set("index", str(i))
        self.list.set("count", str(len(self.list)))
        next(i for i in self.objects.findall("./items/item") if i.get("name") == "ObjectCount").text = str(len(self.list))
        next(i for i in self.props.findall("./items/item") if i.get("name") == "Name").text = os.path.basename(rel)
        ET.indent(self.tree)
        out = os.path.join(FILES, rel)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        self.tree.write(out, encoding="utf-8", xml_declaration=True)
        print("wrote", os.path.relpath(out, ROOT))


def nest_options():
    d = Definition("opennest2/opennest2.ghx")
    opt = lambda name, default, text: (name, name, text, 0, default, None, True)
    d.list.append(component(
        "nest_options", "9c4e1b27-6a8f-4d3b-8e52-71a0d2c5b9f4", "NestOptions", "NestOptions",
        "Builds the option strings for a nesting solver. Wire the output into the solver component's Options input.", 230, 430,
        [opt("Solver", -1, "-1 = Auto (follow the wired solver); 0 = OpenNest2; 1 = OpenNestCollision; 2 = OpenNestConstructive."),
         opt("Rotations", 8, "Orientations each part may try (360/n). Range 1-3600. Default 4."),
         opt("Packing", 1, "0=Box, 1=Gravity, 2=Squeeze, 3=Bottom Left. Default 1."),
         opt("Seed", 30, "Random seed (same seed = same result). Default 30."),
         opt("Mutation", 10, "GA mutation rate. Range 0-100. Default 10."),
         opt("Population", 10, "GA population size. Default 10."),
         opt("All Rotations", 1, "0=Off, 1=On. Default 1."),
         opt("Element Holes", 1, "0=Off, 1=Fill. Default 1."),
         opt("Batch", 0, "0=Off, 1=On. Default 1."),
         opt("Sheet Font", "MecSoft_Font-1 1", "Sheet-number label: font name + text size.")],
        [("Options", "Option strings (\"key value\" per line) for the selected solver.", 1)],
        extra=[item("nest_options_solver", "gh_int32", 0)]))
    target = d.param(d.find("OpenNest2"), "param_input", "Options").find("items")
    count = next(i for i in target if i.get("name") == "SourceCount")
    target.insert(list(target).index(count), item("Source", "gh_guid", guid("nest_options", "out", 0), index="0"))
    count.text = "1"
    target.set("count", str(len(target)))
    d.save("nest_options/nest_options.ghx")


# ---- files put together from components that Grasshopper saved ------------------------------------
def set_curve(curve_item, points):
    """Replace the closed polyline stored in a persistent Curve item (deflate > .NET stream > openNURBS chunk)."""
    stream = next(i for i in curve_item.iter("item") if i.get("name") == "ON_Data").find("stream")
    old = zlib.decompress(base64.b64decode(stream.text), -15)
    at = old.index(b"\xfa\x7f\x02\x00")
    pts = [*points, points[0]]
    length = lambda a, b: ((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2) ** 0.5
    t = [0.0]
    for a, b in zip(pts, pts[1:]):
        t.append(t[-1] + length(a, b))
    n = len(pts)
    body = b"\x10" + struct.pack("<i", n) + b"".join(struct.pack("<3d", x, y, 0) for x, y in pts) + \
        struct.pack(f"<i{n}di", n, *t, 3)
    body += struct.pack("<I", zlib.crc32(body))
    inner = old[at + 12:at + 44] + b"\xfc\xff\x02\x00" + struct.pack("<q", len(body)) + body + b"\xff\x7f\x02\x80" + bytes(8)
    data = b"\xfa\x7f\x02\x00" + struct.pack("<q", len(inner)) + inner
    new = old[:at - 5] + struct.pack("<i", len(data)) + old[at - 1:at] + data + b"\x0b"
    squeeze = zlib.compressobj(9, zlib.DEFLATED, -15)
    raw = squeeze.compress(new) + squeeze.flush()
    stream.text = base64.b64encode(raw).decode()
    stream.set("length", str(len(raw)))


def read_curve(curve_item):
    """The closed polyline of a persistent Curve item, without the repeated point (set_curve backwards)."""
    raw = zlib.decompress(base64.b64decode(next(i for i in curve_item.iter("item") if i.get("name") == "ON_Data").find("stream").text), -15)
    at = raw.index(b"\xfa\x7f\x02\x00") + 12 + 32 + 12      # object header, class id, data chunk header
    n = struct.unpack_from("<i", raw, at + 1)[0]
    pts = [struct.unpack_from("<3d", raw, at + 5 + 24 * k)[:2] for k in range(n)]
    return pts[:-1] if pts[0] == pts[-1] else pts


def source_texts(type_guid):
    """Descriptions of a component in the C# source: ({input name: text}, {output name: text})."""
    for path in glob.glob(os.path.join(ROOT, "src", "opennest_2", "grasshopper", "*.cs")):
        text = open(path, encoding="utf-8-sig").read()
        if f'ComponentGuid => new Guid("{type_guid}")'.lower() not in text.lower():
            continue
        text = re.sub(r'"\s*\+\s*"', "", text)          # "a" + "b"
        call = r'pManager\.Add\w+Parameter\(\s*("[^"]*"|KeepOrder)\s*,\s*(?:"[^"]*"|KeepOrder)\s*,\s*"((?:[^"\\]|\\.)*)"'
        return tuple({"Keep Order" if n == "KeepOrder" else n.strip('"'): d.replace("\\n", "\n").replace('\\"', '"')
                      for n, d in re.findall(call, side)} for side in text.split("void RegisterOutputParams"))
    return {}, {}


class Canvas:
    """A new definition from copies of saved components: new ids, no old wires, texts from today's source."""

    def __init__(self, key, template):
        self.key, self.d, self.keep = key, template, []
        self.value = template.value

    def body(self, obj):
        return next(c for c in obj.iter("chunk") if c.get("name") == "Container")

    def ident(self, obj):
        return self.value(self.body(obj), "InstanceGuid")

    def set(self, chunk_, name, kind, text):
        """Set an item of a chunk; text None removes it."""
        items = chunk_.find("items")
        old = next((i for i in items if i.get("name") == name), None)
        if text is None:
            if old is not None:
                items.remove(old)
        elif old is not None:
            old.text = str(text)
        else:
            items.append(item(name, kind, text))
        items.set("count", str(len(items)))

    def ports(self, obj, kind):
        return [c for c in obj.iter("chunk") if c.get("name") in ((kind, "InputParam") if kind == "param_input" else (kind, "OutputParam"))]

    def add(self, template, key, x, y, nick=None, size=None):
        new = copy.deepcopy(template)
        for n, i in enumerate(i for i in new.iter("item") if i.get("name") == "InstanceGuid"):
            i.text = guid(self.key, key, n)
        self.wire(self.body(new))
        self.set(self.body(new), "Locked", "gh_bool", None)
        for kind, texts in zip(("param_input", "param_output"), source_texts(self.value(new, "GUID"))):
            for c in self.ports(new, kind):
                self.wire(c)
                self.set(c, "Locked", "gh_bool", None)
                if self.value(c, "Name") in texts:
                    self.set(c, "Description", "gh_string", texts[self.value(c, "Name")])
        if nick is not None:
            self.set(self.body(new), "NickName", "gh_string", nick)
        first = next(i for i in new.iter("item") if i.get("name") == "Bounds")
        dx, dy = x - float(first.find("X").text), y - float(first.find("Y").text)
        for i in new.iter("item"):
            if i.get("name") in ("Bounds", "Pivot"):
                for axis, delta in (("X", dx), ("Y", dy)):
                    i.find(axis).text = f"{float(i.find(axis).text) + delta:g}"
        if size:
            first.find("W").text, first.find("H").text = map(str, size)
        self.keep.append(new)
        return new

    def wire(self, param, *sources):
        items = param.find("items")
        count = next((i for i in items if i.get("name") == "SourceCount"), None)
        if count is None:
            return
        for i in [i for i in items if i.get("name") == "Source"]:
            items.remove(i)
        for n, src in enumerate(s for s in sources if s):
            items.insert(list(items).index(count), item("Source", "gh_guid", src, index=str(n)))
        count.text = str(len([s for s in sources if s]))
        items.set("count", str(len(items)))

    def connect(self, src, dst, name, output=None, nth=0):
        """Wire an output (None: a slider, toggle, panel or curve parameter) to the input with this name."""
        out = self.value(next(c for c in self.ports(src, "param_output") if self.value(c, "Name") == output), "InstanceGuid") \
            if output else self.ident(src)
        self.wire([c for c in self.ports(dst, "param_input") if self.value(c, "Name") == name][nth], out)

    def store(self, obj, name, value):
        """Set the value an unconnected input keeps."""
        port = next(c for c in self.ports(obj, "param_input") if self.value(c, "Name") == name)
        chunks = port.find("chunks")
        for c in [c for c in chunks if c.get("name") == "PersistentData"]:
            chunks.remove(c)
        chunks.append(persistent(value))
        chunks.set("count", str(len(chunks)))

    def option(self, obj, **values):
        """On-canvas options of a solver."""
        for name, value in values.items():
            number = name in ("num_of_rotations", "seed", "mutation", "population")
            self.set(self.body(obj), "opt_" + name, "gh_double" if number else "gh_int32", value)

    def curves(self, key, template, outlines, x, y, nick):
        obj = self.add(template, key, x, y, nick, (90, 20))
        branch = next(c for c in obj.iter("chunk") if c.get("name") == "Branch")
        leaves = branch.find("chunks")
        first = copy.deepcopy(leaves[0])
        for leaf in list(leaves):
            leaves.remove(leaf)
        for n, ring in enumerate(outlines):
            leaf = copy.deepcopy(first)
            leaf.set("index", str(n))
            set_curve(leaf, ring)
            leaves.append(leaf)
        leaves.set("count", str(len(outlines)))
        self.set(branch, "Count", "gh_int32", len(outlines))
        return obj

    def curve_tree(self, key, template, branches, x, y, nick):
        """Like curves, with one data-tree branch {0;i} per entry of branches."""
        obj = self.curves(key, template, branches[0], x, y, nick)
        first = next(c for c in obj.iter("chunk") if c.get("name") == "Branch")
        data = next(c for c in obj.iter("chunk") if c.get("name") == "PersistentData")
        leaf = copy.deepcopy(first.find("chunks")[0])
        rows = data.find("chunks")
        rows.remove(first)
        for n, outlines in enumerate(branches):
            branch = copy.deepcopy(first)
            branch.set("index", str(n))
            leaves = branch.find("chunks")
            for old in list(leaves):
                leaves.remove(old)
            for k, ring in enumerate(outlines):
                new = copy.deepcopy(leaf)
                new.set("index", str(k))
                set_curve(new, ring)
                leaves.append(new)
            leaves.set("count", str(len(outlines)))
            self.set(branch, "Count", "gh_int32", len(outlines))
            self.set(branch, "Path", "gh_string", f"{{0;{n}}}")
            rows.append(branch)
        rows.set("count", str(len(branches)))
        self.set(data, "Count", "gh_int32", len(branches))
        return obj

    def slider(self, key, template, value, low, high, x, y, nick):
        obj = self.add(template, key, x, y, nick, (170, 20))
        s = next(c for c in obj.iter("chunk") if c.get("name") == "Slider")
        for name, v in (("Value", value), ("Min", low), ("Max", high)):
            next(i for i in s.iter("item") if i.get("name") == name).text = str(v)
        return obj

    def toggle(self, key, template, value, x, y, nick):
        obj = self.add(template, key, x, y, nick)
        self.set(self.body(obj), "ToggleValue", "gh_bool", str(value).lower())
        return obj

    def panel(self, key, template, text, x, y, w, h, nick=""):
        obj = self.add(template, key, x, y, nick, (w, h))
        self.set(self.body(obj), "UserText", "gh_string", text)
        return obj

    def group(self, template, name, members):
        obj = copy.deepcopy(template)
        c = self.body(obj)
        items = c.find("items")
        for i in [i for i in items if i.get("name") == "ID"]:
            items.remove(i)
        self.set(c, "InstanceGuid", "gh_guid", guid(self.key, "group", name))
        self.set(c, "NickName", "gh_string", name)
        self.set(c, "ID_Count", "gh_int32", len(members))
        for n, m in enumerate(members):
            items.append(item("ID", "gh_guid", self.ident(m), index=str(n)))
        items.set("count", str(len(items)))
        self.keep.append(obj)

    def libraries(self, chunk_):
        """Keep the entry of this plug-in only."""
        entries = chunk_.find("chunks")
        for lib in [c for c in entries if self.value(c, "Id") != LIB]:
            entries.remove(lib)
        for n, lib in enumerate(entries):
            lib.set("index", str(n))
        entries.set("count", str(len(entries)))
        self.set(chunk_, "Count", "gh_int32", len(entries))
        return len(entries)

    def save(self, rel):
        """Groups go last; nothing of the template is left but the document header."""
        for o in list(self.d.list):
            self.d.list.remove(o)
        self.d.list.extend(self.keep)
        root = self.d.tree.getroot()
        next(i for i in root.iter("item") if i.get("name") == "DocumentID").text = guid(self.key, "document")
        definition = self.d.objects_parent
        for c in [c for c in definition if c.get("name") in ("ValueTable", "GHALibraries")]:   # notes and names of other plug-ins
            if c.get("name") == "ValueTable" or not self.libraries(c):
                definition.remove(c)
        definition.set("count", str(len(definition)))
        self.d.save(rel)


# ---- order_of_parts.ghx --------------------------------------------------------------------------
# Twelve made-up parts, large and small mixed on purpose. Each one carries its number as cut-outs, so the number is
# visible before and after nesting, in every solver.
ORDER_SHEET = (600, 400)
ORDER_PARTS = [([(0, 0), (150, 0), (150, 90), (0, 90)], (40, 22)),
               ([(0, 0), (330, 0), (330, 110), (120, 110), (120, 270), (0, 270)], (30, 30)),
               ([(0, 0), (170, 0), (0, 150)], (24, 22)),
               ([(0, 0), (260, 0), (300, 150), (40, 190)], (130, 65)),
               ([(0, 0), (120, 0), (120, 120), (0, 120)], (43, 35)),
               ([(0, 0), (420, 0), (420, 100), (0, 100)], (190, 25)),
               ([(0, 0), (190, 0), (150, 110), (40, 110)], (75, 28)),
               ([(0, 0), (300, 0), (300, 240), (190, 240), (190, 100), (0, 100)], (225, 120)),
               ([(0, 0), (140, 0), (100, 130)], (64, 20)),
               ([(0, 0), (240, 0), (240, 200), (0, 200)], (80, 70)),
               ([(0, 0), (200, 0), (200, 70), (0, 70)], (62, 10)),
               ([(0, 0), (310, 0), (230, 170), (80, 170)], (115, 50))]
SEGMENTS = {"a": (8, 42, 26, 50), "b": (26, 26, 34, 42), "c": (26, 8, 34, 24), "d": (8, 0, 26, 8), "e": (0, 8, 8, 24),
            "f": (0, 26, 8, 42), "g": (10, 21, 24, 29), "_": (6, -12, 28, -5)}
DIGITS = dict(zip("0123456789", ("abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg_", "abc", "abcdefg", "abcdfg_")))   # a bar tells 6 from 9


def rect_points(w, h, x=0, y=0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


def order_part(k):
    """Outline and number cut-outs of part k (0 = the first)."""
    outline, (x, y) = ORDER_PARTS[k]
    holes = []
    for n, digit in enumerate(str(k + 1)):
        for a, b, c, d in (SEGMENTS[s] for s in DIGITS[digit]):
            holes.append([(x + 42 * n + u, y + v) for u, v in ((a, b), (c, b), (c, d), (a, d))])
    return outline, holes


def add_input(c, obj, like, at, name, description):
    """A further input, copied from the input `like`; later inputs move down by one row."""
    ports = c.ports(obj, "param_input")
    parent = next(p for p in obj.iter("chunks") if ports[0] in list(p))
    old = next(p for p in ports if c.value(p, "Name") == like)
    new = copy.deepcopy(old)
    c.wire(new)
    for n, text in (("InstanceGuid", guid(c.key, c.ident(obj), "input", name)), ("Name", name), ("NickName", name), ("Description", description)):
        next(i for i in new.findall("./items/item") if i.get("name") == n).text = text
    top = lambda p: next(i for i in p.iter("item") if i.get("name") == "Bounds").find("Y")
    start = float(top(ports[0]).text)
    parent.insert(list(parent).index(ports[0]) + at, new)
    parent.set("count", str(len(parent)))
    for n, p in enumerate(c.ports(obj, "param_input")):
        p.set("index", str(n))
        for i in p.iter("item"):
            if i.get("name") in ("Bounds", "Pivot"):
                i.find("Y").text = f"{start + 20 * n + (10 if i.get('name') == 'Pivot' else 0):g}"
    height = next(i for i in obj.iter("item") if i.get("name") == "Bounds").find("H")
    height.text = f"{float(height.text) + 20:g}"
    data = next((d for d in obj.iter("chunk") if d.get("name") == "ParameterData"), None)
    if data is not None:                                  # components with +/- inputs also list the type of every input
        items = data.find("items")
        ids = [i for i in items if i.get("name") == "InputId"]
        kinds = [i.text for i in ids]
        kinds.insert(at, kinds[ports.index(old)])
        first = list(items).index(ids[0])
        for i in ids:
            items.remove(i)
        for n, k in enumerate(kinds):
            items.insert(first + n, item("InputId", "gh_guid", k, index=str(n)))
        items.set("count", str(len(items)))
        c.set(data, "InputCount", "gh_int32", len(kinds))
    return new


def order_of_parts():
    d = Definition("geometry_srf/rotation_per_part.ghx")
    two, one = Definition("opennest2/opennest2.ghx"), Definition("opennest1/opennest1.ghx")
    c = Canvas("order_of_parts", d)
    curve, slider, toggle, panel, group = (d.find(n) for n in ("Curve", "Number Slider", "Boolean Toggle", "Panel", "Group"))
    texts = {k: source_texts(d.value(o, "GUID"))[0] for k, o in (("geometry", two.find("Geometry")), ("one", one.find("OpenNest1")))}
    rings, (w, h) = [], ORDER_SHEET
    for k in range(len(ORDER_PARTS)):                       # drawn in two rows below the sheet, in order
        outline, holes = order_part(k)
        x, y = 450 * (k % 6), -350 - 350 * (k // 6)
        rings += [[(u + x, v + y) for u, v in ring] for ring in (outline, *holes)]

    sheet = c.curves("sheet", curve, [rect_points(w, h)], 30, 60, "Sheet")
    parts = c.curves("parts", curve, rings, 30, 252, "Parts 1-12")
    keep = c.toggle("keep", toggle, True, 170, 340, "Keep Order")
    sheets = c.add(d.find("Sheets"), "sheets", 340, 40)
    c.connect(sheet, sheets, "Polylines")
    c.store(sheets, "Gap", 60.0)
    c.store(sheets, "Copies", 4.0)
    c.store(sheets, "Offset", 2.0)
    geometry = c.add(two.find("Geometry"), "geometry", 340, 240)
    add_input(c, geometry, "Hull", 6, "Keep Order", texts["geometry"]["Keep Order"])
    c.connect(parts, geometry, "Outlines")
    c.connect(keep, geometry, "Keep Order")
    c.store(geometry, "Offset", 2.0)
    first = [sheet, parts, keep, sheets, geometry]
    c.group(group, "Parts and sheets. The parts are one flat list, number 1 first.", first)

    for n, (name, order) in enumerate((("Input Order off", 0), ("Input Order on", 1))):
        y = 40 + 420 * n
        solver = c.add(d.find("OpenNest2"), f"solver{n}", 760, y, "OpenNest2")
        c.option(solver, num_of_rotations=4, seed=30, all_rotations=1, element_holes=1, batch=1, input_order=order)
        c.connect(sheets, solver, "Sheets", "Sheets")
        c.connect(geometry, solver, "Geometry", "Geometry")
        run = c.toggle(f"run{n}", toggle, False, 600, y + 115, "Run")
        c.connect(run, solver, "Run")
        ids = c.panel(f"ids{n}", panel, "", 980, y + 20, 160, 300, "Sheet Id")
        c.wire(c.body(ids), c.value(next(p for p in c.ports(solver, "param_output") if c.value(p, "Name") == "Sheet Id"), "InstanceGuid"))
        c.group(group, f"{n + 1}. OpenNest2, {name}", [solver, run, ids])

    solver = c.add(one.find("OpenNest1"), "one", 340, 560)
    add_input(c, solver, "Run", 10, "Input Order", texts["one"]["Input Order"])
    for p in c.ports(solver, "param_input")[:2]:
        c.set(p, "Access", "gh_int32", 2)
    c.connect(sheet, solver, "Sheets")
    surfaces = c.add(Definition("geometry_srf/rotation_per_part.ghx").find("Boundary Surfaces"), "surfaces", 190, 580)   # OpenNest1 takes holes only from surfaces
    c.connect(parts, surfaces, "Edges")
    c.connect(surfaces, solver, "Geo", "Surfaces")
    c.store(solver, "Spacing", 4.0)
    run, order = c.toggle("run_one", toggle, False, 170, 731, "Run"), c.toggle("order_one", toggle, True, 170, 761, "Input Order")
    c.connect(run, solver, "Run")
    c.connect(order, solver, "Input Order")
    c.group(group, "3. OpenNest1, Input Order on", [surfaces, solver, run, order])
    c.panel("note", panel, "Keep Order: the parts leave Geometry in your order, so branch 0 of the outputs is part 1.\n"
            "Input Order: the solver places the parts one after another in your order.\n"
            "Later parts may still fill gaps on earlier sheets.\n"
            "Set one Run toggle to True at a time and compare.", 30, -110, 520, 90, "Read me")
    c.save("opennest2/order_of_parts.ghx")


# ---- fixed_order.ghx -----------------------------------------------------------------------------
def widest(rings):
    """Middle and radius of the largest circle in a part, on a grid that gets finer: the place for its number."""
    def inside(x, y):
        hit, near = False, 1e9
        for r in rings:
            for (x1, y1), (x2, y2) in zip(r, r[1:] + r[:1]):
                if (y1 > y) != (y2 > y) and x < (x2 - x1) * (y - y1) / (y2 - y1) + x1:
                    hit = not hit
                t = max(0, min(1, ((x - x1) * (x2 - x1) + (y - y1) * (y2 - y1)) / ((x2 - x1) ** 2 + (y2 - y1) ** 2)))
                near = min(near, math.hypot(x1 + t * (x2 - x1) - x, y1 + t * (y2 - y1) - y))
        return near if hit else -near
    xs, ys = [p[0] for p in rings[0]], [p[1] for p in rings[0]]
    cx, cy, w, h, best = (min(xs) + max(xs)) / 2, (min(ys) + max(ys)) / 2, max(xs) - min(xs), max(ys) - min(ys), None
    for _ in range(5):
        best = max((round(inside(cx + w * i / 24, cy + h * j / 24), 6), -abs(i) - abs(j), cx + w * i / 24, cy + h * j / 24) for i in range(-12, 13) for j in range(-12, 13))
        cx, cy, w, h = best[2], best[3], w / 8, h / 8
    return round(cx, 1), round(cy, 1), round(best[0], 1)


def fixed_order():
    sys.path.insert(0, os.path.join(ROOT, "tools", "players"))
    import order_job as job
    d, two = Definition("geometry_srf/rotation_per_part.ghx"), Definition("opennest2/opennest2.ghx")
    c = Canvas("fixed_order", d)
    curve, toggle, panel, group = (d.find(n) for n in ("Curve", "Boolean Toggle", "Panel", "Group"))
    outlines, numbers, x, y, high = [], [], 0, -100, 0
    for k, part in enumerate(job.PARTS):                    # drawn in rows below the sheet, number 1 first
        w, h = max(p[0] for p in part[0]), max(p[1] for p in part[0])
        if x + w > 3600:
            x, y, high = 0, y - high - 80, 0
        (cx, cy, r), text = widest(part), str(k + 1)
        s = min(1.6, 1.5 * r / (42 * len(text) + 8 * (len(text) == 1)))      # as large as it fits
        digits = [[(cx + s * (42 * (n - len(text) / 2) + u), cy + s * (v - 25)) for u, v in ((a, b), (e, b), (e, f), (a, f))]
                  for n, digit in enumerate(text) for a, b, e, f in (SEGMENTS[q] for q in DIGITS[digit] if q != "_")]
        outlines.append([[(u + x, v + y - h) for u, v in ring] for ring in part])
        numbers.append([[(u + x, v + y - h) for u, v in ring] for ring in digits])
        x, high = x + w + 60, max(high, h)

    sheet = c.curves("sheet", curve, [rect_points(*job.SHEET)], 30, 60, f"Sheet {job.SHEET[0]} x {job.SHEET[1]}")
    parts = c.curve_tree("parts", curve, outlines, 30, 242, f"Parts 1-{len(job.PARTS)}")
    texts = c.curve_tree("numbers", curve, numbers, 30, 362, "Numbers")
    sheets = c.add(d.find("Sheets"), "sheets", 340, 40)
    c.connect(sheet, sheets, "Polylines")
    for name, value in (("Gap", job.GAP), ("Copies", job.SHEETS), ("Offset", job.OFFSET)):
        c.store(sheets, name, float(value))
    geometry = c.add(two.find("Geometry"), "geometry", 340, 240)
    c.connect(parts, geometry, "Outlines")
    c.connect(texts, geometry, "Attributes")                # one branch per part in both, so every number stays on its part
    c.store(geometry, "Offset", float(job.OFFSET))
    c.store(geometry, "Rotations", job.ROTATIONS)           # exactly 0, 90, 180 and 270 degrees
    c.group(group, "One branch per part, part 1 first", [parts, texts, geometry])
    for n, (name, order) in enumerate((("Input Order on: as given", 1), ("Input Order off: free", 0))):
        y = 40 + 420 * n
        solver = c.add(d.find("OpenNest2"), f"solver{n}", 760, y, "OpenNest2")
        c.option(solver, num_of_rotations=job.ROTATIONS, seed=job.SEED, all_rotations=1, element_holes=1, batch=1, input_order=order)
        c.store(solver, "Iterations", job.ITERATIONS)
        c.connect(sheets, solver, "Sheets", "Sheets")
        c.connect(geometry, solver, "Geometry", "Geometry")
        run = c.toggle(f"run{n}", toggle, False, 600, y + 115, "Run")
        c.connect(run, solver, "Run")
        ids = c.panel(f"ids{n}", panel, "", 980, y + 20, 160, 300, "Sheet Id")
        c.wire(c.body(ids), c.value(next(p for p in c.ports(solver, "param_output") if c.value(p, "Name") == "Sheet Id"), "InstanceGuid"))
        c.group(group, f"{n + 1}. {name}", [solver, run, ids])
    c.panel("note", panel, "Input Order (last option of OpenNest2) places the parts one after another: 1, 2, 3 ...\n"
            "A later part may still fill a gap on an earlier sheet.\n"
            "Branch 0 of the outputs is part 1, because the parts are a data tree with one branch per part.\n"
            "Set one Run toggle to True and compare.", 30, -140, 640, 122, "Read me")
    c.save("fixed_order/fixed_order.ghx")


# ---- cut_lines.ghx -------------------------------------------------------------------------------
CUT_LINES = "9f26532c-7e2b-4ac3-aeba-b9715f810ca3"
DISC = [(60 + 60 * math.cos(math.pi * k / 30), 60 + 60 * math.sin(math.pi * k / 30)) for k in range(60)]
CUT_PARTS = (("Mixed parts", 4, [[[(0, 0), (300, 0), (300, 100), (100, 100), (100, 260), (0, 260)]], [rect_points(200, 160)],
                                 [[(0, 0), (200, 0), (100, 170)]], [rect_points(260, 220), rect_points(160, 120, 50, 50)],
                                 [rect_points(80, 60)], [DISC]]),
             ("Parts with long straight edges", 6, [[rect_points(300, 200)], [rect_points(200, 100)],
                                                    [[(0, 0), (240, 0), (0, 160)]], [[(0, 0), (300, 0), (240, 120), (60, 120)]]]))


def cut_lines():
    d, two = Definition("geometry_srf/rotation_per_part.ghx"), Definition("opennest2/opennest2.ghx")
    c = Canvas("cut_lines", d)
    curve, slider, toggle, panel, group = (d.find(n) for n in ("Curve", "Number Slider", "Boolean Toggle", "Panel", "Group"))
    into, out = source_texts(CUT_LINES)
    for n, (title, copies, parts) in enumerate(CUT_PARTS):
        y, rings, x = 160 + 460 * n, [], 0
        sheet = c.curves(f"sheet{n}", curve, [rect_points(1200, 800, 0, 1000 * n)], 30, y + 10, "Sheet 1200 x 800")
        sheets = c.add(d.find("Sheets"), f"sheets{n}", 340, y - 10)
        c.connect(sheet, sheets, "Polylines")
        c.store(sheets, "Gap", 100.0)
        c.store(sheets, "Copies", 3.0)
        c.store(sheets, "Offset", 0.0)
        for part in parts:                                  # drawn in a row below the sheets
            rings += [[(u + x, v - 400 - 400 * n) for u, v in ring] for ring in part]
            x += max(u for u, _ in part[0]) + 60
        outlines = c.curves(f"parts{n}", curve, rings, 30, y + 150, title)
        many = c.slider(f"copies{n}", slider, copies, 1, 10, 30, y + 190, "Copies")
        geometry = c.add(two.find("Geometry"), f"geometry{n}", 340, y + 130)
        c.connect(outlines, geometry, "Outlines")
        c.connect(many, geometry, "Copies")
        c.store(geometry, "Offset", 0.0)                    # zero distance: the parts touch
        solver = c.add(d.find("OpenNest2"), f"solver{n}", 620, y - 10, "OpenNest2")
        c.option(solver, num_of_rotations=4, seed=30, all_rotations=1, element_holes=1, batch=1)
        c.connect(sheets, solver, "Sheets", "Sheets")
        c.connect(geometry, solver, "Geometry", "Geometry")
        run = c.toggle(f"run{n}", toggle, False, 440, y + 310, "Run")
        c.connect(run, solver, "Run")
        port = lambda name: c.value(next(p for p in c.ports(solver, "param_output") if c.value(p, "Name") == name), "InstanceGuid")
        cut = component(f"cut{n}", CUT_LINES, "Cut Lines", "CutLines", "Turns nested parts that touch into cutting lines.", 900, y,
                        [("Borders", "Borders", into["Borders"], 2, None, port("Borders"), False),
                         ("Tolerance", "Tolerance", into["Tolerance"], 0, 0.0, None, False),
                         ("Sheets", "Sheets", into["Sheets"], 2, None, port("Sheets"), True)],
                        [(name, out[name], access) for name, access in (("Lines", 2), ("Length", 0), ("Saved", 0), ("Starts", 0), ("Shared", 1))])
        c.keep.append(cut)
        saved = c.panel(f"saved{n}", panel, "", 1130, y + 10, 260, 70, "Saved")
        c.wire(c.body(saved), guid(f"cut{n}", "out", 2))
        c.group(group, f"{n + 1}. {title}, Offset 0", [sheet, sheets, outlines, many, geometry, solver, run, cut, saved])
    c.panel("note", panel, "Geometry has Offset 0, so the parts touch.\n"
            "Cut Lines cuts every line that two parts share only once (orange in Rhino),\n"
            "and leaves out what lies on the edge of the sheet.\n"
            "Set Run to True.", 620, 0, 520, 105, "Read me")
    c.save("cut_lines/cut_lines.ghx")


if __name__ == "__main__":
    nest_options()
    order_of_parts()
    fixed_order()
    cut_lines()
