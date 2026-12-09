/*
 * ecat_pd_cm.c -- CM side of the CPU1 <-> CM process-data interface.
 * See ecat_pd_cm.h (behaviour) and common/ecat_pd_ipc.h (shared layout,
 * seqlock protocol). Platform independent; compiled into the CM image only
 * when the target asks for it (build/targets.py, ecat_cm_pd), and into the
 * host tests (cm/soem_port/test/host: test_pd.c, main_host.c).
 *
 * Cost per cycle (the copies are 32-bit word accesses to the MSGRAM):
 *   pd_cm_outputs: two IPC counter reads, a few header words, obytes/4
 *                  word reads + obytes byte stores, then a memcpy into the
 *                  IOmap only when CPU1 sent a new image;
 *   pd_cm_inputs:  ibytes/4 word writes, ~14 header words, one IPC flag write.
 */
#include <string.h>
#include "ecat_pd_cm.h"

/* The two shared blocks. On the CM they are bound into the message RAMs
 * (link/cm_pd_sections.cmd, NOINIT: they keep their content over a CM
 * reset, hence the magic / layout_gen / sequence checks). On the host
 * they are ordinary objects shared by the CM and "CPU1" test code. */
#if defined(__TI_ARM__)
#pragma DATA_SECTION(ecat_pd_cm, "ecat_pd_cm")
#pragma DATA_SECTION(ecat_pd_c1, "ecat_pd_c1")
#endif
volatile ecat_pd_cm_t ecat_pd_cm;     /* written by the CM only         */
volatile ecat_pd_c1_t ecat_pd_c1;     /* written by CPU1 only           */

volatile app_pd_t g_pd;

static struct
{
   uint32_t layout;          /* current layout_gen (0: none)               */
   uint32_t prev_layout;
   uint32_t obytes, ibytes;
   uint32_t in_seq;          /* last published input image                 */
   uint32_t out_seen;        /* last CPU1 out_seq read (consistent)        */
   uint32_t out_acc;         /* last CPU1 out_seq accepted into the IOmap  */
   uint32_t have;            /* 1: an accepted image exists                */
   uint32_t ever_owned;      /* CPU1 owned the outputs at least once       */
   uint32_t owner;           /* ECAT_PD_OWN_*                              */
   uint32_t new_this_cycle;
   uint64_t t_write;         /* CPU1 write time of the accepted image      */
   uint64_t last_new;        /* when the last image was accepted           */
   uint64_t timeout;         /* APP_PD_TIMEOUT_US in ticks                 */
   uint64_t t_send;
   uint32_t tpu;             /* ticks per us                               */
   uint32_t c1_hb, c1_os;    /* CPU1 heartbeat / out_seq last seen         */
   uint32_t c1_live;         /* 1: one of them moved since the layout      */
   uint64_t c1_seen;         /* when one of them last moved                */
   /* one-second window */
   uint32_t w_frames, w_new, w_reused, w_skipped, w_torn, w_age_n, w_lag_max;
   uint32_t w_age_min, w_age_max;
   uint64_t w_age_sum;
} s;

static uint8_t s_tmp[ECAT_PD_MAX_BYTES];   /* copy being read (may be torn) */
static uint8_t s_img[ECAT_PD_MAX_BYTES];   /* last accepted CPU1 image      */

static void set_owner(uint32_t owner);

/* ---------------------------------------------------------------------- */
const char *pd_cm_owner_name(uint32_t owner)
{
   switch (owner)
   {
   case ECAT_PD_OWN_APP:  return "app";
   case ECAT_PD_OWN_CPU1: return "cpu1";
   case ECAT_PD_OWN_HOLD: return "hold";
   case ECAT_PD_OWN_ZERO: return "zero";
   default:               return "?";
   }
}

static void win_reset(void)
{
   s.w_frames = 0U;
   s.w_new = 0U;
   s.w_reused = 0U;
   s.w_skipped = 0U;
   s.w_torn = 0U;
   s.w_age_n = 0U;
   s.w_lag_max = 0U;
   s.w_age_min = 0xFFFFFFFFUL;
   s.w_age_max = 0U;
   s.w_age_sum = 0U;
}

