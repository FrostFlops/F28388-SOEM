/*
 * ecat_app.c -- platform-independent SOEM v2 application: slave list, then
 * (unless CM_SLAVEINFO_ONLY) SAFE-OP -> OP and a cyclic process-data loop
 * with a polled deadline. Optional: identity check (APP_ID_*), process-data
 * echo check (APP_ECHO_*), distributed clocks (APP_DC). See ecat_app.h.
 *
 * APP_ISR=1 (phase B): after OP the process-data exchange runs in a timer
 * interrupt (ecat_app_isr(), platform hooks app_isr_*), the rest in the main
 * loop (cyclic_isr()); the polled loop is then not compiled.
 *
 * Uses only the public SOEM API; SOEM is GPLv3 / commercial dual licensed
 * (rt-labs), so this application, linked with it, is covered by the same
 * terms when distributed.
 */
#include <string.h>
#include "soem/soem.h"
#include "ecat_app.h"
#if APP_PD
#include "ecat_pd_cm.h"
#endif

#define APP_MAGIC 0x4D454F53UL /* "SOEM" */

#if ((APP_ECHO_OUT_WORD + 1) * 16 > APP_ECHO_OBITS) || ((APP_ECHO_IN_CNT_WORD + 1) * 16 > APP_ECHO_IBITS) || \
    ((APP_ECHO_IN_ECHO_WORD + 1) * 16 > APP_ECHO_IBITS) || ((APP_ECHO_OUT_INV_WORD + 1) * 16 > APP_ECHO_OBITS)
#error "APP_ECHO_*_WORD outside APP_ECHO_OBITS / APP_ECHO_IBITS"
#endif
#if (APP_ECHO_MAX_LAG < 1) || (APP_ECHO_MAX_LAG > 1000)
#error "APP_ECHO_MAX_LAG must be 1..1000"
#endif
#if APP_DC && CM_SLAVEINFO_ONLY
#error "APP_DC needs the cyclic part (CM_SLAVEINFO_ONLY=0)"
#endif
#if (APP_ID_POLICY < APP_ID_OFF) || (APP_ID_POLICY > APP_ID_REFUSE)
#error "APP_ID_POLICY must be 0, 1 or 2"
#endif
#if APP_PD && CM_SLAVEINFO_ONLY
#error "APP_PD needs the cyclic part (CM_SLAVEINFO_ONLY=0)"
#endif
#if APP_ISR && CM_SLAVEINFO_ONLY
#error "APP_ISR needs the cyclic part (CM_SLAVEINFO_ONLY=0)"
#endif
#if APP_ISR && (APP_ISR_TBINS < 2U)
#error "APP_ISR_TBINS"
#endif

volatile app_ecat_t g_ecat;

/* The SOEM context depends on ec_options.h (~32 KB with the cm8 options):
 * static, never on the stack. */
static ecx_contextt s_ctx;
static uint8 s_iomap[APP_IOMAP_SIZE];

/* (a) expected slaves, position n-1 = SOEM slave n */
static const app_id_t s_id_table[] = {APP_ID_TABLE};
#define APP_ID_TABLE_N ((int)(sizeof(s_id_table) / sizeof(s_id_table[0])))

/* (b) echo check */
static uint32_t s_echo_n;           /* used entries of g_ecat.echo[]          */

#if !CM_SLAVEINFO_ONLY
static uint32_t s_echo_written;     /* cycles with the pattern written since
                                       the check was (re)enabled             */
static uint64_t s_period;           /* process-data period (ns), fixed before
                                       the DC set-up and the cyclic loop     */
#endif

/* ---------------------------------------------------------------------- */
static void set_state(uint32_t st)
{
   g_ecat.state = st;
}

static void fail(int32_t err, uint32_t st)
{
   g_ecat.last_error = err;
   set_state(st);
}

static const char *state_name(uint16 st)
{
   switch (st & 0x0FU)
   {
   case EC_STATE_INIT:        return "INIT";
   case EC_STATE_PRE_OP:      return "PRE-OP";
   case EC_STATE_BOOT:        return "BOOT";
   case EC_STATE_SAFE_OP:     return "SAFE-OP";
   case EC_STATE_OPERATIONAL: return "OP";
   default:                   return "NONE";
   }
}

#if !CM_SLAVEINFO_ONLY
static uint64_t now_ns(void)
{
   ec_timet t;

   osal_get_monotonic_time(&t);
   return ((uint64_t)t.tv_sec * 1000000000ULL) + (uint64_t)t.tv_nsec;
}
#endif

/* small formatter for the log lines built from pieces (no snprintf: the
 * CM log has its own mini printf, and this file is platform independent) */
static size_t put_str(char *b, size_t pos, size_t size, const char *s)
{
   while ((*s != '\0') && ((pos + 1U) < size))
   {
      b[pos++] = *s++;
   }
   b[pos] = '\0';
   return pos;
}

#if !CM_SLAVEINFO_ONLY
static size_t put_u(char *b, size_t pos, size_t size, uint32_t v)
{
   char t[10];
   size_t n = 0U;

   do
   {
      t[n++] = (char)('0' + (char)(v % 10U));
      v /= 10U;
   } while ((v != 0U) && (n < sizeof(t)));
   while ((n > 0U) && ((pos + 1U) < size))
   {
      b[pos++] = t[--n];
   }
   b[pos] = '\0';
   return pos;
}
#endif

/* drain SOEM's error list into the log (strings end with '\n') */
static void log_errors(void)
{
   char line[128];
   size_t n;
   int guard = EC_MAXELIST + 1;

   while (s_ctx.ecaterror && (guard-- > 0))
   {
      const char *s = ecx_elist2string(&s_ctx);
      n = strlen(s);
      if (n >= sizeof(line))
      {
         n = sizeof(line) - 1U;
      }
      memcpy(line, s, n);
      while ((n > 0U) && ((line[n - 1U] == '\n') || (line[n - 1U] == '\r')))
      {
         n--;
      }
      line[n] = '\0';
      if (n > 0U)
      {
         app_log("soem error: %s", line);
      }
   }
}

static void copy_slave(int i)
{
   const ec_slavet *s = &s_ctx.slavelist[i];
   volatile app_slave_t *d;
   size_t k;

   if ((i < 1) || (i > (int)APP_MAX_SLAVES))
   {
      return;
   }
   d = &g_ecat.slave[i];
   for (k = 0U; (k + 1U) < APP_NAME_LEN && s->name[k] != '\0'; k++)
   {
      d->name[k] = s->name[k];
   }
   d->name[k] = '\0';
   d->man = s->eep_man;
   d->id = s->eep_id;
   d->rev = s->eep_rev;
   d->state = s->state;
   d->alstatuscode = s->ALstatuscode;
   d->obits = s->Obits;
   d->ibits = s->Ibits;
   d->configadr = s->configadr;
   d->mbx_proto = s->mbx_proto;
   d->mbx_l = s->mbx_l;
   d->mbx_rl = s->mbx_rl;
   d->pdelay_ns = s->pdelay;
   d->hasdc = s->hasdc;
   d->activeports = s->activeports;
   d->islost = s->islost;
}

static void list_slaves(void)
{
   int i;

   app_log("%d slave(s), expected WKC %d, IOmap %u bytes (O %u, I %u, %u segment(s))",
           s_ctx.slavecount, (int)g_ecat.expected_wkc, (unsigned)g_ecat.iomap_size,
           (unsigned)g_ecat.obytes, (unsigned)g_ecat.ibytes, (unsigned)g_ecat.nsegments);
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      const ec_slavet *s = &s_ctx.slavelist[i];

      copy_slave(i);
      app_log("slave %d: \"%s\" man 0x%08x id 0x%08x rev 0x%08x", i, s->name,
              (unsigned)s->eep_man, (unsigned)s->eep_id, (unsigned)s->eep_rev);
      app_log("  state %s (0x%02x) AL status 0x%04x %s", state_name(s->state),
              (unsigned)s->state, (unsigned)s->ALstatuscode,
              ec_ALstatuscode2string(s->ALstatuscode));
      app_log("  out %u bits, in %u bits, DC %s, delay %d ns, addr 0x%04x, ports %u.%u.%u.%u",
              (unsigned)s->Obits, (unsigned)s->Ibits, s->hasdc ? "yes" : "no",
              (int)s->pdelay, (unsigned)s->configadr,
              (unsigned)((s->activeports & 0x01U) != 0U), (unsigned)((s->activeports & 0x02U) != 0U),
              (unsigned)((s->activeports & 0x04U) != 0U), (unsigned)((s->activeports & 0x08U) != 0U));
      app_log("  mailbox proto 0x%02x wr %u rd %u", (unsigned)s->mbx_proto,
              (unsigned)s->mbx_l, (unsigned)s->mbx_rl);
      app_log_flush(300U);
   }
}

/* ---------------------------------------------------------------------- */
/* (a) expected slave count and identity                                   */
/* ---------------------------------------------------------------------- */
static const char *id_name(const char *n)
{
   return (n != NULL) ? n : "";
}

static void id_log_expected(int pos, const app_id_t *e, const char *what)
{
   app_log("identity: slave %d %s; expected man 0x%08x id 0x%08x rev 0x%08x name \"%s\" "
           "(0xffffffff / \"\" = any)",
           pos, what, (unsigned)e->man, (unsigned)e->id, (unsigned)e->rev, id_name(e->name));
}

/* Compare the slaves found by ecx_config_init() with APP_ID_TABLE /
 * APP_ID_COUNT. Sets g_ecat.id_* and slave[n].idres, logs every problem.
 * Returns 1 when everything matched (or the check is off). */
static int id_check(void)
{
   int i, n = s_ctx.slavecount, expected;
   uint32_t bad = 0U;
   char what[48];
   size_t p;

   expected = (APP_ID_COUNT < 0) ? APP_ID_TABLE_N : (int)APP_ID_COUNT;
   g_ecat.id_policy = APP_ID_POLICY;
   g_ecat.id_table_size = (uint32_t)APP_ID_TABLE_N;
   g_ecat.id_expected = expected;
   g_ecat.id_count_ok = 1U;
   if (g_ecat.id_policy == APP_ID_OFF)
   {
      /* runtime test (g_ecat is volatile): no dead code in any variant */
      return 1;
   }

   if ((expected > 0) && (n != expected))
   {
      g_ecat.id_count_ok = 0U;
      bad++;
      app_log("identity: %d slave(s) found, %d expected", n, expected);
   }
   for (i = 1; i <= n; i++)
   {
      const ec_slavet *s = &s_ctx.slavelist[i];
      uint32_t res = 0U;

      if (i <= APP_ID_TABLE_N)
      {
         const app_id_t *e = &s_id_table[i - 1];

         res = APP_IDR_CHECKED;
         if ((e->man != APP_ID_ANY) && (e->man != s->eep_man))
         {
            res |= APP_IDR_MAN;
         }
         if ((e->id != APP_ID_ANY) && (e->id != s->eep_id))
         {
            res |= APP_IDR_ID;
         }
         if ((e->rev != APP_ID_ANY) && (e->rev != s->eep_rev))
         {
            res |= APP_IDR_REV;
         }
         if ((e->name != NULL) && (e->name[0] != '\0') && (strncmp(e->name, s->name, EC_MAXNAME) != 0))
         {
            res |= APP_IDR_NAME;
         }
      }
      if ((expected > 0) && (i > expected))
      {
         res |= APP_IDR_EXTRA;
      }
      if (i <= (int)APP_MAX_SLAVES)
      {
         g_ecat.slave[i].idres = (uint8_t)res;
      }
      if ((res & APP_IDR_BAD) != 0U)
      {
         g_ecat.id_mismatches++;
         if (i < 32)
         {
            g_ecat.id_mismatch_mask |= (1UL << i);
         }
         p = put_str(what, 0U, sizeof(what), "MISMATCH");
         p = put_str(what, p, sizeof(what), ((res & APP_IDR_MAN) != 0U) ? " man" : "");
         p = put_str(what, p, sizeof(what), ((res & APP_IDR_ID) != 0U) ? " id" : "");
         p = put_str(what, p, sizeof(what), ((res & APP_IDR_REV) != 0U) ? " rev" : "");
         p = put_str(what, p, sizeof(what), ((res & APP_IDR_NAME) != 0U) ? " name" : "");
         (void)put_str(what, p, sizeof(what), ((res & APP_IDR_EXTRA) != 0U) ? " extra" : "");
         app_log("identity: slave %d %s: found man 0x%08x id 0x%08x rev 0x%08x name \"%s\"", i,
                 what, (unsigned)s->eep_man, (unsigned)s->eep_id, (unsigned)s->eep_rev, s->name);
         if ((res & APP_IDR_CHECKED) != 0U)
         {
            id_log_expected(i, &s_id_table[i - 1], "differs");
         }
      }
   }
   for (i = n + 1; i <= expected; i++)
   {
      g_ecat.id_missing++;
      if (i <= APP_ID_TABLE_N)
      {
         id_log_expected(i, &s_id_table[i - 1], "MISSING");
      }
      else
      {
         app_log("identity: slave %d MISSING", i);
      }
   }
   bad += g_ecat.id_mismatches + g_ecat.id_missing;
   if (bad != 0U)
   {
      g_ecat.id_refused = (g_ecat.id_policy == APP_ID_REFUSE) ? 1U : 0U;
   }
   app_log("identity check: %d slave(s), %d expected, %u mismatch(es), %u missing: %s", n, expected,
           (unsigned)g_ecat.id_mismatches, (unsigned)g_ecat.id_missing,
           (bad == 0U) ? "ok"
                       : ((g_ecat.id_policy == APP_ID_REFUSE) ? "OP will be REFUSED (APP_ID_POLICY=2)"
                                                           : "warning only (APP_ID_POLICY=1)"));
   app_log_flush(300U);
   return (bad == 0U) ? 1 : 0;
}

/* ---------------------------------------------------------------------- */
/* (b) process-data echo check                                             */
/* ---------------------------------------------------------------------- */
#if !CM_SLAVEINFO_ONLY
static void put16(uint8 *p, uint16_t v)
{
   p[0] = (uint8)(v & 0xFFU);
   p[1] = (uint8)(v >> 8);
}

static uint16_t get16(const uint8 *p)
{
   return (uint16_t)((uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8));
}
#endif

/* find the slaves the check applies to (after the mapping) */
static void echo_setup(void)
{
   int i;
   size_t nl = strlen(APP_ECHO_NAME);

   s_echo_n = 0U;
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      const ec_slavet *s = &s_ctx.slavelist[i];

      if ((s->Obits != APP_ECHO_OBITS) || (s->Ibits != APP_ECHO_IBITS) || (s->Ostartbit != 0U) ||
          (s->Istartbit != 0U) || (s->outputs == NULL) || (s->inputs == NULL))
      {
         continue;
      }
      if ((nl > 0U) && (strncmp(s->name, APP_ECHO_NAME, nl) != 0))
      {
         continue;
      }
      if (s_echo_n >= APP_ECHO_MAX_SLAVES)
      {
         app_log("echo check: slave %d ignored (more than %u echo slaves)", i,
                 (unsigned)APP_ECHO_MAX_SLAVES);
         continue;
      }
      g_ecat.echo[s_echo_n].slave = (uint16_t)i;
      s_echo_n++;
      app_log("echo check: slave %d \"%s\" (%u out / %u in bits): out w%d = cycle, in w%d = counter, "
              "in w%d = echo, lag 1..%d ok, %s",
              i, s->name, (unsigned)s->Obits, (unsigned)s->Ibits, (int)APP_ECHO_OUT_WORD,
              (int)APP_ECHO_IN_CNT_WORD, (int)APP_ECHO_IN_ECHO_WORD, (int)APP_ECHO_MAX_LAG,
              (g_ecat.ctrl.echo_check != 0U) ? "on" : "off (g_ecat.ctrl.echo_check = 0)");
   }
   g_ecat.echo_slaves = s_echo_n;
   if ((s_echo_n == 0U) && (g_ecat.ctrl.echo_check != 0U))
   {
      app_log("echo check: no slave with %u out / %u in bits named \"%s*\"", (unsigned)APP_ECHO_OBITS,
              (unsigned)APP_ECHO_IBITS, APP_ECHO_NAME);
   }
}

