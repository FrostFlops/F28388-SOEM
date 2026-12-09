#!/usr/bin/env bash
# 02_soem_probe/probe2.sh -- second pass (after the 2026-12-09 PC crash).
# Compile + LINK probe of SOEM v2.0.1 with TI armcl/armlnk 20.2.7 for the
# F28388D CM (Cortex-M4, -mv7M4 -me --float_support=none, as C2000Ware CM).
#   * port_bm/ = bare-metal single-threaded port written for this probe
#   * link/    = simple_ng-style main + HAL stub + linker cmd copied/adapted
#                from C2000Ware 2838x_FLASH_combined_sxram_lnk_cm.cmd
# Touches no board / probe / CCS workspace; runs strictly sequentially
# (no parallel compiles); writes only below this folder (out2/).
# Usage (Git Bash): bash probe2.sh
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
SOEM="$HERE/../../third_party/SOEM"
CGT=/c/ti/ti-cgt-arm_20.2.7.LTS
ARMCL="$CGT/bin/armcl"
OUT="$HERE/out2"
PY=/c/Python314/python
rm -rf "$OUT"; mkdir -p "$OUT"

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
  sed "${sedargs[@]}" "$SOEM/include/soem/ec_options.h.in" > "$dir/soem/ec_options.h"
  if grep -q '@' "$dir/soem/ec_options.h"; then echo "unreplaced @ in $dir" >&2; fi
}

CFG="$OUT/cfg"
gen_options "$CFG/default"
# recommended for <= 8 slaves, conservative (keeps 4 KiB EEPROM cache, full-size mailboxes)
gen_options "$CFG/cm8" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=4 EC_MBXPOOLSIZE=4 \
  EC_MAXELIST=16 EC_MAXIOSEGMENTS=4 EC_MAXEEPDO=0x40 EC_MAXLEN_ADAPTERNAME=8 \
  EC_MAXODLIST=64 EC_MAXOELIST=64
# same with 8 frame buffers and 8 mailboxes (headroom for cyclic mailbox handler)
gen_options "$CFG/cm8_buf8" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=8 EC_MBXPOOLSIZE=8 \
  EC_MAXELIST=16 EC_MAXIOSEGMENTS=4 EC_MAXEEPDO=0x40 EC_MAXLEN_ADAPTERNAME=8 \
  EC_MAXODLIST=64 EC_MAXOELIST=64
# aggressive: only if every slave has mailbox <= 512 B and SII <= 2 KiB
gen_options "$CFG/cm8_min" EC_MAXSLAVE=9 EC_MAXGROUP=1 EC_MAXBUF=3 EC_MBXPOOLSIZE=3 \
  EC_MAXMBX=512 EC_MAXELIST=8 EC_MAXIOSEGMENTS=2 EC_MAXEEPDO=0x40 EC_MAXEEPBITMAP=64 \
  EC_MAXNAME=16 EC_MAXLEN_ADAPTERNAME=8 EC_MAXODLIST=16 EC_MAXOELIST=16

BASE=(-mv7M4 -me --float_support=none --diag_wrap=off --display_error_number
      --gen_func_subsections=on --gen_data_subsections=on -g
      -I"$HERE/port_bm" -I"$SOEM/include" -I"$SOEM/osal" -I"$CGT/include")
