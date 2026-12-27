"""Clicks through every interactive example of the built site in Chrome: every step, every wire by drag, every Run, every value.

python tools/docs/test_players.py <site folder> [name ...]
"""

import functools
import glob
import http.server
import json
import os
import re
import sys
import threading

from playwright.sync_api import sync_playwright

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SITE = os.path.abspath(sys.argv[1])
os.chdir(ROOT)
H = type(
    "Q",
    (http.server.SimpleHTTPRequestHandler,),
    {
        "log_message": lambda *a: None,
        "extensions_map": {
            **http.server.SimpleHTTPRequestHandler.extensions_map,
            ".wasm": "application/wasm",
        },
    },
)
s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(H, directory=SITE))
threading.Thread(target=s.serve_forever, daemon=True).start()
B = f"http://127.0.0.1:{s.server_port}/components/"
sys.path[:0] = ["tools/docs/players", "tools/docs"]
import check_players  # noqa: E402
import ghx  # noqa: E402

bad_pins = check_players.main()  # components as in the present source
names = sys.argv[2:] or sorted(
    os.path.basename(f)[7:-5] for f in glob.glob("docs/_figures/player_*.html")
)
todo = [
    (n, v)
    for n in names
    for v in ((1, 2) if os.path.exists(f"docs/assets/players/{n}_gh2.json") else (1,))
]  # Grasshopper 1 and 2
page = {}

for f in glob.glob("docs/components/*.md"):
    for n in re.findall(r"player_(\w+)\.html", open(f).read()):
        page[n] = os.path.basename(f)[:-3]

solver = {
    "opennest1": "opennest1",
    "opennest2": "opennest2",
    "opennest_collision": "opennest_collision",
    "opennest_constructive": "opennest_constructive",
    "opennest3d": "opennest3d",
    "nest_options": "nest_options",
}
tot = dict(steps=0, drags=0, runs=0, choices=0, players=0)
bad = []

