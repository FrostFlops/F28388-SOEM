# This software is dual-licensed under GPLv3 and a commercial
# license. See the file LICENSE.md distributed with this software for
# full license information.

# Platform file for the TI F2838x CM core (Cortex-M4, bare metal) with the
# TI Arm compiler (armcl / tiarmclang). Candidate for upstream SOEM as
# cmake/f2838x_cm.cmake; selected by CMakeLists.txt through
# include(cmake/${CMAKE_SYSTEM_NAME}.cmake) when a toolchain file sets
# CMAKE_SYSTEM_NAME to f2838x_cm (example: toolchain-f2838x_cm-armcl.cmake).
#
# The port needs C2000Ware's driverlib_cm headers (IPC counter as time base,
# PRIMASK helpers). As with the rt-kernel port, the Ethernet MAC is not part
# of the library: the application / BSP implements the four hooks declared
# in oshw/f2838x_cm/oshw_mac.h (an implementation for the CM EMAC + DP83822
# exists, oshw_mac_f2838x_emac.c, on top of a polled C2000Ware NIC layer).

set(C2000WARE_ROOT "" CACHE PATH "C2000Ware installation, e.g. C:/ti/C2000Ware_26_02_00_00")
if(NOT C2000WARE_ROOT)
  message(FATAL_ERROR "f2838x_cm: set C2000WARE_ROOT")
endif()

target_sources(soem PRIVATE
  osal/f2838x_cm/osal.c
  osal/f2838x_cm/osal_defs.h
  oshw/f2838x_cm/oshw.c
  oshw/f2838x_cm/oshw.h
  oshw/f2838x_cm/nicdrv.c
  oshw/f2838x_cm/nicdrv.h
  oshw/f2838x_cm/oshw_mac.h
)

target_include_directories(soem PUBLIC
  $<BUILD_INTERFACE:${SOEM_SOURCE_DIR}/osal/f2838x_cm>
  $<BUILD_INTERFACE:${SOEM_SOURCE_DIR}/oshw/f2838x_cm>
  $<INSTALL_INTERFACE:include/soem>
)

target_include_directories(soem PRIVATE
  ${C2000WARE_ROOT}/device_support/f2838x/common/include
  ${C2000WARE_ROOT}/driverlib/f2838x/driverlib_cm
)

# armcl defaults to C89; SOEM v2 needs C99/C11 (relaxed mode, which also
# accepts __attribute__((__packed__))).
if(CMAKE_C_COMPILER_ID STREQUAL "TI")
  target_compile_options(soem PRIVATE --c11)
endif()

install(FILES
  osal/f2838x_cm/osal_defs.h
  oshw/f2838x_cm/nicdrv.h
  oshw/f2838x_cm/oshw_mac.h
  DESTINATION include/soem
)
