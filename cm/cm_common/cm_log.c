/*
 * cm_log.c -- CM log ring in the CM->CPU1 message RAM + tiny formatter.
 * See cm_log.h for why there is no CM UART output on this controlCARD.
 *
 * Ring protocol (single producer = CM, single consumer = CPU1):
 *   ecat_cm_log.head      total bytes written by the CM (free-running)
 *   ecat_c1_to_cm.log_tail total bytes consumed by CPU1 (free-running)
 * If CPU1 announced ECAT_C1F_LOG_PUMP, a message that does not fit is
 * dropped whole (ecat_cm_log.dropped += n) so the stream stays consistent.
 * Without a consumer the ring is simply overwritten (newest 1 KB kept for a
 * debugger).
 *
 * The CPU1->CM block is NOINIT message RAM that survives resets other than
 * power-on (the CPU1 boot ROM initialises the message RAMs on POR only), so
 * a valid magic/version proves nothing about the CPU1 program running NOW.
 * cm_log_init() therefore does not adopt LOG_PUMP from it;
 * cm_log_cpu1_alive() does, once CPU1's heartbeat has been seen advancing.
 */
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include "driverlib_cm.h"
#include "cm.h"                /* DEVICE_DELAY_US (CPU cycles, CM_CLK_FREQ) */
#include "ecat_ipc.h"
#include "cm_log.h"
#include "cm_time.h"

/* Bound to 0x20080000 / 0x20082000 by cm/link/cm_ecat_sections.cmd
 * (NOINIT). The CM can only read CPU1TOCM MSGRAM and only write CMTOCPU1
 * MSGRAM. */
#pragma DATA_SECTION(ecat_c1_to_cm, "ecat_ipc_c1")
volatile ecat_c1_to_cm_t ecat_c1_to_cm;

#pragma DATA_SECTION(ecat_cm_log, "ecat_ipc_log")
volatile ecat_cm_log_t ecat_cm_log;

#define LOG_MASK    (ECAT_LOG_RING_BYTES - 1UL)
#define LINE_MAX    256U

static uint32_t s_pump;            /* CPU1 consumes the ring              */

int cm_log_cpu1_present(void)
{
    return(((ECAT_C1_MAGIC == ecat_c1_to_cm.magic) &&
            (ECAT_IPC_VERSION == ecat_c1_to_cm.version)) ? 1 : 0);
}

uint32_t cm_log_cpu1_flags(void)
{
    return((0 != cm_log_cpu1_present()) ? ecat_c1_to_cm.flags : 0UL);
}

uint32_t cm_log_cpu1_sysclk(void)
{
    return((0 != cm_log_cpu1_present()) ? ecat_c1_to_cm.sysclk_hz : 0UL);
}

/* Called once CPU1 is known to be alive: from now on respect its reader. */
static void cm_log_attach(void)
{
    uint32_t nonce = ecat_c1_to_cm.nonce;
    uint32_t tail  = ecat_c1_to_cm.log_tail;

    if(nonce != ecat_cm_log.nonce_seen)
    {
        /* CPU1 wrote a new handshake after cm_log_init(): its reader starts
         * at log_tail (0) and only reads once nonce_seen matches. */
        ecat_cm_log.head = tail;
        __asm(" dmb");
        ecat_cm_log.nonce_seen = nonce;
    }
    else if((ecat_cm_log.head - tail) > ECAT_LOG_RING_BYTES)
    {
        ecat_cm_log.head = tail;        /* inconsistent: restart at reader */
    }
    else
    {
    }
    s_pump = ecat_c1_to_cm.flags & ECAT_C1F_LOG_PUMP;
}

int cm_log_cpu1_alive(uint32_t timeout_ms)
{
    uint32_t h0, t;

    if(0 == cm_log_cpu1_present())
    {
        return(0);
    }
    h0 = ecat_c1_to_cm.heartbeat;
    /* Counted in CPU cycles (DEVICE_DELAY_US uses the compile-time
     * CM_CLK_FREQ), not with the IPC counter scaled by a sysclk_hz that may
     * itself come from a stale block. */
    for(t = 0UL; t < timeout_ms; t++)
    {
        DEVICE_DELAY_US(1000);
        if(0 == cm_log_cpu1_present())
        {
            return(0);
        }
        if(ecat_c1_to_cm.heartbeat != h0)
        {
            cm_log_attach();
            return(1);
        }
    }
    return(0);
}

