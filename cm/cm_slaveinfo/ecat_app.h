/*
 * ecat_app.h -- SOEM application for the F2838x CM ("cm_slaveinfo"):
 * slave list (like upstream samples/slaveinfo) and, unless
 * CM_SLAVEINFO_ONLY=1, SAFE-OP -> OP and a 1 ms cyclic process-data loop
 * (like upstream samples/simple_ng, with a polled deadline instead of
 * osal_usleep) with statistics in g_ecat for a debugger.
 * Options (below): (a) expected-slave / identity check APP_ID_*, (b)
 * process-data echo check APP_ECHO_*, (c) distributed clocks APP_DC_*,
 * (d) CPU1 process-data interface APP_PD, (e) the cycle in a timer
 * interrupt APP_ISR. Without APP_ISR everything stays single-context and
 * polled (phase A); APP_ISR=1 is phase B.
 *
 * ecat_app.c is platform independent: it uses only the public SOEM API
 * (soem/soem.h, osal.h) and the three platform hooks below. The CM main
 * (main_cm.c) implements them with the MSGRAM log and the EMAC glue; the
 * Linux host test implements them with printf so the
 * same file runs against a simulated slave on Linux.
 *
 * Not a copy of the upstream samples: the call sequence follows them
 * (SOEM v2.0.1 samples/slaveinfo/slaveinfo.c slaveinfo(),
 * samples/simple_ng/simple_ng.c fieldbus_start()/fieldbus_check_state(),
 * GPLv3 / commercial dual licence, rt-labs), the code here is new.
 */
#ifndef ECAT_APP_H
#define ECAT_APP_H

#include <stdint.h>

/* ---- compile-time configuration -------------------------------------- */
#ifndef CM_SLAVEINFO_ONLY
#define CM_SLAVEINFO_ONLY   0      /* 1: list slaves, no OP, no cyclic loop */
#endif
#ifndef APP_CYCLE_US
#define APP_CYCLE_US        1000U  /* process-data period                   */
#endif
#ifndef APP_RX_TIMEOUT_US
#define APP_RX_TIMEOUT_US   500U   /* ecx_receive_processdata() timeout     */
#endif                             /* (SOEM waits this long per frame)      */
#ifndef APP_RX_MIN_US
#define APP_RX_MIN_US       60U    /* APP_ISR: warn when the per-frame rx    */
#endif                             /* timeout has to be limited below this   */
#ifndef APP_MAX_CYCLES
#define APP_MAX_CYCLES      0U     /* 0 = run until g_ecat.ctrl.stop        */
#endif
#ifndef APP_IOMAP_SIZE
#define APP_IOMAP_SIZE      4096U  /* same as the upstream samples          */
#endif
#ifndef APP_WRITE_OUTPUTS
#define APP_WRITE_OUTPUTS   0U     /* initial g_ecat.ctrl.write_outputs     */
#endif
#ifndef APP_BG_SLACK_US
#define APP_BG_SLACK_US     400U   /* background work only with this much slack */
#endif
#define APP_MAX_SLAVES      8U     /* entries in g_ecat.slave[] (1-based list) */
#define APP_NAME_LEN        24U

/* ---- (a) expected slaves: count + identity ------------------------------
 * After ecx_config_init() every slave n is compared with entry n of
 * APP_ID_TABLE (SOEM auto-increment order = cable order). Results in the log
 * and in g_ecat.id_* / g_ecat.slave[n].idres. Policy:
 *   0 off; 1 warn (log + g_ecat only); 2 refuse OP: the slaves are listed
 *   (SAFE-OP) and then sent back to INIT, ecat_app_run() returns
 *   APP_ERR_IDENTITY. With CM_SLAVEINFO_ONLY the check only reports. */
#define APP_ID_OFF          0
#define APP_ID_WARN         1
#define APP_ID_REFUSE       2
#ifndef APP_ID_POLICY
#define APP_ID_POLICY       APP_ID_WARN
#endif
#define APP_ID_ANY          0xFFFFFFFFUL /* table field: do not check */
/* Entries {vendor, product, revision, name}; name 0 or "" = not checked
 * (exact match otherwise). Default = the two-slave test chain:
 * 28388 J4 -> F28P65 ESC (TI SII) -> 28388 on-chip ESC ("C2K_ESC_TEST"). */
#ifndef APP_ID_TABLE
#define APP_ID_TABLE \
   {0x0000059DUL, 0x10003201UL, 0x00000001UL, 0}, /* 1: F28P65 ESC, TI SII   */ \
   {0x0000059DUL, 0x10003201UL, 0x00000100UL, 0}  /* 2: 28388 C2K_ESC_TEST   */
