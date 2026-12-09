/*
 * esc_sim - user-space software EtherCAT Slave Controller (ESC) chain simulator
 *
 * esc.h: ESC model data structures and API.
 *
 * Register semantics follow the Beckhoff "EtherCAT Slave Controller Hardware
 * Data Sheet Section II - Register Description" (V3.0) and ETG.1000 / ETG.2010
 * (SII layout).  This is a *simulator* for exercising EtherCAT masters over a
 * veth pair; it is not a conformance-tested ESC.
 */
#ifndef ESC_SIM_ESC_H
#define ESC_SIM_ESC_H

#include <stdint.h>
#include <stddef.h>

#define ESC_REG_SIZE    0x1000u           /* 4 KB register space */
#define ESC_RAM_START   0x1000u           /* process data RAM start */
#define ESC_RAM_SIZE    0x2000u           /* 8 KB process data RAM */
#define ESC_MEM_SIZE    (ESC_RAM_START + ESC_RAM_SIZE)
#define ESC_NFMMU       8
#define ESC_NSM         8
#define SII_WORDS       2048u             /* 32 Kbit EEPROM */

/* EtherCAT command types (ETG.1000.4) */
enum {
    EC_CMD_NOP = 0, EC_CMD_APRD, EC_CMD_APWR, EC_CMD_APRW,
    EC_CMD_FPRD, EC_CMD_FPWR, EC_CMD_FPRW,
    EC_CMD_BRD, EC_CMD_BWR, EC_CMD_BRW,
    EC_CMD_LRD, EC_CMD_LWR, EC_CMD_LRW,
    EC_CMD_ARMW, EC_CMD_FRMW,
    EC_CMD_MAX
};

/* AL states */
#define AL_INIT     0x01
#define AL_PREOP    0x02
#define AL_BOOT     0x03
#define AL_SAFEOP   0x04
#define AL_OP       0x08
#define AL_ERR      0x10
#define AL_IDENT    0x20

/* AL status codes (ETG.1000.6) */
#define ALSC_NOERROR            0x0000
#define ALSC_INVALID_STATECHG   0x0011
#define ALSC_UNKNOWN_STATE      0x0012
#define ALSC_BOOT_NOT_SUPP      0x0013
#define ALSC_INVALID_BOOTMBX    0x0015
#define ALSC_INVALID_MBX        0x0016
#define ALSC_INVALID_SMCFG      0x0017
#define ALSC_SM_WATCHDOG        0x001B
#define ALSC_INVALID_OUTCFG     0x001D
#define ALSC_INVALID_INCFG      0x001E
#define ALSC_INVALID_DCSYNC     0x0030

/* fixed layout of the simulated device (also written into the SII) */
#define SIM_MBX_OUT_ADDR    0x1000u   /* SM0: master -> slave mailbox */
#define SIM_MBX_OUT_LEN     128u
#define SIM_MBX_IN_ADDR     0x1080u   /* SM1: slave -> master mailbox */
#define SIM_MBX_IN_LEN      128u
#define SIM_PD_OUT_ADDR     0x1100u   /* SM2: outputs (RxPDO 0x1600) */
#define SIM_PD_OUT_LEN      4u        /* 2 x UINT16 */
#define SIM_PD_IN_ADDR      0x1180u   /* SM3: inputs  (TxPDO 0x1A00) */
#define SIM_PD_IN_LEN       4u        /* 2 x UINT16 */

typedef struct esc_cfg {
    int      nslaves;
    int      verbose;           /* 0: events, 1: per-datagram trace, 2: + register detail */
    int      eep_8byte;         /* advertise 8-byte EEPROM reads (0x0502[6]) */
    int64_t  eep_read_ns;       /* EEPROM busy time for read / reload */
    int64_t  eep_write_ns;      /* EEPROM busy time for write */
    int      watchdog;          /* emulate SM (process data) watchdog in OP */
    int64_t  fwd_delay_ns;      /* per-ESC forwarding delay (port in -> port out) */
    int64_t  link_delay_ns;     /* cable/PHY delay between ESCs */
    uint32_t vendor, product, revision, serial_base;
    uint16_t alias_base;        /* 0: no alias; else alias = base + position */
    int      no_lrw;            /* SII GENERAL flag 'NotLRW' (master must use LRD/LWR) */
    int      strict_mbx;        /* INIT->PREOP/BOOT always requires configured mailbox SMs */
} esc_cfg_t;

