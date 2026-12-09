/*
 * test_pd.c -- TEST ONLY (host, gcc): the CPU1 <-> CM process-data
 * interface with the message RAMs replaced by ordinary memory ("fake
 * MSGRAM"). Links the unmodified CM side (cm_slaveinfo/ecat_pd_cm.c) with
 * the unmodified CPU1 side (cpu1/ecat_pd_cpu1.c, compiled with gcc).
 *
 *   part 1  functional checks, one thread, fake clock (1 tick = 1 ns):
 *           layout export / accept, accessors, ownership CPU1 / APP /
 *           HOLD / ZERO, timeout boundary, detach, skipped and reused
 *           images, torn copies on both sides (sequence words forced to the
 *           values a lapping writer leaves), layout change, image too big,
 *           CM restart, stale CPU1 block, input age, IPC flag.
 *   part 2  stress: the CM role and the CPU1 role in two threads spinning
 *           on the shared blocks (256-byte images both ways, no pauses) for
 *           N seconds. Every image a side accepts is checked word by word
 *           (all words must belong to the same image). The writer laps the
 *           reader all the time, so inconsistent copies must be seen
 *           (retries / busy) and must never be delivered. On the LubanCat
 *           (ARM64, weakly ordered memory) this also exercises the
 *           barriers of ecat_pd_ipc.h.
 *
 * usage: test_pd [stress seconds (default 5, 0 = skip)]
 * exit 0 = every check passed (part 2: 0 inconsistent images delivered)
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ecat_pd_ipc.h"
#include "ecat_pd_cm.h"
#include "ecat_pd_cpu1.h"

static int s_fails, s_checks, s_verbose;
#define CHECK(c, ...)                                                                              \
   do                                                                                              \
   {                                                                                               \
      s_checks++;                                                                                  \
      if (!(c))                                                                                    \
      {                                                                                            \
         s_fails++;                                                                                \
         printf("FAIL line %d: ", __LINE__);                                                       \
         printf(__VA_ARGS__);                                                                      \
         printf("\n");                                                                             \
      }                                                                                            \
   } while (0)

/* ---- hooks: time, IPC flag, log ------------------------------------- */
static int s_fake = 1;
static uint64_t s_now = 1000000000ULL;
static int s_flag;

static uint64_t real_ns(void)
{
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   return ((uint64_t)t.tv_sec * 1000000000ULL) + (uint64_t)t.tv_nsec;
}
uint64_t app_pd_ticks(void) { return s_fake ? s_now : real_ns(); }
uint32_t app_pd_ticks_per_us(void) { return 1000U; }
int app_pd_notify(void) { return __atomic_exchange_n(&s_flag, 1, __ATOMIC_SEQ_CST); }
uint64_t ecat_pd_cpu1_ticks(void) { return s_fake ? s_now : real_ns(); }
void ecat_pd_cpu1_ack_notify(void) { __atomic_store_n(&s_flag, 0, __ATOMIC_SEQ_CST); }
void app_log(const char *fmt, ...)
{
   va_list ap;
   if (!s_verbose)
   {
      return;
   }
   printf("  [log] ");
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   printf("\n");
}

/* ---- helpers ------------------------------------------------------------ */
static void name16(volatile uint32_t *w, const char *s)
{
   unsigned k;
   for (k = 0; k < ECAT_PD_NAME_WORDS; k++)
   {
      w[k] = 0;
   }
   for (k = 0; (k < 16U) && (s[k] != '\0'); k++)
   {
      w[k / 4] |= (uint32_t)(uint8_t)s[k] << (8 * (k % 4));
   }
}

static ecat_pd_slave_t s_tab[3];
static uint8_t s_io[64]; /* [0..15] outputs, [32..] inputs */
#define OUTP (&s_io[0])
#define INP  (&s_io[32])
#define OB   6U
#define IB   7U

