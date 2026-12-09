/*
 * ecat_pd_demo.c -- CPU1 demo control loop for the CM master's process
 * data. See ecat_pd_demo.h. ecat_pd_demo_step() and ecat_pd_demo_line()
 * are platform independent (the host test runs them in a thread); the
 * trigger (timer / IPC interrupt) and the SCI line output are C28x only.
 */
#include <stdint.h>
#include "ecat_pd_ipc.h"
#include "ecat_pd_cpu1.h"
#include "ecat_pd_demo.h"

volatile ecat_pd_demo_stats_t g_pd_demo;

#define RING        16U                 /* out_seq -> tick, for the frame lag */
#define CNT_MAX_STEP 4U                 /* slave counter step above = jump    */

static uint32_t s_tick;
static uint32_t s_layout;               /* layout the slave lookup is for    */
static uint32_t s_slave, s_out_off, s_in_off;
static uint32_t s_written;              /* ticks with our pattern published   */
static uint16_t s_seen_ok, s_have_cnt, s_last_cnt;
static uint32_t s_same_run;
static uint32_t s_ring_seq[RING], s_ring_tick[RING];

/* window of the current log period (tick side) */
static uint32_t s_w_ticks, s_w_nolay;
static uint32_t s_w_age_min, s_w_age_max, s_w_wire_min, s_w_wire_max, s_w_exec_max;

/* hand-over to the log side: written by the tick only while !s_snap_ready */
typedef struct
{
    ecat_pd_demo_stats_t tot;           /* lifetime counters at window end    */
    uint32_t age_min, age_max, wire_min, wire_max, exec_max;   /* window     */
    uint32_t no_layout_all;             /* 1: no layout during the window     */
} snap_t;
static snap_t s_snap;
static volatile uint16_t s_snap_ready;
static ecat_pd_demo_stats_t s_prev;     /* log side: previous snapshot        */
static uint16_t s_line_no;

/* ---------------------------------------------------------------------- */
static uint32_t sat32(uint64_t v)
{
    return((v > 0xFFFFFFFFULL) ? 0xFFFFFFFFUL : (uint32_t)v);
}

static void w_reset(void)
{
    s_w_ticks = 0UL;
    s_w_nolay = 0UL;
    s_w_age_min = 0xFFFFFFFFUL;
    s_w_age_max = 0UL;
    s_w_wire_min = 0xFFFFFFFFUL;
    s_w_wire_max = 0UL;
    s_w_exec_max = 0UL;
}

static void slave_lookup(const ecat_pd_layout_t *lay)
{
    uint32_t n = ecat_pd_cpu1_find_slave(ECAT_PD_DEMO_NAME, ECAT_PD_DEMO_OBITS, ECAT_PD_DEMO_IBITS);

    s_layout = lay->gen;
    s_slave = 0UL;
    /* byte-aligned slaves only (the words are 16-bit accesses) */
    if((0UL != n) && (0UL == (lay->slave[n - 1UL].bitpos & 0x0707UL)) &&
       (ECAT_PD_NO_OFFSET != lay->slave[n - 1UL].out_off) && (ECAT_PD_NO_OFFSET != lay->slave[n - 1UL].in_off))
    {
        s_slave = n;
        s_out_off = lay->slave[n - 1UL].out_off;
        s_in_off = lay->slave[n - 1UL].in_off;
    }
    s_written = 0UL;
    s_seen_ok = 0U;
    s_have_cnt = 0U;
    s_same_run = 0UL;
    g_pd_demo.slave = s_slave;
    g_pd_demo.out_off = s_out_off;
    g_pd_demo.in_off = s_in_off;
    /* CPU1 takes the outputs only when it has something to drive */
    ecat_pd_cpu1_enable_outputs((0UL != s_slave) ? 1U : 0U);
}