#if !CM_SLAVEINFO_ONLY
/* The check (re)starts after a pause (g_ecat.ctrl.echo_check toggled, or
 * the outputs were driven by CPU1, APP_PD): the slaves still echo values
 * from before, and their counters moved on meanwhile. Start over with the
 * warm-up instead of counting those as mismatches / counter jumps. At the
 * first start this changes nothing (g_ecat is zeroed). */
static void echo_restart(void)
{
   uint32_t k;

   for (k = 0U; k < s_echo_n; k++)
   {
      g_ecat.echo[k].seen_ok = 0U;
      g_ecat.echo[k].have_prev = 0U;
      g_ecat.echo[k].same_run = 0U;
      g_ecat.echo[k].gap = 0U;
   }
}

/* A cycle the check skips because a slave is not confirmed in OP (the state
 * check found one that was not, grp->docheckstate): in SAFE-OP the output
 * SyncManager is open, so the WKC is complete, but the slave application
 * does not apply the outputs (a simulated slave echoes its safe
 * value 0). Not a mismatch; the check
 * restarts with the warm-up once all slaves are confirmed in OP. */
static void echo_not_op(void)
{
   uint32_t k;

   for (k = 0U; k < s_echo_n; k++)
   {
      g_ecat.echo[k].not_op++;
   }
   g_ecat.echo_notop++;
}

/* before the send: the pattern goes into the outputs of every echo slave */
static void echo_write(uint16_t pattern)
{
   uint32_t k;

   for (k = 0U; k < s_echo_n; k++)
   {
      uint8 *o = s_ctx.slavelist[g_ecat.echo[k].slave].outputs;

      put16(&o[2 * APP_ECHO_OUT_WORD], pattern);
#if APP_ECHO_OUT_INV_WORD >= 0
      put16(&o[2 * APP_ECHO_OUT_INV_WORD], (uint16_t)~pattern);
#endif
   }
}

/* after the receive: valid = this cycle had the expected WKC */
static void echo_eval(uint16_t pattern, int valid)
{
   uint32_t k;

   for (k = 0U; k < s_echo_n; k++)
   {
      volatile app_echo_t *e = &g_ecat.echo[k];
      const uint8 *in;
      uint16_t cnt, echo, d, lag;
      uint32_t bin, step_max;
      int written;

      if (!valid)
      {
         e->skipped++;
         e->gap++;
         continue;
      }
      in = s_ctx.slavelist[e->slave].inputs;
      cnt = get16(&in[2 * APP_ECHO_IN_CNT_WORD]);
      echo = get16(&in[2 * APP_ECHO_IN_ECHO_WORD]);

      /* slave counter: must keep advancing */
      if (e->have_prev != 0U)
      {
         d = (uint16_t)(cnt - e->last_cnt);
         if (d == 0U)
         {
            e->cnt_same++;
            e->same_run++;
            if (e->same_run > e->same_run_max)
            {
               e->same_run_max = e->same_run;
            }
            if (e->same_run == APP_ECHO_STALL_CYCLES)
            {
               e->counter_stalls++;
               g_ecat.counter_stalls++;
            }
         }
         else
         {
            e->same_run = 0U;
            /* the slave counter also moves on in the cycles that were not
             * evaluated (WKC errors, lost frames): up to
             * APP_ECHO_CNT_MAX_STEP per cycle since the last valid one */
            step_max = (e->gap < 0x10000UL) ? ((uint32_t)APP_ECHO_CNT_MAX_STEP * (e->gap + 1U)) : 0xFFFFFFFFUL;
            if ((uint32_t)d > step_max)
            {
               e->counter_jumps++;
            }
            else
            {
               e->cnt_adv++;
            }
         }
      }
      e->gap = 0U;
      e->last_cnt = cnt;
      e->have_prev = 1U;

      /* echo: which earlier pattern came back? pattern = cycle number */
      lag = (uint16_t)(pattern - echo);
      written = ((uint32_t)lag < s_echo_written);
      e->last_echo = echo;
      e->last_lag = lag;
      if ((lag >= 1U) && (lag <= (uint16_t)APP_ECHO_MAX_LAG) && written)
      {
         e->ok++;
         g_ecat.echo_ok++;
         e->seen_ok = 1U;
      }
      else if ((e->seen_ok == 0U) && (s_echo_written <= APP_ECHO_WARMUP))
      {
         e->warmup++;
         continue;                         /* no histogram entry */
      }
      else if ((lag != 0U) && (lag <= (uint16_t)APP_ECHO_STALE_MAX) && written)
      {
         e->stale++;
         g_ecat.echo_stale++;
      }
      else
      {
         e->mismatch++;
         g_ecat.echo_mismatch++;
      }
      bin = (lag <= (uint16_t)APP_ECHO_MAX_LAG) ? (uint32_t)lag : (uint32_t)(APP_ECHO_MAX_LAG + 1);
      e->lag_hist[bin]++;
   }
}

static void echo_log(uint32_t k)
{
   const volatile app_echo_t *e = &g_ecat.echo[k];
   char h[96];
   size_t p = 0U;
   uint32_t b;

   h[0] = '\0';
   for (b = 0U; b < (uint32_t)APP_ECHO_LAG_BINS; b++)
   {
      if (e->lag_hist[b] == 0U)
      {
         continue;
      }
      p = put_str(h, p, sizeof(h), (b == (uint32_t)(APP_ECHO_MAX_LAG + 1)) ? " >" : " ");
      p = put_u(h, p, sizeof(h), (b == (uint32_t)(APP_ECHO_MAX_LAG + 1)) ? (uint32_t)APP_ECHO_MAX_LAG : b);
      p = put_str(h, p, sizeof(h), ":");
      p = put_u(h, p, sizeof(h), e->lag_hist[b]);
   }
   app_log("echo s%u: ok %u stale %u mism %u skip %u warm %u notop %u | cnt +%u =%u stall %u jump %u run %u "
           "| lag%s",
           (unsigned)e->slave, (unsigned)e->ok, (unsigned)e->stale, (unsigned)e->mismatch,
           (unsigned)e->skipped, (unsigned)e->warmup, (unsigned)e->not_op, (unsigned)e->cnt_adv, (unsigned)e->cnt_same,
           (unsigned)e->counter_stalls, (unsigned)e->counter_jumps, (unsigned)e->same_run_max,
           (p == 0U) ? " -" : h);
}
#endif /* !CM_SLAVEINFO_ONLY */

/* ---------------------------------------------------------------------- */
/* (c) distributed clocks                                                  */
/* ---------------------------------------------------------------------- */
#if APP_DC
static int s_dc_on;                 /* PI and 0x092C reads active         */
static uint32_t s_coarse_run, s_lock_run, s_unlock_run;
static int32_t s_coarse_min, s_coarse_max;  /* errors of the current run */
static int64_t s_prev_dct;          /* DC time and send time of the last   */
static uint64_t s_prev_t0;          /* sample (consistency gate)           */
static int s_prev_ok;
static int64_t s_integral;
static uint32_t s_diff_rr;          /* round robin over the DC slaves     */
static struct
{
   int32_t min, max, tmin, tmax;
   int64_t sum;
   uint32_t n;
} s_dcw;                            /* PI window (one second)             */
static struct
{
   int32_t min, max;
   int64_t sum;
   uint32_t n;
} s_dw[APP_MAX_SLAVES + 1U];        /* 0x092C windows                     */

static void dcw_reset(void)
{
   s_dcw.min = 0x7FFFFFFF;
   s_dcw.max = -0x7FFFFFFF - 1;
   s_dcw.tmin = 0x7FFFFFFF;
   s_dcw.tmax = -0x7FFFFFFF - 1;
   s_dcw.sum = 0;
   s_dcw.n = 0U;
}

static void dw_reset(int i)
{
   s_dw[i].min = 0x7FFFFFFF;
   s_dw[i].max = -0x7FFFFFFF - 1;
   s_dw[i].sum = 0;
   s_dw[i].n = 0U;
}

/* 0x092C: bits 30:0 = |difference|, bit 31 = 1: local copy of the system
 * time >= received system time (ESC datasheet sec. II, table 103).
 * Returned signed: > 0 = local
 * copy ahead. */
static int32_t dc_diff_signed(uint32_t raw)
{
   int32_t mag = (int32_t)(raw & 0x7FFFFFFFUL);

   return ((raw & 0x80000000UL) != 0U) ? mag : -mag;
}

static int dc_read_diff(int slave, int32_t *v, int timeout_us)
{
   uint32 raw = 0U;

   if (ecx_FPRD(&s_ctx.port, s_ctx.slavelist[slave].configadr, ECT_REG_DCSYSDIFF, (uint16)sizeof(raw),
                &raw, timeout_us) <= 0)
   {
      return 0;
   }
   *v = dc_diff_signed(etohl(raw));
   return 1;
}

/* DC slaves whose 0x092C is watched: all but the reference clock (it never
 * receives a system time to compare with) */
static int dc_is_diff_slave(int i)
{
   return (i >= 1) && (i <= (int)APP_MAX_SLAVES) && s_ctx.slavelist[i].hasdc &&
          (i != (int)s_ctx.slavelist[0].DCnext);
}

/* After ecx_configdc() (propagation delays, offsets) and before SAFE-OP:
 * the rest of the initialisation sequence of ESC datasheet sec. I 9.1.3.6
 * (Beckhoff ESC datasheet section I), then SYNC0. */
static void dc_setup(void)
{
   int i;
   uint16 ref = s_ctx.slavelist[0].DCnext;
   uint16 refadr = s_ctx.slavelist[ref].configadr;
   uint32_t k, nfail = 0U, mask = 0U, ndc = 0U;
   uint64_t t0;
   int64 dct;
   int32_t v;

   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      if (s_ctx.slavelist[i].hasdc)
      {
         ndc++;
         if (i < 32)
         {
            mask |= (1UL << i);
         }
      }
   }
   g_ecat.dc_ref_slave = ref;
   g_ecat.dc_slave_mask = mask;
   if (ref <= APP_MAX_SLAVES)
   {
      g_ecat.slave[ref].dcref = 1U;
   }
   {
      /* ESC features 0x0008 bit 3: DC width 64 bit (ESC datasheet sec. II
       * table 9). The PI takes the phase from the 64-bit ctx.DCtime; a
       * 32-bit reference clock wraps every 4.29 s, which is not a whole
       * number of cycles: the phase would jump at every wrap. */
      uint16 feat = 0U;

      if (ecx_FPRD(&s_ctx.port, refadr, ECT_REG_ESCSUP, (uint16)sizeof(feat), &feat, EC_TIMEOUTRET) > 0)
      {
         feat = etohs(feat);
         app_log("DC: reference clock features 0x%04x: %s", (unsigned)feat,
                 ((feat & 0x0008U) != 0U) ? "64-bit DC"
                                          : "32-bit DC - WARNING: the PI assumes a 64-bit reference clock");
      }
   }

   /* step 8: reset the time control loop filters by writing the speed
    * counter start (0x0930) with its current value (ESC datasheet sec. I) */
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      uint16 sc = 0U;

      if (s_ctx.slavelist[i].hasdc &&
          (ecx_FPRD(&s_ctx.port, s_ctx.slavelist[i].configadr, ECT_REG_DCSPEEDCNT, (uint16)sizeof(sc), &sc,
                    EC_TIMEOUTRET) > 0))
      {
         (void)ecx_FPWR(&s_ctx.port, s_ctx.slavelist[i].configadr, ECT_REG_DCSPEEDCNT, (uint16)sizeof(sc),
                        &sc, EC_TIMEOUTRET);
      }
   }

   /* step 9: static drift compensation, many separate FRMW of the reference
    * clock's system time (ESC datasheet sec. I 9.1.3.6). Not in the SOEM
    * v2.0.1 samples; the cyclic frames do the dynamic part (one FRMW per
    * process-data frame, src/ec_main.c:2664-2670). */
   app_log("DC: %u DC slave(s), reference clock slave %u (0x%04x); static drift compensation: "
           "%u x FRMW 0x0910",
           (unsigned)ndc, (unsigned)ref, (unsigned)refadr, (unsigned)APP_DC_STATIC_FRAMES);
   app_log_flush(200U);
   t0 = now_ns();
   for (k = 0U; k < APP_DC_STATIC_FRAMES; k++)
   {
      dct = 0;
      if (ecx_FRMW(&s_ctx.port, refadr, ECT_REG_DCSYSTIME, (uint16)sizeof(dct), &dct, EC_TIMEOUTRET) <= 0)
      {
         nfail++;
      }
   }
   g_ecat.dc_static_frames = k;
   g_ecat.dc_static_fail = nfail;
   g_ecat.dc_static_ms = (uint32_t)((now_ns() - t0) / 1000000ULL);
   app_log("DC: static drift compensation done: %u frames in %u ms, %u without reply",
           (unsigned)k, (unsigned)g_ecat.dc_static_ms, (unsigned)nfail);
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      if (dc_is_diff_slave(i))
      {
         if (dc_read_diff(i, &v, EC_TIMEOUTRET))
         {
            app_log("DC: slave %d system time difference (0x092C) %d ns", i, (int)v);
         }
         else
         {
            app_log("DC: slave %d 0x092C read failed", i);
         }
      }
   }

   /* SYNC0 with the process-data period on the selected DC slaves; the
    * first pulse is ~100 ms ahead (src/ec_dc.c:22, 59-62) */
   g_ecat.dc_sync0_cycle_ns = (uint32_t)s_period;
   g_ecat.dc_sync0_shift_ns = (int32_t)APP_DC_SYNC0_SHIFT_NS;
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      uint16 adr = s_ctx.slavelist[i].configadr;
      uint8 act = 0U;
      uint32 cyc = 0U;
      int64 start = 0, now = 0;
      int ok;

      if (!s_ctx.slavelist[i].hasdc || (i >= 32) || ((APP_DC_SYNC0_MASK & (1UL << i)) == 0U))
      {
         continue;
      }
      ecx_dcsync0(&s_ctx, (uint16)i, TRUE, (uint32)s_period, (int32)APP_DC_SYNC0_SHIFT_NS);
      /* read back what the ESC accepted */
      (void)ecx_FPRD(&s_ctx.port, adr, ECT_REG_DCSYNCACT, (uint16)sizeof(act), &act, EC_TIMEOUTRET);
      (void)ecx_FPRD(&s_ctx.port, adr, ECT_REG_DCCYCLE0, (uint16)sizeof(cyc), &cyc, EC_TIMEOUTRET);
      (void)ecx_FPRD(&s_ctx.port, adr, ECT_REG_DCSTART0, (uint16)sizeof(start), &start, EC_TIMEOUTRET);
      (void)ecx_FPRD(&s_ctx.port, adr, ECT_REG_DCSYSTIME, (uint16)sizeof(now), &now, EC_TIMEOUTRET);
      cyc = etohl(cyc);
      start = etohll(start);
      now = etohll(now);
      ok = ((act & 0x03U) == 0x03U) && (cyc == (uint32)s_period);
      if (ok)
      {
         g_ecat.dc_sync0_mask |= (1UL << i);
         if (i <= (int)APP_MAX_SLAVES)
         {
            g_ecat.slave[i].dcsync0 = 1U;
         }
      }
      app_log("DC: SYNC0 slave %d: 0x0981=0x%02x cycle %u ns shift %d ns, start - now %d us%s", i,
              (unsigned)act, (unsigned)cyc, (int)APP_DC_SYNC0_SHIFT_NS, (int)((start - now) / 1000),
              ok ? "" : " (NOT ACTIVE)");
   }
   app_log_flush(200U);
}

