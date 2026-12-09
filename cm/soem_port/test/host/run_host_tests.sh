#!/bin/bash
# run_host_tests.sh -- TEST ONLY, runs on the LubanCat (Linux, gcc, python3,
# cmake, tcpdump). Checks the f2838x_cm port's SOEM-facing code against
# upstream SOEM without any C2000 hardware:
#
#   T0  gen_ec_options.py == CMake configure_file (byte compare), for the
#       upstream defaults and for config/f2838x_cm_options.cmake
#   T1  soem_port osal.c unit test (fake IPC counter / PRIMASK)
#   T2  upstream samples/slaveinfo (unmodified) linked once with upstream
#       oshw/linux nicdrv.c and once with the port's nicdrv.c + oshw.c
#       (MAC = test/host/oshw_mac_linux_rawsock.c), default options and cm8
#       options; both run against esc_sim; the master's request frames are
#       compared (pcap_dgrams.py)
#   T3  cm_slaveinfo/ecat_app.c (unmodified) with the port nicdrv: slave
#       list, OP, APP_MAX_CYCLES 1 ms cycles; expects 0 WKC errors
#   T4  slave loss (simulator restarted) and recovery
#   T5  identity / count check (APP_ID_*): mismatching table, name, too
#       many and too few slaves with APP_ID_POLICY=2 must refuse OP (no
#       LRW sent, slaves back in INIT); a matching table must pass; the T3
#       run (policy 1, hardware table) must only warn
#   T6  process-data echo check (APP_ECHO_*) on esc_sim's echo layout, with
#       LRW (lag 1) and with esc_sim -L, i.e. LRD+LWR (lag 2)
#   T7  DC (APP_DC=1): static drift compensation, SYNC0 activation read
#       back, master PI, 0x092C reads; with the application clock running
#       0 / +HOST_PPM / -HOST_PPM ppm against esc_sim's clocks; simulator
#       freezes: no realignment, no slave reconfigured, no echo mismatch
#       (STALL_REPEAT=N repeats the freeze case N times)
#   T8  CPU1 <-> CM process-data interface (common/ecat_pd_ipc.h), no
#       network: test_pd.c links cm_slaveinfo/ecat_pd_cm.c (CM side) with
#       cpu1/ecat_pd_cpu1.c (CPU1 side) on ordinary memory ("fake MSGRAM"):
#       functional checks, then two threads racing on 256-byte images both
#       ways; 0 inconsistent images may be delivered. A build without the
#       memory barriers is run as a negative control (information only).
#   T9  ecat_app.c with APP_PD=1 against esc_sim, a thread running the CPU1
#       demo (cpu1/ecat_pd_demo.c): CPU1 takes the outputs and checks the
#       echo coming back through esc_sim; CPU1 "halted" for 300 ms -> the
#       master notices the loss, its own echo pattern resumes without
#       mismatches, CPU1 takes the outputs back. Then the synchronous
#       variant (one CPU1 tick per input image, the IPC flag): frame lag 1
#       and echo lag 2 (esc_sim, LRW) in every cycle. Then the demo's own
#       pause option (ECAT_PD_DEMO_PAUSE_AT) with loss policy zero.
#   T10 phase B, APP_ISR=1: the cycle in a (simulated) timer interrupt, the
#       rest in the main loop (cm_slaveinfo/ecat_app.c ecat_app_isr /
#       cyclic_isr; main_host.c plays the interrupt with a SCHED_FIFO thread
#       pinned with the main thread to one CPU). Echo check (LRW, lag 1),
#       DC PI in the interrupt (+HOST_PPM ppm), CPU1 process data (halt 300
#       ms), slave loss + recovery by the main loop while the interrupt keeps
#       cycling, SDO traffic from the main loop every 10 ms (esc_sim answers
#       every mailbox write with a mailbox error), lost replies with two
#       frames per cycle (esc_sim -L, link down 2 s: the per-frame receive
#       timeout limit keeps the interrupt load near half the period).
#       Interrupt bookkeeping: histogram sums, scope edges, no early/foreign
#       interrupts.
#       T1 additionally builds the osal test with OSAL_F2838X_CM_LOCK_BASEPRI
#       (the port's BASEPRI mutexes).
#
# Network: two namespaces created here ($NSM = master, $NSS = simulator,
# default cmpm/cmps) joined by the veth pair $IF_M <-> $IF_S (default
# cmpm0/cmps0); every EtherCAT frame stays on that pair. end0 is never
# touched; nothing is left running or persistent (namespaces removed at the
# end, also on error). TESTS="T5 T6" runs a subset (T0 always runs: it
# generates the options headers).
#
# Layout (all under $BASE): src/ (copied from the PC), gen/, bin/, pcap/,
# logs/. Read-only inputs: $SOEM (pristine v2.0.1 checkout), $SIM.
set -uo pipefail

BASE=${BASE:-/root/ecat/cmport}
SOEM=${SOEM:-/root/ecat/soem}
SIM=${SIM:-/root/ecat/esc_sim/esc_sim}
NSLAVES=${NSLAVES:-2}
CYCLES=${CYCLES:-5000}
DC_CYCLES=${DC_CYCLES:-10000}
HOST_PPM=${HOST_PPM:-200}
TESTS=${TESTS:-"T0 T1 T2 T3 T4 T5 T6 T7 T8 T9 T10"}
NSM=${NSM:-cmpm}; NSS=${NSS:-cmps}; IF_M=${IF_M:-cmpm0}; IF_S=${IF_S:-cmps0}
want() { case " $TESTS " in *" $1 "*) return 0;; esac; return 1; }
SRC=$BASE/src
PORT=$SRC/soem_port
APP=$SRC/cm_slaveinfo
GEN=$BASE/gen; BIN=$BASE/bin; PCAP=$BASE/pcap; LOGS=$BASE/logs
CFLAGS="-std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter"
PIN=$(grep -v '^#' "$PORT/config/upstream.pin" | awk 'NF {print $1; exit}')

mkdir -p "$GEN" "$BIN" "$PCAP" "$LOGS"
SUMMARY=$LOGS/summary.txt
: > "$SUMMARY"
say() { echo "$*" | tee -a "$SUMMARY"; }
result() { say "$1: $2"; }

# ---------------------------------------------------------------- checks
[ "$(id -u)" = 0 ] || { echo "need root (netns)"; exit 1; }
head=$(git -C "$SOEM" rev-parse HEAD)
dirty=$(git -C "$SOEM" status --porcelain)
say "upstream $SOEM: $head $(git -C "$SOEM" describe --tags) dirty='${dirty}'"
case "$head" in $PIN*) ;; *) say "ERROR: upstream not at $PIN"; exit 1;; esac
[ -z "$dirty" ] || { say "ERROR: upstream checkout modified"; exit 1; }

# ------------------------------------------------------- T0 options header
gen() { # name options-file
    python3 -I "$PORT/tools/gen_ec_options.py" --soem "$SOEM" --options "$2" \
        --pin "$PORT/config/upstream.pin" --out "$GEN/$1/soem/ec_options.h" \
        --json "$GEN/$1/soem_options.json" >> "$LOGS/gen.log" 2>&1
}
: > "$LOGS/gen.log"
printf '# empty initial cache: upstream defaults\n' > "$GEN/empty.cmake"
gen default "$GEN/empty.cmake" && gen cm8 "$PORT/config/f2838x_cm_options.cmake" \
    || { say "ERROR: generator failed"; cat "$LOGS/gen.log"; exit 1; }
t0=PASS
for v in default cm8; do
    opt=$GEN/empty.cmake; [ $v = cm8 ] && opt=$PORT/config/f2838x_cm_options.cmake
    rm -rf "$BASE/cmake_$v"
    cmake -C "$opt" -S "$SOEM" -B "$BASE/cmake_$v" -DSOEM_BUILD_SAMPLES=OFF \
        > "$LOGS/cmake_$v.log" 2>&1 || { t0=FAIL; say "cmake configure ($v) failed"; continue; }
    if cmp -s "$BASE/cmake_$v/include/soem/ec_options.h" "$GEN/$v/soem/ec_options.h"; then
        say "  ec_options.h ($v): generator == cmake configure_file (byte identical)"
    else
        t0=FAIL; say "  ec_options.h ($v): DIFFERENT"
        diff "$BASE/cmake_$v/include/soem/ec_options.h" "$GEN/$v/soem/ec_options.h" | head -20 | tee -a "$SUMMARY"
    fi
done
# negative test: a typo in the options file must be rejected
printf 'set(EC_MAXSLAVES 9 CACHE STRING "typo")\n' > "$GEN/typo.cmake"
if python3 -I "$PORT/tools/gen_ec_options.py" --soem "$SOEM" --options "$GEN/typo.cmake" \
        --out "$GEN/typo/soem/ec_options.h" > "$LOGS/gen_typo.log" 2>&1; then
    t0=FAIL; say "  typo in options file NOT rejected"
