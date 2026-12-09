/*
 * ecat_pd_cpu1.c -- CPU1 side of the CPU1 <-> CM process-data interface.
 * See ecat_pd_cpu1.h (API) and common/ecat_pd_ipc.h (layout, protocol).
 *
 * Written for the C28x (16-bit char, 16-bit addressable): the images are
 * kept as 16-bit words, the message RAM is accessed as 32-bit words. The
 * same file compiles with gcc for the host tests (no driverlib there: the
 * tests provide ecat_pd_cpu1_ticks() / ecat_pd_cpu1_ack_notify(), and the
 * shared blocks come from cm_slaveinfo/ecat_pd_cm.c).
 *
 * Only for the CPU1 PD target (build/targets.py ecat_cpu1_esc_pd): the
 * targets ecat_cpu1 / ecat_cpu1_esc exclude cpu1/ecat_pd_*.c.
 */
#include <stdint.h>
#include "ecat_pd_ipc.h"
#include "ecat_pd_cpu1.h"

#if defined(__TMS320C28XX__)
#include "driverlib.h"
#include "device.h"

/* Bound to 0x038400 (read-only for CPU1) / 0x039200 by
 * cm/link/cpu1_pd_sections.cmd (NOINIT). */
#pragma DATA_SECTION(ecat_pd_cm, "ecat_pd_cm")
volatile ecat_pd_cm_t ecat_pd_cm;
#pragma DATA_SECTION(ecat_pd_c1, "ecat_pd_c1")
volatile ecat_pd_c1_t ecat_pd_c1;

uint64_t ecat_pd_cpu1_ticks(void)
{
    /* COUNTERL read latches COUNTERH (driverlib ipc.h IPC_getCounter): no
     * interrupt between the two reads */
    uint16_t st = __disable_interrupts();
    uint64_t t = IPC_getCounter(IPC_CPU1_L_CM_R);

    __restore_interrupts(st);
    return(t);
}

void ecat_pd_cpu1_ack_notify(void)
{
    IPC_ackFlagRtoL(IPC_CPU1_L_CM_R, ECAT_PD_IPC_FLAG);
}
#endif

#define PD_WORDS16  ((uint16_t)(ECAT_PD_MAX_BYTES / 2UL))

volatile ecat_pd_cpu1_stats_t g_pd_cpu1;

static ecat_pd_layout_t  s_lay;
static ecat_pd_in_info_t s_info;
static uint16_t s_inbuf[2][PD_WORDS16];   /* held copy + the one being filled */
static uint16_t s_cur;                    /* index of the held copy          */
static uint16_t s_out[PD_WORDS16];        /* output image being built        */
static uint32_t s_out_seq;                /* last published image            */
static uint32_t s_tick;

/* ---------------------------------------------------------------------- */
static void clear_local(void)
{
    uint16_t i;

    for(i = 0U; i < PD_WORDS16; i++)
    {
        s_out[i] = 0U;
        s_inbuf[0][i] = 0U;
        s_inbuf[1][i] = 0U;
    }
    s_cur = 0U;
    s_info.seq = 0UL;
    s_info.cycle = 0UL;
    s_info.wkc = -1L;
    s_info.flags = 0UL;
    s_info.out_seq = 0UL;
    s_info.missed = 0UL;
    s_info.t_send = 0U;
    s_info.t_pub = 0U;
    s_info.t_read = 0U;
    s_info.dc_time = 0;
}

