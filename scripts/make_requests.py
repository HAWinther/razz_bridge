#!/usr/bin/env python3
"""Writes a Razz Spot Solver request (razz-engine solve) for each spot of an export_spots file.

Units: PokerCFR plays in small bets (ante 0.2, bring-in 0.3, bets 1/2). The Spot Solver needs integer chips, so
everything is multiplied by 10: big bet 20, contributions in tenths of a small bet. Values come back x10.

    python3 scripts/make_requests.py spots/set1.json spots/set1 [iterations] [check_every]
"""
import json, os, sys

RANKS = "A23456789TJQK"
SCALE = 10


def clean(likelihood):
    mx = max(likelihood)
    return [x / mx if x / mx >= 1e-9 else 0.0 for x in likelihood]


def requests(spot, iterations, check_every, out_dir, name):
    street = spot["street"]
    boards = [list(b) for b in spot["boards"]]
    inventory = [4] * 13
    for b in boards:
        for c in b:
            inventory[RANKS.index(c)] -= 1
    ranges = []
    for seat in range(2):
        L = clean(spot["likelihood"][seat])
        entries, k = [], 0
        for a in range(13):
            for b in range(a, 13):
                w = L[k]; k += 1
                if w <= 0 or inventory[a] < 1 + (a == b) or inventory[b] < 1:
                    continue
                if street == 6:
                    entries.append({"ranks": [RANKS[a], RANKS[b]], "weight": w})
                else:
                    for z in range(13):
                        if inventory[z] > (a == z) + (b == z):
                            entries.append({"ranks": [RANKS[a], RANKS[b]], "seventh": RANKS[z], "weight": w})
        ranges.append(entries)
    paid = round(SCALE * spot["contribution"])
    return {
        "spot": {
            "game": "rank-hu-sixth-v1" if street == 6 else "rank-hu-seventh-v1",
            "boards": boards, "ranges": ranges, "paid": [paid, paid], "bet": 2 * SCALE, "bet_cap": 4,
        },
        "output": name + ".result.json",
        "iterations": iterations, "check_every": check_every, "seconds": 28800, "memory_mb": 8192,
        "threads": int(os.environ.get("THREADS", "4")), "target_pot_fraction": 1e-6,
    }


def main():
    spots = json.load(open(sys.argv[1]))["spots"]
    out_dir = sys.argv[2]
    iterations = int(sys.argv[3]) if len(sys.argv) > 3 else 1000
    check_every = int(sys.argv[4]) if len(sys.argv) > 4 else 250
    os.makedirs(out_dir, exist_ok=True)
    for i, spot in enumerate(spots):
        name = f"spot{i:02d}_{spot['street']}th"
        with open(os.path.join(out_dir, name + ".request.json"), "w") as f:
            json.dump(requests(spot, iterations, check_every, out_dir, name), f)
    print(f"{len(spots)} requests in {out_dir}")


if __name__ == "__main__":
    main()