static void set_state(uint32_t st)
{
   ecat_pd_cm.state = st;
   g_pd.state = st;
}

void pd_cm_init(void)
{
   uint32_t i, prev = (s.layout != 0U) ? s.layout : s.prev_layout;

   memset((void *)&g_pd, 0, sizeof(g_pd));
   g_pd.policy = APP_PD_LOSS_POLICY;
   g_pd.timeout_us = APP_PD_TIMEOUT_US;
   g_pd.out_age_min = 0xFFFFFFFFUL;
   memset(&s, 0, sizeof(s));
   s.prev_layout = prev;
   win_reset();

   /* withdraw any layout a previous run left in the (NOINIT) block first */
   ecat_pd_cm.layout_gen = 0U;
   ECAT_PD_BARRIER();
   ecat_pd_cm.magic = ECAT_PD_CM_MAGIC;
   ecat_pd_cm.version = ECAT_PD_VERSION;
   set_state(ECAT_PD_ST_OFF);
   ecat_pd_cm.in_seq = 0U;
   ecat_pd_cm.owner = ECAT_PD_OWN_APP;
   ecat_pd_cm.out_seq_used = 0U;
   ecat_pd_cm.policy = g_pd.policy;
   ecat_pd_cm.timeout_us = g_pd.timeout_us;
   for (i = 0U; i < ECAT_PD_NBUF; i++)
   {
      ecat_pd_cm.in[i].seq_begin = 0U;
      ecat_pd_cm.in[i].seq_end = 0U;
   }
}