CORE=("$SOEM"/src/*.c)
PORT=("$HERE"/port_bm/osal.c "$HERE"/port_bm/oshw.c "$HERE"/port_bm/nicdrv.c)
APP=("$HERE"/link/main_probe.c "$HERE"/link/hal_stub.c)

compile_set() { # $1=tag $2=cfgdir $3...=extra flags ; compiles core+port+app+sizes.c
  local tag="$1" cfg="$2"; shift 2
  local d="$OUT/$tag"; mkdir -p "$d"
  : > "$d/diag.txt"
  local f
  for f in "${CORE[@]}" "${PORT[@]}" "${APP[@]}" "$HERE/sizes.c"; do
    echo "== $(basename "$f")" >> "$d/diag.txt"
    "$ARMCL" "${BASE[@]}" -I"$cfg" "$@" -k --obj_directory="$d" --asm_directory="$d" \
      -c "$f" >> "$d/diag.txt" 2>&1
    echo "rc=$?" >> "$d/diag.txt"
  done
  grep -h '^sz_\|\.word\|\.field' "$d/sizes.asm" > /dev/null 2>&1
  ( cd "$d" && "$CGT/bin/armsize" $(ls *.obj | grep -v sizes.obj) > size.txt 2>&1 )
}

link_set() { # $1=tag (objects dir) $2=variant name $3...=extra objs to exclude/include
  local tag="$1" var="$2"
  local d="$OUT/$tag"
  local objs=()
  local o
  for o in "$d"/*.obj; do
    case "$(basename "$o")" in sizes.obj|main_*.obj) ;; *) objs+=("$o");; esac
  done
  "$ARMCL" "${BASE[@]}" -z -m"$d/$var.map" -o"$d/$var.out" --stack_size=0x1000 --heap_size=0 \
     --rom_model --reread_libs --warn_sections --diag_wrap=off -i"$CGT/lib" \
     "${objs[@]}" "$d/main_$var.obj" "$HERE/link/probe_cm.cmd" --library=libc.a \
     > "$d/link_$var.txt" 2>&1
  echo "rc=$?" >> "$d/link_$var.txt"
  if [ -f "$d/$var.out" ]; then
    "$CGT/bin/armofd" --call_graph "$d/$var.out" > "$d/$var.cg.xml" 2>&1
    "$PY" -I "$HERE/link/stack_depth.py" "$d/$var.cg.xml" main > "$d/$var.stack.txt" 2>&1
  fi
}

app_variants() { # compile 3 variants of main_probe.c into $1
  local tag="$1" cfg="$2"; shift 2
  local d="$OUT/$tag"
  "$ARMCL" "${BASE[@]}" -I"$cfg" "$@" --obj_directory="$d" --output_file="$d/main_base.obj" \
     -c "$HERE/link/main_probe.c" >> "$d/diag.txt" 2>&1
  "$ARMCL" "${BASE[@]}" -I"$cfg" "$@" -DPROBE_SDO --output_file="$d/main_sdo.obj" \
     -c "$HERE/link/main_probe.c" >> "$d/diag.txt" 2>&1
  "$ARMCL" "${BASE[@]}" -I"$cfg" "$@" -DPROBE_SDO -DPROBE_PRINT --output_file="$d/main_print.obj" \
     -c "$HERE/link/main_probe.c" >> "$d/diag.txt" 2>&1
}

# 1) language-mode portability matrix (default sizes)
for mode in "--c89" "--c99" "--c11" "--c99 --strict_ansi" "--c11 --strict_ansi"; do
  tag="lang_$(echo "$mode" | tr -d ' -')"
  compile_set "$tag" "$CFG/default" $mode -O2
done

# 2) footprint: C11 relaxed, -O2 (speed default) and size-optimised
for cfg in default cm8 cm8_buf8 cm8_min; do
  compile_set "fp_${cfg}_O2" "$CFG/$cfg" --c11 -O2
done
compile_set "fp_cm8_Os" "$CFG/cm8" --c11 -O2 --opt_for_speed=0
compile_set "fp_cm8_O2_noua" "$CFG/cm8" --c11 -O2 --unaligned_access=off
compile_set "fp_cm8_Ooff" "$CFG/cm8" --c11 --opt_level=off

# 3) link (only configs that can fit the CM RAM)
for tag in fp_cm8_O2 fp_cm8_buf8_O2 fp_cm8_min_O2 fp_cm8_Os fp_default_O2; do
  case $tag in
    fp_cm8_O2|fp_cm8_Os) cfg=cm8;; fp_cm8_buf8_O2) cfg=cm8_buf8;;
    fp_cm8_min_O2) cfg=cm8_min;; fp_default_O2) cfg=default;;
  esac
  extra="--c11 -O2"; [ "$tag" = fp_cm8_Os ] && extra="--c11 -O2 --opt_for_speed=0"
  app_variants "$tag" "$CFG/$cfg" $extra
  for var in base sdo print; do link_set "$tag" "$var"; done
done
echo done
