/*
 * esc_sim - SII (Slave Information Interface) EEPROM image generator.
 *
 * Layout per ETG.2010 (SII specification):
 *   word 0x00..0x07  ESC configuration area (PDI control, PDI config, SYNC
 *                    impulse length, PDI config 2, station alias, reserved,
 *                    checksum = CRC-8 (poly 0x07, init 0xFF) over words 0..6)
 *   word 0x08..0x0F  vendor ID, product code, revision, serial (32 bit each)
 *   word 0x14..0x1B  bootstrap / standard mailbox offsets and sizes
 *   word 0x1C        mailbox protocols (0 = none)
 *   word 0x3E        EEPROM size in Kbit - 1, word 0x3F version
 *   word 0x40..      categories: STRINGS(10) GENERAL(30) FMMU(40) SYNCM(41)
 *                    TXPDO(50) RXPDO(51) END(0xFFFF)
 */
#include <string.h>
#include "esc.h"

uint8_t sii_crc8(const uint8_t *d, int n)
{
    uint8_t crc = 0xFF;
    for (int i = 0; i < n; i++) {
        crc ^= d[i];
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}

typedef struct {
    uint8_t  img[SII_WORDS * 2];
    unsigned pos;               /* byte position */
} siib_t;

static void put8(siib_t *b, uint8_t v)  { if (b->pos < sizeof(b->img)) b->img[b->pos] = v; b->pos++; }
static void put16(siib_t *b, uint16_t v) { put8(b, v & 0xFF); put8(b, v >> 8); }
static void put32(siib_t *b, uint32_t v) { put16(b, v & 0xFFFF); put16(b, v >> 16); }
static void setw(siib_t *b, unsigned word, uint16_t v)
{
    b->img[word * 2] = v & 0xFF;
    b->img[word * 2 + 1] = v >> 8;
}

/* category: type, length in words, data (padded to word boundary) */
static void put_cat(siib_t *b, uint16_t type, const uint8_t *data, unsigned len)
{
    unsigned wl = (len + 1) / 2;
    put16(b, type);
    put16(b, (uint16_t)wl);
    for (unsigned i = 0; i < wl * 2; i++)
        put8(b, i < len ? data[i] : 0x00);
}

static const char *const sim_strings[] = {
    "ESC_SIM slave",    /* 1: device name (SOEM uses string 1 as slave name) */
    "ESC_SIM",          /* 2: group */
    "ESC-SIM-2x16",     /* 3: order number */
    "Outputs",          /* 4: RxPDO 0x1600 */
    "Inputs",           /* 5: TxPDO 0x1A00 */
    "Out1",             /* 6: 0x7000:01 */
    "Out2",             /* 7: 0x7000:02 */
    "Counter",          /* 8: 0x6000:01 */
    "Echo Out1",        /* 9: 0x6000:02 */
};

static void pdo_entry(uint8_t **p, uint16_t idx, uint8_t sub, uint8_t name,
                      uint8_t dtype, uint8_t bitlen)
{
    uint8_t *q = *p;
    q[0] = idx & 0xFF; q[1] = idx >> 8; q[2] = sub; q[3] = name;
    q[4] = dtype; q[5] = bitlen; q[6] = 0; q[7] = 0;
    *p = q + 8;
}

void sii_build(esc_t *e)
{
    const esc_cfg_t *c = e->cfg;
    siib_t b;
    uint8_t cat[256], *p;
    unsigned n;

    memset(b.img, 0xFF, sizeof(b.img));          /* erased EEPROM */
    memset(b.img, 0x00, 0x40 * 2);               /* header area zero */

    /* --- ESC configuration area (words 0..7) --- */
    setw(&b, 0x00, 0x0C80);   /* 0x0140 PDI = 0x80 on-chip bus; 0x0141 = 0x0C DC SYNC out + latch in */
    setw(&b, 0x01, 0x0000);   /* 0x0150 PDI configuration */
    setw(&b, 0x02, 0x03E8);   /* SYNC impulse length 1000 x 10 ns = 10 us -> 0x0982 */
    setw(&b, 0x03, 0x0000);   /* 0x0152 PDI configuration 2 */
    setw(&b, 0x04, c->alias_base ? (uint16_t)(c->alias_base + e->pos) : 0); /* station alias */
    setw(&b, 0x05, 0x0000);
    setw(&b, 0x06, 0x0000);
    setw(&b, 0x07, sii_crc8(b.img, 14));          /* checksum, high byte 0 */

    /* --- identity --- */
    b.pos = 0x08 * 2;
    put32(&b, c->vendor);
    put32(&b, c->product);
    put32(&b, c->revision);
    put32(&b, c->serial_base + (uint32_t)e->pos);
    /* words 0x10..0x13 reserved (0) */
    /* --- mailbox --- */
    setw(&b, 0x14, SIM_MBX_OUT_ADDR);   /* bootstrap receive mailbox offset (master->slave) */
    setw(&b, 0x15, SIM_MBX_OUT_LEN);
    setw(&b, 0x16, SIM_MBX_IN_ADDR);    /* bootstrap send mailbox offset (slave->master) */
    setw(&b, 0x17, SIM_MBX_IN_LEN);
    setw(&b, 0x18, SIM_MBX_OUT_ADDR);   /* standard receive mailbox offset */
    setw(&b, 0x19, SIM_MBX_OUT_LEN);
    setw(&b, 0x1A, SIM_MBX_IN_ADDR);    /* standard send mailbox offset */
    setw(&b, 0x1B, SIM_MBX_IN_LEN);
    setw(&b, 0x1C, 0x0000);             /* mailbox protocols: none */
    setw(&b, 0x3E, (SII_WORDS * 16 / 1024) - 1);  /* size: (31+1) Kbit = 4 KByte */
    setw(&b, 0x3F, 0x0001);             /* version */

    b.pos = 0x40 * 2;

    /* --- STRINGS (10) --- */
    p = cat;
    n = sizeof(sim_strings) / sizeof(sim_strings[0]);
    *p++ = (uint8_t)n;
    for (unsigned i = 0; i < n; i++) {
        size_t l = strlen(sim_strings[i]);
        *p++ = (uint8_t)l;
        memcpy(p, sim_strings[i], l);
        p += l;
    }
    put_cat(&b, 10, cat, (unsigned)(p - cat));

    /* --- GENERAL (30), 32 bytes --- */
    memset(cat, 0, 32);
    cat[0] = 2;      /* GroupIdx  -> "ESC_SIM" */
    cat[1] = 0;      /* ImgIdx */
    cat[2] = 3;      /* OrderIdx  -> "ESC-SIM-2x16" */
    cat[3] = 1;      /* NameIdx   -> "ESC_SIM slave" */
    cat[5] = 0;      /* CoE details: none */
    cat[6] = 0;      /* FoE details */
    cat[7] = 0;      /* EoE details */
    cat[8] = 0;      /* SoE channels */
    cat[9] = 0;      /* DS402 channels */
    cat[10] = 0;     /* SysmanClass */
    cat[11] = 0x08;  /* Flags: bit3 IdentALSts (device identification via AL status) */
    if (c->no_lrw) cat[11] |= 0x02;  /* bit1 NotLRW */
    cat[12] = 0; cat[13] = 0;   /* CurrentOnEBus = 0 mA (MII device) */
    cat[14] = 2;     /* GroupIdx (compat. copy) */
    cat[16] = 0x11; cat[17] = 0x00;  /* PhysicalPort: port0 = MII, port1 = MII */
    put_cat(&b, 30, cat, 32);

    /* --- FMMU (40): FMMU0 outputs, FMMU1 inputs, FMMU2 mailbox state, FMMU3 unused --- */
    cat[0] = 0x01; cat[1] = 0x02; cat[2] = 0x03; cat[3] = 0xFF;
    put_cat(&b, 40, cat, 4);

    /* --- SYNCM (41): 8 bytes per SM: start, len, control, status, enable, type --- */
    p = cat;
#define SM_ENTRY(start, len, ctrl, en, type) do { \
        *p++ = (start) & 0xFF; *p++ = (start) >> 8; \
        *p++ = (len) & 0xFF;   *p++ = (len) >> 8;   \
        *p++ = (ctrl); *p++ = 0x00; *p++ = (en); *p++ = (type); } while (0)
    SM_ENTRY(SIM_MBX_OUT_ADDR, SIM_MBX_OUT_LEN, 0x26, 0x01, 1);  /* mailbox, ECAT write, PDI irq */
    SM_ENTRY(SIM_MBX_IN_ADDR,  SIM_MBX_IN_LEN,  0x22, 0x01, 2);  /* mailbox, ECAT read, PDI irq */
    SM_ENTRY(SIM_PD_OUT_ADDR,  SIM_PD_OUT_LEN,  0x64, 0x01, 3);  /* 3-buffer, ECAT write, PDI irq, watchdog */
    SM_ENTRY(SIM_PD_IN_ADDR,   SIM_PD_IN_LEN,   0x20, 0x01, 4);  /* 3-buffer, ECAT read, PDI irq */
#undef SM_ENTRY
    put_cat(&b, 41, cat, (unsigned)(p - cat));

    /* --- TXPDO (50): 0x1A00 "Inputs" on SM3 --- */
    p = cat;
    *p++ = 0x00; *p++ = 0x1A;   /* index 0x1A00 */
    *p++ = 2;                   /* entries */
    *p++ = 3;                   /* SyncM */
    *p++ = 0;                   /* synchronization */
    *p++ = 5;                   /* name idx "Inputs" */
    *p++ = 0; *p++ = 0;         /* flags */
    pdo_entry(&p, 0x6000, 1, 8, 0x06, 16);   /* UINT16 Counter */
    pdo_entry(&p, 0x6000, 2, 9, 0x06, 16);   /* UINT16 Echo Out1 */
    put_cat(&b, 50, cat, (unsigned)(p - cat));

    /* --- RXPDO (51): 0x1600 "Outputs" on SM2 --- */
    p = cat;
    *p++ = 0x00; *p++ = 0x16;   /* index 0x1600 */
    *p++ = 2;
    *p++ = 2;                   /* SyncM */
    *p++ = 0;
    *p++ = 4;                   /* name idx "Outputs" */
    *p++ = 0; *p++ = 0;
    pdo_entry(&p, 0x7000, 1, 6, 0x06, 16);   /* UINT16 Out1 */
    pdo_entry(&p, 0x7000, 2, 7, 0x06, 16);   /* UINT16 Out2 */
    put_cat(&b, 51, cat, (unsigned)(p - cat));

    /* --- END --- */
    put16(&b, 0xFFFF);

    for (unsigned w = 0; w < SII_WORDS; w++)
        e->sii[w] = (uint16_t)(b.img[w * 2] | (b.img[w * 2 + 1] << 8));
}
