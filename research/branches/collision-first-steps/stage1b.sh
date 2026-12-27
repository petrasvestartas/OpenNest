#!/bin/bash
# Stage 1, second round: factors corrected with the times of the three seeds (factors.py), before any density was looked at.
cd "$(dirname "$0")"
run() { python3 run.py stage1.jsonl dev+few 1,2,3 "$1" E "$2" 4; }
run 500  'F0.01,F0.02,F0.04*0.9,S0.01*0.95,S0.02*0.85,S0.04*0.65'
run 1000 'F0.01*0.95,S0.02*0.75'
run 2000 'F0.01*0.9,F0.02*0.85,F0.04*0.8,S0.01*0.85,S0.02*0.75,S0.04*0.55'
run 4000 'F0.01*0.85,F0.02*0.8,F0.04*0.75,S0.01*0.8,S0.02*0.7,S0.04*0.55'
