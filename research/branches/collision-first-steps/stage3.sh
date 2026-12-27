#!/bin/bash
# Stage 3, once: the 44 new jobs. See DECISIONS.md.
cd "$(dirname "$0")"
run() { python3 run.py stage3.jsonl new 1,2,3 "$1" "$2" "$3" 4; }
run 4000 E 'base,F0.02@0.85,F0.02@0.8'
run 4000 W 'base,F0.02@0.85,F0.02@0.8'
run 1000 E 'base,F0.02@0.85,F0.02@0.9'
run 500  E 'base,F0.02@0.85'
run 2000 E 'base,F0.02@0.85'
