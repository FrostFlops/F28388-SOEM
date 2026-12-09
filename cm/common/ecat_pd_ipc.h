/*
 * ecat_pd_ipc.h -- process-data interface between the CM EtherCAT master
 *                  (cm_slaveinfo/ecat_app.c with APP_PD=1) and a control
 *                  loop on CPU1 (cpu1/ecat_pd_cpu1.c), through the message
 *                  RAMs. Included by BOTH cores and by the host tests.
 *
 * Two blocks, each written by ONE core only (a core can only write its own
 * outgoing MSGRAM):
 *
 *   ecat_pd_cm  CM -> CPU1  section "ecat_pd_cm"  CM 0x20082800  CPU1 0x038400
 *               = CMTOCPU1MSGRAM1 (2 KB, not used by the boot ROMs, by
 *               driverlib's ipc.obj or by anything else in this project).
 *               Layout of the master's process image (slave table with
 *               byte offsets) + a triple-buffered INPUT image per cycle.
 *   ecat_pd_c1  CPU1 -> CM  section "ecat_pd_c1"  CM 0x20080400  CPU1 0x039200
 *               = second KB of CPU1TOCMMSGRAM0 (the first KB holds
 *               ecat_c1_to_cm at +0 and driverlib ipc.obj's 272 B queue).
 *               CPU1TOCMMSGRAM1 is NOT used: the CM boot ROM reads it for
 *               IPC-copy boot (cmbootrom.h:118). Triple-buffered OUTPUT
 *               image + CPU1's attach/enable/heartbeat words.
 *   Addresses: driverlib{,_cm}/inc/hw_memmap.h (CMTOCPUXMSGRAM1_BASE 0x38400,
 *   CPUXTOCMMSGRAM0_BASE 0x39000 = CM CPU1TOCMMSGRAM0_BASE 0x20080000,
 *   CMTOCPU1MSGRAM1_BASE 0x20082800); CPU1 addresses count 16-bit words.
 *   Bound by link/cm_pd_sections.cmd and link/cpu1_pd_sections.cmd (only
 *   in the PD targets); build.py checks the addresses in both .map files.
 *
 * Consistency: every image buffer is a seqlock with two sequence words.
 *   writer (one core):  seq_begin = s; [barrier] header + data;
 *                       [barrier] seq_end = s; [barrier] top-level seq = s
 *   reader (other core): s = top-level seq; e = buf[s % 3].seq_end;
 *                       [barrier] copy header + data; [barrier]
 *                       b = buf[s % 3].seq_begin; consistent iff e == b == s
 *   With three buffers the writer only reuses the buffer being read after
 *   writing two further images, so a reader that copies within one cycle
 *   never has to retry; if it is preempted for longer (debugger halt,
 *   long interrupt) the check fails and it retries with the newest image.
 *   An inconsistent copy is never used. Sequence numbers start at 1 and
 *   skip 0 on wrap (0 = no image).
 *   32-bit aligned accesses are single bus accesses on both cores (C28x
 *   MOVL, Cortex-M4 LDR/STR); every shared field is a 32-bit word so the
 *   layout (byte offsets) is the same on both cores (CHAR_BIT is 16 on
 *   C28x, sizeof counts 16-bit words there).
 *
 * Process data byte k of an image is byte (k & 3) of data[k / 4], little
 * endian on both cores (EtherCAT process data is little endian too). CPU1
 * reads/writes it as 16-bit words: byte k = (w[k/2] >> 8*(k&1)) & 0xFF.
 */
#ifndef ECAT_PD_IPC_H
#define ECAT_PD_IPC_H

#include <stdint.h>
#include "ecat_ipc.h"          /* ECAT_SIZEOF_BYTES */

#define ECAT_PD_VERSION         1UL
#define ECAT_PD_CM_MAGIC        0x4D434450UL   /* "PDCM" */
#define ECAT_PD_C1_MAGIC        0x31434450UL   /* "PDC1" */