else
    say "  typo in options file rejected: $(tail -1 "$LOGS/gen_typo.log")"
fi
result T0 $t0

# ------------------------------------------------------------- T1 osal test
if want T1; then
gcc $CFLAGS -I "$PORT/test/host/fake_driverlib" -I "$SOEM/osal" -I "$PORT/osal/f2838x_cm" \
    "$PORT/test/host/test_osal.c" "$PORT/osal/f2838x_cm/osal.c" -o "$BIN/test_osal" \
    > "$LOGS/build_test_osal.log" 2>&1 || { cat "$LOGS/build_test_osal.log"; }
if [ -x "$BIN/test_osal" ] && "$BIN/test_osal" > "$LOGS/test_osal.log" 2>&1; then
    result T1 "PASS ($(tail -1 "$LOGS/test_osal.log"))"
else
    result T1 "FAIL"; cat "$LOGS/test_osal.log" | tail -20 | tee -a "$SUMMARY"
fi
[ -s "$LOGS/build_test_osal.log" ] && say "  test_osal build output: $(wc -l < "$LOGS/build_test_osal.log") line(s), see logs"
# the same test with the port's BASEPRI mutexes (cycle-interrupt build)
gcc $CFLAGS -DOSAL_F2838X_CM_LOCK_BASEPRI=0x20 -I "$PORT/test/host/fake_driverlib" -I "$SOEM/osal" \
    -I "$PORT/osal/f2838x_cm" "$PORT/test/host/test_osal.c" "$PORT/osal/f2838x_cm/osal.c" \
    -o "$BIN/test_osal_basepri" > "$LOGS/build_test_osal_basepri.log" 2>&1 || cat "$LOGS/build_test_osal_basepri.log"
if [ -x "$BIN/test_osal_basepri" ] && "$BIN/test_osal_basepri" > "$LOGS/test_osal_basepri.log" 2>&1; then
    result T1b "PASS (OSAL_F2838X_CM_LOCK_BASEPRI=0x20: $(grep '^basepri section' "$LOGS/test_osal_basepri.log"); $(tail -1 "$LOGS/test_osal_basepri.log"))"
else
    result T1b "FAIL"; tail -20 "$LOGS/test_osal_basepri.log" | tee -a "$SUMMARY"
fi
[ -s "$LOGS/build_test_osal_basepri.log" ] && say "  test_osal_basepri build output: $(wc -l < "$LOGS/build_test_osal_basepri.log") line(s), see logs"
fi

# ------------------------------------------------------------------ builds
CORE="ec_base ec_coe ec_config ec_dc ec_eoe ec_foe ec_main ec_print ec_soe"
build() { # out cfg variant(up|port) extra-cflags sources...
    local out=$1 cfg=$2 var=$3 extra=$4; shift 4
    local inc="-I $GEN/$cfg -I $SOEM/include -I $SOEM/osal -I $SOEM/osal/linux"
    local srcs="$*"
    for f in $CORE; do srcs="$srcs $SOEM/src/$f.c"; done
    srcs="$srcs $SOEM/osal/linux/osal.c"
    if [ "$var" = up ]; then
        inc="$inc -I $SOEM/oshw/linux"
        srcs="$srcs $SOEM/oshw/linux/nicdrv.c $SOEM/oshw/linux/oshw.c"
    else
        inc="$inc -I $PORT/oshw/f2838x_cm -I $APP"
        srcs="$srcs $PORT/oshw/f2838x_cm/nicdrv.c $PORT/oshw/f2838x_cm/oshw.c $PORT/test/host/oshw_mac_linux_rawsock.c"
    fi
    gcc $CFLAGS $extra $inc $srcs -o "$BIN/$out" -lpthread -lrt > "$LOGS/build_$out.log" 2>&1
    local rc=$?
    local w; w=$(grep -c "warning:" "$LOGS/build_$out.log")
    local wport; wport=$(grep "warning:" "$LOGS/build_$out.log" | grep -c -e "$PORT" -e "$APP")
    say "  build $out: rc=$rc, $w gcc warning(s) total, $wport in port/app files"
    return $rc
}
SI=$SOEM/samples/slaveinfo/slaveinfo.c
AM="$APP/ecat_app.c $PORT/test/host/main_host.c"
# esc_sim's identity (lubancat/README_soem_sim.md 4.2): vendor 0, product
# 0x00EC5100, revision 0x00010000, name "ESC_SIM slave"
SIMTAB='{0,0xEC5100,0x10000,0},{0,0xEC5100,0x10000,0}'
H="-DAPP_RX_TIMEOUT_US=2000"
if want T2; then
build si_up_default  default up   "" "$SI"
build si_port_default default port "" "$SI"
build si_up_cm8      cm8 up   "" "$SI"
build si_port_cm8    cm8 port "" "$SI"
fi
if want T3 || want T5; then
build app_info_cm8   cm8 port "-DCM_SLAVEINFO_ONLY=1" $AM
build app_cyc_cm8    cm8 port "-DAPP_MAX_CYCLES=$CYCLES $H -DAPP_WRITE_OUTPUTS=1" $AM
fi
if want T4; then
build app_t4_cm8     cm8 port "-DAPP_MAX_CYCLES=8000 $H" $AM
fi
if want T5; then
# default (hardware) table: vendor, product and revision differ on both slaves
build app_id_hw_cm8   cm8 port "-DAPP_ID_POLICY=2 -DAPP_MAX_CYCLES=500 $H" $AM
# name check: slave 1 must be named exactly "ESC_SIM" (it is "ESC_SIM slave"), slave 2 anything
build app_id_name_cm8 cm8 port "-DAPP_ID_POLICY=2 -DAPP_MAX_CYCLES=500 $H -DAPP_ID_TABLE={0,0xEC5100,0x10000,\"ESC_SIM\"},{0xFFFFFFFF,0xFFFFFFFF,0xFFFFFFFF,0}" $AM
# esc_sim's table; run against 3, 1 and 2 simulated slaves
build app_id_sim_cm8  cm8 port "-DAPP_ID_POLICY=2 -DAPP_MAX_CYCLES=500 $H -DAPP_ID_TABLE=$SIMTAB" $AM
# the option set of the CM target ecat_cm_master (build/targets.py), table
# and echo name left at their hardware defaults: must refuse OP on esc_sim
build app_master_cfg_cm8 cm8 port "-DAPP_ID_POLICY=2 -DAPP_ECHO_CHECK=1 -DAPP_DC=1 -DAPP_MAX_CYCLES=500 $H" $AM
fi
if want T6; then
build app_echo_cm8 cm8 port "-DAPP_ID_POLICY=2 -DAPP_ID_TABLE=$SIMTAB -DAPP_ECHO_CHECK=1 -DAPP_ECHO_NAME=\"ESC_SIM\" -DAPP_ECHO_STALL_CYCLES=1 -DAPP_MAX_CYCLES=$CYCLES $H" $AM
fi
if want T7; then
build app_dc_cm8 cm8 port "-DAPP_ID_POLICY=2 -DAPP_ID_TABLE=$SIMTAB -DAPP_ECHO_CHECK=1 -DAPP_ECHO_NAME=\"ESC_SIM\" -DAPP_DC=1 -DAPP_MAX_CYCLES=$DC_CYCLES $H -DAPP_DC_DIFF_TIMEOUT_US=2000 -DHOST_CLOCK_WRAP -Wl,--wrap=osal_get_monotonic_time" $AM
fi

PDSRC="$APP/ecat_pd_cm.c $SRC/cpu1/ecat_pd_cpu1.c $SRC/cpu1/ecat_pd_demo.c"
PDINC="-I $SRC/common -I $SRC/cpu1"
if want T9; then
build app_pd_cm8 cm8 port "-DAPP_PD=1 $PDINC -DAPP_ID_POLICY=2 -DAPP_ID_TABLE=$SIMTAB -DAPP_ECHO_CHECK=1 -DAPP_ECHO_NAME=\"ESC_SIM\" -DAPP_ECHO_STALL_CYCLES=1 -DECAT_PD_DEMO_NAME=\"ESC_SIM\" -DAPP_MAX_CYCLES=$CYCLES $H" $AM $PDSRC
# the demo's own pause option (used by the hardware test plan) + loss policy zero
build app_pd_pause_cm8 cm8 port "-DAPP_PD=1 $PDINC -DAPP_ID_POLICY=2 -DAPP_ID_TABLE=$SIMTAB -DAPP_ECHO_CHECK=1 -DAPP_ECHO_NAME=\"ESC_SIM\" -DAPP_ECHO_STALL_CYCLES=1 -DECAT_PD_DEMO_NAME=\"ESC_SIM\" -DECAT_PD_DEMO_PAUSE_AT=3500 -DAPP_PD_LOSS_POLICY=1 -DAPP_MAX_CYCLES=$CYCLES $H" $AM $PDSRC
fi

