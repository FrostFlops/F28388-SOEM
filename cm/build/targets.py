"""Build definitions for E:/C2000/ecat_master/cm, read by build.py.

Placeholders expanded in every path / argument:
  {CM}          E:/C2000/ecat_master/cm            (this tree)
  {ECAT}        E:/C2000/ecat_master
  {SOEM}        {ECAT}/third_party/SOEM            (pristine upstream checkout)
  {C2000WARE}   C2000Ware root   (env C2000WARE_ROOT, default C:/ti/C2000Ware_26_02_00_00)
  {CGT_ARM}     TI Arm CGT       (env CGT_ARM,  default C:/ti/ti-cgt-arm_20.2.7.LTS)
  {CGT_C2000}   TI C2000 CGT     (env CGT_C2000, default D:/ccs21/ccs/tools/compiler/ti-cgt-c2000_25.11.1.LTS)
  {PYTHON}      the Python running build.py
  {TARGET} {CONFIG} {OUT} {GEN}   per target/configuration output dirs
  {DRIVERLIB}   Debug or Release (prebuilt driverlib variant, --driverlib)

C2000Ware files are used IN PLACE and read-only (sources compiled into our
out/ tree, .cmd and .lib passed to the linker). build.py records a SHA-256
of every one of them in out/<target>/<config>/build_manifest.json.

Include search order for a source file (first match wins; for #include "x"
the directory of the including file is searched before all of these):
  1. group['includes']          per source group, in the listed order
  2. {GEN}                      generated headers of this target/config
  3. target['includes']         in the listed order
  4. profile['platform_includes'] (C2000Ware device_support + driverlib)
  5. the compiler's own include directory
"""

