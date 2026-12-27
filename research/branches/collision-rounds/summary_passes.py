"""Tables of cloud/collision.jsonl for the passes that go on: python cloud/summary_passes.py"""
import json
import random
import statistics as st
from pathlib import Path

runs = {}
for line in (Path(__file__).parent / "collision.jsonl").read_text().splitlines():
    r = json.loads(line)
    runs[r["label"], r["asked"], r["job"], r["seed"]] = r
names = list(dict.fromkeys(k[2] for k in runs))


def interval(values, samples=10000):
    rng = random.Random(1)
    means = sorted(st.fmean(rng.choices(values, k=len(values))) for _ in range(samples))
    return f"[{means[samples // 40]:+.2f}, {means[-1 - samples // 40]:+.2f}]"


def compare(label, base, seeds, table=False):
    """`on` at 4000 rounds against main with `base` rounds."""
    sides = {"main": ("main", base), "on": ("on", "4000")}
    whole = [n for n in names if all((*who, n, s) in runs for who in sides.values() for s in seeds)]
    gain, more, time = {}, [], {k: 0.0 for k in sides}
    if table:
        print("| job | filled main | on | on - main | sheets (median) | s main | s on |\n|" + "---|" * 7)
    for n in whole:
        of = {k: [runs[(*who, n, s)] for s in seeds] for k, who in sides.items()}
        mean = {k: st.fmean(r["filled"] for r in v) for k, v in of.items()}
        cpu = {k: st.fmean(r["cpu"] for r in v) for k, v in of.items()}
        sheets = {k: st.median(r["sheets"] for r in v) for k, v in of.items()}
        gain[n] = mean["on"] - mean["main"]
        more += [n] if sheets["on"] > sheets["main"] else []
        for k in sides:
            time[k] += cpu[k]
        if table:
            print(f"| {n} | {mean['main']:.2f} | {mean['on']:.2f} | {gain[n]:+.2f} | {sheets['main']:g}/{sheets['on']:g} | {cpu['main']:.1f} | {cpu['on']:.1f} |")
    one = [g for n, g in gain.items() if st.median(runs["main", "4000", n, s]["sheets"] for s in seeds) == 1]
    rest = [g for n, g in gain.items() if st.median(runs["main", "4000", n, s]["sheets"] for s in seeds) > 1]
    worst = min(gain, key=gain.get)
    bad = sum(not (runs[(*sides["on"], n, s)]["valid"] and runs[(*sides["on"], n, s)]["complete"]) for n in whole for s in seeds)
    print(f"{label}: {len(whole)} jobs, mean {st.fmean(gain.values()):+.2f} {interval(list(gain.values()))}; one sheet {st.fmean(one):+.2f} {interval(one)} ({len(one)}), "
          f"more sheets {st.fmean(rest):+.2f} {interval(rest)} ({len(rest)}); worst {worst} {gain[worst]:+.2f}; more sheets needed: {more or 'none'}; "
          f"not valid or incomplete: {bad}; time {time['main']:.0f} s and {time['on']:.0f} s, x{time['on'] / time['main']:.2f}\n")


compare("seeds 1-3, against 4000 rounds", "4000", (1, 2, 3), True)
for base in ("6000", "8000", "11000"):
    compare(f"seeds 1-3, against {base} rounds", base, (1, 2, 3))
if ("on", "4000", names[-1], 6) in runs and ("main", "4000", names[-1], 6) in runs:
    compare("seeds 4-6, against 4000 rounds", "4000", (4, 5, 6), True)