#endif
#ifndef APP_ID_COUNT
#define APP_ID_COUNT        (-1)   /* expected slave count: -1 = entries in   */
#endif                             /* APP_ID_TABLE, 0 = count not checked    */

/* idres bits (g_ecat.slave[n].idres) */
#define APP_IDR_CHECKED     0x01U  /* compared with a table entry            */
#define APP_IDR_MAN         0x02U  /* vendor differs                         */
#define APP_IDR_ID          0x04U  /* product code differs                   */
#define APP_IDR_REV         0x08U  /* revision differs                       */
#define APP_IDR_NAME        0x10U  /* name differs                           */
#define APP_IDR_EXTRA       0x20U  /* slave beyond the expected count        */
#define APP_IDR_BAD         (APP_IDR_MAN | APP_IDR_ID | APP_IDR_REV | APP_IDR_NAME | APP_IDR_EXTRA)

/* ---- (b) process-data echo check -----------------------------------------
 * For every slave whose process image is APP_ECHO_OBITS out / APP_ECHO_IBITS
 * in (byte aligned) and whose name starts with APP_ECHO_NAME, each cycle
 * writes out word APP_ECHO_OUT_WORD = cycle counter (low 16 bits) and out
 * word APP_ECHO_OUT_INV_WORD = its complement, then checks that in word
 * APP_ECHO_IN_CNT_WORD (the slave's counter) advances and that in word
 * APP_ECHO_IN_ECHO_WORD equals a pattern written 1..APP_ECHO_MAX_LAG cycles
 * earlier. Layout of both known echo slaves (same words):
 *   28388 + cm/cpu1_esc ESC_CPU1_ECHO: in = {CPU1 counter (+1 per ~1 ms
 *     CPU1 poll, independent of the master), out word 0, ...}
 *   the host-test slave simulator: in = {Counter (+1 per master
 *     read), Echo Out1}; echo lag 1 cycle with LRW, 2 with LRD+LWR.
 * Writes the outputs of matching slaves: test slaves only. */
#ifndef APP_ECHO_CHECK
#define APP_ECHO_CHECK      0      /* initial g_ecat.ctrl.echo_check        */
#endif
#ifndef APP_ECHO_NAME
#define APP_ECHO_NAME       "C2K_ESC_TEST" /* name prefix; "" = any slave with the layout */
#endif
#ifndef APP_ECHO_OBITS
#define APP_ECHO_OBITS      32U
#endif
#ifndef APP_ECHO_IBITS
#define APP_ECHO_IBITS      32U
#endif
#ifndef APP_ECHO_OUT_WORD
#define APP_ECHO_OUT_WORD   0      /* output word carrying the pattern       */
#endif
#ifndef APP_ECHO_OUT_INV_WORD
#define APP_ECHO_OUT_INV_WORD 1    /* output word carrying ~pattern, -1: none */
#endif
#ifndef APP_ECHO_IN_CNT_WORD
#define APP_ECHO_IN_CNT_WORD  0    /* input word: slave counter              */
#endif
#ifndef APP_ECHO_IN_ECHO_WORD
#define APP_ECHO_IN_ECHO_WORD 1    /* input word: echo of APP_ECHO_OUT_WORD  */
#endif
#ifndef APP_ECHO_MAX_LAG
#define APP_ECHO_MAX_LAG    8      /* echo 1..8 cycles old = ok              */
#endif
#ifndef APP_ECHO_STALE_MAX
#define APP_ECHO_STALE_MAX  1000   /* older (up to this) = stale, else mismatch */
#endif
#ifndef APP_ECHO_STALL_CYCLES
#define APP_ECHO_STALL_CYCLES 3U   /* counter unchanged this many valid cycles in a row = 1 stall */
#endif
#ifndef APP_ECHO_CNT_MAX_STEP
#define APP_ECHO_CNT_MAX_STEP 4U   /* counter step above this (or backwards) = jump */
#endif
#ifndef APP_ECHO_WARMUP
#define APP_ECHO_WARMUP     200U   /* cycles allowed until the first good echo */
#endif
#define APP_ECHO_MAX_SLAVES 4U
#define APP_ECHO_LAG_BINS   (APP_ECHO_MAX_LAG + 2) /* [0] lag 0, [1..MAX], [MAX+1] > MAX */

