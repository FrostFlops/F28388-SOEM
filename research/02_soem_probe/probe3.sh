#!/usr/bin/env bash
# 02_soem_probe/probe3.sh -- third pass (2026-12-09, after PC crash).
# probe2.sh compiled fine but its LINK step failed (library path passed as an
# MSYS path "/c/ti/..." that armlnk cannot resolve -> libc.a not found, and
# several main_*.obj ended up in one link). This script rebuilds the
# footprint configurations from scratch into out3/ and links each variant
# separately with Windows-style paths.
#   * port_bm/ = bare-metal single-threaded SOEM port written for the probe
#   * link/    = simple_ng-style main + HAL stub + linker cmd adapted (copied)
#                from C2000Ware 2838x_FLASH_combined_sxram_lnk_cm.cmd
# Touches no board / probe / CCS workspace, runs strictly sequentially, writes
# only below this folder (out3/). SOEM tree is only read.
# Usage (Git Bash): bash probe3.sh
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
W() { cygpath -m "$1"; }               # Windows path for TI tools
SOEM="$(W "$HERE/../../third_party/SOEM")"
CGT=/c/ti/ti-cgt-arm_20.2.7.LTS
CGTW="$(W "$CGT")"
ARMCL="$CGT/bin/armcl"
PY=/c/Python314/python
OUT="$HERE/out3"
if [ "${LINK_ONLY:-0}" != 1 ]; then rm -rf "$OUT"; fi; mkdir -p "$OUT"   # LINK_ONLY=1: relink existing objects
H="$(W "$HERE")"

gen_options() { # $1=dir then NAME=VALUE pairs overriding the CMake defaults
  local dir="$1"; shift
  declare -A v=(
    [EC_BUFSIZE]=EC_MAXECATFRAME [EC_MAXBUF]=16 [EC_MAXEEPBITMAP]=128
    [EC_MAXEEPBUF]="EC_MAXEEPBITMAP << 5" [EC_LOGGROUPOFFSET]=16 [EC_MAXELIST]=64
    [EC_MAXNAME]=40 [EC_MAXSLAVE]=200 [EC_MAXGROUP]=2 [EC_MAXIOSEGMENTS]=64
    [EC_MAXMBX]=1486 [EC_MBXPOOLSIZE]=32 [EC_MAXEEPDO]=0x200 [EC_MAXSM]=8
    [EC_MAXFMMU]=4 [EC_MAXLEN_ADAPTERNAME]=128 [EC_MAX_MAPT]=1 [EC_MAXODLIST]=1024
    [EC_MAXOELIST]=256 [EC_SOE_MAXNAME]=60 [EC_SOE_MAXMAPPING]=64
    [EC_TIMEOUTRET]=2000 [EC_TIMEOUTRET3]="EC_TIMEOUTRET * 3" [EC_TIMEOUTSAFE]=20000
    [EC_TIMEOUTEEP]=20000 [EC_TIMEOUTTXM]=20000 [EC_TIMEOUTRXM]=700000
    [EC_TIMEOUTSTATE]=2000000 [EC_DEFAULTRETRIES]=3
    [EC_PRIMARY_MAC_ARRAY]="{0x0101, 0x0101, 0x0101}"
    [EC_SECONDARY_MAC_ARRAY]="{0x0404, 0x0404, 0x0404}")
  local kv; for kv in "$@"; do v[${kv%%=*}]="${kv#*=}"; done
  mkdir -p "$dir/soem"
  local sedargs=() k
  for k in "${!v[@]}"; do sedargs+=(-e "s|@$k@|${v[$k]}|g"); done
  sed "${sedargs[@]}" "$HERE/../../third_party/SOEM/include/soem/ec_options.h.in" > "$dir/soem/ec_options.h"
  if grep -q '@' "$dir/soem/ec_options.h"; then echo "unreplaced @ in $dir" >&2; fi
}

CFG="$OUT/cfg"
gen_options "$CFG/default"
# <= 8 slaves, conservative: full-size mailboxes (1486), 4 KiB SII cache
gen_options "$CFG/cm8" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=4 EC_MBXPOOLSIZE=4 \
  EC_MAXELIST=16 EC_MAXIOSEGMENTS=4 EC_MAXEEPDO=0x40 EC_MAXLEN_ADAPTERNAME=8 \
  EC_MAXODLIST=64 EC_MAXOELIST=64
