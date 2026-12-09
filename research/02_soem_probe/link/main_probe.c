/* 02_soem_probe link probe: single-threaded SOEM v2.0.1 application in the
 * style of samples/simple_ng (no threads, ecx_ API only). Linked, never run.
 * PROBE_SDO   : also pull in CoE SDO read/write
 * PROBE_PRINT : also pull in ec_print.c string tables + snprintf */
#include <string.h>
#include "soem/soem.h"
#include "ecbm_hal.h"

#ifndef PROBE_IOMAP
#define PROBE_IOMAP 512
#endif

static ecx_contextt ctx;
static uint8 IOmap[PROBE_IOMAP];
volatile int g_wkc;
volatile uint32 g_val;
volatile const char *g_str;

int main(void)
{
   ec_timet next;
   int expected;

   if (ecx_init(&ctx, "emac0") <= 0) return 1;
   if (ecx_config_init(&ctx) <= 0) { ecx_close(&ctx); return 2; }
   ecx_config_map_group(&ctx, IOmap, 0);
   ecx_configdc(&ctx);
   ecx_statecheck(&ctx, 0, EC_STATE_SAFE_OP, EC_TIMEOUTSTATE * 4);
#ifdef PROBE_SDO
   {
      int size = sizeof(uint32);
      uint32 v = 0;
      ecx_SDOread(&ctx, 1, 0x1018, 0x02, FALSE, &size, &v, EC_TIMEOUTRXM);
      g_val = v;
      ecx_SDOwrite(&ctx, 1, 0x6060, 0x00, FALSE, 1, &v, EC_TIMEOUTRXM);
   }
#endif
   expected = (ctx.grouplist[0].outputsWKC * 2) + ctx.grouplist[0].inputsWKC;
   ctx.slavelist[0].state = EC_STATE_OPERATIONAL;
   ecx_send_processdata(&ctx);
   ecx_receive_processdata(&ctx, EC_TIMEOUTRET);
   ecx_writestate(&ctx, 0);
   osal_get_monotonic_time(&next);
   for (;;)
   {
      ec_timet cyc = {0, 1000000}; /* 1 ms */
      ecx_send_processdata(&ctx);
      g_wkc = ecx_receive_processdata(&ctx, 500);
      if (g_wkc < expected)
      {
         int i;
         ecx_readstate(&ctx);
         for (i = 1; i <= ctx.slavecount; i++)
         {
            if (ctx.slavelist[i].state == (EC_STATE_SAFE_OP + EC_STATE_ERROR))
            {
               ctx.slavelist[i].state = EC_STATE_SAFE_OP + EC_STATE_ACK;
               ecx_writestate(&ctx, i);
            }
            else if (ctx.slavelist[i].state == EC_STATE_NONE)
            {
               ecx_recover_slave(&ctx, i, EC_TIMEOUTRET3);
            }
            else if (ctx.slavelist[i].state < EC_STATE_SAFE_OP)
            {
               ecx_reconfig_slave(&ctx, i, EC_TIMEOUTRET3);
            }
         }
#ifdef PROBE_PRINT
         g_str = ec_ALstatuscode2string(ctx.slavelist[1].ALstatuscode);
         g_str = ecx_elist2string(&ctx);
#endif
      }
      osal_timespecadd(&next, &cyc, &next);
      osal_monotonic_sleep(&next);
   }
}
