"""Checks tools/rta.py against a textbook example and against brute force."""
import pathlib
import random
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / "tools"))
from rta import blocking, response


def simulate(tasks, offsets, horizon):
    """One time unit per step, priority inheritance. Returns the worst responses."""
    jobs, worst = [], {t["name"]: 0 for t in tasks}
    owner = {}
    for now in range(horizon):
        for t, o in zip(tasks, offsets):
            if now >= o and (now - o) % t["period"] == 0:
                jobs.append({"t": t, "start": now, "left": list(t["units"])})
        while jobs:
            def rank(j):
                """Own priority or that of anyone waiting for a mutex j owns."""
                return max([j["t"]["priority"]] + [k["t"]["priority"] for k in jobs
                           if k is not j and k["left"][0] and owner.get(k["left"][0]) is j])
            runnable = [j for j in jobs if not j["left"][0] or owner.get(j["left"][0]) in (None, j)]
            j = max(runnable, key=lambda x: (rank(x), -x["start"]))
            break
        else:
            continue
        m = j["left"].pop(0)
        if m:
            owner[m] = j
            if not j["left"] or j["left"][0] != m:
                owner[m] = None
        if not j["left"]:
            jobs.remove(j)
            n = j["t"]["name"]
            worst[n] = max(worst[n], now + 1 - j["start"])
    return worst


def random_tasks(rng, mutexes):
    n = rng.randint(2, 5)
    out = []
    for i in range(n):
        period = rng.choice([10, 15, 20, 30, 40, 60])
        cost = rng.randint(1, max(1, period // (n + 1)))
        units = [None] * cost
        sections = {}
        at = 0
        for m in rng.sample(mutexes, len(mutexes)):
            length = rng.randint(0, 3)
            if length and at + length <= cost:
                units[at:at + length] = [m] * length
                sections[m] = length
                at += length
        out.append({"name": f"t{i}", "period": period, "cost": cost, "units": units, "sections": sections})
    out.sort(key=lambda t: t["period"])
    for i, t in enumerate(out):
        t["priority"] = n - i
    return out


# Burns and Wellings: periods 80, 40, 20 and costs 40, 10, 5 give 80, 15, 5
book = [dict(name=n, period=p, cost=c, priority=q) for n, p, c, q in (("a", 80, 40, 1), ("b", 40, 10, 2), ("c", 20, 5, 3))]
assert [response(book, t) for t in book] == [80, 15, 5]
assert response([dict(name="x", period=10, cost=6, priority=2), y := dict(name="y", period=12, cost=6, priority=1)], y) is None

rng = random.Random(1)
exact = checked = tight = 0
for _ in range(400): # without mutexes the bound is reached when all start together
    ts = random_tasks(rng, [])
    r = {t["name"]: response(ts, t) for t in ts}
    if None in r.values():
        continue
    assert simulate(ts, [0] * len(ts), 60) == r, ts
    exact += 1
for _ in range(1200): # with mutexes it must never be exceeded
    ts = random_tasks(rng, ["p", "q"])
    r = {t["name"]: response(ts, t) for t in ts}
    if None in r.values():
        continue
    w = simulate(ts, [rng.randrange(t["period"]) for t in ts], 300)
    for t in ts:
        assert w[t["name"]] <= r[t["name"]], (ts, w, r)
        # The blocking task must start one step earlier, so one step is always left.
        tight += w[t["name"]] == r[t["name"]] - 1 and blocking(ts, t) > 0
        checked += 1
assert exact > 100 and checked > 1000 and tight > 20
print(f"ok   rta: {exact} task sets exact, {checked} tasks with mutexes within bound, {tight} of those come as close as possible")
