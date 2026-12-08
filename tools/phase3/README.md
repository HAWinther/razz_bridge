Phase 3 versions of PokerCFR's razz/RazzSubgame6.h and razz/RazzSubgame5.h (from PokerCFR 8cb5b4d) with:

- `SixthStreetSubgame::set_safe(protected player, alternative values)`: the safe re-solving gadget (the opponent may
  take an alternative value per pair at the root), `best_response_values`, `counterfactual_values`;
- `FifthStreetSubgame::strategy6(...)`: the fifth-street solve's sixth-street strategy (for continual re-solving).

Not moved into PokerCFR: measured, neither safe variant beat plain re-solving (see the README, phase 3).
Build phase3 with `-Itools/phase3` before PokerCFR's include folders.
