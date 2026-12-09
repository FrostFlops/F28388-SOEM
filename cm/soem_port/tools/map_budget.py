#!/usr/bin/env python3
"""Print the RAM / flash budget of a TI Arm (armlnk) map file.

  python -I map_budget.py <image>.map [--top N]

Shows the memory regions (used/length), the RAM output sections, the
largest objects in them and the module summary grouped as SOEM upstream /
port / application / NIC + log / C2000Ware / RTS. Standard library only.
"""
import re
import sys
from collections import OrderedDict

RAM_SECTIONS = ('.bss', '.data', '.sysmem', '.stack', '.nicbuf_rx', '.nicbuf_tx', '.vftable',
                '.vtable', '.TI.ramfunc', 'ecat_ipc_c1', 'ecat_ipc_log', 'MSGRAM_CM_TO_CPU1',
                'MSGRAM_CPU1_TO_CM', 'MSGRAM_CM_TO_CPU2', 'MSGRAM_CPU2_TO_CM')

RE_REGION = re.compile(r'^\s+(\S+)\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+([0-9a-f]{8})')
RE_SECT = re.compile(r'^(\S+)\s+0\s+([0-9a-f]{8})\s+([0-9a-f]{8})')
RE_SECT_CONT = re.compile(r'^\*\s+0\s+([0-9a-f]{8})\s+([0-9a-f]{8})')
RE_NAME_ONLY = re.compile(r'^(\S+)\s*$')
RE_INPUT = re.compile(r'^\s+([0-9a-f]{8})\s+([0-9a-f]{8})\s+(.*)$')
RE_MOD = re.compile(r'^\s+(\S.*?)\s+(\d+)\s+(\d+)\s+(\d+)\s*$')


def regions(text):
    print('== memory regions (bytes)')
    in_mem = False
    for ln in text:
        if ln.startswith('MEMORY CONFIGURATION'):
            in_mem = True
            continue
        if ln.startswith('SEGMENT ALLOCATION'):
            break
        m = RE_REGION.match(ln)
        if in_mem and m and int(m.group(4), 16):
            used, length = int(m.group(4), 16), int(m.group(3), 16)
            print('  %-18s %7d / %-7d %5.1f%%' % (m.group(1), used, length, 100.0 * used / length))


def ram_sections(text, top):
    objs, sects, cur, pending = [], [], None, None
    for ln in text:
        if ln.startswith(('MODULE SUMMARY', 'GLOBAL SYMBOLS')):
            break
        m2 = RE_SECT_CONT.match(ln) if pending else None
        m = None if m2 else RE_SECT.match(ln)
        if m or m2:
            name = m.group(1) if m else pending
            addr, size = (m.group(2), m.group(3)) if m else (m2.group(1), m2.group(2))
            pending = None
            cur = name if name.startswith(RAM_SECTIONS) else None
            if cur:
                sects.append((int(size, 16), name, addr))
            continue
        mn = RE_NAME_ONLY.match(ln)
        if mn and not ln.startswith('*'):
            pending, cur = mn.group(1), None
            continue
        if re.match(r'^\S', ln):
            cur = None
            continue
        if cur:
            mi = RE_INPUT.match(ln)
            if mi and 'HOLE' not in mi.group(3):
                objs.append((int(mi.group(2), 16), cur, mi.group(3).strip()))
    print('\n== RAM output sections (total size)')
    for size, name, addr in sorted(sects, reverse=True):
        print('  %7d  %-18s at 0x%s' % (size, name, addr))
    print('\n== largest RAM objects')
    for size, sect, what in sorted(objs, reverse=True)[:top]:
        print('  %7d  %-14s %s' % (size, sect, what))


def modules(text):
    groups = OrderedDict((k, [0, 0, 0]) for k in
                         ('SOEM upstream (third_party/SOEM/src)', 'port (soem_port)', 'application',
                          'NIC + log (cm/nic, cm/cm_common)', 'C2000Ware (startup, driverlib)',
                          'TI RTS', 'stack/heap/linker'))
    in_sum, cur = False, ''
    for ln in text:
        if ln.startswith('MODULE SUMMARY'):
            in_sum = True
            continue
        if in_sum and ln.startswith('LINKER GENERATED COPY TABLES'):
            break
        if not in_sum:
            continue
        m = RE_MOD.match(ln)
        if not m:
            if re.match(r'^\s{4}\S', ln):
                cur = ln.strip()
            continue
        name, c, r, w = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
        if name.startswith(('Total', 'Grand', '+--', 'Module')):
            continue
        if name in ('Heap:', 'Stack:', 'Linker Generated:'):
            g = 'stack/heap/linker'
        elif 'soem_upstream' in cur:
            g = 'SOEM upstream (third_party/SOEM/src)'
        elif 'soem_port' in cur:
            g = 'port (soem_port)'
        elif cur.replace('\\', '/').endswith('/app/'):
            g = 'application'
        elif 'nic' in cur or 'cm_common' in cur:
            g = 'NIC + log (cm/nic, cm/cm_common)'
        elif 'rtsv7M4' in cur or 'ti-cgt-arm' in cur:
            g = 'TI RTS'
        else:
            g = 'C2000Ware (startup, driverlib)'
        for i, v in enumerate((c, r, w)):
            groups[g][i] += v
    print('\n== module summary            code   ro data  rw data')
    tot = [0, 0, 0]
    for g, v in groups.items():
        print('  %-40s %7d %7d %7d' % (g, v[0], v[1], v[2]))
        tot = [a + b for a, b in zip(tot, v)]
    print('  %-40s %7d %7d %7d' % ('total', tot[0], tot[1], tot[2]))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    top = int(sys.argv[sys.argv.index('--top') + 1]) if '--top' in sys.argv else 12
    text = open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines()
    regions(text)
    ram_sections(text, top)
    modules(text)
    return 0


if __name__ == '__main__':
    sys.exit(main())