/* ---- (c) distributed clocks ----------------------------------------------
 * APP_DC=1 (target ecat_cm_master): ecx_config_map_group() with
 * manualstatechange, ecx_configdc(), reset of the time control loops
 * (0x0930), static drift compensation (APP_DC_STATIC_FRAMES separate FRMW of
 * the reference clock's 0x0910), SYNC0 on the DC slaves in APP_DC_SYNC0_MASK
 * (ecx_dcsync0, cycle = process-data period), then SAFE-OP. In the cyclic
 * loop a PI controller (after samples/ec_sample ec_sync()) moves the master's
 * cycle start so that the process-data frame passes the reference clock at
 * DC phase g_ecat.ctrl.dc_offset_ns. Every APP_DC_DIFF_MS one DC slave's
 * 0x092C is read in the slack of the loop. APP_DC=0: unchanged (ecx_configdc
 * only, as before). */
#ifndef APP_DC
#define APP_DC              0
#endif
#ifndef APP_DC_STATIC_FRAMES
#define APP_DC_STATIC_FRAMES 15000U /* ESC datasheet sec. I 9.1.3.3: "e.g. 15,000" */
#endif
#ifndef APP_DC_SYNC0_MASK
#define APP_DC_SYNC0_MASK   0xFFFFFFFFUL /* bit n: SYNC0 on DC slave n      */
#endif
#ifndef APP_DC_SYNC0_SHIFT_NS
#define APP_DC_SYNC0_SHIFT_NS 0    /* SYNC0 at DC time = shift (mod cycle)   */
#endif
/* After the state check recovered a DC slave that is not the reference
 * clock (power-cycled: offset, delay and SYNC0 gone), set its system time
 * offset (0x0920) and delay (0x0928) again from one latched frame and
 * restart SYNC0 (ecx_dcsync0, same grid).  0 = only report, as before. */
#ifndef APP_DC_REINIT
#define APP_DC_REINIT       1
#endif
#ifndef APP_DC_MASTER_OFFSET_NS
/* target DC phase of the master's frame at the reference clock: half a
 * cycle after SYNC0, i.e. (APP_DC_SYNC0_SHIFT_NS + cycle/2) mod cycle
 * (= cycle/2 for shift 0) */
#define APP_DC_MASTER_OFFSET_NS \
   ((int32_t)(((((int64_t)APP_DC_SYNC0_SHIFT_NS) % ((int64_t)APP_CYCLE_US * 1000)) + \
               ((int64_t)APP_CYCLE_US * 1500)) % ((int64_t)APP_CYCLE_US * 1000)))
#endif
#ifndef APP_DC_KP_DIV
#define APP_DC_KP_DIV       100    /* P gain 1/100   (ec_sample pgain 0.01)    */
#endif
#ifndef APP_DC_KI_DIV
#define APP_DC_KI_DIV       50000  /* I gain 1/50000 (ec_sample igain 0.00002) */
#endif
#ifndef APP_DC_TOFF_MAX_NS
#define APP_DC_TOFF_MAX_NS  20000  /* PI correction limit per cycle (ns)      */
#endif
#ifndef APP_DC_COARSE_NS
#define APP_DC_COARSE_NS    100000 /* |phase error| above this ...            */
#endif
#ifndef APP_DC_COARSE_CYCLES
#define APP_DC_COARSE_CYCLES 20U   /* ... this many samples in a row, spread  */
#endif                             /* <= APP_DC_COARSE_NS/2: one step. Above  */
                                   /* APP_DC_COARSE_NS the PI runs P-only on  */
                                   /* the error clamped to +-APP_DC_COARSE_NS */
#ifndef APP_DC_EXEC_MAX_US         /* DC sample only if send+receive took at  */
#define APP_DC_EXEC_MAX_US  (((APP_CYCLE_US / 4U) > 100U) ? (APP_CYCLE_US / 4U) : 100U)
#endif                             /* most this: ctx.DCtime is when the frame */
                                   /* passed the reference clock, a late reply */
                                   /* says nothing about the send time. Floor  */
                                   /* 100 us: a frame takes 40-51 us on the    */
                                   /* board, so cycle/4 alone rejected every   */
                                   /* sample at 125 us (seen on the board)     */
#ifndef APP_DC_LATE_MAX_US
#define APP_DC_LATE_MAX_US  20U    /* DC sample only if the cycle started at */
#endif                             /* most this late (normal: 0..3.4 us)     */
#ifndef APP_DC_JUMP_NS
#define APP_DC_JUMP_NS      20000  /* consistency gate: |(DC time step) - (send  */
#endif                             /* time step)| between samples above this: */
                                   /* sample not used                         */
