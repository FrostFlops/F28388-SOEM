/*
 * esc_sim - ESC model: register file, datagram processing, FMMU, SyncManager,
 * SII EEPROM interface, Distributed Clocks, AL state machine and a tiny
 * "firmware" (PDI side) that implements the simulated device.
 *
 * References (register semantics): Beckhoff ESC Hardware Data Sheet
 * Section II (register description) V3.0; ETG.1000.4 (datagrams, WKC),
 * ETG.1000.6 (ESM, AL status codes), ETG.2010 (SII).
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "esc.h"

int64_t esc_t0;     /* program start, for log time stamps (set by main) */

/* ------------------------------------------------------------------ */
/* little helpers                                                      */
/* ------------------------------------------------------------------ */
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)rd16(p) | ((uint32_t)rd16(p + 2) << 16); }
static inline uint64_t rd64(const uint8_t *p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static inline void wr32(uint8_t *p, uint32_t v) { wr16(p, v & 0xFFFF); wr16(p + 2, v >> 16); }
static inline void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

#define REG(e, a)      ((e)->mem[(a)])
#define REG16(e, a)    rd16(&(e)->mem[(a)])
#define REG32(e, a)    rd32(&(e)->mem[(a)])
#define REG64(e, a)    rd64(&(e)->mem[(a)])

/* SyncManager register offsets */
#define SM_BASE(s)     (0x0800u + 8u * (unsigned)(s))
#define SM_START(e, s) REG16(e, SM_BASE(s) + 0)
#define SM_LEN(e, s)   REG16(e, SM_BASE(s) + 2)
#define SM_CTRL(e, s)  REG(e, SM_BASE(s) + 4)
#define SM_STAT(e, s)  REG(e, SM_BASE(s) + 5)
#define SM_ACT(e, s)   REG(e, SM_BASE(s) + 6)
#define SM_PDI(e, s)   REG(e, SM_BASE(s) + 7)

static inline int overlap(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{   /* half-open intervals [a0,a1) and [b0,b1) */
    return a0 < b1 && b0 < a1;
}

int64_t mono_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void esc_log(const esc_t *e, const char *fmt, ...)
{
    va_list ap;
    int64_t t = mono_ns() - esc_t0;
    if (e)
        printf("[%6lld.%06lld] S%d(0x%04X) ", (long long)(t / 1000000000LL),
               (long long)((t / 1000) % 1000000), e->pos + 1, REG16(e, 0x0010));
    else
        printf("[%6lld.%06lld] ", (long long)(t / 1000000000LL), (long long)((t / 1000) % 1000000));
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

const char *ec_cmd_name(int cmd)
{
    static const char *const n[] = { "NOP", "APRD", "APWR", "APRW", "FPRD", "FPWR", "FPRW",
                                     "BRD", "BWR", "BRW", "LRD", "LWR", "LRW", "ARMW", "FRMW" };
    return (cmd >= 0 && cmd < EC_CMD_MAX) ? n[cmd] : "???";
}

const char *al_state_name(int st)
{
    switch (st & 0x0F) {
    case AL_INIT:   return "INIT";
    case AL_PREOP:  return "PREOP";
    case AL_BOOT:   return "BOOT";
    case AL_SAFEOP: return "SAFEOP";
    case AL_OP:     return "OP";
    default:        return "?";
    }
}

/* ------------------------------------------------------------------ */
/* time model                                                          */
/* ------------------------------------------------------------------ */
static int64_t local_time(const esc_t *e, int64_t t_mono)
{
    return t_mono + e->local_base + e->drift_adj;
}

/* local copy of the System Time = local time + System Time Offset (0x0920) */
static uint64_t sys_time(const esc_t *e, int64_t t_mono)
{
    return (uint64_t)local_time(e, t_mono) + REG64(e, 0x0920);
}

int esc_port1_open(const esc_t *e)
{
    if (e->last) return 0;
    return ((REG(e, 0x0101) >> 2) & 3) != 3;    /* loop port 1 not forced "closed" */
}

/* ------------------------------------------------------------------ */
/* SII EEPROM interface (0x0500..0x050F)                               */
/* ------------------------------------------------------------------ */
static void eep_update(esc_t *e, int64_t now)
{
    if (e->eep_cmd && now >= e->eep_busy_until) {
        if (e->eep_pending_valid) {
            memcpy(&e->mem[0x0508], e->eep_pending, 8);
            e->eep_pending_valid = 0;
        }
        e->eep_cmd = 0;          /* command bits self-clear when busy ends */
    }
}

static int eep_busy(const esc_t *e) { return e->eep_cmd != 0; }

static uint16_t eep_status(const esc_t *e)
{
    uint16_t s = REG(e, 0x0502) & 0x01;          /* ECAT write enable (latched this frame) */
    if (e->cfg->eep_8byte) s |= 0x0040;          /* 8 byte read support */
    s |= 0x0080;                                 /* 2 address bytes (32 Kbit) */
    s |= e->eep_cmd & 0x0700;                    /* command in progress */
    if (e->eep_err_crc) s |= 0x0800;
    /* bit 12 = 0: EEPROM loaded, device information ok */
    if (e->eep_err_ack) s |= 0x2000;
    if (e->eep_err_we)  s |= 0x4000;
    if (e->eep_cmd)     s |= 0x8000;             /* busy */
    return s;
}

static void esc_load_from_sii(esc_t *e, int first)
{
    uint16_t w0 = e->sii[0];
    e->mem[0x0140] = w0 & 0xFF;                  /* PDI control */
    e->mem[0x0141] = w0 >> 8;                    /* ESC configuration */
    wr16(&e->mem[0x0150], e->sii[1]);            /* PDI configuration */
    wr16(&e->mem[0x0152], e->sii[3]);            /* PDI configuration 2 */
    wr16(&e->mem[0x0982], e->sii[2]);            /* SYNC impulse length */
    if (first)
        wr16(&e->mem[0x0012], e->sii[4]);        /* alias: only at first load after power-on */
}

static void eep_command(esc_t *e, int64_t now)
{
    uint16_t cmd = (uint16_t)((e->eep_ctl_wr[1] & 0x07) << 8);
    int we = REG(e, 0x0502) & 0x01;
    uint32_t addr;

    e->mem[0x0503] &= (uint8_t)~0x07;            /* command bits are presented via eep_status() */
    if (eep_busy(e))
        return;                                  /* blocked while busy */
    e->st_eep_cmds++;

    if (e->eep_err_ack && cmd != 0) {            /* error pending: command ignored, errors cleared */
        e->eep_err_ack = e->eep_err_we = 0;
        return;
    }
    switch (cmd) {
    case 0x0000:                                 /* NOP: clear error bits */
        e->eep_err_ack = e->eep_err_we = 0;
        break;
    case 0x0100: {                               /* read */
        int nw = e->cfg->eep_8byte ? 4 : 2;
        e->eep_err_ack = e->eep_err_we = 0;
        addr = REG32(e, 0x0504);
        memset(e->eep_pending, 0, sizeof(e->eep_pending));
        for (int i = 0; i < nw; i++) {
            uint16_t w = e->sii[(addr + (uint32_t)i) % SII_WORDS];
            e->eep_pending[2 * i] = w & 0xFF;
            e->eep_pending[2 * i + 1] = w >> 8;
        }
        e->eep_pending_valid = 1;
        e->eep_cmd = cmd;
        e->eep_busy_until = now + e->cfg->eep_read_ns;
        if (e->cfg->verbose >= 2)
            esc_log(e, "SII read  word 0x%04X -> %02X %02X %02X %02X %02X %02X %02X %02X\n", addr,
                    e->eep_pending[0], e->eep_pending[1], e->eep_pending[2], e->eep_pending[3],
                    e->eep_pending[4], e->eep_pending[5], e->eep_pending[6], e->eep_pending[7]);
        break;
    }
    case 0x0200:                                 /* write */
        e->eep_err_ack = 0;
        if (!we) {
            e->eep_err_we = 1;
            if (e->cfg->verbose >= 1) esc_log(e, "SII write without write enable -> error\n");
            break;
        }
        e->eep_err_we = 0;
        addr = REG32(e, 0x0504) % SII_WORDS;
        e->sii[addr] = REG16(e, 0x0508);
        e->eep_cmd = cmd;
        e->eep_busy_until = now + e->cfg->eep_write_ns;
        if (e->cfg->verbose >= 1) esc_log(e, "SII write word 0x%04X = 0x%04X\n", addr, e->sii[addr]);
        break;
    case 0x0400: {                               /* reload */
        uint8_t hdr[14];
        e->eep_err_ack = e->eep_err_we = 0;
        for (int i = 0; i < 7; i++) { hdr[2 * i] = e->sii[i] & 0xFF; hdr[2 * i + 1] = e->sii[i] >> 8; }
        e->eep_err_crc = (sii_crc8(hdr, 14) != (e->sii[7] & 0xFF));
        if (!e->eep_err_crc) esc_load_from_sii(e, 0);
        e->eep_cmd = cmd;
        e->eep_busy_until = now + 4 * e->cfg->eep_read_ns;
        if (e->cfg->verbose >= 1) esc_log(e, "SII reload (checksum %s)\n", e->eep_err_crc ? "ERROR" : "ok");
        break;
    }
    default:
        e->eep_err_ack = 1;                      /* invalid command */
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Distributed clocks                                                  */
/* ------------------------------------------------------------------ */
static void dc_latch(esc_t *e, int cmd)
{
    int64_t l0 = local_time(e, e->t_port0);
    if (cmd == EC_CMD_BWR || cmd == EC_CMD_FPWR) {
        wr32(&e->mem[0x0900], (uint32_t)l0);
        if (esc_port1_open(e))
            wr32(&e->mem[0x0904], (uint32_t)local_time(e, e->t_port1));
        /* ports 2/3 not implemented: 0x0908/0x090C keep their value */
    }
    wr64(&e->mem[0x0918], (uint64_t)l0);         /* receive time ECAT processing unit */
    if (e->cfg->verbose >= 2)
        esc_log(e, "DC latch: port0 %u port1 %u EPU %llu\n", REG32(e, 0x0900), REG32(e, 0x0904),
                (unsigned long long)REG64(e, 0x0918));
}

/* ECAT write to 0x0910: written value is compared with the local copy of the
 * system time (SOF latched, minus System Time Delay) -> time control loop */
static void dc_drift_input(esc_t *e, uint32_t a, uint32_t len, const uint8_t *src)
{
    uint32_t o0 = 0x0910 - a;
    uint32_t n = a + len - 0x0910;
    uint64_t recv = 0, loc;
    int64_t diff, el, maxstep, step;
    uint32_t mag;

    if (n > 8) n = 8;
    if (n < 4 || !src) return;
    for (uint32_t i = 0; i < n; i++) recv |= (uint64_t)src[o0 + i] << (8 * i);
    loc = sys_time(e, e->t_port0) - REG32(e, 0x0928);
    if (n >= 8) diff = (int64_t)(loc - recv);
    else        diff = (int32_t)((uint32_t)loc - (uint32_t)recv);

    /* 0x092C: [30:0] |received - local|, [31] 1 = local >= received */
    mag = (diff >= 0 ? (uint64_t)diff : (uint64_t)-diff) > 0x7FFFFFFFull ? 0x7FFFFFFFu
          : (uint32_t)(diff >= 0 ? diff : -diff);
    if (diff >= 0) mag |= 0x80000000u;
    wr32(&e->mem[0x092C], mag);

    /* crude time control loop: slew the local clock by at most ~500 ppm of
     * the time since the last input (a real ESC adjusts its clock speed) */
    el = e->t_port0 - e->last_drift_ns;
    if (el <= 0 || el > 1000000) el = 1000000;
    e->last_drift_ns = e->t_port0;
    maxstep = el / 2000;
    if (maxstep < 1) maxstep = 1;
    step = diff > maxstep ? maxstep : (diff < -maxstep ? -maxstep : diff);
    e->drift_adj -= step;
}

static void dc_refresh(esc_t *e)
{
    uint8_t act = REG(e, 0x0981);
    uint32_t cyc0 = REG32(e, 0x09A0), cyc1 = REG32(e, 0x09A4);
    uint64_t now = sys_time(e, e->t_port0);
    uint64_t next0 = e->dc_start0;
    int active = (act & 0x01) && (act & 0x02);

    /* 0x0910: local copy of system time when the frame passed the reference
     * clock = SOF-latched local system time minus System Time Delay */
    wr64(&e->mem[0x0910], now - REG32(e, 0x0928));

    if (active && cyc0 > 0 && now >= e->dc_start0)
        next0 = e->dc_start0 + ((now - e->dc_start0) / cyc0 + 1) * (uint64_t)cyc0;
    wr64(&e->mem[0x0990], next0);                              /* next SYNC0 pulse */
    wr64(&e->mem[0x0998], (act & 0x04) ? next0 + cyc1 : 0);    /* next SYNC1 pulse */
    e->mem[0x0984] = (uint8_t)((active ? 0x01 : 0) | ((act & 0x05) == 0x05 ? 0x02 : 0));
    e->mem[0x098E] = (active && now >= e->dc_start0) ? 0x01 : 0x00;  /* SYNC0 status */
    e->mem[0x098F] = ((act & 0x05) == 0x05 && now >= e->dc_start0) ? 0x01 : 0x00;
}

/* ------------------------------------------------------------------ */
/* ECAT event request (0x0210)                                         */
/* ------------------------------------------------------------------ */
static uint16_t ecat_event(esc_t *e)
{
    uint16_t ev = REG16(e, 0x0210) & 0x000F;     /* DC latch, DL status, AL status */
    for (int s = 0; s < ESC_NSM; s++) {
        uint8_t c = SM_CTRL(e, s);
        if (!(SM_ACT(e, s) & 1) || !(c & 0x10)) continue;
        /* event if buffer written by the other side (read-direction SM) */
        if ((c & 0x0C) == 0x00 && (SM_STAT(e, s) & 0x01)) ev |= (uint16_t)(1u << (4 + s));
    }
    wr16(&e->mem[0x0210], ev);
    return ev;
}

/* ------------------------------------------------------------------ */
/* register refresh before ECAT reads, side effects after              */
/* ------------------------------------------------------------------ */
static void refresh_regs(esc_t *e, uint32_t a, uint32_t len)
{
    uint32_t end = a + len;
    if (overlap(a, end, 0x0110, 0x0112)) {
        uint16_t s = 0x0003;                     /* PDI operational, PDI watchdog reloaded */
        int p1 = esc_port1_open(e);
        s |= 0x0010;                             /* link port 0 */
        s |= 0x0200;                             /* port 0 open, communication established */
        if (p1) s |= 0x0020 | 0x0800;            /* link + open + communication port 1 */
        else    s |= (e->last ? 0 : 0x0020) | 0x0400;  /* port 1 closed (no link at chain end) */
        s |= 0x1000 | 0x4000;                    /* ports 2/3 not implemented: closed */
        wr16(&e->mem[0x0110], s);
    }
    if (overlap(a, end, 0x0210, 0x0212)) ecat_event(e);
    if (overlap(a, end, 0x0502, 0x0510)) {
        eep_update(e, e->t_port0);
        wr16(&e->mem[0x0502], eep_status(e));
    }
    if (overlap(a, end, 0x0910, 0x0918) || overlap(a, end, 0x0984, 0x09A0))
        dc_refresh(e);
}

static void after_read(esc_t *e, uint32_t a, uint32_t len)
{
    uint32_t end = a + len;
    if (overlap(a, end, 0x0110, 0x0112)) e->mem[0x0210] &= (uint8_t)~0x04;  /* DL status event */
    if (overlap(a, end, 0x0130, 0x0132)) e->mem[0x0210] &= (uint8_t)~0x08;  /* AL status event */
}

/* writable bit mask of a register byte from the ECAT side (0 = read-only) */
static uint8_t ecat_wmask(esc_t *e, uint32_t a)
{
    if (a >= 0x0600 && a < 0x0700) {             /* FMMUs */
        switch (a & 0x0F) {
        case 0x6: case 0x7: case 0xA: return 0x07;
        case 0xB: return 0x03;
        case 0xC: return 0x01;
        case 0xD: case 0xE: case 0xF: return 0x00;
        default: return 0xFF;
        }
    }
    if (a >= 0x0800 && a < 0x0880) {             /* SyncManagers */
        unsigned s = (a - 0x0800) / 8, o = a & 7;
        int en = SM_ACT(e, s) & 1;
        if (o <= 3) return en ? 0x00 : 0xFF;     /* start/len writable only if disabled */
        if (o == 4) return en ? 0x00 : 0x7F;     /* control */
        if (o == 6) return 0xC3;                 /* activate: enable, repeat, latch ECAT/PDI */
        return 0x00;                             /* status, PDI control: read-only */
    }
    if (a >= 0x0502 && a < 0x050A && eep_busy(e)) return 0x00;   /* blocked while busy */
    switch (a) {
    case 0x0010: case 0x0011: return 0xFF;       /* configured station address */
    case 0x0100: return 0x03;                    /* forwarding rule, temporary */
    case 0x0101: return 0xFF;                    /* loop control */
    case 0x0102: return 0xFF;
    case 0x0103: return 0x01;                    /* station alias enable */
    case 0x0108: case 0x0109: return 0xFF;       /* physical R/W offset */
    case 0x0120: return 0x3F;                    /* AL control */
    case 0x0138: case 0x0139: return 0xFF;       /* LED override */
    case 0x0200: case 0x0201: return 0xFF;       /* ECAT event mask */
    case 0x0400: case 0x0401: case 0x0410: case 0x0411: case 0x0420: case 0x0421: return 0xFF;
    case 0x0500: return 0x03;                    /* EEPROM configuration */
    case 0x0502: return 0x01;                    /* write enable */
    case 0x0503: return 0x07;                    /* command */
    case 0x0504: case 0x0505: case 0x0506: case 0x0507: return 0xFF;
    case 0x0508: case 0x0509: return 0xFF;       /* write data */
    case 0x0930: return 0xFF;
    case 0x0931: return 0x7F;
    case 0x0934: case 0x0935: return 0x0F;
    case 0x0936: return 0x01;
    case 0x0980: return 0x31;
    case 0x0981: return 0x7F;                    /* bit 7 (debug pulse) self-clearing */
    case 0x09A8: case 0x09A9: return 0x03;
    default: break;
    }
    if (a >= 0x0510 && a < 0x051C) return 0xFF;  /* MII management (stored only) */
    if (a >= 0x0920 && a < 0x092C) return 0xFF;  /* system time offset + delay */
    if (a >= 0x09A0 && a < 0x09A8) return 0xFF;  /* SYNC0/SYNC1 cycle time */
    if (a >= 0x0F00 && a < 0x0F04) return 0xFF;  /* digital outputs */
    if (a >= 0x0F10 && a < 0x0F18) return 0xFF;  /* GP outputs */
    if (a >= 0x0F80 && a < 0x1000) return 0xFF;  /* user RAM */
    return 0x00;
}

static void sm_enable_changed(esc_t *e, unsigned s, int en)
{
    if (en) {
        /* mailbox: empty; buffered: no buffer written yet */
        SM_STAT(e, s) = ((SM_CTRL(e, s) & 0x03) == 0x02) ? 0x00 : 0x30;
    } else {
        SM_STAT(e, s) = 0x00;
    }
}

static void ecat_write_byte(esc_t *e, uint32_t a, uint8_t v)
{
    uint8_t m, old;
    if (a >= ESC_MEM_SIZE) return;               /* unimplemented memory: ignored */
    if (a >= ESC_RAM_START) { e->mem[a] = v; return; }
    if (a >= 0x0990 && a < 0x0998) {             /* start time cyclic operation */
        unsigned sh = (a - 0x0990) * 8;
        e->dc_start0 = (e->dc_start0 & ~((uint64_t)0xFF << sh)) | ((uint64_t)v << sh);
        return;
    }
    m = ecat_wmask(e, a);
    if (!m) return;
    old = e->mem[a];
    e->mem[a] = (uint8_t)((old & ~m) | (v & m));
    if (a >= 0x0800 && a < 0x0880 && (a & 7) == 6 && ((old ^ e->mem[a]) & 1))
        sm_enable_changed(e, (a - 0x0800) / 8, e->mem[a] & 1);
}

static void after_write(esc_t *e, uint32_t a, uint32_t len, int cmd, const uint8_t *src)
{
    uint32_t end = a + len;
    if (a <= 0x0900 && 0x0900 < end) dc_latch(e, cmd);
    if (a <= 0x0910 && 0x0910 < end) dc_drift_input(e, a, len, src);
    if (overlap(a, end, 0x0930, 0x0932)) {       /* speed counter start: reset filters */
        wr32(&e->mem[0x092C], 0);
        wr16(&e->mem[0x0932], 0);
    }
    if (overlap(a, end, 0x0120, 0x0122)) e->alctl_written = 1;
    if (a <= 0x0503 && 0x0503 < end) {           /* command byte written */
        e->eep_ctl_wr[0] = e->mem[0x0502];
        e->eep_ctl_wr[1] = e->mem[0x0503];
        eep_command(e, e->t_port0);
    }
    if (overlap(a, end, 0x0300, 0x0314)) memset(&e->mem[0x0300], 0, 0x14);  /* clear error counters */
    if (overlap(a, end, 0x0442, 0x0443)) e->mem[0x0442] = 0;
    if (overlap(a, end, 0x0443, 0x0444)) e->mem[0x0443] = 0;
}

/* ------------------------------------------------------------------ */
/* SyncManager access control                                          */
/* ------------------------------------------------------------------ */
/* may ECAT access [a, a+len) ?  (write: 1 = write access) */
static int sm_check(esc_t *e, uint32_t a, uint32_t len, int write)
{
    for (int s = 0; s < ESC_NSM; s++) {
        uint32_t st = SM_START(e, s), sl = SM_LEN(e, s);
        uint8_t c, mode, dir;
        if (!(SM_ACT(e, s) & 1) || sl == 0) continue;     /* disabled: plain memory */
        if (!overlap(a, a + len, st, st + sl)) continue;
        if (SM_PDI(e, s) & 1) return 0;                    /* deactivated by PDI: locked */
        c = SM_CTRL(e, s);
        mode = c & 0x03;
        dir = (c >> 2) & 0x03;
        if (dir == 1 && !write) return 0;                  /* ECAT may only write a write-SM */
        if (dir == 0 && write) return 0;                   /* ECAT may only read a read-SM */
        if (mode == 0x02) {                                /* mailbox (single buffer) */
            if (write && (SM_STAT(e, s) & 0x08)) return 0; /* full: write denied */
            if (!write && !(SM_STAT(e, s) & 0x08)) return 0; /* empty: read denied */
        }
    }
    return 1;
}

/* buffer completion events after a successful ECAT access */
static void sm_after_access(esc_t *e, uint32_t a, uint32_t len, int write)
{
    for (int s = 0; s < ESC_NSM; s++) {
        uint32_t st = SM_START(e, s), sl = SM_LEN(e, s), last;
        uint8_t c;
        if (!(SM_ACT(e, s) & 1) || sl == 0 || (SM_PDI(e, s) & 1)) continue;
        last = st + sl - 1;
        if (!(a <= last && last < a + len)) continue;      /* last byte not accessed */
        c = SM_CTRL(e, s);
        if (write && ((c >> 2) & 3) == 1) {
            if ((c & 3) == 2) SM_STAT(e, s) |= 0x08;        /* mailbox full */
            else SM_STAT(e, s) = (uint8_t)(SM_STAT(e, s) & ~0x30);  /* buffer written */
            SM_STAT(e, s) |= 0x01;                          /* interrupt write */
            e->sm_wr_done[s] = 1;
            if (c & 0x40) {                                 /* watchdog trigger */
                e->wd_last_trigger = e->t_port0;
                e->mem[0x0440] |= 0x01;
            }
        } else if (!write && ((c >> 2) & 3) == 0) {
            if ((c & 3) == 2) SM_STAT(e, s) &= (uint8_t)~0x08;   /* mailbox empty */
            SM_STAT(e, s) &= (uint8_t)~0x01;
            SM_STAT(e, s) |= 0x02;                          /* interrupt read */
            e->sm_rd_done[s] = 1;
        }
    }
}

/* ------------------------------------------------------------------ */
/* physical access                                                     */
/* ------------------------------------------------------------------ */
static void phys_read(esc_t *e, uint32_t a, uint8_t *dst, uint32_t len, int or_mode)
{
    refresh_regs(e, a, len);
    for (uint32_t i = 0; i < len; i++) {
        uint32_t x = a + i;
        uint8_t v = x < ESC_MEM_SIZE ? e->mem[x] : 0x00;
        dst[i] = or_mode ? (uint8_t)(dst[i] | v) : v;
    }
    after_read(e, a, len);
    sm_after_access(e, a, len, 0);
}

static void phys_write(esc_t *e, uint32_t a, const uint8_t *src, uint32_t len, int cmd)
{
    for (uint32_t i = 0; i < len; i++)
        ecat_write_byte(e, a + i, src[i]);
    after_write(e, a, len, cmd, src);
    sm_after_access(e, a, len, 1);
}

/* ------------------------------------------------------------------ */
/* logical addressing (FMMU)                                           */
/* ------------------------------------------------------------------ */
static void bitcopy(uint8_t *dst, uint64_t dbit, const uint8_t *src, uint64_t sbit, uint64_t nbits)
{
    if (((dbit | sbit | nbits) & 7) == 0) {
        memcpy(dst + dbit / 8, src + sbit / 8, nbits / 8);
        return;
    }
    for (uint64_t i = 0; i < nbits; i++) {
        uint64_t s = sbit + i, d = dbit + i;
        uint8_t b = (src[s >> 3] >> (s & 7)) & 1;
        dst[d >> 3] = (uint8_t)((dst[d >> 3] & ~(1u << (d & 7))) | (b << (d & 7)));
    }
}

typedef struct {
    uint64_t lb0, nbits;    /* first logical bit (relative to datagram data), number of bits */
    uint64_t pb0;           /* first physical bit (absolute) */
    uint32_t pa0, pn;       /* physical byte range */
} fmmu_hit_t;

/* intersect FMMU f with the datagram's logical range; 0 if no overlap */
static int fmmu_match(esc_t *e, int f, uint32_t laddr, uint32_t len, fmmu_hit_t *h)
{
    uint32_t base = 0x0600u + 16u * (unsigned)f;
    uint32_t ls = REG32(e, base);
    uint16_t ll = REG16(e, base + 4);
    uint8_t lsb = REG(e, base + 6) & 7, leb = REG(e, base + 7) & 7;
    uint16_t ps = REG16(e, base + 8);
    uint8_t psb = REG(e, base + 10) & 7;
    uint64_t fb0, fb1, db0, db1, ob0, ob1;

    if (ll == 0 || len == 0) return 0;
    fb0 = (uint64_t)ls * 8 + lsb;
    fb1 = ((uint64_t)ls + ll - 1) * 8 + leb;     /* inclusive */
    if (fb1 < fb0) return 0;
    db0 = (uint64_t)laddr * 8;
    db1 = ((uint64_t)laddr + len) * 8 - 1;
    ob0 = fb0 > db0 ? fb0 : db0;
    ob1 = fb1 < db1 ? fb1 : db1;
    if (ob0 > ob1) return 0;
    h->lb0 = ob0 - db0;
    h->nbits = ob1 - ob0 + 1;
    h->pb0 = (uint64_t)ps * 8 + psb + (ob0 - fb0);
    h->pa0 = (uint32_t)(h->pb0 / 8);
    h->pn = (uint32_t)((h->pb0 + h->nbits - 1) / 8 - h->pa0 + 1);
    return 1;
}

static int logical(esc_t *e, dgram_t *d, const uint8_t *in)
{
    uint32_t laddr = rd32(d->hdr + 2);
    int do_rd = d->cmd == EC_CMD_LRD || d->cmd == EC_CMD_LRW;
    int do_wr = d->cmd == EC_CMD_LWR || d->cmd == EC_CMD_LRW;
    int rhit = 0, whit = 0;
    uint8_t tmp[ESC_MEM_SIZE > 2048 ? 2048 : ESC_MEM_SIZE];
    fmmu_hit_t h;

    /* pass 1: reads (use memory state before this datagram's writes) */
    for (int f = 0; f < ESC_NFMMU && do_rd; f++) {
        uint32_t base = 0x0600u + 16u * (unsigned)f;
        if (!(REG(e, base + 12) & 1) || !(REG(e, base + 11) & 1)) continue;
        if (!fmmu_match(e, f, laddr, d->len, &h) || h.pn > sizeof(tmp)) continue;
        if (!sm_check(e, h.pa0, h.pn, 0)) continue;
        refresh_regs(e, h.pa0, h.pn);
        for (uint32_t i = 0; i < h.pn; i++)
            tmp[i] = (h.pa0 + i) < ESC_MEM_SIZE ? e->mem[h.pa0 + i] : 0;
        bitcopy(d->data, h.lb0, tmp, h.pb0 - (uint64_t)h.pa0 * 8, h.nbits);
        after_read(e, h.pa0, h.pn);
        sm_after_access(e, h.pa0, h.pn, 0);
        rhit = 1;
    }
    /* pass 2: writes (data as received by this ESC) */
    for (int f = 0; f < ESC_NFMMU && do_wr; f++) {
        uint32_t base = 0x0600u + 16u * (unsigned)f;
        if (!(REG(e, base + 12) & 1) || !(REG(e, base + 11) & 2)) continue;
        if (!fmmu_match(e, f, laddr, d->len, &h) || h.pn > sizeof(tmp)) continue;
        if (!sm_check(e, h.pa0, h.pn, 1)) continue;
        for (uint32_t i = 0; i < h.pn; i++)
            tmp[i] = (h.pa0 + i) < ESC_MEM_SIZE ? e->mem[h.pa0 + i] : 0;
        bitcopy(tmp, h.pb0 - (uint64_t)h.pa0 * 8, in, h.lb0, h.nbits);
        for (uint32_t i = 0; i < h.pn; i++)
            ecat_write_byte(e, h.pa0 + i, tmp[i]);
        after_write(e, h.pa0, h.pn, d->cmd, NULL);
        sm_after_access(e, h.pa0, h.pn, 1);
        whit = 1;
    }
    if (d->cmd == EC_CMD_LRW) return rhit + 2 * whit;
    return (rhit || whit) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* datagram processing                                                 */
/* ------------------------------------------------------------------ */
void esc_process_dgram(esc_t *e, dgram_t *d)
{
    uint8_t *h = d->hdr;
    uint16_t adp = rd16(h + 2), ado = rd16(h + 4);
    uint16_t wkc = rd16(d->wkc);
    uint16_t sta = REG16(e, 0x0010), alias = REG16(e, 0x0012);
    int fp_match = (adp == sta) || ((REG(e, 0x0103) & 1) && adp == alias);
    uint32_t rwofs = REG16(e, 0x0108);
    uint8_t in[2048];
    int inc = 0;

    e->st_dgrams++;
    eep_update(e, e->t_port0);
    memcpy(in, d->data, d->len);

    switch (d->cmd) {
    case EC_CMD_NOP:
        break;
    case EC_CMD_APRD: case EC_CMD_FPRD:
        if (d->cmd == EC_CMD_APRD ? adp == 0 : fp_match) {
            if (sm_check(e, ado, d->len, 0)) { phys_read(e, ado, d->data, d->len, 0); inc = 1; }
        }
        break;
    case EC_CMD_APWR: case EC_CMD_FPWR:
        if (d->cmd == EC_CMD_APWR ? adp == 0 : fp_match) {
            if (sm_check(e, ado, d->len, 1)) { phys_write(e, ado, in, d->len, d->cmd); inc = 1; }
        }
        break;
    case EC_CMD_APRW: case EC_CMD_FPRW:
        if (d->cmd == EC_CMD_APRW ? adp == 0 : fp_match) {
            if (sm_check(e, ado, d->len, 0)) { phys_read(e, ado, d->data, d->len, 0); inc += 1; }
            if (sm_check(e, ado + rwofs, d->len, 1)) { phys_write(e, ado + rwofs, in, d->len, d->cmd); inc += 2; }
        }
        break;
    case EC_CMD_BRD:
        if (sm_check(e, ado, d->len, 0)) { phys_read(e, ado, d->data, d->len, 1); inc = 1; }
        break;
    case EC_CMD_BWR:
        if (sm_check(e, ado, d->len, 1)) { phys_write(e, ado, in, d->len, d->cmd); inc = 1; }
        break;
    case EC_CMD_BRW:
        if (sm_check(e, ado, d->len, 0)) { phys_read(e, ado, d->data, d->len, 1); inc += 1; }
        if (sm_check(e, ado + rwofs, d->len, 1)) { phys_write(e, ado + rwofs, in, d->len, d->cmd); inc += 2; }
        break;
    case EC_CMD_LRD: case EC_CMD_LWR: case EC_CMD_LRW:
        inc = logical(e, d, in);
        break;
    case EC_CMD_ARMW: case EC_CMD_FRMW: {
        int me = d->cmd == EC_CMD_ARMW ? adp == 0 : fp_match;
        if (me) {
            if (sm_check(e, ado, d->len, 0)) { phys_read(e, ado, d->data, d->len, 0); inc = 1; }
        } else {
            if (sm_check(e, ado, d->len, 1)) { phys_write(e, ado, in, d->len, d->cmd); inc = 1; }
        }
        break;
    }
    default:
        break;                                   /* unknown command: forwarded unchanged */
    }

    /* auto-increment and broadcast commands: every ESC increments ADP */
    switch (d->cmd) {
    case EC_CMD_APRD: case EC_CMD_APWR: case EC_CMD_APRW: case EC_CMD_ARMW:
    case EC_CMD_BRD: case EC_CMD_BWR: case EC_CMD_BRW:
        wr16(h + 2, (uint16_t)(adp + 1));
        break;
    default:
        break;
    }
    if (inc) e->st_hits++;
    wr16(d->wkc, (uint16_t)(wkc + inc));
    /* IRQ field: OR of (ECAT event request & ECAT event mask) of all ESCs */
    wr16(h + 8, (uint16_t)(rd16(h + 8) | (ecat_event(e) & REG16(e, 0x0200))));

    if (e->cfg->verbose >= 2 && inc)
        esc_log(e, "  %s adp=0x%04X ado=0x%04X len=%u -> wkc +%d\n",
                ec_cmd_name(d->cmd), adp, ado, d->len, inc);
}

/* ------------------------------------------------------------------ */
/* AL state machine ("firmware")                                       */
/* ------------------------------------------------------------------ */
static int st_valid(uint8_t s) { return s == AL_INIT || s == AL_PREOP || s == AL_BOOT || s == AL_SAFEOP || s == AL_OP; }
static int st_rank(uint8_t s)
{
    switch (s) { case AL_INIT: return 1; case AL_PREOP: case AL_BOOT: return 2;
                 case AL_SAFEOP: return 4; case AL_OP: return 8; default: return 0; }
}

static void sm_pdi_set(esc_t *e, int s, int deactivate)
{
    if (deactivate) {
        if (!(SM_PDI(e, s) & 1)) {
            SM_PDI(e, s) |= 0x01;
            /* "deactivated and reset" */
            SM_STAT(e, s) = (SM_ACT(e, s) & 1) ? (((SM_CTRL(e, s) & 3) == 2) ? 0x00 : 0x30) : 0x00;
        }
    } else {
        SM_PDI(e, s) &= (uint8_t)~0x01;
    }
}

static uint16_t check_mbx(esc_t *e, int boot)
{
    uint16_t o_adr = e->sii[boot ? 0x14 : 0x18], o_len = e->sii[boot ? 0x15 : 0x19];
    uint16_t i_adr = e->sii[boot ? 0x16 : 0x1A], i_len = e->sii[boot ? 0x17 : 0x1B];
    uint16_t code = boot ? ALSC_INVALID_BOOTMBX : ALSC_INVALID_MBX;
    /* SII word 0x1C (mailbox protocols) = 0: IgH 1.6.14 then treats the slave as
     * "no mailbox" and never configures SM0/SM1 (master/fsm_slave_config.c:444-454,
     * and :1181-1185 even counts SM0/SM1 as process data SMs).  SOEM configures them
     * whenever the SII mailbox size is > 0.  Accept both: with no mailbox protocol and
     * both mailbox SMs left disabled the state change is allowed; if the master did
     * enable them, they are still checked below.  -M restores the strict check. */
    if (!e->cfg->strict_mbx && e->sii[0x1C] == 0 && !(SM_ACT(e, 0) & 1) && !(SM_ACT(e, 1) & 1))
        return 0;
    if (!(SM_ACT(e, 0) & 1) || SM_START(e, 0) != o_adr || SM_LEN(e, 0) != o_len ||
        (SM_CTRL(e, 0) & 0x0F) != 0x06) return code;     /* mailbox, ECAT write */
    if (!(SM_ACT(e, 1) & 1) || SM_START(e, 1) != i_adr || SM_LEN(e, 1) != i_len ||
        (SM_CTRL(e, 1) & 0x0F) != 0x02) return code;     /* mailbox, ECAT read */
    return 0;
}

static uint16_t check_pd(esc_t *e)
{
    if (!(SM_ACT(e, 2) & 1) || SM_START(e, 2) != SIM_PD_OUT_ADDR || SM_LEN(e, 2) != SIM_PD_OUT_LEN ||
        (SM_CTRL(e, 2) & 0x0F) != 0x04) return ALSC_INVALID_OUTCFG;   /* 3-buffer, ECAT write */
    if (!(SM_ACT(e, 3) & 1) || SM_START(e, 3) != SIM_PD_IN_ADDR || SM_LEN(e, 3) != SIM_PD_IN_LEN ||
        (SM_CTRL(e, 3) & 0x0F) != 0x00) return ALSC_INVALID_INCFG;    /* 3-buffer, ECAT read */
    return 0;
}

static uint16_t check_transition(esc_t *e, uint8_t cur, uint8_t req)
{
    switch (cur) {
    case AL_INIT:
        if (req == AL_PREOP) return check_mbx(e, 0);
        if (req == AL_BOOT)  return check_mbx(e, 1);
        return ALSC_INVALID_STATECHG;
    case AL_PREOP:
        if (req == AL_INIT) return 0;
        if (req == AL_SAFEOP) return check_pd(e);
        return ALSC_INVALID_STATECHG;
    case AL_SAFEOP:
        if (req == AL_INIT || req == AL_PREOP || req == AL_OP) return 0;
        return ALSC_INVALID_STATECHG;
    case AL_OP:
        if (req == AL_INIT || req == AL_PREOP || req == AL_SAFEOP) return 0;
        return ALSC_INVALID_STATECHG;
    case AL_BOOT:
        if (req == AL_INIT) return 0;
        return ALSC_INVALID_STATECHG;
    default:
        return ALSC_INVALID_STATECHG;
    }
}

static void write_inputs(esc_t *e)
{
    uint8_t *p = &e->mem[SIM_PD_IN_ADDR];
    wr16(p, e->counter);                                 /* 0x6000:01 Counter */
    p[2] = e->applied_out[0]; p[3] = e->applied_out[1];  /* 0x6000:02 Echo Out1 */
}

static void enter_state(esc_t *e, uint8_t req, int64_t now)
{
    switch (req) {
    case AL_INIT:
        for (int s = 0; s < ESC_NSM; s++) sm_pdi_set(e, s, 1);
        memset(e->applied_out, 0, sizeof(e->applied_out));
        e->mbx_reply_len = 0;
        break;
    case AL_PREOP:
    case AL_BOOT:
        sm_pdi_set(e, 0, 0);
        sm_pdi_set(e, 1, 0);
        for (int s = 2; s < ESC_NSM; s++) sm_pdi_set(e, s, 1);
        memset(e->applied_out, 0, sizeof(e->applied_out));
        break;
    case AL_SAFEOP:
        memset(e->applied_out, 0, sizeof(e->applied_out));  /* outputs in safe state */
        write_inputs(e);
        for (int s = 0; s < ESC_NSM; s++) sm_pdi_set(e, s, 0);
        break;
    case AL_OP:
        e->wd_last_trigger = now;
        e->mem[0x0440] |= 0x01;
        break;
    }
}

static void set_al_status(esc_t *e, uint16_t st, uint16_t code, const char *why)
{
    uint16_t ost = REG16(e, 0x0130), ocode = REG16(e, 0x0134);
    if (st == ost && code == ocode) return;
    wr16(&e->mem[0x0130], st);
    wr16(&e->mem[0x0134], code);
    e->mem[0x0210] |= 0x08;                              /* AL status event */
    e->st_al_trans++;
    if (e->cfg->verbose >= 0)
        esc_log(e, "AL %s%s%s -> %s%s%s code 0x%04X%s%s\n",
                al_state_name(ost), (ost & AL_ERR) ? "+ERR" : "", (ost & AL_IDENT) ? "+ID" : "",
                al_state_name(st), (st & AL_ERR) ? "+ERR" : "", (st & AL_IDENT) ? "+ID" : "", code,
                why ? " " : "", why ? why : "");
}

static void al_control(esc_t *e, int64_t now)
{
    uint16_t ctl = REG16(e, 0x0120);
    uint16_t st = REG16(e, 0x0130);
    uint8_t cur = st & 0x0F, req = ctl & 0x0F;
    int err = st & AL_ERR;
    uint16_t code = REG16(e, 0x0134);

    if (err) {
        if (ctl & AL_ERR) {                              /* Error Ind Ack */
            err = 0;
            code = 0;
        } else if (!st_valid(req) || st_rank(req) >= st_rank(cur)) {
            return;                                      /* not acknowledged: ignore request */
        }
    }
    if (!st_valid(req)) {
        err = 1;
        code = ALSC_UNKNOWN_STATE;
    } else if (req != cur) {
        uint16_t c = check_transition(e, cur, req);
        if (c) {
            err = 1;
            code = c;
        } else {
            enter_state(e, req, now);
            cur = req;
            if (!err) code = 0;
        }
    }
    if (!err)
        code = (ctl & AL_IDENT) ? (uint16_t)(REG16(e, 0x0012) ? REG16(e, 0x0012) : e->pos + 1) : 0;
    set_al_status(e, (uint16_t)(cur | (err ? AL_ERR : 0) | ((!err && (ctl & AL_IDENT)) ? AL_IDENT : 0)),
                  code, NULL);
}

/* ------------------------------------------------------------------ */
/* mailbox (no protocols: every request is answered with a mailbox     */
/* error "unsupported protocol")                                       */
/* ------------------------------------------------------------------ */
static void mbx_put_reply(esc_t *e)
{
    uint16_t st = SM_START(e, 1), sl = SM_LEN(e, 1);
    if (!(SM_ACT(e, 1) & 1) || (SM_PDI(e, 1) & 1) || (SM_STAT(e, 1) & 0x08) || sl < e->mbx_reply_len)
        return;
    if ((uint32_t)st + sl > ESC_MEM_SIZE) return;
    memset(&e->mem[st], 0, sl);
    memcpy(&e->mem[st], e->mbx_reply, (size_t)e->mbx_reply_len);
    SM_STAT(e, 1) |= 0x08 | 0x01;                        /* full, written */
}

static void mbx_firmware(esc_t *e)
{
    if (e->sm_wr_done[0] && (SM_CTRL(e, 0) & 3) == 2) {
        uint16_t st = SM_START(e, 0);
        uint8_t *m = &e->mem[st];
        uint16_t len = rd16(m);
        uint8_t type = m[5] & 0x0F;
        uint16_t detail = (len < 2 || len > SM_LEN(e, 0) - 6) ? 0x0008 /* invalid size */
                        : (type == 0 ? 0x0001 /* syntax */ : 0x0002 /* unsupported protocol */);
        if (e->cfg->verbose >= 1)
            esc_log(e, "mailbox request type %u len %u -> mailbox error 0x%04X\n", type, len, detail);
        SM_STAT(e, 0) &= (uint8_t)~0x09;                 /* PDI read the mailbox: empty */
        e->mbx_cnt = (uint8_t)(e->mbx_cnt % 7 + 1);
        memset(e->mbx_reply, 0, sizeof(e->mbx_reply));
        wr16(&e->mbx_reply[0], 4);                       /* length */
        wr16(&e->mbx_reply[2], 0);                       /* address */
        e->mbx_reply[4] = 0;                             /* channel / priority */
        e->mbx_reply[5] = (uint8_t)(0x00 | (e->mbx_cnt << 4));  /* type ERR, counter */
        wr16(&e->mbx_reply[6], 0x0001);                  /* MBX command */
        wr16(&e->mbx_reply[8], detail);
        e->mbx_reply_len = 10;
        mbx_put_reply(e);
    }
    /* repeat request (0x0806[1] toggled) -> repeat last reply, acknowledge in 0x0807[1] */
    if (((SM_ACT(e, 1) ^ SM_PDI(e, 1)) & 0x02) && !(SM_PDI(e, 1) & 1)) {
        if (e->mbx_reply_len) {
            SM_STAT(e, 1) &= (uint8_t)~0x08;
            mbx_put_reply(e);
        }
        SM_PDI(e, 1) = (uint8_t)((SM_PDI(e, 1) & ~0x02) | (SM_ACT(e, 1) & 0x02));
    }
}

/* ------------------------------------------------------------------ */
/* public                                                              */
/* ------------------------------------------------------------------ */
void esc_init(esc_t *e, int pos, int nslaves, const esc_cfg_t *cfg, int64_t now)
{
    memset(e, 0, sizeof(*e));
    e->pos = pos;
    e->last = (pos == nslaves - 1);
    e->cfg = cfg;
    /* local clock: "powered on" 5 ms before start, staggered per slave */
    e->local_base = -now + 5000000LL + (int64_t)pos * 137000LL;
    sii_build(e);

    /* ESC information (0x0000..0x000B) */
    e->mem[0x0000] = 0x04;      /* type: IP-core style ESC (the F2838x ESC is IP-core based) */
    e->mem[0x0001] = 0x03;      /* revision */
    wr16(&e->mem[0x0002], 0x0000);  /* build */
    e->mem[0x0004] = ESC_NFMMU; /* FMMUs supported */
    e->mem[0x0005] = ESC_NSM;   /* SyncManagers supported */
    e->mem[0x0006] = ESC_RAM_SIZE / 1024;  /* process data RAM in KB */
    e->mem[0x0007] = 0x0F;      /* port descriptor: port0 MII, port1 MII, port2/3 n/a */
    wr16(&e->mem[0x0008], 0x010C);  /* features: DC available, 64 bit DC, enhanced DC SYNC activation */

    e->mem[0x0100] = 0x01;      /* DL control: forwarding rule */
    e->mem[0x0102] = 0x07;      /* RX FIFO size */
    wr16(&e->mem[0x0120], AL_INIT);
    wr16(&e->mem[0x0130], AL_INIT);
    wr16(&e->mem[0x0400], 0x09C2);  /* watchdog divider: 2498 -> 100 us */
    wr16(&e->mem[0x0410], 0x03E8);  /* PDI watchdog 100 ms */
    wr16(&e->mem[0x0420], 0x03E8);  /* process data watchdog 100 ms */
    e->mem[0x0440] = 0x01;
    wr16(&e->mem[0x0930], 0x1000);
    e->mem[0x0934] = 0x04;
    e->mem[0x0935] = 0x0C;
    for (int s = 0; s < ESC_NSM; s++) SM_PDI(e, s) = 0x01;   /* firmware: all SMs off in INIT */
    esc_load_from_sii(e, 1);    /* "first EEPROM load" */
}

void esc_frame_begin(esc_t *e, int64_t t_port0, int64_t t_port1)
{
    e->t_port0 = t_port0;
    e->t_port1 = t_port1;
    e->mem[0x0502] &= (uint8_t)~0x01;   /* EEPROM write enable self-clears at SOF of next frame */
}

void esc_frame_end(esc_t *e, int64_t now)
{
    uint8_t st;

    mbx_firmware(e);
    if (e->alctl_written) {
        e->alctl_written = 0;
        al_control(e, now);
    }
    st = REG(e, 0x0130) & 0x0F;
    if (e->sm_wr_done[2] && st == AL_OP)
        memcpy(e->applied_out, &e->mem[SIM_PD_OUT_ADDR], SIM_PD_OUT_LEN);   /* apply outputs */
    if (st == AL_SAFEOP || st == AL_OP) {
        if (e->sm_rd_done[3]) {                          /* inputs were read: new input data */
            e->counter++;
            write_inputs(e);
        }
    }
    /* PDI has consumed write-direction buffers */
    for (int s = 0; s < ESC_NSM; s++)
        if (e->sm_wr_done[s] && ((SM_CTRL(e, s) >> 2) & 3) == 1 && (SM_CTRL(e, s) & 3) != 2)
            SM_STAT(e, s) &= (uint8_t)~0x01;
    memset(e->sm_wr_done, 0, sizeof(e->sm_wr_done));
    memset(e->sm_rd_done, 0, sizeof(e->sm_rd_done));
    esc_tick(e, now);
}

void esc_tick(esc_t *e, int64_t now)
{
    uint8_t st = REG(e, 0x0130) & 0x0F;
    uint16_t wdt = REG16(e, 0x0420), div = REG16(e, 0x0400);

    if (!e->cfg->watchdog || st != AL_OP || wdt == 0 || !(SM_CTRL(e, 2) & 0x40) || !(SM_ACT(e, 2) & 1))
        return;
    if (now - e->wd_last_trigger > (int64_t)wdt * (div + 2) * 40) {
        e->mem[0x0440] &= (uint8_t)~0x01;               /* expired */
        if (e->mem[0x0442] < 0xFF) e->mem[0x0442]++;
        e->st_wd_expired++;
        memset(e->applied_out, 0, sizeof(e->applied_out));
        enter_state(e, AL_SAFEOP, now);
        set_al_status(e, AL_SAFEOP | AL_ERR, ALSC_SM_WATCHDOG, "(process data watchdog expired)");
    }
}
