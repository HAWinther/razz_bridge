#!/usr/bin/env bash
# Phase 0: the same sixth/seventh-street spots solved by PokerCFR and by the Razz Spot Solver.
# Expects PokerCFR and PokerLibrary next to this folder, and the Spot Solver in RAZZ (default ~/Claude/razz).
#
#   scripts/run_phase0.sh [set name] [sixth spots] [seventh spots] [seed]
set -euo pipefail
cd "$(dirname "$0")/.."
SET=${1:-set1}; N6=${2:-10}; N7=${3:-10}; SEED=${4:-1}
PCFR=${PCFR:-../PokerCFR}; PLIB=${PLIB:-../PokerLibrary}; RAZZ=${RAZZ:-$HOME/Claude/razz}
STRATEGY=${STRATEGY:-$PCFR/strategies/razz_v2_11B.mccfr}
mkdir -p build results
CXX="${CXX:-g++} -std=c++20 -O3 -pthread -Ivendor -I$PLIB -I$PCFR/cfr -I$PCFR/razz"
$CXX tools/export_spots.cpp -o build/export_spots
$CXX tools/solve_pokercfr.cpp -o build/solve_pokercfr
[ -x "$RAZZ/build/razz-engine" ] || (cmake -S "$RAZZ" -B "$RAZZ/build" -DCMAKE_BUILD_TYPE=Release && cmake --build "$RAZZ/build" --target razz-engine)

build/export_spots --strategy "$STRATEGY" --data "$PCFR/data" --sixth "$N6" --seventh "$N7" --seed "$SEED" --out "spots/$SET.json"
build/solve_pokercfr "spots/$SET.json" "results/${SET}_pokercfr.json" 50,100,200,400,1000
THREADS=1 python3 scripts/make_requests.py "spots/$SET.json" "results/${SET}_spot" 1000 250
(cd "results/${SET}_spot" && for f in *.request.json; do "$RAZZ/build/razz-engine" solve "$f" > /dev/null; done)
rm "results/${SET}_spot"/*.request.json
python3 scripts/compare.py "spots/$SET.json" "results/${SET}_pokercfr.json" "results/${SET}_spot" "results/${SET}_comparison.md"