void ecat_pd_cpu1_init(uint32_t period_ns)
{
    uint16_t i;

    ecat_pd_c1.magic = 0UL;            /* detached while being set up     */
    ECAT_PD_BARRIER();
    ecat_pd_c1.version = ECAT_PD_VERSION;
    ecat_pd_c1.ctrl = 0UL;
    ecat_pd_c1.layout_ack = 0UL;
    ecat_pd_c1.out_seq = 0UL;
    ecat_pd_c1.heartbeat = 0UL;
    ecat_pd_c1.in_seq_read = 0UL;
    ecat_pd_c1.period_ns = period_ns;
    for(i = 0U; i < 8U; i++)
    {
        ecat_pd_c1.reserved[i] = 0UL;
    }
    for(i = 0U; i < (uint16_t)ECAT_PD_NBUF; i++)
    {
        ecat_pd_c1.out[i].seq_begin = 0UL;
        ecat_pd_c1.out[i].seq_end = 0UL;
    }
    g_pd_cpu1.ticks = 0UL;
    g_pd_cpu1.rd_new = 0UL;
    g_pd_cpu1.rd_same = 0UL;
    g_pd_cpu1.rd_none = 0UL;
    g_pd_cpu1.rd_busy = 0UL;
    g_pd_cpu1.retries = 0UL;
    g_pd_cpu1.missed = 0UL;
    g_pd_cpu1.layouts = 0UL;
    g_pd_cpu1.layout_drops = 0UL;
    g_pd_cpu1.published = 0UL;
    g_pd_cpu1.not_published = 0UL;
    g_pd_cpu1.bad_offset = 0UL;
    s_lay.gen = 0UL;
    s_lay.ticks_per_us = 0UL;
    clear_local();
    s_tick = 0UL;
    /* run-specific first sequence number: a CM that still remembers an
     * out_seq of an earlier CPU1 run cannot mistake a new image for it */
    s_out_seq = (uint32_t)ecat_pd_cpu1_ticks() | 1UL;
    ECAT_PD_BARRIER();
    ecat_pd_c1.magic = ECAT_PD_C1_MAGIC;
}

void ecat_pd_cpu1_detach(void)
{
    ecat_pd_c1.ctrl = 0UL;
    ECAT_PD_BARRIER();
    ecat_pd_c1.magic = 0UL;
}

void ecat_pd_cpu1_enable_outputs(uint16_t on)
{
    if(0U != on)
    {
        ecat_pd_c1.ctrl |= ECAT_PD_C1C_OUTPUTS;
    }
    else
    {
        ecat_pd_c1.ctrl &= ~ECAT_PD_C1C_OUTPUTS;
    }
}

uint32_t ecat_pd_cpu1_ticks_to_us(uint64_t dt)
{
    uint32_t tpu = (0UL != s_lay.ticks_per_us) ? s_lay.ticks_per_us : 200UL;
    uint32_t d = (dt > 0xFFFFFFFFULL) ? 0xFFFFFFFFUL : (uint32_t)dt;

    return(d / tpu);
}

/* ---------------------------------------------------------------------- */
uint16_t ecat_pd_cpu1_layout_update(void)
{
    uint32_t g, st, i, k, n;

    g  = ecat_pd_cm.layout_gen;
    st = ecat_pd_cm.state;
    if((ECAT_PD_CM_MAGIC != ecat_pd_cm.magic) || (ECAT_PD_VERSION != ecat_pd_cm.version) ||
       (0UL == g) || ((ECAT_PD_ST_LAYOUT != st) && (ECAT_PD_ST_CYCLIC != st)))
    {
        if(0UL != s_lay.gen)
        {
            s_lay.gen = 0UL;               /* CM restarted / stopped      */
            ecat_pd_c1.layout_ack = 0UL;
            g_pd_cpu1.layout_drops++;
        }
        return(0U);
    }
    if(g == s_lay.gen)
    {
        return(1U);
    }

    /* new layout: copy it, then check that layout_gen did not change
     * meanwhile (the CM zeroes it before it touches the table) */
    s_lay.gen = 0UL;
    ECAT_PD_BARRIER();
    s_lay.slavecount   = ecat_pd_cm.slavecount;
    s_lay.obytes       = ecat_pd_cm.obytes;
    s_lay.ibytes       = ecat_pd_cm.ibytes;
    s_lay.cycle_ns     = ecat_pd_cm.cycle_ns;
    s_lay.expected_wkc = ecat_pd_cm.expected_wkc;
    s_lay.ticks_per_us = ecat_pd_cm.ticks_per_us;
    n = (s_lay.slavecount < ECAT_PD_MAX_SLAVES) ? s_lay.slavecount : ECAT_PD_MAX_SLAVES;
    s_lay.nslaves = n;
    for(i = 0UL; i < ECAT_PD_MAX_SLAVES; i++)
    {
        volatile const ecat_pd_slave_t *e = &ecat_pd_cm.slave[i];
        ecat_pd_slave_t *d = &s_lay.slave[i];

        d->out_off  = e->out_off;
        d->out_bits = e->out_bits;
        d->in_off   = e->in_off;
        d->in_bits  = e->in_bits;
        d->bitpos   = e->bitpos;
        d->state    = e->state;
        d->vendor   = e->vendor;
        d->product  = e->product;
        d->revision = e->revision;
        d->addr     = e->addr;
        for(k = 0UL; k < ECAT_PD_NAME_WORDS; k++)
        {
            d->name[k] = e->name[k];
        }
    }
    ECAT_PD_BARRIER();
    if((ecat_pd_cm.layout_gen != g) || (s_lay.obytes > ECAT_PD_MAX_BYTES) ||
       (s_lay.ibytes > ECAT_PD_MAX_BYTES) || (0UL == s_lay.ticks_per_us))
    {
        return(0U);                        /* try again next tick         */
    }
    clear_local();
    s_lay.gen = g;
    ecat_pd_c1.layout_ack = g;
    g_pd_cpu1.layouts++;
    return(1U);
}