typedef struct esc {
    int       pos;              /* 0-based position in chain */
    int       last;             /* last ESC: port 1 closed (loop) */
    const esc_cfg_t *cfg;
    uint8_t   mem[ESC_MEM_SIZE];
    uint16_t  sii[SII_WORDS];

    /* ---- per-frame timing (CLOCK_MONOTONIC ns) ---- */
    int64_t   t_port0;          /* frame enters port 0 / processing unit */
    int64_t   t_port1;          /* frame returns at port 1 (if open) */

    /* ---- DC model ---- */
    int64_t   local_base;       /* local time = mono + local_base + drift_adj */
    int64_t   drift_adj;
    int64_t   last_drift_ns;
    uint64_t  dc_start0;        /* value written to 0x0990 (start time cyclic op) */
    uint64_t  dc_sync0_seen;    /* SYNC0 pulse index acknowledged by read of 0x098E */

    /* ---- SII EEPROM interface ---- */
    int64_t   eep_busy_until;
    uint16_t  eep_cmd;          /* command in progress (bits 10:8) */
    int       eep_err_ack, eep_err_we, eep_err_crc;
    uint8_t   eep_pending[8];   /* data that appears in 0x0508 when busy ends */
    int       eep_pending_valid;
    int       eep_ctl_written;  /* 0x0502/0x0503 written in current datagram */
    uint8_t   eep_ctl_wr[2];    /* raw bytes written */

    /* ---- AL ---- */
    int       alctl_written;    /* AL control written in current frame */

    /* ---- SyncManager runtime events (per frame) ---- */
    uint8_t   sm_wr_done[ESC_NSM];
    uint8_t   sm_rd_done[ESC_NSM];
    uint8_t   mbx_reply[SIM_MBX_IN_LEN];
    int       mbx_reply_len;
    uint8_t   mbx_cnt;

    /* ---- application ("firmware") ---- */
    uint16_t  counter;
    uint8_t   applied_out[SIM_PD_OUT_LEN];
    int64_t   wd_last_trigger;

    /* ---- per-frame write-enable latch for EEPROM (self-clears at next SOF) */
    int       eep_we_this_frame;

    /* ---- statistics ---- */
    uint64_t  st_dgrams, st_hits, st_al_trans, st_eep_cmds, st_wd_expired;
} esc_t;

/* datagram view used while a frame is being processed */
typedef struct dgram {
    uint8_t  *hdr;      /* 10-byte datagram header */
    uint8_t  *data;
    uint8_t  *wkc;      /* 2 bytes after data */
    uint16_t  len;
    uint8_t   cmd;
    uint16_t  adp_orig, ado_orig;
    uint16_t  wkc_orig;
} dgram_t;

/* esc.c */
extern int64_t esc_t0;     /* program start (log time base) */
int      esc_port1_open(const esc_t *e);
void     esc_init(esc_t *e, int pos, int nslaves, const esc_cfg_t *cfg, int64_t now);
void     esc_frame_begin(esc_t *e, int64_t t_port0, int64_t t_port1);
void     esc_process_dgram(esc_t *e, dgram_t *d);
void     esc_frame_end(esc_t *e, int64_t now);     /* "PDI / firmware" step */
void     esc_tick(esc_t *e, int64_t now);          /* periodic: watchdog */
const char *ec_cmd_name(int cmd);
const char *al_state_name(int st);
int64_t  mono_ns(void);
void     esc_log(const esc_t *e, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* sii.c */
void     sii_build(esc_t *e);
uint8_t  sii_crc8(const uint8_t *d, int n);

#endif
