#!/usr/bin/env python3
"""Has every release reached the users of the MCP server? No packages needed:  python tools/check_chain.py

OpenNest release -> compas_nest on PyPI -> opennest-mcp on PyPI -> MCP registry and the store plugins. Publishes nothing. Needs git
with all tags. A step may take two days, then it is an error. Exit code 1 and one line for every step that is behind.
"""

import json
import os
import re
import subprocess
import sys
import tomllib
import urllib.request
from datetime import datetime
from datetime import timedelta
from datetime import timezone

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OWNER = "petrasvestartas"
GRACE = timedelta(days=2)
ENGINES = [
    "src/cpp/nfp",
    "src/cpp/collision",
    "src/cpp/constructive",
    "src/cpp/core",
]  # built into compas_nest
SOURCE = (".c", ".cc", ".cpp", ".h", ".hpp", ".inl")
errors = []


def get(url):
    headers = {"User-Agent": "opennest-check"}

    if url.startswith("https://api.github.com/") and os.environ.get("GITHUB_TOKEN"):
        headers["Authorization"] = "Bearer " + os.environ["GITHUB_TOKEN"]

    with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60) as answer:
        return answer.read().decode()


def git(*args):
    return subprocess.run(
        ["git", "-C", ROOT, *args], check=True, capture_output=True, text=True
    ).stdout.strip()


def number(version):
    return tuple(int(n) for n in re.findall(r"\d+", version))


def pypi(name):
    d = json.loads(get(f"https://pypi.org/pypi/{name}/json"))
    return d["info"]["version"], datetime.fromisoformat(
        d["urls"][0]["upload_time_iso_8601"].replace("Z", "+00:00")
    )


def report(good, text, since, todo):
    """`since`: when the step before was released."""
    late = datetime.now(timezone.utc) - since > GRACE
    print(
        ("ok      " if good else "BEHIND  " if late else "waiting ")
        + text
        + ("" if good else f". {todo}")
    )

    if not good and late:
        errors.append(text)


def changed(old, new, *paths):
    names = git("diff", "--no-renames", "--name-only", old, new, "--", *paths).splitlines()
    return [n for n in names if n.endswith(SOURCE) and "/test" not in n and "/bench" not in n]


release = max(git("tag", "-l", "v*").split(), key=number)
released = datetime.fromisoformat(git("log", "-1", "--format=%cI", release))
solvers, solvers_date = pypi("compas_nest")
server, server_date = pypi("opennest-mcp")

# 1 the engines of the newest OpenNest release are in the newest compas_nest
engine = json.loads(
    get(f"https://api.github.com/repos/{OWNER}/compas_nest/contents/external/nest?ref=v{solvers}")
)["sha"]
files = changed(engine, release, *ENGINES)
report(
    not files,
    f"compas_nest {solvers} has the engines of OpenNest {release}"
    if not files
    else f"compas_nest {solvers} has older engines than OpenNest {release}: {len(files)} files, such as {files[0]}",
    released,
    "In compas_nest: move external/nest to the release, test, tag",
)

# 2 the released server accepts the newest compas_nest
wanted = [
    r
    for r in json.loads(get(f"https://pypi.org/pypi/opennest-mcp/{server}/json"))["info"][
        "requires_dist"
    ]
    if re.match(r"compas[_-]nest\b", r)
][0]
low, high = re.search(r">=([\d.]+)", wanted), re.search(r"<([\d.]+)", wanted)
fits = (not low or number(solvers) >= number(low[1])) and (
    not high or number(solvers) < number(high[1])
)
report(
    fits,
    f"opennest-mcp {server} {'accepts' if fits else 'refuses'} compas_nest {solvers} ({wanted})",
    solvers_date,
    "Raise the range in src/api/mcp/pyproject.toml, test, release the server",
)

# 3 the registry names the newest server
found = json.loads(
    get(
        f"https://registry.modelcontextprotocol.io/v0/servers?search=io.github.{OWNER}/opennest-mcp&version=latest"
    )
)["servers"]
listed = max((s["server"]["version"] for s in found), key=number, default="nothing")
report(
    listed == server,
    f"MCP registry has {listed}, PyPI {server}",
    server_date,
    "Run mcp.yml for the tag again",
)

# 4 the store plugins start the newest server and solvers
raw = f"https://raw.githubusercontent.com/{OWNER}/opennest-mcp-plugin/main/"
lock = {p["name"]: p["version"] for p in tomllib.loads(get(raw + "claude/uv.lock"))["package"]}
other = get(raw + "antigravity/mcp_config.json")
good = lock["opennest-mcp"] == server and f"opennest-mcp=={server}" in other
report(
    good,
    f"plugins start opennest-mcp {lock['opennest-mcp']}, PyPI has {server}",
    server_date,
    f"See the runs of {OWNER}/opennest-mcp-plugin",
)

if fits:
    good = lock["compas-nest"] == solvers and f"compas-nest=={solvers}" in other
    report(
        good,
        f"plugins start compas_nest {lock['compas-nest']}, PyPI has {solvers}",
        solvers_date,
        f"See the runs of {OWNER}/opennest-mcp-plugin",
    )

# only a note: work on the server that no user has yet
waiting = git(
    "log",
    "--format=%h %s",
    f"mcp-v{server}..HEAD",
    "--",
    "src/api/mcp/src",
    "src/api/mcp/pyproject.toml",
).splitlines()

if waiting:
    print(
        f"note    {len(waiting)} change(s) of the server since {server} are not released:\n        "
        + "\n        ".join(waiting)
    )

if errors:
    sys.exit(1)