# --------------------------------------------------------------------------
# Toolchain profiles = the C2000Ware 26.02 project options, copied.
#
# CM:   driverlib/f2838x/examples/cm/ethernet/CCS/ethernet_ex2_phy_loopback.projectspec
#       configuration CM_RAM / CM_FLASH:
#         compiler "--opt_level=off ... --define=DEBUG --float_support=none
#                   [--define=_FLASH] -mv7M4 -me --diag_warning=225"
#         linker   "--stack_size=1024 --heap_size=1024 --library=libc.a [--define RAM]"
#       plus what CCS adds for a Cortex-M project (seen in the CCS-generated
#       makefile of a c2k-built CM example): --code_state=16 --diag_wrap=off
#       --display_error_number --gen_func_subsections=on, and on the link
#       line -i<cgt>/lib -i<cgt>/include --reread_libs --warn_sections
#       --rom_model --xml_link_info.
# CPU1: driverlib/f2838x/examples/cm/ethernet/CCS/ethernet_c28x_config.projectspec
#       configuration CPU1_RAM / CPU1_FLASH:
#         compiler "--opt_level=off -v28 -ml -mt --cla_support=cla2
#                   --float_support=fpu64 --tmu_support=tmu0 --define=DEBUG
#                   --define=CPU1 [--define RAM | --define=_FLASH]
#                   --diag_warning=225 --diag_suppress=10063"
#                   (+ --define=ETHERNET, only meaningful for TI's own source)
#         linker   "--entry_point code_start --stack_size=0x3F8 --heap_size=0x200"
#       plus the CCS device defaults for TMS320F28388D (CCS-generated
#       makefile): --idiv_support=idiv0 --vcu_support=vcrc --abi=eabi and the
#       same diag/link options as above.
# --------------------------------------------------------------------------
PROFILES = {
    'cm': {
        'title': 'F2838x CM (Cortex-M4), TI Arm CGT',
        'cc': '{CGT_ARM}/bin/armcl.exe',
        'cgt_root': '{CGT_ARM}',
        'arch': ['-mv7M4', '--code_state=16', '--float_support=none', '-me'],
        'opt': '--opt_level=off',
        'flags': ['--diag_warning=225', '--diag_wrap=off', '--display_error_number',
                  '--gen_func_subsections=on'],
        'defines': ['DEBUG'],
        'platform_includes': ['{C2000WARE}/device_support/f2838x/common/include',
                              '{C2000WARE}/driverlib/f2838x/driverlib_cm'],
        'configs': {
            'CM_RAM': {
                'defines': [],
                'lflags': ['--define=RAM'],
                'cmd': '{C2000WARE}/device_support/f2838x/common/cmd/2838x_RAM_lnk_cm.cmd',
            },
            'CM_FLASH': {
                'defines': ['_FLASH'],
                'lflags': [],
                'cmd': '{C2000WARE}/device_support/f2838x/common/cmd/2838x_FLASH_lnk_cm.cmd',
            },
        },
        'stack_size': '1024',
        'heap_size': '1024',
        'lflags': ['-i{CGT_ARM}/lib', '-i{CGT_ARM}/include', '--reread_libs',
                   '--warn_sections', '--rom_model'],
        'libs': ['{C2000WARE}/driverlib/f2838x/driverlib_cm/ccs/{DRIVERLIB}/driverlib_cm.lib',
                 '-llibc.a'],
        'size_unit': 'bytes',
        'c2k_device_id': 'Cortex M.TMS320F28388D',
    },
    'c28_cpu1': {
        'title': 'F2838x CPU1 (C28x), TI C2000 CGT',
        'cc': '{CGT_C2000}/bin/cl2000.exe',
        'cgt_root': '{CGT_C2000}',
        'arch': ['-v28', '-ml', '-mt', '--cla_support=cla2', '--float_support=fpu64',
                 '--idiv_support=idiv0', '--tmu_support=tmu0', '--vcu_support=vcrc',
                 '--abi=eabi'],
        'opt': '--opt_level=off',
        'flags': ['--diag_suppress=10063', '--diag_warning=225', '--diag_wrap=off',
                  '--display_error_number', '--gen_func_subsections=on'],
        'defines': ['DEBUG', 'CPU1'],
        'platform_includes': ['{C2000WARE}/device_support/f2838x/common/include',
                              '{C2000WARE}/driverlib/f2838x/driverlib'],
        'configs': {
            'CPU1_RAM': {
                'defines': ['RAM'],
                'lflags': [],
                'cmd': '{C2000WARE}/device_support/f2838x/common/cmd/2838x_RAM_lnk_cpu1.cmd',
            },
            'CPU1_FLASH': {
                'defines': ['_FLASH'],
                'lflags': [],
                'cmd': '{C2000WARE}/device_support/f2838x/common/cmd/2838x_FLASH_lnk_cpu1.cmd',
            },
        },
        'stack_size': '0x3F8',
        'heap_size': '0x200',
        'lflags': ['-i{CGT_C2000}/lib', '-i{CGT_C2000}/include', '--reread_libs',
                   '--warn_sections', '--rom_model', '--entry_point=code_start'],
        'libs': ['{C2000WARE}/driverlib/f2838x/driverlib/ccs/{DRIVERLIB}/driverlib.lib',
                 '-llibc.a'],
        'size_unit': '16-bit words',
        'c2k_device_id': 'TMS320C28XX.TMS320F28388D',
    },
}

