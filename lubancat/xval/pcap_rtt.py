#!/usr/bin/env python3
"""pcap_rtt.py X.pcap [...] - 主站侧抓包的请求->应答时间与未应答帧统计 (交叉验证用)

按 "第一个 datagram 的 index + 命令" 配对: 同一 key 第一次出现视为请求, 第二次视为应答
(IgH 的主站 MAC 02:... 本身已置 locally-administered 位, 应答的源 MAC 与请求相同, 不能靠 MAC 区分方向)。
同时统计应答中 WKC 的分布 (按命令)。
"""
import struct
import sys
from collections import Counter, defaultdict


WINDOW = 0.1   # s: 应答必须在请求之后 100 ms 内出现, 否则请求记为未应答 (IgH 空闲期无从站时会重用 index)


def frames(path):
    with open(path, "rb") as f:
        hdr = f.read(24)
        magic = struct.unpack("<I", hdr[:4])[0]
        en = "<" if magic == 0xA1B2C3D4 else ">"
        nano = magic in (0xA1B23C4D, 0x4D3CB2A1)
        while True:
            ph = f.read(16)
            if len(ph) < 16:
                return
            ts, tf, incl, _ = struct.unpack(en + "IIII", ph)
            yield ts + tf * (1e-9 if nano else 1e-6), f.read(incl)


def first_dgram(fr):
    off = 12
    if struct.unpack(">H", fr[off:off + 2])[0] == 0x8100:
        off += 4
    if struct.unpack(">H", fr[off:off + 2])[0] != 0x88A4:
        return None
    p = off + 4
    out = []
    end = len(fr)
    while p + 12 <= end:
        cmd, idx, adp, ado, lf, irq = struct.unpack("<BBHHHH", fr[p:p + 10])
        dl = lf & 0x7FF
        wkc = struct.unpack("<H", fr[p + 10 + dl:p + 12 + dl])[0]
        out.append((cmd, idx, wkc))
        p += 12 + dl
        if not lf & 0x8000:
            break
    return out


def main():
    for path in sys.argv[1:]:
        pend = {}
        lost = 0
        rtt = []
        wkc = defaultdict(Counter)
        n = 0
        for t, fr in frames(path):
            n += 1
            d = first_dgram(fr)
            if not d:
                continue
            key = (d[0][0], d[0][1])
            if key in pend and t - pend[key] > WINDOW:
                lost += 1                    # 超过窗口仍无应答: 记为未应答, 这一帧当作新请求
                del pend[key]
            if key in pend:
                rtt.append((t - pend.pop(key)) * 1e6)
                for cmd, idx, w in d:
                    wkc[cmd][w] += 1
            else:
                pend[key] = t
        rtt.sort()
        print("%s: %d frames, %d request/reply pairs, %d unanswered (reply window %.0f ms)"
              % (path, n, len(rtt), len(pend) + lost, WINDOW * 1e3))
        if rtt:
            q = lambda x: rtt[min(len(rtt) - 1, int(x * len(rtt)))]
            print("  request->reply us: min %.1f p50 %.1f p99 %.1f p99.9 %.1f max %.1f; >1000us: %d, >2000us: %d"
                  % (rtt[0], q(0.5), q(0.99), q(0.999), rtt[-1],
                     sum(1 for x in rtt if x > 1000), sum(1 for x in rtt if x > 2000)))
        names = {10: "LRD", 11: "LWR", 12: "LRW", 14: "FRMW", 4: "FPRD", 5: "FPWR", 7: "BRD", 8: "BWR"}
        for cmd in sorted(wkc):
            if cmd in (10, 11, 12, 14):
                print("  reply WKC of %s: %s" % (names[cmd], dict(sorted(wkc[cmd].items()))))


if __name__ == "__main__":
    main()