const char *cm_log_cpu1_check(uint32_t required_flags, uint32_t cmclk_hz,
                              uint32_t enetclk_hz, uint32_t timeout_ms)
{
    uint32_t sysclk;

    if(0 == cm_log_cpu1_present())
    {
        return("no CPU1 handshake in MSGRAM (run the ecat_cpu1 image)");
    }
    if(0 == cm_log_cpu1_alive(timeout_ms))
    {
        return("stale CPU1 handshake (heartbeat not advancing): CPU1 "
               "companion not running");
    }
    if((ecat_c1_to_cm.flags & required_flags) != required_flags)
    {
        return("CPU1 did not set up ENETCLK/MII pins/PHY");
    }
    sysclk = ecat_c1_to_cm.sysclk_hz;
    if((ecat_c1_to_cm.cmclk_hz != cmclk_hz) ||
       (ecat_c1_to_cm.enetclk_hz != enetclk_hz) ||
       (sysclk < 10000000UL) || (sysclk > 400000000UL))
    {
        return("CPU1 clocks differ from what this CM image was built for "
               "(CMCLK = CM_CLK_FREQ, ENETCLK = NIC_PTP_REF_HZ)");
    }
    return(NULL);
}

void cm_log_init(void)
{
    uint32_t start = 0UL;

    /* No log pump until cm_log_cpu1_alive() has seen CPU1 running: a stale
     * block's log_tail never advances, and with LOG_PUMP adopted from it
     * every message after the first 1 KB would be dropped. */
    s_pump = 0UL;
    if(0 != cm_log_cpu1_present())
    {
        /* continue where CPU1's reader stands (also after a CM-only reset) */
        start  = ecat_c1_to_cm.log_tail;
    }
    ecat_cm_log.magic        = 0UL;  /* invalid while (re)initialising     */
    ecat_cm_log.version      = ECAT_IPC_VERSION;
    ecat_cm_log.size         = ECAT_LOG_RING_BYTES;
    ecat_cm_log.head         = start;
    ecat_cm_log.dropped      = 0UL;
    ecat_cm_log.cm_state     = 0UL;
    ecat_cm_log.cm_heartbeat = 0UL;
    ecat_cm_log.nonce_seen   = (0 != cm_log_cpu1_present()) ?
                               ecat_c1_to_cm.nonce : 0UL;
    __asm(" dmb");
    ecat_cm_log.magic        = ECAT_LOG_MAGIC;
}

void cm_log_set_state(uint32_t state)
{
    ecat_cm_log.cm_state = state;
}

void cm_log_heartbeat(void)
{
    ecat_cm_log.cm_heartbeat++;
}

void cm_log_write(const char *s, uint32_t n)
{
    uint32_t head = ecat_cm_log.head;
    uint32_t used, i;

    if(0UL == n)
    {
        return;
    }
    if(n > ECAT_LOG_RING_BYTES)
    {
        ecat_cm_log.dropped += n;
        return;
    }
    if(0UL != s_pump)
    {
        used = head - ecat_c1_to_cm.log_tail;
        if((used > ECAT_LOG_RING_BYTES) || ((ECAT_LOG_RING_BYTES - used) < n))
        {
            ecat_cm_log.dropped += n;   /* reader behind (or halted)        */
            return;
        }
    }
    for(i = 0UL; i < n; i++)
    {
        ecat_cm_log.data[(head + i) & LOG_MASK] = (uint8_t)s[i];
    }
    __asm(" dmb");                      /* data before head                 */
    ecat_cm_log.head = head + n;
}

/* ---------------------------------------------------------------------- */
/* Minimal formatter                                                       */
/* ---------------------------------------------------------------------- */
typedef struct
{
    char     *buf;
    uint32_t  size;
    uint32_t  len;
} fmt_out_t;

