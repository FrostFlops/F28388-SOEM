#!/usr/bin/env bash
# 02_soem_probe/probe4_rtkshim.sh (2026-12-09)
# Feasibility probe for an upstream-maintainable port: compile SOEM v2.0.1's
# UPSTREAM oshw/rtk/nicdrv.c + oshw/rtk/oshw.c verbatim (no fork) against the
# tiny stand-in headers in port_rtkshim/, plus our osal (port_bm/osal.c), then
# link the simple_ng-style probe main with the cm8 options (from out3/cfg).
# Compile + link only. No board, no probe, no CCS workspace; sequential;
# writes only to out4/. Requires probe3.sh to have generated out3/cfg/.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
W() { cygpath -m "$1"; }
SOEM="$(W "$HERE/../../third_party/SOEM")"
CGT=/c/ti/ti-cgt-arm_20.2.7.LTS
CGTW="$(W "$CGT")"
ARMCL="$CGT/bin/armcl"
PY=/c/Python314/python
H="$(W "$HERE")"
OUT="$HERE/out4"; rm -rf "$OUT"; mkdir -p "$OUT"; O="$(W "$OUT")"
CFG="$H/out3/cfg/cm8"
[ -f "$HERE/out3/cfg/cm8/soem/ec_options.h" ] || { echo "run probe3.sh first" >&2; exit 1; }

FLAGS=(-mv7M4 -me --float_support=none --diag_wrap=off --display_error_number
       --gen_func_subsections=on --gen_data_subsections=on -g --c11 -O2
       -I"$H/port_rtkshim" -I"$SOEM/oshw/rtk" -I"$SOEM/include" -I"$SOEM/osal"
       -I"$CFG" -I"$H/port_bm" -I"$CGTW/include")
: > "$OUT/diag.txt"
cc() { # $1=src $2=objname [extra]
  local src="$1" obj="$2"; shift 2
  echo "== $obj ($src)" >> "$OUT/diag.txt"
  "$ARMCL" "${FLAGS[@]}" "$@" --output_file="$O/$obj.obj" -c "$src" >> "$OUT/diag.txt" 2>&1
  echo "rc=$?" >> "$OUT/diag.txt"
}
for f in ec_base ec_coe ec_config ec_dc ec_eoe ec_foe ec_main ec_print ec_soe; do
  cc "$SOEM/src/$f.c" "$f"
done
cc "$SOEM/oshw/rtk/nicdrv.c" nicdrv_upstream_rtk
cc "$SOEM/oshw/rtk/oshw.c"   oshw_upstream_rtk
cc "$H/port_bm/osal.c"       osal
cc "$H/port_rtkshim/rtkshim.c" rtkshim
cc "$H/link/hal_stub.c"      hal_stub
cc "$H/link/main_probe.c"    main_sdo -DPROBE_SDO
cc "$H/sizes.c"              sizes -k --asm_directory="$O"

OBJS=()
for o in ec_base ec_coe ec_config ec_dc ec_eoe ec_foe ec_main ec_print ec_soe \
         nicdrv_upstream_rtk oshw_upstream_rtk osal rtkshim hal_stub main_sdo; do
  OBJS+=("$O/$o.obj")
done
"$ARMCL" -mv7M4 -me --float_support=none --diag_wrap=off -z -m"$O/sdo.map" -o"$O/sdo.out" \
   --stack_size=0x1000 --heap_size=0 --rom_model --reread_libs --warn_sections \
   -i"$CGTW/lib" -i"$CGTW/include" "${OBJS[@]}" "$H/link/probe_cm3.cmd" --library=libc.a \
   > "$OUT/link_sdo.txt" 2>&1
echo "rc=$?" >> "$OUT/link_sdo.txt"
if [ -f "$OUT/sdo.out" ]; then
  "$CGT/bin/armofd" --call_graph "$O/sdo.out" > "$OUT/sdo.cg.xml" 2>&1
  "$PY" -I "$H/link/stack_depth.py" "$O/sdo.cg.xml" main > "$OUT/sdo.stack.txt" 2>&1
fi
echo done