#ifndef APP_DC_LOCK_NS
#define APP_DC_LOCK_NS      5000   /* "locked": |phase error| <= this ...     */
#endif
#ifndef APP_DC_LOCK_CYCLES
#define APP_DC_LOCK_CYCLES  1000U  /* ... for this many cycles in a row       */
#endif
/* Hysteresis of the lock flag: once locked, a sample above APP_DC_LOCK_NS
 * drops the flag only if it is above APP_DC_UNLOCK_NS, or if
 * APP_DC_UNLOCK_CYCLES samples in a row are above APP_DC_LOCK_NS. Without
 * it the polled loop, whose error tail reaches -5.0 us on the board, lost
 * the flag 5 times in 113 s while the PI was in sync. APP_DC_UNLOCK_NS must
 * not exceed APP_DC_COARSE_NS: above it the PI clamps the error and may
 * step, so the flag has to be gone by then (an override of APP_DC_LOCK_NS
 * above APP_DC_COARSE_NS / 2 needs APP_DC_UNLOCK_NS as well). */
#ifndef APP_DC_UNLOCK_NS
#define APP_DC_UNLOCK_NS    (2 * (APP_DC_LOCK_NS))
#endif
#ifndef APP_DC_UNLOCK_CYCLES
#define APP_DC_UNLOCK_CYCLES 10U
#endif
#if APP_DC && ((APP_DC_UNLOCK_NS) < (APP_DC_LOCK_NS))
#error "APP_DC_UNLOCK_NS must be >= APP_DC_LOCK_NS"
#endif
#if APP_DC && ((APP_DC_UNLOCK_NS) > (APP_DC_COARSE_NS))
#error "APP_DC_UNLOCK_NS must be <= APP_DC_COARSE_NS"
#endif
#if APP_DC && ((APP_DC_UNLOCK_CYCLES) < 1U)
#error "APP_DC_UNLOCK_CYCLES must be >= 1"
#endif
#ifndef APP_DC_DIFF_MS
#define APP_DC_DIFF_MS      10U    /* one 0x092C read per 10 ms (round robin) */
#endif
#ifndef APP_DC_DIFF_TIMEOUT_US
#define APP_DC_DIFF_TIMEOUT_US 300U /* < APP_BG_SLACK_US                      */
#endif

/* ---- (d) CPU1 process-data interface ----------------------------------------
 * APP_PD=1 (target ecat_cm_pd, needs cm_slaveinfo/ecat_pd_cm.c and
 * link/cm_pd_sections.cmd): the slave table and the image sizes go to CPU1
 * through the message RAMs; every cycle the newest CPU1 output image is put
 * into the frame and the inputs are published to CPU1. Options
 * APP_PD_LOSS_POLICY, APP_PD_TIMEOUT_US, APP_PD_NOTIFY: ecat_pd_cm.h;
 * protocol: common/ecat_pd_ipc.h. APP_PD=0: no code. */
#ifndef APP_PD
#define APP_PD              0
#endif

/* ---- (e) phase B: the cycle in a timer interrupt ------------------------------
 * APP_ISR=1 (targets ecat_cm_isr, ecat_cm_isr_dc;
 * phase B): bring-up, slave list and the OP request stay as before; then
 * the process-data exchange runs in a timer interrupt (platform hooks
 * app_isr_* below; CM: cm_slaveinfo/ecat_isr_cm.c, CM CPU timer 0) and
 * everything else in the main loop, which may now block (state check and
 * recovery, 0x092C reads, mailbox / SDO) without stopping the cycle. Per
 * interrupt: outputs of this frame (CPU1 image or the application's own),
 * wait until the deadline (the interrupt is programmed APP_ISR_SPIN_US
 * earlier: the wait absorbs the interrupt latency and short masked sections
 * of the main loop), send, receive, inputs to CPU1, echo check, DC PI (it
 * moves the next deadline, as in the polled loop), program the next
 * interrupt. The SOEM mutexes must mask that interrupt (port option
 * OSAL_F2838X_CM_LOCK_BASEPRI, soem_port/osal/f2838x_cm/osal_defs.h).
 * Statistics: cycle start lateness and interrupt duration histograms in
 * g_ecat.isr_*. APP_ISR=0: the polled loop, compiled exactly as before.
 * Not done in the interrupt: ecx_mbxhandler() (its FPRD/FPWR wait up to
 * EC_TIMEOUTRET = 2 ms each, src/ec_main.c:1318-1346, 1535); mailbox
 * traffic is done by the main loop with blocking calls instead. */
