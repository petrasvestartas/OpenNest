"""Draws docs/components/img/fixed_order/off_loose_strict.svg: the same numbered parts nested with Input Order
Off, Loose and Strict. The layouts come from the engine, with the settings of OpenNest2.

    python tools/docs/gen_order_picture.py NFP_LIB
"""

import ctypes as C
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "src/cpp/nfp/tests"))
from strict_order_test import solve  # noqa: E402

W, H = 1000, 570
SIZES = [
    (560, 130),
    (340, 260),
    (480, 300),
    (560, 400),
    (300, 240),
    (100, 90),
    (420, 170),
    (480, 300),
    (230, 160),
]
GAP, SPLIT = 46, 150  # between the sheets and between the three columns
HEAD = 90


def box(w, h):
    return [(0, 0), (w, 0), (w, h), (0, h)]


def main():
    lib = C.CDLL(str(Path(sys.argv[1]).resolve()))
    lib.nfp_nest_ex.restype = C.c_int
    parts = [{"outer": box(w, h), "qty": 1} for w, h in SIZES]
    # spacing 4: half of it on the parts and half on the sheet, as the components do
    grown = [{"outer": [(x - 2, y - 2) for x, y in box(w + 4, h + 4)], "qty": 1} for w, h in SIZES]
    layouts = []

    for order, name in enumerate(("Off", "Loose", "Strict")):
        tidy = {} if order else {"tidy": 1, "blocks": 1}
        r = solve(
            lib, grown, [{"outer": box(W - 4, H - 4)}] * 6, order, tidy, generations=10, seed=30
        )
        assert -1 not in r["sheet"], name
        layouts.append((name, r))
        print(name, "sheet of every part:", [s + 1 for s in r["sheet"]])

    strict = layouts[2][1]["sheet"]
    assert strict == sorted(strict)

    rows = max(max(r["sheet"]) for _, r in layouts) + 1
    width, height = 3 * W + 2 * SPLIT, HEAD + rows * (H + GAP) - GAP
    out = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="-4 0 {width + 8} {height + 4}" font-family="Arial, Helvetica, sans-serif" text-anchor="middle">',
        "<title>The same nine parts with Input Order Off, Loose and Strict</title>",
    ]

    for k, (name, r) in enumerate(layouts):
        left = k * (W + SPLIT)
        out.append(f'<text x="{left + W / 2:g}" y="56" font-size="58" fill="#777">{name}</text>')

        for s in sorted(set(r["sheet"])):
            out.append(
                f'<rect x="{left}" y="{HEAD + s * (H + GAP)}" width="{W}" height="{H}" fill="#f4f4f4" stroke="#bbb" stroke-width="3"/>'
            )

        for i, (part, (tx, ty, angle), s) in enumerate(zip(parts, r["at"], r["sheet"])):
            c, n = math.cos(math.radians(angle)), math.sin(math.radians(angle))
            at = [
                (left + 2 + c * x - n * y + tx, HEAD + s * (H + GAP) + H - 2 - (n * x + c * y + ty))
                for x, y in part["outer"]
            ]
            x, y = (sum(p[j] for p in at) / 4 for j in (0, 1))
            size = min(110, 0.75 * min(SIZES[i]))
            out.append(f'<path d="M{" L".join(f"{a:.1f} {b:.1f}" for a, b in at)}Z" fill="#000"/>')
            out.append(
                f'<text x="{x:.1f}" y="{y + 0.36 * size:.1f}" font-size="{size:.0f}" fill="#fff">{i + 1}</text>'
            )

    target = ROOT / "docs/components/img/fixed_order/off_loose_strict.svg"
    target.write_text("\n".join(out + ["</svg>", ""]), encoding="utf-8")


main()
