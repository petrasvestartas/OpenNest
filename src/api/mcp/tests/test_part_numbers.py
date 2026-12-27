"""Messages of the solvers name a part by the number it has in the answers, which start at 1."""

import re

import pytest
from test_server import connect

pytestmark = pytest.mark.anyio


@pytest.mark.parametrize(
    "solver, spacing", [("nfp", 2), ("collision", 2), ("constructive", 2), ("constructive", 0)]
)
async def test_error_names_the_part(solver, spacing):
    sliver = {"outline": [[0, 0], [100, 0], [100, 1e-9]]}
    job = {
        "parts": [{"width": 50, "height": 30}, sliver],
        "sheets": [{"width": 300, "height": 200}],
        "units": "mm",
        "time_limit": 1,
    }
    async with connect() as client:
        result = await client.call_tool("nest", job | {"solver": solver, "spacing": spacing})

    if solver == "nfp" and not result.is_error:  # of compas_nest 0.8, which places the sliver
        assert result.structured_content["placed"] == 2
        return

    text = result.content[0].text
    # compas_nest 0.8 writes "part 2: ...", later versions "Part 2 has ..."
    assert (
        result.is_error
        and re.findall(r"\bpart (\d+)\b", text.lower()) == ["2"]
        and ".." not in text
    )