const ecat_pd_layout_t *ecat_pd_cpu1_layout(void)
{
    return((0UL != s_lay.gen) ? &s_lay : (const ecat_pd_layout_t *)0);
}

/* ---------------------------------------------------------------------- */
int16_t ecat_pd_cpu1_read_inputs(void)
{
    volatile const ecat_pd_in_t *b;
    ecat_pd_in_info_t h;
    uint32_t seq, i, w, nw, tries, d;
    uint16_t nxt;

    if(0UL == s_lay.gen)
    {
        g_pd_cpu1.rd_none++;
        return(ECAT_PD_RD_NONE);
    }
    ecat_pd_cpu1_ack_notify();
    nw = (s_lay.ibytes + 3UL) / 4UL;
    for(tries = 0UL; tries < ECAT_PD_CPU1_TRIES; tries++)
    {
        seq = ecat_pd_cm.in_seq;
        if((0UL == seq) || (seq == s_info.seq))
        {
            g_pd_cpu1.rd_same++;
            return(ECAT_PD_RD_SAME);
        }
        b = &ecat_pd_cm.in[seq % ECAT_PD_NBUF];
        if(b->seq_end != seq)
        {
            g_pd_cpu1.retries++;           /* reused for a newer image    */
            continue;
        }
        ECAT_PD_BARRIER();
        h.cycle   = b->cycle;
        h.wkc     = b->wkc;
        h.flags   = b->flags;
        h.out_seq = b->out_seq;
        h.t_send  = ((uint64_t)b->t_send_hi << 32) | (uint64_t)b->t_send_lo;
        h.t_pub   = ((uint64_t)b->t_pub_hi << 32) | (uint64_t)b->t_pub_lo;
        h.dc_time = (int64_t)(((uint64_t)b->dc_hi << 32) | (uint64_t)b->dc_lo);
        nxt = s_cur ^ 1U;
        for(i = 0UL; i < nw; i++)
        {
            w = b->data[i];
            s_inbuf[nxt][2UL * i]       = (uint16_t)(w & 0xFFFFUL);
            s_inbuf[nxt][(2UL * i) + 1UL] = (uint16_t)(w >> 16);
        }
        ECAT_PD_BARRIER();
        if(b->seq_begin != seq)
        {
            g_pd_cpu1.retries++;           /* overwritten while copying   */
            continue;
        }
        d = seq - s_info.seq;
        h.missed = ((0UL != s_info.seq) && (d > 1UL) && (d < 0x10000UL)) ? (d - 1UL) : 0UL;
        h.seq = seq;
        h.t_read = ecat_pd_cpu1_ticks();
        s_info = h;
        s_cur = nxt;
        ecat_pd_c1.in_seq_read = seq;
        g_pd_cpu1.missed += h.missed;
        g_pd_cpu1.rd_new++;
        return(ECAT_PD_RD_NEW);
    }
    g_pd_cpu1.rd_busy++;
    return(ECAT_PD_RD_BUSY);
}