# --------------------------------------------------------------------------
# Targets
#
# keys:
#   profile        key of PROFILES
#   configs        configuration names (from the profile) this target is
#                  built in; --config only selects among these
#   kind           'image' (compile + link, default) or 'objects' (compile only)
#   default        built when no target is named on the command line
#   groups         source groups: name, root, files (globs relative to root),
#                  exclude (globs), includes, defines, cflags,
#                  third_party (warnings shown but never fatal with --strict)
#   includes       target-wide include dirs (search step 3)
#   defines        target-wide -D
#   gen            generated-header steps, run before compiling, output into
#                  {GEN}; either {'builtin': name} or {'cmd': [...]} with
#                  'inputs' (for up-to-date checks) and 'outputs' (relative
#                  to {GEN}, checked after the command ran)
#   cmd_override   {config: .cmd} replacing the profile's linker command file
#                  (build.py --stock-cmd ignores it)
#   link_cmds      extra linker command files, after the profile's .cmd
#   stack_size / heap_size   override the profile default
#   symbol_checks  {symbol: expected address} verified in the .map file
#   symbol_ranges  {config: {symbol: (lo, hi)}}: lo <= address < hi in .map
# --------------------------------------------------------------------------
_C0RAM = (0x1FFFE000, 0x20000000)   # CM C0RAM (2838x_*_cm.cmd MEMORY)
_C2KW_SRC = '{C2000WARE}/device_support/f2838x/common/source'
# CPU1 <-> CM process-data interface (common/ecat_pd_ipc.h): only in the PD
# targets ecat_cpu1_esc_pd / ecat_cm_pd; every other target compiles
# exactly the files it compiled before.
_CPU1_PD_FILES = ['cpu1/ecat_pd_*.c']
_CM_PD_FILES = ['cm_slaveinfo/ecat_pd_*.c']
# Phase B cycle interrupt (cm_slaveinfo/ecat_isr_cm.c, CM CPU timer 0): only
# in the targets ecat_cm_isr / ecat_cm_isr_dc.
_CM_ISR_FILES = ['cm_slaveinfo/ecat_isr_cm.c']