int pd_cm_layout(const ecat_pd_slave_t *tab, uint32_t n, uint32_t slavecount, uint32_t obytes,
                 uint32_t ibytes, uint32_t cycle_ns, int32_t expected_wkc)
{
   uint32_t i, k, gen;
   uint64_t t;

   s.tpu = app_pd_ticks_per_us();
   if (s.tpu == 0U)
   {
      s.tpu = 1U;
   }
   s.timeout = (uint64_t)g_pd.timeout_us * (uint64_t)s.tpu;

   /* layout_gen = 0 first: CPU1 never copies a half-written table */
   ecat_pd_cm.layout_gen = 0U;
   s.layout = 0U;
   g_pd.layout_gen = 0U;
   ECAT_PD_BARRIER();
   ecat_pd_cm.magic = ECAT_PD_CM_MAGIC;
   ecat_pd_cm.version = ECAT_PD_VERSION;
   ecat_pd_cm.slavecount = slavecount;
   ecat_pd_cm.obytes = obytes;
   ecat_pd_cm.ibytes = ibytes;
   ecat_pd_cm.cycle_ns = cycle_ns;
   ecat_pd_cm.expected_wkc = expected_wkc;
   ecat_pd_cm.ticks_per_us = s.tpu;
   ecat_pd_cm.in_seq = 0U;
   ecat_pd_cm.owner = ECAT_PD_OWN_APP;
   ecat_pd_cm.out_seq_used = 0U;
   ecat_pd_cm.policy = g_pd.policy;
   ecat_pd_cm.timeout_us = g_pd.timeout_us;
   for (i = 0U; i < ECAT_PD_NBUF; i++)
   {
      ecat_pd_cm.in[i].seq_begin = 0U;
      ecat_pd_cm.in[i].seq_end = 0U;
   }
   if ((obytes > ECAT_PD_MAX_BYTES) || (ibytes > ECAT_PD_MAX_BYTES))
   {
      set_state(ECAT_PD_ST_TOO_BIG);
      app_log("pd: process image O %u / I %u bytes > %u: CPU1 interface OFF", (unsigned)obytes,
              (unsigned)ibytes, (unsigned)ECAT_PD_MAX_BYTES);
      return 0;
   }
   for (i = 0U; i < ECAT_PD_MAX_SLAVES; i++)
   {
      volatile ecat_pd_slave_t *d = &ecat_pd_cm.slave[i];

      if (i < n)
      {
         const ecat_pd_slave_t *e = &tab[i];

         d->out_off = e->out_off;
         d->out_bits = e->out_bits;
         d->in_off = e->in_off;
         d->in_bits = e->in_bits;
         d->bitpos = e->bitpos;
         d->state = e->state;
         d->vendor = e->vendor;
         d->product = e->product;
         d->revision = e->revision;
         d->addr = e->addr;
         for (k = 0U; k < ECAT_PD_NAME_WORDS; k++)
         {
            d->name[k] = e->name[k];
         }
      }
      else
      {
         d->out_off = ECAT_PD_NO_OFFSET;
         d->out_bits = 0U;
         d->in_off = ECAT_PD_NO_OFFSET;
         d->in_bits = 0U;
         d->bitpos = 0U;
         d->state = 0U;
         d->vendor = 0U;
         d->product = 0U;
         d->revision = 0U;
         d->addr = 0U;
         for (k = 0U; k < ECAT_PD_NAME_WORDS; k++)
         {
            d->name[k] = 0U;
         }
      }
   }
   s.obytes = obytes;
   s.ibytes = ibytes;
   s.in_seq = 0U;
   s.have = 0U;
   s.ever_owned = 0U;
   set_owner(ECAT_PD_OWN_APP);   /* a new mapping: CPU1 must send new images */
   /* only images CPU1 publishes for this layout count as new */
   s.out_seen = ecat_pd_c1.out_seq;
   s.out_acc = 0U;
   /* CPU1 counts as attached only once its block moves (it is NOINIT) */
   s.c1_hb = ecat_pd_c1.heartbeat;
   s.c1_os = ecat_pd_c1.out_seq;
   s.c1_live = 0U;

   /* new generation: differs from the previous run's (it is derived from
    * the free-running counter) and from the previous layout of this run */
   t = app_pd_ticks();
   gen = (uint32_t)t | 1U;
   if ((gen == s.prev_layout) || (gen == ecat_pd_c1.layout_ack))
   {
      gen += 2U;
   }
   ECAT_PD_BARRIER();
   ecat_pd_cm.layout_gen = gen;
   s.layout = gen;
   s.prev_layout = gen;
   g_pd.layout_gen = gen;
   ecat_pd_cm.heartbeat++;
   set_state(ECAT_PD_ST_LAYOUT);
   win_reset();
   app_log("pd: layout 0x%08x: %u slave(s), O %u I %u bytes, cycle %u ns; CPU1 timeout %u us, "
           "loss policy %s, IPC flag 0x%x %s",
           (unsigned)gen, (unsigned)slavecount, (unsigned)obytes, (unsigned)ibytes, (unsigned)cycle_ns,
           (unsigned)g_pd.timeout_us,
           (g_pd.policy == APP_PD_LOSS_HOLD) ? "hold" : ((g_pd.policy == APP_PD_LOSS_ZERO) ? "zero" : "app"),
           (unsigned)ECAT_PD_IPC_FLAG, APP_PD_NOTIFY ? "on" : "off");
   for (i = 0U; (i < n) && (i < ECAT_PD_MAX_SLAVES); i++)
   {
      if ((tab[i].out_bits != 0U) || (tab[i].in_bits != 0U))
      {
         app_log("pd: slave %u: out off %d bits %u.%u, in off %d bits %u.%u", (unsigned)(i + 1U),
                 (tab[i].out_off == ECAT_PD_NO_OFFSET) ? -1 : (int)tab[i].out_off, (unsigned)tab[i].out_bits,
                 (unsigned)(tab[i].bitpos & 7U),
                 (tab[i].in_off == ECAT_PD_NO_OFFSET) ? -1 : (int)tab[i].in_off, (unsigned)tab[i].in_bits,
                 (unsigned)((tab[i].bitpos >> 8) & 7U));
      }
   }
   return 1;
}

/* consistent copy of CPU1 output image seq (data -> s_tmp) */
static int read_out(uint32_t seq, uint32_t nbytes, uint32_t *layout, uint32_t *nb, uint64_t *t_write)
{
   volatile const ecat_pd_out_t *b = &ecat_pd_c1.out[seq % ECAT_PD_NBUF];
   uint32_t i, w, nw = (nbytes + 3U) / 4U;

   if (b->seq_end != seq)
   {
      return 0;                  /* already reused for a newer image      */
   }
   ECAT_PD_BARRIER();
   *layout = b->layout;
   *nb = b->nbytes;
   *t_write = ((uint64_t)b->t_write_hi << 32) | (uint64_t)b->t_write_lo;
   for (i = 0U; i < nw; i++)
   {
      w = b->data[i];
      s_tmp[4U * i] = (uint8_t)(w & 0xFFU);
      s_tmp[(4U * i) + 1U] = (uint8_t)((w >> 8) & 0xFFU);
      s_tmp[(4U * i) + 2U] = (uint8_t)((w >> 16) & 0xFFU);
      s_tmp[(4U * i) + 3U] = (uint8_t)(w >> 24);
   }
   ECAT_PD_BARRIER();
   return b->seq_begin == seq;
}

