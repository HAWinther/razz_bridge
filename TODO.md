# TODO

## Faster sixth/seventh-street subgame solver in PokerCFR (done: items 1 and 3, PokerCFR f7e85ab)

Result: C++ 6x faster per iteration (23 -> 3.9 ms), 7.8x with 2 threads; browser 3x (42 -> 14 ms); the pages
now use 120 iterations instead of 40. See `tools/speedup/README.md`. Not done: item 2 (mostly superseded),
item 4 (fewer iterations), and the seventh-street-only solver (`RazzSubgame.h`, already fast).

Profile (one sixth-street spot, `RazzSubgame6.h`): 23 ms per iteration, single-threaded; compiler flags make
no difference. About 90% of the time is in `terminal()`: the 153 seventh-street showdown/fold endings each
multiply the ~400 x 400 table of three-hidden-card multisets (`K`, `Ksd`) by the opponent's range, for both
players, every iteration. The regret updates are cheap.

Plan, biggest gain first:

1. **Showdown in O(M) instead of O(M^2)** (expected 10-30x): `K(m0, m1)` is a product over ranks of falling
   factorials, and two hands share at most three ranks. Sort hands by low value, use running totals, and
   correct for shared ranks by inclusion-exclusion (at most 8 subsets of a hand's ranks). Port the same to
   `razz_engine.js`: the pages could run 200-400 iterations instead of 40 in the same time (error per hand
   reaching sixth street from ~0.02 to 0.001-0.003 small bets).
2. **Batch the remaining matrix products** (2-4x, mostly superseded by 1): all showdowns share one table, so
   stack the ranges after a seventh card; float32 and SIMD.
3. **Several cores** (~4x on the Mac): within one player's update, the subtrees after the seventh cards are
   independent. Easy in C++; the browser would need several workers.
4. **Fewer iterations**: start from the blueprint's strategy, stop at a target exploitability (a measurement
   costs about two iterations), and try predictive CFR+ against Discounted CFR.

Expected: about 50x faster in C++ (1 + 3), 10-30x in the browser (1).

How: implement 1 and 3 here, check them against the current solver on the 20 Phase 0 spots (values and
exploitability must match), then move them into PokerCFR. Also needed for Phase 2 (exact fifth street).

Not now: a faster blueprint solve (sample only public cards, all private hands at once). The blueprint is
limited by its abstraction, not by solving time; only worth it when Phase 4 needs a long solve.
