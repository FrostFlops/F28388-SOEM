03_upstream_split_probe  (compile-only research probe, never linked into firmware, never run)

Question (user request): if SOEM is ported to the F28388D CM, can the port layer be kept
completely separate from the upstream SOEM code so SOEM can later be updated from upstream?

Layout tested:
  third_party/SOEM/               upstream v2.0.1 (49fc34923b97), used READ-ONLY, unmodified:
      src/*.c, include/soem/*.h, osal/osal.h, oshw/rtk/{nicdrv.c,nicdrv.h,oshw.h}
  gen/soem/ec_options.h           generated from upstream include/soem/ec_options.h.in by
                                  tools/gen_ec_options.py (same substitution as CMake configure_file;
                                  exits with an error if upstream adds a template variable)
  shim/kern/kern.h                ~30 lines: rt-kernel names used by upstream oshw/rtk/nicdrv.c
  shim/drivers/ioctl.h            empty (nicdrv.c:35 includes it, uses nothing)
  port/osal_defs.h                CM-owned: ec_timet, OSAL_PACKED, EC_PRINT
  port/osal_cm.c                  CM-owned: osal_* on top of cm_port_time_us()
  port/oshw_cm.c                  CM-owned: oshw_mac_* -> cm_nic_init/send/recv (NIC driver)

Run:  sh build_probe.sh   (armcl 20.2.7 + tiarmclang 5.1.1, sequential; output in build_probe.log)
Result 2026-12-09: armcl 0 errors / 5 warnings (all inside upstream files, same 4 as before plus
one "unreachable" in the redundancy path of nicdrv.c); tiarmclang -Wall 0/0; after combining
upstream+port objects the only unresolved symbols are cm_nic_init/send/recv, cm_port_time_us
and C runtime helpers; `git status` of the vendored tree is clean.