#define ECAT_PD_MAX_BYTES       256UL          /* process data per direction */
#define ECAT_PD_MAX_WORDS32     (ECAT_PD_MAX_BYTES / 4UL)
#define ECAT_PD_NBUF            3UL            /* triple buffering           */
#define ECAT_PD_MAX_SLAVES      8UL            /* entries in the slave table */
#define ECAT_PD_NAME_WORDS      4UL            /* 16 characters of the name  */

/* CM -> CPU1 IPC flag set after every published input image (IPC FLAG4:
 * not used by the boot ROMs, which use flag 0; interrupt capable on CPU1
 * as INT_CMTOCPUXIPC4). CPU1 acknowledges it when it reads the inputs. */
#define ECAT_PD_IPC_FLAG        0x00000010UL

/* ecat_pd_cm_t.state */
#define ECAT_PD_ST_OFF          0UL   /* no layout (master not cyclic yet)   */
#define ECAT_PD_ST_LAYOUT       1UL   /* layout valid, cyclic loop starting  */
#define ECAT_PD_ST_CYCLIC       2UL   /* one input image per master cycle    */
#define ECAT_PD_ST_STOPPED      3UL   /* master stopped (slaves -> INIT)     */
#define ECAT_PD_ST_TOO_BIG      4UL   /* image > ECAT_PD_MAX_BYTES: no PD    */

/* ecat_pd_in_t.flags */
#define ECAT_PD_IF_VALID        0x0001UL  /* wkc == expected_wkc             */
#define ECAT_PD_IF_NOFRAME      0x0002UL  /* frame lost: data = old inputs   */
#define ECAT_PD_IF_OUT_CPU1     0x0004UL  /* frame carried CPU1 image out_seq */
#define ECAT_PD_IF_CHECK        0x0008UL  /* master: the last state check saw a
                                             slave not in OP (check pending) */
#define ECAT_PD_IF_DC_LOCKED    0x0010UL  /* master DC PI locked (APP_DC)    */
#define ECAT_PD_IF_OP           0x0020UL  /* master: every slave confirmed in OP
                                             by the last state check (or the
                                             OP request): the outputs of this
                                             frame were applied. VALID alone
                                             is not enough: in SAFE-OP the
                                             WKC is complete (output SM open)
                                             but the outputs are not applied */

/* ecat_pd_cm_t.owner: who provided the outputs of the last frame */
#define ECAT_PD_OWN_APP         0UL   /* master application (CPU1 not / no longer driving) */
#define ECAT_PD_OWN_CPU1        1UL   /* CPU1's newest output image          */
#define ECAT_PD_OWN_HOLD        2UL   /* CPU1 lost: its last image held      */
#define ECAT_PD_OWN_ZERO        3UL   /* CPU1 lost: all outputs 0            */

/* ecat_pd_c1_t.ctrl */
#define ECAT_PD_C1C_OUTPUTS     0x0001UL  /* CPU1 wants to drive the outputs */

#define ECAT_PD_NO_OFFSET       0xFFFFFFFFUL  /* slave has no data in that direction */

/* one slave of the master's process image (copied from SOEM's mapping) */
typedef struct
{
    uint32_t out_off;        /* byte offset in the OUTPUT image, ECAT_PD_NO_OFFSET: none */
    uint32_t out_bits;       /* SOEM Obits                                    */
    uint32_t in_off;         /* byte offset in the INPUT image                */
    uint32_t in_bits;        /* SOEM Ibits                                    */
    uint32_t bitpos;         /* bits 0-2 Ostartbit, bits 8-10 Istartbit       */
    uint32_t state;          /* AL state when the layout was published        */
    uint32_t vendor;         /* SII identity                                  */
    uint32_t product;
    uint32_t revision;
    uint32_t addr;           /* configured station address                    */
    uint32_t name[ECAT_PD_NAME_WORDS]; /* first 16 chars of the SII name, LE, 0-padded */
} ecat_pd_slave_t;           /* 56 bytes */

