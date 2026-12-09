/*
 * ecat_pd_cm.h -- CM side of the CPU1 <-> CM process-data interface
 * (shared layout: common/ecat_pd_ipc.h; CPU1 side: cpu1/ecat_pd_cpu1.h).
 *
 * Built into the master only with APP_PD=1 (target ecat_cm_pd). Platform
 * independent like ecat_app.c: the shared blocks are plain C objects
 * (bound into the message RAMs by link/cm_pd_sections.cmd on the CM; normal
 * memory in the host tests), time and the IPC flag come from three hooks
 * (main_cm.c / the host tests).
 *
 * Per master cycle (ecat_app.c cyclic_loop / ecat_app_isr):
 *   pd_cm_outputs()  after the deadline (polled loop) or at the interrupt
 *                    entry (APP_ISR), before ecx_send_processdata: newest
 *                    consistent CPU1 output image -> IOmap outputs; decides
 *                    who owns the outputs of this frame (below)
 *   pd_cm_mark_send() immediately before ecx_send_processdata (with
 *                    APP_ISR after the wait for the deadline): t_send of
 *                    the input image, output age statistics
 *   pd_cm_inputs()   right after ecx_receive_processdata: IOmap inputs +
 *                    cycle, WKC, flags, time stamps -> next input buffer,
 *                    then (APP_PD_NOTIFY) IPC flag ECAT_PD_IPC_FLAG
 *
 * Output ownership, per frame:
 *   CPU1  CPU1 attached (magic, ECAT_PD_C1C_OUTPUTS, and its heartbeat or
 *         out_seq moved within APP_PD_TIMEOUT_US: the block is NOINIT and
 *         survives every reset but power-on, so a block left by an earlier
 *         CPU1 image proves nothing) and its newest image
 *         (built for the current layout) arrived within APP_PD_TIMEOUT_US:
 *         the frame carries that image; the application's own output
 *         writers (echo pattern, write_outputs) stay off.
 *   APP   CPU1 has never owned the outputs: the master behaves exactly as
 *         without this interface (echo check pattern if enabled).
 *   after CPU1 owned them and stopped (timeout, detach, outputs disabled):
 *         APP_PD_LOSS_POLICY
 *           APP_PD_LOSS_HOLD (0)  keep CPU1's last image (owner HOLD)
 *           APP_PD_LOSS_ZERO (1)  all output bytes 0     (owner ZERO)
 *           APP_PD_LOSS_APP  (2)  all output bytes 0, then the application's
 *                                 own pattern again (owner APP, default:
 *                                 the master then behaves as without CPU1)
 *         A fresh CPU1 image takes the outputs back in every case.
 *   With owner CPU1 / HOLD / ZERO the output bytes are written into the
 *   IOmap in EVERY cycle (from a private copy of the last accepted image,
 *   or zeros): SOEM copies every returned LRW segment back over the output
 *   image (src/ec_main.c:2679, 2729, 2738), so an old reply accepted for a
 *   new request would otherwise replace the held outputs.
 */
#ifndef ECAT_PD_CM_H
#define ECAT_PD_CM_H

#include <stdint.h>
#include "ecat_pd_ipc.h"

/* ---- options ----------------------------------------------------------- */
#ifndef APP_PD
#define APP_PD              0      /* 1: CPU1 process-data interface on     */
#endif
#define APP_PD_LOSS_HOLD    0
#define APP_PD_LOSS_ZERO    1
#define APP_PD_LOSS_APP     2
#ifndef APP_PD_LOSS_POLICY
#define APP_PD_LOSS_POLICY  APP_PD_LOSS_APP  /* initial g_pd.policy         */
#endif
#ifndef APP_PD_TIMEOUT_US
#define APP_PD_TIMEOUT_US   10000U /* CPU1 image older than this: CPU1 lost */
#endif
#ifndef APP_PD_NOTIFY
#define APP_PD_NOTIFY       1      /* set ECAT_PD_IPC_FLAG per input image  */
#endif
#ifndef APP_PD_READ_TRIES
#define APP_PD_READ_TRIES   3U     /* consistent-copy attempts per cycle    */
#endif