/* PI controller after samples/ec_sample/ec_sample.c:45-57 (ec_sync()), with
 * integer gains, limits and a one-step realignment for large errors.
 * Returns the correction for the next cycle start (ns). */
/* the learned rate: master-to-reference drift per cycle (integral term) */
static int64_t dc_rate(void)
{
   int64_t h = (int64_t)g_ecat.dc_iterm;

   if (h > APP_DC_TOFF_MAX_NS) h = APP_DC_TOFF_MAX_NS;
   if (h < -APP_DC_TOFF_MAX_NS) h = -APP_DC_TOFF_MAX_NS;
   return h;
}

static int64_t dc_hold(void)
{
   g_ecat.dc_held++;
   return dc_rate();
}

static int64_t dc_pi(int wkc, uint32_t exec_ns, uint64_t t0, uint32_t lat_ns)
{
   int64_t period = (int64_t)s_period;
   int64_t e64, toff, lim, d;
   int consistent;
   int32_t err, aerr, t32;
   int coarse;

   /* A cycle without a usable sample keeps the learned rate: it returns
    * the integral term (the drift per cycle between the master clock and
    * the reference), not 0.  Returning 0 let the cycle grid run at the bare
    * master rate while samples were missing: after ~1.8 s of WKC 0 (slave 2
    * power-cycled, on the board) the phase error was ~13.5 us.  Only "no frame"
    * is skipped here: a frame with WKC 0 (the LRW found no participant)
    * still carries a fresh DC time from the FRMW; a stale one fails the
    * consistency gate below. */
   if ((wkc == EC_NOFRAME) || !s_ctx.grouplist[0].hasdc)
   {
      g_ecat.dc_skipped++;     /* no frame: ctx.DCtime is the old value */
      return dc_hold();
   }
   if (exec_ns > (APP_DC_EXEC_MAX_US * 1000U))
   {
      /* the reply came late: the frame may have waited before it reached
       * the reference clock (seen on the host: a frozen simulator answers
       * its backlog in one burst, all with the same DC time) */
      g_ecat.dc_slow++;
      return dc_hold();
   }
   /* consistency gate: from one sample to the next the DC time must advance
    * like the master's send time (difference = jitter + clock drift, ~us).
    * A reply that was already waiting in the receive queue (it matches the
    * new request only by its index) carries an old DC time and fails this;
    * a real phase offset (start of the loop) passes. The previous sample is
    * always replaced, so the gate recovers after one sample. */
   consistent = 1;
   if (s_prev_ok)
   {
      d = (s_ctx.DCtime - s_prev_dct) - (int64_t)(t0 - s_prev_t0);
      consistent = (d >= -(int64_t)APP_DC_JUMP_NS) && (d <= (int64_t)APP_DC_JUMP_NS);
   }
   s_prev_dct = s_ctx.DCtime;
   s_prev_t0 = t0;
   s_prev_ok = 1;
   if (!consistent)
   {
      g_ecat.dc_jumps++;
      s_coarse_run = 0U;
      return dc_hold();
   }
   /* a cycle that started late (the polled loop after a blocking state
    * check: up to several ms) measures its own lateness, not the phase of
    * the cycle grid: keep the learned rate */
   if (lat_ns > (APP_DC_LATE_MAX_US * 1000U))
   {
      g_ecat.dc_late++;
      return dc_hold();
   }
   /* phase of the reference clock when the frame passed it, relative to
    * the target dc_offset_ns, wrapped to [-period/2, period/2] */
   e64 = (int64_t)((uint64_t)(s_ctx.DCtime - (int64_t)g_ecat.ctrl.dc_offset_ns) % (uint64_t)period);
   if (e64 > (period / 2))
   {
      e64 -= period;
   }
   err = (int32_t)e64;
   aerr = (err < 0) ? -err : err;
   g_ecat.dc_samples++;
   g_ecat.dc_err_last = err;
   if (err < s_dcw.min) s_dcw.min = err;
   if (err > s_dcw.max) s_dcw.max = err;
   s_dcw.sum += err;
   s_dcw.n++;

   /* one-step realignment only for a consistent offset: APP_DC_COARSE_CYCLES
    * errors in a row above the threshold AND close to each other (a real
    * phase offset moves by at most the small PI correction per cycle; a
    * frame delayed by the slave side or the network gives scattered values) */
   if (aerr > APP_DC_COARSE_NS)
   {
      if ((s_coarse_run == 0U) || (err < s_coarse_min)) s_coarse_min = err;
      if ((s_coarse_run == 0U) || (err > s_coarse_max)) s_coarse_max = err;
      s_coarse_run++;
   }
   else
   {
      s_coarse_run = 0U;
   }
   coarse = 0;
   if (s_coarse_run >= APP_DC_COARSE_CYCLES)
   {
      s_coarse_run = 0U;
      if ((s_coarse_max - s_coarse_min) <= (APP_DC_COARSE_NS / 2))
      {
         coarse = 1;
      }
      else
      {
         g_ecat.dc_coarse_rejected++;
      }
   }
   if (coarse)
   {
      /* far off (start of the loop, or a real jump of the reference clock):
       * move the cycle start by the whole error once, not integrated */
      g_ecat.dc_coarse_steps++;
      toff = -(int64_t)err;
   }
   else
   {
      /* outside the coarse range: P only, on the clamped error, so neither
       * the start-up offset nor a wild sample winds up the integrator */
      if (aerr > APP_DC_COARSE_NS)
      {
         err = (err > 0) ? APP_DC_COARSE_NS : -APP_DC_COARSE_NS;
      }
      else
      {
         s_integral -= err;
      }
      lim = (int64_t)APP_DC_TOFF_MAX_NS * (int64_t)APP_DC_KI_DIV;
      if (s_integral > lim) s_integral = lim;
      if (s_integral < -lim) s_integral = -lim;
      g_ecat.dc_integral = s_integral;
      g_ecat.dc_iterm = (int32_t)(s_integral / (int64_t)APP_DC_KI_DIV);
      toff = (int64_t)(-err / (int32_t)APP_DC_KP_DIV) + (int64_t)g_ecat.dc_iterm;
      if (toff > APP_DC_TOFF_MAX_NS) toff = APP_DC_TOFF_MAX_NS;
      if (toff < -APP_DC_TOFF_MAX_NS) toff = -APP_DC_TOFF_MAX_NS;
      t32 = (int32_t)toff;
      if (t32 < g_ecat.dc_toff_min) g_ecat.dc_toff_min = t32;
      if (t32 > g_ecat.dc_toff_max) g_ecat.dc_toff_max = t32;
      if (t32 < s_dcw.tmin) s_dcw.tmin = t32;
      if (t32 > s_dcw.tmax) s_dcw.tmax = t32;
   }
   g_ecat.dc_toff_last = (int32_t)toff;

   if (aerr <= APP_DC_LOCK_NS)
   {
      s_unlock_run = 0U;
      if (s_lock_run < APP_DC_LOCK_CYCLES)
      {
         s_lock_run++;
      }
      if ((g_ecat.dc_locked == 0U) && (s_lock_run >= APP_DC_LOCK_CYCLES))
      {
         g_ecat.dc_locked = 1U;
      }
   }
   else
   {
      s_lock_run = 0U;
      if (g_ecat.dc_locked != 0U)
      {
         /* hysteresis: once locked, a sample just above the lock threshold
          * (the polled loop's tail reaches -5.0 us) keeps the flag; a large
          * error, or a run of samples above the threshold, drops it */
         if (s_unlock_run < APP_DC_UNLOCK_CYCLES)
         {
            s_unlock_run++;
         }
         if ((aerr > APP_DC_UNLOCK_NS) || (s_unlock_run >= APP_DC_UNLOCK_CYCLES))
         {
            g_ecat.dc_locked = 0U;
            g_ecat.dc_lock_losses++;
            s_unlock_run = 0U;
         }
         else
         {
            g_ecat.dc_lock_band++;
         }
      }
   }
   if (g_ecat.dc_locked != 0U)
   {
      if (err < g_ecat.dc_err_min) g_ecat.dc_err_min = err;
      if (err > g_ecat.dc_err_max) g_ecat.dc_err_max = err;
   }
   return toff;
}

/* one 0x092C read (slack of the cyclic loop, bounded timeout) */
static void dc_diff_read_one(void)
{
   int tries, i = 0;
   int32_t v;
   volatile app_slave_t *d;

   for (tries = 0; tries < s_ctx.slavecount; tries++)
   {
      s_diff_rr = (s_diff_rr % (uint32_t)s_ctx.slavecount) + 1U;
      if (dc_is_diff_slave((int)s_diff_rr))
      {
         i = (int)s_diff_rr;
         break;
      }
   }
   if (i == 0)
   {
      return;
   }
   d = &g_ecat.slave[i];
   if (!dc_read_diff(i, &v, (int)APP_DC_DIFF_TIMEOUT_US))
   {
      d->dcdiff_fail++;
      g_ecat.dc_diff_fail++;
      return;
   }
   g_ecat.dc_diff_reads++;
   d->dcdiff_last = v;
   if ((d->dcdiff_n == 0U) || (v < d->dcdiff_min)) d->dcdiff_min = v;
   if ((d->dcdiff_n == 0U) || (v > d->dcdiff_max)) d->dcdiff_max = v;
   d->dcdiff_n++;
   if (v < s_dw[i].min) s_dw[i].min = v;
   if (v > s_dw[i].max) s_dw[i].max = v;
   s_dw[i].sum += v;
   s_dw[i].n++;
}

/* first line of the cyclic part: the PI target and where the frame passes
 * the reference clock relative to SYNC0 (SYNC0 at DC time = shift mod
 * cycle, src/ec_dc.c:59-62; the frame at dc_offset_ns mod cycle) */
static void dc_log_pi_on(void)
{
   int64_t p = (int64_t)s_period;
   int64_t d = ((((int64_t)g_ecat.ctrl.dc_offset_ns - (int64_t)APP_DC_SYNC0_SHIFT_NS) % p) + p) % p;

   app_log("dc: PI on, target phase %d ns (SYNC0 shift %d ns: frame %d ns after SYNC0), gains 1/%d 1/%d, "
           "coarse > %d ns x %u, lock <= %d ns x %u, unlock > %d ns or > %d ns x %u",
           (int)g_ecat.ctrl.dc_offset_ns, (int)APP_DC_SYNC0_SHIFT_NS, (int)d, (int)APP_DC_KP_DIV,
           (int)APP_DC_KI_DIV, (int)APP_DC_COARSE_NS, (unsigned)APP_DC_COARSE_CYCLES, (int)APP_DC_LOCK_NS,
           (unsigned)APP_DC_LOCK_CYCLES, (int)APP_DC_UNLOCK_NS, (int)APP_DC_LOCK_NS,
           (unsigned)APP_DC_UNLOCK_CYCLES);
}

#if APP_DC_REINIT
/* ---- DC set-up of a power-cycled slave (APP_DC_REINIT) ------------------
 * SOEM's ecx_reconfig_slave() / ecx_recover_slave() restore SyncManagers,
 * FMMUs and the station address (src/ec_config.c:1620-1674, 1683-1735), not
 * the DC set-up (0x0920 offset, 0x0928 delay, 0x0930, SYNC0 0x0980-0x09A7).
 * A power-cycled slave comes back with offset 0 and SYNC0 off.
 * dc_po2so_hook() is registered as the slave's PO2SOconfig hook after
 * start-up (dc_register_hooks), so ecx_reconfig_slave() calls it in PRE-OP,
 * right before it requests SAFE-OP (src/ec_config.c:1718-1722): a
 * DC-synchronous slave sees its SYNC0 set up before SAFE-OP, as at
 * start-up.  It acts only when the slave was power-cycled (0x0920 reads 0;
 * the offset written at start-up is the master time, never 0). */
#define DC_RS_NONE  0U   /* hook not run, or DC set-up intact            */
#define DC_RS_OK    1U   /* restored in PRE-OP by the hook               */
#define DC_RS_FAIL  2U   /* restore failed: retried from check_state()   */
#define DC_RS_REF   3U   /* the reference clock was power-cycled         */

static uint8_t  s_dc_rs[EC_MAXSLAVE];       /* hook result, per slave     */
static uint8_t  s_dc_retry[EC_MAXSLAVE];    /* restore pending (retry)    */
static int64    s_dc_rs_off[EC_MAXSLAVE];   /* offset written (ns)        */
static uint32_t s_dc_rs_frames[EC_MAXSLAVE];/* FRMW of its burst          */
static int32_t  s_dc_rs_diff[EC_MAXSLAVE];  /* 0x092C after the burst     */
static uint8_t  s_dc_rs_diffok[EC_MAXSLAVE];
#if APP_DC_REINIT_FRAMES > 0U
static int      s_dc_burst_used;            /* one burst per check pass   */
#endif

static int dc_sync0_wanted(int i)
{
   return (i < 32) && ((APP_DC_SYNC0_MASK & (1UL << i)) != 0U);   /* as dc_setup() */
}

/* Same rule as SOEM's ecx_configdc() (src/ec_dc.c:266-290): latch the local
 * receive time of one frame in every slave (BWR 0x0900), then set the
 * slave's system time offset (0x0920) so that its system time agrees with
 * the reference clock's for that frame.  The frame passes slave i pdelay
 * ns after the reference (pdelay from the first ecx_configdc, topology
 * unchanged), so  offset_i = (rt_ref + offset_ref) + pdelay_i - rt_i  with
 * rt = 0x0918 (local time of the latched frame).  This is the zero of the
 * ESC's loop equation (ESC datasheet sec. I 9.1.3.6).
 * Then delay 0x0928 = pdelay_i, a reset of the time control loop filter
 * (0x0930), static drift compensation (separate FRMW 0x0910, at most one
 * burst per check pass: the FRMW reaches every slave) and SYNC0 again on
 * the start-up grid, for slaves in APP_DC_SYNC0_MASK only. */