TARGETS = {
    'ecat_cpu1': {
        'title': 'CPU1 companion: clocks, J4 EMAC pinmux + PHY pins, boot CM, '
                 'forward CM log to SCIA, LED1',
        'profile': 'c28_cpu1',
        'configs': ['CPU1_RAM', 'CPU1_FLASH'],
        'default': True,
        'groups': [
            {'name': 'app', 'root': '{CM}', 'files': ['cpu1/*.c'],
             'exclude': _CPU1_PD_FILES},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['device.c', 'f2838x_codestartbranch.asm']},
        ],
        'includes': ['{CM}/common', '{CM}/cpu1'],
        'defines': [],
        'link_cmds': ['{CM}/link/cpu1_ecat_sections.cmd'],
        'symbol_checks': {'ecat_c1_to_cm': 0x00039000, 'ecat_cm_log': 0x00038000},
    },
    # Same companion + the CPU1 ESC bring-up from cm/cpu1_esc/ (separate
    # work, compiled unmodified). Not default: that folder is maintained
    # elsewhere and may change under us.
    'ecat_cpu1_esc': {
        'title': 'CPU1 companion + on-chip ESC bring-up (cm/cpu1_esc) for the '
                 'J4<->J5 master/slave test',
        'profile': 'c28_cpu1',
        'configs': ['CPU1_RAM', 'CPU1_FLASH'],
        'default': False,
        'groups': [
            {'name': 'app', 'root': '{CM}', 'files': ['cpu1/*.c'],
             'exclude': _CPU1_PD_FILES},
            {'name': 'esc', 'root': '{CM}', 'files': ['cpu1_esc/*.c']},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['device.c', 'f2838x_codestartbranch.asm']},
        ],
        'includes': ['{CM}/common', '{CM}/cpu1', '{CM}/cpu1_esc'],
        'defines': ['ECAT_CPU1_WITH_ESC=1'],
        'link_cmds': ['{CM}/link/cpu1_ecat_sections.cmd'],
        'symbol_checks': {'ecat_c1_to_cm': 0x00039000, 'ecat_cm_log': 0x00038000},
    },
    # ecat_cpu1_esc + the master's APPLICATION side on CPU1: a 1 kHz control
    # loop (CPU timer 0 ISR, cpu1/ecat_pd_demo.c) on the CM master's process
    # data through the message RAMs (cpu1/ecat_pd_cpu1.c,
    # common/ecat_pd_ipc.h, link/cpu1_pd_sections.cmd). Pairs with the CM
    # target ecat_cm_pd. The ESC part (slave PDI side) is the same as in
    # ecat_cpu1_esc. Not default, like ecat_cpu1_esc (cm/cpu1_esc is
    # maintained elsewhere).
    'ecat_cpu1_esc_pd': {
        'title': 'CPU1 companion + on-chip ESC + process-data demo (1 kHz control '
                 'loop on the CM master process data)',
        'profile': 'c28_cpu1',
        # CPU1_RAM does not fit: C2000Ware's 2838x_RAM_lnk_cpu1.cmd puts
        # .const (~2.4 K words here: 16-bit chars) in RAMLS5 or RAMLS6
        # (2 K words each), and ecat_cpu1_esc RAM is nearly full already.
        'configs': ['CPU1_FLASH'],
        'default': False,
        'groups': [
            {'name': 'app', 'root': '{CM}', 'files': ['cpu1/*.c']},
            {'name': 'esc', 'root': '{CM}', 'files': ['cpu1_esc/*.c']},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['device.c', 'f2838x_codestartbranch.asm']},
        ],
        'includes': ['{CM}/common', '{CM}/cpu1', '{CM}/cpu1_esc'],
        'defines': ['ECAT_CPU1_WITH_ESC=1', 'ECAT_CPU1_WITH_PD=1'],
        'link_cmds': ['{CM}/link/cpu1_ecat_sections.cmd', '{CM}/link/cpu1_pd_sections.cmd'],
        'symbol_checks': {'ecat_c1_to_cm': 0x00039000, 'ecat_cm_log': 0x00038000,
                          'ecat_pd_c1': 0x00039200, 'ecat_pd_cm': 0x00038400},
    },
    # ecat_cpu1_esc + two scope test points handed to the CM (GPIO27 = J2-7,
    # GPIO9 = J2-3 on the controlCARD's FSI header, common/ecat_ipc.h
    # ECAT_SCOPE_PIN_*) for the cycle-interrupt master ecat_cm_isr*.
    # Everything else is ecat_cpu1_esc (same sources, one more define).
    'ecat_cpu1_esc_scope': {
        'title': 'ecat_cpu1_esc + scope test points GPIO27 (J2-7) / GPIO9 (J2-3) '
                 'handed to the CM',
        'profile': 'c28_cpu1',
        'configs': ['CPU1_RAM', 'CPU1_FLASH'],
        'default': False,
        'groups': [
            {'name': 'app', 'root': '{CM}', 'files': ['cpu1/*.c'],
             'exclude': _CPU1_PD_FILES},
            {'name': 'esc', 'root': '{CM}', 'files': ['cpu1_esc/*.c']},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['device.c', 'f2838x_codestartbranch.asm']},
        ],
        'includes': ['{CM}/common', '{CM}/cpu1', '{CM}/cpu1_esc'],
        'defines': ['ECAT_CPU1_WITH_ESC=1', 'ECAT_CPU1_SCOPE_PINS=1'],
        'link_cmds': ['{CM}/link/cpu1_ecat_sections.cmd'],
        'symbol_checks': {'ecat_c1_to_cm': 0x00039000, 'ecat_cm_log': 0x00038000},
    },
    'ecat_cm_probe': {
        'title': 'CM raw EtherCAT probe: EMAC + DP83822 polled NIC, BRD every '
                 '100 ms, statistics in g_probe',
        'profile': 'cm',
        'configs': ['CM_RAM', 'CM_FLASH'],
        'default': True,
        'groups': [
            {'name': 'app', 'root': '{CM}', 'files': ['cm_probe/*.c']},
            {'name': 'nic', 'root': '{CM}', 'files': ['nic/*.c']},
            {'name': 'cm_common', 'root': '{CM}', 'files': ['cm_common/*.c']},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['cm.c', 'startup_cm.c']},
        ],
        'includes': ['{CM}/common', '{CM}/cm_common', '{CM}/nic', '{CM}/cm_probe'],
        'defines': [],
        'gen': [
            {'name': 'build_info', 'builtin': 'build_info',
             'outputs': ['ecat_build_info.h']},
        ],
        # C2000Ware's 2838x_FLASH_lnk_cm.cmd puts .text (>> SECTOR0|SECTOR1)
        # and .cinit (> SECTOR0) in the same 16 KB sector; with ~20 KB of
        # .text at --opt_level=off the split fills SECTOR0 and the link fails
        # (error #10099 for .cinit, reproduce with --stock-cmd). TI's own
        # 2838x_FLASH_lnk_shared_cm.cmd (CM_FLASH of examples/cm/usb) differs
        # only in .text/.const >> SECTOR0..2, .cinit > SECTOR2, 1-byte-shorter
        # RAM lengths and two DCSM sections. link/cm_probe_flash.cmd is that
        # file with one change: .vftable in C0RAM (flash vector table was a
        # never-programmed cinit target, see the header of that file).
        'cmd_override': {
            'CM_FLASH': '{CM}/link/cm_probe_flash.cmd',
        },
        'link_cmds': ['{CM}/link/cm_ecat_sections.cmd'],
        'stack_size': '2048',      # profile default 1024; log formatting buffers live on the stack
        'symbol_checks': {'ecat_c1_to_cm': 0x20080000, 'ecat_cm_log': 0x20082000},
        'symbol_ranges': {'CM_FLASH': {'vectorTableFlash': _C0RAM}},
    },

    # ----------------------------------------------------------------------
    # Demonstration / self-test of the features a SOEM port needs (not built
    # by default): upstream SOEM compiled IN PLACE from the pristine
    # third_party/SOEM checkout, port + shim headers from another folder in
    # front of it, and ec_options.h generated at build time from upstream's
    # ec_options.h.in. The port files here are the compile-only research
    # probe (research/03_upstream_split_probe); the real port will live in
    # cm/soem_port/ and become a group of an 'image' target.
    # ----------------------------------------------------------------------
    'soem_layout_check': {
        'title': 'compile-only check: upstream SOEM in place + separate port + '
                 'generated ec_options.h',
        'profile': 'cm',
        'configs': ['CM_FLASH'],
        'kind': 'objects',
        'default': False,
        'groups': [
            {'name': 'soem_upstream', 'root': '{SOEM}', 'third_party': True,
             'files': ['src/*.c', 'oshw/rtk/nicdrv.c'],
             'cflags': ['--c11']},
            {'name': 'soem_port', 'root': '{ECAT}/research/03_upstream_split_probe',
             'files': ['port/*.c'], 'cflags': ['--c11']},
        ],
        # port + shims first, then upstream SOEM's own include dirs
        'includes': ['{ECAT}/research/03_upstream_split_probe/shim',
                     '{ECAT}/research/03_upstream_split_probe/port',
                     '{SOEM}/include', '{SOEM}/osal', '{SOEM}/oshw/rtk'],
        'defines': [],
        'gen': [
            {'name': 'ec_options',
             'cmd': ['{PYTHON}', '-I',
                     '{ECAT}/research/03_upstream_split_probe/tools/gen_ec_options.py',
                     '{SOEM}/include/soem/ec_options.h.in', '{GEN}/soem/ec_options.h',
                     'EC_MAXSLAVE=9', 'EC_MAXBUF=4', 'EC_MBXPOOLSIZE=4', 'EC_MAXGROUP=1',
                     'EC_MAXIOSEGMENTS=4', 'EC_MAXELIST=16', 'EC_MAXEEPDO=0x40',
                     'EC_PRIMARY_MAC=02:00:00:00:28:38'],
             'inputs': ['{ECAT}/research/03_upstream_split_probe/tools/gen_ec_options.py',
                        '{SOEM}/include/soem/ec_options.h.in'],
             'outputs': ['soem/ec_options.h']},
        ],
    },
}