# phase B (APP_ISR=1): wake-up 100 us before the deadline (Linux wake-up
# jitter), histogram lines every 2 s
ISRH="-DAPP_ISR=1 -DAPP_ISR_SPIN_US=100 -DAPP_ISR_HIST_LOG_S=2"
ISRT="$ISRH -DAPP_ID_POLICY=2 -DAPP_ID_TABLE=$SIMTAB -DAPP_ECHO_CHECK=1 -DAPP_ECHO_NAME=\"ESC_SIM\" -DAPP_ECHO_STALL_CYCLES=1"
if want T10; then
build app_isr_cm8     cm8 port "$ISRT -DAPP_MAX_CYCLES=$CYCLES $H" $AM
build app_isr_dc_cm8  cm8 port "$ISRT -DAPP_DC=1 -DAPP_MAX_CYCLES=$DC_CYCLES $H -DAPP_DC_DIFF_TIMEOUT_US=2000 -DHOST_CLOCK_WRAP -Wl,--wrap=osal_get_monotonic_time" $AM
build app_isr_pd_cm8  cm8 port "$ISRT -DAPP_PD=1 $PDINC -DECAT_PD_DEMO_NAME=\"ESC_SIM\" -DAPP_MAX_CYCLES=$CYCLES $H" $AM $PDSRC
build app_isr_t4_cm8  cm8 port "$ISRH -DAPP_MAX_CYCLES=8000 $H" $AM
build app_isr_sdo_cm8 cm8 port "$ISRT -DAPP_ISR_SDO_MS=10 -DAPP_ISR_SDO_TIMEOUT_US=50000 -DAPP_MAX_CYCLES=$CYCLES $H" $AM
# lost replies with 2 frames per cycle (esc_sim -L) and a 2 ms period
build app_isr_lost_cm8 cm8 port "$ISRT -DAPP_CYCLE_US=2000 -DAPP_MAX_CYCLES=4000 $H" $AM
fi

# ----------------------------------------------------------------- network
netns_down() {
    [ -f "$BASE/sim.pid" ] && { kill -INT "$(cat "$BASE/sim.pid")" 2>/dev/null; sleep 0.5; rm -f "$BASE/sim.pid"; }
    ip netns pids $NSS 2>/dev/null | xargs -r kill 2>/dev/null
    ip netns pids $NSM 2>/dev/null | xargs -r kill 2>/dev/null
    ip netns del $NSM 2>/dev/null
    ip netns del $NSS 2>/dev/null
}
trap netns_down EXIT
netns_down
ip netns add $NSM && ip netns add $NSS || { say "netns add failed"; exit 1; }
ip -n $NSM link add $IF_M address 02:00:00:00:cc:01 type veth peer name $IF_S address 02:00:00:00:cc:02 netns $NSS
for p in "$NSM $IF_M" "$NSS $IF_S"; do
    set -- $p
    ip netns exec "$1" sysctl -q -w net.ipv6.conf.all.disable_ipv6=1
    ip netns exec "$1" sysctl -q -w "net.ipv6.conf.$2.disable_ipv6=1"
    ip -n "$1" link set dev "$2" addrgenmode none 2>/dev/null
    ip netns exec "$1" ethtool -K "$2" gro off gso off tso off tx off rx off >/dev/null 2>&1
    ip -n "$1" link set lo up
    ip -n "$1" link set "$2" up
done
say "netns: $(ip netns list | grep -E "^($NSM|$NSS)" | tr '\n' ' ')"

sim_start() { # name [extra esc_sim options, e.g. "-n 3" or "-L"]
    ip netns exec $NSS ${SIMWRAP:-} "$SIM" -i $IF_S -n "$NSLAVES" -q ${2:-} > "$LOGS/sim_$1.log" 2>&1 &
    echo $! > "$BASE/sim.pid"
    sleep 1
}
sim_stop() {
    [ -f "$BASE/sim.pid" ] && { kill -INT "$(cat "$BASE/sim.pid")" 2>/dev/null; sleep 0.5; rm -f "$BASE/sim.pid"; }
}
run_cap() { # name cmd...  (inside the master namespace, with capture)
    local name=$1; shift
    sim_start "$name" "${SIMOPT:-}"
    ip netns exec $NSM tcpdump -i $IF_M -s 0 -U -w "$PCAP/$name.pcap" ether proto 0x88a4 \
        > "$LOGS/tcpdump_$name.log" 2>&1 &
    local tp=$!
    sleep 1
    ip netns exec $NSM env CMPORT_IFNAME=$IF_M "$@" > "$LOGS/$name.log" 2>&1
    local rc=$?
    sleep 1
    kill -INT $tp 2>/dev/null; wait $tp 2>/dev/null
    sim_stop
    say "  run $name: rc=$rc, $(grep -o '[0-9]* packets captured' "$LOGS/tcpdump_$name.log")"
    return $rc
}

# -------------------------------------------------------------- T2 nicdrv
if want T2; then
run_cap si_up_default   "$BIN/si_up_default" $IF_M -map
run_cap si_port_default "$BIN/si_port_default" $IF_M -map
run_cap si_up_cm8       "$BIN/si_up_cm8" $IF_M -map
run_cap si_port_cm8     "$BIN/si_port_cm8" $IF_M -map
t2=PASS
for v in default cm8; do
    python3 -I "$PORT/test/host/pcap_dgrams.py" cmp "$PCAP/si_up_$v.pcap" "$PCAP/si_port_$v.pcap" \
        > "$LOGS/cmp_si_$v.txt" 2>&1 || t2=FAIL
    say "  compare slaveinfo upstream-nicdrv vs port-nicdrv ($v):"; sed 's/^/    /' "$LOGS/cmp_si_$v.txt" | tee -a "$SUMMARY" >/dev/null
    # stdout of the sample (minus timing) must be identical too
    if diff <(grep -v -i "time\|delay" "$LOGS/si_up_$v.log") <(grep -v -i "time\|delay" "$LOGS/si_port_$v.log") > "$LOGS/diff_si_$v.txt"; then
        say "    slaveinfo text output identical"
    else
        t2=FAIL; say "    slaveinfo text output differs (logs/diff_si_$v.txt)"
    fi
done
if [ -f "$BASE/golden/soem_slaveinfo_map.pcap" ]; then
    python3 -I "$PORT/test/host/pcap_dgrams.py" cmp "$BASE/golden/soem_slaveinfo_map.pcap" "$PCAP/si_port_default.pcap" \
        > "$LOGS/cmp_golden.txt" 2>&1 && g=identical || g=different
    say "  golden pcap (lubancat/pcap/soem_slaveinfo_map.pcap, earlier run) vs port-nicdrv default: $g"
    sed 's/^/    /' "$LOGS/cmp_golden.txt" >> "$SUMMARY"
fi
result T2 $t2
fi

# ------------------------------------------------------------------ T3 app
if want T3 || want T5; then
run_cap app_info_cm8 "$BIN/app_info_cm8" $IF_M; r1=$?
if [ -f "$PCAP/si_up_cm8.pcap" ]; then
python3 -I "$PORT/test/host/pcap_dgrams.py" cmp "$PCAP/si_up_cm8.pcap" "$PCAP/app_info_cm8.pcap" \
    > "$LOGS/cmp_app_info.txt" 2>&1; r1c=$?
else
    echo "(no si_up_cm8.pcap: T2 not run)" > "$LOGS/cmp_app_info.txt"; r1c=-
fi
say "  app slaveinfo-only vs upstream slaveinfo -map (cm8), request frames:"
sed 's/^/    /' "$LOGS/cmp_app_info.txt" | tee -a "$SUMMARY" >/dev/null
run_cap app_cyc_cm8 "$BIN/app_cyc_cm8" $IF_M; r2=$?
grep -A8 "=== g_ecat" "$LOGS/app_cyc_cm8.log" | sed 's/^/    /' | tee -a "$SUMMARY" >/dev/null
[ $r1 = 0 ] && [ $r2 = 0 ] && result T3 "PASS (app rc 0, cyclic run without WKC errors)" \
    || result T3 "FAIL (app_info rc=$r1, app_cyc rc=$r2)"
say "  (app slaveinfo-only frame compare exit $r1c: identical up to the slave list, then upstream -map reads SII)"
fi