static int dc_slave_reinit(int i, int64 *off_out, uint32_t *frames_out)
{
   ec_slavet *s = &s_ctx.slavelist[i];
   uint16 ref = s_ctx.slavelist[0].DCnext;
   uint16 refadr = s_ctx.slavelist[ref].configadr;
   int32 z = 0, dly;
   int64 rt_ref = 0, off_ref = 0, rt_i = 0, off;
   uint16 sc = 0U;

   *frames_out = 0U;
   if (ecx_BWR(&s_ctx.port, 0, ECT_REG_DCTIME0, (uint16)sizeof(z), &z, EC_TIMEOUTRET) <= 0)
   {
      return 0;
   }
   if ((ecx_FPRD(&s_ctx.port, refadr, ECT_REG_DCSOF, (uint16)sizeof(rt_ref), &rt_ref, EC_TIMEOUTRET) <= 0) ||
       (ecx_FPRD(&s_ctx.port, refadr, ECT_REG_DCSYSOFFSET, (uint16)sizeof(off_ref), &off_ref, EC_TIMEOUTRET) <= 0) ||
       (ecx_FPRD(&s_ctx.port, s->configadr, ECT_REG_DCSOF, (uint16)sizeof(rt_i), &rt_i, EC_TIMEOUTRET) <= 0))
   {
      return 0;
   }
   off = (int64)etohll(rt_ref) + (int64)etohll(off_ref) + (int64)s->pdelay - (int64)etohll(rt_i);
   *off_out = off;
   off = (int64)htoell(off);
   dly = (int32)htoel(s->pdelay);
   if ((ecx_FPWR(&s_ctx.port, s->configadr, ECT_REG_DCSYSOFFSET, (uint16)sizeof(off), &off, EC_TIMEOUTRET) <= 0) ||
       (ecx_FPWR(&s_ctx.port, s->configadr, ECT_REG_DCSYSDELAY, (uint16)sizeof(dly), &dly, EC_TIMEOUTRET) <= 0))
   {
      return 0;
   }
   /* reset this slave's time control loop filter (as step 8 at start-up) */
   if (ecx_FPRD(&s_ctx.port, s->configadr, ECT_REG_DCSPEEDCNT, (uint16)sizeof(sc), &sc, EC_TIMEOUTRET) > 0)
   {
      (void)ecx_FPWR(&s_ctx.port, s->configadr, ECT_REG_DCSPEEDCNT, (uint16)sizeof(sc), &sc, EC_TIMEOUTRET);
   }
#if APP_DC_REINIT_FRAMES > 0U
   if (!s_dc_burst_used)
   {
      int64 dct;
      uint32_t k;

      s_dc_burst_used = 1;
      for (k = 0U; k < APP_DC_REINIT_FRAMES; k++)
      {
         dct = 0;
         (void)ecx_FRMW(&s_ctx.port, refadr, ECT_REG_DCSYSTIME, (uint16)sizeof(dct), &dct, EC_TIMEOUTRET);
      }
      *frames_out = APP_DC_REINIT_FRAMES;
   }
#endif
   if (dc_sync0_wanted(i))
   {
      ecx_dcsync0(&s_ctx, (uint16)i, TRUE, (uint32)s_period, (int32)APP_DC_SYNC0_SHIFT_NS);
   }
   return 1;
}

/* PO2SOconfig hook (SOEM calls it in PRE-OP, before the SAFE-OP request) */
static int dc_po2so_hook(ecx_contextt *ctx, uint16 slave)
{
   int i = (int)slave;
   int64 off0 = 0;

   (void)ctx;
   if (!s_dc_on || (i >= EC_MAXSLAVE) || !s_ctx.slavelist[i].hasdc)
   {
      return 0;
   }
   s_dc_rs_diffok[i] = 0U;
   if (ecx_FPRD(&s_ctx.port, s_ctx.slavelist[i].configadr, ECT_REG_DCSYSOFFSET, (uint16)sizeof(off0), &off0,
                EC_TIMEOUTRET) <= 0)
   {
      s_dc_rs[i] = DC_RS_FAIL;
      return 0;
   }
   if (etohll(off0) != 0)
   {
      s_dc_rs[i] = DC_RS_NONE;                 /* not power-cycled: intact */
      return 0;
   }
   if (i == (int)s_ctx.slavelist[0].DCnext)
   {
      s_dc_rs[i] = DC_RS_REF;
      return 0;
   }
   if (dc_slave_reinit(i, &s_dc_rs_off[i], &s_dc_rs_frames[i]))
   {
      s_dc_rs[i] = DC_RS_OK;
      if ((s_dc_rs_frames[i] > 0U) && dc_is_diff_slave(i))
      {
         s_dc_rs_diffok[i] = dc_read_diff(i, &s_dc_rs_diff[i], EC_TIMEOUTRET) ? 1U : 0U;
      }
   }
   else
   {
      s_dc_rs[i] = DC_RS_FAIL;
   }
   return 0;
}

static void dc_register_hooks(void)
{
   int i;

   for (i = 1; (i <= s_ctx.slavecount) && (i < EC_MAXSLAVE); i++)
   {
      if (s_ctx.slavelist[i].hasdc)
      {
         s_ctx.slavelist[i].PO2SOconfig = &dc_po2so_hook;
      }
   }
}
#endif /* APP_DC_REINIT */

/* 0x0981 of slave i -> g_ecat.dc_sync0_mask / slave[i].dcsync0 */
static uint8 dc_sync0_readback(int i, int *ok)
{
   uint8 act = 0U;

   *ok = ecx_FPRD(&s_ctx.port, s_ctx.slavelist[i].configadr, ECT_REG_DCSYNCACT, (uint16)sizeof(act), &act,
                  EC_TIMEOUTRET) > 0;
   if (i < 32)
   {
      if (*ok && ((act & 0x03U) == 0x03U))
      {
         g_ecat.dc_sync0_mask |= (1UL << i);
      }
      else
      {
         g_ecat.dc_sync0_mask &= ~(1UL << i);
      }
   }
   if (i <= (int)APP_MAX_SLAVES)
   {
      g_ecat.slave[i].dcsync0 = (*ok && ((act & 0x03U) == 0x03U)) ? 1U : 0U;
   }
   return act;
}

/* After check_state() reconfigured DC slave i: report what the hook did,
 * keep the SYNC0 bookkeeping true, queue a retry when the restore failed. */
static void dc_slave_recovered(int i)
{
   uint8 act;
   int ok, isref;
   uint8_t rs = 0U;

   if (!s_dc_on || (i >= EC_MAXSLAVE) || !s_ctx.slavelist[i].hasdc)
   {
      return;
   }
   g_ecat.dc_recovered++;
   isref = (i == (int)s_ctx.slavelist[0].DCnext);
#if APP_DC_REINIT
   rs = s_dc_rs[i];
   s_dc_rs[i] = DC_RS_NONE;
#endif
   act = dc_sync0_readback(i, &ok);
#if APP_DC_REINIT
   if (rs == DC_RS_OK)
   {
      g_ecat.dc_restored++;
      if (s_dc_rs_diffok[i])
      {
         app_log("DC: slave %d power-cycled: DC set-up restored in PRE-OP (offset %lld ns, delay %d ns, "
                 "%u FRMW), 0x092C %d ns, 0x0981 %s0x%02x, SYNC0 %s",
                 i, (long long)s_dc_rs_off[i], (int)s_ctx.slavelist[i].pdelay, (unsigned)s_dc_rs_frames[i],
                 (int)s_dc_rs_diff[i], ok ? "" : "read failed, ", (unsigned)act,
                 ((act & 0x03U) == 0x03U) ? "active" : (dc_sync0_wanted(i) ? "OFF" : "off (not in the mask)"));
      }
      else
      {
         app_log("DC: slave %d power-cycled: DC set-up restored in PRE-OP (offset %lld ns, delay %d ns, "
                 "%u FRMW; 0x092C follows with the cyclic FRMW), 0x0981 %s0x%02x, SYNC0 %s",
                 i, (long long)s_dc_rs_off[i], (int)s_ctx.slavelist[i].pdelay, (unsigned)s_dc_rs_frames[i],
                 ok ? "" : "read failed, ", (unsigned)act,
                 ((act & 0x03U) == 0x03U) ? "active" : (dc_sync0_wanted(i) ? "OFF" : "off (not in the mask)"));
      }
      return;
   }
   if (rs == DC_RS_FAIL)
   {
      s_dc_retry[i] = 1U;
      app_log("DC: slave %d power-cycled: DC restore failed in PRE-OP; retried at the next state checks", i);
      return;
   }
#endif
   if (isref && (rs != 0U))
   {
      app_log("DC: slave %d is the reference clock and was power-cycled: its system time restarted, DC "
              "set-up NOT restored (the other DC slaves no longer follow it); 0x0981 %s0x%02x",
              i, ok ? "" : "read failed, ", (unsigned)act);
      return;
   }
   app_log("DC: slave %d reconfigured by the state check: DC set-up intact (not power-cycled)%s, 0x0981 %s0x%02x, "
           "SYNC0 %s", i, APP_DC_REINIT ? "" : " or not checked (APP_DC_REINIT=0)", ok ? "" : "read failed, ",
           (unsigned)act, ((act & 0x03U) == 0x03U) ? "active" : "OFF");
}

#if APP_DC_REINIT
/* check_state(): retry failed restores of slaves that are SAFE-OP or OP */
static void dc_retry_restores(void)
{
   int i, ok;
   int64 off;
   uint32_t fr;
   uint8 act;

   for (i = 1; (i <= s_ctx.slavecount) && (i < EC_MAXSLAVE); i++)
   {
      int64 off0 = 0;

      if (!s_dc_retry[i] || ((s_ctx.slavelist[i].state & 0x0FU) < EC_STATE_SAFE_OP))
      {
         continue;
      }
      /* only a slave whose offset is really gone: if the hook's read just
       * failed, the set-up may be intact and must not be rewritten in OP */
      if (ecx_FPRD(&s_ctx.port, s_ctx.slavelist[i].configadr, ECT_REG_DCSYSOFFSET, (uint16)sizeof(off0), &off0,
                   EC_TIMEOUTRET) <= 0)
      {
         continue;                          /* read failed: next check  */
      }
      if (etohll(off0) != 0)
      {
         s_dc_retry[i] = 0U;
         app_log("DC: slave %d DC set-up found intact on retry; nothing restored", i);
         continue;
      }
      if (dc_slave_reinit(i, &off, &fr))
      {
         s_dc_retry[i] = 0U;
         g_ecat.dc_restored++;
         act = dc_sync0_readback(i, &ok);
         app_log("DC: slave %d DC set-up restored on retry (offset %lld ns, %u FRMW), 0x0981 0x%02x", i,
                 (long long)off, (unsigned)fr, (unsigned)act);
      }
   }
}
#endif
#endif /* APP_DC */

#if APP_PD
/* ---------------------------------------------------------------------- */
/* (d) CPU1 process-data interface: export the mapping of group 0           */
/* ---------------------------------------------------------------------- */
static void pd_setup(void)
{
   static ecat_pd_slave_t tab[ECAT_PD_MAX_SLAVES];
   const ec_groupt *grp = &s_ctx.grouplist[0];
   uint32_t n = 0U, k;
   int i;

   memset(tab, 0, sizeof(tab));
   for (i = 1; (i <= s_ctx.slavecount) && (n < ECAT_PD_MAX_SLAVES); i++)
   {
      const ec_slavet *sl = &s_ctx.slavelist[i];
      ecat_pd_slave_t *e = &tab[n++];

      /* non-overlapping map: outputs at grp->outputs, inputs at
       * grp->inputs = IOmap + Obytes (src/ec_config.c:1195, 1279) */
      e->out_off = ((sl->outputs != NULL) && (sl->Obits != 0U)) ? (uint32_t)(sl->outputs - grp->outputs)
                                                                : ECAT_PD_NO_OFFSET;
      e->out_bits = sl->Obits;
      e->in_off = ((sl->inputs != NULL) && (sl->Ibits != 0U)) ? (uint32_t)(sl->inputs - grp->inputs)
                                                              : ECAT_PD_NO_OFFSET;
      e->in_bits = sl->Ibits;
      e->bitpos = (uint32_t)sl->Ostartbit | ((uint32_t)sl->Istartbit << 8);
      e->state = sl->state;
      e->vendor = sl->eep_man;
      e->product = sl->eep_id;
      e->revision = sl->eep_rev;
      e->addr = sl->configadr;
      for (k = 0U; (k < (4U * ECAT_PD_NAME_WORDS)) && (sl->name[k] != '\0'); k++)
      {
         e->name[k / 4U] |= (uint32_t)(uint8_t)sl->name[k] << (8U * (k % 4U));
      }
   }
   (void)pd_cm_layout(tab, n, (uint32_t)s_ctx.slavecount, grp->Obytes, grp->Ibytes, (uint32_t)s_period,
                      g_ecat.expected_wkc);
}

/* ECAT_PD_IF_* of this cycle */
static uint32_t pd_flags(int wkc)
{
   uint32_t f = 0U;

   if (wkc == g_ecat.expected_wkc)
   {
      f |= ECAT_PD_IF_VALID;
   }
   if (wkc < 0)
   {
      f |= ECAT_PD_IF_NOFRAME;
   }
   if (s_ctx.grouplist[0].docheckstate)
   {
      f |= ECAT_PD_IF_CHECK;
   }
   else
   {
      f |= ECAT_PD_IF_OP;    /* the last state check saw every slave in OP */
   }
   if (g_ecat.dc_locked != 0U)
   {
      f |= ECAT_PD_IF_DC_LOCKED;
   }
   return f;
}
#define PD_OWNS_OUTPUTS() (pd_own != 0)
#else
#define PD_OWNS_OUTPUTS() 0
#endif /* APP_PD */

#if !CM_SLAVEINFO_ONLY
/* ---------------------------------------------------------------------- */
/* one process-data exchange outside the cyclic loop (OP request phase) */
static int roundtrip(void)
{
   ecx_send_processdata(&s_ctx);
   return ecx_receive_processdata(&s_ctx, EC_TIMEOUTRET);
}

/* AL status 0x0130 as SOEM stores it in slavelist[].state: bits 0-3 state
 * (1 INIT, 2 PRE-OP, 3 BOOT, 4 SAFE-OP, 8 OP), bit 4 error, bit 5 device
 * identification loaded, bits 6-15 reserved (ESC datasheet sec. II) */
static int al_state_valid(uint16 st)
{
   uint16 s = (uint16)(st & 0x0FU);

   return ((st & 0xFFC0U) == 0U) &&
          ((s == EC_STATE_INIT) || (s == EC_STATE_PRE_OP) || (s == EC_STATE_BOOT) ||
           (s == EC_STATE_SAFE_OP) || (s == EC_STATE_OPERATIONAL));
}

/* state that made the previous check consider reconfiguring slave n (0:
 * none): the destructive step needs the same state in two checks in a row */
static uint16 s_chk_prev[EC_MAXSLAVE];

/* after simple_ng.c fieldbus_check_state(): ACK errors, SAFE-OP -> OP,
 * reconfigure / recover lost slaves.
 * grp->docheckstate afterwards: TRUE unless this check saw every slave of
 * the group in OP. It is not cleared on entry (simple_ng does that): with
 * APP_ISR the interrupt reads it during the check (echo check and
 * ECAT_PD_IF_OP use it as "all slaves confirmed in OP"). */
