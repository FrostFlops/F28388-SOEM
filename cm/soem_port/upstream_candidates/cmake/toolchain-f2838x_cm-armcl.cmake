# Example toolchain file: SOEM for the TI F2838x CM core with TI Arm CGT
# (armcl, 20.2.x LTS), the compiler and core options of C2000Ware 26.02's
# CM projects. Use together with cmake/f2838x_cm.cmake:
#
#   cmake -G Ninja -S <SOEM> -B build \
#         -DCMAKE_TOOLCHAIN_FILE=<this file> \
#         -DC2000WARE_ROOT=C:/ti/C2000Ware_26_02_00_00 \
#         -C <options>.cmake -DSOEM_BUILD_SAMPLES=OFF
#   cmake --build build --target soem
#
# The samples need stdio/argv and a linker command file; they are not built.

set(CMAKE_SYSTEM_NAME f2838x_cm)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(TI_CGT_ARM "C:/ti/ti-cgt-arm_20.2.7.LTS" CACHE PATH "TI Arm code generation tools")
set(CMAKE_C_COMPILER "${TI_CGT_ARM}/bin/armcl.exe")
set(CMAKE_AR "${TI_CGT_ARM}/bin/armar.exe" CACHE FILEPATH "archiver")

# C2000Ware CM project options (ethernet_ex2_phy_loopback.projectspec) +
# the defaults CCS adds for Cortex-M (see cm/build/targets.py).
set(CMAKE_C_FLAGS_INIT
    "-mv7M4 --code_state=16 --float_support=none -me --diag_warning=225 --diag_wrap=off --display_error_number --gen_func_subsections=on")

# armcl does not search its own include directory unless TI_ARM_C_DIR is set
set(CMAKE_C_STANDARD_INCLUDE_DIRECTORIES "${TI_CGT_ARM}/include")

# No linker command file / RTS start-up here: only libraries are built.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

# Platform/f2838x_cm.cmake next to this file (bare-metal defaults)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")
