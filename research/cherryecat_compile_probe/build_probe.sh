#!/bin/sh
# Compile-only probe: does CherryECAT's core build with TI's ARM compilers?
# CherryECAT is NOT vendored here. Point CHERRY at an extracted snapshot of
#   https://github.com/cherry-embedded/CherryECAT  commit 7cd8915413 (2026-12-06, Apache-2.0)
# e.g. CHERRY=/path/to/CherryECAT-7cd8915413 sh build_probe.sh
# cfg/ec_config.h        = unmodified copy of cherryecat_config_template.h
# cfg/ti_armcl_compat.h  = 7-line pre-include needed only for armcl (it defines neither __GNUC__ nor __arm__)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
: "${CHERRY:?set CHERRY to the CherryECAT source directory}"
CG=/c/ti/ti-cgt-arm_20.2.7.LTS
TC=/d/ccs21/ccs/tools/compiler/ti-cgt-armllvm_5.1.1.LTS
cd "$HERE"

rm -rf obj_armcl; mkdir -p obj_armcl
"$CG/bin/armcl.exe" -mv7M4 -me --float_support=none -O2 --c99 --preinclude=cfg/ti_armcl_compat.h \
  -I"$CG/include" -I cfg -I "$CHERRY/include" --obj_directory=obj_armcl -c "$CHERRY"/src/*.c > obj_armcl/build.log 2>&1
echo "armcl: $(grep -c ': error' obj_armcl/build.log) errors, $(grep -c -i warning obj_armcl/build.log) warnings"
"$CG/bin/armsize.exe" obj_armcl/*.obj

rm -rf obj_tiarmclang; mkdir -p obj_tiarmclang
for f in "$CHERRY"/src/*.c; do
  b=$(basename "$f" .c)
  "$TC/bin/tiarmclang.exe" -mcpu=cortex-m4 -mfloat-abi=soft -mthumb -O2 -I cfg -I "$CHERRY/include" \
    -c "$f" -o obj_tiarmclang/$b.o >> obj_tiarmclang/build.log 2>&1
done
echo "tiarmclang: $(grep -c 'error:' obj_tiarmclang/build.log) errors, $(grep -c warning obj_tiarmclang/build.log) warnings"
"$TC/bin/tiarmsize.exe" obj_tiarmclang/*.o
