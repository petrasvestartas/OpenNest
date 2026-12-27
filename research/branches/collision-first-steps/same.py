"""Layouts of the engine in work/rule against stored rows: the measured variant up to 1000 iterations, base above."""
import json
import os
import sys

stored = {}
for name in ("stage1.jsonl", "stage3.jsonl"):
    for r in map(json.loads, open(os.path.join(os.path.dirname(os.path.abspath(__file__)), name))):
        if r["mode"] == "E":
            stored[r["job"], r["seed"], r["n"], r["var"]] = r["hash"]
rows = [json.loads(line) for line in open(sys.argv[1])]
want = lambda r: stored.get((r["job"], r["seed"], r["n"], "F0.02@0.85" if r["n"] <= 1000 else "base"))
same = [want(r) == r["hash"] for r in rows]
print(sum(same), "of", len(rows), "layouts are the expected ones", [(r["job"], r["n"]) for r, s in zip(rows, same) if not s])