# --------------------------------------------------------------------------
# SOEM images (CM): upstream SOEM compiled IN PLACE from the pristine
# third_party/SOEM checkout, the f2838x_cm port from cm/soem_port, the EMAC
# NIC layer from cm/nic, the application from cm/cm_slaveinfo.
#
# Upstream sources: exactly the list of upstream's own
# add_library(soem ...) (third_party/SOEM/CMakeLists.txt). Unreferenced
# functions are dropped by the linker (--gen_func_subsections=on), so
# FoE/EoE/SoE cost nothing unless the application calls them.
#
# Include search order for every SOEM / port / app file (build.py puts
# {GEN} after the group includes, i.e. first here):
#   {GEN}                          soem/ec_options.h (generated)
#   {SOEM}/include                 soem/*.h          (upstream, unmodified)
#   {SOEM}/osal                    osal.h            (upstream, unmodified)
#   soem_port/osal/f2838x_cm       osal_defs.h       (port)
#   soem_port/oshw/f2838x_cm       oshw.h nicdrv.h oshw_mac*.h (port)
#   project dirs, then C2000Ware, then the compiler.
# No upstream port directory (osal/linux, oshw/rtk, ...) is on the path.
# --------------------------------------------------------------------------
import os as _os
import sys as _sys

_HERE = _os.path.dirname(_os.path.abspath(__file__))
_CM_DIR = _os.path.dirname(_HERE)
_SOEM_DIR = _os.path.join(_os.path.dirname(_CM_DIR), 'third_party', 'SOEM')
SOEM_OPTIONS_FILE = '{CM}/soem_port/config/f2838x_cm_options.cmake'

