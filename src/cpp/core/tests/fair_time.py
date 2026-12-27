"""Times for tests that must not fail because other programs keep the computer busy."""

import time


class Clock:
    """wall() is what the clock on the wall says, work() what the program itself computed in that time, never more than wall()."""

    def __init__(self):
        self.start, self.cpu = time.perf_counter(), time.process_time()

    def wall(self):
        return time.perf_counter() - self.start

    def work(self):
        return min(self.wall(), time.process_time() - self.cpu)


def load():
    """How many times slower the wall clock is than the work, measured now on a loop of 0.03 s: 1 on an idle computer. A solver
    ends by the clock on the wall; how much later than its limit may grow with this factor."""
    worst = 1.0

    for _ in range(4):
        clock = Clock()

        while time.process_time() - clock.cpu < 0.03:
            pass

        worst = max(worst, clock.wall() / 0.03)

    return worst
