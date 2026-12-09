#!/usr/bin/env python3
"""Build an SII EEPROM image for the F28388D on-chip ESC used as a test slave.

The ESC configuration area (words 0-6) is copied from C2000Ware's
libraries/communications/Ethercat/f2838x/eeprom/f2838x_cpu1_pdi_test_app.bin
so that the PDI settings match the hardware (PDI control 0x08 = 16-bit async,
ESC config 0x0E, PDI config 0x8802).  The checksum (word 7) is recomputed.

On top of TI's header (which has no categories) this adds what a master needs
to map process data without a mailbox:
  STRINGS, GENERAL, FMMU (outputs, inputs), SYNCM (SM0 outputs 3-buffer at
  0x1000, SM1 inputs 3-buffer at 0x1100), RXPDO 0x1600 (2 x UINT16 ->
  0x7000:01/02 on SM0), TXPDO 0x1A00 (2 x UINT16 <- 0x6000:01/02 on SM1), END.

With ESCSS PDI emulation on, AL Status follows AL Control, so a master can take
the slave to OP and exchange process data (WKC 3 for one LRW) with no slave
stack on the chip; inputs stay whatever the PDI side last wrote (zero).

Usage: python make_sii.py [out.bin]   (default: f2838x_esc_test.bin here)
"""
import struct
import sys
from pathlib import Path

TI_BIN = Path(r"C:/ti/C2000Ware_26_02_00_00/libraries/communications/Ethercat/"
              r"f2838x/eeprom/f2838x_cpu1_pdi_test_app.bin")

VENDOR_ID = 0x0000059D      # TI, as in TI's PDI test image
PRODUCT_CODE = 0x10003201   # TI's CPU1 PDI test product code
REVISION = 0x00000100       # ours: differs from TI's 0x00000001
SERIAL = 0x00002838
EEPROM_BYTES = 2048         # CAT24C16 on the controlCARD (U18)

SM_OUT_START, SM_IN_START = 0x1000, 0x1100
N_OUT_BYTES = N_IN_BYTES = 4


def crc8_sii(data: bytes) -> int:
    """ESC SII header checksum: CRC-8, poly 0x07, init 0xFF, over words 0-6."""
    crc = 0xFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc << 1) ^ 0x07) & 0xFF if crc & 0x80 else (crc << 1) & 0xFF
    return crc


def category(ctype: int, payload: bytes) -> bytes:
    if len(payload) % 2:
        payload += b"\x00"
    return struct.pack("<HH", ctype, len(payload) // 2) + payload


def strings_cat(strings):
    body = bytes([len(strings)])
    for s in strings:
        raw = s.encode("ascii")
        body += bytes([len(raw)]) + raw
    return category(10, body)


def pdo(index, sm, name_idx, entries):
    body = struct.pack("<HBBBBH", index, len(entries), sm, 0, name_idx, 0)
    for (eidx, esub, ename, dtype, bits) in entries:
        body += struct.pack("<HBBBBH", eidx, esub, ename, dtype, bits, 0)
    return body


def build() -> bytes:
    ti = TI_BIN.read_bytes()
    words = bytearray(128)                       # words 0x00-0x3F
    words[0:14] = ti[0:14]                       # ESC config area, words 0-6
    words[14:16] = struct.pack("<H", crc8_sii(bytes(words[0:14])))
    struct.pack_into("<IIII", words, 0x10, VENDOR_ID, PRODUCT_CODE, REVISION, SERIAL)
    # 0x28-0x38: bootstrap / standard mailbox offsets+sizes, protocols: none
    struct.pack_into("<HH", words, 0x7C, 0x000F, 0x0001)   # size: 16 Kbit, version 1

    # string indexes (1-based)
    strings = ["C2K_ESC_TEST", "F28388D ESC (PDI emulation)", "Outputs", "Inputs",
               "Out1", "Out2", "In1", "In2"]
    S = {s: i + 1 for i, s in enumerate(strings)}

    general = bytearray(32)
    general[0] = 0                     # GroupIdx
    general[1] = 0                     # ImgIdx
    general[2] = S["C2K_ESC_TEST"]     # OrderIdx
    general[3] = S["F28388D ESC (PDI emulation)"]  # NameIdx
    general[5] = 0                     # CoE details: none
    general[6] = general[7] = general[8] = general[9] = 0
    general[11] = 0                    # flags
    struct.pack_into("<h", general, 12, 0)          # current on E-bus (mA)
    struct.pack_into("<H", general, 16, 0x0011)     # physical ports 0/1: MII ('1')

    fmmu = bytes([0x01, 0x02])         # FMMU0 outputs, FMMU1 inputs

    def sm(start, length, control, enable, smtype):
        return struct.pack("<HHBBBB", start, length, control, 0, enable, smtype)
    # control: 0x24 = 3-buffer, ECAT writes, PDI IRQ; 0x20 = 3-buffer, ECAT reads, PDI IRQ
    syncm = (sm(SM_OUT_START, N_OUT_BYTES, 0x24, 0x01, 3) +
             sm(SM_IN_START, N_IN_BYTES, 0x20, 0x01, 4))

    UINT16 = 0x06
    rxpdo = pdo(0x1600, 0, S["Outputs"],
                [(0x7000, 1, S["Out1"], UINT16, 16), (0x7000, 2, S["Out2"], UINT16, 16)])
    txpdo = pdo(0x1A00, 1, S["Inputs"],
                [(0x6000, 1, S["In1"], UINT16, 16), (0x6000, 2, S["In2"], UINT16, 16)])

    cats = (strings_cat(strings) + category(30, bytes(general)) + category(40, fmmu) +
            category(41, syncm) + category(50, txpdo) + category(51, rxpdo) +
            struct.pack("<H", 0xFFFF))
    image = bytes(words) + cats
    if len(image) > EEPROM_BYTES:
        raise SystemExit("image too large: %d bytes" % len(image))
    return image + b"\xFF" * (EEPROM_BYTES - len(image))


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).with_name("f2838x_esc_test.bin")
    img = build()
    out.write_bytes(img)
    # self-check: header CRC as an ESC would verify it
    assert crc8_sii(img[0:14]) == img[14]
    used = len(img.rstrip(b"\xFF"))
    print("wrote %s: %d bytes (%d used), checksum 0x%02X" % (out, len(img), used, img[14]))


if __name__ == "__main__":
    main()