static void out_c(fmt_out_t *o, char c)
{
    if((o->len + 1U) < o->size)
    {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void out_padded(fmt_out_t *o, const char *s, uint32_t n,
                       uint32_t width, int left, char pad)
{
    uint32_t i;

    if((0 == left) && (width > n))
    {
        for(i = n; i < width; i++)
        {
            out_c(o, pad);
        }
    }
    for(i = 0U; i < n; i++)
    {
        out_c(o, s[i]);
    }
    if((0 != left) && (width > n))
    {
        for(i = n; i < width; i++)
        {
            out_c(o, ' ');
        }
    }
}

static uint32_t u64_to_str(char *tmp, uint64_t v, uint32_t base, int upper)
{
    const char *dig = (0 != upper) ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[24];
    uint32_t n = 0U, i;

    do
    {
        rev[n++] = dig[(uint32_t)(v % base)];
        v /= base;
    }
    while((0ULL != v) && (n < sizeof(rev)));
    for(i = 0U; i < n; i++)
    {
        tmp[i] = rev[n - 1U - i];
    }
    return(n);
}

uint32_t cm_vsnprintf(char *buf, uint32_t size, const char *fmt, va_list ap)
{
    fmt_out_t o;
    char tmp[26];
    const char *s;
    uint32_t width, n;
    int left, lng;
    char pad, c;
    uint64_t uv;
    int64_t sv;

    o.buf = buf;
    o.size = size;
    o.len = 0U;
    while('\0' != (c = *fmt++))
    {
        if('%' != c)
        {
            out_c(&o, c);
            continue;
        }
        left = 0;
        pad = ' ';
        width = 0U;
        lng = 0;
        c = *fmt++;
        if('-' == c)
        {
            left = 1;
            c = *fmt++;
        }
        if('0' == c)
        {
            pad = '0';
            c = *fmt++;
        }
        while((c >= '0') && (c <= '9'))
        {
            width = (width * 10U) + (uint32_t)(c - '0');
            c = *fmt++;
        }
        while('l' == c)
        {
            lng++;
            c = *fmt++;
        }
        switch(c)
        {
            case 'c':
                tmp[0] = (char)va_arg(ap, int);
                out_padded(&o, tmp, 1U, width, left, ' ');
                break;
            case 's':
                s = va_arg(ap, const char *);
                if(NULL == s)
                {
                    s = "(null)";
                }
                out_padded(&o, s, (uint32_t)strlen(s), width, left, ' ');
                break;
            case 'd':
            case 'i':
                sv = (lng >= 2) ? va_arg(ap, long long) :
                     (int64_t)va_arg(ap, int);
                if(sv < 0)
                {
                    tmp[0] = '-';
                    n = 1U + u64_to_str(&tmp[1], (uint64_t)(-sv), 10U, 0);
                }
                else
                {
                    n = u64_to_str(tmp, (uint64_t)sv, 10U, 0);
                }
                out_padded(&o, tmp, n, width, left, pad);
                break;
            case 'u':
            case 'x':
            case 'X':
            case 'p':
                if('p' == c)
                {
                    uv = (uint64_t)(uint32_t)va_arg(ap, void *);
                    width = 8U;
                    pad = '0';
                }
                else
                {
                    uv = (lng >= 2) ? va_arg(ap, unsigned long long) :
                         (uint64_t)va_arg(ap, unsigned int);
                }
                n = u64_to_str(tmp, uv, ('u' == c) ? 10U : 16U, ('X' == c) ? 1 : 0);
                out_padded(&o, tmp, n, width, left, pad);
                break;
            case '%':
                out_c(&o, '%');
                break;
            case '\0':
                fmt--;                  /* stray '%' at the end            */
                break;
            default:
                out_c(&o, '%');
                out_c(&o, c);
                break;
        }
    }
    if(size > 0U)
    {
        buf[(o.len < size) ? o.len : (size - 1U)] = '\0';
    }
    return(o.len);
}

uint32_t cm_snprintf(char *buf, uint32_t size, const char *fmt, ...)
{
    va_list ap;
    uint32_t n;

    va_start(ap, fmt);
    n = cm_vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return(n);
}

void cm_vlogf(const char *fmt, va_list ap)
{
    char line[LINE_MAX];
    uint32_t ms = cm_time_ms();
    uint32_t n;

    n = cm_snprintf(line, LINE_MAX, "CM %u.%03u ", ms / 1000U, ms % 1000U);
    n += cm_vsnprintf(&line[n], LINE_MAX - n, fmt, ap);
    if(n > (LINE_MAX - 2U))
    {
        n = LINE_MAX - 2U;              /* truncated line                  */
    }
    line[n++] = '\n';
    cm_log_write(line, n);
}

void cm_logf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    cm_vlogf(fmt, ap);
    va_end(ap);
}

uint32_t cm_log_pending(void)
{
    /* bytes written but not yet consumed by CPU1 (0 without a log pump) */
    uint32_t used;

    if(0UL == s_pump)
    {
        return(0UL);
    }
    used = ecat_cm_log.head - ecat_c1_to_cm.log_tail;
    return((used > ECAT_LOG_RING_BYTES) ? ECAT_LOG_RING_BYTES : used);
}
