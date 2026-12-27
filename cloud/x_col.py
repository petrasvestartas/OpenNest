"""Test build only: X_COL gives Collision one processor-time limit for the solve and the search after it. Run in the repository root, build a library folder, then undo with git checkout."""
f='src/opennest_core/nest_solve.cpp'; t=open(f).read()
a="            const std::vector<Instance> made = once(0);\n"; assert a in t
t=t.replace(a,'            const double limit = std::getenv("X_COL") ? std::atof(std::getenv("X_COL")) : 0;\n            const auto s0 = std::chrono::steady_clock::now();\n            if (limit > 0) collision_seconds = SOLVER_SHARE * limit;\n'+a+'            if (limit > 0) few.search.seconds = std::max(0.1, limit - seconds_since(s0));\n')
b="        if (!search) once(0);\n"; assert b in t
t=t.replace(b,'        if (!search && o.solver == ON_SOLVER_COLLISION && std::getenv("X_COL")) collision_seconds = std::atof(std::getenv("X_COL"));\n'+b)
t=t.replace("#include <cstdio>\n","#include <cstdio>\n#include <cstdlib>\n",1); open(f,'w').write(t)
