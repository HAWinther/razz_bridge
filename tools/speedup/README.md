# The sixth-street speed-up (done; now in PokerCFR, commit f7e85ab)

How it was developed and checked, before it moved into PokerCFR:

- `RankRemovalKernel.h`: showdown/fold values with exact card removal in O(M) (now `PokerCFR/razz/`).
- `RazzSubgame6Fast.h`: PokerCFR's `RazzSubgame6.h` using it, plus parallel subtrees (now `RazzSubgame6.h`).
- `bench_subgame6.cpp`: the original against the fast version on the phase-0 sixth-street spots. To rerun it,
  compile against PokerCFR before f7e85ab (the original class).
- `razz_engine_before.js`, `jsbench.js`: the same for the browser engine (old against new).

Results (10 phase-0 sixth-street spots, cloud machine, 2 cores):

| | before | after |
|---|---|---|
| C++, per iteration, 1 thread | 23 ms | 3.9 ms (6x) |
| C++, 100 iterations incl. evaluation, 10 spots, 2 threads | 22 s | 2.8 s (7.8x) |
| Browser engine (node), per iteration | 42 ms | 14 ms (3x) |
| Same strategy evaluated by both (C++) | | differences 1.8e-14 |
| Strategies after 40 iterations (JS) | | differences < 1e-9 |

The pages now solve sixth street with 120 iterations (about 2.4 s in a worker on 2 cores) instead of 40.