static void set_owner(uint32_t owner)
{
   if (owner != s.owner)
   {
      g_pd.owner_changes++;
      if (owner == ECAT_PD_OWN_CPU1)
      {
         g_pd.takeovers++;
      }
      else if (s.owner == ECAT_PD_OWN_CPU1)
      {
         g_pd.losses++;
      }
      else
      {
      }
      s.owner = owner;
      g_pd.owner = owner;
   }
}

int pd_cm_outputs(uint8_t *out, uint32_t obytes)
{
   uint64_t now, t_write = 0U;
   uint32_t seq, tries, layout = 0U, nb = 0U, attached, d, dt, hb, os;
   int ok = 0, fresh;

   now = app_pd_ticks();
   s.new_this_cycle = 0U;
   if ((s.layout == 0U) || (obytes != s.obytes))
   {
      return 0;                  /* interface off: app owns the outputs   */
   }
   /* CPU1 alive: its heartbeat (every tick, ecat_pd_cpu1_begin) or its
    * out_seq moved within the timeout. magic / version / ctrl alone may
    * be left over from an earlier CPU1 image (NOINIT message RAM). */
   hb = ecat_pd_c1.heartbeat;
   os = ecat_pd_c1.out_seq;
   if ((hb != s.c1_hb) || (os != s.c1_os))
   {
      s.c1_hb = hb;
      s.c1_os = os;
      s.c1_seen = now;
      s.c1_live = 1U;
   }
   attached = ((ecat_pd_c1.magic == ECAT_PD_C1_MAGIC) && (ecat_pd_c1.version == ECAT_PD_VERSION) &&
               ((ecat_pd_c1.ctrl & ECAT_PD_C1C_OUTPUTS) != 0U))
                 ? 1U
                 : 0U;
   if (attached && ((s.c1_live == 0U) || ((now - s.c1_seen) > s.timeout)))
   {
      attached = 0U;
      g_pd.c1_stale++;
   }
   g_pd.c1_attached = attached;
   if (!attached)
   {
      s.have = 0U;               /* to take the outputs back, CPU1 must send
                                    a new image after re-enabling them     */
   }
   else
   {
      for (tries = 0U; tries < APP_PD_READ_TRIES; tries++)
      {
         seq = ecat_pd_c1.out_seq;
         if ((seq == 0U) || (seq == s.out_seen))
         {
            ok = -1;             /* nothing new                           */
            break;
         }
         if (read_out(seq, obytes, &layout, &nb, &t_write))
         {
            ok = 1;
            break;
         }
         g_pd.out_retries++;
      }
      if (ok == 0)
      {
         g_pd.out_torn++;
         s.w_torn++;
      }
      else if (ok == 1)
      {
         d = seq - s.out_seen;   /* images CPU1 published since the last read */
         s.out_seen = seq;
         if ((s.out_acc != 0U) && (d > 1U) && (d < 0x10000U))
         {
            g_pd.out_skipped += d - 1U;
            s.w_skipped += d - 1U;
         }
         if (layout != s.layout)
         {
            g_pd.out_layout_mismatch++;
         }
         else if (nb < obytes)
         {
            g_pd.out_short++;
         }
         else
         {
            memcpy(s_img, s_tmp, obytes);
            s.out_acc = seq;
            s.have = 1U;
            s.t_write = t_write;
            s.last_new = now;
            s.new_this_cycle = 1U;
         }
      }
      else
      {
      }
   }

   fresh = attached && s.have && ((now - s.last_new) <= s.timeout);
   if (fresh)
   {
      set_owner(ECAT_PD_OWN_CPU1);
      s.ever_owned = 1U;
   }
   else if (s.ever_owned)
   {
      switch (g_pd.policy)
      {
      case APP_PD_LOSS_HOLD:
         set_owner(ECAT_PD_OWN_HOLD);
         break;
      case APP_PD_LOSS_ZERO:
         set_owner(ECAT_PD_OWN_ZERO);
         break;
      default:
         if (s.owner != ECAT_PD_OWN_APP)
         {
            memset(out, 0, obytes);
         }
         set_owner(ECAT_PD_OWN_APP);
         break;
      }
   }
   else
   {
      set_owner(ECAT_PD_OWN_APP);
   }
   /* the output bytes of this frame, every cycle (SOEM overwrites the
    * output image with each returned LRW segment, see ecat_pd_cm.h) */
   if ((s.owner == ECAT_PD_OWN_CPU1) || (s.owner == ECAT_PD_OWN_HOLD))
   {
      memcpy(out, s_img, obytes);
   }
   else if (s.owner == ECAT_PD_OWN_ZERO)
   {
      memset(out, 0, obytes);
   }
   else
   {
   }

   s.w_frames++;
   if (s.owner == ECAT_PD_OWN_CPU1)
   {
      if (s.new_this_cycle)
      {
         g_pd.out_new++;
         s.w_new++;
      }
      else
      {
         g_pd.out_reused++;
         s.w_reused++;
      }
   }
   g_pd.out_seq_used = ((s.owner == ECAT_PD_OWN_CPU1) || (s.owner == ECAT_PD_OWN_HOLD)) ? s.out_acc : 0U;

   dt = (uint32_t)(app_pd_ticks() - now);
   if (dt > g_pd.out_exec_max)
   {
      g_pd.out_exec_max = dt;
   }
   return (s.owner == ECAT_PD_OWN_APP) ? 0 : 1;
}