static void check_echo(void)
{
    uint16_t cnt = ecat_pd_cpu1_in_u16(s_in_off);
    uint16_t echo = ecat_pd_cpu1_in_u16(s_in_off + 2UL);
    uint16_t d, lag;
    uint16_t written;

    /* the slave's own counter (PDI side / simulator) */
    if(0U != s_have_cnt)
    {
        d = (uint16_t)(cnt - s_last_cnt);
        if(0U == d)
        {
            g_pd_demo.cnt_same++;
            s_same_run++;
            if(s_same_run > g_pd_demo.cnt_same_run_max)
            {
                g_pd_demo.cnt_same_run_max = s_same_run;
            }
        }
        else
        {
            s_same_run = 0UL;
            if(d > CNT_MAX_STEP)
            {
                g_pd_demo.cnt_jumps++;
            }
            else
            {
                g_pd_demo.cnt_adv++;
            }
        }
    }
    s_last_cnt = cnt;
    s_have_cnt = 1U;

    /* echo of our tick number: this tick has not written yet, so a value we
     * wrote k ticks ago comes back as lag k >= 1 */
    lag = (uint16_t)((uint16_t)s_tick - echo);
    written = ((lag >= 1U) && ((uint32_t)lag <= s_written)) ? 1U : 0U;
    if((0U != written) && (lag <= ECAT_PD_DEMO_MAX_LAG))
    {
        g_pd_demo.echo_ok++;
        g_pd_demo.lag_hist[lag]++;
        s_seen_ok = 1U;
    }
    else if((0U == s_seen_ok) && (s_written <= ECAT_PD_DEMO_WARMUP))
    {
        g_pd_demo.echo_warmup++;          /* e.g. the master's own pattern  */
    }
    else if((0U != written) && (lag <= ECAT_PD_DEMO_STALE_MAX))
    {
        g_pd_demo.echo_stale++;
        g_pd_demo.lag_hist[ECAT_PD_DEMO_MAX_LAG + 1U]++;
    }
    else
    {
        g_pd_demo.echo_mismatch++;
        g_pd_demo.lag_hist[0]++;
    }
}

/* the control law of one tick: inputs -> checks -> outputs */
static void tick_body(void)
{
    const ecat_pd_layout_t *lay;
    const ecat_pd_in_info_t *in;
    uint32_t a, k, seq, lagf;
    uint16_t c;
    int16_t r;

    r = ecat_pd_cpu1_begin();
    lay = ecat_pd_cpu1_layout();
    if(0 == lay)
    {
        g_pd_demo.no_layout++;
        s_w_nolay++;
        if(0UL != s_layout)
        {
            s_layout = 0UL;
            s_slave = 0UL;
            g_pd_demo.slave = 0UL;
        }
    }
    else
    {
        if(lay->gen != s_layout)
        {
            slave_lookup(lay);
        }
        if(ECAT_PD_RD_NEW == r)
        {
            in = ecat_pd_cpu1_in_info();
            g_pd_demo.in_new++;
            g_pd_demo.in_missed += in->missed;
            a = sat32(in->t_read - in->t_pub);
            if(a < g_pd_demo.age_min) g_pd_demo.age_min = a;
            if(a > g_pd_demo.age_max) g_pd_demo.age_max = a;
            if(a < s_w_age_min) s_w_age_min = a;
            if(a > s_w_age_max) s_w_age_max = a;
            a = sat32(in->t_read - in->t_send);
            if(a < g_pd_demo.wire_min) g_pd_demo.wire_min = a;
            if(a > g_pd_demo.wire_max) g_pd_demo.wire_max = a;
            if(a < s_w_wire_min) s_w_wire_min = a;
            if(a > s_w_wire_max) s_w_wire_max = a;
            if(0UL != (in->flags & ECAT_PD_IF_OUT_CPU1))
            {
                g_pd_demo.owner_cpu1++;
                k = in->out_seq % RING;
                if(s_ring_seq[k] == in->out_seq)
                {
                    lagf = s_tick - s_ring_tick[k];
                    g_pd_demo.frame_hist[(lagf <= ECAT_PD_DEMO_MAX_LAG) ? lagf : (ECAT_PD_DEMO_MAX_LAG + 1UL)]++;
                }
            }
            else if(0UL != s_slave)
            {
                /* this frame carried the master's own outputs (CPU1 not
                 * owner yet, or lost: APP_PD_LOSS_POLICY): what the slave
                 * echoes is not ours; start over with the warm-up */
                g_pd_demo.foreign++;
                s_written = 0UL;
                s_seen_ok = 0U;
                s_have_cnt = 0U;
            }
            else
            {
            }
            if(0UL == (in->flags & ECAT_PD_IF_VALID))
            {
                g_pd_demo.in_invalid++;
            }
            else if(0UL == (in->flags & ECAT_PD_IF_OP))
            {
                /* WKC complete, but the master has not confirmed every
                 * slave in OP (state check pending): in SAFE-OP the slave
                 * does not apply the outputs; start over afterwards */
                g_pd_demo.not_op++;
                s_written = 0UL;
                s_seen_ok = 0U;
                s_have_cnt = 0U;
            }
            else if((0UL != s_slave) && (0UL != (in->flags & ECAT_PD_IF_OUT_CPU1)))
            {
                check_echo();
            }
            else
            {
            }
        }
        else if(ECAT_PD_RD_SAME == r)
        {
            g_pd_demo.in_same++;
        }
        else
        {
            g_pd_demo.in_busy++;
        }

        if(0UL != s_slave)
        {
            c = (uint16_t)s_tick;
            ecat_pd_cpu1_out_u16(s_out_off, c);
            ecat_pd_cpu1_out_u16(s_out_off + 2UL, (uint16_t)~c);
        }
        if(0U != ecat_pd_cpu1_end())
        {
            g_pd_demo.published++;
            seq = ecat_pd_cpu1_out_seq();
            s_ring_seq[seq % RING] = seq;
            s_ring_tick[seq % RING] = s_tick;
            if(0UL != s_slave)
            {
                s_written++;
            }
        }
    }
}

