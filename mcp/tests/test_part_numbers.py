"""Messages of the solvers name a part by the number it has in the answers, which start at 1."""

import pytest
from test_server import connect
from test_server import error

pytestmark = pytest.mark.anyio


@pytest.mark.parametrize("solver, spacing", [("nfp", 2), ("collision", 2), ("constructive", 2), ("constructive", 0)])
async def test_error_names_the_part(solver, spacing):
    sliver = {"outline": [[0, 0], [100, 0], [100, 1e-9]]}
    job = {"parts": [{"width": 50, "height": 30}, sliver], "sheets": [{"width": 300, "height": 200}], "units": "mm", "time_limit": 1}
    async with connect() as client:
        text = await error(client, "nest", job | {"solver": solver, "spacing": spacing})
    assert "part 2 " in text.lower() and "part 1 " not in text.lower() and ".." not in text
