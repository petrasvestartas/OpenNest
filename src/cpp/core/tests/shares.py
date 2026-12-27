"""--part 2/4 on the command line of a test: this process does the second of every four pieces of it, so that several can share the test.

    from shares import mine
    for case in cases:
        if mine():
            ...

All processes have to ask before the same pieces in the same order. Then every piece is done by exactly one of them.
"""

import itertools
import sys


def own_part():
    """The two numbers after --part, taken out of the command line: the tests read the rest of it by position."""

    if "--part" not in sys.argv:
        return 1, 1

    at = sys.argv.index("--part")
    part, parts = map(int, sys.argv[at + 1].split("/"))
    assert 1 <= part <= parts
    del sys.argv[at : at + 2]

    return part, parts


PART, PARTS = own_part()
turns = itertools.cycle(range(1, PARTS + 1))


def mine():
    return next(turns) == PART
