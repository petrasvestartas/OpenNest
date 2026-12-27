"""One version in all files. The number is changed in pyproject.toml, server.json and desktop/."""

import json
import tomllib
from pathlib import Path

import pytest

MCP = Path(__file__).parent.parent


def test_one_version():
    if not (MCP / "server.json").exists():
        pytest.skip("not in the repository")

    project = tomllib.loads((MCP / "pyproject.toml").read_text())["project"]
    version = project["version"]
    server = json.loads((MCP / "server.json").read_text())
    desktop = tomllib.loads((MCP / "desktop/pyproject.toml").read_text())["project"]
    found = {
        "server.json": server["version"],
        "server.json, package": server["packages"][0]["version"],
        "desktop/manifest.json": json.loads((MCP / "desktop/manifest.json").read_text())["version"],
        "desktop/pyproject.toml": desktop["version"],
        "desktop/pyproject.toml, package": desktop["dependencies"][0].removeprefix(
            "opennest-mcp=="
        ),
    }
    assert {name: v for name, v in found.items() if v != version} == {}, (
        f"pyproject.toml has {version}"
    )
