#!/usr/bin/env bash
# Builds the experiment tools into build/.
# Expects PokerCFR and PokerLibrary next to this folder and the Razz Spot Solver in RAZZ (default ../RazzSpotSolver, else ~/Claude/razz).
#
#   scripts/build.sh                 # all tools
#   scripts/build.sh phase1 phase3   # some of them
#
# Environment (optional): CXX=g++ (or clang++)  PCFR=../PokerCFR  PLIB=../PokerLibrary  RAZZ=../RazzSpotSolver
set -euo pipefail
cd "$(dirname "$0")/.."
PCFR=${PCFR:-../PokerCFR}; PLIB=${PLIB:-../PokerLibrary}
# The Spot Solver: ../RazzSpotSolver if it is there, else ~/Claude/razz
if [ -z "${RAZZ:-}" ]; then RAZZ=../RazzSpotSolver; [ -d "$RAZZ" ] || RAZZ=$HOME/Claude/razz; fi
CXX=${CXX:-g++}
FLAGS=${FLAGS:-"-std=c++20 -O3 -pthread"}
COMMON="-Ivendor -I$PLIB -I$PCFR/cfr -I$PCFR/razz"
TOOLS=${*:-export_spots solve_pokercfr phase1 phase3 test_subgame5 bench_subgame5 bench_subgame6}
[ -f "$RAZZ/engine/rank_fifth.h" ] || { echo "Set RAZZ to the Razz Spot Solver checkout (no $RAZZ/engine/rank_fifth.h)" >&2; exit 1; }
mkdir -p build
for t in $TOOLS; do
  case $t in
    export_spots|solve_pokercfr) inc="$COMMON"; src=tools/$t.cpp; libs="" ;;
    phase1)         inc="-Itools $COMMON -I$RAZZ/engine"; src=tools/phase1.cpp; libs="-lz" ;;
    phase3)         inc="-Itools/phase3 -Itools $COMMON -I$RAZZ/engine"; src=tools/phase3.cpp; libs="-lz" ;;   # its own RazzSubgame5/6.h first
    test_subgame5|bench_subgame5) inc="-Itools $COMMON"; src=tools/$t.cpp; libs="" ;;
    bench_subgame6) inc="-Itools/speedup $COMMON"; src=tools/speedup/bench_subgame6.cpp; libs="" ;;   # the speed-up's before/after copies
    *) echo "unknown tool: $t" >&2; exit 1 ;;
  esac
  echo "Building build/$t ..."
  $CXX $FLAGS $inc "$src" -o "build/$t" $libs
done
