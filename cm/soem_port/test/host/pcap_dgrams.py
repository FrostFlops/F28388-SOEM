#!/usr/bin/env python3
"""pcap_dgrams.py -- TEST ONLY: decode and compare EtherCAT captures.

  pcap_dgrams.py dump A.pcap [N]        print the first N frames (default 40)
  pcap_dgrams.py cmp  A.pcap B.pcap     compare the master's request frames
  pcap_dgrams.py stats A.pcap           count the master's request datagrams per
                                        command, stand-alone FRMW 0x0910 frames,
                                        the SYNC0 activation writes (0x0981),
                                        mailbox writes (FPWR 0x1000, esc_sim SM0)
                                        and AL control writes (0x0120) per value

Comparison model (what "the port builds identical datagrams" means):
  * only frames sent by the master (source MAC byte 0 without the 0x02 bit
    that every ESC sets on the way back) are compared;
  * per frame: Ethernet destination / EtherType, EtherCAT header, and every
    datagram's command, index, ADP, ADO, length, "more" flag, IRQ and data;
  * data of writes to the DC registers 0x0900-0x09FF is masked (it carries
    the master's clock), so is the 64-bit DC time inside LRW/FRMW frames;
  * runs of identical polls (e.g. EEPROM busy or AL status polling, whose
    count depends on timing) are collapsed before comparing; the raw and
    collapsed counts are both reported.
Exit 0 if the collapsed request sequences are identical.
Standard library only.
"""
import struct
import sys

CMD = ['NOP', 'APRD', 'APWR', 'APRW', 'FPRD', 'FPWR', 'FPRW', 'BRD', 'BWR', 'BRW',
       'LRD', 'LWR', 'LRW', 'ARMW', 'FRMW']


def frames(path):
    with open(path, 'rb') as f:
        hdr = f.read(24)
        magic = struct.unpack('<I', hdr[:4])[0]
        en = '<' if magic in (0xA1B2C3D4, 0xA1B23C4D) else '>'
        nano = magic in (0xA1B23C4D, 0x4D3CB2A1)
        while True:
            ph = f.read(16)
            if len(ph) < 16:
                return
            ts, tu, incl, _ = struct.unpack(en + 'IIII', ph)
            yield ts + tu / (1e9 if nano else 1e6), f.read(incl)


def decode(fr):
    if len(fr) < 16:
        return None
    off = 12
    et = struct.unpack('>H', fr[off:off + 2])[0]
    if et != 0x88A4:
        return None
    eh = struct.unpack('<H', fr[off + 2:off + 4])[0]
    p = off + 4
    end = min(len(fr), p + (eh & 0x7FF))
    dgs = []
    while p + 12 <= end:
        cmd, idx, adp, ado, lf, irq = struct.unpack('<BBHHHH', fr[p:p + 10])
        dl = lf & 0x7FF
        data = fr[p + 10:p + 10 + dl]
        wkc = struct.unpack('<H', fr[p + 10 + dl:p + 12 + dl])[0] if p + 12 + dl <= len(fr) else None
        dgs.append({'cmd': cmd, 'idx': idx, 'adp': adp, 'ado': ado, 'len': dl,
                    'more': (lf >> 15) & 1, 'flags': lf & 0x7800, 'irq': irq, 'data': data, 'wkc': wkc})
        p += 12 + dl
        if not (lf & 0x8000):
            break
    return {'da': fr[0:6], 'sa': fr[6:12], 'reply': bool(fr[6] & 0x02), 'ehdr': eh,
            'dgs': dgs, 'len': len(fr)}


def cmdname(c):
    return CMD[c] if c < len(CMD) else str(c)


def masked(d):
    data = d['data']
    if d['cmd'] in (1, 2, 3, 4, 5, 6, 7, 8, 9, 13, 14) and 0x0900 <= d['ado'] <= 0x09FF:
        return b'<dc>'
    return data


def key(fr, with_idx):
    out = [fr['da'], fr['ehdr']]
    for d in fr['dgs']:
        out.append((d['cmd'], d['idx'] if with_idx else None, d['adp'], d['ado'], d['len'],
                    d['more'], d['flags'], d['irq'], masked(d)))
    return tuple(out)


def requests(path):
    out = []
    for ts, raw in frames(path):
        fr = decode(raw)
        if fr and not fr['reply']:
            out.append(fr)
    return out


def collapse(seq):
    res = []
    for fr in seq:
        k = key(fr, False)
        if res and res[-1][0] == k:
            res[-1][1] += 1
        else:
            res.append([k, 1, fr])
    return res


