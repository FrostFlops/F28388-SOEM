# F28388-SOEM: an EtherCAT master on the F28388D Cortex-M4 EMAC

A [SOEM](https://github.com/OpenEtherCATsociety/SOEM) v2.0.1 EtherCAT master that runs on the Cortex-M4 (CM) core of a TI F28388D (TMDSCNCD28388D controlCARD), using the CM's ordinary Ethernet MAC (J4, DP83822 PHY) as the EtherCAT port. SOEM is used unmodified; the port, the NIC driver and the application live next to it. The chip's own on-chip EtherCAT slave controller (ESC) is used as a test slave: CPU1 runs it with PDI emulation and echoes the process data back, so the whole loop (master, wire, ESC, echo) is on one controlCARD. The master reaches OP and runs a 1 kHz cycle with DC, a CPU1 <-> CM process-data interface, and a cycle driven from a timer interrupt.

Status: working on real hardware (2026-12-09 runs); a research and test project, not a product. Most of the detailed documentation is in Chinese (see [Documentation](#documentation)).

## Results

Measured on the chain described below, on 2026-12-09. The UART logs and the image folders of these runs are not part of this repository; the numbers are summarised in `cm/README.md` (sections 13 and 14).

Rows from "Slave scan" to "CPU1 <-> CM process-data interface" were measured with earlier CM builds, from before the fault-recovery fix and the DC changes (restore in PRE-OP, PI hold, late-sample gate). The echo rows marked "final echo code" use the final CPU1 echo code, which has not changed since. Rows from "Slave power-cycle" onward name their build.

| What | Result |
|---|---|
| Slave scan, SAFE-OP, OP | 2 slaves found, expected WKC 3, identity check ok, all slaves reach OP |
| Polled 1 kHz cycle | 33 000 cycles at WKC 3/3, 0 errors, 0 lost frames, 0 overruns; cycle-time error -1.80..+1.78 us (earlier CM build; the polled range varies between runs: -1.88..+1.80 us with the same build, and the final-code `ecat_cm_slaveinfo` gave -1.18..+1.92 us over 66 000 cycles, 0 errors, 0 overruns) |
| Timer-interrupt cycle | cycle-time error -0.43..+0.43 us (the 50 000-cycle run), 8.0..8.1 % CPU load (73.6..81.4 us per interrupt) |
| Timer-interrupt cycle + DC | 229 000 cycles at WKC 3/3, 0 errors; PI locked in every logged second (steady-state capture only); slave-to-reference clock difference (0x092C) -3..+2 ns |
| DC setup (polled master) | 64-bit reference clock; 15 000 drift-compensation frames in 615 ms; SYNC0 active on both slaves; PI locks about 3 s after OP |
| Process-data echo, polled CPU1 loop | the slave's input counter (SM1 word 0, written by CPU1's roughly 1 ms polling loop, which is not synchronised to the master) advanced in about 98.8 % of cycles and was unchanged in the rest (60 260 of 61 000, never 2 cycles in a row); echo lag 1 in about 98.3 %, lag 2 in about 1.7 %; 0 mismatches |
| Process-data echo, interrupt driven, final echo code (after the code review) | counter +1 and echo lag 1 in every cycle after the first: 27 000 cycles in SYNC0 mode (DC master, 0 rescue echoes) and 17 000 cycles in SM0-event mode (timer-interrupt master, no DC; the same run continued to 152 000 cycles with 0 rescue echoes); WKC 3/3, 0 errors; longest echo interrupt 6.6 us |
| Process-data echo, interrupt driven, earlier version (before the review) | counter +1 and echo lag 1 in every cycle: 229 000 cycles in SYNC0 mode, 50 000 in SM-event mode (66 000 more in SYNC0 mode with a still earlier build); longest echo interrupt 6.6 us |
| CPU1 <-> CM process-data interface | 0 torn reads; when CPU1 stalls, CM takes the outputs back after a 10 ms timeout and CPU1 takes them over again on resume |
| Slave power-cycle (CPU1 resets its own ESC every 45 s), final code, interrupt master | 3 resets, all recovered: slave found lost, station address restored about 1.5-1.6 s later, DC set-up restored in PRE-OP before the SAFE-OP request (15 000 drift frames, 0x092C -5 / 0 / -1 ns right after), SYNC0 active again; outage about 2.4 s per reset (WKC 0/3); DC PI locked in all 152 windows; cycle period error -1025..+1035 ns in the worst window; echo lag 1 in all 147 084 checks, 0 mismatches |
| Slave power-cycle, polled master, final code | 2 resets, both recovered: station address restored 1.5-1.6 s after the loss, DC set-up restored in PRE-OP (no drift-frame burst in the polled build; 0x092C follows with the cyclic FRMW); DC PI error stayed -5.0..+2.2 us through both resets (-4.7..+1.5 us right after them), against -87.9 / -378.6 us with the development build; the restore still blocks the polled loop (overrun 14, latency up to 5.55 ms, kept out of the PI by the late-sample gate); echo lag 1 in all 111 011 checks, 0 mismatches |
| Steady 1 ms cycle with DC, final code | about 14.5 min: 875 000 cycles at WKC 3/3, 0 errors, 0 lost frames, 0 overruns; DC locked in all 873 logged windows; 0x092C -3..+5 ns; worst-window cycle period error -1245..+1495 ns; echo lag 1 in every cycle |
| 125 us cycle, final code (short check) | 112 000 cycles (12 one-second windows) at WKC 3/3, 0 errors, 0 overruns; CPU load 69.6-70.0 %; DC locked in all windows, 0x092C -9..+4 ns; cycle period error -925..+1030 ns; echo lag 1 in all 112 011 checks |
| Cable pulls (development build) | J5-side cable out for about 6 s: 6082 cycles at WKC 0/3, no slave left OP, DC relocked within 1 s; master-side cable out for about 7 s: 7263 cycles without a frame, period stayed within +-0.42 us, all slaves back in OP within 1 s |
| Shorter cycles, `ecat_cm_isr_dc` (development build; 125 us repeated briefly with the final code, see above) | 500 us: 124 000 cycles, 0 errors, CPU load 17.4-17.6 %, DC locked; 250 us: 252 005 cycles, 0 errors, 34.4-34.8 %, DC locked; 125 us: 511 999 cycles, 0 errors, 68.8-69.5 %, DC locked, echo lag 1 in every cycle. Before two fixes the 125 us run never locked DC and showed echo lag 2 in 4.8 % of the cycles |
| 4-hour run (development build from before the final review fixes) | 4 h 03 min, 1 ms cycle with DC: 14 611 304 cycles at WKC 3/3, 0 errors, 0 lost frames, 0 overruns; DC locked in all 14 609 logged seconds; slave-to-reference clock difference (0x092C) -7..+6 ns; echo lag 1 and counter +1 in every cycle; worst-second cycle period error -1365..+1405 ns |

A second master (bare-metal SOEM on a Zynq-7015, 1 ms cycle, SYNC0 on both slaves, frame drifting against SYNC0 by about 8 ppm) also ran 10 000 cycles against the final echo code: counter +1 in all 9 999 steps, echo lag 1 in all 9 999 cycles after the first (the first cycle has no echo yet), WKC 3 in all 10 000 cycles, 0 lost frames (reported by that master; its log is not in this repository).

Not tested with the final echo code: the case where SYNC0 is switched on while the process data already cycles, an odd-sized SM0 layout, and a frame passing the slave within a few us of SYNC0 (where an echo lag of 0 or 2 is expected). The cable pulls, the 500/250 us cycles and the 4-hour run used development builds from before the final review fixes; with the final CM code only the power-cycle tests, a short 125 us run, a 14.5-minute 1 ms run and a 66 000-cycle polled 1 ms run (`ecat_cm_slaveinfo`, WKC 3/3, 0 errors, cycle-time error -1.18..+1.92 us) were done.

Not tested / not done: commercial slaves (only two TI ESCs in PDI emulation, no slave stack, were used), more than two slaves, process images that need several frames, mailbox protocols (SDO/CoE, FoE, EoE; the test slaves have no mailbox), writing the SII EEPROM from this master (the CM master has no such function), and scope measurements of the cycle jitter (the constant ~2.2 us start offset in the interrupt cycle is attributed to a 64-bit time conversion, which is an inference). DC lock flag: with the polled master the negative tail of the DC PI error reaches the 5 us lock threshold, and with the original single-sample rule the DC-locked flag (also passed to CPU1) dropped 5 times in 113 s while the PI stayed in sync. Since 2026-12-10 the flag has a hysteresis: once locked it drops only on one sample above 10 us (`APP_DC_UNLOCK_NS`) or 10 samples in a row above 5 us (`APP_DC_UNLOCK_CYCLES`). On the board the polled master then ran 326 000 cycles with the flag set in every logged second (8 samples between 5.0 and 5.07 us tolerated), and stayed locked through two slave power-cycles; the interrupt master, whose tail stays at about -4.2 us, is unaffected. Short excursions of 5..10 us (fewer than 10 samples) are no longer visible in the flag; `-D APP_DC_UNLOCK_CYCLES=1` restores the old rule.

## Hardware setup

The master is the CM EMAC on J4; the slaves form a daisy chain back to the chip's own ESC:

```
28388 J4 (CM EMAC, DP83822, SOEM master)
   -> F28P65 ESC P0 (slave 1: TI SII, no process data, PDI emulation)
      F28P65 ESC P1
   -> 28388 J5 (on-chip ESC port 0, slave 2 "C2K_ESC_TEST"; J6 unused)
```

- Slave 2 is the 28388 itself: CPU1 initialises the ESC (`cm/cpu1_esc/`), turns on PDI emulation so the master can walk INIT -> PREOP -> SAFEOP -> OP, and echoes the output process data into the inputs. The SII image is `hw/sii/f2838x_esc_test.bin`, generated by `hw/sii/make_sii.py` (written to the card's SII EEPROM from a separate EtherCAT master, for example with SOEM's `eepromtool`; this CM master has no EEPROM write function; back up the original first).
- Slave 1 (an F28P65) is not part of this repository. It ran a separate, RAM-loaded F28P65 program: TI's ESC hardware init with PDI emulation, and TI's f28p65x PDI test SII (identity 0x59D / 0x10003201 rev 1), no process data. Power it and start its program before you reset the 28388 (a RAM program has to be loaded again after a power cycle). CPU1 starts slave 2 (the on-chip ESC) itself before it boots the CM. The CM makes one attempt only: it waits at most 6 s for link on J4, listens for 10 s, scans the chain once, and on any failure stays stopped until the next chip reset.
- Slave 1 is optional, but the default identity table expects both slaves, so `ecat_cm_master` and `ecat_cm_isr_dc` (identity policy 2) refuse OP without it; the other images only warn. For a chain without slave 1, build those two images with `-D APP_ID_POLICY=1`, or give a matching table such as `-D "APP_ID_TABLE={0x59D,0x10003201,0x100,\"C2K_ESC_TEST\"}"` (`cm/README.md` section 9.1). The first board run (the raw probe only) used J4 connected straight to J5. In that setup the master's time base and the ESC clock come from the same crystal, so a DC image would see no real clock drift (inferred; no DC image was run that way).
- **Safety: never connect J4 to a normal LAN while any CM image from this repository runs.** Every CM image starts sending EtherCAT frames (EtherType 0x88A4) about 10 s after it boots from flash. The SOEM master images (`ecat_cm_*`) write registers on whatever answers. The raw probe `ecat_cm_probe` (a default target, default `PROBE_TX_MODE=1`) sends a broadcast BRD every 100 ms. Each image stays silent only if it hears traffic during the 10 s listen window, which is a heuristic, not a guarantee. Keep the EtherCAT cabling separate from your network, with no unmanaged switch between J4 and the first slave (an ESC reflects every EtherCAT broadcast back onto the wire). Before you reconnect J4 to anything else, erase the CM flash or load a CM image that does not use the EMAC.

## Repository layout

| Path | Contents |
|---|---|
| `cm/` | The firmware and its build system. `cm/build/` (`build.py`, `targets.py`), `cm/nic/` (EMAC + PHY driver), `cm/cm_slaveinfo/` (the application), `cm/cpu1/` and `cm/cpu1_esc/` (CPU1 companion firmware, ESC bring-up and echo), `cm/common/` (CPU1 <-> CM shared-memory structures), `cm/cm_common/` (CM log and time base), `cm/cm_probe/` (raw EtherCAT probe), `cm/link/` (linker command files) |
| `cm/soem_port/` | The SOEM port `f2838x_cm`. Upstream stays pristine: `third_party/SOEM` is a git submodule pinned at v2.0.1 and is never edited, the port is a separate directory with the same layout as upstream's ports, and the patch count is 0. `cm/soem_port/UPSTREAM.md` explains the split and how to upgrade |
| `third_party/SOEM` | Upstream SOEM v2.0.1 (submodule) |
| `hw/` | `hw/sii/` (the SII image and its generator) and `hw/tools/`: `uartlog.py` (full UART capture), `elfload.py` (compare ELF load sections), `logsum.py` (summarise a UART log), `logthin.py` (thin a long UART log) |

**Documents cited but not in this repository.** The text refers to the Beckhoff ESC datasheet (by section, for example sec. I 9.1.3.3 and sec. II tables 92 and 103) and to TI documents (C2000Ware, the controlCARD user guide, the DP83822 data sheet). They are not redistributed here and can be obtained from Beckhoff and TI. Board UART logs and the Linux-side test material are not part of this repository either.

## Prerequisites

Windows host (the build was developed there; the tool paths below are the defaults in `cm/build/targets.py` and `build.py` and can be overridden):

- TI Arm C/C++ compiler (armcl) v20.2.7.LTS for the CM: default `C:/ti/ti-cgt-arm_20.2.7.LTS`, env `CGT_ARM`.
- TI C2000 compiler (cl2000) v25.11.1.LTS for CPU1: default `D:/ccs21/ccs/tools/compiler/ti-cgt-c2000_25.11.1.LTS`, env `CGT_C2000`.
- C2000Ware 26.02.00.00, used in place and not copied: default `C:/ti/C2000Ware_26_02_00_00`, env `C2000WARE_ROOT`.
- Python 3 (the build script uses only the standard library) and git on the PATH (the SOEM image builds check the submodule with it). `hw/tools/uartlog.py` needs pyserial.
- To flash and run: TI Code Composer Studio or UniFlash and the TMDSCNCD28388D controlCARD with its on-card XDS100v2 debug probe (the MCU must be powered separately, from J3 or the docking station).

## Getting the code

SOEM is a submodule, so clone recursively:

```bash
git clone --recursive https://github.com/FrostFlops/F28388-SOEM.git
# or, in an existing clone:
git submodule update --init
```

Every build of a SOEM image (every `ecat_cm_*` target except `ecat_cm_probe`) checks that `third_party/SOEM` is on the pinned commit (v2.0.1) and has no local changes; otherwise it fails.

## Building

```bash
cd F28388-SOEM/cm/build
python build.py --list                              # targets, sources, include order
python build.py                                     # default targets: ecat_cpu1 + ecat_cm_probe (RAM + FLASH) and all ecat_cm_* SOEM images (FLASH)
python build.py ecat_cpu1_esc ecat_cm_master --strict   # CPU1 ESC + echo, CM master with identity check, echo check and DC
python build.py ecat_cm_isr_dc ecat_cpu1_esc_scope --strict   # timer-interrupt cycle with DC
python build.py ecat_cm_slaveinfo --opt off         # debug variant (default is -O2)
python build.py ecat_cpu1_esc -D ESC_CPU1_ECHO_TRIG=0   # CPU1 echo from the polled loop instead of interrupts
```

Output goes to `cm/out/<target>/<config>/`. Main CM targets: `ecat_cm_probe` (raw EtherCAT probe), `ecat_cm_slaveinfo` (slave list, OP, 1 ms cycle) / `ecat_cm_slaveinfo_only` (slave list only), `ecat_cm_master` (adds identity check, echo check, DC), `ecat_cm_pd` (CPU1 <-> CM process data), `ecat_cm_isr` / `ecat_cm_isr_dc` (cycle in a timer interrupt). The CPU1 side is `ecat_cpu1`, `ecat_cpu1_esc`, `ecat_cpu1_esc_pd`, `ecat_cpu1_esc_scope`. All of them are documented in `cm/README.md`.

## Running

Flash the CPU1 image (`cm/out/<target>/CPU1_FLASH/*.out`) to CPU1 and the CM image (`cm/out/<target>/CM_FLASH/*.out`) to the CM, with TI's tools (CCS or UniFlash) through the controlCARD's on-card XDS100v2, and set the cabling as described above first. Example pairing: `ecat_cpu1_esc` + `ecat_cm_master`. After a power-up or reset CPU1 boots from its own flash (the controlCARD's boot-mode switch must select flash boot), sets up the clocks, the J4 pinmux and the PHY reset, and boots the CM from flash; only the CPU1_FLASH + CM_FLASH pair runs without a debugger (RAM images have to be loaded by the debugger); the CM prints through CPU1's UART (115200 8N1). The board runs of this project were flashed with a separate command-line tool; the CCS/UniFlash path itself was not exercised here. See `cm/README.md` section 3.

After a 10 s listen-first phase the master prints the slave list, for example `identity check: 2 slave(s), 2 expected, 0 mismatch(es), 0 missing: ok`, `DC: static drift compensation done ...` and `all slaves OP`, then prints a set of statistics lines once per second (`cyc ... wkc 3/3 err 0 ...`, echo, DC). For a full UART log use `hw/tools/uartlog.py COMx 115200 SECONDS OUTFILE` (needs pyserial); `hw/tools/logsum.py` summarises such a log.

## Host tests

The SOEM-facing code of the port and the application were also tested on Linux against a software ESC simulator (frame comparison with upstream SOEM, slave loss and recovery, the checks, the CPU1 interface and the timer-interrupt cycle). Those tests and the simulator are not part of this repository.

## Documentation

The detailed documents are written in Chinese:

- `cm/README.md`: build system, flashing and UART, design of the CPU1 companion, the NIC driver, the SOEM port and the application, the process-data interface, the timer-interrupt cycle, the CPU1 ESC echo, board results (sections 13 and 14: slave power-cycle recovery, cable pulls, short cycles, the 4-hour run), the fixes made in code review, and what is not verified.
- `cm/soem_port/UPSTREAM.md`: how the port is separated from SOEM and how to upgrade it.

## License

This repository is released under the GNU General Public License v3.0 only (GPL-3.0-only, `LICENSE`), the same license as SOEM's `soem.spdx`.

- SOEM (`third_party/SOEM`, not modified) is GPL-3.0 as well; upstream is dual-licensed with a commercial license from rt-labs, and its `LICENSE.md` is in `third_party/SOEM/LICENSE.md`. The port's `nicdrv.c` is derived from upstream's `nicdrv.c` and keeps its license header.
- The port files under `cm/soem_port/osal/f2838x_cm` and `cm/soem_port/oshw/f2838x_cm`, and the platform file `cm/soem_port/upstream_candidates/cmake/f2838x_cm.cmake`, keep SOEM's file header ("dual-licensed under GPLv3 and a commercial license", mentioning `LICENSE.md`) on purpose, so that they can be offered upstream unchanged. The other files in `upstream_candidates` (the CMake platform module and the example toolchain file) have no license header. In this repository all of them are distributed under GPL-3.0.
- `LICENSES/BSD-3-Clause-TI.txt` covers the files derived from C2000Ware: the linker command files `cm/link/cm_probe_flash.cmd` and `cm/link/cm_soem_flash.cmd`, and the TI pin list in `cm/cpu1_esc/esc_cpu1.c` (it follows TI's `ethercat_slave_cpu1_hal.c`; the attribution is in the file header).
- C2000Ware and driverlib are not included in this repository. They are used in place from your own C2000Ware installation under TI's license terms (the device_support and driverlib sources used here carry TI's BSD-3-Clause header). `hw/sii/make_sii.py` copies the first 7 words (the ESC configuration area) of C2000Ware's PDI test EEPROM image into `hw/sii/f2838x_esc_test.bin`.
- EtherCAT is a registered trademark and patented technology, licensed by Beckhoff Automation GmbH, Germany. This project is not affiliated with or endorsed by Texas Instruments or Beckhoff Automation.