int16_t ecat_pd_cpu1_begin(void)
{
    s_tick++;
    g_pd_cpu1.ticks = s_tick;
    ecat_pd_c1.heartbeat = s_tick;
    (void)ecat_pd_cpu1_layout_update();
    return(ecat_pd_cpu1_read_inputs());
}

const ecat_pd_in_info_t *ecat_pd_cpu1_in_info(void)
{
    return(&s_info);
}

uint16_t ecat_pd_cpu1_in_valid(void)
{
    return(((0UL != s_lay.gen) && (0UL != s_info.seq) &&
            (0UL != (s_info.flags & ECAT_PD_IF_VALID))) ? 1U : 0U);
}

uint16_t ecat_pd_cpu1_outputs_applied(void)
{
    return(((0U != ecat_pd_cpu1_in_valid()) && (0UL != (s_info.flags & ECAT_PD_IF_OP))) ? 1U : 0U);
}

uint32_t ecat_pd_cpu1_in_age_us(void)
{
    if(0UL == s_info.seq)
    {
        return(0xFFFFFFFFUL);
    }
    return(ecat_pd_cpu1_ticks_to_us(ecat_pd_cpu1_ticks() - s_info.t_pub));
}

/* ---------------------------------------------------------------------- */
uint16_t ecat_pd_cpu1_publish(void)
{
    volatile ecat_pd_out_t *b;
    uint32_t seq, i, nw;
    uint64_t t;

    if(0UL == s_lay.gen)
    {
        g_pd_cpu1.not_published++;
        return(0U);
    }
    seq = ECAT_PD_SEQ_NEXT(s_out_seq);
    b = &ecat_pd_c1.out[seq % ECAT_PD_NBUF];
    b->seq_begin = seq;
    ECAT_PD_BARRIER();
    b->tick   = s_tick;
    b->in_seq = s_info.seq;
    b->nbytes = s_lay.obytes;
    b->layout = s_lay.gen;
    nw = (s_lay.obytes + 3UL) / 4UL;
    for(i = 0UL; i < nw; i++)
    {
        b->data[i] = (uint32_t)s_out[2UL * i] | ((uint32_t)s_out[(2UL * i) + 1UL] << 16);
    }
    t = ecat_pd_cpu1_ticks();
    b->t_write_lo = (uint32_t)t;
    b->t_write_hi = (uint32_t)(t >> 32);
    ECAT_PD_BARRIER();
    b->seq_end = seq;
    ECAT_PD_BARRIER();
    ecat_pd_c1.out_seq = seq;
    s_out_seq = seq;
    g_pd_cpu1.published++;
    return(1U);
}

uint16_t ecat_pd_cpu1_end(void)
{
    return(ecat_pd_cpu1_publish());
}

uint32_t ecat_pd_cpu1_out_seq(void)
{
    return(s_out_seq);
}

/* ---------------------------------------------------------------------- */
/* accessors on the local images                                            */
/* ---------------------------------------------------------------------- */
uint16_t ecat_pd_cpu1_in_u8(uint32_t off)
{
    uint16_t w;

    if(off >= s_lay.ibytes)
    {
        g_pd_cpu1.bad_offset++;
        return(0U);
    }
    w = s_inbuf[s_cur][off >> 1];
    return((0UL != (off & 1UL)) ? (uint16_t)(w >> 8) : (uint16_t)(w & 0xFFU));
}

uint16_t ecat_pd_cpu1_in_u16(uint32_t off)
{
    if((off + 2UL) > s_lay.ibytes)
    {
        g_pd_cpu1.bad_offset++;
        return(0U);
    }
    if(0UL == (off & 1UL))
    {
        return(s_inbuf[s_cur][off >> 1]);
    }
    return((uint16_t)(ecat_pd_cpu1_in_u8(off) | (ecat_pd_cpu1_in_u8(off + 1UL) << 8)));
}

uint32_t ecat_pd_cpu1_in_u32(uint32_t off)
{
    if((off + 4UL) > s_lay.ibytes)
    {
        g_pd_cpu1.bad_offset++;
        return(0UL);
    }
    return((uint32_t)ecat_pd_cpu1_in_u16(off) | ((uint32_t)ecat_pd_cpu1_in_u16(off + 2UL) << 16));
}