# ------------------------------------------- T4 slave loss and recovery
# app_t4_cm8 (8000 cycles); ~3 s after start the simulator is stopped, 1 s
# later a fresh one is started (slaves back in INIT, station addresses lost,
# like a power cycle of the slaves).
if want T4; then
sim_start t4a
ip netns exec $NSM tcpdump -i $IF_M -s 0 -U -w "$PCAP/t4_loss.pcap" ether proto 0x88a4 > "$LOGS/tcpdump_t4.log" 2>&1 &
tp=$!
sleep 1
ip netns exec $NSM env CMPORT_IFNAME=$IF_M "$BIN/app_t4_cm8" $IF_M > "$LOGS/t4_loss.log" 2>&1 &
app=$!
sleep 3
sim_stop
sleep 1
sim_start t4b
wait $app; r4=$?
sleep 1; kill -INT $tp 2>/dev/null; wait $tp 2>/dev/null
sim_stop
grep -A8 "=== g_ecat" "$LOGS/t4_loss.log" | sed 's/^/    /' | tee -a "$SUMMARY" >/dev/null
exp=$(grep -o "expected_wkc [0-9]*" "$LOGS/t4_loss.log" | awk '{print $2}')
last=$(grep -o "wkc_last [-0-9]*" "$LOGS/t4_loss.log" | awk '{print $2}')
errs=$(grep -o "wkc_errors [0-9]*" "$LOGS/t4_loss.log" | awk '{print $2}')
recov=$(grep -o "recoveries [0-9]*" "$LOGS/t4_loss.log" | awk '{print $2}')
if [ -n "$errs" ] && [ "$errs" -gt 0 ] && [ "$last" = "$exp" ]; then
    result T4 "PASS (loss seen: $errs WKC errors; recovered: last WKC $last = expected, recoveries $recov)"
else
    result T4 "FAIL (rc $r4, wkc_errors '$errs', last '$last', expected '$exp', recoveries '$recov')"
fi
fi

# ------------------------------------------------------- helpers T5-T7
# value after "key " on the "=== ..." / "    echo_slave" / "    dc_slave" lines
field() { grep -h -e '^===' -e '^    echo_slave' -e '^    dc_slave' "$1" | grep -o "$2 [-0-9x/a-f]*" | head -1 | awk '{print $2}'; }
# value after " key " on the "=== <name>:" line (e.g. pdf log echo mismatch,
# pdf log pd torn, pdf log c1echo ok)
pdf() { grep -h "^=== $2:" "$1" | grep -o " $3 [-0-9/.]*" | head -1 | awk '{print $2}'; }
# first number after "key " anywhere in the log (e.g. lnum log recoveries)
lnum() { grep -o "$2 [0-9]*" "$1" | head -1 | awk '{print $2}'; }
pstats() { python3 -I "$PORT/test/host/pcap_dgrams.py" stats "$PCAP/$1.pcap" > "$LOGS/stats_$1.txt" 2>&1; }
lrw_count() { grep -o "LRW=[0-9]*" "$LOGS/stats_$1.txt" | cut -d= -f2; }
check() { # description command...   (PASS when the command succeeds)
    local d=$1; shift
    if "$@" >/dev/null 2>&1; then say "    ok   $d"; else say "    FAIL $d"; FAILS=$((FAILS + 1)); fi
}
eq() { [ "$1" = "$2" ]; }

# ------------------------------------------------- T5 identity / count check
refused_case() { # name mismatches missing idres-list
    local n=$1 log="$LOGS/$1.log"
    pstats "$n"
    say "  $n: $(grep '^=== id' "$log")"
    check "$n: refused (rc -6, state 9)" \
        sh -c "grep -q '^=== rc -6\$' '$log' && grep -q '^=== g_ecat: state 9 ' '$log'"
    check "$n: id_refused 1, mismatches $2, missing $3" \
        sh -c "[ '$(field "$log" refused)' = 1 ] && [ '$(field "$log" mismatches)' = '$2' ] && [ '$(field "$log" missing)' = '$3' ]"
    check "$n: idres $4" sh -c "grep '^=== id' '$log' | grep -q 'idres $4\$'"
    check "$n: no process data sent (LRW count '$(lrw_count "$n")')" eq "$(lrw_count "$n")" ""
    check "$n: no 'all slaves OP', 'OP refused' logged, every slave back in INIT" \
        sh -c "! grep -q 'all slaves OP' '$log' && grep -q 'OP refused' '$log' && ! grep '^    slave ' '$log' | grep -vq ' state 01 '"
    # a refused device is never asked for SAFE-OP (AL control 0x04): it stays
    # in PRE-OP until it is sent back to INIT
    check "$n: refused slaves kept in PRE-OP: no SAFE-OP request on the wire ($(grep '^alctl' "$LOGS/stats_$n.txt"))" \
        sh -c "grep -q 'slaves stay in PRE-OP' '$log' && grep -q '^alctl' '$LOGS/stats_$n.txt' && ! grep '^alctl' '$LOGS/stats_$n.txt' | grep -q ' 04='"
}
if want T5; then
FAILS=0
run_cap app_id_hw_cm8 "$BIN/app_id_hw_cm8" $IF_M
refused_case app_id_hw_cm8 2 0 "1:0x0f 2:0x0f"
run_cap app_id_name_cm8 "$BIN/app_id_name_cm8" $IF_M
refused_case app_id_name_cm8 1 0 "1:0x11 2:0x01"
SIMOPT="-n 3" run_cap app_id_n3_cm8 "$BIN/app_id_sim_cm8" $IF_M
refused_case app_id_n3_cm8 1 0 "1:0x01 2:0x01 3:0x20"
check "app_id_n3_cm8: count_ok 0, '3 slave(s) found, 2 expected'" \
    sh -c "[ '$(field "$LOGS/app_id_n3_cm8.log" count_ok)' = 0 ] && grep -q '3 slave(s) found, 2 expected' '$LOGS/app_id_n3_cm8.log'"
SIMOPT="-n 1" run_cap app_id_n1_cm8 "$BIN/app_id_sim_cm8" $IF_M
refused_case app_id_n1_cm8 0 1 "1:0x01"
run_cap app_master_cfg_cm8 "$BIN/app_master_cfg_cm8" $IF_M
refused_case app_master_cfg_cm8 2 0 "1:0x0f 2:0x0f"
pstats app_master_cfg_cm8
check "app_master_cfg_cm8: DC set-up skipped after the failed identity check (no static drift frames, no SYNC0 write, 'DC: skipped')" \
    sh -c "grep -q 'frmw_0910_alone=0' '$LOGS/stats_app_master_cfg_cm8.txt' && grep -q 'fpwr_0981: -' '$LOGS/stats_app_master_cfg_cm8.txt' && grep -q 'DC: skipped (identity check failed)' '$LOGS/app_master_cfg_cm8.log'"
run_cap app_id_ok_cm8 "$BIN/app_id_sim_cm8" $IF_M; r=$?
say "  app_id_ok_cm8: $(grep '^=== id' "$LOGS/app_id_ok_cm8.log")"
check "app_id_ok_cm8 (matching table, policy 2): identity ok, OP, rc $r" \
    sh -c "[ $r = 0 ] && grep -q 'identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok' '$LOGS/app_id_ok_cm8.log' && grep -q 'all slaves OP' '$LOGS/app_id_ok_cm8.log'"
check "app_cyc_cm8 (T3 build: policy 1, hardware table): warning only, OP, rc 0" \
    sh -c "grep -q 'warning only (APP_ID_POLICY=1)' '$LOGS/app_cyc_cm8.log' && grep -q 'all slaves OP' '$LOGS/app_cyc_cm8.log' && grep -q '^=== rc 0\$' '$LOGS/app_cyc_cm8.log'"
[ $FAILS = 0 ] && result T5 PASS || result T5 "FAIL ($FAILS check(s))"
fi

