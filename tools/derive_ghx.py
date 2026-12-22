#!/usr/bin/env python3
"""Derive the example files for components that have none yet, from existing Grasshopper 1 examples.

    python tools/derive_ghx.py

  files/nest_options/nest_options_untested.ghx                    <- opennest2.ghx + a NestOptions component
  files/opennest_constructive/opennest_constructive_untested.ghx  <- opennestcollision.ghx, solver swapped
  files/geometry_srf/rotation_groups_untested.ghx                 <- opennest2.ghx, sheet_surface.ghx, merge.ghx

Component ids, inputs and defaults follow the C# source. The files are written by this script, not saved by
Grasshopper: until somebody opens, solves and re-saves them they stay marked as untested (file name + pages).
"""
import base64
import copy
import os
import struct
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
        [opt("Solver", -1, "-1 = Auto (follow the wired solver); 0 = OpenNest2; 1 = OpenNestCollision."),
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
    d.save("nest_options/nest_options_untested.ghx")


def constructive():
    d = Definition("opennest_collision/opennestcollision.ghx")
    old = d.find("OpenNestCollision")
    iterations = d.value(d.param(old, "param_input", "Iterations"), "Source")
    toggle = d.value(d.param(old, "param_input", "Run"), "Source")
    for o in list(d.list):      # drop the old solver and the slider that only fed its Iterations input
        if o is old or any(i.get("name") == "InstanceGuid" and i.text == iterations for i in o.iter("item")):
            d.list.remove(o)
    d.list.append(component(
        "constructive", "7b25f695-9c08-4f48-8b9c-872a720628d1", "OpenNest Constructive", "Constructive",
        "Constructive search on identical rectangular sheets. Run starts on a rising edge.", 540, 56,
        [("Sheets", "Sheets", "Prepared OpenNest Sheets.", 0, None, d.output("Sheets", "Sheets"), False),
         ("Geometry", "Geometry", "Prepared OpenNest Geometry.", 0, None, d.output("Geometry", "Geometry"), False),
         ("Seconds", "Seconds", "Deadline in seconds.", 0, 30.0, None, False),
         ("Angles", "Angles", "Allowed orientations in degrees. Empty = 0, 45, ... 315.", 1, None, None, True),
         ("Mirror", "Mirror", "Allow mirrored parts.", 0, False, None, False),
         ("Max Sheets", "Max", "Maximum number of sheets to use.", 0, 5, None, False),
         ("Run", "Run", "False -> true starts.", 0, False, toggle, False)],
        [("Sheets", "Sheet outlines used by the solver.", 1), ("Borders", "Placed part borders.", 2),
         ("Geometry", "Placed geometry.", 2), ("Transforms", "Transform per part and copy.", 2),
         ("Sheet Id", "Sheet per part and copy; -1 = not placed.", 2), ("Status", "Completion and counts.", 0)]))
    d.save("opennest_constructive/opennest_constructive_untested.ghx")


# ---- two groups of parts with different rotation limits ------------------------------------------
# made-up outlines (also used by gen_figures.py): group A may only turn in quarter turns, group B is free
GROUP_A = [[(0, 25), (140, 0), (120, 60), (15, 78)], [(180, 0), (290, 30), (270, 85), (195, 65)]]
GROUP_B = [[(0, 0), (110, 0), (35, 85)], [(150, 0), (230, 25), (240, 80), (165, 95)]]
GROUP_COPIES, GROUP_LIMIT, GROUP_SOLVER_ROTATIONS, GROUP_SHEET = 7, 4, 36, (600, 400)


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


def rotation_groups():
    d = Definition("opennest2/opennest2.ghx")
    next(i for i in d.tree.getroot().iter("item") if i.get("name") == "DocumentID").text = guid("rotation_groups", "document")
    surfaces, merging = Definition("sheets_surfaces/sheet_surface.ghx"), Definition("merge/merge.ghx")
    solver, sheets = d.find("OpenNest2"), d.find("Sheets")
    body = lambda o: next(c for c in o.iter("chunk") if c.get("name") == "Container")
    ident = lambda o: d.value(body(o), "InstanceGuid")
    by_id = {ident(o): o for o in d.list if d.value(o, "Name") not in ("Group",)}
    source = lambda o, name: by_id[d.value(d.param(o, "param_input", name), "Source")]
    sheet_curve, slider, toggle = source(sheets, "Polylines"), source(sheets, "Copies"), source(solver, "Run")
    panel, curve = d.find("Panel"), sheet_curve
    keep = [o for o in d.list if d.value(o, "Name") in ("Scribble", "Sketch")] + [sheet_curve, slider, toggle, sheets, solver]

    def place(obj, x, y, height=None):
        """Move an object with all its parameters so that its corner is at x, y."""
        first = next(i for i in obj.iter("item") if i.get("name") == "Bounds")
        dx, dy = x - float(first.find("X").text), y - float(first.find("Y").text)
        if height:
            first.find("H").text = str(height)
        for i in obj.iter("item"):
            if i.get("name") in ("Bounds", "Pivot"):
                for axis, delta in (("X", dx), ("Y", dy)):
                    i.find(axis).text = f"{float(i.find(axis).text) + delta:g}"
        return obj

    def clone(obj, key, x, y, height=None):
        new = copy.deepcopy(obj)
        for n, i in enumerate(i for i in new.iter("item") if i.get("name") == "InstanceGuid"):
            i.text = guid("rotation_groups", key, n)
        for p in [c for c in new.iter("chunk") if c.get("name") in ("param_input", "InputParam", "Container")]:
            wire(p, None)
        keep.append(place(new, x, y, height))
        return new

    def wire(param, src):
        items = param.find("items")
        count = next((i for i in items if i.get("name") == "SourceCount"), None)
        if count is None:
            return
        for i in [i for i in items if i.get("name") == "Source"]:
            items.remove(i)
        if src:
            items.insert(list(items).index(count), item("Source", "gh_guid", src, index="0"))
        count.text = "1" if src else "0"
        items.set("count", str(len(items)))

    def connect(src, output, dst, name, nth=0):
        out = d.value(d.param(src, "param_output", output), "InstanceGuid") if output else ident(src)
        kinds = [c for c in dst.iter("chunk") if c.get("name") in ("param_input", "InputParam") and d.value(c, "Name") == name]
        wire(kinds[nth], out)

    def store(param_obj, outlines):
        branch = next(c for c in param_obj.iter("chunk") if c.get("name") == "Branch")
        leaves = branch.find("chunks")
        template = copy.deepcopy(leaves[0])
        for leaf in list(leaves):
            leaves.remove(leaf)
        for n, ring in enumerate(outlines):
            leaf = copy.deepcopy(template)
            leaf.set("index", str(n))
            set_curve(leaf, ring)
            leaves.append(leaf)
        leaves.set("count", str(len(outlines)))
        next(i for i in branch.findall("./items/item") if i.get("name") == "Count").text = str(len(outlines))

    def text_panel(key, value, x, y):
        p = clone(panel, key, x, y, 40)
        next(i for i in p.iter("item") if i.get("name") == "UserText").text = str(value)
        next(i for i in p.iter("item") if i.get("name") == "Bounds").find("W").text = "60"
        return p

    w, h = GROUP_SHEET
    store(sheet_curve, [[(0, 500), (w, 500), (w, 500 + h), (0, 500 + h)]])
    place(sheet_curve, 60, 40), place(slider, 60, 100), place(sheets, 330, 40)
    merge = clone(merging.find("Merge"), "merge", 540, 330)
    for n, (group, outlines) in enumerate((("A", GROUP_A), ("B", GROUP_B))):
        y = 200 + 190 * n
        parts = clone(curve, "curve" + group, 60, y)
        next(i for i in body(parts).findall("./items/item") if i.get("name") == "NickName").text = "Group " + group
        first = next(i for i in parts.iter("item") if i.get("name") == "Bounds")
        first.find("W").text = "60"
        store(parts, [[(x, yy - 250 * n) for x, yy in ring] for ring in outlines])
        boundary = clone(surfaces.find("Boundary Surfaces"), "boundary" + group, 170, y - 25)
        geometry = clone(surfaces.find("Geometry (Surfaces)"), "geometry" + group, 330, y - 10)
        connect(parts, None, boundary, "Edges")
        connect(boundary, "Surfaces", geometry, "Surfaces")
        connect(text_panel("copies" + group, GROUP_COPIES, 170, y + 62), None, geometry, "Copies")
        if group == "A":
            connect(text_panel("rotations", GROUP_LIMIT, 250, y + 100), None, geometry, "Rotations")
        connect(geometry, "Geometry", merge, "Geometry", n)
    connect(merge, "Geometry", solver, "Geometry")
    place(solver, 680, 200), place(toggle, 540, 430)
    next(i for i in solver.iter("item") if i.get("name") == "opt_num_of_rotations").text = str(GROUP_SOLVER_ROTATIONS)
    next(i for i in toggle.iter("item") if i.get("name") == "ToggleValue").text = "false"
    for o in list(d.list):
        d.list.remove(o)
    d.list.extend(keep)
    d.save("geometry_srf/rotation_groups_untested.ghx")


if __name__ == "__main__":
    nest_options()
    constructive()
    rotation_groups()