void ecat_pd_demo_step(void)
{
    uint64_t t0 = ecat_pd_cpu1_ticks();
    uint32_t a;

    s_tick++;
    g_pd_demo.ticks = s_tick;
    s_w_ticks++;
#if ECAT_PD_DEMO_PAUSE_AT > 0
    if((s_tick >= ECAT_PD_DEMO_PAUSE_AT) && (s_tick < (ECAT_PD_DEMO_PAUSE_AT + ECAT_PD_DEMO_PAUSE_TICKS)))
    {
        g_pd_demo.paused++;              /* control loop "dead": no begin, */
    }                                    /* no end, no heartbeat           */
    else
#endif
    {
        tick_body();
    }

    a = sat32(ecat_pd_cpu1_ticks() - t0);
    if(a > g_pd_demo.exec_max) g_pd_demo.exec_max = a;
    if(a > s_w_exec_max) s_w_exec_max = a;

    if(s_w_ticks >= ECAT_PD_DEMO_TICKS_PER_LOG)
    {
        if(0U == s_snap_ready)
        {
            s_snap.tot = g_pd_demo;
            s_snap.age_min = s_w_age_min;
            s_snap.age_max = s_w_age_max;
            s_snap.wire_min = s_w_wire_min;
            s_snap.wire_max = s_w_wire_max;
            s_snap.exec_max = s_w_exec_max;
            s_snap.no_layout_all = (s_w_nolay >= s_w_ticks) ? 1UL : 0UL;
            s_snap_ready = 1U;
        }
        w_reset();
    }
}

void ecat_pd_demo_init(void)
{
    uint16_t k;

    for(k = 0U; k < ECAT_PD_DEMO_BINS; k++)
    {
        g_pd_demo.frame_hist[k] = 0UL;
        g_pd_demo.lag_hist[k] = 0UL;
    }
    g_pd_demo.age_min = 0xFFFFFFFFUL;
    g_pd_demo.wire_min = 0xFFFFFFFFUL;
    w_reset();
    ecat_pd_cpu1_init(ECAT_PD_DEMO_PERIOD_US * 1000UL);
}

/* ---------------------------------------------------------------------- */
/* log lines (main context)                                                */
/* ---------------------------------------------------------------------- */
static uint16_t put_s(char *b, uint16_t p, uint16_t size, const char *s)
{
    while(('\0' != *s) && ((p + 2U) < size))     /* room for '\n' + '\0' */
    {
        b[p++] = *s++;
    }
    b[p] = '\0';
    return(p);
}

static uint16_t put_u(char *b, uint16_t p, uint16_t size, uint32_t v)
{
    char t[11];
    uint16_t n = 0U;

    do
    {
        t[n++] = (char)('0' + (char)(v % 10UL));
        v /= 10UL;
    }
    while((0UL != v) && (n < 10U));
    while((n > 0U) && ((p + 2U) < size))
    {
        b[p++] = t[--n];
    }
    b[p] = '\0';
    return(p);
}

static uint16_t put_us(char *b, uint16_t p, uint16_t size, uint32_t ticks)
{
    return(put_u(b, p, size, (0xFFFFFFFFUL == ticks) ? 0UL : ecat_pd_cpu1_ticks_to_us(ticks)));
}