# --------------------------------------------------------- T6 echo check
LAGBINS=10   # APP_ECHO_MAX_LAG 8 + 2
echo_case() { # name lag
    local n=$1 log="$LOGS/$1.log" lag=$2 k line want_bins
    say "  $n: $(grep '^=== echo' "$log")"
    check "$n: rc 0, 2 echo slaves" sh -c "grep -q '^=== rc 0\$' '$log' && grep -q '^=== echo: check 1 slaves 2 ' '$log'"
    check "$n: stale 0, mismatch 0, counter stalls 0" \
        sh -c "[ '$(field "$log" stale)' = 0 ] && [ '$(field "$log" mismatch)' = 0 ] && [ '$(field "$log" counter_stalls)' = 0 ]"
    while read -r line; do
        say "    $line"
        # echo_slave S ok N stale N mism N skip N warm N adv N same N stalls N jumps N runmax N last_lag N lag b0 b1 ...
        set -- $line
        local sl=$2 ok=$4 skip=${10} warm=${12} adv=${14} same=${16} jumps=${20} last=${24}
        shift 25
        local bins="$*"
        want_bins=""
        for k in $(seq 0 $((LAGBINS - 1))); do
            if [ $k = $lag ]; then want_bins="$want_bins $ok"; else want_bins="$want_bins 0"; fi
        done
        check "$n slave $sl: every evaluated cycle ok with lag $lag (ok $ok + warmup $warm + skipped $skip = $CYCLES, warmup <= 2, last lag $last)" \
            sh -c "[ '$bins' = '${want_bins# }' ] && [ $((ok + warm + skip)) = $CYCLES ] && [ $warm -le 2 ] && [ '$last' = $lag ]"
        check "$n slave $sl: counter advanced in every valid cycle (adv $adv same $same jumps $jumps)" \
            sh -c "[ $same = 0 ] && [ $((adv + jumps)) -ge $((CYCLES - skip - 1)) ]"
    done < <(grep '^    echo_slave' "$log" | sed 's/^ *//')
}
if want T6; then
FAILS=0
run_cap app_echo_lrw_cm8 "$BIN/app_echo_cm8" $IF_M
echo_case app_echo_lrw_cm8 1
SIMOPT="-L" run_cap app_echo_nolrw_cm8 "$BIN/app_echo_cm8" $IF_M
pstats app_echo_nolrw_cm8
say "  app_echo_nolrw_cm8 (esc_sim -L): $(head -1 "$LOGS/stats_app_echo_nolrw_cm8.txt")"
echo_case app_echo_nolrw_cm8 2
[ $FAILS = 0 ] && result T6 PASS || result T6 "FAIL ($FAILS check(s))"
fi

# ---------------------------------------------------------------- T7 DC
dc_case() { # name expected-iterm(ns) tolerance(ns)
    local n=$1 log="$LOGS/$1.log" it avg
    pstats "$n"
    say "  $n: $(grep '^=== dc' "$log")"
    grep '^    dc_slave' "$log" | sed 's/^/  /' | tee -a "$SUMMARY" >/dev/null
    grep -e 'DC: ' -e 'dc: err' -e 'dc diff' "$log" | tail -6 | sed 's/^/    /' >> "$SUMMARY"
    say "    pcap: $(head -2 "$LOGS/stats_$n.txt" | tr '\n' ' ')"
    check "$n: DC on, reference slave 1, static drift compensation 15000 stand-alone FRMW 0x0910 (no reply: $(field "$log" fail))" \
        sh -c "[ '$(field "$log" enabled)' = 1 ] && [ '$(field "$log" ref)' = 1 ] && [ '$(field "$log" static)' = 15000 ] && grep -q 'frmw_0910_alone=15000' '$LOGS/stats_$n.txt'"
    check "$n: SYNC0 on slaves 1+2 (mask 0x6; read back 0x0981=0x03, cycle 1000000 ns; FPWR 0981=03 on the wire)" \
        sh -c "[ '$(field "$log" sync0)' = 0x6 ] && [ \$(grep -c 'SYNC0 slave [12]: 0x0981=0x03 cycle 1000000 ns' '$log') = 2 ] && grep -q '1001=03' '$LOGS/stats_$n.txt' && grep -q '1002=03' '$LOGS/stats_$n.txt'"
    check "$n: SYNC0 switched off at the end (FPWR 0981=00 after =03)" \
        sh -c "grep -q '1001=03.*1001=00' '$LOGS/stats_$n.txt' && grep -q '1002=03.*1002=00' '$LOGS/stats_$n.txt'"
    check "$n: PI evaluated $(field "$log" samples) of $DC_CYCLES cycles, coarse steps $(field "$log" coarse) (<= 3)" \
        sh -c "[ '$(field "$log" samples)' -ge $((DC_CYCLES * 95 / 100)) ] && [ '$(field "$log" coarse)' -le 3 ]"
    it=$(field "$log" iterm)
    check "$n: integral term $it ns/cycle = $2 +/- $3" sh -c "[ $((it - $2)) -le $3 ] && [ $(($2 - it)) -le $3 ]"
    avg=$(grep '^=== dc' "$log" | grep -o 'sec_err [-0-9/]*' | cut -d' ' -f2 | cut -d/ -f2)
    check "$n: mean phase error of the last second $avg ns (|.| <= 20000)" sh -c "[ ${avg#-} -le 20000 ]"
    check "$n: 0x092C of slave 2 read $(field "$log" diff_reads) times (fail $(field "$log" diff_fail))" \
        sh -c "[ '$(field "$log" diff_reads)' -ge $((DC_CYCLES / 20)) ]"
    check "$n: echo check alongside: stale 0, mismatch 0" \
        sh -c "[ '$(field "$log" stale)' = 0 ] && [ '$(field "$log" mismatch)' = 0 ]"
    say "    $(grep '^    cycles ' "$log" | sed 's/^ *//') (WKC errors / overruns come from Linux scheduling here; not a pass criterion)"
}
if want T7; then
FAILS=0
# 0 ppm, and 5 s after start the application clock steps by +400 us (a phase
# jump between master and reference clock): one realignment must follow
run_cap app_dc_0ppm_cm8 env HOST_CLOCK_PPM=0 HOST_CLOCK_STEP_NS=400000 HOST_CLOCK_STEP_AT_MS=5000 "$BIN/app_dc_cm8" $IF_M
dc_case app_dc_0ppm_cm8 0 60
check "app_dc_0ppm_cm8: +400 us clock step at 5 s -> realigned (coarse steps $(field "$LOGS/app_dc_0ppm_cm8.log" coarse) >= 1, see the dc: lines)" \
    sh -c "[ '$(field "$LOGS/app_dc_0ppm_cm8.log" coarse)' -ge 1 ]"
run_cap app_dc_pos_cm8 env HOST_CLOCK_PPM=$HOST_PPM "$BIN/app_dc_cm8" $IF_M
dc_case app_dc_pos_cm8 $HOST_PPM $((HOST_PPM / 3 + 20))
run_cap app_dc_neg_cm8 env HOST_CLOCK_PPM=-$HOST_PPM "$BIN/app_dc_cm8" $IF_M
dc_case app_dc_neg_cm8 -$HOST_PPM $((HOST_PPM / 3 + 20))
# Disturbance: freeze the simulator 6 times for 3..15 ms (SIGSTOP/SIGCONT)
# while the PI runs (+HOST_PPM). Frames are lost or answered late, so the
# phase readings scatter: the PI must not realign on them (coarse steps
# stay at the start-up one, "rejected" counts the refusals) and its
# integral term must stay at the clock-rate difference. After a freeze the
# simulator answers its backlog: a reply that comes back after its request
# timed out must not be taken as the answer of another request that reuses
# its index (port nicdrv.c: request match, counted as rx_stale), and one
# odd AL status read must not make the state check reconfigure slaves that
# are in OP (two checks in a row): recoveries 0, echo mismatch 0.
# STALL_REPEAT=N runs the case N times (only the first run is captured).
# Before these fixes the case failed in about 1 run of 3 (recoveries 2,
# echo mismatch 86..180; cm/README.md, second-phase review fixes).
stall_run() { # name capture(0/1)
    local n=$1 log="$LOGS/$1.log" tp="" sp d app
    sim_start "$n"
    if [ "$2" = 1 ]; then
        ip netns exec $NSM tcpdump -i $IF_M -s 0 -U -w "$PCAP/$n.pcap" ether proto 0x88a4 > "$LOGS/tcpdump_$n.log" 2>&1 &
        tp=$!
    fi
    sleep 1
    ip netns exec $NSM env CMPORT_IFNAME=$IF_M HOST_CLOCK_PPM=$HOST_PPM "$BIN/app_dc_cm8" $IF_M > "$log" 2>&1 &
    app=$!
    sleep 5
    sp=$(cat "$BASE/sim.pid")
    for d in 0.003 0.006 0.010 0.015 0.004 0.008; do
        kill -STOP $sp; sleep $d; kill -CONT $sp; sleep 0.4
    done
    wait $app
    sleep 1
    if [ -n "$tp" ]; then kill -INT $tp 2>/dev/null; wait $tp 2>/dev/null; fi
    sim_stop
}
n=app_dc_stall_cm8; log="$LOGS/$n.log"
stall_run $n 1
say "  $n: $(grep '^=== dc' "$log")"
say "    $(grep '^    cycles ' "$log" | sed 's/^ *//')"
say "    $(grep '^    state_checks ' "$log" | sed 's/^ *//') | $(grep '^=== echo:' "$log")"
grep 'dc: err' "$log" | sed 's/^/    /' >> "$SUMMARY"
it=$(field "$log" iterm)
check "$n: wkc errors seen ($(grep -o 'wkc_errors [0-9]*' "$log" | head -1)), coarse steps $(field "$log" coarse) <= 1 after start-up, rejected $(field "$log" rejected)" \
    sh -c "[ '$(field "$log" coarse)' -le 1 ]"
