"""Reads and writes the document inside a Grasshopper 2 file (.ghz: a zip with version, Document.root, Requirements.root) without Rhino.

A document is a tree of chunks; a chunk has a name, an index, items (name, index, type, value) and chunks. What is not changed is
written back byte for byte.
"""

import struct
import uuid
import zipfile

SIZE = {
    0x1: 1,
    0x2: 1,
    0x4: 4,
    0x10: 1,
    0x20: 2,
    0x40: 8,
    0x80: 16,
    0x100: 4,
    0x200: 4,
    0x400: 8,
    0x500: 4,
    0x800: 16,
}
TEXT = 0x4000  # a negative type is a list


class Chunk:
    def __init__(self, name, index, flag):
        self.name, self.index, self.flag, self.items, self.chunks = name, index, flag, [], []

    def get(self, name, index=-1):
        return next((i[3] for i in self.items if i[0] == name and i[1] == index), None)

    def set(self, name, value, index=-1):
        next(i for i in self.items if i[0] == name and i[1] == index)[3] = value

    def all(self, name):
        return [c for c in self.chunks if c.name == name]

    def one(self, name):
        return next((c for c in self.chunks if c.name == name), None)


def parse(data):
    p = 0

    def number():
        nonlocal p
        p += 4

        return struct.unpack_from("<i", data, p - 4)[0]

    def text():
        nonlocal p
        n = shift = 0

        while True:
            c = data[p]
            p += 1
            n |= (c & 127) << shift
            shift += 7

            if c < 128:
                break

        p += n

        return data[p - n : p].decode()

    def raw(n):
        nonlocal p
        p += n

        return data[p - n : p]

    def chunk():
        nonlocal p
        assert data[p] == 2, f"no chunk at {p}"
        p += 1
        c = Chunk(text(), number(), None)
        c.flag = raw(1)
        items, chunks = number(), number()

        for _ in range(items):
            name, index, kind = text(), number(), number()

            if kind == TEXT:
                value = text()
            elif kind == -TEXT:
                value = [text() for _ in range(number())]
            elif kind > 0:
                value = raw(SIZE[kind])
            else:
                value = raw(number() * SIZE[-kind])

            c.items.append([name, index, kind, value])

        c.chunks = [chunk() for _ in range(chunks)]

        return c

    root = chunk()
    assert p == len(data), "rest after the document"

    return root


def build(root):
    out = bytearray()

    def number(v):
        out.extend(struct.pack("<i", v))

    def text(v):
        v = v.encode()
        n = len(v)

        while n > 127:
            out.append(n & 127 | 128)
            n >>= 7

        out.append(n)
        out.extend(v)

    def chunk(c):
        out.append(2)
        text(c.name)
        number(c.index)
        out.extend(c.flag)
        number(len(c.items))
        number(len(c.chunks))

        for name, index, kind, value in c.items:
            text(name)
            number(index)
            number(kind)

            if kind == TEXT:
                text(value)
            elif kind == -TEXT:
                number(len(value))

                for v in value:
                    text(v)
            else:
                if kind < 0:
                    number(len(value) // SIZE[-kind])

                out.extend(value)

        for k in c.chunks:
            chunk(k)

    chunk(root)

    return bytes(out)


def load(path):
    with zipfile.ZipFile(path) as z:
        return parse(z.read("Document.root"))


def save(path, root):
    """Puts the document into the file at path; the other parts of the file stay."""

    with zipfile.ZipFile(path) as z:
        parts = [(i, z.read(i.filename)) for i in z.infolist()]

    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for info, data in parts:
            z.writestr(info, build(root) if info.filename == "Document.root" else data)


def floats(value):
    return list(struct.unpack(f"<{len(value) // 4}f", value))


def ids(value):
    return [str(uuid.UUID(bytes_le=value[k : k + 16])) for k in range(0, len(value), 16)]


def objects(root):
    """[(type name, blob, object)] of a document"""
    return [
        (b.get("name").split(".")[-1], b, b.one("obj")) for b in root.one("Objects").all("blob")
    ]


def custom(chunk, key):
    """Place of a custom value in its chunk: (CustomValues, index)"""
    c = chunk.one("CustomValues")

    for i in c.items if c else []:
        if i[0] == "Key" and i[3] == key:
            return c, i[1]

    return None


def ports(obj, side):
    p = obj.one("Parameters")
    return [i for g in p.all(side) for i in g.all("i")] if p else []
