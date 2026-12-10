#!/usr/bin/env python3
"""Thin a long board UART log (keeps every non-periodic line and the running totals).

usage: logthin.py IN.log OUT.log [EVERY_S] [EDGE_S]

Keeps every line except the periodic status lines (cyc, isr, isr hist, echo,
pd, dc, dc diff and the CPU1 "C1: echo" line). Periodic lines are kept for
the first and last EDGE_S seconds of CM time (default 60) and once every
EVERY_S seconds (default 60) in between. A CPU1 status line is kept when the
CM line printed just before it was kept. Logs only grow by fixed windows, so
the thinned log still carries the running totals of the full one.
"""
import re
import sys

PERIODIC = re.compile(r"^CM (\d+\.\d+) (cyc |isr: |isr hist |echo |pd: |dc: |dc diff )")
CM_TIME = re.compile(r"^CM (\d+\.\d+) ")


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    every = float(sys.argv[3]) if len(sys.argv) > 3 else 60.0
    edge = float(sys.argv[4]) if len(sys.argv) > 4 else 60.0
    with open(src, encoding="utf-8", errors="replace") as f:
        lines = f.read().splitlines()
    # the CM clock restarts at 0 when a new image boots: thin by the last boot only
    boot = 0
    prev = -1.0
    last_t = 0.0
    for i, ln in enumerate(lines):
        m = CM_TIME.match(ln)
        if m:
            t = float(m.group(1))
            if t < prev:
                boot = i
            prev = t
            last_t = t
    kept, last_cm_kept = [], True
    for i, ln in enumerate(lines):
        if ln.startswith("C1: echo"):
            if last_cm_kept or i < boot:
                kept.append(ln)
            continue
        m = PERIODIC.match(ln)
        if i < boot or not m:
            kept.append(ln)
            last_cm_kept = True
            continue
        t = float(m.group(1))
        keep = t < edge or t > last_t - edge or int(t) % int(every) == 0
        if keep:
            kept.append(ln)
        last_cm_kept = keep
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(kept) + "\n")
    print(f"{src}: {len(lines)} lines -> {dst}: {len(kept)} lines "
          f"(periodic lines every {every:g} s, all in the first/last {edge:g} s)")


if __name__ == "__main__":
    main()