check "$n: integral term $it ns/cycle still $HOST_PPM +/- $((HOST_PPM / 3 + 20))" \
    sh -c "[ $((${it:-99999} - HOST_PPM)) -le $((HOST_PPM / 3 + 20)) ] && [ $((HOST_PPM - ${it:-99999})) -le $((HOST_PPM / 3 + 20)) ]"
check "$n: echo check: mismatch 0 (stale allowed after lost frames: $(pdf "$log" echo stale); not-OP cycles skipped $(pdf "$log" echo notop))" \
    sh -c "[ '$(pdf "$log" echo mismatch)' = 0 ]"
check "$n: no slave reconfigured (recoveries $(lnum "$log" recoveries); postponed $(lnum "$log" deferred); replies rejected by the request match $(lnum "$log" rx_stale))" \
    sh -c "[ '$(lnum "$log" recoveries)' = 0 ]"
STALL_REPEAT=${STALL_REPEAT:-1}
if [ "$STALL_REPEAT" -gt 1 ]; then
    bad_rec=0; bad_mis=0; bad_pi=0
    for k in $(seq 2 "$STALL_REPEAT"); do
        m=${n}_r$k; ml="$LOGS/$m.log"
        stall_run "$m" 0
        rec=$(lnum "$ml" recoveries); mis=$(pdf "$ml" echo mismatch); co=$(field "$ml" coarse); itk=$(field "$ml" iterm)
        say "    repeat $k: recoveries ${rec:-?} postponed $(lnum "$ml" deferred) rx_stale $(lnum "$ml" rx_stale) | echo mismatch ${mis:-?} stale $(pdf "$ml" echo stale) notop $(pdf "$ml" echo notop) | coarse ${co:-?} iterm ${itk:-?} | wkc_errors $(lnum "$ml" wkc_errors)"
        [ "${rec:-x}" = 0 ] || bad_rec=$((bad_rec + 1))
        [ "${mis:-x}" = 0 ] || bad_mis=$((bad_mis + 1))
        if ! { [ "${co:-9}" -le 1 ] && [ $((${itk:-99999} - HOST_PPM)) -le $((HOST_PPM / 3 + 20)) ] && [ $((HOST_PPM - ${itk:-99999})) -le $((HOST_PPM / 3 + 20)) ]; }; then
            bad_pi=$((bad_pi + 1))
        fi
    done
    check "$n, $((STALL_REPEAT - 1)) more runs: no slave reconfigured in any run (runs with recoveries: $bad_rec)" eq "$bad_rec" 0
    check "$n, $((STALL_REPEAT - 1)) more runs: echo mismatch 0 in every run (runs with mismatches: $bad_mis)" eq "$bad_mis" 0
    check "$n, $((STALL_REPEAT - 1)) more runs: PI coarse <= 1 and integral term in range in every run (runs off: $bad_pi)" eq "$bad_pi" 0
fi
[ $FAILS = 0 ] && result T7 PASS || result T7 "FAIL ($FAILS check(s))"
fi

# ---------------------------------------------- T8 process-data interface
# (no network needed; placed here because check() is defined above)
if want T8; then
FAILS=0
gcc $CFLAGS $PDINC -I "$APP" "$PORT/test/host/test_pd.c" "$APP/ecat_pd_cm.c" "$SRC/cpu1/ecat_pd_cpu1.c" \
    -o "$BIN/test_pd" -lpthread > "$LOGS/build_test_pd.log" 2>&1
r=$?
say "  build test_pd: rc=$r, $(grep -c 'warning:' "$LOGS/build_test_pd.log") gcc warning(s)"
gcc $CFLAGS $PDINC -I "$APP" '-DECAT_PD_BARRIER()=((void)0)' "$PORT/test/host/test_pd.c" "$APP/ecat_pd_cm.c" \
    "$SRC/cpu1/ecat_pd_cpu1.c" -o "$BIN/test_pd_nobarrier" -lpthread > "$LOGS/build_test_pd_nobarrier.log" 2>&1
"$BIN/test_pd" ${PD_STRESS_S:-10} > "$LOGS/test_pd.log" 2>&1; r=$?
grep -e '^part' -e '^  ' -e '^FAIL' -e '^test_pd' "$LOGS/test_pd.log" | sed 's/^/    /' | tee -a "$SUMMARY" >/dev/null
check "test_pd (functional + ${PD_STRESS_S:-10} s two-thread stress) exit 0: $(tail -1 "$LOGS/test_pd.log")" eq "$r" 0
"$BIN/test_pd_nobarrier" ${PD_STRESS_S:-10} > "$LOGS/test_pd_nobarrier.log" 2>&1
say "    negative control without barriers (information only): $(grep -e 'inconsistent' "$LOGS/test_pd_nobarrier.log" | tr -s ' ' | tr '\n' ' ')"
[ $FAILS = 0 ] && result T8 PASS || result T8 "FAIL ($FAILS check(s))"
fi

# ------------------------------------------- T9 process data with "CPU1"
# histogram fields after "lag" / "frame" on the c1echo line (12 bins each)
pdh() { grep -h '^=== c1echo:' "$1" | sed "s/.* $2 //" | awk -v n=12 '{for(i=1;i<=n;i++) printf "%s ", $i}'; }
if want T9; then
FAILS=0
n=app_pd_timer_cm8; log="$LOGS/$n.log"
run_cap $n env HOST_PD_STOP_AT_MS=3500 HOST_PD_STOP_MS=300 "$BIN/app_pd_cm8" $IF_M; r=$?
say "  $n: $(grep '^=== pd' "$log")"
say "    $(grep '^=== c1:' "$log")"
say "    $(grep '^=== c1echo' "$log")"
say "    $(grep '^=== echo:' "$log")"
grep -e '^\[c1\]' "$log" | head -4 | sed 's/^/    /' >> "$SUMMARY"
grep -e ' pd: ' "$log" | head -6 | sed 's/^/    /' >> "$SUMMARY"
check "$n: rc $r (all cycles with the expected WKC)" eq "$r" 0
check "$n: layout exported (slave 1 out 0 / in 0), the CPU1 demo drove slave 1 (ESC_SIM)" \
    sh -c "grep -q 'pd: slave 1: out off 0 bits 32.0, in off 0 bits 32.0' '$log' && grep -q 'C1: pd tick [0-9]* slave 1 ' '$log'"
check "$n: CPU1 took the outputs twice, lost them once (takeovers $(pdf "$log" pd takeovers), losses $(pdf "$log" pd losses))" \
    sh -c "[ '$(pdf "$log" pd takeovers)' = 2 ] && [ '$(pdf "$log" pd losses)' = 1 ]"
check "$n: no torn / layout-mismatched / short image used (torn $(pdf "$log" pd torn) retries $(pdf "$log" pd retries))" \
    sh -c "[ '$(pdf "$log" pd torn)' = 0 ] && [ '$(pdf "$log" pd lay_mism)' = 0 ] && [ '$(pdf "$log" pd short)' = 0 ]"
check "$n: CPU1 echo through esc_sim: ok $(pdf "$log" c1echo ok), stale $(pdf "$log" c1echo stale), mismatch $(pdf "$log" c1echo mismatch)" \
    sh -c "[ '$(pdf "$log" c1echo mismatch)' = 0 ] && [ '$(pdf "$log" c1echo stale)' = 0 ] && [ '$(pdf "$log" c1echo ok)' -ge $((CYCLES * 8 / 10)) ]"
check "$n: CPU1 halted $(pdf "$log" c1 paused) ticks; afterwards it saw the master's own frame(s) and restarted its echo check (foreign $(pdf "$log" c1 foreign))" \
    sh -c "[ '$(pdf "$log" c1 foreign)' -ge 1 ] && [ '$(pdf "$log" c1 paused)' -ge 250 ]"
check "$n: master's echo check resumed while CPU1 was halted (ok $(pdf "$log" echo ok)), mismatch/stale/stalls 0" \
    sh -c "[ '$(pdf "$log" echo ok)' -ge 100 ] && [ '$(pdf "$log" echo mismatch)' = 0 ] && [ '$(pdf "$log" echo stale)' = 0 ] && [ '$(pdf "$log" echo counter_stalls)' = 0 ]"
check "$n: CPU1 log lines printed ($(pdf "$log" c1 lines))" sh -c "[ '$(pdf "$log" c1 lines)' -ge 4 ]"
say "    echo lag (ticks 0..11): $(pdh "$log" lag)| frame lag: $(pdh "$log" frame)"