#ifndef APP_ISR
#define APP_ISR             0
#endif
/* Static drift compensation for a restored slave (APP_DC_REINIT): separate
 * FRMW 0x0910 from the main loop, as at start-up.  Only with the cycle in
 * the interrupt (it keeps running); the polled loop would stop for
 * ~0.6 s, so there the cyclic FRMW alone converges (~15 s on hardware). */
#ifndef APP_DC_REINIT_FRAMES
#if APP_ISR
#define APP_DC_REINIT_FRAMES APP_DC_STATIC_FRAMES
#else
#define APP_DC_REINIT_FRAMES 0U
#endif
#endif
#ifndef APP_ISR_SPIN_US
#define APP_ISR_SPIN_US     20U    /* interrupt this much before the deadline, */
#endif                             /* then wait on the time base; 0: no wait  */
#ifndef APP_ISR_MIN_ARM_NS
#define APP_ISR_MIN_ARM_NS  2000U  /* shortest time the timer is programmed for */
#endif
#ifndef APP_ISR_EARLY_NS
#define APP_ISR_EARLY_NS    5000U  /* entry this much before the programmed time */
#endif                             /* = early wake-up (long delays are split)   */
#ifndef APP_ISR_SDO_MS
#define APP_ISR_SDO_MS      0U     /* > 0: the main loop reads SDO 0x1000:00 of  */
#endif                             /* slave APP_ISR_SDO_SLAVE every this many ms */
#ifndef APP_ISR_SDO_SLAVE          /* (mailbox traffic in OP while the cycle     */
#define APP_ISR_SDO_SLAVE   1      /* runs in the interrupt; test option)        */
#endif
#ifndef APP_ISR_SDO_TIMEOUT_US
#define APP_ISR_SDO_TIMEOUT_US 100000
#endif
#ifndef APP_ISR_HIST_LOG_S
#define APP_ISR_HIST_LOG_S  10U    /* histograms in the log every this many s */
#endif
#ifndef APP_ISR_LOG_ROOM
#define APP_ISR_LOG_ROOM    256U   /* main loop: next log line only with this */
#endif                             /* much room in the log (app_log_room())   */
#define APP_ISR_HBINS       21U    /* lateness histograms, edges app_isr_hedge_ns[] */
#define APP_ISR_TBINS       128U   /* interrupt duration: 1 us bins, last = >= 127 us */
#define APP_SCOPE_CYCLE     0U     /* test point: high from the send to the end of the receive */
#define APP_SCOPE_ISR       1U     /* test point: high while the cycle interrupt runs */

/* ---- g_ecat.state ------------------------------------------------------ */
#define APP_ST_BOOT         0U
#define APP_ST_INIT         1U   /* ecx_init(): MAC up, link, quiet check   */
#define APP_ST_CONFIG       2U   /* ecx_config_init/map/configdc            */
#define APP_ST_SAFEOP       3U   /* waiting for SAFE-OP                     */
#define APP_ST_LISTED       4U   /* slave list printed                      */
#define APP_ST_OP_REQ       5U   /* OP requested                            */
#define APP_ST_CYCLIC       6U   /* cyclic loop running                     */
#define APP_ST_STOPPED      7U   /* back to INIT, NIC closed                */
#define APP_ST_DONE         8U   /* slaveinfo-only run finished             */
#define APP_ST_ERROR        9U   /* see last_error                          */

/* ---- g_ecat.last_error -------------------------------------------------- */
#define APP_ERR_NONE        0
#define APP_ERR_INIT        (-1) /* ecx_init() failed (MAC/link/TX guard)   */
#define APP_ERR_NO_SLAVES   (-2) /* ecx_config_init() found no slave        */
#define APP_ERR_IOMAP       (-3) /* IOmap larger than APP_IOMAP_SIZE, or the */
                                 /* process data needs more segments than   */
                                 /* EC_MAXIOSEGMENTS / frames than EC_MAXBUF */
#define APP_ERR_NOT_SAFEOP  (-4) /* not all slaves reached SAFE-OP          */
#define APP_ERR_NOT_OP      (-5) /* not all slaves reached OP (loop runs on) */
#define APP_ERR_IDENTITY    (-6) /* identity/count check failed, APP_ID_POLICY 2 */
#define APP_ERR_ISR         (-7) /* APP_ISR: the cycle interrupt could not be set up */

/* one APP_ID_TABLE entry */
typedef struct
{
   uint32_t    man, id, rev;     /* APP_ID_ANY = not checked                 */
   const char *name;             /* 0 or "" = not checked                    */
} app_id_t;

