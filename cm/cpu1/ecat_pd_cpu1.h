/*
 * ecat_pd_cpu1.h -- CPU1 API for a control loop that uses the process data
 * of the CM EtherCAT master (CM target ecat_cm_pd, APP_PD=1). Shared
 * layout and consistency protocol: common/ecat_pd_ipc.h.
 *
 * This is the MASTER'S APPLICATION side. On the test card CPU1 is at the
 * same time the PDI side of the on-chip slave (cm/cpu1_esc/esc_cpu1.c);
 * the two never share code or data: this module only touches the two
 * message-RAM blocks and the IPC counter / IPC flag, never ESC registers.
 *
 * Use (one context, e.g. a 1 kHz timer ISR; not re-entrant):
 *
 *   ecat_pd_cpu1_init(1000000UL);            once: attach (outputs off)
 *   ...every tick:
 *   r = ecat_pd_cpu1_begin();                heartbeat, layout, newest inputs
 *   if (r >= ECAT_PD_RD_SAME) {              a layout is valid
 *       lay = ecat_pd_cpu1_layout();         slave table: lay->slave[n-1]
 *       x = ecat_pd_cpu1_in_u16(lay->slave[1].in_off);  (in = local copy)
 *       ecat_pd_cpu1_out_u16(lay->slave[1].out_off, y); (local output image)
 *       ecat_pd_cpu1_enable_outputs(1);      CPU1 drives the outputs
 *   }
 *   ecat_pd_cpu1_end();                      publish the output image
 *
 * Consistency: begin() copies the newest COMPLETE input image into CPU1
 * RAM (seqlock, see ecat_pd_ipc.h); every accessor reads that copy, so the
 * whole tick sees one master cycle. end() publishes the whole output image
 * at once; the CM puts it into a frame only if it was complete. Offsets are
 * byte offsets in the images (little endian, as on the wire); 16/32-bit
 * accessors work at any byte offset (C28x: no unaligned 32-bit access
 * to the images is made).
 */
#ifndef ECAT_PD_CPU1_H
#define ECAT_PD_CPU1_H

#include <stdint.h>
#include "ecat_pd_ipc.h"

/* ecat_pd_cpu1_begin() / ecat_pd_cpu1_read_inputs() */
#define ECAT_PD_RD_NEW      1    /* newer input image copied                 */
#define ECAT_PD_RD_SAME     0    /* no newer image: local copy unchanged     */
#define ECAT_PD_RD_NONE     (-1) /* no layout (CM not cyclic, stopped, image too big) */
#define ECAT_PD_RD_BUSY     (-2) /* no consistent copy in ECAT_PD_CPU1_TRIES */
                                 /* attempts: previous copy kept             */
#ifndef ECAT_PD_CPU1_TRIES
#define ECAT_PD_CPU1_TRIES  3U
#endif

/* local copy of the master's layout */
typedef struct
{
    uint32_t gen;            /* ecat_pd_cm.layout_gen (0: no layout)         */
    uint32_t slavecount;     /* slaves of the master                         */
    uint32_t nslaves;        /* valid entries in slave[]                     */
    uint32_t obytes;         /* output image (bytes)                         */
    uint32_t ibytes;         /* input image (bytes)                          */
    uint32_t cycle_ns;
    int32_t  expected_wkc;
    uint32_t ticks_per_us;   /* IPC counter ticks per us                     */
    ecat_pd_slave_t slave[ECAT_PD_MAX_SLAVES];   /* slave n = slave[n - 1]   */
} ecat_pd_layout_t;

/* header of the input image held in CPU1 RAM */
typedef struct
{
    uint32_t seq;            /* 0: none yet                                  */
    uint32_t cycle;          /* master cycle                                 */
    int32_t  wkc;
    uint32_t flags;          /* ECAT_PD_IF_*                                 */
    uint32_t out_seq;        /* CPU1 output image this frame carried (0: none) */
    uint32_t missed;         /* images published between this and the previous copy */
    uint64_t t_send;         /* IPC counter: frame sent                      */
    uint64_t t_pub;          /* IPC counter: image published by the CM       */
    uint64_t t_read;         /* IPC counter: copied by CPU1                  */
    int64_t  dc_time;        /* DC system time of the frame (ns)             */
} ecat_pd_in_info_t;