n=app_pd_sync_cm8; log="$LOGS/$n.log"
run_cap $n env HOST_PD_TRIGGER=1 "$BIN/app_pd_cm8" $IF_M; r=$?
say "  $n: $(grep '^=== pd' "$log")"
say "    $(grep '^=== c1:' "$log")"
say "    $(grep '^=== c1echo' "$log")"
check "$n: rc $r" eq "$r" 0
set -- $(pdh "$log" frame); f1=$2; fsum=0; for v in "$@"; do fsum=$((fsum + v)); done
set -- $(pdh "$log" lag); l2=$3; lsum=0; for v in "$@"; do lsum=$((lsum + v)); done
check "$n: synchronous CPU1: frame lag 1 in $f1 of $fsum images (>= 99 %)" sh -c "[ $fsum -gt 1000 ] && [ $((f1 * 100)) -ge $((fsum * 99)) ]"
check "$n: synchronous CPU1: echo lag 2 in $l2 of $lsum checks (>= 99 %), mismatch $(pdf "$log" c1echo mismatch)" \
    sh -c "[ $lsum -gt 1000 ] && [ $((l2 * 100)) -ge $((lsum * 99)) ] && [ '$(pdf "$log" c1echo mismatch)' = 0 ]"
check "$n: one takeover, no loss" sh -c "[ '$(pdf "$log" pd takeovers)' = 1 ] && [ '$(pdf "$log" pd losses)' = 0 ]"
say "    echo lag (ticks 0..11): $(pdh "$log" lag)| frame lag: $(pdh "$log" frame)"

# ECAT_PD_DEMO_PAUSE_AT=3500 (the demo stops itself for 300 ticks), loss
# policy zero: the master must report owner "zero" while CPU1 is silent,
# its own echo pattern must stay off (zero policy), CPU1 takes over again
n=app_pd_pause_cm8; log="$LOGS/$n.log"
run_cap $n "$BIN/app_pd_pause_cm8" $IF_M; r=$?
say "  $n: $(grep '^=== pd' "$log")"
say "    $(grep '^=== c1:' "$log")"
say "    $(grep '^=== echo:' "$log")"
grep -e 'PAUSED' -e 'owner zero' "$log" | head -4 | sed 's/^/    /' >> "$SUMMARY"
check "$n: rc $r" eq "$r" 0
check "$n: demo paused itself ('PAUSED 300' in its log line, $(grep -o 'PAUSED [0-9]*' "$log" | head -1))" \
    sh -c "grep -q 'C1: pd tick [0-9]* slave 1 .* PAUSED 300 ' '$log'"
check "$n: owner changes 3 (app -> cpu1 -> zero -> cpu1): takeovers 2, losses 1" \
    sh -c "[ '$(pdf "$log" pd changes)' = 3 ] && [ '$(pdf "$log" pd takeovers)' = 2 ] && [ '$(pdf "$log" pd losses)' = 1 ]"
check "$n: policy zero keeps the master's echo pattern off during the pause (echo ok $(pdf "$log" echo ok) <= 10; ~580 with policy app), CPU1 echo mismatch $(pdf "$log" c1echo mismatch)" \
    sh -c "[ '$(pdf "$log" echo ok)' -le 10 ] && [ '$(pdf "$log" echo mismatch)' = 0 ] && [ '$(pdf "$log" c1echo mismatch)' = 0 ]"
say "    (information) per-second pd lines showing owner zero: $(grep -c 'pd: owner zero' "$log")"
[ $FAILS = 0 ] && result T9 PASS || result T9 "FAIL ($FAILS check(s))"
fi

# ------------------------------------------------ T10 phase B (APP_ISR=1)
# value after "key " on the "=== isr:" / "=== sdo:" lines
isf() { grep -h "^=== $2:" "$1" | grep -o " $3 [-0-9.]*" | head -1 | awk '{print $2}'; }
isr_common() { # name expected-cycles
    local n=$1 log="$LOGS/$1.log" cyc
    cyc=$(grep -o '    cycles [0-9]*' "$log" | awk '{print $2}')
    say "  $n: $(grep '^=== isr:' "$log" | cut -c1-260)"
    say "    $(grep '^    cycles ' "$log" | sed 's/^ *//')"
    say "    $(grep '^    lateness ns' "$log" | sed 's/^ *//')"
    say "    $(grep 'host isr:' "$log" | head -1)"
    grep -e ' isr: entry' -e ' isr hist' "$log" | tail -4 | sed 's/^/    /' >> "$SUMMARY"
    check "$n: $cyc cycles = $2, all in the interrupt (runs $(isf "$log" isr runs) = interrupts $(isf "$log" isr calls), early $(isf "$log" isr early))" \
        sh -c "[ '$cyc' = $2 ] && [ '$(isf "$log" isr runs)' = '$(isf "$log" isr calls)' ] && [ '$(isf "$log" isr early)' = 0 ]"
    check "$n: histograms count every cycle (start $(isf "$log" isr hist_start_sum), entry $(isf "$log" isr hist_entry_sum), time $(isf "$log" isr hist_time_sum))" \
        sh -c "[ '$(isf "$log" isr hist_start_sum)' = $2 ] && [ '$(isf "$log" isr hist_entry_sum)' = $2 ] && [ '$(isf "$log" isr hist_time_sum)' = $2 ]"
    check "$n: scope test points one pulse per cycle (cycle $(isf "$log" isr cycle_rise)/$(isf "$log" isr cycle_fall), isr $(isf "$log" isr isr_rise)/$(isf "$log" isr isr_fall))" \
        sh -c "[ '$(isf "$log" isr cycle_rise)' = $2 ] && [ '$(isf "$log" isr cycle_fall)' = $2 ] && [ '$(isf "$log" isr isr_rise)' = $2 ] && [ '$(isf "$log" isr isr_fall)' = $2 ]"
    check "$n: main loop ran while cyclic (bg_runs $(isf "$log" isr bg_runs), 'cyc' lines $(grep -c ' cyc [0-9]* wkc' "$log"), 'isr:' lines $(grep -c ' isr: entry' "$log"), hist lines $(grep -c ' isr hist ' "$log")), windows closed by the interrupt (timeouts $(isf "$log" isr win_timeouts))" \
        sh -c "[ '$(isf "$log" isr bg_runs)' -ge $(($2 / 200)) ] && [ \$(grep -c ' isr: entry' '$log') -ge $(($2 / 1500)) ] && [ \$(grep -c ' isr hist ' '$log') -ge 3 ] && [ '$(isf "$log" isr win_timeouts)' = 0 ]"
    check "$n: interrupt thread SCHED_FIFO and pinned with the main loop (cpu $(isf "$log" isr cpu), fifo $(isf "$log" isr fifo))" \
        sh -c "[ '$(isf "$log" isr fifo)' = 1 ] && [ '$(isf "$log" isr cpu)' -ge 0 ]"
}
if want T10; then
FAILS=0
NCPU=$(nproc)
SIMWRAP_T10="taskset -c 0-$((NCPU - 2))"
say "  T10: interrupt thread + main loop on CPU $((NCPU - 1)), esc_sim on CPUs 0-$((NCPU - 2))"
# SCHED_FIFO needs RT bandwidth: with CONFIG_RT_GROUP_SCHED and the cgroup v2
# cpu controller an ssh session's scope has none (sched_setscheduler ->
# EPERM), and inside "ip netns exec" /sys/fs/cgroup is not mounted. So this
# script's own shell moves into the root cgroup here (its children inherit
# it); runtime only, nothing persistent is changed, it ends with the script.
if echo $$ > /sys/fs/cgroup/cgroup.procs 2>/dev/null; then
    say "  T10: test script moved to the root cgroup (SCHED_FIFO allowed; runtime only)"
else
    say "  T10: could not move to the root cgroup: SCHED_FIFO will be refused"
fi
ROOTCG=()

n=app_isr_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" run_cap $n "${ROOTCG[@]}" "$BIN/$n" $IF_M; r=$?
isr_common $n $CYCLES
check "$n: rc $r (every cycle with the expected WKC)" eq "$r" 0
echo_case $n 1

n=app_isr_dc_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" run_cap $n env HOST_CLOCK_PPM=$HOST_PPM "${ROOTCG[@]}" "$BIN/$n" $IF_M; r=$?
isr_common $n $DC_CYCLES
dc_case $n $HOST_PPM $((HOST_PPM / 3 + 20))
say "    (rc $r; WKC errors / overruns of the DC runs come from Linux scheduling, as in T7)"