static void check_state(void)
{
   int i, notop = 0;
   ec_groupt *grp = &s_ctx.grouplist[0];

   g_ecat.state_checks++;
#if APP_DC && APP_DC_REINIT && (APP_DC_REINIT_FRAMES > 0U)
   s_dc_burst_used = 0;             /* at most one drift burst per pass */
#endif
   ecx_readstate(&s_ctx);
   for (i = 1; (i <= s_ctx.slavecount) && (i < EC_MAXSLAVE); i++)  /* SOEM keeps slavecount < EC_MAXSLAVE */
   {
      ec_slavet *s = &s_ctx.slavelist[i];
      uint16 prev = 0U;

      if (i < EC_MAXSLAVE)
      {
         prev = s_chk_prev[i];
         s_chk_prev[i] = 0U;
      }
      if (s->group != 0U)
      {
         continue;
      }
      if (s->state != EC_STATE_OPERATIONAL)
      {
         notop = 1;
         grp->docheckstate = TRUE;
         if (s->state == (EC_STATE_SAFE_OP + EC_STATE_ERROR))
         {
            s->state = EC_STATE_SAFE_OP + EC_STATE_ACK;
            ecx_writestate(&s_ctx, (uint16)i);
         }
         else if (s->state == EC_STATE_SAFE_OP)
         {
            s->state = EC_STATE_OPERATIONAL;
            ecx_writestate(&s_ctx, (uint16)i);
         }
         else if ((s->state > EC_STATE_NONE) && (!al_state_valid(s->state) || (prev != s->state)))
         {
            /* Reconfiguring starts with AL control = INIT
             * (src/ec_config.c:1689): never on a single AL status read.
             * SOEM pairs a reply with its request by the index only
             * (src/ec_base.c:193-197, 323-326; ec_main.c:942-948), so
             * one read can be an old reply of another request (host: an
             * LRW reply after a simulator freeze read as AL status). A
             * valid state seen by two checks in a row is real; an invalid
             * one is never acted on. Costs one check period (~100 ms)
             * when a slave really dropped out. */
            if (i < EC_MAXSLAVE)
            {
               s_chk_prev[i] = s->state;
            }
            g_ecat.recover_deferred++;
            if (prev != s->state)      /* once per state, not every check */
            {
               app_log("state check: slave %d AL status 0x%04x%s: reconfigure only if the next check sees it again",
                       i, (unsigned)s->state, al_state_valid(s->state) ? "" : " (not a valid AL state, ignored)");
            }
         }
         else if (s->state > EC_STATE_NONE)
         {
            if (ecx_reconfig_slave(&s_ctx, (uint16)i, EC_TIMEOUTRET))
            {
               s->islost = FALSE;
               g_ecat.recoveries++;
#if APP_DC
               dc_slave_recovered(i);
#endif
            }
            /* Not in simple_ng / ec_sample: a power-cycled slave answers the
             * broadcast AL status read (so it is not "lost") but has lost
             * its station address, so reconfig_slave() gets no reply.
             * ecx_recover_slave() finds it by position, checks its identity
             * and restores the address; then reconfigure. */
            else if (ecx_recover_slave(&s_ctx, (uint16)i, EC_TIMEOUTRET) &&
                     ecx_reconfig_slave(&s_ctx, (uint16)i, EC_TIMEOUTRET))
            {
               s->islost = FALSE;
               g_ecat.recoveries++;
#if APP_DC
               dc_slave_recovered(i);
#endif
            }
            else if (i < EC_MAXSLAVE)
            {
               s_chk_prev[i] = s->state;   /* confirmed: retry at the next
                                              check without a new round  */
            }
            else
            {
            }
         }
         else if (!s->islost)
         {
            ecx_statecheck(&s_ctx, (uint16)i, EC_STATE_OPERATIONAL, EC_TIMEOUTRET);
            if (s->state == EC_STATE_NONE)
            {
               s->islost = TRUE;
               g_ecat.slaves_lost++;
               app_log("state check: slave %d lost (no answer at its station address 0x%04x)", i,
                       (unsigned)s->configadr);
            }
         }
      }
      /* A separate test, as in SOEM's ec_sample (samples/ec_sample/
       * ec_sample.c:159-174), not an "else" of the not-OP branch above: a
       * lost slave is never OP, so as an "else" this never ran and a
       * power-cycled slave (station address gone, state NONE) was never
       * recovered (seen on hardware). */
      if (s->islost)
      {
         if (s->state <= EC_STATE_INIT)
         {
            /* ecx_recover_slave() returns 1 without writing anything when
             * the address at this position is already right (src/
             * ec_config.c:1632-1635, e.g. a few lost frames): read it first
             * so the log says which case it was.  Recoveries are counted by
             * the reconfiguration that follows (above), not here. */
            uint16 adr = 0U;
            int had = (ecx_APRD(&s_ctx.port, (uint16)(1 - i), ECT_REG_STADR, (uint16)sizeof(adr), &adr,
                                EC_TIMEOUTRET) > 0) && (etohs(adr) == s->configadr);

            if (ecx_recover_slave(&s_ctx, (uint16)i, EC_TIMEOUTRET))
            {
               s->islost = FALSE;
               if (!had)
               {
                  g_ecat.addr_restores++;
               }
               app_log(had ? "state check: slave %d answers again at position %d, station address 0x%04x unchanged"
                           : "state check: slave %d recovered at position %d, station address 0x%04x restored",
                       i, i, (unsigned)s->configadr);
            }
         }
         else
         {
            s->islost = FALSE;
            app_log("state check: slave %d found again (state 0x%02x)", i, (unsigned)s->state);
         }
      }
      copy_slave(i);
   }
#if APP_DC && APP_DC_REINIT
   if (s_dc_on)
   {
      dc_retry_restores();
   }
#endif
   grp->docheckstate = notop ? TRUE : FALSE;
}

static void request_op(void)
{
   int i;

   set_state(APP_ST_OP_REQ);
   g_ecat.op_requests++;
   (void)roundtrip(); /* valid outputs before OP ("make outputs in slaves happy") */
   s_ctx.slavelist[0].state = EC_STATE_OPERATIONAL;
   ecx_writestate(&s_ctx, 0);
   for (i = 0; i < 10; i++)
   {
      (void)roundtrip();
      ecx_statecheck(&s_ctx, 0, EC_STATE_OPERATIONAL, EC_TIMEOUTSTATE / 10);
      if (s_ctx.slavelist[0].state == EC_STATE_OPERATIONAL)
      {
         break;
      }
   }
   g_ecat.all_op = (s_ctx.slavelist[0].state == EC_STATE_OPERATIONAL) ? 1U : 0U;
   if (g_ecat.all_op)
   {
      ecx_readstate(&s_ctx);
      for (i = 1; i <= s_ctx.slavecount; i++)
      {
         copy_slave(i);
      }
      app_log("all slaves OP");
   }
   else
   {
      g_ecat.last_error = APP_ERR_NOT_OP;
      ecx_readstate(&s_ctx);
      for (i = 1; i <= s_ctx.slavecount; i++)
      {
         const ec_slavet *s = &s_ctx.slavelist[i];
         if (s->state != EC_STATE_OPERATIONAL)
         {
            app_log("slave %d not OP: state 0x%02x AL status 0x%04x %s", i,
                    (unsigned)s->state, (unsigned)s->ALstatuscode,
                    ec_ALstatuscode2string(s->ALstatuscode));
         }
         copy_slave(i);
      }
      app_log("continuing with the cyclic loop; it retries SAFE-OP -> OP");
   }
}

static void lat_hist_add(uint32_t lat_ns)
{
   uint32_t us = lat_ns / 1000U;
   uint32_t b = 0U;

   if (us >= 1000U)
   {
      b = 11U;
   }
   else if (us >= 512U)
   {
      b = 10U;
   }
   else
   {
      while ((us > 0U) && (b < 9U))
      {
         us >>= 1;
         b++;
      }
   }
   g_ecat.lat_hist[b]++;
}

/* ---- once-per-second log lines after the "cyc" line, one per slack slot */
#define LOGP_ECHO(k)  (1UL << (k))          /* k < APP_ECHO_MAX_SLAVES    */
#define LOGP_DC       (1UL << 8)
#define LOGP_PD       (1UL << 9)
#define LOGP_DIFF(i)  (1UL << (16 + (i)))   /* i = slave 1..APP_MAX_SLAVES */
#if APP_ISR
#define LOGP_ISR      (1UL << 10)           /* per-second interrupt line  */
#define LOGP_HIST     (7UL << 11)           /* three histogram lines      */
#define LOGP_HIST_S   (1UL << 11)           /* start lateness             */
#define LOGP_HIST_E   (1UL << 12)           /* entry lateness             */
#define LOGP_HIST_T   (1UL << 13)           /* interrupt duration         */
#define LOGP_SDO      (1UL << 14)           /* mailbox test               */
static void isr_log_line(void);
static void isr_log_hist(uint32_t which);
#endif

#if !APP_ISR
/* close the one-second windows; returns the LOGP_* lines to print */
static uint32_t log_second(void)
{
   uint32_t pend = 0U, k;

   if (g_ecat.ctrl.echo_check != 0U)
   {
      for (k = 0U; k < s_echo_n; k++)
      {
         pend |= LOGP_ECHO(k);
      }
   }
#if APP_PD
   pd_cm_second();
   pend |= LOGP_PD;
#endif
#if APP_DC
   if (s_dc_on)
   {
      int i;

      g_ecat.dc_sec_n = s_dcw.n;
      if (s_dcw.n != 0U)
      {
         g_ecat.dc_sec_err_min = s_dcw.min;
         g_ecat.dc_sec_err_max = s_dcw.max;
         g_ecat.dc_sec_err_avg = (int32_t)(s_dcw.sum / (int64_t)s_dcw.n);
         g_ecat.dc_sec_toff_min = s_dcw.tmin;
         g_ecat.dc_sec_toff_max = s_dcw.tmax;
      }
      dcw_reset();
      pend |= LOGP_DC;
      for (i = 1; i <= s_ctx.slavecount; i++)
      {
         if (dc_is_diff_slave(i))
         {
            volatile app_slave_t *d = &g_ecat.slave[i];

            d->dcdiff_sec_n = s_dw[i].n;
            if (s_dw[i].n != 0U)
            {
               d->dcdiff_sec_min = s_dw[i].min;
               d->dcdiff_sec_max = s_dw[i].max;
               d->dcdiff_sec_avg = (int32_t)(s_dw[i].sum / (int64_t)s_dw[i].n);
            }
            dw_reset(i);
            pend |= LOGP_DIFF(i);
         }
      }
   }
#endif
   return pend;
}
#endif /* !APP_ISR */

static uint32_t log_one(uint32_t pend)
{
   uint32_t k;

#if APP_ISR
   if ((pend & LOGP_ISR) != 0U)
   {
      isr_log_line();
      return pend & ~LOGP_ISR;
   }
   for (k = 0U; k < 3U; k++)
   {
      if ((pend & (LOGP_HIST_S << k)) != 0U)
      {
         isr_log_hist(k);
         return pend & ~(LOGP_HIST_S << k);
      }
   }
#if APP_ISR_SDO_MS
   if ((pend & LOGP_SDO) != 0U)
   {
      app_log("sdo: slave %d 0x1000:00 reads %u ok %u fail %u (last value 0x%08x) errors %u max %u us",
              (int)APP_ISR_SDO_SLAVE, (unsigned)g_ecat.sdo_reads, (unsigned)g_ecat.sdo_ok,
              (unsigned)g_ecat.sdo_fail, (unsigned)g_ecat.sdo_last_value, (unsigned)g_ecat.sdo_errors,
              (unsigned)g_ecat.sdo_max_us);
      return pend & ~LOGP_SDO;
   }
#endif
#endif

   for (k = 0U; k < APP_ECHO_MAX_SLAVES; k++)
   {
      if ((pend & LOGP_ECHO(k)) != 0U)
      {
         echo_log(k);
         return pend & ~LOGP_ECHO(k);
      }
   }
#if APP_PD
   if ((pend & LOGP_PD) != 0U)
   {
      pd_cm_log();
      return pend & ~LOGP_PD;
   }
#endif
#if APP_DC
   if ((pend & LOGP_DC) != 0U)
   {
      if (g_ecat.dc_sec_n != 0U)
      {
         app_log("dc: err %d/%d/%d ns (min/avg/max of %u) toff %d..%d ns iterm %d ns coarse %u (rej %u) "
                 "lock %u (lost %u) skip %u slow %u jump %u band %u",
                 (int)g_ecat.dc_sec_err_min, (int)g_ecat.dc_sec_err_avg, (int)g_ecat.dc_sec_err_max,
                 (unsigned)g_ecat.dc_sec_n, (int)g_ecat.dc_sec_toff_min, (int)g_ecat.dc_sec_toff_max,
                 (int)g_ecat.dc_iterm, (unsigned)g_ecat.dc_coarse_steps,
                 (unsigned)g_ecat.dc_coarse_rejected, (unsigned)g_ecat.dc_locked,
                 (unsigned)g_ecat.dc_lock_losses, (unsigned)g_ecat.dc_skipped,
                 (unsigned)g_ecat.dc_slow, (unsigned)g_ecat.dc_jumps, (unsigned)g_ecat.dc_lock_band);
      }
      else
      {
         app_log("dc: no valid DC time in the last second (skip %u slow %u)", (unsigned)g_ecat.dc_skipped,
                 (unsigned)g_ecat.dc_slow);
      }
      return pend & ~LOGP_DC;
   }
   for (k = 1U; k <= APP_MAX_SLAVES; k++)
   {
      if ((pend & LOGP_DIFF(k)) != 0U)
      {
         const volatile app_slave_t *d = &g_ecat.slave[k];

         if (d->dcdiff_sec_n != 0U)
         {
            app_log("dc diff s%u: %d/%d/%d ns (min/avg/max of %u) fail %u", (unsigned)k,
                    (int)d->dcdiff_sec_min, (int)d->dcdiff_sec_avg, (int)d->dcdiff_sec_max,
                    (unsigned)d->dcdiff_sec_n, (unsigned)d->dcdiff_fail);
         }
         else
         {
            app_log("dc diff s%u: no reading (fail %u)", (unsigned)k, (unsigned)d->dcdiff_fail);
         }
         return pend & ~LOGP_DIFF(k);
      }
   }
#endif
   return 0U;
}