SOEM_UPSTREAM_SOURCES = [
    'src/ec_base.c', 'src/ec_coe.c', 'src/ec_config.c', 'src/ec_dc.c', 'src/ec_eoe.c',
    'src/ec_foe.c', 'src/ec_main.c', 'src/ec_print.c', 'src/ec_soe.c',
]
SOEM_PORT_SOURCES = [
    'osal/f2838x_cm/osal.c',
    'oshw/f2838x_cm/oshw.c',
    'oshw/f2838x_cm/nicdrv.c',
    'oshw/f2838x_cm/oshw_mac_f2838x_emac.c',
]


def _soem_compile_definitions():
    """EC_DEBUG is an upstream option() passed as a compile definition, not
    via ec_options.h: read it from the same options file with the same
    parser the generator uses."""
    _sys.path.insert(0, _os.path.join(_CM_DIR, 'soem_port', 'tools'))
    _dwb = _sys.dont_write_bytecode
    _sys.dont_write_bytecode = True     # no __pycache__ inside soem_port/
    try:
        import gen_ec_options as _g
        defaults, options = _g.upstream_defaults(_SOEM_DIR)
        vals = _g.initial_cache(SOEM_OPTIONS_FILE.replace('{CM}', _CM_DIR),
                                set(defaults) | set(options))
    finally:
        _sys.path.pop(0)
        _sys.dont_write_bytecode = _dwb
    flags = dict(options)
    flags.update({k: v for k, v in vals.items() if k in options})
    return [k for k, v in sorted(flags.items())
            if str(v).upper() in ('ON', 'YES', 'TRUE', 'Y', '1')]


_SOEM_DEFS = _soem_compile_definitions()
# armcl defaults to C89; SOEM v2 needs C99/C11 (ec_main.c for-loop
# declarations, anonymous unions, _Static_assert). Relaxed mode (default):
# --strict_ansi rejects constructs SOEM uses (research/02_soem.md section 5).
_SOEM_CFLAGS = ['--c11']
# Two known, harmless diagnostics INSIDE upstream files (research/02_soem.md
# section 5; listed in cm/soem_port/UPSTREAM.md): #190 enumerated type mixed
# with another type (ec_base.c:81,134 pass uint8 as ec_cmdtype), #515 void *
# assigned to a function pointer (ec_eoe.c:55, ec_foe.c:63). Suppressed for
# the upstream group only, so any NEW kind of warning still shows.
_SOEM_UPSTREAM_SUPPRESS = ['--diag_suppress=190', '--diag_suppress=515']


