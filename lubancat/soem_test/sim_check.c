/*
 * sim_check - end-to-end checker: SOEM v2.0.1 master <-> esc_sim over a veth.
 *
 * Usage: sim_check -i ecm0 [-n 2] [-t 30] [-c 1000] [-p 50] [-x]
 *   -i IF    master interface (veth end in the root netns; physical NICs and end0 refused)
 *   -n N     expected number of slaves (default 2)
 *   -t SEC   seconds of cyclic operation in OP (default 30)
 *   -c US    cycle time in us (default 1000)
 *   -p PRIO  SCHED_FIFO priority for the cyclic loop (default 0 = normal)
 *   -x       extra tests: SII busy/write/readback/reload, invalid state change + ack,
 *            device identification, mailbox error reply, NOP/APRW/FPRW/BRW/ARMW,
 *            bit-oriented FMMU, R/W offset, dcsync0, loop control, SM watchdog + recovery
 *
 * Every OP cycle it writes Out1 = f(cycle, slave), Out2 = ~Out1 to each slave and checks
 *   - WKC == outputsWKC*2 + inputsWKC
 *   - input Counter (0x6000:01) incremented by exactly 1
 *   - input Echo Out1 (0x6000:02) == Out1 written in the previous cycle
 * and records the send->receive round trip time.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "soem/soem.h"

static ecx_contextt ctx;
static uint8 IOmap[4096];
static int g_fail;

#define CHECK(cond, ...) do { if (cond) { printf("  PASS: "); } else { printf("  FAIL: "); g_fail++; } \
                              printf(__VA_ARGS__); printf("\n"); } while (0)

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static uint16_t le16(const uint8 *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static int expected_wkc(void)
{
    return ctx.grouplist[0].outputsWKC * 2 + ctx.grouplist[0].inputsWKC;
}

static int roundtrip(int64_t *rtt)
{
    int64_t t0 = now_ns();
    int wkc;
    ecx_send_processdata(&ctx);
    wkc = ecx_receive_processdata(&ctx, EC_TIMEOUTRET);
    if (rtt) *rtt = now_ns() - t0;
    return wkc;
}

static void sleep_until(struct timespec *ts, long cycle_ns)
{
    ts->tv_nsec += cycle_ns;
    while (ts->tv_nsec >= 1000000000L) { ts->tv_nsec -= 1000000000L; ts->tv_sec++; }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ts, NULL);
}

static uint16_t al_status(int s, uint16_t *code)
{
    uint16_t buf[3] = {0, 0, 0};
    ecx_FPRD(&ctx.port, ctx.slavelist[s].configadr, ECT_REG_ALSTAT, 6, buf, EC_TIMEOUTRET3);
    if (code) *code = etohs(buf[2]);
    return etohs(buf[0]);
}

static uint32_t dc_diff(int s)
{
    uint32_t v = 0;
    ecx_FPRD(&ctx.port, ctx.slavelist[s].configadr, ECT_REG_DCSYSDIFF, 4, &v, EC_TIMEOUTRET3);
    return etohl(v);
}

static void print_dc_diff(const char *tag)
{
    printf("  DC 0x092C system time difference (%s):", tag);
    for (int s = 1; s <= ctx.slavecount; s++) {
        uint32_t d = dc_diff(s);
        printf("  S%d %s%u ns", s, (d & 0x80000000u) ? "local>=rx " : "local<rx ", d & 0x7FFFFFFFu);
    }
    printf("\n");
}

/* ------------------------------------------------------------------ */
static void test_sii(void)
{
    uint16_t ctl[3], st = 0, cfg = ctx.slavelist[1].configadr;
    uint32_t orig, back;
    int seen_busy = 0;

    printf("[SII] EEPROM interface\n");
    ecx_eeprom2master(&ctx, 1);
    /* raw read command, then poll status immediately: busy bit should be visible */
    ctl[0] = htoes(EC_ECMD_READ); ctl[1] = htoes(0x000A); ctl[2] = 0;
    ecx_FPWR(&ctx.port, cfg, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
    for (int i = 0; i < 50; i++) {
        ecx_FPRD(&ctx.port, cfg, ECT_REG_EEPSTAT, 2, &st, EC_TIMEOUTRET3);
        st = etohs(st);
        if (st & EC_ESTAT_BUSY) seen_busy++;
        else break;
    }
    CHECK(seen_busy > 0, "busy bit observed on %d status polls after READ command", seen_busy);
    {
        uint32_t v = 0;
        ecx_FPRD(&ctx.port, cfg, ECT_REG_EEPDAT, 4, &v, EC_TIMEOUTRET3);
        CHECK(etohl(v) == 0x00EC5100u, "words 0x000A-B (product code) = 0x%08X", etohl(v));
    }
    /* write without write-enable -> error bit 14 */
    ctl[0] = htoes(0x0200); ctl[1] = htoes(0x07F0); ctl[2] = 0;
    ecx_FPWR(&ctx.port, cfg, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
    ecx_FPRD(&ctx.port, cfg, ECT_REG_EEPSTAT, 2, &st, EC_TIMEOUTRET3);
    st = etohs(st);
    CHECK((st & 0x4000) != 0, "write command without write enable -> error bit 14 (status 0x%04X)", st);
    /* proper write + read back via SOEM API (word 0x07F0 is unused), then restore */
    orig = ecx_readeeprom(&ctx, 1, 0x07F0, EC_TIMEOUTEEP);
    CHECK(ecx_writeeeprom(&ctx, 1, 0x07F0, 0xA55A, EC_TIMEOUTEEP) > 0, "ecx_writeeeprom word 0x07F0 = 0xA55A");
    back = ecx_readeeprom(&ctx, 1, 0x07F0, EC_TIMEOUTEEP);
    CHECK((back & 0xFFFF) == 0xA55A, "read back word 0x07F0 = 0x%04X (was 0x%04X)", back & 0xFFFF, orig & 0xFFFF);
    ecx_writeeeprom(&ctx, 1, 0x07F0, (uint16)(orig & 0xFFFF), EC_TIMEOUTEEP);
    ecx_eeprom2pdi(&ctx, 1);
}

static void test_state_errors(void)
{
    uint16_t st, code, w;
    int s = 1, cfg = ctx.slavelist[s].configadr;

    printf("[AL] invalid state change, error acknowledge, device identification\n");
    w = htoes(EC_STATE_BOOT);                    /* SAFEOP -> BOOT is not allowed */
    ecx_FPWR(&ctx.port, (uint16)cfg, ECT_REG_ALCTL, 2, &w, EC_TIMEOUTRET3);
    st = al_status(s, &code);
    CHECK(st == (EC_STATE_SAFE_OP | EC_STATE_ERROR) && code == 0x0011,
          "SAFEOP -> BOOT refused: AL status 0x%02X code 0x%04X (%s)", st, code, ec_ALstatuscode2string(code));
    w = htoes(EC_STATE_OPERATIONAL);             /* higher state without ack is ignored */
    ecx_FPWR(&ctx.port, (uint16)cfg, ECT_REG_ALCTL, 2, &w, EC_TIMEOUTRET3);
    st = al_status(s, &code);
    CHECK(st == (EC_STATE_SAFE_OP | EC_STATE_ERROR), "request OP without ack ignored: AL status 0x%02X", st);
    w = htoes(EC_STATE_SAFE_OP | EC_STATE_ACK);
    ecx_FPWR(&ctx.port, (uint16)cfg, ECT_REG_ALCTL, 2, &w, EC_TIMEOUTRET3);
    st = al_status(s, &code);
    CHECK(st == EC_STATE_SAFE_OP && code == 0, "SAFEOP+ACK clears error: AL status 0x%02X code 0x%04X", st, code);
    w = htoes(EC_STATE_SAFE_OP | 0x20);
    ecx_FPWR(&ctx.port, (uint16)cfg, ECT_REG_ALCTL, 2, &w, EC_TIMEOUTRET3);
    st = al_status(s, &code);
    CHECK((st & 0x20) && code == s, "device identification: AL status 0x%02X, ID in AL status code = %u", st, code);
    w = htoes(EC_STATE_SAFE_OP);
    ecx_FPWR(&ctx.port, (uint16)cfg, ECT_REG_ALCTL, 2, &w, EC_TIMEOUTRET3);
    st = al_status(s, &code);
    CHECK(st == EC_STATE_SAFE_OP && code == 0, "identification request cleared: AL status 0x%02X code 0x%04X", st, code);
}

static void test_mailbox(void)
{
    uint8 mbx[128], rep[128], stat = 0;
    uint16_t cfg = ctx.slavelist[2 <= ctx.slavecount ? 2 : 1].configadr;
    int wkc;

    printf("[MBX] mailbox request on a slave without mailbox protocols\n");
    memset(mbx, 0, sizeof(mbx));
    mbx[0] = 10; mbx[1] = 0;                     /* length */
    mbx[5] = 0x03 | (1 << 4);                    /* type CoE, counter 1 */
    mbx[6] = 0x00; mbx[7] = 0x20;                /* CoE header: SDO request */
    mbx[8] = 0x40; mbx[9] = 0x18; mbx[10] = 0x10; mbx[11] = 0x01;  /* upload 0x1018:01 */
    wkc = ecx_FPWR(&ctx.port, cfg, 0x1000, sizeof(mbx), mbx, EC_TIMEOUTRET3);
    CHECK(wkc == 1, "write SM0 mailbox (128 bytes) wkc=%d", wkc);
    ecx_FPRD(&ctx.port, cfg, ECT_REG_SM1STAT, 1, &stat, EC_TIMEOUTRET3);
    CHECK(stat & 0x08, "SM1 (mailbox in) full after request: status 0x%02X", stat);
    memset(rep, 0, sizeof(rep));
    wkc = ecx_FPRD(&ctx.port, cfg, 0x1080, sizeof(rep), rep, EC_TIMEOUTRET3);
    CHECK(wkc == 1 && (rep[5] & 0x0F) == 0 && le16(&rep[6]) == 0x0001 && le16(&rep[8]) == 0x0002,
          "reply: wkc=%d type=%u service=0x%04X detail=0x%04X (mailbox error, unsupported protocol)",
          wkc, rep[5] & 0x0F, le16(&rep[6]), le16(&rep[8]));
    ecx_FPRD(&ctx.port, cfg, ECT_REG_SM1STAT, 1, &stat, EC_TIMEOUTRET3);
    wkc = ecx_FPRD(&ctx.port, cfg, 0x1080, sizeof(rep), rep, EC_TIMEOUTRET3);
    CHECK(!(stat & 0x08) && wkc == 0, "SM1 empty after read (status 0x%02X), reading empty mailbox gives wkc=%d", stat, wkc);
}

/* ------------------------------------------------------------------ */
/* single raw datagram via the SOEM base API (same pattern as ecx_FPRD in
 * src/ec_base.c), but the returned data is copied for any received frame */
static int raw_dgram(uint8 cmd, uint16 adp, uint16 ado, uint16 len, void *data)
{
    ecx_portt *port = &ctx.port;
    uint8 idx = ecx_getindex(port);
    int wkc;
    ecx_setupdatagram(port, &(port->txbuf[idx]), cmd, idx, adp, ado, len, data);
    wkc = ecx_srconfirm(port, idx, EC_TIMEOUTRET3);
    if (wkc >= 0) memcpy(data, &(port->rxbuf[idx][EC_HEADERSIZE]), len);
    ecx_setbufstat(port, idx, EC_BUF_EMPTY);
    return wkc;
}

static uint16 eep_wait(uint16 cfg)
{
    uint16 st = 0;
    for (int i = 0; i < 200; i++) {
        ecx_FPRD(&ctx.port, cfg, ECT_REG_EEPSTAT, 2, &st, EC_TIMEOUTRET3);
        st = etohs(st);
        if (!(st & EC_ESTAT_BUSY)) break;
        usleep(100);
    }
    return st;
}

static void test_raw(void)
{
    uint16 c1 = ctx.slavelist[1].configadr, c2;
    uint8 b[8], r[8], v1, v2;
    int wkc, wkc2;

    if (ctx.slavecount < 2) { printf("[RAW] skipped (needs 2 slaves)\n"); return; }
    c2 = ctx.slavelist[2].configadr;
    printf("[RAW] commands / features not used by the SOEM samples\n");

    /* NOP: SOEM zero-fills the data of NOP/xPRD/BRD/LRD datagrams (src/ec_base.c);
     * the ESCs must not touch the datagram (registers 0x0000.. hold non-zero values) */
    memset(b, 0x5A, 4);
    wkc = raw_dgram(EC_CMD_NOP, 0x0000, 0x0000, 4, b);
    CHECK(wkc == 0 && b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0,
          "NOP to ADP 0 ADO 0: wkc %d, data %02X %02X %02X %02X (sent as zeros, untouched)", wkc, b[0], b[1], b[2], b[3]);

    /* APRW on slave 2 (auto-increment address -1) in user RAM 0x0F80 */
    memcpy(b, "\x11\x22\x33\x44", 4);
    ecx_FPWR(&ctx.port, c2, 0x0F80, 4, b, EC_TIMEOUTRET3);
    memcpy(b, "\xAA\xBB\xCC\xDD", 4);
    wkc = raw_dgram(EC_CMD_APRW, 0xFFFF, 0x0F80, 4, b);
    ecx_FPRD(&ctx.port, c2, 0x0F80, 4, r, EC_TIMEOUTRET3);
    CHECK(wkc == 3 && !memcmp(b, "\x11\x22\x33\x44", 4) && !memcmp(r, "\xAA\xBB\xCC\xDD", 4),
          "APRW S2: wkc %d, returned old %02X%02X%02X%02X, memory now %02X%02X%02X%02X",
          wkc, b[0], b[1], b[2], b[3], r[0], r[1], r[2], r[3]);

    /* FPRW on slave 1 with Physical Read/Write Offset 0x0108 = 4 */
    {
        uint16 ofs = htoes(4);
        memcpy(b, "\x01\x02\x03\x04", 4);
        ecx_FPWR(&ctx.port, c1, 0x0F90, 4, b, EC_TIMEOUTRET3);
        memset(b, 0, 4);
        ecx_FPWR(&ctx.port, c1, 0x0F94, 4, b, EC_TIMEOUTRET3);
        ecx_FPWR(&ctx.port, c1, 0x0108, 2, &ofs, EC_TIMEOUTRET3);
        memcpy(b, "\x9A\xBC\xDE\xF0", 4);
        wkc = raw_dgram(EC_CMD_FPRW, c1, 0x0F90, 4, b);
        ofs = 0;
        ecx_FPWR(&ctx.port, c1, 0x0108, 2, &ofs, EC_TIMEOUTRET3);
        ecx_FPRD(&ctx.port, c1, 0x0F94, 4, r, EC_TIMEOUTRET3);
        CHECK(wkc == 3 && !memcmp(b, "\x01\x02\x03\x04", 4) && !memcmp(r, "\x9A\xBC\xDE\xF0", 4),
              "FPRW S1 with R/W offset 4: wkc %d, read @0F90 %02X%02X%02X%02X, written @0F94 %02X%02X%02X%02X",
              wkc, b[0], b[1], b[2], b[3], r[0], r[1], r[2], r[3]);
    }

    /* BRW: every ESC ORs its memory into the data and writes the data as it receives it */
    v1 = 0x01; v2 = 0x02;
    ecx_FPWR(&ctx.port, c1, 0x0F88, 1, &v1, EC_TIMEOUTRET3);
    ecx_FPWR(&ctx.port, c2, 0x0F88, 1, &v2, EC_TIMEOUTRET3);
    b[0] = 0x80;
    wkc = raw_dgram(EC_CMD_BRW, 0, 0x0F88, 1, b);
    ecx_FPRD(&ctx.port, c1, 0x0F88, 1, &v1, EC_TIMEOUTRET3);
    ecx_FPRD(&ctx.port, c2, 0x0F88, 1, &v2, EC_TIMEOUTRET3);
    CHECK(wkc == 6 && b[0] == 0x83 && v1 == 0x80 && v2 == 0x81,
          "BRW: wkc %d, result 0x%02X (0x80|0x01|0x02), S1 mem 0x%02X, S2 mem 0x%02X", wkc, b[0], v1, v2);

    /* ARMW: position 0 reads, all others write */
    {
        uint16 w = htoes(0x5A5A), z = 0, d = 0, r2 = 0;
        ecx_FPWR(&ctx.port, c1, 0x0F8C, 2, &w, EC_TIMEOUTRET3);
        ecx_FPWR(&ctx.port, c2, 0x0F8C, 2, &z, EC_TIMEOUTRET3);
        wkc = ecx_ARMW(&ctx.port, 0, 0x0F8C, 2, &d, EC_TIMEOUTRET3);
        ecx_FPRD(&ctx.port, c2, 0x0F8C, 2, &r2, EC_TIMEOUTRET3);
        CHECK(wkc == 2 && etohs(d) == 0x5A5A && etohs(r2) == 0x5A5A,
              "ARMW: wkc %d, data 0x%04X, S2 received 0x%04X", wkc, etohs(d), etohs(r2));
    }

    /* bit-oriented FMMU: logical 0x00010000 bit 4 .. 0x00010001 bit 7 (12 bits) -> phys 0x0F98 bit 0 */
    {
        ec_fmmut f;
        uint8 ph[2] = {0xBC, 0x0A}, lg[2] = {0, 0};
        memset(&f, 0, sizeof(f));
        f.LogStart = htoel(0x00010000); f.LogLength = htoes(2); f.LogStartbit = 4; f.LogEndbit = 7;
        f.PhysStart = htoes(0x0F98); f.PhysStartBit = 0; f.FMMUtype = 3; f.FMMUactive = 1;
        ecx_FPWR(&ctx.port, c1, 0x0F98, 2, ph, EC_TIMEOUTRET3);
        ecx_FPWR(&ctx.port, c1, ECT_REG_FMMU3, sizeof(f), &f, EC_TIMEOUTRET3);
        wkc = ecx_LRD(&ctx.port, 0x00010000, 2, lg, EC_TIMEOUTRET3);
        CHECK(wkc == 1 && lg[0] == 0xC0 && lg[1] == 0xAB,
              "bit FMMU LRD: wkc %d, logical %02X %02X (expect C0 AB = 0xABC << 4)", wkc, lg[0], lg[1]);
        lg[0] = 0x7F; lg[1] = 0x56;            /* logical bits 4..15 = 0x567, bits 0..3 unmapped */
        wkc = ecx_LWR(&ctx.port, 0x00010000, 2, lg, EC_TIMEOUTRET3);
        ecx_FPRD(&ctx.port, c1, 0x0F98, 2, ph, EC_TIMEOUTRET3);
        CHECK(wkc == 1 && ph[0] == 0x67 && ph[1] == 0x05,
              "bit FMMU LWR: wkc %d, physical %02X %02X (expect 67 05, upper nibble kept)", wkc, ph[0], ph[1]);
        memset(&f, 0, sizeof(f));
        ecx_FPWR(&ctx.port, c1, ECT_REG_FMMU3, sizeof(f), &f, EC_TIMEOUTRET3);
    }

    /* SII reload.  NOTE: SOEM's EC_ECMD_RELOAD is 0x0300 (include/soem/ec_type.h, not used
     * by SOEM itself) = command 011b, which the ESC datasheet (Section II, Table 66) lists as
     * reserved/invalid; reload is 100b = 0x0400.  Check both. */
    {
        uint16 ctl[3], st, w0, pdi = 0;
        ecx_eeprom2master(&ctx, 1);
        ctl[0] = htoes(EC_ECMD_RELOAD); ctl[1] = 0; ctl[2] = 0;
        ecx_FPWR(&ctx.port, c1, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
        st = eep_wait(c1);
        CHECK((st & 0x2000) != 0, "SOEM EC_ECMD_RELOAD (0x%04X) -> invalid command, error bit 13 (status 0x%04X)",
              (unsigned)EC_ECMD_RELOAD, st);
        ctl[0] = htoes(EC_ECMD_NOP);                     /* clear error bits */
        ecx_FPWR(&ctx.port, c1, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
        /* corrupt word 0 -> reload reports checksum error (bit 11), registers not reloaded */
        w0 = (uint16)(ecx_readeeprom(&ctx, 1, 0x0000, EC_TIMEOUTEEP) & 0xFFFF);
        ecx_writeeeprom(&ctx, 1, 0x0000, (uint16)(w0 ^ 0x0001), EC_TIMEOUTEEP);
        eep_wait(c1);
        ctl[0] = htoes(0x0400);
        ecx_FPWR(&ctx.port, c1, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
        st = eep_wait(c1);
        ecx_FPRD(&ctx.port, c1, ECT_REG_PDICTL, 2, &pdi, EC_TIMEOUTRET3);
        CHECK((st & 0x0800) && !(st & 0x6000) && etohs(pdi) == w0,
              "reload (0x0400) with corrupted word 0: checksum error bit 11 (status 0x%04X), 0x0140 unchanged 0x%04X",
              st, etohs(pdi));
        ecx_writeeeprom(&ctx, 1, 0x0000, w0, EC_TIMEOUTEEP);
        eep_wait(c1);
        ecx_FPWR(&ctx.port, c1, ECT_REG_EEPCTL, sizeof(ctl), ctl, EC_TIMEOUTRET3);
        st = eep_wait(c1);
        CHECK(!(st & 0x6800), "reload (0x0400) after restore: no checksum/command error (status 0x%04X)", st);
        ecx_eeprom2pdi(&ctx, 1);
    }

    /* DC SYNC0 activation via SOEM's ecx_dcsync0 */
    {
        uint8 act = 0;
        uint32 cyc = 0;
        uint64 n1 = 0, n2 = 0;
        ecx_dcsync0(&ctx, 1, TRUE, 1000000, 0);
        ecx_FPRD(&ctx.port, c1, ECT_REG_DCSYNCACT, 1, &act, EC_TIMEOUTRET3);
        ecx_FPRD(&ctx.port, c1, ECT_REG_DCCYCLE0, 4, &cyc, EC_TIMEOUTRET3);
        usleep(150000);                         /* first pulse is >= 100 ms in the future */
        ecx_FPRD(&ctx.port, c1, ECT_REG_DCSTART0, 8, &n1, EC_TIMEOUTRET3);
        usleep(3000);
        ecx_FPRD(&ctx.port, c1, ECT_REG_DCSTART0, 8, &n2, EC_TIMEOUTRET3);
        n1 = etohll(n1); n2 = etohll(n2);
        CHECK(act == 0x03 && etohl(cyc) == 1000000 && n2 > n1 && (n2 - n1) % 1000000 == 0,
              "dcsync0: 0x0981=0x%02X cycle %u ns, next SYNC0 advanced by %llu ns", act, etohl(cyc),
              (unsigned long long)(n2 - n1));
        ecx_dcsync0(&ctx, 1, FALSE, 0, 0);
    }

    /* loop control: force port 1 of slave 1 closed -> slave 2 unreachable */
    {
        uint8 lc = 0x0C, z = 0;
        uint16 dls = 0, w = 0;
        ecx_FPWR(&ctx.port, c1, ECT_REG_DLPORT, 1, &lc, EC_TIMEOUTRET3);
        wkc = ecx_BRD(&ctx.port, 0, ECT_REG_TYPE, 2, &w, EC_TIMEOUTRET3);
        ecx_FPRD(&ctx.port, c1, ECT_REG_DLSTAT, 2, &dls, EC_TIMEOUTRET3);
        ecx_FPWR(&ctx.port, c1, ECT_REG_DLPORT, 1, &z, EC_TIMEOUTRET3);
        wkc2 = ecx_BRD(&ctx.port, 0, ECT_REG_TYPE, 2, &w, EC_TIMEOUTRET3);
        CHECK(wkc == 1 && (etohs(dls) & 0x0C00) == 0x0400 && wkc2 == 2,
              "port 1 forced closed: BRD wkc %d, DL status 0x%04X; reopened: BRD wkc %d", wkc, etohs(dls), wkc2);
    }
}

/* ------------------------------------------------------------------ */
typedef struct {
    long n, wkc_err, cnt_err, echo_err;
    int64_t rtt_min, rtt_max, rtt_sum;
    long hist[8];   /* <25 <50 <100 <200 <500 <1000 <2000 >=2000 us */
} cstats_t;

static void hist_add(cstats_t *c, int64_t rtt)
{
    static const int64_t lim[] = {25000, 50000, 100000, 200000, 500000, 1000000, 2000000};
    int i;
    for (i = 0; i < 7 && rtt >= lim[i]; i++) ;
    c->hist[i]++;
    if (c->n == 1 || rtt < c->rtt_min) c->rtt_min = rtt;
    if (rtt > c->rtt_max) c->rtt_max = rtt;
    c->rtt_sum += rtt;
}

/* run cyclic process data for 'cycles'; returns 0 if all checks passed.
 * Echo latency: the simulator refreshes its inputs right after they were read.
 * With LRW (outputs written in the same datagram) the echo therefore shows the
 * outputs of the previous cycle; with blockLRW SOEM sends LRD in one frame and
 * LWR in a second frame, so the echo lags by two cycles. */
static int run_op(long cycles, long cycle_ns, cstats_t *c, int verbose)
{
    struct timespec ts;
    uint16_t prev_cnt[64], prev_out[64], prev_out2[64];
    int have_prev = 0, exp = expected_wkc();
    int lag = ctx.grouplist[0].blockLRW ? 2 : 1;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    for (long i = 0; i < cycles; i++) {
        int64_t rtt;
        int wkc;
        for (int s = 1; s <= ctx.slavecount; s++) {
            uint16_t o1 = (uint16_t)(i * 7 + s * 0x1000);
            uint8 *o = ctx.slavelist[s].outputs;
            o[0] = o1 & 0xFF; o[1] = o1 >> 8;
            o[2] = (uint8)~o[0]; o[3] = (uint8)~o[1];
        }
        wkc = roundtrip(&rtt);
        c->n++;
        hist_add(c, rtt);
        if (wkc != exp) {
            c->wkc_err++;
            if (verbose >= 0 && c->wkc_err <= 5) printf("  cycle %ld: WKC %d expected %d\n", i, wkc, exp);
            have_prev = 0;
        } else {
            for (int s = 1; s <= ctx.slavecount; s++) {
                uint16_t cnt = le16(ctx.slavelist[s].inputs), echo = le16(ctx.slavelist[s].inputs + 2);
                if (have_prev >= 1 && cnt != (uint16_t)(prev_cnt[s] + 1)) {
                    if (++c->cnt_err <= 5 && verbose >= 0) printf("  cycle %ld S%d: counter %u after %u\n", i, s, cnt, prev_cnt[s]);
                }
                if (have_prev >= lag) {
                    uint16_t want = lag == 2 ? prev_out2[s] : prev_out[s];
                    if (echo != want) {
                        if (++c->echo_err <= 5 && verbose >= 0) printf("  cycle %ld S%d: echo 0x%04X expected 0x%04X\n", i, s, echo, want);
                    }
                }
                prev_cnt[s] = cnt;
                prev_out2[s] = prev_out[s];
                prev_out[s] = le16(ctx.slavelist[s].outputs);
            }
            have_prev++;
        }
        if (verbose > 0 && (i % 5000 == 0 || i == cycles - 1)) {
            printf("  cycle %6ld WKC %d rtt %4lld us DCtime %lld O:", i, wkc, (long long)(rtt / 1000),
                   (long long)ctx.DCtime);
            for (int b = 0; b < (int)ctx.grouplist[0].Obytes; b++) printf(" %02X", ctx.grouplist[0].outputs[b]);
            printf(" I:");
            for (int b = 0; b < (int)ctx.grouplist[0].Ibytes; b++) printf(" %02X", ctx.grouplist[0].inputs[b]);
            printf("\n");
        }
        sleep_until(&ts, cycle_ns);
    }
    return (c->wkc_err || c->cnt_err || c->echo_err) ? -1 : 0;
}

static int go_state(uint16 state, long cycle_ns)
{
    struct timespec ts;
    ctx.slavelist[0].state = state;
    ecx_writestate(&ctx, 0);
    clock_gettime(CLOCK_MONOTONIC, &ts);
    for (int i = 0; i < 2000; i++) {               /* keep process data running meanwhile */
        roundtrip(NULL);
        if ((i % 10) == 0 && ecx_statecheck(&ctx, 0, state, 0) == state) return 1;
        sleep_until(&ts, cycle_ns);
    }
    return 0;
}

static void test_watchdog(long cycle_ns)
{
    uint16_t st, code;
    printf("[WD] stop process data for 300 ms in OP -> SM watchdog (100 ms) expires\n");
    usleep(300000);
    st = al_status(1, &code);
    CHECK(st == (EC_STATE_SAFE_OP | EC_STATE_ERROR) && code == 0x001B,
          "S1 AL status 0x%02X code 0x%04X (%s)", st, code, ec_ALstatuscode2string(code));
    ctx.slavelist[0].state = EC_STATE_SAFE_OP | EC_STATE_ACK;
    ecx_writestate(&ctx, 0);
    CHECK(go_state(EC_STATE_OPERATIONAL, cycle_ns), "ack + request OP: all slaves back in OP");
}

int main(int argc, char **argv)
{
    const char *ifname = NULL;
    int opt, nexp = 2, secs = 30, prio = 0, extra = 0;
    long cycle_us = 1000;
    cstats_t c;
    char path[300];
    struct stat sb;

    while ((opt = getopt(argc, argv, "i:n:t:c:p:x")) != -1) {
        switch (opt) {
        case 'i': ifname = optarg; break;
        case 'n': nexp = atoi(optarg); break;
        case 't': secs = atoi(optarg); break;
        case 'c': cycle_us = atol(optarg); break;
        case 'p': prio = atoi(optarg); break;
        case 'x': extra = 1; break;
        default: fprintf(stderr, "usage: %s -i ecm0 [-n 2] [-t 30] [-c 1000] [-p prio] [-x]\n", argv[0]); return 2;
        }
    }
    if (!ifname) { fprintf(stderr, "-i required\n"); return 2; }
    snprintf(path, sizeof(path), "/sys/class/net/%s/device", ifname);
    if (strcmp(ifname, "end0") == 0 || lstat(path, &sb) == 0) {
        fprintf(stderr, "refusing to run on %s (physical NIC / shared LAN); use the veth ecm0\n", ifname);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0) perror("sched_setscheduler");
        mlockall(MCL_CURRENT | MCL_FUTURE);
    }

    printf("sim_check on %s: expect %d slaves, %d s of OP at %ld us\n", ifname, nexp, secs, cycle_us);
    if (!ecx_init(&ctx, ifname)) { printf("ecx_init failed\n"); return 1; }
    if (ecx_config_init(&ctx) <= 0) { printf("no slaves\n"); ecx_close(&ctx); return 1; }
    ecx_config_map_group(&ctx, IOmap, 0);
    ecx_configdc(&ctx);
    printf("[CFG]\n");
    CHECK(ctx.slavecount == nexp, "slave count %d", ctx.slavecount);
    for (int s = 1; s <= ctx.slavecount; s++) {
        ec_slavet *sl = &ctx.slavelist[s];
        printf("  S%d 0x%04X \"%s\" man 0x%08X id 0x%08X rev 0x%08X ser %u O %d bit I %d bit DC %d delay %d ns ports %d\n",
               s, sl->configadr, sl->name, sl->eep_man, sl->eep_id, sl->eep_rev, sl->eep_ser, sl->Obits, sl->Ibits,
               sl->hasdc, sl->pdelay, sl->activeports);
        CHECK(strcmp(sl->name, "ESC_SIM slave") == 0 && sl->Obits == 32 && sl->Ibits == 32 && sl->hasdc,
              "S%d name/PDO sizes/DC", s);
    }
    CHECK(expected_wkc() == 3 * ctx.slavecount, "expected WKC %d (outputsWKC %d, inputsWKC %d)",
          expected_wkc(), ctx.grouplist[0].outputsWKC, ctx.grouplist[0].inputsWKC);
    CHECK(ecx_statecheck(&ctx, 0, EC_STATE_SAFE_OP, EC_TIMEOUTSTATE) == EC_STATE_SAFE_OP, "all slaves SAFEOP");
    print_dc_diff("after configdc");

    if (extra) {
        test_sii();
        test_state_errors();
        test_mailbox();
        test_raw();
    }

    memset(&c, 0, sizeof(c));
    {   /* a few cycles in SAFEOP so that outputs are valid, then OP */
        cstats_t tmp; memset(&tmp, 0, sizeof(tmp));
        run_op(100, cycle_us * 1000, &tmp, -1);   /* SAFEOP: outputs not applied, ignore */
    }
    CHECK(go_state(EC_STATE_OPERATIONAL, cycle_us * 1000), "all slaves OP");
    print_dc_diff("entering OP");

    printf("[OP] %d s cyclic\n", secs);
    run_op((long)secs * 1000000L / cycle_us, cycle_us * 1000, &c, 1);
    CHECK(c.wkc_err == 0, "%ld cycles, WKC errors %ld", c.n, c.wkc_err);
    CHECK(c.cnt_err == 0, "input counter increments by 1 every cycle (errors %ld)", c.cnt_err);
    CHECK(c.echo_err == 0, "Echo Out1 == Out1 written %d cycle(s) earlier (%s; errors %ld)",
          ctx.grouplist[0].blockLRW ? 2 : 1, ctx.grouplist[0].blockLRW ? "LRD+LWR" : "LRW", c.echo_err);
    printf("  RTT send->receive: min %lld us avg %lld us max %lld us\n", (long long)(c.rtt_min / 1000),
           (long long)(c.n ? c.rtt_sum / c.n / 1000 : 0), (long long)(c.rtt_max / 1000));
    printf("  RTT histogram: <25us %ld, <50 %ld, <100 %ld, <200 %ld, <500 %ld, <1000 %ld, <2000 %ld, >=2000 %ld\n",
           c.hist[0], c.hist[1], c.hist[2], c.hist[3], c.hist[4], c.hist[5], c.hist[6], c.hist[7]);
    print_dc_diff("after OP run");
    CHECK(ecx_readstate(&ctx) == EC_STATE_OPERATIONAL, "still OP after the run");

    if (extra) {
        cstats_t tmp; memset(&tmp, 0, sizeof(tmp));
        test_watchdog(cycle_us * 1000);
        run_op(2000, cycle_us * 1000, &tmp, 0);
        CHECK(tmp.wkc_err == 0 && tmp.cnt_err == 0 && tmp.echo_err == 0,
              "2000 cycles after recovery: WKC/counter/echo errors %ld/%ld/%ld", tmp.wkc_err, tmp.cnt_err, tmp.echo_err);
    }

    ctx.slavelist[0].state = EC_STATE_INIT;
    ecx_writestate(&ctx, 0);
    CHECK(ecx_statecheck(&ctx, 0, EC_STATE_INIT, EC_TIMEOUTSTATE) == EC_STATE_INIT, "back to INIT");
    ecx_close(&ctx);
    printf("RESULT: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
