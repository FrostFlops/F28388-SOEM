/* port_rtkshim: stand-in for lwIP <lwip/inet.h>: only htons/ntohs.
 * Cortex-M4 (little endian). RESEARCH PROBE. */
#ifndef ECSHIM_INET_H
#define ECSHIM_INET_H
#include <stdint.h>
#define ECSHIM_BSWAP16(x) ((uint16_t)((((uint16_t)(x)) << 8) | (((uint16_t)(x)) >> 8)))
#ifndef htons
#define htons(x) ECSHIM_BSWAP16(x)
#endif
#ifndef ntohs
#define ntohs(x) ECSHIM_BSWAP16(x)
#endif
#endif