/* CM -> CPU1: inputs of one master cycle */
typedef struct
{
    uint32_t seq_begin;      /* written first                                 */
    uint32_t cycle;          /* master cycle number (low 32 bits)             */
    int32_t  wkc;            /* working counter, < 0: no frame                */
    uint32_t flags;          /* ECAT_PD_IF_*                                  */
    uint32_t out_seq;        /* CPU1 output image sent in this frame (0: none) */
    uint32_t t_send_lo;      /* IPC counter (SYSCLK ticks, shared by all       */
    uint32_t t_send_hi;      /* cores) just before the frame was sent         */
    uint32_t t_pub_lo;       /* IPC counter when the image was complete       */
    uint32_t t_pub_hi;
    uint32_t dc_lo;          /* DC system time of this frame (ns), 0 w/o DC  */
    uint32_t dc_hi;
    uint32_t seq_end;        /* written last: == seq_begin when complete      */
    uint32_t data[ECAT_PD_MAX_WORDS32];
} ecat_pd_in_t;              /* 48 + 256 bytes */

/* CPU1 -> CM: one output image */
typedef struct
{
    uint32_t seq_begin;      /* written first                                 */
    uint32_t tick;           /* CPU1 control-loop tick                        */
    uint32_t in_seq;         /* input image the outputs were computed from    */
    uint32_t nbytes;         /* bytes of data written (= layout obytes)       */
    uint32_t t_write_lo;     /* IPC counter when the image was complete       */
    uint32_t t_write_hi;
    uint32_t layout;         /* ecat_pd_cm.layout_gen the image was built for */
    uint32_t seq_end;        /* written last                                  */
    uint32_t data[ECAT_PD_MAX_WORDS32];
} ecat_pd_out_t;             /* 32 + 256 bytes */

typedef struct
{
    uint32_t magic;          /* ECAT_PD_CM_MAGIC                              */
    uint32_t version;        /* ECAT_PD_VERSION                               */
    uint32_t layout_gen;     /* != 0: current layout (new value per mapping   */
                             /* and per CM run); 0 while the layout changes   */
    uint32_t state;          /* ECAT_PD_ST_*                                  */
    uint32_t slavecount;     /* slaves of the master (table: first 8)         */
    uint32_t obytes;         /* output image size (bytes)                     */
    uint32_t ibytes;         /* input image size (bytes)                      */
    uint32_t cycle_ns;       /* master cycle                                  */
    int32_t  expected_wkc;
    uint32_t ticks_per_us;   /* IPC counter rate of the time stamps           */
    uint32_t in_seq;         /* newest complete input image (in[in_seq % 3])  */
    uint32_t owner;          /* ECAT_PD_OWN_*, last frame                     */
    uint32_t out_seq_used;   /* newest CPU1 output image the master sent      */
    uint32_t policy;         /* loss policy (APP_PD_LOSS_*)                   */
    uint32_t timeout_us;     /* CPU1 output timeout                           */
    uint32_t heartbeat;      /* +1 per master cycle and per layout change     */
    ecat_pd_slave_t slave[ECAT_PD_MAX_SLAVES];
    ecat_pd_in_t    in[ECAT_PD_NBUF];
} ecat_pd_cm_t;              /* 64 + 448 + 912 = 1424 bytes */

typedef struct
{
    uint32_t magic;          /* ECAT_PD_C1_MAGIC while attached (written last
                                by ecat_pd_cpu1_init), 0 after detach        */
    uint32_t version;        /* ECAT_PD_VERSION                               */
    uint32_t ctrl;           /* ECAT_PD_C1C_*                                 */
    uint32_t layout_ack;     /* ecat_pd_cm.layout_gen accepted by CPU1        */
    uint32_t out_seq;        /* newest complete output image (out[out_seq % 3]) */
    uint32_t heartbeat;      /* +1 per CPU1 control-loop tick                 */
    uint32_t in_seq_read;    /* newest input image CPU1 has read              */
    uint32_t period_ns;      /* CPU1 control-loop period (information)        */
    uint32_t reserved[8];
    ecat_pd_out_t   out[ECAT_PD_NBUF];
} ecat_pd_c1_t;              /* 64 + 864 = 928 bytes */