static void make_tab(void)
{
   memset(s_tab, 0, sizeof(s_tab));
   s_tab[0].out_off = ECAT_PD_NO_OFFSET;
   s_tab[0].in_off = ECAT_PD_NO_OFFSET;
   s_tab[0].vendor = 0x59D;
   s_tab[0].product = 0x10003201;
   s_tab[0].revision = 1;
   s_tab[0].addr = 0x1001;
   name16(s_tab[0].name, "F28P65");
   s_tab[1].out_off = 0;
   s_tab[1].out_bits = 32;
   s_tab[1].in_off = 0;
   s_tab[1].in_bits = 32;
   s_tab[1].state = 8;
   s_tab[1].vendor = 0x59D;
   s_tab[1].product = 0x10003201;
   s_tab[1].revision = 0x100;
   s_tab[1].addr = 0x1002;
   name16(s_tab[1].name, "C2K_ESC_TEST");
   s_tab[2].out_off = 4;
   s_tab[2].out_bits = 16;
   s_tab[2].in_off = 4;
   s_tab[2].in_bits = 24;
   s_tab[2].bitpos = 0;
   s_tab[2].addr = 0x1003;
   name16(s_tab[2].name, "LONGNAME_ABCDEFGHIJ");
}

static int cm_out(void) /* one CM "before send": returns pd_cm_outputs() */
{
   int r;

   s_now += 1000000ULL; /* 1 ms per cycle */
   r = pd_cm_outputs(OUTP, OB);
   pd_cm_mark_send();   /* the send follows (same fake time) */
   return r;
}
static uint32_t s_cycle;
static void cm_in(uint8_t base)
{
   unsigned k;
   for (k = 0; k < IB; k++)
   {
      INP[k] = (uint8_t)(base + k);
   }
   s_cycle++;
   pd_cm_inputs(INP, IB, s_cycle, 3, ECAT_PD_IF_VALID, (int64_t)s_cycle * 1000000LL);
}

/* CPU1 tick: begin, write the given pattern, end */
static void c1_tick(uint16_t a, uint16_t b, int enable)
{
   (void)ecat_pd_cpu1_begin();
   ecat_pd_cpu1_out_u16(0, a);
   ecat_pd_cpu1_out_u16(2, b);
   if (enable)
   {
      ecat_pd_cpu1_enable_outputs(1);
   }
   (void)ecat_pd_cpu1_end();
}

static int out_is(uint16_t a, uint16_t b)
{
   return (OUTP[0] == (a & 0xFF)) && (OUTP[1] == (a >> 8)) && (OUTP[2] == (b & 0xFF)) && (OUTP[3] == (b >> 8));
}