typedef struct
{
   char     name[APP_NAME_LEN];
   uint32_t man, id, rev;
   uint16_t state, alstatuscode;
   uint16_t obits, ibits;
   uint16_t configadr, mbx_proto;
   uint16_t mbx_l, mbx_rl;
   int32_t  pdelay_ns;
   uint8_t  hasdc, activeports, islost;
   uint8_t  idres;               /* APP_IDR_* (identity check)               */
   uint8_t  dcsync0;             /* 1: SYNC0 active (read back 0x0981 = 3)   */
   uint8_t  dcref;               /* 1: reference clock                      */
   uint8_t  pad[2];
   /* 0x092C System Time Difference, signed: > 0 = local copy of the system
    * time ahead of the received one (ESC datasheet sec. II table 103).
    * Lifetime = since the cyclic loop started; sec = last completed second. */
   int32_t  dcdiff_last, dcdiff_min, dcdiff_max;
   int32_t  dcdiff_sec_min, dcdiff_sec_max, dcdiff_sec_avg;
   uint32_t dcdiff_n, dcdiff_fail, dcdiff_sec_n;
} app_slave_t;

/* echo-check state of one slave (APP_ECHO_*) */
typedef struct
{
   uint16_t slave;               /* SOEM slave number                        */
   uint16_t last_cnt;            /* last input counter word                  */
   uint16_t last_echo;           /* last input echo word                     */
   uint16_t last_lag;            /* (pattern written now - echo) mod 2^16    */
   uint32_t ok;                  /* echo 1..APP_ECHO_MAX_LAG cycles old      */
   uint32_t stale;               /* older, up to APP_ECHO_STALE_MAX          */
   uint32_t mismatch;            /* never written by us (or lag 0)           */
   uint32_t skipped;             /* cycle had a wrong WKC: not evaluated     */
   uint32_t warmup;              /* before the first good echo               */
   uint32_t cnt_adv;             /* counter advanced by 1..APP_ECHO_CNT_MAX_STEP */
   uint32_t cnt_same;            /* counter unchanged since the last valid cycle */
   uint32_t counter_stalls;      /* runs of >= APP_ECHO_STALL_CYCLES unchanged */
   uint32_t counter_jumps;       /* step > APP_ECHO_CNT_MAX_STEP or backwards */
   uint32_t same_run, same_run_max;
   uint32_t lag_hist[APP_ECHO_LAG_BINS];
   uint32_t have_prev, seen_ok;
   uint32_t not_op;              /* cycles not checked: a slave not confirmed
                                    in OP (state check pending), outputs
                                    possibly not applied                   */
   uint32_t gap;                 /* cycles since the last valid one        */
} app_echo_t;

