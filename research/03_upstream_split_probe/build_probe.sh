#!/bin/sh
# Compile-only probe: can SOEM v2.0.1 be built for the F28388D CM with the
# upstream tree used UNMODIFIED (src/*.c, include/, osal/osal.h and even
# oshw/rtk/{nicdrv.c,nicdrv.h,oshw.h}), all CM specifics living outside it?
# - Compilers invoked directly (no CCS / c2k.py / board). Sequential, no -j.
# - Vendored SOEM tree is only read (checked with git status at the end).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
S=/e/C2000/ecat_master/third_party/SOEM
CG=/c/ti/ti-cgt-arm_20.2.7.LTS
TC=/d/ccs21/ccs/tools/compiler/ti-cgt-armllvm_5.1.1.LTS
cd "$HERE"
INC="-I shim -I port -I gen -I $S/include -I $S/osal -I $S/oshw/rtk"
UP_SRC="$S/src/ec_base.c $S/src/ec_coe.c $S/src/ec_config.c $S/src/ec_dc.c $S/src/ec_eoe.c $S/src/ec_foe.c $S/src/ec_main.c $S/src/ec_print.c $S/src/ec_soe.c $S/oshw/rtk/nicdrv.c"
PORT_SRC="port/osal_cm.c port/oshw_cm.c"

echo "### upstream_split_probe $(date)"
echo "SOEM HEAD: $(git -C $S rev-parse --short=12 HEAD) $(git -C $S describe --tags 2>/dev/null)"

rm -rf obj_armcl; mkdir -p obj_armcl
"$CG/bin/armcl.exe" -mv7M4 -me --float_support=none -O2 --opt_for_speed=2 --c99 \
  -I"$CG/include" $INC --obj_directory=obj_armcl -c $UP_SRC $PORT_SRC > obj_armcl/build.log 2>&1 || { cat obj_armcl/build.log; exit 1; }
echo "== armcl 20.2.7: $(grep -c -i 'error' obj_armcl/build.log) error lines, $(grep -c -i 'warning' obj_armcl/build.log) warnings"
grep -i -A2 "warning" obj_armcl/build.log | grep -v "^--$" || true
"$CG/bin/armsize.exe" obj_armcl/*.obj

rm -rf obj_tiarmclang; mkdir -p obj_tiarmclang
for f in $UP_SRC $PORT_SRC; do
  b=$(basename "$f" .c)
  "$TC/bin/tiarmclang.exe" -mcpu=cortex-m4 -mfloat-abi=soft -mthumb -O2 -Wall \
    $INC -c "$f" -o obj_tiarmclang/$b.o >> obj_tiarmclang/build.log 2>&1
done
echo "== tiarmclang 5.1.1 -Wall: $(grep -c 'warning:' obj_tiarmclang/build.log) warnings, $(grep -c 'error:' obj_tiarmclang/build.log) errors"
grep "warning:" obj_tiarmclang/build.log || true

# Undefined symbols left after combining upstream + port objects = what the
# board / NIC driver layer must still provide (plus the C runtime).
"$CG/bin/armnm.exe" -g obj_armcl/*.obj > obj_armcl/nm_all.txt
awk '$2!="U" && NF>=3 {print $3}' obj_armcl/nm_all.txt | sort -u > obj_armcl/defined.txt
awk '$1=="U" {print $2} $2=="U" {print $3}' obj_armcl/nm_all.txt | sort -u > obj_armcl/undef_raw.txt
comm -23 obj_armcl/undef_raw.txt obj_armcl/defined.txt > obj_armcl/unresolved.txt
echo "== unresolved after upstream+port (armcl objects):"
cat obj_armcl/unresolved.txt | tr '\n' ' '; echo

echo "== vendored SOEM tree status (must be empty):"
git -C $S status --porcelain
echo "(end)"
