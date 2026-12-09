# razz_bridge

Experiments that use **PokerCFR** (`../PokerCFR`, whole-hand heads-up limit razz) and the **Razz Spot Solver**
(`~/Claude/razz`, exact solving of one spot from fifth street on) together. Neither repository is changed:
the code here reads them. What proves useful can later move into one of them as a clean change.

The plan (phases 0-5) is on the whiteboard "Improving PokerCFR with the Razz Spot Solver".

## Phase 0: do the two solvers agree? (done)

`scripts/run_phase0.sh` does all of it:

1. `tools/export_spots.cpp` plays hands with PokerCFR's blueprint (abstraction v2, 11.2B iterations) and
   stops at the start of sixth or seventh street. For each player it computes the likelihood of their actions
   so far for each of the 91 pairs of down cards (Bayes on the blueprint), exactly as the browser pages do.
   Output: `spots/<set>.json` (boards, contributions, the line, both likelihood vectors, the actual cards).
2. `tools/solve_pokercfr.cpp` solves each spot with PokerCFR's subgame solvers (`RazzSubgame6.h` for sixth
   street, `RazzSubgame.h` for seventh) and records seat 0's value and the exploitability after 50-1000
   iterations.
3. `scripts/make_requests.py` writes the same spots as Spot Solver requests and `razz-engine solve` solves
   them (1000 iterations, Discounted CFR in both).
4. `scripts/compare.py` compares the two.

### Mapping between the two

| | PokerCFR | Spot Solver request |
|---|---|---|
| Stakes | ante 0.2, bring-in 0.3, bets 1 / 2, cap 4 (small bets) | everything x 10 in integer chips: `bet` 20, `bet_cap` 4, `paid` = 10 x contribution |
| Seats | player 0 / 1 of the hand | seat 0 = the player who acts first on the street. Both use the same order (unpaired before paired, then highest card down); on equal boards PokerCFR's first actor (not the bring-in) is put in seat 0, which is the Spot Solver's tie rule |
| Ranges | likelihood L(pair) times the card combinations | `weight` = L(pair) per physical combination (`per-physical-combination`); the engine applies the combinations. Likelihoods are scaled to max 1 and those below 1e-9 dropped, in both |
| Seventh street | hands as 3-card multisets, weight (L_ab + L_ac + L_bc) / 3 | one entry per (pair, seventh card), weight L(pair). The same game: payoffs depend on the multiset only |
| Values | seat 0's net value (incl. what is already in the pot) | `value_seat0` / 10 |

### Result (set1: 10 sixth-street and 10 seventh-street spots)

**All 20 spots agree.** Two solutions of the same zero-sum game can differ in value by at most twice the sum of
their exploitabilities; the largest difference is 0.92 of that bound, most are far inside it. Typical
differences are 1e-4 to 1e-3 small bets on values of 0.1-8 small bets. So the rules (acting order, betting
caps, showdowns, card removal) and the range conventions match. Details: `results/set1_comparison.md`.

Convergence (1000 iterations, 1 thread, medians):

| | Sixth street: exploitability | time | Seventh street: exploitability | time |
|---|---|---|---|---|
| PokerCFR | 5e-5 small bets | 20 s | 5e-5 | 1.0 s |
| Spot Solver | 6e-4 | 8 s | 1.5e-3 | 0.8 s |

With the Spot Solver as it was then (commit 5b52901), PokerCFR converged much faster per iteration. The
reason: the Spot Solver updated both players from the same strategy, while PokerCFR updates them one after
the other.

**After the fix** (Spot Solver commit 7d8a133, "transactional alternating DCFR updates"), the same 20 spots
again (`results/set1_spot_alternating/`, `results/set1_comparison_alternating.md`): all 20 still agree with
PokerCFR (largest difference 0.84 of the bound), and the Spot Solver now converges like PokerCFR, in the same
time as before:

