/*
 * probe.h -- CM "raw EtherCAT probe": state and statistics in g_probe,
 * readable (and partly writable, see g_probe.ctrl) with a debugger.
 */
#ifndef PROBE_H
#define PROBE_H

#include <stdint.h>

/* ---- compile-time defaults (override with -D in build/targets.py) ---- */
#ifndef PROBE_TX_MODE
#define PROBE_TX_MODE        1U     /* 0 off, 1 auto (guarded), 2 forced   */
#endif
#ifndef PROBE_INTERVAL_MS
#define PROBE_INTERVAL_MS    100U
#endif
#ifndef PROBE_TIMEOUT_US
#define PROBE_TIMEOUT_US     20000U /* reply must arrive within this       */
#endif
#ifndef PROBE_QUIET_MS
#define PROBE_QUIET_MS      10000U  /* listen-only window before auto TX   */
#endif
#ifndef PROBE_STORM_LIMIT
#define PROBE_STORM_LIMIT    8U     /* EtherCAT frames per cycle -> stop TX */
#endif
#ifndef PROBE_TX_TIMESTAMP
#define PROBE_TX_TIMESTAMP   1U     /* request TTSE hardware TX timestamps  */
#endif

/* ---- g_probe.state ---------------------------------------------------- */
#define PROBE_ST_BOOT        0U
#define PROBE_ST_NO_CPU1     1U     /* CPU1 handshake missing/stale/wrong  */
                                    /* clocks: EMAC untouched, re-checking */
#define PROBE_ST_NIC_ERROR   2U     /* nic_open() failed (see nic_rc)       */
#define PROBE_ST_WAIT_LINK   3U
#define PROBE_ST_QUIET_CHECK 4U     /* link up, listening before TX         */
#define PROBE_ST_RUNNING     5U     /* sending one BRD every interval       */
#define PROBE_ST_TX_OFF      6U     /* link up, TX disabled (mode/guard)    */
#define PROBE_ST_BAD_LINK    7U     /* link up but not 100 Mbit/s FD        */

/* ---- g_probe.guard (why auto TX is off) -------------------------------- */
#define PROBE_GUARD_NONE        0U
#define PROBE_GUARD_LAN_TRAFFIC 1U  /* frames seen during the quiet window  */
#define PROBE_GUARD_NON_ECAT    2U  /* non-EtherCAT frames while sending    */
#define PROBE_GUARD_STORM       3U  /* too many EtherCAT frames per cycle   */

typedef struct
{
    uint32_t magic;            /* 'PRB1'                                    */
    uint32_t state;            /* PROBE_ST_*                                */
    int32_t  nic_rc;           /* last nic_open() result                    */
    uint32_t guard;            /* PROBE_GUARD_*                             */

    struct
    {
        volatile uint32_t tx_mode;     /* 0 off, 1 auto, 2 forced (writable) */
        volatile uint32_t interval_ms; /* writable                           */
        volatile uint32_t timeout_us;  /* writable                           */
        volatile uint32_t rearm;       /* write 1: clear guard, redo quiet   */
    } ctrl;

    /* CPU1 handshake as seen by the CM */
    uint32_t c1_flags;
    uint32_t c1_sysclk_hz;
    uint32_t c1_enetclk_hz;

    /* PHY / link */
    uint16_t phy_id1, phy_id2, phy_sor1, phy_bmcr;
    uint16_t phy_bmsr, phy_anar, phy_anlpar, phy_physts;
    uint32_t link_up, speed_mbps, full_duplex, link_changes;

    /* probe frames */
    uint32_t sent;             /* frames handed to the NIC                  */
    uint32_t send_fail;        /* nic_send() < 0                            */
    uint32_t received;         /* matched replies (first per index)         */
    uint32_t timeouts;         /* no reply within timeout_us                */
    uint32_t late;             /* our BRD, but for an older index           */
    uint32_t dup;              /* second reply for the same index           */
    uint32_t ecat_other;       /* EtherCAT frames not from our SA / not our */
                               /* datagram (other master, other command)    */
    uint32_t non_ecat;         /* frames dropped by the EtherType filter    */
    uint32_t storm_trips;
    uint8_t  idx;              /* index of the outstanding / last frame     */
    uint8_t  outstanding;
    uint16_t last_wkc;         /* = number of slaves that processed the BRD */
    uint16_t last_adp;         /* ADP as returned (incremented per slave)   */
    uint16_t last_data;        /* ESC 0x0000:0x0001 (Type, Revision), ORed  */
    uint16_t max_wkc;
    uint16_t pad0;

    /* round-trip time, ns. sw: nic_time_ns() before nic_send() -> frame seen
     * by the polling loop. hw: TTSE TX timestamp -> frame seen.          */
    uint32_t rtt_last_ns, rtt_min_ns, rtt_max_ns, rtt_count;
    uint64_t rtt_sum_ns;
    uint32_t hw_rtt_last_ns, hw_rtt_min_ns, hw_rtt_max_ns, hw_rtt_count;
    uint64_t hw_rtt_sum_ns;
    uint32_t ipc_rtt_last_ns;  /* same interval measured with the IPC counter */
    uint32_t tx_ts_missing;

    /* clock cross-check: EMAC PTP time vs IPC counter (SYSCLK) */
    int32_t  ptp_vs_ipc_ppm;
    uint32_t clock_checks;

    uint32_t loops;            /* main loop iterations                      */
} probe_t;

extern volatile probe_t g_probe;

#endif /* PROBE_H */
