02_soem_probe / port_rtkshim  (RESEARCH PROBE, compile+link only, never run)
Idea: compile SOEM's UPSTREAM oshw/rtk/nicdrv.c and oshw/rtk/oshw.c verbatim
(no forked copy) by giving them tiny stand-ins for the three rt-kernel / lwIP
headers they include. All target-specific code then lives in:
  osal_defs.h      (copy of ../port_bm/osal_defs.h, our ec_timet etc.)
  kern/kern.h      mtx_* / ASSERT / close shims
  drivers/ioctl.h  empty
  lwip/inet.h      htons/ntohs
  rtkshim.c        mtx_* implementation + oshw_mac_init/send/recv -> ecbm_hal
Include order: -Iport_rtkshim -ISOEM/oshw/rtk -ISOEM/include -ISOEM/osal -Iport_bm(last, only for ecbm_hal.h/osal.c)
