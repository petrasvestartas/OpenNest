#!/usr/bin/env python3
"""Writes one Grasshopper version into every example file (.ghx):  python tools/docs/ghx_version.py [--check]

Rhino 9 saves files as 1.0.0009. Rhino 8 then shows "IO generated 4 messages, would you like to see them?" when such a file is opened.
A file of 1.0.0008 opens without a message in Rhino 8 and in Rhino 9. Only this number changes, everything else stays as it is.
Run it after saving an example in Rhino 9. tools/check_docs.py checks it.
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VERSION = (1, 0, 8)  # Grasshopper of Rhino 8.4 and newer
ITEM = re.compile(
    rb'(<item name="plugin_version"[^>]*>\s*<Major>)(\d+)(</Major>\s*<Minor>)(\d+)(</Minor>\s*<Revision>)(\d+)(</Revision>)'
)


def version(data):
    """The version in the bytes of a .ghx file, None without one."""
    m = ITEM.search(data)

    return m and tuple(int(m.group(i)) for i in (2, 4, 6))


def stamp(data):
    """The same bytes with the agreed version."""
    return ITEM.sub(
        lambda m: b"".join(
            [m[1], b"%d" % VERSION[0], m[3], b"%d" % VERSION[1], m[5], b"%d" % VERSION[2], m[7]]
        ),
        data,
        count=1,
    )


def files():
    return sorted(
        os.path.join(d, f)
        for top in ("docs", "examples", "tools")
        for d, _, fs in os.walk(os.path.join(ROOT, top))
        for f in fs
        if f.endswith(".ghx")
    )


def read(path):
    with open(path, "rb") as f:
        return f.read()


def faults():
    """One line for every .ghx with another version."""
    return [
        f"{os.path.relpath(p, ROOT)}: Grasshopper version {v and '.'.join(map(str, v))}, run tools/docs/ghx_version.py"
        for p in files()
        if (v := version(read(p))) != VERSION
    ]


def main():
    if "--check" in sys.argv:
        found = faults()
        print("\n".join(found) or "all files have the same version")

        return bool(found)

    for path in files():
        data = read(path)

        if version(data) != VERSION and stamp(data) != data:
            with open(path, "wb") as f:
                f.write(stamp(data))

            print("changed", os.path.relpath(path, ROOT))

    return 0


if __name__ == "__main__":
    sys.exit(main())