# same with 8 frame buffers / 8 pool mailboxes (headroom for cyclic mbx handler)
gen_options "$CFG/cm8_buf8" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=8 EC_MBXPOOLSIZE=8 \
  EC_MAXELIST=16 EC_MAXIOSEGMENTS=4 EC_MAXEEPDO=0x40 EC_MAXLEN_ADAPTERNAME=8 \
  EC_MAXODLIST=64 EC_MAXOELIST=64
# aggressive: only if every slave's SII mailbox <= 512 B and SII image <= 2 KiB
gen_options "$CFG/cm8_min" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=3 EC_MBXPOOLSIZE=3 \
  EC_MAXMBX=512 EC_MAXELIST=8 EC_MAXIOSEGMENTS=2 EC_MAXEEPDO=0x40 EC_MAXEEPBITMAP=64 \
  EC_MAXNAME=16 EC_MAXLEN_ADAPTERNAME=8 EC_MAXODLIST=16 EC_MAXOELIST=16

BASE=(-mv7M4 -me --float_support=none --diag_wrap=off --display_error_number
      --gen_func_subsections=on --gen_data_subsections=on -g
      -I"$H/port_bm" -I"$SOEM/include" -I"$SOEM/osal" -I"$CGTW/include")
CORE=(ec_base ec_coe ec_config ec_dc ec_eoe ec_foe ec_main ec_print ec_soe)
PORT=(osal oshw nicdrv)

compile_one() { # $1=outdir $2=srcfile $3=objname ; rest = flags
  local d="$1" src="$2" obj="$3"; shift 3
  echo "== $obj" >> "$d/diag.txt"
  "$ARMCL" "${BASE[@]}" "$@" --obj_directory="$(W "$d")" --output_file="$(W "$d")/$obj.obj" \
     -c "$src" >> "$d/diag.txt" 2>&1
  echo "rc=$?" >> "$d/diag.txt"
}

build() { # $1=tag $2=cfgname ; rest = flags
  local tag="$1" cfg="$2"; shift 2
  local d="$OUT/$tag"; mkdir -p "$d"
  if [ "${LINK_ONLY:-0}" != 1 ]; then : > "$d/diag.txt"
  local f
  for f in "${CORE[@]}"; do compile_one "$d" "$SOEM/src/$f.c" "$f" -I"$(W "$CFG/$cfg")" "$@"; done
  for f in "${PORT[@]}"; do compile_one "$d" "$H/port_bm/$f.c" "$f" -I"$(W "$CFG/$cfg")" "$@"; done
  compile_one "$d" "$H/link/hal_stub.c" hal_stub -I"$(W "$CFG/$cfg")" "$@"
  compile_one "$d" "$H/sizes.c" sizes -k --asm_directory="$(W "$d")" -I"$(W "$CFG/$cfg")" "$@"
  compile_one "$d" "$H/link/main_probe.c" main_base -I"$(W "$CFG/$cfg")" "$@"
  compile_one "$d" "$H/link/main_probe.c" main_sdo -DPROBE_SDO -I"$(W "$CFG/$cfg")" "$@"
  compile_one "$d" "$H/link/main_probe.c" main_print -DPROBE_SDO -DPROBE_PRINT -I"$(W "$CFG/$cfg")" "$@"
  fi
  local objs=() o
  for o in "${CORE[@]}" "${PORT[@]}" hal_stub; do objs+=("$(W "$d")/$o.obj"); done
  local var
  for var in base sdo print; do
    "$ARMCL" -mv7M4 -me --float_support=none --diag_wrap=off -z \
       -m"$(W "$d")/$var.map" -o"$(W "$d")/$var.out" \
       --stack_size=0x1000 --heap_size=0 --rom_model --reread_libs --warn_sections \
       -i"$CGTW/lib" -i"$CGTW/include" \
       "${objs[@]}" "$(W "$d")/main_$var.obj" "$H/link/probe_cm3.cmd" --library=libc.a \
       > "$d/link_$var.txt" 2>&1
    echo "rc=$?" >> "$d/link_$var.txt"
    if [ -f "$d/$var.out" ]; then
      "$CGT/bin/armofd" --call_graph "$(W "$d")/$var.out" > "$d/$var.cg.xml" 2>&1
      "$PY" -I "$H/link/stack_depth.py" "$(W "$d")/$var.cg.xml" main > "$d/$var.stack.txt" 2>&1
    fi
  done
}

build cm8_O2      cm8      --c11 -O2
build cm8_Os      cm8      --c11 -O2 --opt_for_speed=0
build cm8_buf8_O2 cm8_buf8 --c11 -O2
build cm8_min_O2  cm8_min  --c11 -O2
build default_O2  default  --c11 -O2
echo done