#if !APP_ISR
static void cyclic_loop(void)
{
   ec_groupt *grp = &s_ctx.grouplist[0];
   uint64_t period, next, now, t0, t1, prev_t0 = 0U, next_bg, next_log;
   const uint64_t slack = (uint64_t)APP_BG_SLACK_US * 1000ULL;
   uint32_t lat, exec, streak = 0U, missed, log_pend = 0U;
   int32_t per_err;
   int64_t toff = 0;
   uint16_t counter = 0U, pattern = 0U;
   int wkc, need_check = 0, echo_on;
#if APP_DC
   uint64_t next_diff;
#endif
#if APP_PD
   int pd_own;
#endif

   set_state(APP_ST_CYCLIC);
   period = s_period;
   app_log("cyclic loop: period %u us, rx timeout %u us, expected WKC %d",
           (unsigned)(period / 1000ULL), (unsigned)g_ecat.ctrl.rx_timeout_us,
           (int)g_ecat.expected_wkc);
#if APP_DC
   if (s_dc_on)
   {
      dc_log_pi_on();
   }
#endif
#if APP_PD
   pd_setup();
#endif
   app_log_flush(200U);

   now = now_ns();
   next = now + period;
   next_bg = now + 100000000ULL;
   next_log = now + 1000000000ULL;
   g_ecat.lat_min = 0xFFFFFFFFU;
   g_ecat.exec_min = 0xFFFFFFFFU;
   g_ecat.per_err_min = 0x7FFFFFFF;
   g_ecat.per_err_max = -0x7FFFFFFF - 1;
#if APP_DC
   next_diff = now + ((uint64_t)APP_DC_DIFF_MS * 1000000ULL);
   g_ecat.dc_err_min = 0x7FFFFFFF;
   g_ecat.dc_err_max = -0x7FFFFFFF - 1;
   g_ecat.dc_toff_min = 0x7FFFFFFF;
   g_ecat.dc_toff_max = -0x7FFFFFFF - 1;
   dcw_reset();
   {
      int i;

      for (i = 0; i <= (int)APP_MAX_SLAVES; i++)
      {
         dw_reset(i);
      }
   }
#endif

   while (g_ecat.ctrl.stop == 0U)
   {
      /* ---- wait for the deadline; housekeeping only with enough slack -- */
      for (;;)
      {
         now = now_ns();
         if (now >= next)
         {
            break;
         }
         if ((next - now) <= slack)
         {
            continue;
         }
         if (now >= next_bg)
         {
            next_bg = now + 100000000ULL; /* every 100 ms */
            g_ecat.bg_runs++;
            app_background();
            if (need_check)
            {
               need_check = 0;
               check_state(); /* blocking: may cost this or the next deadline */
            }
         }
         else if (now >= next_log)
         {
            next_log = now + 1000000000ULL;
            app_log("cyc %u wkc %d/%d err %u noframe %u overrun %u lat %u..%u ns exec %u..%u ns per %d..%d ns",
                    (unsigned)g_ecat.cycles, (int)g_ecat.wkc_last, (int)g_ecat.expected_wkc,
                    (unsigned)g_ecat.wkc_errors, (unsigned)g_ecat.wkc_noframe,
                    (unsigned)g_ecat.overruns, (unsigned)g_ecat.lat_min, (unsigned)g_ecat.lat_max,
                    (unsigned)g_ecat.exec_min, (unsigned)g_ecat.exec_max,
                    (int)g_ecat.per_err_min, (int)g_ecat.per_err_max);
            log_pend = log_second();
         }
         else if (log_pend != 0U)
         {
            log_pend = log_one(log_pend);
         }
#if APP_DC
         else if (s_dc_on && (now >= next_diff))
         {
            next_diff = now + ((uint64_t)APP_DC_DIFF_MS * 1000000ULL);
            dc_diff_read_one();
         }
#endif
         else
         {
         }
      }

      /* ---- cycle ------------------------------------------------------- */
      t0 = now;
      lat = (uint32_t)(t0 - next);
#if APP_PD
      /* newest CPU1 output image -> IOmap; 1: the application's own output
       * writers stay off this cycle (owner CPU1 / HOLD / ZERO) */
      pd_own = pd_cm_outputs(grp->outputs, grp->Obytes);
#endif
      if ((g_ecat.ctrl.write_outputs != 0U) && (grp->Obytes >= 2U) && !PD_OWNS_OUTPUTS())
      {
         counter++;
         grp->outputs[0] = (uint8)(counter & 0xFFU);
         grp->outputs[1] = (uint8)(counter >> 8);
      }
      echo_on = (g_ecat.ctrl.echo_check != 0U) && (s_echo_n != 0U) && !PD_OWNS_OUTPUTS();
      if (echo_on && grp->docheckstate)
      {
         echo_not_op();          /* a slave not confirmed in OP: no check */
         echo_on = 0;
      }
      if (echo_on)
      {
         if (s_echo_written == 0U)
         {
            echo_restart();
         }
         pattern = (uint16_t)(g_ecat.cycles + 1U);
         echo_write(pattern);
         s_echo_written++;
      }
      else
      {
         s_echo_written = 0U;
      }
#if APP_PD
      pd_cm_mark_send();         /* t_send for CPU1, output age */
#endif
      ecx_send_processdata(&s_ctx);
      wkc = ecx_receive_processdata(&s_ctx, (int)g_ecat.ctrl.rx_timeout_us);
      t1 = now_ns();
      exec = (uint32_t)(t1 - t0);

      /* ---- statistics -------------------------------------------------- */
      g_ecat.cycles++;
      g_ecat.wkc_last = wkc;
      g_ecat.dctime = s_ctx.DCtime;
#if APP_PD
      /* inputs + WKC of this frame -> CPU1 (then the IPC flag) */
      pd_cm_inputs(grp->inputs, grp->Ibytes, (uint32_t)g_ecat.cycles, (int32_t)wkc, pd_flags(wkc),
                   (int64_t)s_ctx.DCtime);
#endif
      if (wkc != g_ecat.expected_wkc)
      {
         g_ecat.wkc_errors++;
         if (wkc < 0)
         {
            g_ecat.wkc_noframe++;
         }
         streak++;
         if (streak > g_ecat.wkc_err_streak_max)
         {
            g_ecat.wkc_err_streak_max = streak;
         }
         need_check = 1;
      }
      else
      {
         streak = 0U;
         if (grp->docheckstate)
         {
            need_check = 1;
         }
      }
      if (lat < g_ecat.lat_min) g_ecat.lat_min = lat;
      if (lat > g_ecat.lat_max) g_ecat.lat_max = lat;
      g_ecat.lat_sum += lat;
      lat_hist_add(lat);
      if (exec < g_ecat.exec_min) g_ecat.exec_min = exec;
      if (exec > g_ecat.exec_max) g_ecat.exec_max = exec;
      g_ecat.exec_sum += exec;
      if (prev_t0 != 0U)
      {
         per_err = (int32_t)((int64_t)(t0 - prev_t0) - (int64_t)period);
         if (per_err < g_ecat.per_err_min) g_ecat.per_err_min = per_err;
         if (per_err > g_ecat.per_err_max) g_ecat.per_err_max = per_err;
      }
      prev_t0 = t0;
      g_ecat.loop_heartbeat++;
      if (echo_on)
      {
         echo_eval(pattern, wkc == g_ecat.expected_wkc);
      }
#if APP_DC
      toff = s_dc_on ? dc_pi(wkc, exec, t0, lat) : 0;
#endif

      /* ---- next deadline: fixed grid (moved by the DC PI, if on), skip
       *      (and count) missed slots; a skipped slot keeps the learned
       *      rate, like a cycle without a DC sample ------------------- */
      next = (uint64_t)((int64_t)next + (int64_t)period + toff);
      now = now_ns();
      if (now >= next)
      {
         missed = (uint32_t)((now - next) / period) + 1U;
         g_ecat.overruns += missed;
#if APP_DC
         next = (uint64_t)((int64_t)next + (int64_t)missed * ((int64_t)period + (s_dc_on ? dc_rate() : 0)));
#else
         next += (uint64_t)missed * period;
#endif
      }
      if ((APP_MAX_CYCLES != 0U) && (g_ecat.cycles >= (uint64_t)APP_MAX_CYCLES))
      {
         break;
      }
   }
}
#endif /* !APP_ISR */

#if APP_ISR
/* ---------------------------------------------------------------------- */
/* (e) phase B: the cycle in a timer interrupt (APP_ISR)                    */
/*                                                                          */
/* Interrupt (ecat_app_isr): everything of one cycle that the polled loop   */
/* did after its deadline. Main loop (cyclic_isr): what the polled loop did */
/* in its slack (housekeeping, log, state check, 0x092C), now without a     */
/* slack limit, plus optional mailbox traffic. Shared data:                 */
/*  - SOEM: its own mutexes (BASEPRI in the CM port) and buffer states;     */
/*  - g_ecat counters: written by the interrupt, read by the main loop      */
/*    (32-bit words; a 64-bit value may be read torn, log only);            */
/*  - one-second windows: filled AND closed by the interrupt (the main loop */
/*    only asks, s_win_req / s_win_ack), except the 0x092C windows, which   */
/*    belong to the main loop;                                              */
/*  - s_need_check: interrupt -> main loop.                                 */
/* ---------------------------------------------------------------------- */
const uint32_t app_isr_hedge_ns[APP_ISR_HBINS - 1U] = {
   250U, 500U, 750U, 1000U, 1500U, 2000U, 3000U, 4000U, 6000U, 8000U, 12000U, 16000U,
   24000U, 32000U, 48000U, 64000U, 128000U, 256000U, 512000U, 1000000U};

static volatile uint32_t s_isr_on;      /* 1: the interrupt runs cycles and re-arms */
static volatile uint32_t s_isr_done;    /* it stopped by itself (APP_MAX_CYCLES)    */
static volatile uint32_t s_need_check;  /* interrupt -> main loop: check_state()    */
static volatile uint32_t s_win_req, s_win_ack; /* main loop -> interrupt: close the
                                                  one-second windows            */
static uint64_t s_next;                 /* deadline of the next cycle (= send)      */
static uint64_t s_fire;                 /* time the interrupt is programmed for     */
static uint64_t s_spin_ns;              /* s_next - s_fire, normally               */
static uint32_t s_rx_max_us;            /* longest rx timeout per frame (isr_prepare) */
static uint64_t s_isr_prev_t0;
static uint32_t s_isr_streak;
static uint16_t s_isr_counter;
static struct
{
   uint32_t n, emin, emax, smin, smax, tmin, tmax, xmin, xmax;
   int32_t  pmin, pmax;
   uint64_t tsum, t_open;
} s_iw;                                 /* one-second window of the interrupt       */

static void isr_init(void)
{
   s_isr_on = 0U;
   s_isr_done = 0U;
   s_need_check = 0U;
   s_win_req = 0U;
   s_win_ack = 0U;
   s_isr_prev_t0 = 0U;
   s_isr_streak = 0U;
   s_isr_counter = 0U;
}

static uint32_t clamp32(uint64_t v)
{
   return (v > 0xFFFFFFFFULL) ? 0xFFFFFFFFUL : (uint32_t)v;
}

static uint32_t isr_hbin(uint32_t ns)
{
   uint32_t k = 0U;

   while ((k < (APP_ISR_HBINS - 1U)) && (ns >= app_isr_hedge_ns[k]))
   {
      k++;
   }
   return k;
}

static void iw_reset(uint64_t now)
{
   s_iw.n = 0U;
   s_iw.emin = 0xFFFFFFFFUL;
   s_iw.smin = 0xFFFFFFFFUL;
   s_iw.tmin = 0xFFFFFFFFUL;
   s_iw.xmin = 0xFFFFFFFFUL;
   s_iw.emax = 0U;
   s_iw.smax = 0U;
   s_iw.tmax = 0U;
   s_iw.xmax = 0U;
   s_iw.pmin = 0x7FFFFFFF;
   s_iw.pmax = -0x7FFFFFFF - 1;
   s_iw.tsum = 0U;
   s_iw.t_open = now;
}

/* close the one-second windows the interrupt fills (in the interrupt, or in
 * the main loop with the interrupt masked) */
static void isr_close_windows(uint64_t now)
{
   uint64_t el = now - s_iw.t_open;

   g_ecat.isr_sec_n = s_iw.n;
   g_ecat.isr_sec_entry_min = s_iw.emin;
   g_ecat.isr_sec_entry_max = s_iw.emax;
   g_ecat.isr_sec_start_min = s_iw.smin;
   g_ecat.isr_sec_start_max = s_iw.smax;
   g_ecat.isr_sec_time_min = s_iw.tmin;
   g_ecat.isr_sec_time_max = s_iw.tmax;
   g_ecat.isr_sec_exec_min = s_iw.xmin;
   g_ecat.isr_sec_exec_max = s_iw.xmax;
   g_ecat.isr_sec_per_min = s_iw.pmin;
   g_ecat.isr_sec_per_max = s_iw.pmax;
   g_ecat.isr_sec_load_ppm = (el != 0U) ? clamp32((s_iw.tsum * 1000000ULL) / el) : 0U;
   iw_reset(now);
#if APP_PD
   pd_cm_second();
#endif
#if APP_DC
   if (s_dc_on)
   {
      g_ecat.dc_sec_n = s_dcw.n;
      if (s_dcw.n != 0U)
      {
         g_ecat.dc_sec_err_min = s_dcw.min;
         g_ecat.dc_sec_err_max = s_dcw.max;
         g_ecat.dc_sec_err_avg = (int32_t)(s_dcw.sum / (int64_t)s_dcw.n);
         g_ecat.dc_sec_toff_min = s_dcw.tmin;
         g_ecat.dc_sec_toff_max = s_dcw.tmax;
      }
      dcw_reset();
   }
#endif
}

/* The cycle. Called by the platform's timer interrupt (CM:
 * ecat_isr_cm.c), never re-entered, never preempted by the main loop. */
