/*
 * This software is dual-licensed under GPLv3 and a commercial
 * license. See the file LICENSE.md distributed with this software for
 * full license information.
 */

/** \file
 * \brief
 * Byte order helpers and adapter list for the f2838x_cm port, plus
 * compile-time checks of the assumptions this port and the TI Arm compiler
 * make about SOEM's types (packed layouts, options).
 */

#include <string.h>
#include "oshw.h"

/* ---------------------------------------------------------------------- */
/* Compile-time checks                                                    */
/* ---------------------------------------------------------------------- */

/* Packed wire/mailbox layouts: if OSAL_PACKED were ignored by the compiler
 * these sizes would grow (padding), and frames would be built wrong. */
EC_STATIC_ASSERT(sizeof(ec_etherheadert) == 14, "ec_etherheadert must be 14 bytes");
EC_STATIC_ASSERT(sizeof(ec_comt) == 12, "ec_comt must be 12 bytes");
EC_STATIC_ASSERT(offsetof(ec_comt, index) == 3, "ec_comt.index offset");
EC_STATIC_ASSERT(offsetof(ec_comt, ADP) == 4, "ec_comt.ADP offset");
EC_STATIC_ASSERT(offsetof(ec_comt, ADO) == 6, "ec_comt.ADO offset");
EC_STATIC_ASSERT(offsetof(ec_comt, dlength) == 8, "ec_comt.dlength offset");
EC_STATIC_ASSERT(offsetof(ec_comt, irpt) == 10, "ec_comt.irpt offset");
EC_STATIC_ASSERT(sizeof(ec_mbxheadert) == 6, "ec_mbxheadert must be 6 bytes");
EC_STATIC_ASSERT(sizeof(ec_fmmut) == 16, "ec_fmmut must be 16 bytes");
EC_STATIC_ASSERT(offsetof(ec_fmmut, PhysStart) == 8, "ec_fmmut.PhysStart offset");
EC_STATIC_ASSERT(offsetof(ec_fmmut, FMMUactive) == 12, "ec_fmmut.FMMUactive offset");
EC_STATIC_ASSERT(sizeof(ec_smt) == 8, "ec_smt must be 8 bytes");
EC_STATIC_ASSERT(offsetof(ec_smt, SMflags) == 4, "ec_smt.SMflags offset");
EC_STATIC_ASSERT(sizeof(ec_state_status) == 6, "ec_state_status must be 6 bytes");
EC_STATIC_ASSERT(sizeof(ec_alstatust) == 6, "ec_alstatust must be 6 bytes");
EC_STATIC_ASSERT(sizeof(ec_SMcommtypet) == 2 + EC_MAXSM, "ec_SMcommtypet layout");
EC_STATIC_ASSERT(sizeof(ec_PDOassignt) == 2 + 2 * 256, "ec_PDOassignt layout");
EC_STATIC_ASSERT(sizeof(ec_PDOdesct) == 2 + 4 * 256, "ec_PDOdesct layout");
EC_STATIC_ASSERT(offsetof(ec_PDOdesct, PDO) == 2, "ec_PDOdesct.PDO offset");
EC_STATIC_ASSERT(sizeof(ec_SoEnamet) == 4 + EC_SOE_MAXNAME, "ec_SoEnamet layout");
EC_STATIC_ASSERT(sizeof(ec_SoElistt) == 12, "ec_SoElistt layout");
EC_STATIC_ASSERT(sizeof(ec_SoEmappingt) == 4 + 2 * EC_SOE_MAXMAPPING, "ec_SoEmappingt layout");
EC_STATIC_ASSERT(sizeof(ec_SoEattributet) == 4, "ec_SoEattributet layout");
EC_STATIC_ASSERT(sizeof(eoe_ethaddr_t) == 6, "eoe_ethaddr_t layout");
EC_STATIC_ASSERT(ETH_HEADERSIZE == 14, "ETH_HEADERSIZE");
EC_STATIC_ASSERT(EC_HEADERSIZE == 12, "EC_HEADERSIZE");

/* Options this port depends on */
EC_STATIC_ASSERT(EC_MAX_MAPT == 1, "f2838x_cm has no threads: EC_MAX_MAPT must be 1");
EC_STATIC_ASSERT(EC_MAXBUF >= 2 && EC_MAXBUF <= 256, "EC_MAXBUF must fit the datagram index byte");
/* Not asserted here: EC_MAXBUF >= frames per process-data cycle. The port
 * must also build with upstream's default options (EC_MAXBUF 16,
 * EC_MAXIOSEGMENTS 64), where only the frames actually needed matter; the
 * application checks that after ecx_config_map_group()
 * (cm_slaveinfo/ecat_app.c, see config/f2838x_cm_options.cmake). */
EC_STATIC_ASSERT(EC_BUFSIZE >= EC_MAXECATFRAME, "EC_BUFSIZE must hold a full EtherCAT frame");

/* ---------------------------------------------------------------------- */

/**
 * Host to Network byte order (i.e. to big endian).
 *
 * Note that Ethercat uses little endian byte order, except for the Ethernet
 * header which is big endian as usual.
 */
uint16 oshw_htons(uint16 host)
{
#ifdef EC_BIG_ENDIAN
   return host;
#else
   return (uint16)((uint16)(host << 8) | (uint16)(host >> 8));
#endif
}

/**
 * Network (i.e. big endian) to Host byte order.
 *
 * Note that Ethercat uses little endian byte order, except for the Ethernet
 * header which is big endian as usual.
 */
uint16 oshw_ntohs(uint16 network)
{
   return oshw_htons(network);
}

/* One fixed adapter: the CM EMAC. Static storage, nothing to free. */
static ec_adaptert oshw_adapter;

static void oshw_copy_name(char *dst, const char *src)
{
   size_t n = strlen(src);

   if (n >= (size_t)EC_MAXLEN_ADAPTERNAME)
   {
      n = (size_t)EC_MAXLEN_ADAPTERNAME - 1U;
   }
   memcpy(dst, src, n);
   dst[n] = '\0';
}

/** Create list over available network adapters.
 * @return First element in linked list of adapters
 */
ec_adaptert *oshw_find_adapters(void)
{
   oshw_copy_name(oshw_adapter.name, "emac0");
   oshw_copy_name(oshw_adapter.desc, "F2838x CM EMAC");
   oshw_adapter.next = NULL;
   return &oshw_adapter;
}

/** Free memory used by adapter collection (static here: nothing to do).
 * @param[in] adapter = First element in linked list of adapters
 */
void oshw_free_adapters(ec_adaptert *adapter)
{
   (void)adapter;
}
