#!/usr/bin/env python3
"""Opens every solver page in headless Chrome and uses every figure: wide and 380 px, light and dark.

    pip install playwright mkdocs-material shapely
    python tools/web/test_figures.py --site <built site> [--shots folder] [--page opennest2] [--live]

Fails on console errors, a figure that does not start, controls that change nothing, a page wider than the screen, and with
--live on layouts in which parts overlap, come too close or leave the sheet.
"""

import argparse
import functools
import http.server
import sys
import threading
from pathlib import Path

from playwright.sync_api import sync_playwright

sys.path.insert(0, str(Path(__file__).parent))

PAGES = [
    "opennest2",
    "opennest1",
    "opennest_collision",
    "opennest_constructive",
    "opennest3d",
    "which_solver",
    "nest_options",
]
SIZES = {"wide": (1360, 900), "phone": (380, 800)}
A = argparse.ArgumentParser()
A.add_argument("--site", required=True)
A.add_argument("--shots")
A.add_argument("--page", action="append")
A.add_argument("--live", action="store_true")
A.add_argument("--chrome", default="/usr/bin/google-chrome")
A.add_argument("--quick", action="store_true", help="light and wide only")
args = A.parse_args()


class Quiet(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a):
        pass


server = http.server.ThreadingHTTPServer(
    ("127.0.0.1", 0), functools.partial(Quiet, directory=args.site)
)
threading.Thread(target=server.serve_forever, daemon=True).start()
root = f"http://127.0.0.1:{server.server_port}/"
bad, count = [], 0

RECORD = """() => { const nest = OpenNestLive.nest; window.runs = []; OpenNestLive.nest = job => { const r = nest(job); r.then(x => window.runs.push({job: JSON.parse(JSON.stringify(job)), result: x})); return r; }; }"""


def check(page, where, figure, name):
    """Uses the controls of one figure."""
    before = figure.locator(".sf-stage").inner_html()

    if name == "live":
        go = figure.locator(".sf-run")

        if not args.live:
            return

        figure.locator("input[aria-label=Iterations]").evaluate_all(
            "e => e.forEach(i => { i.value = i.max > 100 ? 750 : 4; i.dispatchEvent(new Event('input')); })"
        )
        figure.locator("input[aria-label=Seconds]").evaluate_all(
            "e => e.forEach(i => { i.value = 2; i.dispatchEvent(new Event('input')); })"
        )
        page.evaluate("window.runs.length = 0")
        go.click()
        page.wait_for_function(
            "f => f.querySelector('.sf-run').textContent === 'Run'",
            arg=figure.element_handle(),
            timeout=120000,
        )
        runs = page.evaluate("window.runs")
        from check import problems

        if not runs:
            bad.append(f"{where}: no result")

        for r in runs:
            job, res = r["job"], r["result"]
            job["options"].setdefault("spacing", 0)
            errors = problems(job, res)
            print(
                f"  {where} {res['solver']}: {res['placed']}/{res['requested']} on {res['sheets']}, {res['milliseconds']:.0f} ms {errors or 'valid'}"
            )

            if errors or res["placed"] < res["requested"]:
                bad.append(f"{where}: {errors or 'parts missing'}")

        return

    if name == "nofit":
        page.wait_for_timeout(50)
        said = set()
        g = figure.locator(".sf-drag")
        g.scroll_into_view_if_needed()
        dot = figure.locator(".sf-drag .sf-dot").bounding_box()
        _x, _y = dot["x"] + dot["width"] / 2, dot["y"] + dot["height"] / 2
        figure.locator(".sf-stage .sf-part").first.bounding_box()
        g.dispatch_event("focus")
        g.focus()

        for _ in range(6):
            page.keyboard.press("ArrowRight")

        said.add(figure.locator(".sf-say b").inner_text())

        for _ in range(4):
            page.keyboard.press("r")

        said.add(figure.locator(".sf-say b").inner_text())

        for _ in range(30):
            page.keyboard.press("ArrowRight")
            page.keyboard.press("ArrowDown")
            said.add(figure.locator(".sf-say b").inner_text())

        if len(said) < 2:
            bad.append(f"{where}: always says {said}")

    if name == "pack3d":
        figure.locator(".sf-run").click()
        page.wait_for_function(
            "f => /high/.test(f.querySelector('.sf-say').textContent)",
            arg=figure.element_handle(),
            timeout=60000,
        )
        print(f"  {where}: {figure.locator('.sf-say').inner_text()}")

        return

    if name == "settings":
        for c in (0, 4):
            figure.locator(".sf-col").nth(c).click()

        if figure.locator(".sf-stage").inner_html() == before:
            bad.append(f"{where}: the columns change nothing")

    for b in figure.locator(".sf-seg button[aria-pressed=false]").all()[:3]:
        b.click()

    for r in figure.locator("input[type=range]").all():
        r.evaluate("i => { i.value = (+i.min + +i.max) / 2; i.dispatchEvent(new Event('input')); }")

    if name == "spacing":
        figure.locator("input").evaluate(
            "i => { i.value = 14; i.dispatchEvent(new Event('input')); }"
        )

    if name == "voxels":
        figure.locator(".sf-run").click()
        figure.locator(".sf-run").click()

    if name == "circles":
        figure.locator(".sf-drag").focus()

        for _ in range(12):
            page.keyboard.press("ArrowLeft")

    play = figure.locator(".sf-play")

    if play.count():
        play.click()
        page.wait_for_timeout(1500)
        play.click()

    if figure.locator(".sf-stage").inner_html() == before:
        bad.append(f"{where}: the controls change nothing")