void ecat_app_isr(void)
{
   ec_groupt *grp = &s_ctx.grouplist[0];
   const uint64_t period = s_period;
   uint64_t te, t0, t1, tx, now;
   uint32_t ent, lat, exec, tisr, work, missed, b, rx;
   int32_t per_err = 0;
   int64_t toff = 0;
   int wkc, echo_on, per_ok = 0;
   uint16_t pattern = 0U;
#if APP_PD
   int pd_own;
#endif

   te = now_ns();
   g_ecat.isr_calls++;
   if (s_isr_on == 0U)
   {
      return;                        /* stopped: no cycle, no re-arm          */
   }
   if ((te + APP_ISR_EARLY_NS) < s_fire)
   {
      g_ecat.isr_early++;            /* part of a delay longer than the timer */
      app_isr_arm(s_fire);           /* can be programmed for: not yet        */
      return;
   }
   app_scope(APP_SCOPE_ISR, 1U);
   ent = (te > s_fire) ? clamp32(te - s_fire) : 0U;
   if (te > s_next)
   {
      g_ecat.isr_late++;
   }

   /* ---- outputs of this frame (before the wait: it then ends at the send) */
#if APP_PD
   pd_own = pd_cm_outputs(grp->outputs, grp->Obytes);
#endif
   if ((g_ecat.ctrl.write_outputs != 0U) && (grp->Obytes >= 2U) && !PD_OWNS_OUTPUTS())
   {
      s_isr_counter++;
      grp->outputs[0] = (uint8)(s_isr_counter & 0xFFU);
      grp->outputs[1] = (uint8)(s_isr_counter >> 8);
   }
   echo_on = (g_ecat.ctrl.echo_check != 0U) && (s_echo_n != 0U) && !PD_OWNS_OUTPUTS();
   if (echo_on && grp->docheckstate)
   {
      echo_not_op();             /* a slave not confirmed in OP: no check */
      echo_on = 0;
   }
   if (echo_on)
   {
      if (s_echo_written == 0U)
      {
         echo_restart();
      }
      pattern = (uint16_t)(g_ecat.cycles + 1U);
      echo_write(pattern);
      s_echo_written++;
   }
   else
   {
      s_echo_written = 0U;
   }
   /* receive timeout per frame: the value a debugger may have written to
    * ctrl.rx_timeout_us is limited like the start value (isr_prepare) */
   rx = g_ecat.ctrl.rx_timeout_us;
   if (rx > s_rx_max_us)
   {
      rx = s_rx_max_us;
      g_ecat.isr_rx_clamped++;
   }

   /* ---- wait for the deadline, exchange ----------------------------------- */
   if (s_spin_ns != 0U)
   {
      app_isr_spin(s_next);
   }
   t0 = now_ns();
   app_scope(APP_SCOPE_CYCLE, 1U);
#if APP_PD
   pd_cm_mark_send();            /* t_send for CPU1 / output age: after the wait */
#endif
   ecx_send_processdata(&s_ctx);
   wkc = ecx_receive_processdata(&s_ctx, (int)rx);
   app_scope(APP_SCOPE_CYCLE, 0U);
   t1 = now_ns();
   lat = (t0 > s_next) ? clamp32(t0 - s_next) : 0U;
   exec = clamp32(t1 - t0);

   /* ---- statistics, as in the polled loop --------------------------------- */
   g_ecat.cycles++;
   g_ecat.wkc_last = wkc;
   g_ecat.dctime = s_ctx.DCtime;
#if APP_PD
   pd_cm_inputs(grp->inputs, grp->Ibytes, (uint32_t)g_ecat.cycles, (int32_t)wkc, pd_flags(wkc),
                (int64_t)s_ctx.DCtime);
#endif
   if (wkc != g_ecat.expected_wkc)
   {
      g_ecat.wkc_errors++;
      if (wkc < 0)
      {
         g_ecat.wkc_noframe++;
      }
      s_isr_streak++;
      if (s_isr_streak > g_ecat.wkc_err_streak_max)
      {
         g_ecat.wkc_err_streak_max = s_isr_streak;
      }
      if (s_need_check == 0U)
      {
         s_need_check = 1U;
         g_ecat.isr_checks_req++;
      }
   }
   else
   {
      s_isr_streak = 0U;
      if (grp->docheckstate && (s_need_check == 0U))
      {
         s_need_check = 1U;
         g_ecat.isr_checks_req++;
      }
   }
   if (lat < g_ecat.lat_min) g_ecat.lat_min = lat;
   if (lat > g_ecat.lat_max) g_ecat.lat_max = lat;
   g_ecat.lat_sum += lat;
   lat_hist_add(lat);
   if (exec < g_ecat.exec_min) g_ecat.exec_min = exec;
   if (exec > g_ecat.exec_max) g_ecat.exec_max = exec;
   g_ecat.exec_sum += exec;
   if (s_isr_prev_t0 != 0U)
   {
      per_err = (int32_t)((int64_t)(t0 - s_isr_prev_t0) - (int64_t)period);
      per_ok = 1;
      if (per_err < g_ecat.per_err_min) g_ecat.per_err_min = per_err;
      if (per_err > g_ecat.per_err_max) g_ecat.per_err_max = per_err;
   }
   s_isr_prev_t0 = t0;
   g_ecat.loop_heartbeat++;
   if (echo_on)
   {
      echo_eval(pattern, wkc == g_ecat.expected_wkc);
   }
#if APP_DC
   toff = s_dc_on ? dc_pi(wkc, exec, t0, lat) : 0;
#endif

   /* ---- next deadline: fixed grid (moved by the DC PI, if on); a deadline
    *      the timer cannot be programmed for any more is skipped and counted */
   s_next = (uint64_t)((int64_t)s_next + (int64_t)period + toff);
   now = now_ns();
   if ((now + APP_ISR_MIN_ARM_NS) > s_next)
   {
      missed = (uint32_t)((now + APP_ISR_MIN_ARM_NS - s_next) / period) + 1U;
      g_ecat.overruns += missed;
#if APP_DC
      s_next = (uint64_t)((int64_t)s_next + (int64_t)missed * ((int64_t)period + (s_dc_on ? dc_rate() : 0)));
#else
      s_next += (uint64_t)missed * period;
#endif
   }
   s_fire = s_next - s_spin_ns;
   if (s_fire < (now + APP_ISR_MIN_ARM_NS))
   {
      s_fire = now + APP_ISR_MIN_ARM_NS;
   }
   if ((APP_MAX_CYCLES != 0U) && (g_ecat.cycles >= (uint64_t)APP_MAX_CYCLES))
   {
      s_isr_on = 0U;
      s_isr_done = 1U;
   }
   else
   {
      app_isr_arm(s_fire);
   }

   /* ---- interrupt statistics ------------------------------------------------ */
   tx = now_ns();
   tisr = clamp32(tx - te);
   work = clamp32(tx - t0);
   if (ent < g_ecat.isr_entry_min) g_ecat.isr_entry_min = ent;
   if (ent > g_ecat.isr_entry_max) g_ecat.isr_entry_max = ent;
   if (tisr < g_ecat.isr_time_min) g_ecat.isr_time_min = tisr;
   if (tisr > g_ecat.isr_time_max) g_ecat.isr_time_max = tisr;
   g_ecat.isr_time_sum += tisr;
   if (work < g_ecat.isr_work_min) g_ecat.isr_work_min = work;
   if (work > g_ecat.isr_work_max) g_ecat.isr_work_max = work;
   g_ecat.isr_hist_entry[isr_hbin(ent)]++;
   g_ecat.isr_hist_start[isr_hbin(lat)]++;
   b = tisr / 1000U;
   if (b >= APP_ISR_TBINS)
   {
      b = APP_ISR_TBINS - 1U;
   }
   g_ecat.isr_hist_time[b]++;
   s_iw.n++;
   if (ent < s_iw.emin) s_iw.emin = ent;
   if (ent > s_iw.emax) s_iw.emax = ent;
   if (lat < s_iw.smin) s_iw.smin = lat;
   if (lat > s_iw.smax) s_iw.smax = lat;
   if (tisr < s_iw.tmin) s_iw.tmin = tisr;
   if (tisr > s_iw.tmax) s_iw.tmax = tisr;
   if (exec < s_iw.xmin) s_iw.xmin = exec;
   if (exec > s_iw.xmax) s_iw.xmax = exec;
   if (per_ok)
   {
      if (per_err < s_iw.pmin) s_iw.pmin = per_err;
      if (per_err > s_iw.pmax) s_iw.pmax = per_err;
   }
   s_iw.tsum += tisr;
   if (s_win_ack != s_win_req)
   {
      /* once per second, after the measurement above (the scope's ISR pulse
       * includes it, the histograms do not) */
      isr_close_windows(tx);
      s_win_ack = s_win_req;
   }
   app_scope(APP_SCOPE_ISR, 0U);
}

/* main loop, once per second: let the interrupt close its windows, close
 * the main loop's own ones, return the LOGP_* lines to print */
static uint32_t isr_log_second(uint32_t sec)
{
   uint32_t pend = LOGP_ISR, k, key;
   uint64_t t_end = now_ns() + (3U * s_period) + 1000000ULL;

   s_win_req++;
   while ((s_win_ack != s_win_req) && (now_ns() < t_end))
   {
   }
   if (s_win_ack != s_win_req)
   {
      /* the interrupt did not run (stopped, or stuck in a long receive) */
      key = app_isr_lock();
      isr_close_windows(now_ns());
      s_win_ack = s_win_req;
      app_isr_unlock(key);
      g_ecat.win_timeouts++;
   }
   if ((APP_ISR_HIST_LOG_S != 0U) && ((sec % APP_ISR_HIST_LOG_S) == 0U))
   {
      pend |= LOGP_HIST;
   }
   if (g_ecat.ctrl.echo_check != 0U)
   {
      for (k = 0U; k < s_echo_n; k++)
      {
         pend |= LOGP_ECHO(k);
      }
   }
#if APP_PD
   pend |= LOGP_PD;
#endif
#if APP_ISR_SDO_MS
   pend |= LOGP_SDO;
#endif
#if APP_DC
   if (s_dc_on)
   {
      int i;

      pend |= LOGP_DC;
      for (i = 1; i <= s_ctx.slavecount; i++)
      {
         if (dc_is_diff_slave(i))
         {
            volatile app_slave_t *d = &g_ecat.slave[i];

            d->dcdiff_sec_n = s_dw[i].n;
            if (s_dw[i].n != 0U)
            {
               d->dcdiff_sec_min = s_dw[i].min;
               d->dcdiff_sec_max = s_dw[i].max;
               d->dcdiff_sec_avg = (int32_t)(s_dw[i].sum / (int64_t)s_dw[i].n);
            }
            dw_reset(i);
            pend |= LOGP_DIFF(i);
         }
      }
   }
#endif
   return pend;
}

static void isr_log_line(void)
{
   uint32_t ppm = g_ecat.isr_sec_load_ppm;

   app_log("isr: entry %u..%u start %u..%u isr %u..%u exec %u..%u ns per %d..%d ns load %u.%02u %% "
           "(n %u) | late %u early %u checks %u bg %u",
           (unsigned)g_ecat.isr_sec_entry_min, (unsigned)g_ecat.isr_sec_entry_max,
           (unsigned)g_ecat.isr_sec_start_min, (unsigned)g_ecat.isr_sec_start_max,
           (unsigned)g_ecat.isr_sec_time_min, (unsigned)g_ecat.isr_sec_time_max,
           (unsigned)g_ecat.isr_sec_exec_min, (unsigned)g_ecat.isr_sec_exec_max,
           (int)g_ecat.isr_sec_per_min, (int)g_ecat.isr_sec_per_max, (unsigned)(ppm / 10000U),
           (unsigned)((ppm / 100U) % 100U), (unsigned)g_ecat.isr_sec_n, (unsigned)g_ecat.isr_late,
           (unsigned)g_ecat.isr_early, (unsigned)g_ecat.isr_checks_req, (unsigned)g_ecat.bg_loops);
}

/* lifetime histograms, non-empty bins only: 0 start lateness, 1 entry
 * lateness ("<edge ns:count"), 2 interrupt duration ("us:count") */
static void isr_log_hist(uint32_t which)
{
   char h[200];
   size_t p = 0U;
   uint32_t k, n, c;
   const volatile uint32_t *v;

   h[0] = '\0';
   if (which == 2U)
   {
      v = g_ecat.isr_hist_time;
      n = APP_ISR_TBINS;
   }
   else
   {
      v = (which == 0U) ? g_ecat.isr_hist_start : g_ecat.isr_hist_entry;
      n = APP_ISR_HBINS;
   }
   for (k = 0U; (k < n) && ((p + 24U) < sizeof(h)); k++)
   {
      c = v[k];
      if (c == 0U)
      {
         continue;
      }
      if (which == 2U)
      {
         p = put_str(h, p, sizeof(h), (k == (APP_ISR_TBINS - 1U)) ? " >=" : " ");
         p = put_u(h, p, sizeof(h), k);
      }
      else if (k < (APP_ISR_HBINS - 1U))
      {
         p = put_str(h, p, sizeof(h), " <");
         p = put_u(h, p, sizeof(h), app_isr_hedge_ns[k]);
      }
      else
      {
         p = put_str(h, p, sizeof(h), " >=");
         p = put_u(h, p, sizeof(h), app_isr_hedge_ns[APP_ISR_HBINS - 2U]);
      }
      p = put_str(h, p, sizeof(h), ":");
      p = put_u(h, p, sizeof(h), c);
   }
   if (k < n)
   {
      (void)put_str(h, p, sizeof(h), " ...");
   }
   app_log("isr hist %s:%s", (which == 0U) ? "start (ns)" : ((which == 1U) ? "entry (ns)" : "isr (us)"),
           (h[0] == '\0') ? " -" : h);
}

#if APP_ISR_SDO_MS
/* main loop: one blocking SDO upload while the interrupt keeps cycling
 * (mailbox in normal, non-cyclic mode: ecx_mbxsend / ecx_mbxreceive with
 * their own FPWR / FPRD, src/ec_coe.c ecx_SDOread) */
static void sdo_read_one(void)
{
   int sl = (int)APP_ISR_SDO_SLAVE, sz = 4, wkc;
   uint32 v = 0U;
   uint64_t t;
   uint32_t us;
   ec_errort e;

   if ((sl < 1) || (sl > s_ctx.slavecount) || (s_ctx.slavelist[sl].mbx_l == 0U))
   {
      return;
   }
   t = now_ns();
   g_ecat.sdo_reads++;
   wkc = ecx_SDOread(&s_ctx, (uint16)sl, 0x1000U, 0U, FALSE, &sz, &v, (int)APP_ISR_SDO_TIMEOUT_US);
   us = clamp32((now_ns() - t) / 1000ULL);
   if (us > g_ecat.sdo_max_us)
   {
      g_ecat.sdo_max_us = us;
   }
   if (wkc > 0)
   {
      g_ecat.sdo_ok++;
      g_ecat.sdo_last_value = etohl(v);
   }
   else
   {
      g_ecat.sdo_fail++;
   }
   while (ecx_poperror(&s_ctx, &e))   /* keep the error list from filling */
   {
      g_ecat.sdo_errors++;
   }
}
#endif

/* Before request_op(): everything slow of the start - the log lines, the
 * CPU1 layout (APP_PD), the timer calibration (app_isr_start(), 2 ms) and
 * draining the log (up to 200 ms at 115200 baud) - while the slaves are
 * still in SAFE-OP. After OP the interrupt is armed at once: a slave whose
 * process-data watchdog runs (ESC default 100 ms, 0x0420) would otherwise
 * see no frame for up to ~200 ms after OP and drop to SAFE-OP + error
 * (code 0x001B). Returns 0 if the cycle interrupt is ready. */
static int isr_prepare(void)
{
   const ec_groupt *grp = &s_ctx.grouplist[0];
   uint64_t period = s_period, lim, half;
   uint32_t k;

   s_spin_ns = (uint64_t)APP_ISR_SPIN_US * 1000ULL;
   if (s_spin_ns > (period / 4U))
   {
      s_spin_ns = period / 4U;
   }
   g_ecat.isr_spin_ns = (uint32_t)s_spin_ns;
   /* SOEM waits up to the rx timeout for EVERY frame of the cycle:
    * ecx_receive_processdata_group() calls ecx_waitinframe() once per frame
    * it sent (src/ec_main.c:2716-2747), and each call starts its own timer
    * (soem_port nicdrv.c ecx_waitinframe()). A cycle whose replies are all
    * lost costs spin + k x rx, k = segments + 1 with BlockLRW (LRD + LWR,
    * src/ec_main.c:2559-2640). Keep k x rx + spin + 100 us within the
    * period; if the configured value does not fit, take half of what is
    * left after the spin, so the main loop keeps about (period - spin) / 2
    * even while every reply is lost. The interrupt applies the same limit
    * to later debugger writes of ctrl.rx_timeout_us. k = 1 (one segment,
    * no BlockLRW) gives exactly the earlier rule. */
   k = (uint32_t)grp->nsegments + ((grp->blockLRW != 0) ? 1U : 0U);
   if (k == 0U)
   {
      k = 1U;
   }
   g_ecat.isr_frames = k;
   half = (period - s_spin_ns) / (2000ULL * (uint64_t)k);
   lim = (period > (s_spin_ns + 100000ULL)) ? ((period - s_spin_ns - 100000ULL) / (1000ULL * (uint64_t)k)) : 0U;
   if (lim < half)
   {
      lim = half;
   }
   s_rx_max_us = (uint32_t)lim;
   g_ecat.isr_rx_max_us = s_rx_max_us;
   if ((((uint64_t)g_ecat.ctrl.rx_timeout_us * 1000ULL * (uint64_t)k) + s_spin_ns + 100000ULL) > period)
   {
      /* lost frames must not cost the next cycle, nor the main loop */
      g_ecat.ctrl.rx_timeout_us = (uint32_t)half;
      app_log("rx timeout limited to %u us per frame (%u frame(s) per cycle, period %u us)",
              (unsigned)g_ecat.ctrl.rx_timeout_us, (unsigned)k, (unsigned)(period / 1000ULL));
      if (g_ecat.ctrl.rx_timeout_us < APP_RX_MIN_US)
      {
         app_log("WARNING: rx timeout %u us per frame < APP_RX_MIN_US %u us: period too short for %u frame(s) "
                 "per cycle, replies may come too late",
                 (unsigned)g_ecat.ctrl.rx_timeout_us, (unsigned)APP_RX_MIN_US, (unsigned)k);
      }
   }
   app_log("cyclic loop: period %u us, rx timeout %u us, expected WKC %d",
           (unsigned)(period / 1000ULL), (unsigned)g_ecat.ctrl.rx_timeout_us,
           (int)g_ecat.expected_wkc);
#if APP_DC
   if (s_dc_on)
   {
      dc_log_pi_on();
   }
#endif
#if APP_PD
   pd_setup();
#endif
   if (app_isr_start() != 0)
   {
      app_log("cycle interrupt: set-up failed, no cyclic exchange");
      g_ecat.last_error = APP_ERR_ISR;
      return -1;
   }
   app_log_flush(200U);
   return 0;
}