n=app_isr_pd_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" run_cap $n env HOST_PD_STOP_AT_MS=3500 HOST_PD_STOP_MS=300 "${ROOTCG[@]}" "$BIN/$n" $IF_M; r=$?
isr_common $n $CYCLES
say "    $(grep '^=== pd' "$log")"
say "    $(grep '^=== c1echo' "$log")"
check "$n: rc $r" eq "$r" 0
check "$n: CPU1 took the outputs twice, lost them once (takeovers $(pdf "$log" pd takeovers), losses $(pdf "$log" pd losses)), torn $(pdf "$log" pd torn)" \
    sh -c "[ '$(pdf "$log" pd takeovers)' = 2 ] && [ '$(pdf "$log" pd losses)' = 1 ] && [ '$(pdf "$log" pd torn)' = 0 ] && [ '$(pdf "$log" pd lay_mism)' = 0 ]"
check "$n: CPU1 echo ok $(pdf "$log" c1echo ok), stale $(pdf "$log" c1echo stale), mismatch $(pdf "$log" c1echo mismatch); master echo during the halt ok $(pdf "$log" echo ok) mismatch $(pdf "$log" echo mismatch)" \
    sh -c "[ '$(pdf "$log" c1echo mismatch)' = 0 ] && [ '$(pdf "$log" c1echo stale)' = 0 ] && [ '$(pdf "$log" c1echo ok)' -ge $((CYCLES * 8 / 10)) ] && [ '$(pdf "$log" echo ok)' -ge 100 ] && [ '$(pdf "$log" echo mismatch)' = 0 ]"

# slave loss: simulator stopped ~3 s after the start, a fresh one 1 s later;
# the main loop recovers while the interrupt keeps cycling
n=app_isr_t4_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" sim_start ${n}_a
ip netns exec $NSM tcpdump -i $IF_M -s 0 -U -w "$PCAP/$n.pcap" ether proto 0x88a4 > "$LOGS/tcpdump_$n.log" 2>&1 &
tp=$!
sleep 1
ip netns exec $NSM env CMPORT_IFNAME=$IF_M "${ROOTCG[@]}" "$BIN/$n" $IF_M > "$log" 2>&1 &
app=$!
sleep 3
sim_stop
sleep 1
SIMWRAP="$SIMWRAP_T10" sim_start ${n}_b
wait $app
sleep 1; kill -INT $tp 2>/dev/null; wait $tp 2>/dev/null
sim_stop
isr_common $n 8000
exp=$(grep -o "expected_wkc [0-9]*" "$log" | awk '{print $2}')
last=$(grep -o "wkc_last [-0-9]*" "$log" | awk '{print $2}')
errs=$(grep -o "wkc_errors [0-9]*" "$log" | awk '{print $2}')
recov=$(grep -o "recoveries [0-9]*" "$log" | awk '{print $2}')
ovr=$(grep -o "overruns [0-9]*" "$log" | head -1 | awk '{print $2}')
check "$n: loss seen ($errs WKC errors), recovered by the main loop (recoveries $recov, last WKC $last = expected $exp)" \
    sh -c "[ -n '$errs' ] && [ '$errs' -gt 0 ] && [ '$last' = '$exp' ] && [ '${recov:-0}' -ge 1 ]"
check "$n: the interrupt kept cycling during the recovery: overruns $ovr (<= 100; information: the polled T4 run had $(grep -o 'overruns [0-9]*' "$LOGS/t4_loss.log" 2>/dev/null | head -1 | awk '{print $2}'))" \
    sh -c "[ '${ovr:-999}' -le 100 ]"

# SDO 0x1000:00 of slave 1 from the main loop, back to back. esc_sim has no
# CoE: it answers the mailbox write with a mailbox error, which SOEM v2.0.1
# turns into wkc 0 (src/ec_main.c:1777-1783) and then, mailbox "lost",
# into the repeat-request protocol (:1834-1850) until the SDO timeout
# (50 ms here): every read fails after ~50 ms and the main loop sends FPRD /
# FPWR as fast as the replies come. A load test for frames of the main loop
# next to the interrupt's process data.
n=app_isr_sdo_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" run_cap $n "${ROOTCG[@]}" "$BIN/$n" $IF_M; r=$?
isr_common $n $CYCLES
pstats $n
say "    $(grep '^=== sdo' "$log") | pcap: $(grep fpwr_1000_mbx "$LOGS/stats_$n.txt") $(head -1 "$LOGS/stats_$n.txt" | cut -c1-120)"
grep ' sdo: slave' "$log" | tail -2 | sed 's/^/    /' >> "$SUMMARY"
check "$n: rc $r (main-loop mailbox traffic did not cost the interrupt a cycle)" eq "$r" 0
check "$n: SDO reads $(isf "$log" sdo reads), each bounded by its timeout (max $(isf "$log" sdo max_us) us <= 50000 + 20000), every one reached the slave (mailbox writes on the wire $(grep -o 'fpwr_1000_mbx=[0-9]*' "$LOGS/stats_$n.txt" | cut -d= -f2))" \
    sh -c "[ '$(isf "$log" sdo reads)' -ge 50 ] && [ '$(isf "$log" sdo max_us)' -le 70000 ] && [ \$(grep -o 'fpwr_1000_mbx=[0-9]*' '$LOGS/stats_$n.txt' | cut -d= -f2) -ge '$(isf "$log" sdo reads)' ]"
echo_case $n 1

# Lost replies with two frames per cycle (esc_sim -L: BlockLRW = LRD + LWR,
# src/ec_main.c:2559-2640) and a 2 ms period: ~4 s after the start the
# master's veth goes down for 2 s (every frame then waits its full receive
# timeout, as with a pulled cable), then up again. SOEM waits up to the
# timeout for EACH frame (src/ec_main.c:2716-2747), so the limit is per
# frame: 2 x 475 us + 100 us wake-up of 2000 us. The interrupt must leave
# the main loop about half of the time while every reply is missing (with
# the old one-frame rule, 950 us per frame, it filled the whole period and
# was re-armed 2 us after it returned). Afterwards the main loop brings the
# slaves (process-data watchdog expired: SAFE-OP + error) back to OP, and
# the echo check skips the cycles in which a slave is not confirmed in OP.
n=app_isr_lost_cm8; log="$LOGS/$n.log"
SIMWRAP="$SIMWRAP_T10" sim_start $n "-L"
ip netns exec $NSM env CMPORT_IFNAME=$IF_M "${ROOTCG[@]}" "$BIN/$n" $IF_M > "$log" 2>&1 &
app=$!
sleep 4
t_down=$(python3 -c 'import time; print("%.3f" % time.monotonic())')
ip -n $NSM link set $IF_M down
sleep 2
ip -n $NSM link set $IF_M up
t_up=$(python3 -c 'import time; print("%.3f" % time.monotonic())')
wait $app
sim_stop
isr_common $n 4000
say "    $IF_M down at $t_down, up at $t_up (CLOCK_MONOTONIC s, = the log's time stamps)"
grep -e ' isr: entry' "$log" | sed 's/^/    /' >> "$SUMMARY"
exp=$(lnum "$log" expected_wkc); last=$(grep -o "wkc_last [-0-9]*" "$log" | awk '{print $2}'); errs=$(lnum "$log" wkc_errors)
lmax=$(grep ' isr: entry' "$log" | sed -n 's/.* load \([0-9]*\)\.\([0-9]*\) %.*/\1\2/p' | awk '{v = $1 + 0; if (v > m) m = v} END {print m + 0}')
check "$n: rx timeout limited per frame ('$(grep -o 'rx timeout limited to .*' "$log" | head -1)', frames $(isf "$log" isr frames), limit $(isf "$log" isr rx_max_us) us)" \
    sh -c "grep -q 'rx timeout limited to 475 us per frame (2 frame(s) per cycle, period 2000 us)' '$log' && [ '$(isf "$log" isr frames)' = 2 ]"
check "$n: outage seen ($errs WKC errors), expected WKC again afterwards (last $last = $exp)" \
    sh -c "[ '${errs:-0}' -ge 500 ] && [ '$last' = '$exp' ]"
check "$n: interrupt load in the worst second $((${lmax:-0} / 100)).$(printf %02d $((${lmax:-0} % 100))) % (<= 70 %: the main loop keeps the rest while every reply is lost)" \
    sh -c "[ -n '$lmax' ] && [ '$lmax' -le 7000 ]"
check "$n: echo check: mismatch 0 (not-OP cycles skipped $(pdf "$log" echo notop) >= 1, ok $(pdf "$log" echo ok), stale $(pdf "$log" echo stale))" \
    sh -c "[ '$(pdf "$log" echo mismatch)' = 0 ] && [ '$(pdf "$log" echo notop)' -ge 1 ] && [ '$(pdf "$log" echo ok)' -ge 1000 ]"
say "    (information) state checks $(lnum "$log" state_checks), recoveries $(lnum "$log" recoveries), postponed $(lnum "$log" deferred), rx_stale $(lnum "$log" rx_stale), overruns $(lnum "$log" overruns)"
[ $FAILS = 0 ] && result T10 PASS || result T10 "FAIL ($FAILS check(s))"
fi
exit 0