def _soem_image(title, extra_defines, pd=False, isr=False):
    img = {
        'title': title,
        'profile': 'cm',
        'configs': ['CM_FLASH'],     # code + 32 KB context do not fit the 94 KB RAM
        'default': True,
        # TI's projects build with --opt_level=off; the cyclic path wants
        # speed. "build.py --opt off" gives the debug variant.
        'opt': '--opt_level=2',
        'groups': [
            {'name': 'soem_upstream', 'root': '{SOEM}', 'third_party': True,
             'files': SOEM_UPSTREAM_SOURCES, 'defines': _SOEM_DEFS,
             'cflags': _SOEM_CFLAGS + _SOEM_UPSTREAM_SUPPRESS},
            {'name': 'soem_port', 'root': '{CM}/soem_port', 'files': SOEM_PORT_SOURCES,
             'defines': _SOEM_DEFS, 'cflags': _SOEM_CFLAGS},
            {'name': 'app', 'root': '{CM}', 'files': ['cm_slaveinfo/*.c'],
             'exclude': ([] if pd else _CM_PD_FILES) + ([] if isr else _CM_ISR_FILES),
             'cflags': _SOEM_CFLAGS},
            {'name': 'nic', 'root': '{CM}', 'files': ['nic/*.c']},
            {'name': 'cm_common', 'root': '{CM}', 'files': ['cm_common/*.c']},
            {'name': 'c2000ware', 'root': _C2KW_SRC, 'third_party': True,
             'files': ['cm.c', 'startup_cm.c']},
        ],
        'includes': ['{SOEM}/include', '{SOEM}/osal',
                     '{CM}/soem_port/osal/f2838x_cm', '{CM}/soem_port/oshw/f2838x_cm',
                     '{CM}/common', '{CM}/cm_common', '{CM}/nic', '{CM}/cm_slaveinfo'],
        'defines': list(extra_defines),
        'gen': [
            {'name': 'build_info', 'builtin': 'build_info',
             'outputs': ['ecat_build_info.h']},
            {'name': 'ec_options', 'always': True,
             'cmd': ['{PYTHON}', '-I', '{CM}/soem_port/tools/gen_ec_options.py',
                     '--soem', '{SOEM}', '--options', SOEM_OPTIONS_FILE,
                     '--pin', '{CM}/soem_port/config/upstream.pin',
                     '--out', '{GEN}/soem/ec_options.h', '--json', '{GEN}/soem_options.json'],
             'inputs': ['{CM}/soem_port/tools/gen_ec_options.py', SOEM_OPTIONS_FILE,
                        '{CM}/soem_port/config/upstream.pin',
                        '{SOEM}/include/soem/ec_options.h.in', '{SOEM}/CMakeLists.txt'],
             'outputs': ['soem/ec_options.h', 'soem_options.json'],
             'record': 'soem_options.json'},
        ],
        'cmd_override': {'CM_FLASH': '{CM}/link/cm_soem_flash.cmd'},
        'link_cmds': ['{CM}/link/cm_ecat_sections.cmd'],
        'stack_size': '4096',
        'heap_size': '0',
        'symbol_checks': {'ecat_c1_to_cm': 0x20080000, 'ecat_cm_log': 0x20082000},
        'symbol_ranges': {'CM_FLASH': {'vectorTableFlash': _C0RAM}},
    }
    if pd:
        img['defines'].append('APP_PD=1')
        img['link_cmds'].append('{CM}/link/cm_pd_sections.cmd')
        img['symbol_checks'].update({'ecat_pd_c1': 0x20080400, 'ecat_pd_cm': 0x20082800})
    if isr:
        # cycle in CM CPU timer 0's interrupt (NVIC level 1); the port's SOEM
        # mutexes and the MAC glue mask it with BASEPRI 0x20; the CM log's
        # IPC counter read is made interrupt-safe (cm_common/cm_time.c)
        img['defines'] += ['APP_ISR=1', 'OSAL_F2838X_CM_LOCK_BASEPRI=0x20', 'CM_TIME_IRQ_SAFE=1']
        # Interrupt_registerHandler() switches VTOR to vectorTableRAM (.vtable)
        img['symbol_ranges'] = {'CM_FLASH': {'vectorTableFlash': _C0RAM, 'vectorTableRAM': _C0RAM}}
    return img