with sync_playwright() as p:
    browser = p.chromium.launch(
        executable_path=args.chrome, args=["--use-angle=swiftshader", "--enable-unsafe-swiftshader"]
    )

    for size, (w, h) in SIZES.items():
        for scheme in ("light", "dark"):
            if args.quick and (size, scheme) != ("wide", "light"):
                continue

            context = browser.new_context(
                viewport={"width": w, "height": h},
                color_scheme=scheme,
                has_touch=size == "phone",
                device_scale_factor=2 if size == "phone" else 1,
            )
            page = context.new_page()
            page.on(
                "console",
                lambda m: (
                    m.type == "error"
                    and "api.github" not in (m.location or {}).get("url", "")
                    and bad.append(f"{page.url} console: {m.text}")
                ),
            )
            page.on("pageerror", lambda e: bad.append(f"{page.url} error: {e}"))
            page.on(
                "request",
                lambda r: (
                    r.url.startswith(("http:", "https:"))
                    and not r.url.startswith(root)
                    and "fonts.g" not in r.url
                    and "api.github" not in r.url
                    and bad.append("request to " + r.url)
                ),
            )

            for name in args.page or PAGES:
                page.goto(root + "components/" + name + "/")

                if scheme == "dark":
                    page.evaluate("document.body.setAttribute('data-md-color-scheme', 'slate')")

                figures = page.locator(".sf[data-sf]")

                for i in range(figures.count()):
                    f = figures.nth(i)
                    kind = f.get_attribute("data-sf")
                    where = f"{name}/{size}/{scheme}/{kind}"
                    f.scroll_into_view_if_needed()

                    try:
                        page.wait_for_function(
                            "f => f.classList.contains('sf-ready')",
                            arg=f.element_handle(),
                            timeout=10000,
                        )
                    except Exception:
                        bad.append(f"{where}: did not start: {f.locator('.sf-say').inner_text()}")
                        continue

                    if not page.evaluate("!!window.runs"):
                        page.evaluate(RECORD)

                    page.wait_for_timeout(100)
                    count += 1

                    if args.shots:
                        Path(args.shots).mkdir(parents=True, exist_ok=True)
                        f.screenshot(path=f"{args.shots}/{name}_{i}_{kind}_{size}_{scheme}_a.png")

                    try:
                        check(page, where, f, kind)
                    except Exception as e:
                        bad.append(f"{where}: {str(e).splitlines()[0]}")

                    if args.shots:
                        f.screenshot(path=f"{args.shots}/{name}_{i}_{kind}_{size}_{scheme}_b.png")

                over = page.evaluate(
                    "Math.max(0, ...[...document.querySelectorAll('.sf, .sf *')].map(e => e.getBoundingClientRect().right)) - innerWidth"
                )

                if over > 1:
                    bad.append(f"{name}/{size}: a figure is {over:.0f} px too wide")

            context.close()

    browser.close()

print(f"{count} figures used, {len(bad)} problems")
print("\n".join(dict.fromkeys(bad)))
sys.exit(bool(bad))