/* " k:n" for every bin that grew; bin 0 "x", last bin ">10" */
static uint16_t put_hist(char *b, uint16_t p, uint16_t size, const uint32_t *now, const uint32_t *prev)
{
    uint16_t k, any = 0U;
    uint32_t d;

    for(k = 0U; k < ECAT_PD_DEMO_BINS; k++)
    {
        d = now[k] - prev[k];
        if(0UL == d)
        {
            continue;
        }
        any = 1U;
        if(0U == k)
        {
            p = put_s(b, p, size, " x");
        }
        else if((ECAT_PD_DEMO_MAX_LAG + 1U) == k)
        {
            p = put_s(b, p, size, " >");
            p = put_u(b, p, size, ECAT_PD_DEMO_MAX_LAG);
        }
        else
        {
            p = put_s(b, p, size, " ");
            p = put_u(b, p, size, k);
        }
        p = put_s(b, p, size, ":");
        p = put_u(b, p, size, d);
    }
    if(0U == any)
    {
        p = put_s(b, p, size, " -");
    }
    return(p);
}

#define DELTA(f)   (s_snap.tot.f - s_prev.f)

uint16_t ecat_pd_demo_line(char *b, uint16_t size)
{
    uint16_t p = 0U;
    uint32_t h0[ECAT_PD_DEMO_BINS], h1[ECAT_PD_DEMO_BINS];
    uint16_t k;

    if((0U == s_snap_ready) || (size < 16U))
    {
        return(0U);
    }
    if(0U == s_line_no)
    {
        p = put_s(b, p, size, "C1: pd tick ");
        p = put_u(b, p, size, s_snap.tot.ticks);
        if(0UL != s_snap.no_layout_all)
        {
            p = put_s(b, p, size, ": no master layout yet (CM not cyclic)");
            s_line_no = 2U;               /* no second line             */
        }
        else
        {
            p = put_s(b, p, size, " slave ");
            p = put_u(b, p, size, s_snap.tot.slave);
            p = put_s(b, p, size, " | in new ");
            p = put_u(b, p, size, DELTA(in_new));
            p = put_s(b, p, size, " same ");
            p = put_u(b, p, size, DELTA(in_same));
            p = put_s(b, p, size, " miss ");
            p = put_u(b, p, size, DELTA(in_missed));
            p = put_s(b, p, size, " busy ");
            p = put_u(b, p, size, DELTA(in_busy));
            p = put_s(b, p, size, " inval ");
            p = put_u(b, p, size, DELTA(in_invalid));
            p = put_s(b, p, size, " c1-frames ");
            p = put_u(b, p, size, DELTA(owner_cpu1));
            p = put_s(b, p, size, " | pub->read ");
            p = put_us(b, p, size, s_snap.age_min);
            p = put_s(b, p, size, "..");
            p = put_us(b, p, size, s_snap.age_max);
            p = put_s(b, p, size, " send->read ");
            p = put_us(b, p, size, s_snap.wire_min);
            p = put_s(b, p, size, "..");
            p = put_us(b, p, size, s_snap.wire_max);
            p = put_s(b, p, size, " us exec ");
            p = put_us(b, p, size, s_snap.exec_max);
            p = put_s(b, p, size, " us");
            if(0UL != DELTA(paused))
            {
                p = put_s(b, p, size, " PAUSED ");
                p = put_u(b, p, size, DELTA(paused));
            }
            p = put_s(b, p, size, " | frame lag");
            for(k = 0U; k < ECAT_PD_DEMO_BINS; k++)
            {
                h0[k] = s_snap.tot.frame_hist[k];
                h1[k] = s_prev.frame_hist[k];
            }
            p = put_hist(b, p, size, h0, h1);
            s_line_no = 1U;
        }
    }
    else
    {
        p = put_s(b, p, size, "C1: pd echo s");
        p = put_u(b, p, size, s_snap.tot.slave);
        p = put_s(b, p, size, " ok ");
        p = put_u(b, p, size, DELTA(echo_ok));
        p = put_s(b, p, size, " stale ");
        p = put_u(b, p, size, DELTA(echo_stale));
        p = put_s(b, p, size, " mism ");
        p = put_u(b, p, size, DELTA(echo_mismatch));
        p = put_s(b, p, size, " warm ");
        p = put_u(b, p, size, DELTA(echo_warmup));
        p = put_s(b, p, size, " foreign ");
        p = put_u(b, p, size, DELTA(foreign));
        p = put_s(b, p, size, " notop ");
        p = put_u(b, p, size, DELTA(not_op));
        p = put_s(b, p, size, " | lag");
        for(k = 0U; k < ECAT_PD_DEMO_BINS; k++)
        {
            h0[k] = s_snap.tot.lag_hist[k];
            h1[k] = s_prev.lag_hist[k];
        }
        p = put_hist(b, p, size, h0, h1);
        p = put_s(b, p, size, " | cnt +");
        p = put_u(b, p, size, DELTA(cnt_adv));
        p = put_s(b, p, size, " =");
        p = put_u(b, p, size, DELTA(cnt_same));
        p = put_s(b, p, size, " jump ");
        p = put_u(b, p, size, DELTA(cnt_jumps));
        p = put_s(b, p, size, " run ");
        p = put_u(b, p, size, s_snap.tot.cnt_same_run_max);
        s_line_no = 2U;
    }
    b[p++] = '\n';
    b[p] = '\0';
    if(s_line_no >= 2U)
    {
        s_prev = s_snap.tot;
        s_line_no = 0U;
        s_snap_ready = 0U;                /* the tick may fill it again  */
    }
    return(p);
}

