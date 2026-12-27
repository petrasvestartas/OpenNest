#!/bin/bash
# Stage 1, third round. 500 iterations again: with "*" the caller asked for fewer than 500, which switches the engine to its
# preview (12 circles, 4 attempts), so those rows compare two things at once. With "@" the engine itself takes fewer.
# And one rule for all numbers of iterations, F0.02@0.85, where it is not measured yet.
cd "$(dirname "$0")"
run() { python3 run.py stage1.jsonl dev+few 1,2,3 "$1" E "$2" 4; }
run 500  'F0.01@0.9,F0.02@0.85,F0.04@0.85,S0.01@0.85,S0.02@0.85,S0.04@0.65'
run 1000 'F0.02@0.85'
run 4000 'F0.02@0.85'
