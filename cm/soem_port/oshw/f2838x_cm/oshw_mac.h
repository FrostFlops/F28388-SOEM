/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * Internal hardware interface of the f2838x_cm port.
 *
 * nicdrv.c (the SOEM side, generic) talks to the Ethernet MAC only through
 * these four functions; the C2000Ware / EMAC side implements them in
 * oshw_mac_f2838x_emac.c. This header deliberately uses no SOEM type, so
 * the MAC glue never includes SOEM headers and nicdrv.c never includes
 * C2000Ware headers.
 *
 * Semantics are those of the BSP hooks of the upstream rt-kernel port
 * (oshw/rtk/oshw.h:23-25, oshw/rtk/nicdrv.c:95-97, 263, 325-328) plus
 * oshw_mac_close():
 *  - oshw_mac_init(): bring the MAC up so that raw frames can be sent and
 *    received; return 0 on success. The MAC must accept broadcast frames
 *    and must not filter on, insert or replace the source address.
 *    mac_address: the 6 bytes of SOEM's primary source MAC (EC_PRIMARY_MAC),
 *    for information; a MAC driver may use it as its own address.
 *  - oshw_mac_send(): copy one complete Ethernet frame (DA..payload, no
 *    FCS; the MAC pads to 60 bytes and appends the FCS) and queue it.
 *    Must not keep a reference to frame (SOEM resends the same buffer).
 *    Returns the number of bytes queued (> 0) or < 0 on error. May wait a
 *    bounded time for a free TX slot.
 *  - oshw_mac_recv(): non-blocking. Copy at most one received frame
 *    (DA..payload, without FCS) into buffer and return its length; return
 *    0 if no frame is pending, < 0 on error.
 *  - oshw_mac_close(): stop using the MAC.
 * All four are called from one execution context only, except in the
 * cyclic-interrupt build (OSAL_F2838X_CM_LOCK_BASEPRI != 0): there send and
 * recv are also called from the cyclic interrupt, and the implementation
 * masks that interrupt around its non re-entrant parts.
 */

#ifndef _oshw_mac_
#define _oshw_mac_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stddef.h>

int oshw_mac_init(const uint8_t *mac_address);
int oshw_mac_send(const void *frame, size_t len);
int oshw_mac_recv(void *buffer, size_t buffer_length);
void oshw_mac_close(void);

#ifdef __cplusplus
}
#endif

#endif
