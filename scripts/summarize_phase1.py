#!/usr/bin/env python3
"""Summarizes phase1 results: mean exploitability per hand reaching fifth street (spots are sampled from the
blueprint's own play, so the plain mean is the expectation), with standard errors, and per hand overall.

    python3 scripts/summarize_phase1.py results/phase1_set1_r40.json [more.json ...]
"""
import json, math, sys


def stats(xs):
    n = len(xs)
    m = sum(xs) / n
    se = math.sqrt(sum((x - m) ** 2 for x in xs) / (n - 1) / n) if n > 1 else float("nan")
    return m, se


for path in sys.argv[1:]:
    d = json.load(open(path))
    spots = d["spots"]
    reach = d["hands_reaching_fifth"] / d["hands_sampled"]
    print(f"{path}: {len(spots)} spots; {d['hands_reaching_fifth']} of {d['hands_sampled']} sampled hands reach fifth street ({reach:.0%})")
    for key in ("blueprint", "resolved", "exact"):
        xs = [s[key]["exploitability"] for s in spots if s.get(key)]
        if not xs:
            continue
        m, se = stats(xs)
        extra = f" ({spots[0].get('resolve_iterations')} re-solve iterations)" if key == "resolved" else ""
        print(f"  {key:9s}{extra}: {m:.3f} +- {se:.3f} small bets per hand reaching 5th; {m * reach:.3f} +- {se * reach:.3f} per hand"
              f"  [min {min(xs):.3f}, max {max(xs):.3f}]")
