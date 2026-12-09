# SOEM build options for the F2838x CM port ("cm8" profile: up to 8 slaves).
#
# This is a CMake *initial cache* file, i.e. exactly SOEM v2's own option
# mechanism (CMakeLists.txt: set(EC_xxx <default> CACHE STRING ...) feeding
# include/soem/ec_options.h.in through configure_file()):
#
#   * Linux / any CMake build of upstream SOEM with the same options:
#       cmake -C <this file> -S third_party/SOEM -B build
#   * CM build (cm/build/build.py): tools/gen_ec_options.py reads the
#     upstream defaults from third_party/SOEM/CMakeLists.txt, applies this
#     file on top (same precedence as "cmake -C") and does what
#     configure_file() does, into out/<target>/<config>/gen/soem/ec_options.h.
#
# Only "set(<EC_name> <value> CACHE <type> <doc>)" lines are allowed here;
# every name must exist upstream (the generator rejects typos). Anything not
# listed keeps the upstream default. Never edit a generated ec_options.h.

# 8 slaves + the virtual slave 0 (wkc < EC_MAXSLAVE check, src/ec_config.c:76)
set(EC_MAXSLAVE 9 CACHE STRING "max. number of slaves in array")
# one group
set(EC_MAXGROUP 1 CACHE STRING "max. number of groups")
# Frame buffers = datagram indices that can be in flight at once. Worst
# case on this single-context port is ecx_send_processdata(): one frame per
# IO segment with LRW, and nsegments + 1 frames when a slave sets BlockLRW
# (LRD over the input segments, then LWR over the output segments,
# src/ec_main.c:2559-2639). Nothing else is outstanding at that moment (all
# blocking calls have released their index). So EC_MAXBUF must be
# >= EC_MAXIOSEGMENTS + 1 (true here: 4 >= 3 + 1); with less,
# ecx_getindex() hands out an index that is still in use and
# ecx_pushindex() silently drops it (src/ec_main.c:2456-2466). The
# application (cm_slaveinfo/ecat_app.c) also checks the frames a mapping
# really needs against EC_MAXBUF at run time.
set(EC_MAXBUF 4 CACHE STRING "number of frame buffers per channel (tx, rx1 rx2)")
# blocking SDOs from one context need 2; v2 cyclic mailbox not used
set(EC_MBXPOOLSIZE 4 CACHE STRING "number of mailboxes in pool")
# one LRW frame (max. 1486 data bytes) per segment; 3 segments carry up to
# 1466 + 2 x 1486 = 4438 bytes (> the application's 4 KB IOmap) and leave
# EC_MAXBUF = 4 enough for the BlockLRW case (see EC_MAXBUF above)
set(EC_MAXIOSEGMENTS 3 CACHE STRING "max. number of IO segments per group")
set(EC_MAXELIST 16 CACHE STRING "max. entries in EtherCAT error list")
# ec_eepromPDOt lives on the stack in ecx_map_sii (src/ec_config.c): 0x200 -> ~3 KB
set(EC_MAXEEPDO 0x40 CACHE STRING "max. eeprom PDO entries")
# only used by ec_adaptert ("emac0")
set(EC_MAXLEN_ADAPTERNAME 16 CACHE STRING "max. adapter name length")

# Kept at the upstream defaults on purpose (listed for visibility):
#   EC_BUFSIZE      EC_MAXECATFRAME  (full 1518-byte frames: mailboxes, LRW)
#   EC_MAXMBX       1486             (must be >= every slave's SII mailbox size,
#                                     otherwise its mailbox is disabled)
#   EC_MAXEEPBITMAP 128              (4 KB SII cache; bytes beyond it read 0xFF)
#   EC_MAX_MAPT     1                (no threads on the CM; checked in oshw.c)
#   EC_TIMEOUTRET   2000 us, EC_TIMEOUTSTATE 2 s, EC_TIMEOUTRXM 700 ms
#   EC_PRIMARY_MAC  01:01:01:01:01:01 (frames byte-identical with Linux SOEM)

# Debug output (upstream option(), a compile definition, not in ec_options.h)
set(EC_DEBUG OFF CACHE BOOL "Enable debug output")
