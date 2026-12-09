#!/usr/bin/env bash
# 02_soem_probe: compile-only portability + footprint probe of SOEM v2.0.1 core
# with TI armcl 20.2.7 (CM options from C2000Ware: -mv7M4 -me --float_support=none).
# Touches no board, no CCS workspace; writes only below this folder.
# Usage: bash probe.sh   (from Git Bash)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
SOEM="$HERE/../../third_party/SOEM"
CGT=/c/ti/ti-cgt-arm_20.2.7.LTS
ARMCL="$CGT/bin/armcl"
ARMSIZE="$CGT/bin/armsize"
OUT="$HERE/out"
rm -rf "$OUT"; mkdir -p "$OUT"

gen_options() { # $1=dir  then NAME=VALUE pairs override CMake defaults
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
  sed "${sedargs[@]}" "$SOEM/include/soem/ec_options.h.in" > "$dir/soem/ec_options.h"
}

gen_options "$HERE/cfg_default"
gen_options "$HERE/cfg_small" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=8 \
  EC_MBXPOOLSIZE=4 EC_MAXMBX=512 EC_MAXELIST=8 EC_MAXIOSEGMENTS=4 EC_MAXEEPDO=0x40 \
  EC_MAXNAME=40 EC_MAXLEN_ADAPTERNAME=16 EC_MAXODLIST=64 EC_MAXOELIST=64
gen_options "$HERE/cfg_tiny" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=4 \
  EC_MBXPOOLSIZE=4 EC_MAXMBX=256 EC_MAXELIST=8 EC_MAXIOSEGMENTS=2 EC_MAXEEPDO=0x40 \
  EC_MAXEEPBITMAP=64 EC_MAXNAME=16 EC_MAXLEN_ADAPTERNAME=8 EC_MAXODLIST=16 EC_MAXOELIST=16

COMMON=(-mv7M4 -me --float_support=none --diag_wrap=off --display_error_number
        -I"$HERE/port_stub" -I"$SOEM/include" -I"$SOEM/osal" -I"$CGT/include")

run() { # $1=tag $2=cfgdir $3...=extra flags
  local tag="$1" cfg="$2"; shift 2
  local d="$OUT/$tag"; mkdir -p "$d"
  : > "$d/diag.txt"
  for f in "$SOEM"/src/*.c "$HERE/sizes.c"; do
    echo "== $(basename "$f")" >> "$d/diag.txt"
    "$ARMCL" "${COMMON[@]}" -I"$cfg" "$@" -k --obj_directory="$d" --asm_directory="$d" \
      -c "$f" >> "$d/diag.txt" 2>&1
    echo "rc=$?" >> "$d/diag.txt"
  done
}

run c99_O2_default "$HERE/cfg_default" --c99 -O2
run c11_O2_default "$HERE/cfg_default" --c11 -O2
run c89_O2_default "$HERE/cfg_default" --c89 -O2
run c99_strict     "$HERE/cfg_default" --c99 --strict_ansi -O2
run c99_O2_small   "$HERE/cfg_small"   --c99 -O2
run c99_O2_tiny    "$HERE/cfg_tiny"    --c99 -O2
run c99_Os_small   "$HERE/cfg_small"   --c99 -O2 --opt_for_speed=0
run c99_Ooff_small "$HERE/cfg_small"   --c99 --opt_level=off

for t in "$OUT"/*/; do
  ( cd "$t" && ls *.obj >/dev/null 2>&1 && "$ARMSIZE" *.obj > size.txt 2>&1 )
done
echo done
