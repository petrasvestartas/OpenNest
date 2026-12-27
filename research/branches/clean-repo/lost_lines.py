"""lost.py BRANCH MAIN [BASE]: what BRANCH changed since BASE and MAIN does not have. Paths before the move are mapped."""

import subprocess, sys, re
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.dont_write_bytecode = True
from collections import Counter
import move_sources as mv

R = str(Path(__file__).resolve().parents[1])
g = lambda *a: subprocess.run(["git", "-C", R, *a], capture_output=True)


def files(r):
    return {l.split(b"\t")[1].decode(): l.split()[2] for l in g("ls-tree", "-r", "-z", r).stdout.split(b"\0") if l}


def text(r, p):
    b = g("show", f"{r}:{p}").stdout
    return None if b"\0" in b[:8000] else b.decode("utf-8", "replace")


B, M = sys.argv[1:3]
base = (
    sys.argv[3]
    if len(sys.argv) > 3 and sys.argv[3] != "-v"
    else next(c for c in g("rev-list", "--first-parent", M).stdout.decode().split() if g("merge-base", "--is-ancestor", c, B).returncode == 0)
)
print("base", base[:7])
fb, f0, fm = files(B), files(base), files(M)
place = lambda p: mv.new_place(p) if mv.new_place(p) in fm or p not in fm else p
sq = lambda t: re.sub(r"\s+", "", t)


def fix(p, t):
    return mv.corrected(Path(R), mv.new_place(p), t) if not p.startswith("src/cpp") and not p.startswith("src/api") else t


allm = None
bad = 0
for p in sorted(set(fb) | set(f0)):
    if p.startswith("cloud/") or fb.get(p) == f0.get(p):
        continue
    q = place(p)
    if p not in fb and mv.new_place(p) in fb:
        continue
    if p not in fb:
        if q in fm and fm[q] == f0[p]:
            print("NOT DELETED", q)
            bad += 1
        continue
    if q not in fm:
        print("MISSING FILE" if p not in f0 else "FILE GONE   ", q)
        bad += 1
        continue
    if fm[q] == fb[p]:
        continue
    tb, tm = text(B, p), text(M, q)
    if tb is None or tm is None:
        print("BINARY DIFFERS", q)
        bad += 1
        continue
    t0 = text(base, p) if p in f0 else ""
    tb, t0 = fix(p, tb), fix(p, t0 or "")
    cb, c0, cm = (Counter(sq(l) for l in t.split("\n") if len(sq(l)) > 3) for t in (tb, t0, tm))
    flat = sq(tm)
    lost = [l for l in (cb - c0) if l not in cm and l not in flat]
    back = [l for l in (c0 - cb) if cb[l] == 0 and l in cm]
    if lost or back:
        bad += 1
        print(f"{q}: {len(lost)} added lines missing, {len(back)} removed lines still there")
        if "-v" in sys.argv or len(lost) + len(back) <= 6:
            for l in lost[:12]:
                print("     +", l[:150])
            for l in back[:12]:
                print("     -", l[:150])
print(f"== {B} in {M}: {bad} files to look at")
