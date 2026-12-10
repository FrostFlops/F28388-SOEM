/*
 * ecat_pd_demo.h -- CPU1 demo control loop on top of ecat_pd_cpu1 (target
 * ecat_cpu1_esc_pd). Master-application side only: it drives and checks
 * the process data of one slave through the CM master. It never touches
 * the on-chip ESC (that is cm/cpu1_esc/esc_cpu1.c, the slave's PDI side,
 * which keeps running unchanged in the main loop).
 *
 * Every tick (1 kHz CPU timer 0 ISR by default, or the CM's per-cycle IPC
 * flag with ECAT_PD_DEMO_TRIGGER=1):
 *   - ecat_pd_cpu1_begin(): newest consistent input image
 *   - finds the demo slave in the master's layout: name prefix
 *     ECAT_PD_DEMO_NAME, 32 out / 32 in bits (test chain: slave 2
 *     "C2K_ESC_TEST", whose PDI side echoes out word 0 into in word 1 and
 *     puts its own counter into in word 0; the host simulator: same words)
 *   - writes out word 0 = tick number (low 16 bits), word 1 = its
 *     complement, enables CPU1's outputs, ecat_pd_cpu1_end()
 *   - checks the inputs and measures (IPC counter = one time base on all
 *     cores):
 *       age    CM publish -> CPU1 read            ("pub->read")
 *       wire   frame sent -> CPU1 read            ("send->read")
 *       frame  ticks from publishing an image to reading the input image of
 *              the frame that carried it (the input header names it)
 *       echo   ticks from writing a tick number to reading it back from the
 *              slave (lag; includes the slave's own PDI loop); evaluated
 *              only on input images whose frame carried CPU1's outputs
 *              (ECAT_PD_IF_OUT_CPU1) to slaves confirmed in OP
 *              (ECAT_PD_IF_OP: in SAFE-OP the WKC is complete but the
 *              slave does not apply the outputs); any other frame restarts
 *              the check with a warm-up (the slave then echoes the
 *              master's values, or its safe values)
 * Statistics: g_pd_demo (lifetime) and one pair of log lines per second.
 */
#ifndef ECAT_PD_DEMO_H
#define ECAT_PD_DEMO_H

#include <stdint.h>

#ifndef ECAT_PD_DEMO_NAME
#define ECAT_PD_DEMO_NAME       "C2K_ESC_TEST"
#endif
#ifndef ECAT_PD_DEMO_OBITS
#define ECAT_PD_DEMO_OBITS      32UL
#endif
#ifndef ECAT_PD_DEMO_IBITS
#define ECAT_PD_DEMO_IBITS      32UL
#endif
#ifndef ECAT_PD_DEMO_TRIGGER
#define ECAT_PD_DEMO_TRIGGER    0      /* 0: CPU timer 0, 1 kHz, free running
                                          (asynchronous to the master);
                                          1: CM IPC flag ECAT_PD_IPC_FLAG
                                          (INT_CMTOCPUXIPC4), one tick per
                                          published input image           */
#endif
#ifndef ECAT_PD_DEMO_PERIOD_US
#define ECAT_PD_DEMO_PERIOD_US  1000UL /* timer trigger period             */
#endif
#ifndef ECAT_PD_DEMO_PAUSE_AT
#define ECAT_PD_DEMO_PAUSE_AT   0UL    /* > 0: test of the master's loss
                                          handling: from this tick on the
                                          control loop does nothing (no
                                          inputs, no outputs, no heartbeat)
                                          for ECAT_PD_DEMO_PAUSE_TICKS ticks,
                                          like a CPU1 application that hangs;
                                          the ESC PDI side keeps running    */
#endif
#ifndef ECAT_PD_DEMO_PAUSE_TICKS
#define ECAT_PD_DEMO_PAUSE_TICKS 300UL
#endif
#ifndef ECAT_PD_DEMO_TICKS_PER_LOG
#define ECAT_PD_DEMO_TICKS_PER_LOG 1000UL /* one log pair per this many ticks */
#endif
#define ECAT_PD_DEMO_MAX_LAG    10U    /* echo/frame lag 1..10 ticks = ok   */
#define ECAT_PD_DEMO_BINS       (ECAT_PD_DEMO_MAX_LAG + 2U)  /* [0], [1..10], [11] = more */
#define ECAT_PD_DEMO_STALE_MAX  1000U  /* older echo = mismatch             */
#define ECAT_PD_DEMO_WARMUP     200UL  /* ticks allowed for the first good echo */

typedef struct
{
    uint32_t ticks;
    uint32_t paused;           /* ticks skipped (ECAT_PD_DEMO_PAUSE_AT)     */
    uint32_t no_layout;        /* ticks without a master layout            */
    uint32_t in_new, in_same, in_busy, in_missed, in_invalid;
    uint32_t published;
    uint32_t slave;            /* demo slave (1-based, 0: not found)        */
    uint32_t out_off, in_off;
    uint32_t owner_cpu1;       /* input images whose frame carried CPU1's outputs */
    uint32_t foreign;          /* ... and those that did not (echo restarts) */
    uint32_t not_op;           /* valid images, but a slave not confirmed in
                                  OP (no ECAT_PD_IF_OP): echo restarts      */
    /* times in IPC counter ticks (log: us) */
    uint32_t age_min, age_max;     /* CM publish -> CPU1 read               */
    uint32_t wire_min, wire_max;   /* frame sent -> CPU1 read               */
    uint32_t exec_max;             /* one demo tick                         */
    uint32_t frame_hist[ECAT_PD_DEMO_BINS];
    /* echo through the slave: in word 1 = our out word 0 from earlier ticks */
    uint32_t echo_ok, echo_stale, echo_mismatch, echo_warmup;
    uint32_t lag_hist[ECAT_PD_DEMO_BINS];
    /* the slave's own counter (in word 0) */
    uint32_t cnt_adv, cnt_same, cnt_jumps, cnt_same_run_max;
} ecat_pd_demo_stats_t;

extern volatile ecat_pd_demo_stats_t g_pd_demo;

/* platform independent (the host test calls them): statistics reset +
 * ecat_pd_cpu1_init(); one control-loop tick */
void     ecat_pd_demo_init(void);
void     ecat_pd_demo_step(void);
/* next log line ('\n' terminated, no "\r") into buf; 0 = nothing pending */
uint16_t ecat_pd_demo_line(char *buf, uint16_t size);

#if defined(__TMS320C28XX__)
void     ecat_pd_demo_start(void);      /* after Device_bootCM(): init + trigger */
uint16_t ecat_pd_demo_log_pump(void);   /* replaces ecat_cpu1_log_pump() */
#endif

#endif /* ECAT_PD_DEMO_H */
