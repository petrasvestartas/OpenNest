#!/usr/bin/env python3
"""Pictures of the home page, from the stored Rhino results of the interactive examples:  python tools/gen_home_pictures.py

docs/assets/home/<name>.svg: black parts on a light sheet. The hero puts its parts down one after another, once; without
animation (reduced motion) it shows the finished sheet.
"""
import json, math, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "docs", "assets", "home")


def path(ring):
    return f"M{ring[0]} {ring[1]}" + "".join(f"l{ring[i]} {ring[i + 1]}" for i in range(2, len(ring), 2)) + "z"


def picture(example, layout=None, animate=False, crop=None, turn=False, sheet=0):
    """crop: width and height of the part of the sheet to show, from its lower left corner, as shares of the sheet width."""
    d = json.load(open(os.path.join(ROOT, "docs", "assets", "players", example + ".json")))
    s = d["solves"][0]; L = s["layouts"][layout or "-".join(str(c["d"]) for c in s["controls"])]
    i, sx, sy = L["sh"][sheet]; W, H = d["shapes"][i]["w"], d["shapes"][i]["h"]
    rows = [L["p"][k:k + 5] for k in range(0, len(L["p"]), 5)]
    rows = [r for r in rows if abs(r[1] - sx) < W / 2 and abs(r[2] - sy) < H / 2]
    order = sorted(rows, key=lambda r: -d["shapes"][r[0]]["w"] * d["shapes"][r[0]]["h"]) if animate else rows
    m = W * 0.004
    w, h = (H, W) if turn else (W, H)
    cw, ch = (crop[0] * W, crop[1] * W) if crop else (w, h)
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{-m:.0f} {h - ch - (0 if crop else m):.0f} {cw + (1 if crop and cw < w else 2) * m:.0f} {ch + (1 if crop else 2) * m:.0f}">']
    if animate:
        out.append("<style>@media (prefers-reduced-motion: no-preference){.p{opacity:0;animation:p .45s cubic-bezier(.2,.8,.2,1) forwards}"
                   f"@keyframes p{{from{{opacity:0;transform:translate({W * .12:.0f}px,0)}}to{{opacity:1;transform:none}}}}}}</style>")
    out.append(f'<rect width="{w}" height="{h}" fill="#f4f4f4" stroke="#9e9e9e" stroke-width="{W / 700:.0f}"/>')
    out.append(f'<g fill="#000" fill-rule="evenodd" stroke="#f4f4f4" stroke-width="{W / 900:.0f}" stroke-linejoin="round" transform="translate(0 {h}) scale(1 -1){f' translate({H} 0) rotate(90)' if turn else ''}">')
    for n, (k, x, y, a, *_) in enumerate(order):
        delay = f' class="p" style="animation-delay:{.2 + n * 3 / len(order):.2f}s"' if animate else ""
        out.append(f'<g transform="translate({x - sx + W / 2:g} {y - sy + H / 2:g}) rotate({math.degrees(a / 1e5):.3f})"><path{delay} d="{"".join(path(r) for r in d["shapes"][k]["r"])}"/></g>')
    return "\n".join(out) + "\n</g>\n</svg>\n"


PICTURES = {"hero": ("opennest_constructive", "0", True, (1, 0.27)), "opennest2": ("opennest2", None, False, (0.78, 0.65)),
            "opennest_collision": ("opennest_collision", None, False, (0.667, 0.556), True),
            "opennest_constructive": ("opennest_constructive", None, False, (0.6, 0.5))}

if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    for name, args in PICTURES.items():
        text = picture(*args); open(os.path.join(OUT, name + ".svg"), "w").write(text); print(name, len(text) // 1024, "KB")