TARGETS['ecat_cm_slaveinfo'] = _soem_image(
    'CM SOEM master: slave list, SAFE-OP -> OP, 1 ms cyclic process data '
    '(statistics in g_ecat)', [])
TARGETS['ecat_cm_slaveinfo_only'] = _soem_image(
    'CM SOEM master, slaveinfo only (no OP, no cyclic loop)', ['CM_SLAVEINFO_ONLY=1'])
# Same application with the options that change the frame sequence / cycle
# timing switched on (cm_slaveinfo/ecat_app.h): identity check refuses OP on
# a mismatch (default table = the hw/run3 chain), process-data echo check on
# slaves named C2K_ESC_TEST*, DC (static drift compensation, SYNC0, master
# PI to the reference clock, 0x092C statistics). ecat_cm_slaveinfo stays
# the hardware-proven polled image.
TARGETS['ecat_cm_master'] = _soem_image(
    'CM SOEM master: identity check (refuse OP), process-data echo check, '
    'DC (drift compensation, SYNC0, PI to the reference clock)',
    ['APP_ID_POLICY=2', 'APP_ECHO_CHECK=1', 'APP_DC=1'])
# CPU1 <-> CM process-data interface (APP_PD=1, cm_slaveinfo/ecat_pd_cm.c,
# common/ecat_pd_ipc.h, link/cm_pd_sections.cmd) on the hardware-proven
# polled master of ecat_cm_slaveinfo, with the echo check on so that the
# hand-over between CPU1 and the master's own pattern is visible. Pairs
# with the CPU1 target ecat_cpu1_esc_pd. Without a CPU1 that drives the
# outputs it behaves like ecat_cm_slaveinfo with APP_ECHO_CHECK=1 (plus the
# per-second "pd:" line). APP_DC / APP_ID_POLICY can be added with -D.
TARGETS['ecat_cm_pd'] = _soem_image(
    'CM SOEM master + CPU1 process-data interface (MSGRAM, triple-buffered '
    'images, per-slave layout)', ['APP_ECHO_CHECK=1'], pd=True)
# Phase B (research/02 section 7.3): the same master with the process-data
# exchange in a timer interrupt (APP_ISR=1, cm_slaveinfo/ecat_isr_cm.c),
# BASEPRI mutexes in the port, scope test points (with CPU1
# ecat_cpu1_esc_scope), cycle-start lateness / interrupt duration histograms
# in g_ecat.isr_*. With the PD interface (pairs with ecat_cpu1_esc_pd too)
# and the echo check, like ecat_cm_pd. The polled images above are not
# affected (APP_ISR=0 compiles the polled loop exactly as before).
TARGETS['ecat_cm_isr'] = _soem_image(
    'CM SOEM master, cycle in a timer interrupt (phase B) + PD interface + echo '
    'check + jitter histograms / scope test points', ['APP_ECHO_CHECK=1'], pd=True, isr=True)
# ... plus identity check (refuse OP) and DC (drift compensation, SYNC0, PI
# in the interrupt), i.e. the option set of ecat_cm_master.
TARGETS['ecat_cm_isr_dc'] = _soem_image(
    'CM SOEM master, cycle in a timer interrupt + DC PI + identity check + PD '
    'interface + echo check', ['APP_ID_POLICY=2', 'APP_ECHO_CHECK=1', 'APP_DC=1'], pd=True, isr=True)