typedef struct
{
    uint32_t ticks;          /* ecat_pd_cpu1_begin() calls                   */
    uint32_t rd_new, rd_same, rd_none, rd_busy;
    uint32_t retries;        /* inconsistent copies retried                  */
    uint32_t missed;         /* input images never copied                    */
    uint32_t layouts;        /* layouts accepted                             */
    uint32_t layout_drops;   /* layout withdrawn (CM restarted / stopped)    */
    uint32_t published;      /* output images published                      */
    uint32_t not_published;  /* end() without a layout                       */
    uint32_t bad_offset;     /* accessor outside the image (ignored / 0)     */
} ecat_pd_cpu1_stats_t;

extern volatile ecat_pd_cpu1_stats_t g_pd_cpu1;

void     ecat_pd_cpu1_init(uint32_t period_ns);  /* attach, outputs disabled */
void     ecat_pd_cpu1_detach(void);              /* the CM stops using CPU1's outputs */
void     ecat_pd_cpu1_enable_outputs(uint16_t on);

int16_t  ecat_pd_cpu1_begin(void);               /* ECAT_PD_RD_*             */
uint16_t ecat_pd_cpu1_end(void);                 /* 1: image published       */

uint16_t ecat_pd_cpu1_layout_update(void);       /* 1: a layout is valid     */
const ecat_pd_layout_t *ecat_pd_cpu1_layout(void);   /* 0: no layout          */
int16_t  ecat_pd_cpu1_read_inputs(void);         /* ECAT_PD_RD_*             */
uint16_t ecat_pd_cpu1_publish(void);             /* = end()                  */
uint32_t ecat_pd_cpu1_out_seq(void);             /* last published image     */

const ecat_pd_in_info_t *ecat_pd_cpu1_in_info(void);
uint16_t ecat_pd_cpu1_in_valid(void);            /* held image: WKC as expected */
uint16_t ecat_pd_cpu1_outputs_applied(void);     /* held image: WKC as expected AND
                                                    every slave confirmed in OP by
                                                    the master (ECAT_PD_IF_OP): the
                                                    outputs of that frame were
                                                    applied, not only received   */
uint32_t ecat_pd_cpu1_in_age_us(void);           /* now - publish time of the held image */

uint16_t ecat_pd_cpu1_in_u8(uint32_t off);
uint16_t ecat_pd_cpu1_in_u16(uint32_t off);
uint32_t ecat_pd_cpu1_in_u32(uint32_t off);
uint16_t ecat_pd_cpu1_in_bit(uint32_t bit);      /* bit = 8 * byte + bit     */
void     ecat_pd_cpu1_out_u8(uint32_t off, uint16_t v);
void     ecat_pd_cpu1_out_u16(uint32_t off, uint16_t v);
void     ecat_pd_cpu1_out_u32(uint32_t off, uint32_t v);
void     ecat_pd_cpu1_out_bit(uint32_t bit, uint16_t v);
uint16_t ecat_pd_cpu1_out_get_u16(uint32_t off); /* read back the local output image */

/* first slave (1-based) whose name starts with prefix ("" = any) and whose
 * process data is exactly obits / ibits; 0 = none */
uint16_t ecat_pd_cpu1_find_slave(const char *prefix, uint32_t obits, uint32_t ibits);

/* platform: IPC counter (shared by all cores) and the IPC flag ack. On
 * C28x implemented in ecat_pd_cpu1.c; the host tests provide their own. */
uint64_t ecat_pd_cpu1_ticks(void);
void     ecat_pd_cpu1_ack_notify(void);
uint32_t ecat_pd_cpu1_ticks_to_us(uint64_t dt);

#endif /* ECAT_PD_CPU1_H */
