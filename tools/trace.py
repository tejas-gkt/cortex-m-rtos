#!/usr/bin/env python3
"""Draws the scheduling events printed by tests/target/inversion.c."""
import argparse

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

SWITCH, PRIO, LOCK, UNLOCK, BLOCK = 1, 2, 3, 4, 5
RUN, HOLD, INK, MUTED, GRID = "#257de0", "#f47230", "#191919", "#666666", "#e4e4e4"


def load(path):
    tasks, events, info = {}, [], {}
    for line in open(path):
        f = line.split()
        if f and f[0] == "task":
            tasks[int(f[1])] = f[2]
        elif f and f[0] == "event":
            events.append(tuple(int(x) for x in f[1:]))
        elif len(f) == 2:
            info[f[0]] = int(f[1])
    return tasks, events, info


def segments(tasks, events, clock):
    """(task, start, end, holds the mutex) for every stretch of running, in ms."""
    out, running, holding, since = [], None, set(), 0
    for t, ev, task, _ in events:
        if ev not in (SWITCH, LOCK, UNLOCK):
            continue
        if running in tasks and t > since:
            out.append((tasks[running], since * 1000 / clock, t * 1000 / clock, running in holding))
        since = t
        if ev == SWITCH:
            running = task
        elif ev == LOCK:
            holding.add(task)
        else:
            holding.discard(task)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("with_inheritance")
    ap.add_argument("without_inheritance")
    ap.add_argument("--out", default="inversion.png")
    a = ap.parse_args()
    fig, axes = plt.subplots(2, 1, figsize=(9, 4.6), sharex=True)
    for ax, path, title in ((axes[0], a.without_inheritance, "Without inheritance"),
                            (axes[1], a.with_inheritance, "With inheritance")):
        tasks, events, info = load(path)
        names = list(tasks.values())
        for name, t0, t1, hold in segments(tasks, events, info["clock"]):
            if t1 - t0 > 0.02:
                ax.barh(names.index(name), t1 - t0, left=t0, height=0.5, color=HOLD if hold else RUN,
                        edgecolor="white", linewidth=1)
        wait = info["wait_us"] / 1000
        ax.annotate("", (3 + wait, -0.42), (3, -0.42), arrowprops=dict(arrowstyle="<->", color=INK, lw=1))
        ax.text(3 + wait / 2, -0.52, f"high waits {wait:.1f} ms", ha="center", va="bottom", color=INK, fontsize=9)
        ax.set_yticks(range(3), names, color=INK)
        ax.set_ylim(2.5, -1.15)
        ax.set_title(title, loc="left", fontsize=11, color=INK)
        ax.grid(axis="x", color=GRID, linewidth=0.8)
        ax.set_axisbelow(True)
        ax.tick_params(length=0, colors=MUTED)
        for s in ax.spines.values():
            s.set_visible(False)
    axes[1].set_xlabel("time in ms", color=MUTED)
    fig.legend(handles=[plt.Rectangle((0, 0), 1, 1, color=RUN), plt.Rectangle((0, 0), 1, 1, color=HOLD)],
               labels=["running", "running with the mutex"], loc="upper right", ncols=2, frameon=False, fontsize=9)
    fig.tight_layout()
    fig.savefig(a.out, dpi=130)


if __name__ == "__main__":
    main()
