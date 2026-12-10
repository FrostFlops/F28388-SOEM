#!/usr/bin/env python3
"""Summarise a CM-master UART log (hw/tools/uartlog.py capture).

usage: python logsum.py LOG [--from SECONDS]

Uses the last boot in the file (from the last "C1: ecat_cpu1 companion"
line) and, of that, the lines after "all slaves OP" whose CM time is at
least --from (default: 3 s after OP).  Prints the totals of the last "cyc"
line, the spread of the per-second windows (period error of the cycle
interrupt, lateness, interrupt time and load, DC error, 0x092C), the echo
check and the last CPU1 echo statistics line.
"""
import re, sys

def nums(s):
    return [int(x) for x in re.findall(r'-?\d+', s)]

def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    path = args[0]
    t_from = None
    if '--from' in args:
        t_from = float(args[args.index('--from') + 1])
    lines = open(path, encoding='ascii', errors='replace').read().splitlines()
    start = 0
    for i, l in enumerate(lines):
        if l.startswith('C1: ecat_cpu1 companion'):
            start = i
    lines = lines[start:]
    t_op = None
    for l in lines:
        m = re.match(r'CM (\d+\.\d+) all slaves OP', l)
        if m:
            t_op = float(m.group(1))
    if t_op is None:
        print('no "all slaves OP" in the last boot')
        return 1
    if t_from is None:
        t_from = t_op + 3.0

    def t(l):
        m = re.match(r'CM (\d+\.\d+) ', l)
        return float(m.group(1)) if m else None

    sel = [l for l in lines if (t(l) is not None and t(l) >= t_from) or l.startswith('C1: echo w')]
    cfg = [l for l in lines if 'cyclic loop: period' in l or 'cycle interrupt: CPU timer' in l
           or 'rx timeout limited' in l or 'dc: PI on' in l]
    for l in cfg:
        print('cfg  ', l)
    cyc = [l for l in sel if ' cyc ' in l]
    if cyc:
        print('last ', cyc[-1])
        print('      %d cyc lines from %.1f s to %s s' % (len(cyc), t_from, t(cyc[-1])))
    isr = [l for l in sel if ' isr: entry' in l]
    if isr:
        per = [re.search(r'per (-?\d+)\.\.(-?\d+) ns load', l) for l in isr]
        per = [(int(m.group(1)), int(m.group(2))) for m in per if m]
        load = [float(re.search(r'load ([\d.]+) %', l).group(1)) for l in isr]
        tisr = [re.search(r' isr (\d+)\.\.(\d+) ', l) for l in isr]
        tisr = [(int(m.group(1)), int(m.group(2))) for m in tisr if m]
        late = [re.search(r'late (\d+) early (\d+)', l) for l in isr]
        ent = [re.search(r'entry (\d+)\.\.(\d+)', l) for l in isr]
        print('isr   %d windows: period error %d..%d ns (worst window), per-window max |err| median %d ns;'
              ' isr %d..%d ns; load %.2f..%.2f %%; entry max %d ns; late %s early %s' % (
                  len(isr), min(p[0] for p in per), max(p[1] for p in per),
                  sorted(max(-p[0], p[1]) for p in per)[len(per) // 2],
                  min(x[0] for x in tisr), max(x[1] for x in tisr), min(load), max(load),
                  max(int(m.group(2)) for m in ent if m),
                  late[-1].group(1) if late[-1] else '?', late[-1].group(2) if late[-1] else '?'))
    dc = [l for l in sel if ' dc: err' in l]
    if dc:
        ev = [re.search(r'err (-?\d+)/(-?\d+)/(-?\d+)', l) for l in dc]
        ev = [(int(m.group(1)), int(m.group(3))) for m in ev if m]
        lock = sum(1 for l in dc if 'lock 1' in l)
        print('dc    %d windows, lock 1 in %d; DC error %d..%d ns; last: %s' % (
            len(dc), lock, min(e[0] for e in ev), max(e[1] for e in ev), dc[-1].split(' dc: ')[1][:120]))
        # running totals: lock losses, and (since the lock hysteresis) samples above the
        # lock threshold that did not drop the flag; logs from before it have no "band"
        tot = [re.search(r'\(lost (\d+)\).*?jump (\d+)(?: band (\d+))?', l) for l in dc]
        tot = [m for m in tot if m]
        if tot:
            band = '%s (+%s in these windows)' % (tot[-1].group(3), int(tot[-1].group(3)) - int(tot[0].group(3))) \
                if tot[-1].group(3) is not None and tot[0].group(3) is not None else '-'
            print('      lost %s (+%d in these windows), jump %s, band %s' % (
                tot[-1].group(1), int(tot[-1].group(1)) - int(tot[0].group(1)), tot[-1].group(2), band))
    nodc = [l for l in sel if 'dc: no valid DC time' in l]
    if nodc:
        print('dc    %d windows without a valid DC time' % len(nodc))
    dd = [l for l in sel if ' dc diff ' in l and 'no reading' not in l]
    if dd:
        dv = [re.search(r'(-?\d+)/(-?\d+)/(-?\d+) ns', l) for l in dd]
        dv = [(int(m.group(1)), int(m.group(3))) for m in dv if m]
        print('0x92C %d windows: %d..%d ns' % (len(dd), min(x[0] for x in dv), max(x[1] for x in dv)))
    ec = [l for l in sel if ' echo s2:' in l]
    if ec:
        print('echo ', ec[-1].split(' echo ')[1])
    c1 = [l for l in sel if l.startswith('C1: echo w')]
    if c1:
        print('cpu1 ', c1[-1])
    other = [l for l in sel if re.search(r'state check|DC: slave|WARNING|TEST ESC|rx timeout limited|osal:', l)]
    for l in other[:20]:
        print('note ', l)
    return 0

if __name__ == '__main__':
    sys.exit(main())
