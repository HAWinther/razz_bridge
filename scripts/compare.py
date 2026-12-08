#!/usr/bin/env python3
"""Compares PokerCFR's subgame solutions with the Razz Spot Solver's on the same spots.

    python3 scripts/compare.py spots/set1.json results/set1_pokercfr.json results/set1_spot [out.md]

Both game values are seat 0's net value in small bets (the Spot Solver's chips / 10). Two solutions of the same
game can differ by at most twice the sum of their exploitabilities (half the NashConv each), so |difference| <= that bound is the check.
"""
import glob, json, os, sys

SCALE = 10
spots = json.load(open(sys.argv[1]))["spots"]
pc = json.load(open(sys.argv[2]))
spot_dir = sys.argv[3]
rows, worst = [], 0.0
for i, (s, p) in enumerate(zip(spots, pc)):
    last = p["curve"][-1]
    res = json.load(open(glob.glob(os.path.join(spot_dir, f"spot{i:02d}_*.result.json"))[0]))
    q = res["quality"]
    v_spot, e_spot = q["value_seat0"] / SCALE, q["exploitability_chips"] / SCALE
    diff = last["value_seat0"] - v_spot
    bound = 2 * (last["exploitability"] + e_spot)   # v* lies within [-BR1, BR0] of each profile: a band of 2 x exploitability
    worst = max(worst, abs(diff) / bound if bound > 0 else float("inf"))
    rows.append((i, s["street"], " vs ".join(s["boards"]), s["contribution"], last["value_seat0"], last["exploitability"],
                 v_spot, e_spot, diff, bound, abs(diff) <= bound, res["elapsed_wall_seconds"], last["seconds"]))
lines = ["| # | Street | Boards (seat 0 acts first) | Each put in | PokerCFR value | PokerCFR expl. | Spot Solver value | Spot Solver expl. | Difference | Bound | OK | Spot Solver s | PokerCFR s |",
         "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
for r in rows:
    lines.append("| %d | %dth | %s | %.1f | %.5f | %.1e | %.5f | %.1e | %+.1e | %.1e | %s | %.1f | %.1f |" % (
        r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], "yes" if r[10] else "**no**", r[11], r[12]))
ok = sum(r[10] for r in rows)
lines.append("")
lines.append(f"{ok} of {len(rows)} spots agree within the bound; largest |difference| / bound = {worst:.2f}.")
text = "\n".join(lines)
print(text)
if len(sys.argv) > 4:
    open(sys.argv[4], "w").write(text + "\n")