with sync_playwright() as p:
    b = p.chromium.launch(channel="chrome")

    for mode, w, h, touch, dark in (
        ("desktop light", 1440, 1000, 0, 0),
        ("desktop dark", 1440, 1000, 0, 1),
        ("phone light", 380, 800, 1, 0),
        ("phone dark", 380, 800, 1, 1),
    ):
        c = b.new_context(
            viewport={"width": w, "height": h},
            has_touch=bool(touch),
            is_mobile=bool(touch),
            reduced_motion="reduce",
            color_scheme="dark" if dark else "light",
        )

        for n, version in todo:
            pg = c.new_page()
            msgs = []
            pg.on(
                "console",
                lambda m: (
                    msgs.append(m.text + " " + (m.location or {}).get("url", ""))
                    if m.type in ("error", "warning")
                    and not re.search("GPU stall|GL Driver Message", m.text)
                    else None
                ),
            )
            pg.on("pageerror", lambda e: msgs.append("ERR " + str(e)))
            pg.route(
                "**/api.github.com/**",
                lambda r: r.fulfill(body="{}", content_type="application/json"),
            )
            d = page.get(n) or solver[n]
            u = B + d + "/"

            if n not in page:
                pg.route(
                    u,
                    lambda r, _q, d=d, n=n: r.fulfill(
                        body=re.sub(
                            r"(</h1>)",
                            lambda m: m[1] + open(f"docs/_figures/player_{n}.html").read(),
                            open(f"{SITE}/components/{d}/index.html").read(),
                            count=1,
                        ),
                        content_type="text/html",
                    ),
                )

            if dark:
                pg.add_init_script(
                    "try{localStorage.setItem('/.__palette',JSON.stringify({index:1,color:{scheme:'slate',primary:'black',accent:'pink'}}))}catch(e){}"
                )

            pg.add_init_script(
                f"try{{localStorage.setItem('opennest-grasshopper','{version}')}}catch(e){{}}"
            )
            pg.goto(u, wait_until="domcontentloaded")
            R = pg.locator(f'.gh-player[data-player^="{n}.json"]')
            R.scroll_into_view_if_needed()
            pg.wait_for_selector(f'.gh-player[data-player^="{n}.json"][data-on=yes]', timeout=20000)
            pg.evaluate("document.fonts.ready.then(()=>1)")  # the web font moves the page once
            P = f"document.querySelector('.gh-player[data-player^=\"{n}.json\"]').player"

            def E(s, *a):
                return pg.evaluate(s.replace("@", P), *a)

            def err(t):
                bad.append(f"{mode} {n} Grasshopper {version}: {t}")
                print("BAD", bad[-1], flush=True)

            if (
                dark
                and pg.evaluate("document.body.getAttribute('data-md-color-scheme')") != "slate"
            ):
                err("not dark")

            if E("()=>@.data.gh??1") != version:
                err("wrong version of Grasshopper")

            if (
                version == 2 and mode == "desktop light"
            ):  # the switch: there and back, the values stay
                q = E(
                    "()=>{const c=@.controls[0];return c?[c.id,String(c.v[(c.d+1)%c.v.length])]:null}"
                )

                if q:
                    R.locator(f'button[data-c="{q[0]}"][data-v="{q[1]}"]').click()

                for v in (1, 2):
                    R.locator(f'.ghp-ver [data-v="{v}"]').click()
                    pg.wait_for_function(f"({P}.data.gh??1)==={v}")

                    if q and str(E("c=>@.set[c]", q[0])).lower() != q[1].lower():
                        err("value lost by the switch")

                    if pg.evaluate("localStorage.getItem('opennest-grasshopper')") != str(v):
                        err("version not remembered")

                x = E(
                    "()=>{const p=@;return p.data.nodes.filter(n=>n.k==='comp').flatMap(n=>[...n.in,...n.out].filter(q=>q.y<n.b[1]||q.y>n.b[1]+n.b[3]).map(q=>n.nm+' '+q.n))}"
                )

                if x:
                    err(f"pins beside their component {x}")

            if mode == "desktop light" and version == 1:  # every wire of the file
                data = json.load(open(f"docs/assets/players/{n}.json"))
                N, W = ghx.read("docs/components/files/" + data["file"].split("files/")[-1])
                have = {x["id"] for x in data["nodes"]}
                W2 = {tuple(x) for x in W}
                mine = {tuple(x[:4]) for x in data["wires"]}
                lost = [x for x in W2 - mine if x[0] in have and x[2] in have]
                skipped = [x for x in W2 - mine if x not in lost]

                if lost:
                    err(f"wires missing {lost}")

                if skipped:
                    print("note", n, "wires of left out objects", skipped)

                st = [x for q in data["steps"] for x in q["w"]]

                if sorted(st) != list(range(len(data["wires"]))):
                    err(
                        f"wires not in steps exactly once {sorted(set(range(len(data['wires']))) - set(st))}"
                    )

            cd = c.new_cdp_session(pg) if touch else None

            # first view: the whole definition with its result, inside the canvas; every nest of the
            # file has one
            for j in range(E("()=>@.parts().length")):
                if j:
                    R.locator(f'.ghp-part [data-j="{j}"]').click()
                    pg.wait_for_timeout(40)

                v = E(
                    "j=>{const p=@,S=p.scope(j),W=p.data.wires.every((w,i)=>!(S.has(w[0])&&S.has(w[2]))||p.wires.has(i)),b=p.all(),c=p.cam;return {whole:p.whole&&p.partNo()===j,nodes:[...S].every(n=>p.placed.has(n)),wires:W,run:p.run.size,out:p.toRun().length+p.pending().length,k:+c.k.toFixed(2),fills:Math.max((b[2]-b[0])*c.k/p.canvas.clientWidth,(b[3]-b[1])*c.k/p.canvas.clientHeight,c.k/1.6),inside:b[0]*c.k+c.x>=0&&b[1]*c.k+c.y>=0&&b[2]*c.k+c.x<=p.canvas.clientWidth+1&&b[3]*c.k+c.y<=p.canvas.clientHeight+1,grips:p.over.children.length}}",
                    j,
                )

                if not (
                    v["whole"]
                    and v["nodes"]
                    and v["wires"]
                    and v["run"]
                    and not v["out"]
                    and v["inside"]
                    and v["fills"] > 0.75
                    and not v["grips"]
                ):
                    err(f"finished view {j}: {v}")

            E("()=>@.go(0)")
            steps = E("()=>@.data.steps.length")
            drags = runs = 0

            for i in range(steps):
                E("i=>{if(@.step!==i)@.go(i)}", i)
                pg.wait_for_timeout(60)

                for w_ in E("()=>@.step_().w"):
                    if E("w=>@.wires.has(w)", w_):
                        continue

                    R.locator(".ghp-canvas").evaluate("e=>e.scrollIntoView({block:'center'})")

                    def pins():
                        return E(
                            """w=>{const p=@,[a,ao]=p.data.wires[w],m=s=>{const b=p.over.querySelector(s).getBoundingClientRect();return [b.x+b.width/2,b.y+b.height/2]},r=p.canvas.getBoundingClientRect();return {box:[r.x,r.y,r.width,r.height],A:m(`[data-out="${a}-${ao}"]`),C:m(`[data-wire="${w}"]`)}}""",
                            w_,
                        )

                    q = pins()
                    A, C = q["A"], q["C"]

                    if touch:
                        cd.send(
                            "Input.dispatchTouchEvent",
                            {"type": "touchStart", "touchPoints": [{"x": A[0], "y": A[1]}]},
                        )

                        for t in range(1, 7):
                            cd.send(
                                "Input.dispatchTouchEvent",
                                {
                                    "type": "touchMove",
                                    "touchPoints": [
                                        {
                                            "x": A[0] + (C[0] - A[0]) * t / 6,
                                            "y": A[1] + (C[1] - A[1]) * t / 6,
                                        }
                                    ],
                                },
                            )

                        cd.send("Input.dispatchTouchEvent", {"type": "touchEnd", "touchPoints": []})
                    else:
                        pg.mouse.move(*A)
                        pg.mouse.down()

                        for t in range(1, 6):
                            C = pins()["C"]
                            pg.mouse.move(
                                A[0] + (C[0] - A[0]) * min(t, 4) / 4,
                                A[1] + (C[1] - A[1]) * min(t, 4) / 4,
                            )  # follows the pin, as a visitor does: the text above may still wrap anew

                        pg.mouse.up()

                    pg.wait_for_timeout(30)

                    if E("w=>@.wires.has(w)", w_):
                        drags += 1
                    else:
                        err(
                            f"step {i + 1} wire {w_} {E('w=>@.data.wires[w]', w_)} not connected, from {[round(v) for v in A]} to {[round(v) for v in C]} canvas {[round(v) for v in q['box']]}"
                        )
                        E("w=>{@.wires.add(w);@.refresh()}", w_)

                pg.wait_for_timeout(60)

                for r in E("()=>@.step_().run??[]"):
                    if E("r=>@.run.has(r)", r):
                        continue

                    R.locator(".ghp-canvas").evaluate("e=>e.scrollIntoView({block:'center'})")
                    q = E(
                        "r=>{const g=@.over.querySelector(`[data-key=r${r}]`);if(!g)return null;const b=g.getBoundingClientRect();return [b.x+b.width/2,b.y+b.height/2]}",
                        r,
                    )

                    if not q:
                        err(f"step {i + 1} no Run button")
                        continue

                    (pg.touchscreen.tap if touch else pg.mouse.click)(*q)

                    for _ in range(40):
                        if E("r=>@.run.has(r)", r):
                            break

                        pg.wait_for_timeout(50)

                    if E("r=>@.run.has(r)", r):
                        runs += 1
                    else:
                        err(f"step {i + 1} Run {r} not pressed at {[round(v) for v in q]}")
                        E("r=>{@.run.add(r);@.refresh()}", r)

                tot["steps"] += 1

            # values: every button once, the shown layout must be the stored one for it
            for q in E("()=>@.controls.flatMap(c=>c.v.map(v=>[c.id,String(v)]))"):
                E(
                    "c=>{const p=@,k=p.stepOf(p.data.solves.findIndex(s=>s.controls.some(x=>x.id===c))),j=p.parts().findLastIndex(a=>a<=k);if(p.partNo()!==j)p.full(j)}",
                    q[0],
                )
                R.locator(f'button[data-c="{q[0]}"][data-v="{q[1]}"]').click()
                pg.wait_for_timeout(25)
                tot["choices"] += 1

                if str(E("c=>@.set[c]", q[0])).lower() != q[1].lower():
                    err(f"value {q}")

                k = E(
                    "c=>{const p=@,s=p.data.solves.find(s=>s.controls.some(k=>k.id===c));return [!!s.layouts[s.controls.map(k=>k.v.indexOf(p.set[k.id])).join('-')||'x'],p.run.has(p.data.solves.indexOf(s))]}",
                    q[0],
                )

                if not all(k):
                    err(f"no layout for {q} {k}")

            o = R.evaluate(
                "e=>Math.round(e.getBoundingClientRect().right-document.documentElement.clientWidth)"
            )

            if o > 0:
                err(f"player {o} px too wide")

            f = R.locator("button:visible").evaluate_all(
                "l=>l.filter(b=>!b.textContent.trim()&&!b.getAttribute('aria-label')).length"
            )

            if f:
                err(f"{f} buttons without a name")

            f = R.locator(".ghp-bar").evaluate(
                "e=>{const l=[...e.querySelectorAll('button')].map(b=>b.getBoundingClientRect()).filter(r=>r.width);let n=0;l.forEach((a,i)=>l.slice(i+1).forEach(c=>{if(Math.min(a.right,c.right)-Math.max(a.x,c.x)>1&&Math.min(a.bottom,c.bottom)-Math.max(a.y,c.y)>1)n++}));return n}"
            )

            if f:
                err(f"{f} buttons on top of each other")

            if msgs:
                err(f"console {msgs[:2]}")

            tot["drags"] += drags
            tot["runs"] += runs
            tot["players"] += 1
            pg.close()

        print(mode, "finished", tot, flush=True)
        c.close()

    # page changes without reload (navigation.instant): the examples keep their style and work on
    # every page
    c = b.new_context(viewport={"width": 1440, "height": 1000}, reduced_motion="reduce")
    pg = c.new_page()
    msgs = []
    pg.on("pageerror", lambda e: msgs.append(str(e)))
    pg.route(
        "**/api.github.com/**", lambda r: r.fulfill(body="{}", content_type="application/json")
    )
    site = (
        re.search(r"^site_url: *(\S+)", open("mkdocs.yml").read(), re.M)[1].rstrip("/") + "/"
    )  # the theme only takes over links that the site map names
    pg.route(
        "**/sitemap.xml",
        lambda r: r.fulfill(
            body=open(f"{SITE}/sitemap.xml").read().replace(site, B[: -len("components/")]),
            content_type="application/xml",
        ),
    )
    tour = [
        d
        for d in dict.fromkeys(page[n] for n in sorted(page))
        if os.path.exists(f"{SITE}/components/{d}/index.html")
    ][:6]
    first = None
    pg.goto(B + tour[0] + "/", wait_until="load")
    pg.evaluate("window.samePage=1")
    pg.wait_for_timeout(1500)

    for d in tour + tour[:1]:
        if d != tour[0] or first:
            pg.locator(f'.md-nav a[href$="{d}/"]').first.evaluate(
                "e=>{document.querySelectorAll('.gh-player').forEach(q=>q.dataset.old=1);e.click()}"
            )
            pg.wait_for_url(f"**/{d}/")
            pg.wait_for_selector(".gh-player:not([data-old])", state="attached")

        R = pg.locator(".gh-player").first
        R.scroll_into_view_if_needed()

        try:
            pg.wait_for_selector(".gh-player[data-on=yes]", timeout=20000)
        except Exception:
            bad.append(f"page change to {d}: example not started")
            print("BAD", bad[-1])
            continue

        look = R.evaluate(
            "e=>[e,...['.ghp-bar','.ghp-canvas','.ghp-ver'].map(q=>e.querySelector(q))].map(x=>{if(!x)return '';const s=getComputedStyle(x);return [s.display,s.position,s.borderTopWidth,s.fontSize,s.touchAction,s.cursor].join(' ')})"
        )
        first = first or look

        if [q for q, f in zip(look, first) if q and f and q != f] or pg.evaluate(
            "[...document.styleSheets].filter(s=>/player\\.css/.test(s.href)).length"
        ) != 1:
            bad.append(f"page change to {d}: style lost {look} instead of {first}")
            print("BAD", bad[-1])

        if not pg.evaluate("window.samePage"):
            bad.append(f"page change to {d}: the page was loaded anew, nothing tested")
            print("BAD", bad[-1])
            break

    if msgs:
        bad.append(f"page changes: {msgs[:2]}")
        print("BAD", bad[-1])

    print("page changes", len(tour), flush=True)
    c.close()
    b.close()

print("faults", len(bad) + bad_pins)
sys.exit(bool(bad or bad_pins))