/* After request_op(): arm the cycle interrupt at once, then the main loop */
static void cyclic_isr(void)
{
   uint64_t period, now, next_bg, next_log;
   uint32_t log_pend = 0U, sec = 0U;
#if APP_DC
   uint64_t next_diff;
#endif
#if APP_ISR_SDO_MS
   uint64_t next_sdo;
#endif

   set_state(APP_ST_CYCLIC);
   period = s_period;
   g_ecat.lat_min = 0xFFFFFFFFU;
   g_ecat.exec_min = 0xFFFFFFFFU;
   g_ecat.per_err_min = 0x7FFFFFFF;
   g_ecat.per_err_max = -0x7FFFFFFF - 1;
   g_ecat.isr_entry_min = 0xFFFFFFFFU;
   g_ecat.isr_time_min = 0xFFFFFFFFU;
   g_ecat.isr_work_min = 0xFFFFFFFFU;
#if APP_DC
   g_ecat.dc_err_min = 0x7FFFFFFF;
   g_ecat.dc_err_max = -0x7FFFFFFF - 1;
   g_ecat.dc_toff_min = 0x7FFFFFFF;
   g_ecat.dc_toff_max = -0x7FFFFFFF - 1;
   dcw_reset();
   {
      int i;

      for (i = 0; i <= (int)APP_MAX_SLAVES; i++)
      {
         dw_reset(i);
      }
   }
#endif

   now = now_ns();
   s_next = now + period;
   s_fire = s_next - s_spin_ns;
   iw_reset(now);
   s_isr_on = 1U;
   g_ecat.isr_running = 1U;
   app_isr_arm(s_fire);
   app_log("cycle interrupt: on, wake-up %u ns before each deadline, then wait; main loop: "
           "state check, log%s%s", (unsigned)s_spin_ns, APP_DC ? ", 0x092C" : "",
           (APP_ISR_SDO_MS != 0U) ? ", SDO test" : "");

   next_bg = now + 100000000ULL;
   next_log = now + 1000000000ULL;
#if APP_DC
   next_diff = now + ((uint64_t)APP_DC_DIFF_MS * 1000000ULL);
#endif
#if APP_ISR_SDO_MS
   next_sdo = now + ((uint64_t)APP_ISR_SDO_MS * 1000000ULL);
#endif
   while ((g_ecat.ctrl.stop == 0U) && (s_isr_done == 0U))
   {
      now = now_ns();
      g_ecat.bg_loops++;
      if (now >= next_bg)
      {
         next_bg = now + 100000000ULL; /* every 100 ms */
         g_ecat.bg_runs++;
         app_background();
         if (s_need_check != 0U)
         {
            s_need_check = 0U;
            check_state(); /* blocking; the interrupt keeps cycling */
         }
      }
      else if (now >= next_log)
      {
         next_log = now + 1000000000ULL;
         sec++;
         app_log("cyc %u wkc %d/%d err %u noframe %u overrun %u lat %u..%u ns exec %u..%u ns per %d..%d ns",
                 (unsigned)g_ecat.cycles, (int)g_ecat.wkc_last, (int)g_ecat.expected_wkc,
                 (unsigned)g_ecat.wkc_errors, (unsigned)g_ecat.wkc_noframe,
                 (unsigned)g_ecat.overruns, (unsigned)g_ecat.lat_min, (unsigned)g_ecat.lat_max,
                 (unsigned)g_ecat.exec_min, (unsigned)g_ecat.exec_max,
                 (int)g_ecat.per_err_min, (int)g_ecat.per_err_max);
         log_pend |= isr_log_second(sec);
      }
      else if ((log_pend != 0U) && (app_log_room() >= APP_ISR_LOG_ROOM))
      {
         /* one line at a time, only while the log has room: the main loop
          * runs free here, a per-second burst (with the histograms up to
          * ~1.5 KB) would overflow the CM log ring (1 KB) and lose lines */
         log_pend = log_one(log_pend);
      }
#if APP_DC
      else if (s_dc_on && (now >= next_diff))
      {
         next_diff = now + ((uint64_t)APP_DC_DIFF_MS * 1000000ULL);
         dc_diff_read_one();
      }
#endif
#if APP_ISR_SDO_MS
      else if (now >= next_sdo)
      {
         next_sdo = now + ((uint64_t)APP_ISR_SDO_MS * 1000000ULL);
         sdo_read_one();
      }
#endif
      else
      {
      }
   }
   s_isr_on = 0U;
   app_isr_stop();
   g_ecat.isr_running = 0U;
   app_log("cycle interrupt: off after %u cycles (%u interrupts)", (unsigned)g_ecat.cycles,
           (unsigned)g_ecat.isr_calls);
}
#endif /* APP_ISR */

#endif /* !CM_SLAVEINFO_ONLY */

static void go_init_and_close(void)
{
   int i;

#if APP_DC
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      if (s_ctx.slavelist[i].DCactive)
      {
         ecx_dcsync0(&s_ctx, (uint16)i, FALSE, 0U, 0);   /* SYNC0 off */
         if (i <= (int)APP_MAX_SLAVES)
         {
            g_ecat.slave[i].dcsync0 = 0U;
         }
      }
   }
#endif
   s_ctx.slavelist[0].state = EC_STATE_INIT;
   ecx_writestate(&s_ctx, 0);
   (void)ecx_statecheck(&s_ctx, 0, EC_STATE_INIT, EC_TIMEOUTSTATE);
   ecx_readstate(&s_ctx);
   for (i = 1; i <= s_ctx.slavecount; i++)
   {
      copy_slave(i);
   }
   ecx_close(&s_ctx);
}

/* ---------------------------------------------------------------------- */
int ecat_app_run(const char *ifname)
{
   ec_groupt *grp;
   int n;

   memset((void *)&g_ecat, 0, sizeof(g_ecat));
   g_ecat.magic = APP_MAGIC;
   g_ecat.slaveinfo_only = CM_SLAVEINFO_ONLY;
   g_ecat.ctrl.cycle_us = APP_CYCLE_US;
   g_ecat.ctrl.rx_timeout_us = APP_RX_TIMEOUT_US;
   g_ecat.ctrl.write_outputs = APP_WRITE_OUTPUTS;
   g_ecat.ctrl.echo_check = APP_ECHO_CHECK;
   g_ecat.ctrl.dc_offset_ns = (int32_t)APP_DC_MASTER_OFFSET_NS;
   memset(&s_ctx, 0, sizeof(s_ctx));
   s_echo_n = 0U;
#if !CM_SLAVEINFO_ONLY
   s_echo_written = 0U;
   memset(s_chk_prev, 0, sizeof(s_chk_prev));
#endif
#if APP_PD
   pd_cm_init();   /* withdraw a layout an earlier run left in the MSGRAM */
#endif
#if APP_ISR
   isr_init();
#endif
#if APP_DC
   s_dc_on = 0;
   s_coarse_run = 0U;
   s_lock_run = 0U;
   s_unlock_run = 0U;
   s_prev_ok = 0;
   s_integral = 0;
   s_diff_rr = 0U;
#endif

   set_state(APP_ST_INIT);
   app_log("SOEM %s: ecx_init(\"%s\"), context %u bytes, IOmap %u bytes, EC_MAXSLAVE %d EC_MAXBUF %d",
           CM_SLAVEINFO_ONLY ? "slaveinfo-only" : "slaveinfo + cyclic", ifname,
           (unsigned)sizeof(s_ctx), (unsigned)sizeof(s_iomap), EC_MAXSLAVE, EC_MAXBUF);
   app_log("options: identity policy %d (%d table entries), echo check %u, DC %d",
           (int)APP_ID_POLICY, APP_ID_TABLE_N, (unsigned)g_ecat.ctrl.echo_check, (int)APP_DC);
#if APP_ISR
   app_log("options: cycle in a timer interrupt (APP_ISR), wake-up %u us before the deadline, "
           "PD %d, mailbox test %u ms", (unsigned)APP_ISR_SPIN_US, (int)APP_PD, (unsigned)APP_ISR_SDO_MS);
#endif
   app_log_flush(200U);
   if (ecx_init(&s_ctx, ifname) <= 0)
   {
      app_log("ecx_init failed (no MAC / no link / TX guard)");
      fail(APP_ERR_INIT, APP_ST_ERROR);
      return APP_ERR_INIT;
   }

   set_state(APP_ST_CONFIG);
   n = ecx_config_init(&s_ctx);
   g_ecat.slavecount = s_ctx.slavecount;
   if (n <= 0)
   {
      app_log("no slaves found (ecx_config_init %d)", n);
      log_errors();
      ecx_close(&s_ctx);
      fail(APP_ERR_NO_SLAVES, APP_ST_ERROR);
      return APP_ERR_NO_SLAVES;
   }
   (void)id_check();

   grp = &s_ctx.grouplist[0];
#if !CM_SLAVEINFO_ONLY
   /* no automatic SAFE-OP request at the end of the mapping
    * (src/ec_config.c:1336-1345) with DC (SYNC0 has to be set up before
    * SAFE-OP) or when the identity check refused OP (APP_ID_POLICY=2: the
    * slaves are mapped for the slave list but stay in PRE-OP, so a wrong
    * device never gets its process data / watchdog switched on) */
   s_ctx.manualstatechange = (APP_DC || (g_ecat.id_refused != 0U)) ? 1 : 0;
#endif
   n = ecx_config_map_group(&s_ctx, s_iomap, 0);
#if !CM_SLAVEINFO_ONLY
   s_ctx.manualstatechange = 0;
#endif
   g_ecat.iomap_size = (uint32_t)n;
   g_ecat.obytes = grp->Obytes;
   g_ecat.ibytes = grp->Ibytes;
   g_ecat.nsegments = (uint32_t)grp->nsegments;
   if ((n < 0) || ((uint32_t)n > (uint32_t)sizeof(s_iomap)))
   {
      /* SOEM does not bound-check the IOmap: memory after it may be hit */
      app_log("IOmap needs %d bytes > %u: stop", n, (unsigned)sizeof(s_iomap));
      go_init_and_close();
      fail(APP_ERR_IOMAP, APP_ST_ERROR);
      return APP_ERR_IOMAP;
   }
   if (grp->nsegments == 0)
   {
      /* The mapping always ends with nsegments >= 1 (src/ec_config.c:1310);
       * 0 means ecx_config_check_segments() rejected it (a segment larger
       * than one frame, src/ec_config.c:1086-1105). It then returns 0 before
       * the SAFE-OP request (:1323-1325) but leaves outputsWKC/inputsWKC
       * set, so the cyclic part would expect a WKC while sending nothing. */
      app_log("process data does not fit in EC_MAXIOSEGMENTS=%d frames "
              "(outputsWKC %u inputsWKC %u): stop", EC_MAXIOSEGMENTS,
              (unsigned)grp->outputsWKC, (unsigned)grp->inputsWKC);
      go_init_and_close();
      fail(APP_ERR_IOMAP, APP_ST_ERROR);
      return APP_ERR_IOMAP;
   }
   if (((int)grp->nsegments + ((grp->blockLRW != 0) ? 1 : 0)) > EC_MAXBUF)
   {
      /* ecx_send_processdata() sends one frame per segment, one more when a
       * slave blocks LRW (LRD then LWR, src/ec_main.c:2559-2639), each with
       * its own index. More frames than EC_MAXBUF reuse an index still in
       * flight (ecx_getindex) and lose stack entries (ecx_pushindex,
       * src/ec_main.c:2456-2466): WKC and inputs would be wrong silently. */
      app_log("process data needs %d frames per cycle (%d segments%s) > EC_MAXBUF %d: stop",
              (int)grp->nsegments + ((grp->blockLRW != 0) ? 1 : 0), (int)grp->nsegments,
              (grp->blockLRW != 0) ? " + BlockLRW" : "", EC_MAXBUF);
      go_init_and_close();
      fail(APP_ERR_IOMAP, APP_ST_ERROR);
      return APP_ERR_IOMAP;
   }
#if APP_ISR
   if (((int)grp->nsegments + ((grp->blockLRW != 0) ? 1 : 0) + 1) > EC_MAXBUF)
   {
      /* phase B: a blocking call of the main loop (state check, 0x092C,
       * mailbox) has one frame of its own in flight while the interrupt
       * sends the process data: one index more than the polled loop */
      app_log("process data needs %d frames per cycle + 1 for the main loop > EC_MAXBUF %d: stop",
              (int)grp->nsegments + ((grp->blockLRW != 0) ? 1 : 0), EC_MAXBUF);
      go_init_and_close();
      fail(APP_ERR_IOMAP, APP_ST_ERROR);
      return APP_ERR_IOMAP;
   }
#endif
   ecx_configdc(&s_ctx);
   g_ecat.hasdc = s_ctx.slavelist[0].hasdc;
   log_errors();
   g_ecat.expected_wkc = (grp->outputsWKC * 2) + grp->inputsWKC;

#if !CM_SLAVEINFO_ONLY
   s_period = (uint64_t)g_ecat.ctrl.cycle_us * 1000ULL;
   if (s_period < 100000ULL)
   {
      s_period = 100000ULL; /* >= 100 us */
   }
#endif
#if APP_DC
   if (g_ecat.hasdc && !g_ecat.id_refused)
   {
      dc_setup();
      s_dc_on = 1;
#if APP_DC_REINIT
      dc_register_hooks();   /* after the mapping: only reconfigs call it */
#endif
      g_ecat.dc_enabled = 1U;
   }
   else
   {
      app_log("DC: %s", g_ecat.hasdc ? "skipped (identity check failed)" : "no DC slave");
   }
#endif

#if !CM_SLAVEINFO_ONLY
   if (g_ecat.id_refused)
   {
      app_log("identity check failed: slaves stay in PRE-OP (no SAFE-OP request)");
   }
   else
#endif
   {
#if APP_DC
      s_ctx.slavelist[0].state = EC_STATE_SAFE_OP;
      ecx_writestate(&s_ctx, 0);
#endif
      set_state(APP_ST_SAFEOP);
      ecx_statecheck(&s_ctx, 0, EC_STATE_SAFE_OP, EC_TIMEOUTSTATE * 3);
      g_ecat.all_safeop = (s_ctx.slavelist[0].state == EC_STATE_SAFE_OP) ? 1U : 0U;
      if (!g_ecat.all_safeop)
      {
         g_ecat.last_error = APP_ERR_NOT_SAFEOP;
         app_log("not all slaves reached SAFE-OP");
      }
   }
   ecx_readstate(&s_ctx);
   list_slaves();
   set_state(APP_ST_LISTED);
   echo_setup();

#if CM_SLAVEINFO_ONLY
   /* as upstream slaveinfo: leave the slaves where they are, close */
   if (g_ecat.id_refused)
   {
      g_ecat.last_error = APP_ERR_IDENTITY;
   }
   ecx_close(&s_ctx);
   set_state(APP_ST_DONE);
   app_log("slaveinfo done");
   return g_ecat.last_error;
#else
   if (g_ecat.id_refused)
   {
      app_log("identity check failed: OP refused (APP_ID_POLICY=2); slaves back to INIT");
      go_init_and_close();
      fail(APP_ERR_IDENTITY, APP_ST_ERROR);
      return APP_ERR_IDENTITY;
   }
   if (!g_ecat.all_safeop)
   {
      /* retry once like the cyclic check would: ACK / reconfigure */
      check_state();
   }
#if APP_ISR
   if (isr_prepare() == 0)        /* slow start-up work before OP */
   {
      request_op();
      cyclic_isr();
   }
#else
   request_op();
   cyclic_loop();
#endif
#if APP_PD
   pd_cm_stop();
#endif
   app_log("stop after %u cycles: wkc errors %u, overruns %u; requesting INIT",
           (unsigned)g_ecat.cycles, (unsigned)g_ecat.wkc_errors, (unsigned)g_ecat.overruns);
   go_init_and_close();
   set_state(APP_ST_STOPPED);
   return g_ecat.last_error;
#endif
}