/* ======================================================================== */
static void part1(void)
{
   const ecat_pd_layout_t *lay;
   const ecat_pd_in_info_t *in;
   uint32_t gen1, gen2, s, q;
   int r, k;

   printf("part 1: functional\n");
   CHECK(ECAT_PD_SEQ_NEXT(0UL) == 1UL && ECAT_PD_SEQ_NEXT(5UL) == 6UL && ECAT_PD_SEQ_NEXT(0xFFFFFFFFUL) == 1UL,
         "ECAT_PD_SEQ_NEXT");
   CHECK(sizeof(ecat_pd_cm_t) == 1424 && sizeof(ecat_pd_c1_t) == 928, "block sizes %zu %zu", sizeof(ecat_pd_cm_t),
         sizeof(ecat_pd_c1_t));
   memset((void *)&ecat_pd_cm, 0xA5, sizeof(ecat_pd_cm)); /* NOINIT garbage */
   memset((void *)&ecat_pd_c1, 0x5A, sizeof(ecat_pd_c1));
   memset(s_io, 0xEE, sizeof(s_io));

   /* -- nothing yet ---------------------------------------------------- */
   pd_cm_init();
   ecat_pd_cpu1_init(1000000U);
   CHECK(ecat_pd_c1.magic == ECAT_PD_C1_MAGIC && ecat_pd_c1.ctrl == 0 && ecat_pd_c1.out_seq == 0, "cpu1 attach");
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NONE && ecat_pd_cpu1_layout() == NULL, "no layout before the CM");
   CHECK(ecat_pd_cpu1_end() == 0 && g_pd_cpu1.not_published == 1, "no publish without layout");
   CHECK(cm_out() == 0 && OUTP[0] == 0xEE, "CM without layout: app owns, IOmap untouched");

   /* -- layout ----------------------------------------------------------- */
   make_tab();
   CHECK(pd_cm_layout(s_tab, 3, 3, OB, IB, 1000000U, 3) == 1, "layout");
   gen1 = ecat_pd_cm.layout_gen;
   CHECK(gen1 != 0 && (gen1 & 1U) && ecat_pd_cm.state == ECAT_PD_ST_LAYOUT, "layout gen 0x%x state %u", gen1,
         ecat_pd_cm.state);
   CHECK(ecat_pd_cm.slave[3].out_off == ECAT_PD_NO_OFFSET && ecat_pd_cm.slave[7].in_bits == 0, "unused entries");
   r = ecat_pd_cpu1_begin();
   lay = ecat_pd_cpu1_layout();
   CHECK(r == ECAT_PD_RD_SAME && lay != NULL, "layout accepted, no image yet (r %d)", r);
   if (lay == NULL)
   {
      return;
   }
   CHECK(lay->gen == gen1 && lay->slavecount == 3 && lay->nslaves == 3 && lay->obytes == OB && lay->ibytes == IB &&
             lay->cycle_ns == 1000000U && lay->expected_wkc == 3 && lay->ticks_per_us == 1000,
         "layout fields");
   CHECK(lay->slave[1].out_bits == 32 && lay->slave[2].out_off == 4 && lay->slave[2].in_bits == 24 &&
             lay->slave[0].out_off == ECAT_PD_NO_OFFSET && lay->slave[1].revision == 0x100,
         "slave table");
   CHECK(ecat_pd_c1.layout_ack == gen1 && g_pd_cpu1.layouts == 1, "layout_ack");
   CHECK(ecat_pd_cpu1_find_slave("C2K_ESC_TEST", 32, 32) == 2, "find by name");
   CHECK(ecat_pd_cpu1_find_slave("C2K_ESC_TEST", 16, 32) == 0, "find: bits must match");
   CHECK(ecat_pd_cpu1_find_slave("LONGNAME_ABCDEFG", 16, 24) == 3, "find: 16-char prefix");
   CHECK(ecat_pd_cpu1_find_slave("LONGNAME_ABCDEFGH", 16, 24) == 0, "find: prefix longer than 16 chars");
   CHECK(ecat_pd_cpu1_find_slave("", 16, 24) == 3, "find: empty prefix");

   /* -- inputs, CPU1 not driving ---------------------------------------- */
   CHECK(cm_out() == 0 && g_pd.owner == ECAT_PD_OWN_APP && OUTP[0] == 0xEE, "CPU1 attached, outputs off: app");
   cm_in(0x10);
   CHECK(ecat_pd_cm.in_seq == 1 && ecat_pd_cm.state == ECAT_PD_ST_CYCLIC && s_flag == 1, "first input image");
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NEW, "cpu1 reads it");
   in = ecat_pd_cpu1_in_info();
   CHECK(in->seq == 1 && in->cycle == 1 && in->wkc == 3 && in->flags == ECAT_PD_IF_VALID && in->out_seq == 0 &&
             in->dc_time == 1000000LL && in->missed == 0,
         "input header");
   CHECK(s_flag == 0, "IPC flag acknowledged by the read");
   CHECK(ecat_pd_cpu1_in_valid() == 1, "valid");
   for (k = 0; k < (int)IB; k++)
   {
      CHECK(ecat_pd_cpu1_in_u8((uint32_t)k) == (uint16_t)(0x10 + k), "in_u8(%d)", k);
   }
   CHECK(ecat_pd_cpu1_in_u16(0) == 0x1110 && ecat_pd_cpu1_in_u16(1) == 0x1211 && ecat_pd_cpu1_in_u16(5) == 0x1615,
         "in_u16 aligned / unaligned");
   CHECK(ecat_pd_cpu1_in_u32(3) == 0x16151413UL && ecat_pd_cpu1_in_u32(0) == 0x13121110UL, "in_u32");
   CHECK(ecat_pd_cpu1_in_bit(8 * 2 + 4) == 1 && ecat_pd_cpu1_in_bit(8 * 2 + 0) == 0, "in_bit");
   s = g_pd_cpu1.bad_offset;
   CHECK(ecat_pd_cpu1_in_u16(6) == 0 && ecat_pd_cpu1_in_u32(4) == 0 && ecat_pd_cpu1_in_u8(7) == 0 &&
             g_pd_cpu1.bad_offset == s + 3,
         "accesses beyond the input image");
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_SAME, "same image again");
   s_now += 1234000ULL;
   CHECK(ecat_pd_cpu1_in_age_us() == 1234, "input age %u us", ecat_pd_cpu1_in_age_us());

   /* -- CPU1 takes the outputs -------------------------------------------- */
   (void)ecat_pd_cpu1_begin();
   ecat_pd_cpu1_out_u16(0, 0x1234);
   ecat_pd_cpu1_out_u16(2, 0xABCD);
   ecat_pd_cpu1_out_u8(4, 0x5A);
   ecat_pd_cpu1_out_bit(8 * 5 + 3, 1);
   s = g_pd_cpu1.bad_offset;
   ecat_pd_cpu1_out_u16(5, 0xFFFF); /* 5 + 2 > 6 */
   CHECK(g_pd_cpu1.bad_offset == s + 1 && ecat_pd_cpu1_out_get_u16(4) == 0x085A, "out bounds / read back");
   ecat_pd_cpu1_enable_outputs(1);
   CHECK(ecat_pd_cpu1_end() == 1, "publish");
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_CPU1 && g_pd.takeovers == 1, "CPU1 owns the outputs");
   CHECK(OUTP[0] == 0x34 && OUTP[1] == 0x12 && OUTP[2] == 0xCD && OUTP[3] == 0xAB && OUTP[4] == 0x5A &&
             OUTP[5] == 0x08 && OUTP[6] == 0xEE,
         "IOmap = CPU1 image, nothing beyond obytes");
   CHECK(g_pd.out_new == 1 && g_pd.out_seq_used == ecat_pd_cpu1_out_seq(), "out_new, out_seq_used");
   cm_in(0x20);
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NEW, "read");
   in = ecat_pd_cpu1_in_info();
   CHECK((in->flags & ECAT_PD_IF_OUT_CPU1) && in->out_seq == ecat_pd_cpu1_out_seq(), "input names the image sent");
   CHECK(g_pd.out_age_n == 1 && g_pd.out_age_max == 1000000U, "output age = 1 ms (%u)", g_pd.out_age_max);

   /* reuse and skip; SOEM copies every returned LRW segment back over the
    * output image: an old reply would leave other output bytes there */
   OUTP[0] = 0x11;
   OUTP[2] = 0x22;
   CHECK(cm_out() == 1 && g_pd.out_reused == 1 && out_is(0x1234, 0xABCD),
         "no new image: reused, IOmap rewritten from the CM's copy");
   c1_tick(1, 1, 1);
   c1_tick(2, 2, 1);
   c1_tick(3, 3, 1);
   CHECK(cm_out() == 1 && g_pd.out_skipped == 2 && out_is(3, 3), "3 images in one cycle: 2 skipped, newest sent");

   /* -- timeout, policy APP (default) --------------------------------------- */
   CHECK(g_pd.policy == APP_PD_LOSS_APP, "default policy app");
   s_now += 9000000ULL; /* last new image at T; cm_out adds 1 ms -> T + 10 ms */
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_CPU1, "age exactly 10 ms: still CPU1");
   s_now += 1ULL;
   CHECK(pd_cm_outputs(OUTP, OB) == 0 && g_pd.owner == ECAT_PD_OWN_APP && g_pd.losses == 1, "10 ms + 1 ns: lost");
   CHECK(OUTP[0] == 0 && OUTP[3] == 0 && OUTP[5] == 0 && OUTP[6] == 0xEE, "policy app: outputs zeroed once");
   OUTP[0] = 0x77; /* the application's own pattern */
   CHECK(cm_out() == 0 && OUTP[0] == 0x77, "app writes stay");
   c1_tick(0x4444, 0x5555, 1);
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_CPU1 && g_pd.takeovers == 2 && out_is(0x4444, 0x5555),
         "CPU1 takes over again");

   /* -- policy ZERO --------------------------------------------------------- */
   g_pd.policy = APP_PD_LOSS_ZERO;
   s_now += 11000000ULL;
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_ZERO && OUTP[0] == 0 && OUTP[1] == 0, "policy zero");
   OUTP[0] = 0x99; /* e.g. an old reply copied back by SOEM */
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_ZERO && OUTP[0] == 0, "zero stays, re-zeroed every cycle");

   /* -- policy HOLD + detach / disable -------------------------------------- */
   c1_tick(0x6666, 0x7777, 1);
   CHECK(cm_out() == 1 && out_is(0x6666, 0x7777), "CPU1 again");
   g_pd.policy = APP_PD_LOSS_HOLD;
   s_now += 11000000ULL;
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_HOLD && out_is(0x6666, 0x7777), "policy hold keeps the image");
   OUTP[1] = 0x00;
   OUTP[3] = 0x00;
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_HOLD && out_is(0x6666, 0x7777),
         "hold: IOmap rewritten from the CM's copy");
   cm_in(0x30);
   (void)ecat_pd_cpu1_begin();
   in = ecat_pd_cpu1_in_info();
   CHECK(!(in->flags & ECAT_PD_IF_OUT_CPU1) && in->out_seq == ecat_pd_cpu1_out_seq(),
         "hold: frame carries CPU1's last image but no OUT_CPU1 flag");
   c1_tick(0x1111, 0x2222, 1);
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_CPU1, "CPU1 again");
   ecat_pd_cpu1_detach();
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_HOLD && g_pd.c1_attached == 0 && out_is(0x1111, 0x2222),
         "detach: lost immediately (hold)");
   ecat_pd_cpu1_init(1000000U);
   c1_tick(0x0A0A, 0x0B0B, 1); /* begin accepts the layout again */
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_CPU1 && out_is(0x0A0A, 0x0B0B), "re-attached");
   ecat_pd_cpu1_enable_outputs(0);
   c1_tick(0x0C0C, 0x0D0D, 0);
   CHECK(cm_out() == 1 && g_pd.owner == ECAT_PD_OWN_HOLD && out_is(0x0A0A, 0x0B0B), "outputs disabled: hold");
   g_pd.policy = APP_PD_LOSS_APP;
   ecat_pd_cpu1_enable_outputs(1);

   /* -- torn copies, CM side ------------------------------------------------ */
   c1_tick(0x1357, 0x2468, 1);
   s = ecat_pd_c1.out_seq;
   ecat_pd_c1.out[s % 3].seq_begin = s + 3; /* writer started reusing the buffer */
   q = g_pd.out_retries;
   /* re-enabled, but its first image is torn: CPU1 is not owner yet
    * (policy app: zeros), the torn image is never used */
   CHECK(cm_out() == 0 && g_pd.out_torn == 1 && g_pd.out_retries == q + APP_PD_READ_TRIES &&
             g_pd.owner == ECAT_PD_OWN_APP && OUTP[0] == 0 && OUTP[2] == 0,
         "CM: torn copy never used (torn %u owner %u)", g_pd.out_torn, g_pd.owner);
   ecat_pd_c1.out[s % 3].seq_begin = s;
   CHECK(cm_out() == 1 && out_is(0x1357, 0x2468), "CM: same image accepted once consistent");
   ecat_pd_c1.out_seq = s + 1; /* top-level ahead of its buffer */
   CHECK(cm_out() == 1 && g_pd.out_torn == 2 && out_is(0x1357, 0x2468), "CM: buffer not yet complete");
   ecat_pd_c1.out_seq = s;

   /* -- torn copies, CPU1 side ------------------------------------------- */
   (void)cm_out();
   cm_in(0x40);
   q = ecat_pd_cm.in_seq;
   ecat_pd_cm.in[q % 3].seq_begin = q + 3;
   s = g_pd_cpu1.retries;
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_BUSY && g_pd_cpu1.rd_busy == 1 &&
             g_pd_cpu1.retries == s + ECAT_PD_CPU1_TRIES && ecat_pd_cpu1_in_u8(0) == 0x30,
         "CPU1: torn copy never used, old copy kept");
   ecat_pd_cm.in[q % 3].seq_begin = q;
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NEW && ecat_pd_cpu1_in_u8(0) == 0x40, "CPU1: consistent again");
   /* two images missed */
   (void)cm_out();
   cm_in(0x50);
   (void)cm_out();
   cm_in(0x60);
   (void)cm_out();
   cm_in(0x70);
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NEW && ecat_pd_cpu1_in_info()->missed == 2 &&
             ecat_pd_cpu1_in_u8(0) == 0x70,
         "CPU1: newest image, 2 missed");
   CHECK(g_pd.c1_lag_max >= 3, "CM saw CPU1 behind by %u", g_pd.c1_lag_max);

   /* -- layout change ------------------------------------------------------- */
   CHECK(pd_cm_layout(s_tab, 3, 3, OB, IB, 1000000U, 3) == 1, "relayout");
   gen2 = ecat_pd_cm.layout_gen;
   CHECK(gen2 != gen1 && gen2 != 0, "new gen");
   ecat_pd_cpu1_out_u16(0, 0x7E7E);
   (void)ecat_pd_cpu1_end(); /* still built for gen1 */
   q = g_pd.out_layout_mismatch;
   r = cm_out();
   CHECK(r == 0 && g_pd.out_layout_mismatch == q + 1 && g_pd.owner == ECAT_PD_OWN_APP,
         "image for the old layout ignored (r %d, mismatches %u -> %u, owner %u)", r, q,
         (unsigned)g_pd.out_layout_mismatch, (unsigned)g_pd.owner);
   c1_tick(0x2A2A, 0x3B3B, 1);
   CHECK(ecat_pd_cpu1_layout()->gen == gen2 && cm_out() == 1 && out_is(0x2A2A, 0x3B3B), "after begin(): accepted");

   /* -- CM restart while CPU1 keeps running with the old layout ------------ */
   pd_cm_init();
   CHECK(pd_cm_layout(s_tab, 3, 3, OB, IB, 1000000U, 3) == 1, "layout after restart");
   CHECK(ecat_pd_cm.layout_gen != gen2, "restart: new gen");
   memset(OUTP, 0xEE, 16);
   q = g_pd.c1_stale;
   CHECK(cm_out() == 0 && OUTP[0] == 0xEE && g_pd.c1_attached == 0 && g_pd.c1_stale == q + 1,
         "old CPU1 block (magic, outputs on, heartbeat / out_seq not moving) not attached, image not taken");
   ecat_pd_cpu1_out_u16(0, 0x6E6E);
   q = g_pd.out_layout_mismatch;
   (void)ecat_pd_cpu1_end(); /* CPU1 that has not seen the new layout yet */
   CHECK(cm_out() == 0 && OUTP[0] == 0xEE && g_pd.out_layout_mismatch == q + 1, "stale-layout image not taken");
   pd_cm_init();
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NONE && ecat_pd_cpu1_layout() == NULL, "CM restarted: layout dropped");

   /* -- image too big --------------------------------------------------- */
   CHECK(pd_cm_layout(s_tab, 3, 3, 300, IB, 1000000U, 3) == 0 && ecat_pd_cm.state == ECAT_PD_ST_TOO_BIG,
         "300-byte image refused");
   s = ecat_pd_cm.in_seq;
   CHECK(cm_out() == 0 && OUTP[0] == 0xEE, "too big: CM owns");
   cm_in(0x80);
   CHECK(ecat_pd_cm.in_seq == s, "too big: no input images");
   q = g_pd_cpu1.layout_drops;
   CHECK(ecat_pd_cpu1_begin() == ECAT_PD_RD_NONE && ecat_pd_cpu1_layout() == NULL &&
             (g_pd_cpu1.layout_drops == q || g_pd_cpu1.layout_drops == q + 1),
         "too big: CPU1 has no layout");

   /* -- one-second window / log ------------------------------------------- */
   pd_cm_second();
   pd_cm_log();
   printf("  %d checks, %d failed\n", s_checks, s_fails);
}

