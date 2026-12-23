#!/usr/bin/env python3
"""Worst-case response times of periodic tasks under fixed priorities.

Reads one JSON object per line: first the clock and kernel costs, then the tasks,
as printed by tests/target/timing.c. Costs are in clock cycles:

  {"clock": 25000000, "tick": 60, "switch": 140}
  {"name": "control", "priority": 9, "period_ms": 5, "cost": 25000,
   "sections": {"m0": 5000}}

"deadline_ms" is optional and defaults to the period. "sections" gives the longest
time the task holds each mutex. A task may hold only one mutex at a time.
"""
import argparse
import json
import math
import sys


def blocking(tasks, me):
    """Longest delay by less urgent tasks under priority inheritance.

    A less urgent task can delay `me` only while it holds a mutex that `me` or a
    more urgent task also uses. Each such task does so at most once, and so does
    each mutex; the smaller of the two sums is a valid bound."""
    lower = [t for t in tasks if t["priority"] < me["priority"]]
    used_above = {m for t in tasks if t["priority"] >= me["priority"]
                  for m, c in t.get("sections", {}).items() if c}
    held = [{m: c for m, c in t.get("sections", {}).items() if m in used_above and c} for t in lower]
    per_task = sum(max(h.values(), default=0) for h in held)
    per_mutex = sum(max((h.get(m, 0) for h in held), default=0) for m in used_above)
    return min(per_task, per_mutex)


def response(tasks, me, tick_period=0, tick=0, switch=0):
    """Smallest R with R = C + B + interference(R), or None beyond the period.

    Every job pays for two switches, and each wait for a mutex for two more."""
    def full(t):
        waits = sum(1 for c in t.get("sections", {}).values() if c)
        return t["cost"] + 2 * switch * (1 + waits)

    others = [t for t in tasks if t is not me and t["priority"] >= me["priority"]]
    base = full(me) + blocking(tasks, me) + switch
    r = base
    while r <= me["period"]:
        new = base + sum(math.ceil(r / t["period"]) * full(t) for t in others)
        if tick_period:
            new += (math.ceil(r / tick_period) + 1) * tick
        if new == r:
            return r
        r = new
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--tick-us", type=float, default=1000)
    ap.add_argument("--check", action="store_true", help="fail if a deadline or a measured time exceeds its bound")
    a = ap.parse_args()
    with open(a.file) as f:
        rows = [json.loads(line) for line in f if line.startswith("{")]
    system, tasks = rows[0], rows[1:]
    ms = system["clock"] / 1000
    for t in tasks:
        t["period"] = t["period_ms"] * ms
    load = sum(t["cost"] / t["period"] for t in tasks)
    print(f"load {load:.1%}, tick {system['tick']} cycles, switch {system['switch']} cycles\n")
    print(f"{'task':10}{'period':>8}{'cost':>8}{'blocked':>9}{'bound':>8}{'measured':>10}{'jobs':>7}   (ms)")
    good = True
    for t in sorted(tasks, key=lambda x: -x["priority"]):
        r = response(tasks, t, a.tick_us * ms / 1000, system["tick"], system["switch"])
        ok = r is not None and r <= t.get("deadline_ms", t["period_ms"]) * ms
        note = "" if ok else "  may miss its deadline"
        if "worst" in t:
            if r is not None and t["worst"] > r:
                ok, note = False, "  MEASURED ABOVE BOUND"
            if t.get("misses"):
                ok, note = False, f"  {t['misses']} deadlines missed"
        good &= ok
        bound = f"{r / ms:.2f}" if r is not None else "-"
        seen = f"{t['worst'] / ms:.2f}" if "worst" in t else "-"
        print(f"{t['name']:10}{t['period_ms']:8}{t['cost'] / ms:8.2f}{blocking(tasks, t) / ms:9.2f}"
              f"{bound:>8}{seen:>10}{t.get('jobs', '-'):>7}{note}")
    if a.check:
        if not all("worst" in t for t in tasks) or not tasks:
            sys.exit("no measurements in the input")
        sys.exit(0 if good else 1)


if __name__ == "__main__":
    main()