typedef struct
{
   uint32_t magic;               /* 'SOEM'                                 */
   uint32_t state;               /* APP_ST_*                               */
   int32_t  last_error;          /* APP_ERR_*                              */
   uint32_t slaveinfo_only;      /* build switch CM_SLAVEINFO_ONLY         */

   struct
   {
      volatile uint32_t stop;          /* write 1: leave the loop, INIT, close */
      volatile uint32_t cycle_us;      /* period (read at loop start)          */
      volatile uint32_t rx_timeout_us; /* receive timeout per cycle            */
      volatile uint32_t write_outputs; /* 1: write a 16-bit counter to output bytes 0..1
                                          (only for test slaves!)              */
      volatile uint32_t echo_check;    /* 1: echo pattern + check (APP_ECHO_*) */
      volatile int32_t  dc_offset_ns;  /* DC phase of the master's frame       */
   } ctrl;

   /* configuration result */
   int32_t  slavecount;
   int32_t  expected_wkc;        /* outputsWKC * 2 + inputsWKC             */
   uint32_t iomap_size;          /* ecx_config_map_group() result          */
   uint32_t obytes, ibytes, nsegments;
   uint32_t hasdc;
   uint32_t all_safeop, all_op;
   app_slave_t slave[APP_MAX_SLAVES + 1U];   /* [1..slavecount]            */

   /* cyclic loop (times in ns) */
   uint64_t cycles;
   int32_t  wkc_last;
   uint32_t wkc_errors;          /* wkc != expected (incl. no frame)       */
   uint32_t wkc_noframe;         /* wkc < 0: frame lost / timeout          */
   uint32_t wkc_err_streak_max;
   uint32_t overruns;            /* deadlines skipped                      */
   uint32_t lat_min, lat_max;    /* cycle start - deadline                 */
   uint64_t lat_sum;
   int32_t  per_err_min, per_err_max; /* (start - previous start) - period */
   uint32_t exec_min, exec_max;  /* send + receive                         */
   uint64_t exec_sum;
   uint32_t lat_hist[12];        /* lateness: <1,<2,<4,..,<512 us, <1 ms, >=1 ms */
   uint32_t state_checks, recoveries, op_requests;
   uint32_t slaves_lost;         /* state check: a slave stopped answering  */
   uint32_t addr_restores;       /* station address written again by
                                    ecx_recover_slave (power-cycled slave)  */
   uint32_t recover_deferred;    /* reconfigure postponed: state not valid,
                                    or not seen in two checks in a row     */
   int64_t  dctime;              /* ctx.DCtime after the last cycle        */
   uint32_t bg_runs;
   uint32_t loop_heartbeat;

   /* (a) identity check */
   uint32_t id_policy;           /* APP_ID_POLICY                          */
   int32_t  id_expected;         /* expected slave count, 0 = not checked  */
   uint32_t id_table_size;       /* entries in APP_ID_TABLE                */
   uint32_t id_count_ok;         /* 1: count as expected (or not checked)  */
   uint32_t id_mismatches;       /* slaves with an identity problem        */
   uint32_t id_mismatch_mask;    /* bit n: slave n has an identity problem */
   uint32_t id_missing;          /* expected slaves not found              */
   uint32_t id_refused;          /* 1: OP refused (policy 2)               */

   /* (b) echo check (sums over g_ecat.echo[]) */
   uint32_t echo_slaves;         /* slaves being checked                   */
   uint32_t echo_ok, echo_stale, echo_mismatch, counter_stalls;
   uint32_t echo_notop;          /* cycles not checked: not confirmed in OP */
   app_echo_t echo[APP_ECHO_MAX_SLAVES];

   /* (c) distributed clocks */
   uint32_t dc_enabled;          /* APP_DC and at least one DC slave       */
   uint32_t dc_ref_slave;        /* reference clock (first DC slave)      */
   uint32_t dc_slave_mask;       /* bit n: slave n has DC                  */
   uint32_t dc_sync0_mask;       /* bit n: SYNC0 active on slave n         */
   uint32_t dc_sync0_cycle_ns;
   int32_t  dc_sync0_shift_ns;
   uint32_t dc_static_frames, dc_static_fail, dc_static_ms;
   uint32_t dc_samples;          /* cycles evaluated by the PI             */
   uint32_t dc_skipped;          /* cycles without a valid DC time (no frame) */
   uint32_t dc_slow;             /* cycles not used: send+receive > APP_DC_EXEC_MAX_US */
   uint32_t dc_held;             /* cycles without a usable sample: the
                                    integral term (learned rate) applied   */
   uint32_t dc_late;             /* ... of them: the cycle started more
                                    than APP_DC_LATE_MAX_US late           */
   uint32_t dc_jumps;            /* samples not used: DC time did not advance
                                    like the send time (APP_DC_JUMP_NS)    */
   uint32_t dc_coarse_steps;     /* one-step realignments                  */
   uint32_t dc_coarse_rejected;  /* large but scattered errors: no step    */
   uint32_t dc_locked;           /* 1: |error| <= APP_DC_LOCK_NS long enough;
                                    dropped per APP_DC_UNLOCK_NS/_CYCLES   */
   uint32_t dc_lock_losses;
   uint32_t dc_lock_band;        /* samples above APP_DC_LOCK_NS while
                                    locked that did not drop the flag      */
   int32_t  dc_err_last;         /* phase error (ns); > 0: frame late      */
   int32_t  dc_err_min, dc_err_max;   /* while locked                      */
   int32_t  dc_toff_last;        /* correction of the last cycle start (ns) */
   int32_t  dc_toff_min, dc_toff_max; /* PI corrections (not coarse steps) */
   int32_t  dc_iterm;            /* integral term (ns/cycle) ~ clock rate difference */
   int64_t  dc_integral;
   int32_t  dc_sec_err_min, dc_sec_err_max, dc_sec_err_avg;   /* last second */
   int32_t  dc_sec_toff_min, dc_sec_toff_max;
   uint32_t dc_sec_n;
   uint32_t dc_diff_reads, dc_diff_fail;   /* 0x092C reads (all slaves)    */
   uint32_t dc_recovered;        /* DC slaves reconfigured by the state check */
   uint32_t dc_restored;         /* ... whose DC set-up was restored
                                    (APP_DC_REINIT, not the reference)     */
#if APP_ISR
   /* (e) cycle in a timer interrupt; times in ns unless noted. "entry" =
    * interrupt entry - programmed time; "start" = send - deadline (with the
    * wait this is the residual of the wait); "time" = entry -> exit of the
    * interrupt (includes the wait); "work" = send -> exit. lat_* / lat_hist
    * / exec_* / per_err_* above keep their meaning (start = send here). */
   uint32_t isr_spin_ns;         /* interrupt programmed this long before the deadline */
   uint32_t isr_frames;          /* frames per cycle: nsegments + BlockLRW */
   uint32_t isr_rx_max_us;       /* longest rx timeout per frame the interrupt uses */
   uint32_t isr_rx_clamped;      /* cycles with ctrl.rx_timeout_us above it  */
   uint32_t isr_running;         /* 1 while the interrupt drives the cycle  */
   uint32_t isr_calls;           /* interrupt entries                       */
   uint32_t isr_early;           /* entries > APP_ISR_EARLY_NS early: re-armed, no cycle */
   uint32_t isr_late;            /* entries after the deadline (the wait had nothing to absorb) */
   uint32_t isr_entry_min, isr_entry_max;
   uint32_t isr_time_min, isr_time_max;
   uint64_t isr_time_sum;
   uint32_t isr_work_min, isr_work_max;
   uint32_t isr_hist_entry[APP_ISR_HBINS];   /* bins: app_isr_hedge_ns[]     */
   uint32_t isr_hist_start[APP_ISR_HBINS];
   uint32_t isr_hist_time[APP_ISR_TBINS];    /* 1 us bins, last = >= 127 us */
   uint32_t isr_checks_req;      /* state checks the interrupt asked the main loop for */
   uint32_t bg_loops;            /* main loop iterations while cyclic       */
   uint32_t win_timeouts;        /* 1 s windows closed by the main loop (interrupt did not answer) */
   /* last completed second (closed by the interrupt at the main loop's request) */
   uint32_t isr_sec_n;           /* cycles in that second                   */
   uint32_t isr_sec_entry_min, isr_sec_entry_max, isr_sec_start_min, isr_sec_start_max;
   uint32_t isr_sec_time_min, isr_sec_time_max, isr_sec_exec_min, isr_sec_exec_max;
   int32_t  isr_sec_per_min, isr_sec_per_max;
   uint32_t isr_sec_load_ppm;    /* interrupt time / elapsed time           */
   /* optional mailbox traffic from the main loop (APP_ISR_SDO_MS) */
   uint32_t sdo_reads, sdo_ok, sdo_fail, sdo_errors, sdo_max_us;
   uint32_t sdo_last_value;
#endif
} app_ecat_t;

