#!/bin/bash
# versions.sh ROOT NAME=REF... : engine libraries of git versions under ROOT/ver/NAME, each from `git archive`
# (NAME alone = a tag of that name). Nothing is checked out in the worktree.
S=$(readlink -f "$1"); shift; cd "$(dirname "$(readlink -f "$0")")/../../.."
for t in "$@"; do
  n=${t%%=*}; r=${t##*=}; d=$S/ver/$n; c=$(git rev-parse --verify "$r^{commit}") || exit 1
  if [ ! -f "$d/ok" ]; then
    rm -rf "$d"; mkdir -p "$d" && git archive "$c" src | tar -x -C "$d"
    if [ -d "$d/src/cpp" ]; then nfp=cpp/nfp nc=cpp/constructive; else nfp=opennest_cpp nc=nest_constructive_cpp; fi
    for e in $nfp $nc; do
      cmake -S "$d/src/$e" -B "$d/b/$e" -DCMAKE_BUILD_TYPE=Release >/dev/null && nice cmake --build "$d/b/$e" -j2 2>&1 | grep -E 'warning|error' | head -5
    done
    cp "$d/b/$nfp/nfp_nest.so" "$d/b/$nc/nest_constructive.so" "$d/b/$nc/constructive_bench" "$d/" && echo "$c" > "$d/ok"
    rm -rf "$d/b"
  fi
  echo "$t $(cat "$d/ok" 2>/dev/null || echo FAILED)"
done
