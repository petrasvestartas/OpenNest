"""Turn the stack samples of np_prof --prof into tables (no perf needed).

    python np_prof_report.py <np_prof binary> <samples.pcs> [--top 40] [--callers NAME] [--phases]

Prints (1) self time per function, where inlined code is charged to the inlined function, (2) self time per source
line for the hottest lines, (3) inclusive time per function (a function counts once per sample in which it appears on
the stack, inlined or called). --callers NAME prints instead the call chains that lead to the functions whose name
contains NAME. --phases prints one table of the solver's phases: every sample goes to the first phase of PHASES
with a function on its stack.
"""

import argparse
import collections
import re
import subprocess


def symbolize(binary, pcs):
    """pc -> list of (function, file:line), innermost inlined frame first."""
    pcs = sorted(pcs)
    out = subprocess.run(
        ["addr2line", "-f", "-i", "-C", "-a", "-e", binary] + [hex(p) for p in pcs],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.splitlines()
    table, cur, i = {}, None, 0

    while i < len(out):
        if out[i].startswith("0x"):
            cur = int(out[i], 16)
            table[cur] = []
            i += 1
        else:
            fn = re.sub(r"\(.*", "", out[i]).replace("nest_physics::", "").replace("nest::", "")
            loc = out[i + 1].split(" ")[0]
            loc = "/".join(loc.split("/")[-2:])
            table[cur].append((fn, loc))
            i += 2

    return table


# (phase, substrings of function names); order matters: the first phase found on a stack gets the
# sample
PHASES = [
    (
        "pole sums (overlap measure)",
        ["overlap_area_proxy", "pairwise_overlap_loss", "overlap_depth_proxy"],
    ),
    ("quadtree queries with edges", ["collect_collisions<Edge", "detect_collision<Edge"]),
    ("quadtree queries with poles", ["collect_collisions<Circle", "detect_collision<Circle"]),
    ("containment checks", ["detect_containment_collision"]),
    (
        "pose bookkeeping (collector, transform)",
        ["SpecializedHazardCollector", "Polygon::transform_from", "bit_reversal_order"],
    ),
    ("initial placement, other", ["InitialPlacer", "InitialEvaluator"]),
    (
        "sampling and descent, other",
        ["search_placement", "refine_coord_desc", "UniformBBoxSampler"],
    ),
    (
        "quadtree updates (register, remove)",
        ["register_obstacle", "deregister", "QuadtreeObstacle"],
    ),
    ("pair-loss matrix (updates, weights, copies)", ["OverlapTracker"]),
    (
        "layout snapshots and restores",
        [
            "Layout::save",
            "Layout::restore",
            "from_snapshot",
            "StripProblem::save",
            "StripProblem::restore",
            "CollisionEngine::restore",
            "ProgressListener",
        ],
    ),
    ("strip width changes", ["change_strip_width", "to_container", "swap_container"]),
    (
        "part preparation (poles, simplification)",
        ["build_part", "Part::make", "simplify", "generate_surrogate"],
    ),
    (
        "passes after the nest (compaction, gap fill, checks)",
        [
            "compact_left",
            "fill_sheet_gaps",
            "fill_cavities",
            "brute_overlap",
            "verify_layout",
            "contact_skin",
            "shrink_verified",
        ],
    ),
    ("separation loop, other", ["relax_parts", "relax_round", "Relaxer", "WorkerPool"]),
]


def phases(stacks, table):
    count = collections.Counter()

    for s in stacks:
        names = [fn for pc in s for fn, _ in table.get(pc, [])]

        for label, keys in PHASES:
            if any(k in fn for fn in names for k in keys):
                count[label] += 1
                break
        else:
            count["other"] += 1

    n = len(stacks)
    print(f"== phases: {n} samples")

    for label, _ in PHASES + [("other", [])]:
        print(f"{100.0 * count[label] / n:6.2f} %  {label}")


def short(fn):
    return re.sub(r"<.*", "", fn)[-48:]


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("binary")
    ap.add_argument("samples")
    ap.add_argument("--top", type=int, default=40)
    ap.add_argument("--callers")
    ap.add_argument("--phases", action="store_true")
    a = ap.parse_args()
    stacks = [[int(x, 16) for x in line.split()] for line in open(a.samples) if line.strip()]
    table = symbolize(a.binary, {pc for s in stacks for pc in s})
    n = len(stacks)

    if a.phases:
        phases(stacks, table)
        return

    if a.callers:
        chains = collections.Counter()

        for s in stacks:
            names = [fn for pc in s for fn, _ in table.get(pc, [])]
            hit = [i for i, fn in enumerate(names) if a.callers in fn]

            if hit:
                chains[
                    " <- ".join(dict.fromkeys(short(fn) for fn in names[hit[0] : hit[0] + 7]))
                ] += 1

        print(
            f"== call chains of *{a.callers}*: {sum(chains.values())} of {n} samples ({100.0 * sum(chains.values()) / n:.2f} %)"
        )

        for k, v in chains.most_common(a.top):
            print(f"{100.0 * v / n:6.2f} %  {k}")

        return

    self_fn, self_line, incl = collections.Counter(), collections.Counter(), collections.Counter()

    for s in stacks:
        frames = [fr for pc in s for fr in table.get(pc, [])]

        if not frames:
            continue

        self_fn[frames[0][0]] += 1
        self_line[f"{frames[0][0]}  {frames[0][1]}"] += 1

        for fn in {f for f, _ in frames}:
            incl[fn] += 1

    for title, c in (
        ("self time per function (inlined code charged to itself)", self_fn),
        ("self time per source line", self_line),
        ("inclusive time per function", incl),
    ):
        print(f"\n== {title}: {n} samples")

        for k, v in c.most_common(a.top):
            print(f"{100.0 * v / n:6.2f} %  {k}")


if __name__ == "__main__":
    main()