/* statistics and run-time settings, for the debugger and the log */
typedef struct
{
   volatile uint32_t policy;     /* APP_PD_LOSS_* (may be changed at run time) */
   uint32_t timeout_us;
   uint32_t state;               /* ecat_pd_cm.state                       */
   uint32_t layout_gen;
   uint32_t owner;               /* ECAT_PD_OWN_* of the last frame        */
   uint32_t owner_changes;
   uint32_t takeovers;           /* -> CPU1                                */
   uint32_t losses;              /* CPU1 -> HOLD / ZERO / APP              */
   uint32_t c1_attached;         /* last cycle: magic + outputs enabled +
                                    heartbeat / out_seq moving             */
   /* CPU1 -> frame */
   uint32_t out_new;             /* frames with a new CPU1 image           */
   uint32_t out_reused;          /* CPU1-owned frames repeating the previous image */
   uint32_t out_skipped;         /* CPU1 images overwritten before a frame took them */
   uint32_t out_retries;         /* inconsistent copies, retried           */
   uint32_t out_torn;            /* cycles without a consistent copy       */
   uint32_t out_layout_mismatch; /* images built for another layout: ignored */
   uint32_t out_short;           /* images with nbytes < obytes: ignored   */
   uint32_t out_seq_used;        /* CPU1 image in the last frame (0: none) */
   uint32_t out_age_min, out_age_max;  /* send - CPU1 write, ticks, lifetime */
   uint64_t out_age_sum;
   uint32_t out_age_n;
   uint32_t out_exec_max;        /* pd_cm_outputs() duration, ticks        */
   uint32_t c1_stale;            /* cycles with a valid-looking CPU1 block
                                    whose heartbeat / out_seq did not move */
   /* frame -> CPU1 */
   uint32_t in_pub;              /* input images published                 */
   uint32_t in_exec_max;         /* pd_cm_inputs() duration, ticks         */
   uint32_t notify_busy;         /* IPC flag still set from the previous image */
   uint32_t c1_lag_max;          /* in_seq - ecat_pd_c1.in_seq_read, max   */
   /* last completed second (pd_cm_second) */
   uint32_t sec_frames, sec_new, sec_reused, sec_skipped, sec_torn;
   uint32_t sec_age_min_us, sec_age_avg_us, sec_age_max_us;
   uint32_t sec_c1_lag_max;
} app_pd_t;

extern volatile app_pd_t g_pd;

/* ---- API (ecat_app.c) ------------------------------------------------ */
void pd_cm_init(void);           /* start of a run: block OFF, statistics 0 */
/* After the mapping, before the cyclic loop: export slave count, image
 * sizes and the per-slave table (tab[0] = slave 1; n entries, at most
 * ECAT_PD_MAX_SLAVES are kept). Returns 1 when the interface is on, 0 when
 * an image is larger than ECAT_PD_MAX_BYTES (state ECAT_PD_ST_TOO_BIG). */
int  pd_cm_layout(const ecat_pd_slave_t *tab, uint32_t n, uint32_t slavecount, uint32_t obytes,
                  uint32_t ibytes, uint32_t cycle_ns, int32_t expected_wkc);
/* Before the send. out = group output image (IOmap). Returns 1 when the
 * application must NOT write the outputs in this cycle (owner CPU1, HOLD,
 * ZERO), 0 when it may (owner APP). */
int  pd_cm_outputs(uint8_t *out, uint32_t obytes);
/* Immediately before ecx_send_processdata (after the wait for the deadline
 * with APP_ISR): time stamp t_send for CPU1 and the output age */
void pd_cm_mark_send(void);
/* After the receive. flags: ECAT_PD_IF_VALID / _NOFRAME / _CHECK /
 * _DC_LOCKED (the module adds _OUT_CPU1). */
void pd_cm_inputs(const uint8_t *in, uint32_t ibytes, uint32_t cycle, int32_t wkc, uint32_t flags,
                  int64_t dctime);
void pd_cm_stop(void);           /* master leaves the cyclic loop          */
void pd_cm_second(void);         /* close the one-second window            */
void pd_cm_log(void);            /* one log line about the last second     */
const char *pd_cm_owner_name(uint32_t owner);

/* ---- platform hooks ---------------------------------------------------- */
uint64_t app_pd_ticks(void);     /* shared time base (CM: IPC counter)      */
uint32_t app_pd_ticks_per_us(void);
int      app_pd_notify(void);    /* set ECAT_PD_IPC_FLAG; 1 = it was still set */
void     app_log(const char *fmt, ...);   /* ecat_app.h                     */

#endif /* ECAT_PD_CM_H */