| Median, 1000 iterations, 1 thread | Sixth street: exploitability | time | Seventh street: exploitability | time |
|---|---|---|---|---|
| Spot Solver before (simultaneous updates) | 6.4e-4 small bets | 7.8 s | 1.5e-3 | 0.8 s |
| **Spot Solver after (alternating updates)** | **5.3e-5** (12x lower) | 7.6 s | **5.4e-5** (28x lower) | 0.9 s |
| PokerCFR | 5.3e-5 | 20 s | 4.9e-5 | 1.0 s |

So the Spot Solver is now about 2.5 times faster than PokerCFR for the same accuracy on sixth street, which is
what the PokerCFR speed-ups in `TODO.md` should close and pass.

## Phase 1: what does PokerCFR's simplified play cost from fifth street on? (done)

`tools/phase1.cpp` plays hands with the blueprint until fifth street (every hand that gets there becomes a
spot, so the spots follow the blueprint's own play), takes both players' ranges from the blueprint, and builds
the exact fifth-to-seventh-street game with the Razz Spot Solver's engine (its headers included unchanged).
With the engine's exact best responses it measures:

- **blueprint**: the blueprint playing 5th, 6th and 7th street;
- **resolved**: what the browser pages play: the blueprint on 5th street, then 6th and 7th street re-solved
  for every 5th-street line and pair of sixth-street cards (up to ~700 re-solves per spot, with the ranges the
  blueprint's 5th-street play leaves), 40 iterations like the pages, or 200.

The blueprint is the one the pages use (`PokerCFR/web/data/strategy`, probabilities in 1/250), mapped onto the
Spot Solver's game by rebuilding PokerCFR's information set for every node and holding (board classes, pot
level, initiative, who acts first, the street's betting). Stakes x 10 as in phase 0.

```sh
phase1 --web ../PokerCFR/web/data/strategy --data ../PokerCFR/data --spots 20 --seed 1 --resolve-iterations 40 --threads 2 --out results/phase1_set1_r40.json
python3 scripts/summarize_phase1.py results/phase1_set1_r40.json
```
Build: `g++ -std=c++20 -O3 -pthread -Itools -Ivendor -I<razz>/engine -I../PokerLibrary -I../PokerCFR/cfr -I../PokerCFR/razz tools/phase1.cpp -o phase1 -lz`
(the fifth-street solver comes from PokerCFR).
About 1-4 minutes per spot on 2 cores (40 iterations), 5-10 with 200.

### Result (20 spots; 20 of 91 sampled hands reach fifth street, 22%)

Exploitability (half the sum of the two best responses' gains), small bets:

| From fifth street on | per hand reaching 5th | per hand |
|---|---|---|
| Blueprint | 0.61 +- 0.08 | 0.13 +- 0.02 |
| **As the pages play** (6th/7th re-solved, 40 iterations) | **0.50 +- 0.10** | **0.11 +- 0.02** |
| 6th/7th re-solved with 200 iterations (first 8 spots; 40 iterations: 0.63) | 0.62 +- 0.18 | |

- **Fifth street is where PokerCFR loses most.** About 0.11 small bets per hand, roughly ten times the
  whole-hand bound measured earlier (>= 0.013; that responder could not see the cards precisely, so it missed
  this). Re-solving 6th and 7th street only removes about a fifth of the blueprint's loss, and more re-solve
  iterations change nothing (0.631 -> 0.624): what remains is the blueprint's own fifth-street play.
- **Unsafe re-solving can make things worse**: in 4 of 20 spots the re-solved play is more exploitable than the
  blueprint (e.g. 1.15 -> 1.65), because the re-solve trusts ranges an opponent can shape by playing 5th street
  differently. Phase 3 (safe re-solving) addresses this.
- The spread is large (0.001 to 1.65 per spot): 20 spots give the size, not a precise number.
- Third and fourth street are not measured here (no exact solver reaches them).

So **phase 2 (fifth street solved exactly during play) is worth up to about 0.1 small bets per hand**, by far
the largest gain measured so far.

## Phase 2: fifth street solved during play (first version, done)

`tools/RazzSubgame5.h` (`FifthStreetSubgame`) solves from the start of fifth street, for the ranges the blueprint
gives: fifth- and sixth-street betting with every card exact (both players' down pairs, all 169 pairs of sixth
cards, card removal), then the seventh cards and the showdown **without seventh-street betting** (in play, sixth
and seventh street are re-solved anyway; this solve is for the fifth-street decisions). Discounted CFR,
alternating updates, seventh-card showdowns with `RankRemovalKernel.h`, the pairs of sixth cards in parallel.

Check (`tools/test_subgame5.cpp`): the solver's exact expected value under uniform play against a 3-million-hand
simulation with real cards: 0.18363 vs 0.18362 +- 0.003. Speed: 0.46 s per iteration on 1 core, 0.24 s on 2
(cloud machine; a spot with fairly wide ranges).

Measured like phase 1 (`phase1 ... --fifth-iterations 100 --skip-blueprint-resolve 1`): fifth street played by
this solve (100 iterations), then sixth and seventh street re-solved as the pages do (40 iterations), judged by
the Spot Solver's exact best responses on the same 20 spots:

| From fifth street on (small bets) | per hand reaching 5th | per hand |
|---|---|---|
| Blueprint | 0.61 +- 0.08 | 0.13 |
| As the pages play (blueprint 5th, 6th/7th re-solved) | 0.50 +- 0.10 | 0.11 |
| **5th solved (100 iterations), 6th/7th re-solved** | **0.064 +- 0.015** | **0.014** |

Better in all 20 spots (paired improvement 0.44 +- 0.09). The fifth-street solve took 6-23 s (median 11) on 2
cores. Results: `results/phase2_set1_f100.json`. What is left (0.064) comes from the simplification (no
seventh-street betting in the fifth-street solve), unconverged iterations and the unsafe re-solving.

**Moved into PokerCFR** (`razz/RazzSubgame5.h`, `razz/RazzResolve.h`; `cfr_razz_full play/selfplay`), then made
2.3-2.8 times faster by evaluating all endings of a pair of sixth cards in one batch (`tools/bench_subgame5.cpp`
checks the batched solver against the first version, kept as `tools/RazzSubgame5Ref.h`). Sampling the pairs of
sixth cards, and single precision in the kernel, were tried and dropped (worse at equal time; drift).

Iterations needed (first 8 spots, same judge; `results/phase2_set1_f25.json`, `..._f50.json`):

| Fifth-street iterations | per hand reaching 5th | solve time (2 cores) |
|---|---|---|
| (pages today) | 0.63 +- 0.18 | |
| 25 | 0.074 +- 0.022 | 1.6 s |
| 50 | 0.075 +- 0.018 | 3.1 s |
| 100 | 0.088 +- 0.019 | (11 s before batching) |

25 iterations get the whole gain; the tools use 25 (about 5 s in the Linux workspace on the Mac).

## Phase 3: safe re-solving (measured; not adopted)

Unsafe re-solving takes both ranges as given; an opponent who played the earlier streets differently can exploit
that (with the blueprint on fifth street it made 4 of 20 spots worse). Safe re-solving adds a gadget at the root
of the sixth-street re-solve: the opponent may, with each pair, take an alternative value instead of entering, so
the re-solved strategy does no worse than a reference against any of the opponent's pairs (Burch, Johanson &
Bowling 2014; Brown & Sandholm 2017; DeepStack's continual re-solving).

`tools/phase3.cpp` (headers with the gadget in `tools/phase3/`): fifth street from the fifth-street solve (25
iterations) as now, then sixth and seventh street re-solved with PokerCFR's solver (40 iterations) at every
sixth-street root, for each protected seat; exploitability by the Spot Solver's exact best responses (the best
response may deviate on fifth street, which is what the gadget guards against).

| Sixth/seventh-street re-solving (small bets per hand reaching 5th) | spot 0 | 1 | 2 | 3 | mean |
|---|---|---|---|---|---|
| Unsafe (as now) | 0.153 | 0.052 | 0.066 | 0.027 | **0.075** |
| Safe, reference: the blueprint (best-response values against it) | 0.416 | 0.474 | 0.342 | 0.778 | 0.50 |
| Safe, reference: the fifth-street solve (continual re-solving) | 0.124 | 0.118 | 0.089 | 0.110 | 0.110 |

(The unsafe numbers with PokerCFR's sixth-street solver equal those with the Spot Solver's own re-solves in phase
2: 0.153 on spot 0 both ways.)

- With the blueprint as the reference, the safety margin is loose (the blueprint is weak on sixth street), many
  of the opponent's pairs take their alternative, and the re-solve stops playing well against them.
- With the fifth-street solve as the reference it is much better, but still worse than unsafe on 3 of 4 spots:
  the fifth-street solve's values (no seventh-street betting) are a tighter but imperfect reference.
- Since fifth street is solved (phase 2), unsafe re-solving no longer hurts: what the gadget guards against
  costs less than the gadget itself. So PokerCFR keeps plain re-solving. Not measured: deviations on third and
  fourth street (no exact judge reaches them); results/phase3_set1.json has the numbers.

## Layout

```
TODO.md                    planned work
tools/export_spots.cpp     sample spots and blueprint ranges from PokerCFR
tools/solve_pokercfr.cpp   solve them with PokerCFR's subgame solvers
tools/blueprint.h          the blueprint from PokerCFR/web/data (as the pages use it)
tools/phase1.cpp           phases 1-2: exploitability from fifth street with the Spot Solver's engine
tools/phase3.cpp           phase 3: unsafe against safe re-solving (headers with the gadget in tools/phase3/)
tools/RazzSubgame5Ref.h    phase 2: the first fifth-street solver (now in PokerCFR, batched)
tools/bench_subgame5.cpp   the batched solver against it
tools/test_subgame5.cpp    its check against a simulation, and timing
scripts/make_requests.py   the same spots as Razz Spot Solver requests
scripts/compare.py         values and exploitability side by side
scripts/summarize_phase1.py  phase 1 means and standard errors
scripts/run_phase0.sh      everything above
spots/                     exported spots
results/                   results and comparisons
vendor/json.hpp            nlohmann/json (MIT), as in the Spot Solver
```

## Phase 4: a finer fourth street (abstraction v4, in PokerCFR)

v4 is v2 with fourth street refined: 40 buckets and the opponent's two upcards exactly (60 million information sets,
1.4 GB). A best response with v4's information against the v2 blueprint (11.2 billion iterations, 3 x 50 million
hands; `results/phase4_br_v2_vs_v4responder.log`) finds exploitability >= 0.0130 small bets per hand, of which about
0.0013-0.0015 on fourth street (a v3 responder found 0.0004). A lower bound, but small next to the gains from solving
fifth street on in play (Phase 2: 0.61 -> 0.07 per hand reaching fifth street). Next: the overnight v4 solve
(`ABSTRACTION=v4 BR_ABSTRACTION=v4 OUT=razz_v4 EXPORT=0 tools/solve_razz.sh 8 8`), then head-to-head against v2.

### Result: the 8-hour v4 solve (`results/phase4_v4_8h/`)

19.7 billion iterations (8 hours, about 700k iterations/s). Head to head against the v2 blueprint (20 million deals):
**v4 wins +0.0021 +- 0.0005 small bets per hand**. Best response with v4's information: exploitability >= 0.0102 (1 h),
0.0104 (2 h), 0.0106 (4 h), 0.0113 (8 h), against 0.0130 for v2; no fourth-street gain remains in the breakdown (the
rest is on 5th-7th street, which the pages re-solve). The pages now use v4 (web data 6.9 -> 13 MB).