def fmt(fr):
    parts = []
    for d in fr['dgs']:
        parts.append('%s i%d adp=%04x ado=%04x len=%d%s' % (
            cmdname(d['cmd']), d['idx'], d['adp'], d['ado'], d['len'],
            (' data=' + d['data'][:8].hex()) if d['len'] else ''))
    return ' | '.join(parts)


def dump(path, n):
    for i, (ts, raw) in enumerate(frames(path)):
        if i >= n:
            break
        fr = decode(raw)
        if not fr:
            print('%4d %.6f non-EtherCAT' % (i, ts))
            continue
        print('%4d %.6f %s sa=%s len=%d %s' % (i, ts, 'R' if fr['reply'] else 'Q', fr['sa'].hex(':'),
                                               fr['len'], fmt(fr)))


def cmp(a_path, b_path):
    a, b = requests(a_path), requests(b_path)
    print('request frames: A %d, B %d' % (len(a), len(b)))
    sa_a = sorted({fr['sa'].hex(':') for fr in a})
    sa_b = sorted({fr['sa'].hex(':') for fr in b})
    print('source MACs: A %s, B %s' % (sa_a, sa_b))
    raw_same = [key(x, True) for x in a] == [key(y, True) for y in b]
    print('raw sequences (incl. index, all polls) identical: %s' % raw_same)
    ca, cb = collapse(a), collapse(b)
    print('after collapsing identical consecutive polls: A %d, B %d' % (len(ca), len(cb)))
    n = min(len(ca), len(cb))
    first = None
    for i in range(n):
        if ca[i][0] != cb[i][0]:
            first = i
            break
    if first is None and len(ca) == len(cb):
        idx_same = [tuple(d['idx'] for d in x[2]['dgs']) for x in ca] == \
                   [tuple(d['idx'] for d in y[2]['dgs']) for y in cb]
        print('collapsed sequences identical (datagram index of each first frame equal: %s)' % idx_same)
        dgs = sum(len(x[2]['dgs']) for x in ca)
        cmds = {}
        for x in ca:
            for d in x[2]['dgs']:
                cmds[cmdname(d['cmd'])] = cmds.get(cmdname(d['cmd']), 0) + 1
        print('compared %d distinct request frames, %d datagrams: %s' % (
            len(ca), dgs, ', '.join('%s %d' % kv for kv in sorted(cmds.items()))))
        return 0
    if first is None:
        first = n
    print('FIRST DIFFERENCE at collapsed frame %d' % first)
    for i in range(max(0, first - 3), min(first + 4, max(len(ca), len(cb)))):
        la = ('x%d %s' % (ca[i][1], fmt(ca[i][2]))) if i < len(ca) else '-'
        lb = ('x%d %s' % (cb[i][1], fmt(cb[i][2]))) if i < len(cb) else '-'
        mark = '  ' if i < first else '!!'
        print('%s A[%d] %s' % (mark, i, la))
        print('%s B[%d] %s' % (mark, i, lb))
    return 1


def stats(path):
    count = {}
    frmw_alone = 0
    sync0 = []
    mbx_wr = 0
    alctl = {}
    for fr in requests(path):
        for d in fr['dgs']:
            n = cmdname(d['cmd'])
            count[n] = count.get(n, 0) + 1
            if d['cmd'] == 5 and d['ado'] == 0x0981 and d['len'] == 1:
                sync0.append('%04x=%02x' % (d['adp'], d['data'][0]))
            if d['cmd'] == 5 and d['ado'] == 0x1000 and d['len'] >= 6:
                mbx_wr += 1   # mailbox write (esc_sim SM0 at 0x1000)
            if d['cmd'] in (2, 5, 8) and d['ado'] == 0x0120 and d['len'] >= 1:
                v = d['data'][0] & 0x1F   # requested state (+ error ack bit)
                alctl[v] = alctl.get(v, 0) + 1
        if len(fr['dgs']) == 1 and fr['dgs'][0]['cmd'] == 14 and fr['dgs'][0]['ado'] == 0x0910:
            frmw_alone += 1
    print('datagrams: ' + ' '.join('%s=%d' % (k, count[k]) for k in sorted(count)))
    print('frmw_0910_alone=%d' % frmw_alone)
    print('fpwr_0981: ' + (' '.join(sync0) if sync0 else '-'))
    print('fpwr_1000_mbx=%d' % mbx_wr)
    print('alctl: ' + (' '.join('%02x=%d' % (k, alctl[k]) for k in sorted(alctl)) if alctl else '-'))
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == 'stats':
        return stats(sys.argv[2])
    if len(sys.argv) >= 3 and sys.argv[1] == 'dump':
        dump(sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 40)
        return 0
    if len(sys.argv) == 4 and sys.argv[1] == 'cmp':
        return cmp(sys.argv[2], sys.argv[3])
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main())
