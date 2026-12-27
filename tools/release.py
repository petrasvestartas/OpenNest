#!/usr/bin/env python3
"""Helper for a release of OpenNest, compas_nest and opennest-mcp. How they belong together: .agents/skills/release/SKILL.md

  python tools/release.py status                     newest versions, GitHub checks of all three repositories, what is behind
  python tools/release.py preflight                  before a push: authors, private paths, changelog heading, size of new files
  python tools/release.py yak 2.110.0                waits until Yak lists all four packages
  python tools/release.py pypi compas-nest 0.7.0     waits until PyPI lists the version
  python tools/release.py mcp-version 0.5.2 0.6.4    writes the version into all files of src/api/mcp and the oldest compas_nest it takes

Publishes nothing. Needs git, and gh for the state of the GitHub checks.
"""

import json
import random
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OWNER = "petrasvestartas"
REPOS = ["OpenNest", "compas_nest", "opennest-mcp-plugin"]
PACKAGES = ["rh8_0-win", "rh8_0-mac", "rh9_0-win", "rh9_0-mac"]


def run(*args, check=True):
    return subprocess.run(
        args,
        cwd=ROOT,
        check=check,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    ).stdout


def get(url, accept="application/json"):
    try:
        with urllib.request.urlopen(
            urllib.request.Request(
                url, headers={"User-Agent": "opennest-release", "Accept": accept}
            ),
            timeout=60,
        ) as answer:
            return json.loads(answer.read())
    except urllib.error.HTTPError:
        return {}


def yak(version):
    # Always with a random number: Yak keeps a plain answer for 12 hours, also one with packages
    # missing.
    d = get(f"https://yak.rhino3d.com/versions/opennest/{version}?t={random.randrange(10**9)}")
    return [
        p for p in PACKAGES if any(p in x.get("filename", "") for x in d.get("distributions", []))
    ]


def wait(done, minutes=40):
    end = time.time() + 60 * minutes

    while not done():
        if time.time() > end:
            sys.exit("not complete after " + str(minutes) + " minutes")

        time.sleep(20)


def status():
    for repo in REPOS:
        head = run("gh", "api", f"repos/{OWNER}/{repo}/commits/main", "-q", ".sha").strip()
        print(f"== {repo}, main {head[:8]}")
        seen = set()

        for r in json.loads(
            run(
                "gh",
                "run",
                "list",
                "-R",
                f"{OWNER}/{repo}",
                "--limit",
                "60",
                "--json",
                "name,status,conclusion,headSha,createdAt",
            )
        ):
            if r["name"] not in seen and "Graph Update" not in r["name"]:
                seen.add(r["name"])
                print(
                    f"   {r['conclusion'] or r['status']:<12}{r['name']:<46}{r['createdAt'][:16]}{'  newest commit' if r['headSha'] == head else ''}"
                )

    print("== versions", flush=True)

    return subprocess.run([sys.executable, "tools/check_chain.py"], cwd=ROOT).returncode


def preflight():
    faults = []
    run("git", "fetch", "-q", "origin", "main")
    commits = run("git", "log", "origin/main..HEAD", "--format=%h%x09%an%x09%s").splitlines()
    owner = next(
        n
        for n in run("git", "log", "-50", "--format=%an", "origin/main").splitlines()
        if not n.endswith("[bot]")
    )
    faults += [f"author is not {owner}: {c}" for c in commits if c.split("\t")[1] != owner]

    if re.search(
        r"^co-authored-by|generated with",
        run("git", "log", "origin/main..HEAD", "--format=%B"),
        re.I | re.M,
    ):
        faults.append("a commit message names a co-author or a tool")

    added = [x for x in run("git", "diff", "origin/main..HEAD").splitlines() if x.startswith("+")]
    # /home/web_user is the home folder Emscripten writes into every browser build
    private = re.compile(
        r"/home/(?!web_user\b)[a-z]|/Users/[a-z]|C:\\Users\\[A-Za-z]|[\w.]+@gmail\.|BEGIN [A-Z ]*PRIVATE KEY|pypi-[A-Za-z0-9]{20}|gh[pousr]_[A-Za-z0-9]{20}"
    )
    faults += ["private path, address or key: " + x[:120] for x in added if private.search(x)]

    for name in run(
        "git", "diff", "--name-only", "--diff-filter=AM", "origin/main..HEAD"
    ).splitlines():
        if (ROOT / name).stat().st_size > 2_000_000 or name.endswith((".mp4", ".mov", ".yak")):
            faults.append("too large, or a film or package: " + name)

    engines = run("git", "diff", "--name-only", "origin/main..HEAD", "--", "src").strip()

    if engines and "\n## [Unreleased]\n" not in (ROOT / "CHANGELOG.md").read_text(encoding="utf-8"):
        faults.append("CHANGELOG.md has no '## [Unreleased]' for the changes in src")

    if run("git", "status", "--porcelain").strip():
        faults.append("files are not committed")

    print(f"{len(commits)} commit(s) to push")
    print("\n".join("FAULT  " + f for f in faults) or "ok")

    return 1 if faults else 0


def mcp_version(version, compas):
    low = tuple(int(n) for n in compas.split("."))
    edits = {
        "src/api/mcp/pyproject.toml": [
            (r'(?m)^version = "[^"]+"', f'version = "{version}"', 1),
            (r'"compas_nest>=[^"]+"', f'"compas_nest>={compas},<{low[0]}.{low[1] + 1}"', 1),
        ],
        "src/api/mcp/server.json": [(r'"version": "[^"]+"', f'"version": "{version}"', 2)],
        "src/api/mcp/desktop/manifest.json": [
            (r'(?m)^  "version": "[^"]+"', f'  "version": "{version}"', 1)
        ],
        "src/api/mcp/desktop/pyproject.toml": [
            (r'(?m)^version = "[^"]+"', f'version = "{version}"', 1),
            (r'"opennest-mcp==[^"]+"', f'"opennest-mcp=={version}"', 1),
        ],
    }
    texts = {}

    for name, rules in edits.items():
        text = (ROOT / name).read_text(encoding="utf-8")

        for old, new, times in rules:
            text, n = re.subn(old, new, text)

            if n != times:
                sys.exit(f"{name}: {old} found {n} times, expected {times}. Nothing was written.")

        texts[name] = text

    for name, text in texts.items():
        (ROOT / name).write_text(text, encoding="utf-8", newline="\n")

    print("written:", ", ".join(texts))


def main(args):
    match args:
        case ["status"]:
            return status()
        case ["preflight"]:
            return preflight()
        case ["yak", version]:
            version += ".0" * (3 - version.count("."))
            wait(lambda: len(yak(version)) == len(PACKAGES))
            print(f"Yak has all {len(PACKAGES)} packages of {version}")
        case ["pypi", name, version]:
            wait(lambda: get(f"https://pypi.org/pypi/{name}/{version}/json").get("urls"))
            # The list that pip and uv read is a few minutes behind.
            wait(
                lambda: (
                    version
                    in get(
                        f"https://pypi.org/simple/{name}/", "application/vnd.pypi.simple.v1+json"
                    ).get("versions", [])
                )
            )
            print(
                f"PyPI has {name} {version}: {len(get(f'https://pypi.org/pypi/{name}/{version}/json')['urls'])} files"
            )
        case ["mcp-version", version, compas]:
            mcp_version(version, compas)
        case _:
            sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
