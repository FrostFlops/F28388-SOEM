#!/bin/sh
# Compile-only footprint probe for SOEM v2.0.1 on the F28388D CM (Cortex-M4, no FPU).
# - Uses only the TI compilers directly (no CCS / c2k.py / board access).
# - Includes the vendored SOEM tree read-only; generated ec_options.h live in gen_default/ and gen_small/.
# - port/ holds compile-only stub headers (osal_defs.h, oshw.h, nicdrv.h); NOT a working port.
# Results are summarised in ../03_alt_masters.md (section 7).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
S=/e/C2000/ecat_master/third_party/SOEM
CG=/c/ti/ti-cgt-arm_20.2.7.LTS
TC=/d/ccs21/ccs/tools/compiler/ti-cgt-armllvm_5.1.1.LTS
cd "$HERE"

# 1) TI armcl 20.2.7 (same options as C2000Ware CM projects), default vs reduced ec_options.h
for v in default small; do
  rm -rf obj_$v; mkdir -p obj_$v
  "$CG/bin/armcl.exe" -mv7M4 -me --float_support=none -O2 --opt_for_speed=2 --c99 -k \
    -I"$CG/include" -I gen_$v -I port -I "$S/include" -I "$S/osal" \
    --obj_directory=obj_$v --asm_directory=obj_$v -c probe.c "$S"/src/ec_*.c > obj_$v/build.log 2>&1
  echo "== armcl $v: $(grep -c -i warning obj_$v/build.log) warnings"
  grep -A1 -E "^sz_[a-zA-Z_]+:" obj_$v/probe.asm | grep -E "sz_|\.bits" | paste - -
  "$CG/bin/armsize.exe" obj_$v/ec_*.obj
done

# 2) tiarmclang 5.1.1, reduced profile
rm -rf obj_small_tiarmclang; mkdir -p obj_small_tiarmclang
for f in "$S"/src/ec_*.c probe.c; do
  b=$(basename "$f" .c)
  "$TC/bin/tiarmclang.exe" -mcpu=cortex-m4 -mfloat-abi=soft -mthumb -O2 \
    -I gen_small -I port -I "$S/include" -I "$S/osal" -c "$f" -o obj_small_tiarmclang/$b.o \
    >> obj_small_tiarmclang/build.log 2>&1
done
"$TC/bin/tiarmsize.exe" obj_small_tiarmclang/*.o