extern volatile app_ecat_t g_ecat;

/* run the whole application on adapter ifname; returns when done/stopped */
int ecat_app_run(const char *ifname);

/* ---- platform hooks (main_cm.c / the Linux host test) ------------------ */
void app_log(const char *fmt, ...);        /* one line, '\n' appended     */
void app_log_flush(uint32_t max_wait_ms);  /* let the log drain (non-RT)  */
void app_background(void);                 /* slack-time housekeeping, no SOEM calls */

#if APP_ISR
/* APP_ISR=1: the cycle interrupt (CM: cm_slaveinfo/ecat_isr_cm.c). Times are
 * on the osal monotonic time base in ns (osal_get_monotonic_time()). */
int      app_isr_start(void);              /* timer + interrupt set up, not armed; 0 = ok */
void     app_isr_arm(uint64_t at_ns);      /* next interrupt at at_ns (called in the
                                              interrupt, and once before it runs) */
void     app_isr_stop(void);               /* no further interrupts; returns when none runs */
uint32_t app_isr_lock(void);               /* main loop: mask the cycle interrupt */
void     app_isr_unlock(uint32_t key);
void     app_isr_spin(uint64_t until_ns);  /* busy-wait until the time base reaches until_ns */
void     app_scope(uint32_t point, uint32_t level);   /* APP_SCOPE_* test points */
uint32_t app_log_room(void);               /* free bytes in the log (main loop:
                                              lines wait for APP_ISR_LOG_ROOM) */
/* the cycle; the platform's timer interrupt calls it */
void     ecat_app_isr(void);
/* lateness histogram bin k (0..APP_ISR_HBINS-1) = [edge[k-1], edge[k]) ns,
 * edge[-1] = 0, last bin = >= edge[APP_ISR_HBINS-2] */
extern const uint32_t app_isr_hedge_ns[APP_ISR_HBINS - 1U];
#endif

#endif /* ECAT_APP_H */
