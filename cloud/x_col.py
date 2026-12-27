"""Test build only: with X_COL set, Collision alone keeps to time_limit, as inside Automatic. Run in the repository root, build a
library folder, then undo it with: git checkout src/opennest_core/nest_solve.cpp"""
f = 'src/opennest_core/nest_solve.cpp'
t = open(f).read()
a = "    if (collision_by_time && o.time_limit > 0)"
assert t.count(a) == 1
t = t.replace(a, '    if ((collision_by_time || std::getenv("X_COL")) && o.time_limit > 0)')
t = t.replace("#include <cstdio>\n", "#include <cstdio>\n#include <cstdlib>\n", 1)
open(f, 'w').write(t)
