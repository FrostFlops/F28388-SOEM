/* compile-only: sizeof() of CherryECAT core structs, read back from the -k asm (research/03_alt_masters.md) */
#include "ec_master.h"
const uint32_t sz_ec_master_t   = sizeof(ec_master_t);
const uint32_t sz_ec_slave_t    = sizeof(ec_slave_t);
const uint32_t sz_ec_datagram_t = sizeof(ec_datagram_t);
const uint32_t sz_ec_netdev_t   = sizeof(ec_netdev_t);