void pd_cm_mark_send(void)
{
   s.t_send = app_pd_ticks();    /* the frame leaves right after this     */
   if ((s.layout != 0U) && (s.owner == ECAT_PD_OWN_CPU1))
   {
      /* output latency: CPU1 finished the image -> frame sent */
      uint64_t a64 = s.t_send - s.t_write;
      uint32_t a = (a64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFUL : (uint32_t)a64;

      if (a < g_pd.out_age_min) g_pd.out_age_min = a;
      if (a > g_pd.out_age_max) g_pd.out_age_max = a;
      g_pd.out_age_sum += a;
      g_pd.out_age_n++;
      if (a < s.w_age_min) s.w_age_min = a;
      if (a > s.w_age_max) s.w_age_max = a;
      s.w_age_sum += a;
      s.w_age_n++;
   }
}

void pd_cm_inputs(const uint8_t *in, uint32_t ibytes, uint32_t cycle, int32_t wkc, uint32_t flags,
                  int64_t dctime)
{
   volatile ecat_pd_in_t *b;
   uint32_t seq, i, k, w, nw, lag;
   uint64_t t0, t;

   if ((s.layout == 0U) || (ibytes != s.ibytes))
   {
      return;
   }
   t0 = app_pd_ticks();
   if (s.owner == ECAT_PD_OWN_CPU1)
   {
      flags |= ECAT_PD_IF_OUT_CPU1;
   }
   seq = ECAT_PD_SEQ_NEXT(s.in_seq);
   b = &ecat_pd_cm.in[seq % ECAT_PD_NBUF];
   b->seq_begin = seq;
   ECAT_PD_BARRIER();
   b->cycle = cycle;
   b->wkc = wkc;
   b->flags = flags;
   b->out_seq = g_pd.out_seq_used;
   b->t_send_lo = (uint32_t)s.t_send;
   b->t_send_hi = (uint32_t)(s.t_send >> 32);
   b->dc_lo = (uint32_t)(uint64_t)dctime;
   b->dc_hi = (uint32_t)((uint64_t)dctime >> 32);
   nw = (ibytes + 3U) / 4U;
   for (i = 0U; i < nw; i++)
   {
      w = 0U;
      for (k = 0U; k < 4U; k++)
      {
         if (((4U * i) + k) < ibytes)
         {
            w |= (uint32_t)in[(4U * i) + k] << (8U * k);
         }
      }
      b->data[i] = w;
   }
   t = app_pd_ticks();
   b->t_pub_lo = (uint32_t)t;
   b->t_pub_hi = (uint32_t)(t >> 32);
   ECAT_PD_BARRIER();
   b->seq_end = seq;
   ECAT_PD_BARRIER();
   ecat_pd_cm.in_seq = seq;
   s.in_seq = seq;
   ecat_pd_cm.owner = s.owner;
   ecat_pd_cm.out_seq_used = g_pd.out_seq_used;
   ecat_pd_cm.heartbeat++;
   if (ecat_pd_cm.state != ECAT_PD_ST_CYCLIC)
   {
      set_state(ECAT_PD_ST_CYCLIC);
   }
   g_pd.in_pub++;
#if APP_PD_NOTIFY
   if (app_pd_notify())
   {
      g_pd.notify_busy++;
   }
#endif
   if (g_pd.c1_attached)
   {
      /* how many images CPU1 is behind (it reads once per control tick) */
      lag = seq - ecat_pd_c1.in_seq_read;
      if (lag < 0x10000U)
      {
         if (lag > g_pd.c1_lag_max) g_pd.c1_lag_max = lag;
         if (lag > s.w_lag_max) s.w_lag_max = lag;
      }
   }
   w = (uint32_t)(app_pd_ticks() - t0);
   if (w > g_pd.in_exec_max)
   {
      g_pd.in_exec_max = w;
   }
}

void pd_cm_stop(void)
{
   if (s.layout != 0U)
   {
      set_state(ECAT_PD_ST_STOPPED);
   }
   s.owner = ECAT_PD_OWN_APP;
   g_pd.owner = ECAT_PD_OWN_APP;
   ecat_pd_cm.owner = ECAT_PD_OWN_APP;
}

static uint32_t ticks_to_us(uint32_t t)
{
   return (s.tpu != 0U) ? (t / s.tpu) : t;
}

void pd_cm_second(void)
{
   g_pd.sec_frames = s.w_frames;
   g_pd.sec_new = s.w_new;
   g_pd.sec_reused = s.w_reused;
   g_pd.sec_skipped = s.w_skipped;
   g_pd.sec_torn = s.w_torn;
   g_pd.sec_c1_lag_max = s.w_lag_max;
   if (s.w_age_n != 0U)
   {
      g_pd.sec_age_min_us = ticks_to_us(s.w_age_min);
      g_pd.sec_age_max_us = ticks_to_us(s.w_age_max);
      g_pd.sec_age_avg_us = ticks_to_us((uint32_t)(s.w_age_sum / s.w_age_n));
   }
   else
   {
      g_pd.sec_age_min_us = 0U;
      g_pd.sec_age_max_us = 0U;
      g_pd.sec_age_avg_us = 0U;
   }
   win_reset();
}

void pd_cm_log(void)
{
   uint32_t tpu = (s.tpu != 0U) ? s.tpu : 1U;

   app_log("pd: owner %s (chg %u lost %u) c1 %s | out new %u reuse %u skip %u torn %u | age %u/%u/%u us "
           "(cpu1 write -> send) | in pub %u c1 behind max %u notify-busy %u | lay-mism %u | cost %u/%u ns",
           pd_cm_owner_name(g_pd.owner), (unsigned)g_pd.owner_changes, (unsigned)g_pd.losses,
           g_pd.c1_attached ? "attached" : "absent", (unsigned)g_pd.sec_new, (unsigned)g_pd.sec_reused,
           (unsigned)g_pd.sec_skipped, (unsigned)g_pd.sec_torn, (unsigned)g_pd.sec_age_min_us,
           (unsigned)g_pd.sec_age_avg_us, (unsigned)g_pd.sec_age_max_us, (unsigned)g_pd.in_pub,
           (unsigned)g_pd.sec_c1_lag_max, (unsigned)g_pd.notify_busy, (unsigned)g_pd.out_layout_mismatch,
           (unsigned)(((uint64_t)g_pd.out_exec_max * 1000U) / tpu),
           (unsigned)(((uint64_t)g_pd.in_exec_max * 1000U) / tpu));
}
