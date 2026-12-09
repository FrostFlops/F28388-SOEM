#!/usr/bin/env python3
"""pcap_cmp.py A.pcap B.pcap - 逐帧比较两次 EtherCAT 抓包 (交叉验证用)

只解析 EtherCAT 类型 1 帧里的 datagram, 比较 (方向, cmd, ADP, ADO/逻辑地址, len, WKC, data)。
datagram index 和以太网填充忽略。data 不同的 datagram 按 (cmd, ADO) 统计,
这样可以看出差异是否只出现在与时间相关的寄存器上 (DC 0x09xx, EEPROM 状态 0x0502 的 busy 位等)。
"""
import struct
import sys
from collections import Counter

CMD = ["NOP", "APRD", "APWR", "APRW", "FPRD", "FPWR", "FPRW", "BRD", "BWR", "BRW",
       "LRD", "LWR", "LRW", "ARMW", "FRMW"]


def frames(path):
    with open(path, "rb") as f:
        hdr = f.read(24)
        magic = struct.unpack("<I", hdr[:4])[0]
        en = "<" if magic in (0xA1B2C3D4, 0xA1B23C4D) else ">"
        while True:
            ph = f.read(16)
            if len(ph) < 16:
                return
            _, _, incl, _ = struct.unpack(en + "IIII", ph)
            yield f.read(incl)


def dgrams(fr):
    off = 12
    et = struct.unpack(">H", fr[off:off + 2])[0]
    if et == 0x8100:
        off += 4
        et = struct.unpack(">H", fr[off:off + 2])[0]
    if et != 0x88A4:
        return None, []
    eh = struct.unpack("<H", fr[off + 2:off + 4])[0]
    if eh >> 12 != 1:
        return None, []
    flen = eh & 0x7FF
    p = off + 4
    end = min(len(fr), off + 4 + flen)
    out = []
    while p + 12 <= end:
        cmd, idx, adp, ado, lf, irq = struct.unpack("<BBHHHH", fr[p:p + 10])
        dl = lf & 0x7FF
        data = fr[p + 10:p + 10 + dl]
        wkc = struct.unpack("<H", fr[p + 10 + dl:p + 12 + dl])[0]
        out.append((cmd, adp, ado, dl, wkc, data))
        p += 12 + dl
        if not lf & 0x8000:
            break
    direction = "R" if fr[6] & 0x02 else "Q"   # reply: source MAC byte0 bit1 set by the ESC
    return direction, out


def main():
    a = [dgrams(x) for x in frames(sys.argv[1])]
    b = [dgrams(x) for x in frames(sys.argv[2])]
    print("frames: A %d, B %d" % (len(a), len(b)))
    n = min(len(a), len(b))
    hdr_diff = 0
    data_diff = Counter()
    first_hdr = None
    for i in range(n):
        da, la = a[i]
        db, lb = b[i]
        ha = [(da,) + d[:5] for d in la]
        hb = [(db,) + d[:5] for d in lb]
        if ha != hb:
            hdr_diff += 1
            if first_hdr is None:
                first_hdr = (i, ha, hb)
            continue
        for x, y in zip(la, lb):
            if x[5] != y[5]:
                data_diff[(da, CMD[x[0]] if x[0] < len(CMD) else str(x[0]),
                           "0x%04X" % x[2] if x[0] not in (10, 11, 12) else "log")] += 1
    print("frames with different datagram headers (dir, cmd, ADP, ADO, len, WKC): %d" % hdr_diff)
    if first_hdr:
        print("  first at frame %d:\n    A %s\n    B %s" % first_hdr)
    print("datagrams with identical header but different data, by (dir, cmd, ADO):")
    for k, v in sorted(data_diff.items()):
        print("  %s %-4s %s: %d" % (k[0], k[1], k[2], v))


if __name__ == "__main__":
    main()