uint16_t ecat_pd_cpu1_in_bit(uint32_t bit)
{
    return((uint16_t)((ecat_pd_cpu1_in_u8(bit >> 3) >> (uint16_t)(bit & 7UL)) & 1U));
}

static uint16_t out_get_u8(uint32_t off)
{
    uint16_t w = s_out[off >> 1];

    return((0UL != (off & 1UL)) ? (uint16_t)(w >> 8) : (uint16_t)(w & 0xFFU));
}

void ecat_pd_cpu1_out_u8(uint32_t off, uint16_t v)
{
    uint16_t *w;

    if(off >= s_lay.obytes)
    {
        g_pd_cpu1.bad_offset++;
        return;
    }
    w = &s_out[off >> 1];
    if(0UL != (off & 1UL))
    {
        *w = (uint16_t)((*w & 0x00FFU) | ((v & 0xFFU) << 8));
    }
    else
    {
        *w = (uint16_t)((*w & 0xFF00U) | (v & 0xFFU));
    }
}

void ecat_pd_cpu1_out_u16(uint32_t off, uint16_t v)
{
    if((off + 2UL) > s_lay.obytes)
    {
        g_pd_cpu1.bad_offset++;
        return;
    }
    if(0UL == (off & 1UL))
    {
        s_out[off >> 1] = v;
    }
    else
    {
        ecat_pd_cpu1_out_u8(off, (uint16_t)(v & 0xFFU));
        ecat_pd_cpu1_out_u8(off + 1UL, (uint16_t)(v >> 8));
    }
}

void ecat_pd_cpu1_out_u32(uint32_t off, uint32_t v)
{
    if((off + 4UL) > s_lay.obytes)
    {
        g_pd_cpu1.bad_offset++;
        return;
    }
    ecat_pd_cpu1_out_u16(off, (uint16_t)(v & 0xFFFFUL));
    ecat_pd_cpu1_out_u16(off + 2UL, (uint16_t)(v >> 16));
}

void ecat_pd_cpu1_out_bit(uint32_t bit, uint16_t v)
{
    uint32_t off = bit >> 3;
    uint16_t m = (uint16_t)(1U << (uint16_t)(bit & 7UL));
    uint16_t b;

    if(off >= s_lay.obytes)
    {
        g_pd_cpu1.bad_offset++;
        return;
    }
    b = out_get_u8(off);
    b = (0U != v) ? (uint16_t)(b | m) : (uint16_t)(b & (uint16_t)~m);
    ecat_pd_cpu1_out_u8(off, b);
}

uint16_t ecat_pd_cpu1_out_get_u16(uint32_t off)
{
    if((off + 2UL) > s_lay.obytes)
    {
        g_pd_cpu1.bad_offset++;
        return(0U);
    }
    return((uint16_t)(out_get_u8(off) | (out_get_u8(off + 1UL) << 8)));
}

/* ---------------------------------------------------------------------- */
uint16_t ecat_pd_cpu1_find_slave(const char *prefix, uint32_t obits, uint32_t ibits)
{
    uint32_t n, j, c;

    if(0UL == s_lay.gen)
    {
        return(0U);
    }
    for(n = 0UL; n < s_lay.nslaves; n++)
    {
        const ecat_pd_slave_t *sl = &s_lay.slave[n];
        uint16_t match = 1U;

        if((sl->out_bits != obits) || (sl->in_bits != ibits))
        {
            continue;
        }
        for(j = 0UL; ('\0' != prefix[j]) && (0U != match); j++)
        {
            if(j >= (4UL * ECAT_PD_NAME_WORDS))
            {
                match = 0U;                 /* longer than the stored name */
                break;
            }
            c = (sl->name[j / 4UL] >> (8UL * (j % 4UL))) & 0xFFUL;
            if(c != ((uint32_t)prefix[j] & 0xFFUL))
            {
                match = 0U;
            }
        }
        if(0U != match)
        {
            return((uint16_t)(n + 1UL));
        }
    }
    return(0U);
}