/* ======================================================================== */
/* part 2: two threads                                                       */
/* ======================================================================== */
#define SB 256U
static volatile int s_stop;
static uint64_t s_cm_cycles, s_cm_checked, s_cm_bad, s_c1_ticks, s_c1_new, s_c1_bad;

static uint32_t mix(uint32_t t, uint32_t i)
{
   return (t * 0x9E3779B1UL) ^ (i * 0x85EBCA77UL) ^ (i << 24);
}
static uint32_t get32(const uint8_t *p)
{
   return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void *cm_thread(void *arg)
{
   static uint8_t out[SB], in[SB];
   uint32_t cycle = 0, i, t, w;
   (void)arg;
   while (!s_stop)
   {
      if (pd_cm_outputs(out, SB) && (g_pd.owner == ECAT_PD_OWN_CPU1))
      {
         /* whatever image is in the IOmap: all its words from one write */
         t = get32(out);
         for (i = 1; i < SB / 4; i++)
         {
            if (get32(&out[4 * i]) != mix(t, i))
            {
               s_cm_bad++;
               break;
            }
         }
         s_cm_checked++;
      }
      cycle++;
      for (i = 0; i < SB / 4; i++)
      {
         w = (i == 0) ? cycle : mix(cycle + 0x5555U, i);
         in[4 * i] = (uint8_t)w;
         in[4 * i + 1] = (uint8_t)(w >> 8);
         in[4 * i + 2] = (uint8_t)(w >> 16);
         in[4 * i + 3] = (uint8_t)(w >> 24);
      }
      pd_cm_inputs(in, SB, cycle, 1, ECAT_PD_IF_VALID, 0);
      s_cm_cycles++;
   }
   return NULL;
}

static void *c1_thread(void *arg)
{
   uint32_t tick = 0, i, c;
   int r;
   (void)arg;
   while (!s_stop)
   {
      r = ecat_pd_cpu1_begin();
      if (r == ECAT_PD_RD_NEW)
      {
         c = ecat_pd_cpu1_in_info()->cycle;
         if (ecat_pd_cpu1_in_u32(0) != c)
         {
            s_c1_bad++;
         }
         else
         {
            for (i = 1; i < SB / 4; i++)
            {
               if (ecat_pd_cpu1_in_u32(4 * i) != mix(c + 0x5555U, i))
               {
                  s_c1_bad++;
                  break;
               }
            }
         }
         s_c1_new++;
      }
      tick++;
      ecat_pd_cpu1_out_u32(0, tick);
      for (i = 1; i < SB / 4; i++)
      {
         ecat_pd_cpu1_out_u32(4 * i, mix(tick, i));
      }
      ecat_pd_cpu1_enable_outputs(1);
      (void)ecat_pd_cpu1_end();
      s_c1_ticks++;
   }
   return NULL;
}

static void part2(int seconds)
{
   ecat_pd_slave_t tab[1];
   pthread_t a, b;
   struct timespec d = {0, 0};

   printf("part 2: stress, two threads, %d s, %u-byte images both ways\n", seconds, SB);
   s_fake = 0;
   memset(tab, 0, sizeof(tab));
   tab[0].out_bits = SB * 8;
   tab[0].in_bits = SB * 8;
   pd_cm_init();
   CHECK(pd_cm_layout(tab, 1, 1, SB, SB, 1000000U, 3) == 1, "stress layout");
   ecat_pd_cpu1_init(0);
   CHECK(ecat_pd_cpu1_layout_update() == 1, "stress layout accepted");
   g_pd.timeout_us = 1000000U; /* no timeouts from scheduling */
   (void)pd_cm_layout(tab, 1, 1, SB, SB, 1000000U, 3);
   (void)ecat_pd_cpu1_layout_update();
   pthread_create(&a, NULL, cm_thread, NULL);
   pthread_create(&b, NULL, c1_thread, NULL);
   d.tv_sec = seconds;
   nanosleep(&d, NULL);
   s_stop = 1;
   pthread_join(a, NULL);
   pthread_join(b, NULL);
   printf("  CM : %llu cycles, %llu CPU1-owned IOmaps checked, %llu inconsistent; out new %u skipped %u "
          "retries %u torn %u layout-mismatch %u\n",
          (unsigned long long)s_cm_cycles, (unsigned long long)s_cm_checked, (unsigned long long)s_cm_bad,
          (unsigned)g_pd.out_new, (unsigned)g_pd.out_skipped, (unsigned)g_pd.out_retries, (unsigned)g_pd.out_torn,
          (unsigned)g_pd.out_layout_mismatch);
   printf("  CPU1: %llu ticks, %llu new input images checked, %llu inconsistent; same %u busy %u retries %u "
          "missed %u\n",
          (unsigned long long)s_c1_ticks, (unsigned long long)s_c1_new, (unsigned long long)s_c1_bad,
          (unsigned)g_pd_cpu1.rd_same, (unsigned)g_pd_cpu1.rd_busy, (unsigned)g_pd_cpu1.retries,
          (unsigned)g_pd_cpu1.missed);
   CHECK(s_cm_bad == 0 && s_c1_bad == 0, "no inconsistent image delivered (CM %llu, CPU1 %llu)",
         (unsigned long long)s_cm_bad, (unsigned long long)s_c1_bad);
   CHECK(s_cm_checked > 1000 && s_c1_new > 1000, "both sides exchanged images");
   CHECK(g_pd.out_layout_mismatch == 0, "no layout mismatch");
   printf("  races detected and retried: CM %u, CPU1 %u (expected > 0: the writers lap the readers)\n",
          (unsigned)g_pd.out_retries, (unsigned)g_pd_cpu1.retries);
}

int main(int argc, char *argv[])
{
   int sec = (argc > 1) ? atoi(argv[1]) : 5;

   s_verbose = (getenv("TEST_PD_VERBOSE") != NULL);
   setvbuf(stdout, NULL, _IOLBF, 0);
   part1();
   if (sec > 0)
   {
      part2(sec);
   }
   printf("test_pd: %d checks, %d failure(s)\n", s_checks, s_fails);
   return (s_fails == 0) ? 0 : 1;
}
