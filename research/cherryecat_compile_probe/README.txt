Compile-only probe: CherryECAT core (commit 7cd8915413, Apache-2.0, downloaded to session scratch, not vendored here)
compiled with TI armcl 20.2.7 / tiarmclang 5.1.1 to estimate porting effort. No firmware is produced.
cfg/ec_config.h = copy of cherryecat_config_template.h.

2026-12-09 re-run (after the PC crash): build_probe.sh re-run OK (armcl 0 errors/217 warnings, tiarmclang 0/0),
log copied to ../03_probe_rerun_2026-12-09.log.
sizes_probe.c + obj_sizes/: sizeof(ec_master_t)=0xaa0 (2720 B), ec_slave_t=0x158 (344 B), ec_datagram_t=0x68 (104 B),
ec_netdev_t=0xe0 (224 B) with cfg/ec_config.h (armcl -O2 -k, values read from obj_sizes/sizes_probe.asm).

Note: cfg/ec_config.h is not in the public repository (CherryECAT file, Apache-2.0).
Copy cherryecat_config_template.h from the CherryECAT sources to cfg/ec_config.h before running build_probe.sh.