/* layout checks (sizeof counts 16-bit words on C28x) */
typedef char ecat_pd_check_slave[(ECAT_SIZEOF_BYTES(ecat_pd_slave_t) == 56UL) ? 1 : -1];
typedef char ecat_pd_check_in[(ECAT_SIZEOF_BYTES(ecat_pd_in_t) == (48UL + ECAT_PD_MAX_BYTES)) ? 1 : -1];
typedef char ecat_pd_check_out[(ECAT_SIZEOF_BYTES(ecat_pd_out_t) == (32UL + ECAT_PD_MAX_BYTES)) ? 1 : -1];
typedef char ecat_pd_check_cm[(ECAT_SIZEOF_BYTES(ecat_pd_cm_t) == 1424UL) ? 1 : -1];
typedef char ecat_pd_check_c1[(ECAT_SIZEOF_BYTES(ecat_pd_c1_t) == 928UL) ? 1 : -1];
/* ecat_pd_cm must fit CMTOCPU1MSGRAM1 (2 KB), ecat_pd_c1 the upper KB of
 * CPU1TOCMMSGRAM0 (it must not reach CPU1TOCMMSGRAM1, the boot ROM's) */
typedef char ecat_pd_check_cm_fit[(ECAT_SIZEOF_BYTES(ecat_pd_cm_t) <= 2048UL) ? 1 : -1];
typedef char ecat_pd_check_c1_fit[(ECAT_SIZEOF_BYTES(ecat_pd_c1_t) <= 1024UL) ? 1 : -1];

/* Defined once per core: cm_slaveinfo/ecat_pd_cm.c (CM, and the host
 * tests), cpu1/ecat_pd_cpu1.c (CPU1). */
extern volatile ecat_pd_cm_t ecat_pd_cm;
extern volatile ecat_pd_c1_t ecat_pd_c1;

#define ECAT_PD_CM_ADDR_C1      0x20080400UL   /* CM byte addresses         */
#define ECAT_PD_CM_ADDR_CM      0x20082800UL
#define ECAT_PD_C1_ADDR_C1      0x00039200UL   /* CPU1 word addresses       */
#define ECAT_PD_C1_ADDR_CM      0x00038400UL

/* Memory barrier between the sequence words and the data. Cortex-M4: DMB
 * (architecturally required for ordering towards the other bus master;
 * the CM has no data cache on SRAM/MSGRAM, the flash caches only cover
 * flash). C28x: none needed (accesses are volatile, issued in program
 * order; no cache). Host tests (gcc, also on weakly ordered ARM64): full
 * fence; a test build may pre-define it (negative control). */
#if defined(ECAT_PD_BARRIER)
/* defined by the build */
#elif defined(__TI_ARM__)
#include <arm_acle.h>
#define ECAT_PD_BARRIER()       _dmb()
#elif defined(__TMS320C28XX__)
#define ECAT_PD_BARRIER()       ((void)0)
#elif defined(__GNUC__)
#define ECAT_PD_BARRIER()       __atomic_thread_fence(__ATOMIC_SEQ_CST)
#else
#error "ECAT_PD_BARRIER() not defined for this compiler"
#endif

/* next sequence number: 1, 2, ..., 0xFFFFFFFF, 1, ... (0 = none). The
 * casts keep it 32-bit where unsigned long is 64-bit (host tests). */
#define ECAT_PD_SEQ_NEXT(s)     (((uint32_t)((uint32_t)(s) + 1UL) == 0UL) ? (uint32_t)1UL \
                                                                        : (uint32_t)((uint32_t)(s) + 1UL))

#endif /* ECAT_PD_IPC_H */