/* ---------------------------------------------------------------------- */
/* C28x: trigger + SCI output                                              */
/* ---------------------------------------------------------------------- */
#if defined(__TMS320C28XX__)
#include "driverlib.h"
#include "device.h"
#include "ecat_cpu1.h"

#if ECAT_PD_DEMO_TRIGGER
__interrupt void ecat_pd_demo_ipc_isr(void);
__interrupt void ecat_pd_demo_ipc_isr(void)
{
    /* one tick per published input image (the CM sets the flag after it) */
    IPC_ackFlagRtoL(IPC_CPU1_L_CM_R, ECAT_PD_IPC_FLAG);
    ecat_pd_demo_step();
    Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP11);
}
#else
__interrupt void ecat_pd_demo_timer_isr(void);
__interrupt void ecat_pd_demo_timer_isr(void)
{
    ecat_pd_demo_step();
    Interrupt_clearACKGroup(INTERRUPT_ACK_GROUP1);
}
#endif

void ecat_pd_demo_start(void)
{
    ecat_pd_demo_init();
#if ECAT_PD_DEMO_TRIGGER
    IPC_ackFlagRtoL(IPC_CPU1_L_CM_R, ECAT_PD_IPC_FLAG);   /* a stale one */
    Interrupt_register(INT_CMTOCPUXIPC4, &ecat_pd_demo_ipc_isr);
    Interrupt_enable(INT_CMTOCPUXIPC4);
#else
    /* as C2000Ware examples/c28x/timer/timer_ex1_cputimers.c */
    Interrupt_register(INT_TIMER0, &ecat_pd_demo_timer_isr);
    CPUTimer_setPeriod(CPUTIMER0_BASE,
                       ((DEVICE_SYSCLK_FREQ / 1000000UL) * ECAT_PD_DEMO_PERIOD_US) - 1UL);
    CPUTimer_setPreScaler(CPUTIMER0_BASE, 0U);
    CPUTimer_stopTimer(CPUTIMER0_BASE);
    CPUTimer_reloadTimerCounter(CPUTIMER0_BASE);
    CPUTimer_setEmulationMode(CPUTIMER0_BASE, CPUTIMER_EMULATIONMODE_STOPAFTERNEXTDECREMENT);
    CPUTimer_clearOverflowFlag(CPUTIMER0_BASE);
    CPUTimer_enableInterrupt(CPUTIMER0_BASE);
    Interrupt_enable(INT_TIMER0);
    CPUTimer_startTimer(CPUTIMER0_BASE);
#endif
}

/* The CM log pump of ecat_cpu1.c, plus the demo's own lines, switched only
 * at line boundaries; never blocks (fills the 16-deep SCI TX FIFO). */
static char s_line[200];
static uint16_t s_len, s_pos;

uint16_t ecat_pd_demo_log_pump(void)
{
    uint16_t room, n = 0U, c;

    if(s_pos >= s_len)
    {
        s_len = 0U;
        s_pos = 0U;
        if(0U != ecat_cpu1_log_at_line_start())
        {
            s_len = ecat_pd_demo_line(s_line, (uint16_t)sizeof(s_line));
        }
        if(0U == s_len)
        {
            return(ecat_cpu1_log_pump());
        }
    }
    room = 16U - (uint16_t)SCI_getTxFIFOStatus(SCIA_BASE);
    while((room > 0U) && (s_pos < s_len))
    {
        c = (uint16_t)s_line[s_pos] & 0xFFU;
        if('\n' == c)
        {
            if(room < 2U)
            {
                break;
            }
            SCI_writeCharNonBlocking(SCIA_BASE, '\r');
            room--;
        }
        SCI_writeCharNonBlocking(SCIA_BASE, c);
        room--;
        s_pos++;
        n++;
    }
    return(n);
}
#endif
